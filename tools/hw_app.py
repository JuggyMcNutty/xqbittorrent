#!/usr/bin/env python3
"""Drives xqbittorrent.xex on the console from a PC (docs/CONSOLE_TESTING.md): the stock WebUI in headless Chromium, a
LAN download from xqb-peer seeding on the PC, a restart from BT_backup, a skipped file's part file, a public torrent
fetched by URL over HTTPS (DHT and trackers, real peers), then shutdown through the API. The console's log comes over
UDP (third_party/xsdk/tools/net_log.py listening on port 7371, its folder given as NETLOG_DIR). Needs Playwright with
Chromium, build-host/xqb-peer, and CONSOLE/PC below set to the console's and the PC's addresses.

  hw_app.py REPO NETLOG_DIR WORK [--public-url URL] [--public-minutes N] [--lan-mb N] [--skip-public]
"""
import argparse
import glob
import json
import os
import shutil
import subprocess
import sys
import time
import urllib.parse
import urllib.request

CONSOLE = os.environ.get("XBDM_HOST", "192.168.1.118")
PC = os.environ.get("XQB_PC_ADDRESS", "192.168.1.125")
BASE = f"http://{CONSOLE}:8080"
results = []


def say(ok, what):
    results.append((ok, what))
    print(("PASS: " if ok else "FAIL: ") + what, flush=True)


def latest_netlog(d, since):
    logs = [p for p in glob.glob(os.path.join(d, "*.log")) if os.path.getmtime(p) >= since]
    return max(logs, key=os.path.getmtime) if logs else None


class Api:
    def __init__(self, password):
        import http.cookiejar
        self.jar = http.cookiejar.CookieJar()
        self.op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(self.jar))
        self.op.addheaders = [("Referer", BASE + "/"), ("Origin", BASE)]
        r = self.op.open(urllib.request.Request(BASE + "/api/v2/auth/login",
                         data=urllib.parse.urlencode({"username": "admin", "password": password}).encode()), timeout=20)
        assert r.read().decode() == "Ok.", "login refused"

    def get(self, path, **q):
        url = f"{BASE}/api/v2/{path}" + ("?" + urllib.parse.urlencode(q) if q else "")
        body = self.op.open(url, timeout=30).read().decode()
        try:
            return json.loads(body)
        except ValueError:
            return body

    def post(self, path, data=None, files=None):
        url = f"{BASE}/api/v2/{path}"
        if files:
            b = "----xqbhw" + str(time.time_ns())
            parts = [f'--{b}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode() for k, v in (data or {}).items()]
            for k, (name, content) in files.items():
                parts.append(f'--{b}\r\nContent-Disposition: form-data; name="{k}"; filename="{name}"\r\n'
                             "Content-Type: application/x-bittorrent\r\n\r\n".encode() + content + b"\r\n")
            parts.append(f"--{b}--\r\n".encode())
            req = urllib.request.Request(url, data=b"".join(parts))
            req.add_header("Content-Type", f"multipart/form-data; boundary={b}")
        else:
            req = urllib.request.Request(url, data=urllib.parse.urlencode(data or {}).encode())
        return self.op.open(req, timeout=60).read().decode()


def fresh(path):
    """An empty state folder for xqb-peer: given the last run's, it reloads that torrent from its BT_backup, refuses
    the add as a duplicate and exits, and the console has no seeder."""
    shutil.rmtree(path, ignore_errors=True)
    return path


def torrent(api, name_part):
    for t in api.get("torrents/info"):
        if name_part in t["name"]:
            return t
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("repo")
    ap.add_argument("netlog")
    ap.add_argument("work")
    ap.add_argument("--public-url", default="https://cdimage.debian.org/debian-cd/current/amd64/bt-cd/debian-13.8.0-amd64-netinst.iso.torrent")
    ap.add_argument("--public-minutes", type=float, default=12)
    ap.add_argument("--lan-mb", type=int, default=256)
    ap.add_argument("--skip-public", action="store_true")
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)
    xbdm = [sys.executable, os.path.join(a.repo, "tools/xbdm.py")]
    env = dict(os.environ, XBDM_HOST=CONSOLE)

    # The app, left running (no autoexit), its log streamed here.
    with open(os.path.join(a.work, "net_log.txt"), "w") as f:
        f.write(f"{PC} 7371\n")
    subprocess.run(xbdm + ["rmtree", r"Hdd:\xqbittorrent"], env=env, capture_output=True)
    subprocess.run(xbdm + ["rmtree", r"Hdd:\Downloads"], env=env, capture_output=True)
    subprocess.run(xbdm + ["rm", r"Hdd:\Apps\xqbittorrent\shot.txt"], env=env, capture_output=True)
    started = time.time()
    r = subprocess.run(xbdm + ["run", os.path.join(a.repo, "build-xsdk/xqbittorrent.xex"), r"Hdd:\Apps\xqbittorrent",
                       "--extra", os.path.join(a.work, "net_log.txt"), "--no-autoexit", "--no-wait"],
                       env=env, capture_output=True, text=True)
    print(r.stdout[-300:], r.stderr[-300:], flush=True)
    password = None
    for _ in range(120):
        log = latest_netlog(a.netlog, started)
        if log:
            for line in open(log, errors="replace"):
                if "temporary password is provided for this session:" in line:
                    password = line.rsplit(":", 1)[1].strip()
        if password:
            break
        time.sleep(1)
    say(bool(password), "the app started on the console and logged the WebUI's temporary password")
    if not password:
        return 1
    for _ in range(60):
        try:
            urllib.request.urlopen(BASE + "/", timeout=3)
            break
        except OSError:
            time.sleep(1)

    # 1. The stock WebUI in a browser on the PC.
    from playwright.sync_api import sync_playwright
    errors = []
    with sync_playwright() as pw:
        browser = pw.chromium.launch()
        page = browser.new_page(viewport={"width": 1400, "height": 900})
        page.on("pageerror", lambda e: errors.append(str(e)))
        page.on("console", lambda m: errors.append(m.text) if m.type == "error" else None)
        t0 = time.time()
        page.goto(BASE + "/", timeout=60000)
        page.fill("#username", "admin")
        page.fill("#password", password)
        page.click("#loginButton")
        page.wait_for_selector("#torrentsTableDiv", timeout=60000)
        say(True, f"WebUI from a PC browser: logged in, transfer list shown ({time.time() - t0:.1f} s from the first request)")
        page.screenshot(path=os.path.join(a.work, "webui-empty.png"))
        page.click("#preferencesButton")
        page.wait_for_selector("#savepath_text", state="attached", timeout=30000)
        page.wait_for_function("document.getElementById(\"savepath_text\").value.length > 0", timeout=30000)
        say("hdd:" in page.input_value("#savepath_text"), "WebUI: the Options dialog opens with the console's save path")
        browser.close()
    # Chromium logs that it ignored the Cross-Origin-Opener-Policy header on plain http to a LAN address; stock
    # qBittorrent sends the same header, so the WebUI shows the same warning from it.
    real = [e for e in errors if "favicon" not in e and "Failed to load resource" not in e
            and "Cross-Origin-Opener-Policy header has been ignored" not in e]
    say(not real, "WebUI: no JavaScript errors" + (": " + "; ".join(e[:120] for e in real[:3]) if real else ""))
    api = Api(password)
    say(api.get("app/version").startswith("v"), "API: app/version answers")

    # 2. A LAN download: xqb-peer seeds here and connects out to the console.
    peer_bin = os.path.join(a.repo, "build-host/xqb-peer")
    src = os.path.join(a.work, "lan", "LAN payload with a name longer than FATX's forty-two characters")
    os.makedirs(src, exist_ok=True)
    big = os.path.join(src, "payload.bin")
    if not os.path.exists(big) or os.path.getsize(big) != a.lan_mb << 20:
        with open(big, "wb") as f:
            for _ in range(a.lan_mb):
                f.write(os.urandom(1 << 20))
    with open(os.path.join(src, "small file.txt"), "w") as f:
        f.write("hello from the PC\n" * 100)
    tfile = os.path.join(a.work, "lan.torrent")
    subprocess.run([peer_bin, "--data", os.path.join(a.work, "peer-create"), "create", src, tfile], check=True,
                   capture_output=True)
    api.post("torrents/add", {"category": "lan"}, {"torrents": ("lan.torrent", open(tfile, "rb").read())})
    seeder = subprocess.Popen([peer_bin, "--data", fresh(os.path.join(a.work, "peer-seed")), "--port", "6990",
                               "--peer", f"{CONSOLE}:6881", "seed", tfile, os.path.dirname(src), "--seconds", "900"],
                              stdout=open(os.path.join(a.work, "seeder.log"), "w"), stderr=subprocess.STDOUT)
    t0 = time.time()
    done = False
    peak = 0
    while time.time() - t0 < 600:
        t = torrent(api, "LAN payload")
        if t:
            peak = max(peak, t["dlspeed"])
            if t["progress"] >= 1.0 and t["state"] in ("uploading", "stalledUP", "queuedUP", "stoppedUP", "forcedUP"):
                done = True
                break
        time.sleep(2)
    took = time.time() - t0
    seeder.terminate()
    seeder.wait(30)
    mb = a.lan_mb + 0.002
    say(done, f"LAN download of {a.lan_mb} MB from a PC seeder: {'complete' if done else 'incomplete'} in {took:.0f} s"
        f" ({mb / took:.1f} MB/s average, {peak / 1e6:.1f} MB/s peak)")
    if done:
        h = torrent(api, "LAN payload")["hash"]
        files = api.get("torrents/files", hash=h)
        say(any(f["name"].endswith("small file.txt") for f in files) and all(f["progress"] == 1 for f in files),
            "LAN torrent: every file complete, real names shown (" + ", ".join(f["name"].split("/")[-1] for f in files) + ")")
        # Recheck: the console hashes what it wrote.
        api.post("torrents/recheck", {"hashes": h})
        time.sleep(3)
        for _ in range(300):
            t = torrent(api, "LAN payload")
            if t["state"] not in ("checkingUP", "checkingDL", "checkingResumeData") and t["progress"] >= 1.0:
                break
            time.sleep(2)
        say(torrent(api, "LAN payload")["progress"] >= 1.0, "LAN torrent: a recheck on the console finds it whole")

    # 2a. A restart: the torrent comes back from BT_backup (FATX's 42-byte names), complete, without a recheck.
    if done:
        lan_hash = torrent(api, "LAN payload")["hash"]
        try:
            api.post("app/shutdown")
        except OSError:
            pass
        for _ in range(90):
            log = latest_netlog(a.netlog, started)
            if log and "exit: status" in open(log, errors="replace").read():
                break
            time.sleep(1)
        listing = subprocess.run(xbdm + ["ls", r"Hdd:\xqbittorrent\BT_backup"], env=env, capture_output=True, text=True).stdout
        names = [l.split('"')[1] for l in listing.splitlines() if 'name="' in l]
        say(len(names) >= 2 and all(len(n) <= 42 for n in names), "BT_backup on FATX holds the resume data: " + ", ".join(names))
        started = time.time()
        subprocess.run(xbdm + ["run", os.path.join(a.repo, "build-xsdk/xqbittorrent.xex"), r"Hdd:\Apps\xqbittorrent",
                       "--extra", os.path.join(a.work, "net_log.txt"), "--no-autoexit", "--no-wait"], env=env, capture_output=True)
        password = None
        for _ in range(120):
            log = latest_netlog(a.netlog, started)
            if log:
                for line in open(log, errors="replace"):
                    if "temporary password is provided for this session:" in line:
                        password = line.rsplit(":", 1)[1].strip()
            if password:
                break
            time.sleep(1)
        for _ in range(60):
            try:
                urllib.request.urlopen(BASE + "/", timeout=3)
                break
            except OSError:
                time.sleep(1)
        api = Api(password)
        back = None
        for _ in range(60):
            back = torrent(api, "LAN payload")
            if back and back["state"] not in ("checkingResumeData", "metaDL"):
                break
            time.sleep(1)
        say(bool(back) and back["hash"] == lan_hash and back["progress"] >= 1.0 and back["category"] == "lan",
            "after a restart the LAN torrent is back from BT_backup, complete, in its category"
            + (f" (state {back['state']})" if back else ""))

    # 2b. A skipped file: libtorrent keeps the piece it shares with a wanted file in its part file, whose name must
    # fit FATX's 42 bytes; then deleting with files removes it.
    psrc = os.path.join(a.work, "partfile", "Partfile test")
    os.makedirs(psrc, exist_ok=True)
    with open(os.path.join(psrc, "a wanted.bin"), "wb") as f:
        f.write(os.urandom(3 * 1024 * 1024 + 12345))
    with open(os.path.join(psrc, "b skipped.bin"), "wb") as f:
        f.write(os.urandom(200000))
    ptfile = os.path.join(a.work, "partfile.torrent")
    subprocess.run([peer_bin, "--data", os.path.join(a.work, "peer-create2"), "create", psrc, ptfile], check=True,
                   capture_output=True)
    api.post("torrents/add", {"category": "parts", "stopped": "true"}, {"torrents": ("p.torrent", open(ptfile, "rb").read())})
    time.sleep(3)
    pt = torrent(api, "Partfile test")
    files = api.get("torrents/files", hash=pt["hash"])
    skipped = [str(f["index"]) for f in files if "skipped" in f["name"]]
    api.post("torrents/filePrio", {"hash": pt["hash"], "id": "|".join(skipped), "priority": "0"})
    api.post("torrents/start", {"hashes": pt["hash"]})
    pseeder = subprocess.Popen([peer_bin, "--data", fresh(os.path.join(a.work, "peer-seed2")), "--port", "6991",
                                "--peer", f"{CONSOLE}:6881", "seed", ptfile, os.path.dirname(psrc), "--seconds", "300"],
                               stdout=open(os.path.join(a.work, "seeder2.log"), "w"), stderr=subprocess.STDOUT)
    wanted_done = False
    for _ in range(150):
        files = api.get("torrents/files", hash=pt["hash"])
        if all(f["progress"] >= 1.0 for f in files if "wanted" in f["name"]):
            wanted_done = True
            break
        time.sleep(2)
    pseeder.terminate()
    pseeder.wait(30)
    time.sleep(3)
    listing = subprocess.run(xbdm + ["ls", r"Hdd:\Downloads\parts"], env=env, capture_output=True, text=True).stdout
    parts = [l.split('"')[1] for l in listing.splitlines() if ".parts" in l]
    # A hybrid torrent (xqb-peer makes v1+v2) pads every file to a piece boundary, so no piece spans the wanted and the
    # skipped file and libtorrent may never need its part file; what matters is that its name fits and nothing failed.
    say(wanted_done and all(len(n) <= 42 for n in parts),
        f"a skipped file: the wanted one completes; part file names fit FATX ({', '.join(parts) or 'none needed'})")
    mark = time.time()
    api.post("torrents/delete", {"hashes": pt["hash"], "deleteFiles": "true"})
    time.sleep(4)
    log = latest_netlog(a.netlog, started)
    tail = open(log, errors="replace").read() if log else ""
    listing = subprocess.run(xbdm + ["ls", r"Hdd:\Downloads\parts"], env=env, capture_output=True, text=True)
    gone = listing.returncode != 0 or ".parts" not in listing.stdout
    say("deletion failed" not in tail and gone, "deleting it with its files removes the part file, with no error")

    # 3. A public torrent by URL: the console fetches the .torrent over HTTPS and downloads from real peers.
    if a.skip_public:
        a.public_minutes = 0
    else:
        api.post("torrents/add", {"urls": a.public_url, "category": "public"})
    t0 = time.time()
    got = None
    peak = 0
    samples = []
    while time.time() - t0 < a.public_minutes * 60:
        t = torrent(api, "debian") or torrent(api, ".iso")
        if t:
            got = t
            peak = max(peak, t["dlspeed"])
            samples.append((time.time() - t0, t["downloaded"], t["num_seeds"], t["num_leechs"]))
            if t["progress"] >= 1.0:
                break
        time.sleep(5)
    if got:
        took = time.time() - t0
        trackers = api.get("torrents/trackers", hash=got["hash"])
        working = [tr["url"] for tr in trackers if tr.get("status") == 2 and not tr["url"].startswith("**")]
        dht = [tr for tr in trackers if tr["url"] == "** [DHT] **"]
        say(got["downloaded"] > 0, f"public torrent by HTTPS URL: {got['name']}, {got['progress'] * 100:.0f}% "
            f"({got['downloaded'] / 1e6:.0f} MB) in {took:.0f} s, average {got['downloaded'] / took / 1e6:.2f} MB/s, "
            f"peak {peak / 1e6:.2f} MB/s, seeds {got['num_seeds']}, peers {got['num_leechs']}")
        # Informational: the torrent's tracker may simply be down (bttracker.debian.org:6969 timed out from the PC too).
        print("INFO: public torrent: trackers working: " + (", ".join(working) or "none"), flush=True)
        info = api.get("transfer/info")
        say(info["dht_nodes"] > 0, f"DHT: {info['dht_nodes']} nodes")
        with open(os.path.join(a.work, "public-samples.json"), "w") as f:
            json.dump(samples, f)
    elif not a.skip_public:
        say(False, "public torrent by HTTPS URL: never appeared (fetch failed?)")

    # 4. Clean up and shut down through the API, as the WebUI's Exit does.
    api.post("torrents/delete", {"hashes": "all", "deleteFiles": "true"})
    time.sleep(3)
    say(api.get("torrents/info") == [], "torrents deleted with their files")
    try:
        api.post("app/shutdown")
    except OSError:
        pass
    for _ in range(90):
        log = latest_netlog(a.netlog, started)
        text = open(log, errors="replace").read() if log else ""
        if "exit: status" in text:
            break
        time.sleep(1)
    say("shutdown requested from the WebUI" in text and "exit: status 0" in text and "deletion failed" not in text,
        "app/shutdown from the WebUI ends the title cleanly")
    print(f"hw_app: {sum(ok for ok, _ in results)} passed, {sum(not ok for ok, _ in results)} failed")
    return 0 if all(ok for ok, _ in results) else 1


if __name__ == "__main__":
    sys.exit(main())
