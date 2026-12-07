#!/usr/bin/env python3
"""qBittorrent's own WebUI (assets/qbt-webui, set as the alternative WebUI), served by xqbittorrent's host build, in headless Chromium (Playwright): login with the
password, the transfer list showing a torrent added through the API, its General and Content tabs, the Options dialog
opening, and no JavaScript errors throughout.

  gui_check.py --xqb build-host/xqbittorrent [--screenshot out.png] [--work DIR]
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

PASSWORD = "adminadmin"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--xqb", required=True)
    ap.add_argument("--screenshot", default=None)
    ap.add_argument("--work", default="/tmp/xqb-gui")
    args = ap.parse_args()
    from playwright.sync_api import sync_playwright

    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    port = free_port()
    peer = os.path.join(os.path.dirname(args.xqb), "xqb-peer")
    # A torrent to show.
    src = os.path.join(args.work, "content", "Some Linux ISO")
    os.makedirs(src)
    with open(os.path.join(src, "disc.iso"), "wb") as f:
        f.write(os.urandom(300000))
    tfile = os.path.join(args.work, "x.torrent")
    subprocess.run([peer, "--data", os.path.join(args.work, "peer"), "create", src, tfile], check=True, capture_output=True)

    # The password set up front, as the user would through the console UI.
    sys.path.insert(0, os.path.join(os.path.dirname(__file__)))
    home = os.path.join(args.work, "home")
    os.makedirs(home)
    with open(os.path.join(home, "preferences.json"), "w") as f:
        # qBittorrent's own WebUI (assets/qbt-webui), as an alternative WebUI: the app ships VueTorrent
        # (tests/interop/vuetorrent_check.py checks that)
        qbt_webui = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "assets", "qbt-webui")
        json.dump({"web_ui_port": port, "listen_port": free_port(), "dht": False, "lsd": False, "upnp": False,
                   "alternative_webui_enabled": True, "alternative_webui_path": os.path.abspath(qbt_webui),
                   "save_path": os.path.join(args.work, "downloads")}, f)
    env = dict(os.environ, XQBITTORRENT_HOME=home)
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
        # The temporary password is in the log, as qBittorrent prints it.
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
            page.goto(base + "/")
            page.fill("#username", "admin")
            page.fill("#password", temp)
            page.click("#loginButton")
            page.wait_for_selector("#torrentsTableDiv", timeout=15000)
            print("PASS: logged in with the temporary password")

            # Set a permanent password through the WebUI's own API call, then add a torrent with the session cookie.
            cookies = {c["name"]: c["value"] for c in page.context.cookies()}
            sid_name = [n for n in cookies if n.startswith("QBT_SID_")][0]
            opener = urllib.request.build_opener()
            opener.addheaders = [("Cookie", f"{sid_name}={cookies[sid_name]}"), ("Referer", base + "/"), ("Origin", base)]
            opener.open(urllib.request.Request(base + "/api/v2/app/setPreferences",
                        data=urllib.parse.urlencode({"json": json.dumps({"web_ui_password": PASSWORD})}).encode()))
            boundary = "----xqbgui"
            with open(tfile, "rb") as f:
                body = (f"--{boundary}\r\nContent-Disposition: form-data; name=\"category\"\r\n\r\nisos\r\n"
                        f"--{boundary}\r\nContent-Disposition: form-data; name=\"torrents\"; filename=\"x.torrent\"\r\n"
                        "Content-Type: application/x-bittorrent\r\n\r\n").encode() + f.read() + f"\r\n--{boundary}--\r\n".encode()
            req = urllib.request.Request(base + "/api/v2/torrents/add", data=body)
            req.add_header("Content-Type", f"multipart/form-data; boundary={boundary}")
            opener.open(req)

            page.wait_for_selector("text=Some Linux ISO", timeout=15000)
            print("PASS: the transfer list shows the torrent")
            page.click("text=Some Linux ISO")
            page.wait_for_selector("#propGeneral", timeout=5000)
            page.click("#propFilesLink")
            page.wait_for_selector("text=disc.iso", timeout=10000)
            print("PASS: the Content tab lists the file")
            page.wait_for_selector("text=isos", timeout=5000)
            print("PASS: the category shows in the side panel")
            if args.screenshot:
                page.screenshot(path=args.screenshot)
            page.click("#preferencesButton")
            page.wait_for_selector("#savepath_text", state="attached", timeout=10000)
            page.wait_for_function("document.getElementById(\"savepath_text\").value.length > 0", timeout=10000)
            val = page.input_value("#savepath_text")
            assert val.endswith("downloads"), val
            print("PASS: the Options dialog opens with the save path")
            browser.close()
        real = [e for e in errors if "favicon" not in e and "Failed to load resource" not in e]
        if real:
            ok = False
            print("FAIL: JavaScript errors:")
            for e in real[:10]:
                print("   ", e[:300])
        # The permanent password works for a fresh login.
        r = urllib.request.urlopen(urllib.request.Request(base + "/api/v2/auth/login",
                                   data=urllib.parse.urlencode({"username": "admin", "password": PASSWORD}).encode()))
        ok &= r.status == 200 and "QBT_SID_" in (r.headers.get("Set-Cookie") or "")
        print(("PASS" if ok else "FAIL") + ": login with the password set through the WebUI")
    except Exception as e:
        ok = False
        print("FAIL:", e)
    finally:
        proc.terminate()
        proc.wait(15)
        log.close()
    print("gui:", "all passed" if ok else "FAILED (see " + os.path.join(args.work, "xqb.log") + ")")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
