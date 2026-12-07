#!/usr/bin/env python3
"""VueTorrent, the WebUI the app ships (assets/webui), served by xqbittorrent's host build, in headless Chromium
(Playwright): its own login page with the temporary password, the dashboard showing a torrent added through the API,
the torrent's details and its file list, the settings page, and no JavaScript errors throughout. Its files are served
from a FATX-fitted copy (scripts/package.sh's names), as on the console.

  vuetorrent_check.py --xqb build-host/xqbittorrent [--screenshot out.png] [--work DIR]
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import time
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(__file__))
from qbt import free_port  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--xqb", required=True)
    ap.add_argument("--screenshot", default=None)
    ap.add_argument("--work", default="/tmp/xqb-vuetorrent")
    args = ap.parse_args()
    from playwright.sync_api import sync_playwright

    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    # The WebUI as the release zip lays it out: package.sh's staging, FATX-fitted names and all.
    dist = os.path.join(args.work, "dist")
    subprocess.run([os.path.join(ROOT, "scripts", "package.sh"), "check"], check=True, capture_output=True,
                   env=dict(os.environ, OUT=dist, NO_XEX="1"))
    assets = os.path.join(args.work, "assets")
    os.makedirs(assets)
    subprocess.run([sys.executable, "-I", "-m", "zipfile", "-e", os.path.join(dist, "xqbittorrent-check.zip"),
                    os.path.join(args.work, "zip")], check=True)
    shutil.copytree(os.path.join(args.work, "zip", "xqbittorrent", "webui"), os.path.join(assets, "webui"))

    port = free_port()
    peer = os.path.join(os.path.dirname(args.xqb), "xqb-peer")
    src = os.path.join(args.work, "content", "Some Linux ISO")
    os.makedirs(src)
    with open(os.path.join(src, "disc.iso"), "wb") as f:
        f.write(os.urandom(300000))
    tfile = os.path.join(args.work, "x.torrent")
    subprocess.run([peer, "--data", os.path.join(args.work, "peer"), "create", src, tfile], check=True, capture_output=True)

    home = os.path.join(args.work, "home")
    os.makedirs(home)
    with open(os.path.join(home, "preferences.json"), "w") as f:
        json.dump({"web_ui_port": port, "listen_port": free_port(), "dht": False, "lsd": False, "upnp": False,
                   "save_path": os.path.join(args.work, "downloads")}, f)
    env = dict(os.environ, XQBITTORRENT_HOME=home, XQBITTORRENT_ASSETS=assets)
    log = open(os.path.join(args.work, "xqb.log"), "w")
    proc = subprocess.Popen([args.xqb], stdout=log, stderr=subprocess.STDOUT, env=env)
    base = f"http://127.0.0.1:{port}"
    ok = True
    try:
        for _ in range(100):
            try:
                urllib.request.urlopen(base + "/", timeout=2)
                break
            except OSError:
                time.sleep(0.1)
        time.sleep(0.3)
        temp = None
        for line in open(os.path.join(args.work, "xqb.log")):
            if "temporary password is provided for this session:" in line:
                temp = line.rsplit(":", 1)[1].strip()
        assert temp, "no temporary password in the log"

        errors = []
        with sync_playwright() as pw:
            browser = pw.chromium.launch()
            page = browser.new_page(viewport={"width": 1400, "height": 900})
            page.on("pageerror", lambda e: errors.append(str(e)))
            page.on("console", lambda m: errors.append(m.text) if m.type == "error" else None)
            page.goto(base + "/", timeout=30000)
            page.wait_for_selector("input#username", timeout=30000)
            page.fill("input#username", "admin")
            page.fill("input#password", temp)
            page.keyboard.press("Enter")
            page.wait_for_url(lambda u: "login" not in u, timeout=30000)
            print("PASS: logged in through VueTorrent's own login page")

            # A torrent through the API, with the session cookie VueTorrent got.
            cookies = {c["name"]: c["value"] for c in page.context.cookies()}
            sid_name = [n for n in cookies if n.startswith("QBT_SID_")][0]
            opener = urllib.request.build_opener()
            opener.addheaders = [("Cookie", f"{sid_name}={cookies[sid_name]}"), ("Referer", base + "/"), ("Origin", base)]
            boundary = "----xqbvt"
            with open(tfile, "rb") as f:
                body = (f"--{boundary}\r\nContent-Disposition: form-data; name=\"category\"\r\n\r\nisos\r\n"
                        f"--{boundary}\r\nContent-Disposition: form-data; name=\"torrents\"; filename=\"x.torrent\"\r\n"
                        "Content-Type: application/x-bittorrent\r\n\r\n").encode() + f.read() + f"\r\n--{boundary}--\r\n".encode()
            req = urllib.request.Request(base + "/api/v2/torrents/add", data=body)
            req.add_header("Content-Type", f"multipart/form-data; boundary={boundary}")
            opener.open(req)

            page.wait_for_selector("text=Some Linux ISO", timeout=30000)
            print("PASS: the dashboard shows the torrent")
            if args.screenshot:
                page.screenshot(path=args.screenshot)
            # The torrent's details page and its content (file list).
            hashes = json.loads(opener.open(base + "/api/v2/torrents/info").read())
            h = hashes[0]["hash"]
            page.goto(f"{base}/#/torrent/{h}", timeout=30000)
            page.wait_for_selector("text=Some Linux ISO", timeout=30000)
            page.get_by_role("tab", name="Content").click()
            page.wait_for_selector("text=disc.iso", timeout=30000)
            print("PASS: the torrent's details list its file")
            page.goto(f"{base}/#/settings", timeout=30000)
            page.wait_for_selector("text=Downloads", timeout=30000)
            print("PASS: the settings page opens")
            browser.close()
        real = [e for e in errors if "favicon" not in e and "Failed to load resource" not in e]
        if real:
            ok = False
            print("FAIL: JavaScript errors:")
            for e in real[:10]:
                print("   ", e[:300])
        else:
            print("PASS: no JavaScript errors")
    except Exception as e:
        ok = False
        print("FAIL:", e)
    finally:
        proc.terminate()
        proc.wait(15)
        log.close()
    print("vuetorrent:", "all passed" if ok else "FAILED (see " + os.path.join(args.work, "xqb.log") + ")")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
