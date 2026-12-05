#!/usr/bin/env python3
"""Power-loss recovery: xqbittorrent (the host build, as the console runs it) downloads from a stock qbittorrent-nox and
is killed with SIGKILL partway three times (as a console losing power would be). Each restart must load the torrent
from BT_backup, keep what it had (resume data or a recheck), and finish; the result is compared byte for byte.

  crash_check.py --qbt PATH/qbittorrent-nox --xqb build-host/xqbittorrent [--size MB] [--kills N]
"""
import argparse
import filecmp
import json
import os
import random
import shutil
import signal
import subprocess
import sys
import time
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(__file__))
from qbt import Qbt, free_port  # noqa: E402


def start_xqb(binary, home, webui_port, bt_port, log_path):
    with open(os.path.join(home, "preferences.json"), "w") as f:
        json.dump({"web_ui_port": webui_port, "bypass_local_auth": True, "listen_port": bt_port, "dht": False,
                   "lsd": False, "upnp": False, "save_path": os.path.join(home, "downloads"),
                   "enable_multi_connections_from_same_ip": True, "save_resume_data_interval": 1,
                   "web_ui_host_header_validation_enabled": False}, f)
    log = open(log_path, "a")
    p = subprocess.Popen([binary], stdout=log, stderr=subprocess.STDOUT, env=dict(os.environ, XQBITTORRENT_HOME=home))
    base = f"http://127.0.0.1:{webui_port}"
    for _ in range(100):
        try:
            urllib.request.urlopen(base + "/api/v2/app/version", timeout=1)
            return p, base
        except OSError:
            time.sleep(0.1)
    raise RuntimeError("xqbittorrent didn't start")


def api(base, path, data=None):
    req = urllib.request.Request(base + path, data=urllib.parse.urlencode(data).encode() if data is not None else None)
    with urllib.request.urlopen(req, timeout=5) as r:
        body = r.read()
    try:
        return json.loads(body)
    except ValueError:
        return body.decode()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qbt", required=True)
    ap.add_argument("--xqb", required=True)
    ap.add_argument("--size", type=int, default=48)
    ap.add_argument("--kills", type=int, default=3)
    ap.add_argument("--work", default="/tmp/xqb-crash")
    args = ap.parse_args()
    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    peer = os.path.join(os.path.dirname(args.xqb), "xqb-peer")

    src = os.path.join(args.work, "seed", "payload")
    os.makedirs(src)
    rng = random.Random(9)
    for i in range(4):
        with open(os.path.join(src, f"part{i}.bin"), "wb") as f:
            f.write(rng.randbytes(args.size * 1024 * 1024 // 4))
    tfile = os.path.join(args.work, "payload.torrent")
    subprocess.run([peer, "--data", os.path.join(args.work, "peer"), "create", src, tfile], check=True, capture_output=True)

    qbt_port = free_port()
    qbt = Qbt(args.qbt, os.path.join(args.work, "qbt"), qbt_port)
    home = os.path.join(args.work, "xqb")
    os.makedirs(home)
    webui_port, bt_port = free_port(), free_port()
    log_path = os.path.join(args.work, "xqb.log")
    ok = True
    try:
        with open(tfile, "rb") as f:
            qbt.post("torrents/add", {"savepath": os.path.dirname(src)}, files={"torrents": ("p.torrent", f.read())})
        # Throttle the seed so the download takes long enough to be interrupted.
        qbt.post("transfer/setUploadLimit", {"limit": str(args.size * 1024 * 1024 // 12)})
        for _ in range(60):
            ts = qbt.torrents()
            if ts and ts[0]["progress"] >= 1.0 and not ts[0]["state"].startswith("checking"):
                break
            time.sleep(0.5)

        proc, base = start_xqb(args.xqb, home, webui_port, bt_port, log_path)
        boundary = "----crash"
        with open(tfile, "rb") as f:
            body = (f"--{boundary}\r\nContent-Disposition: form-data; name=\"torrents\"; filename=\"p.torrent\"\r\n"
                    "Content-Type: application/x-bittorrent\r\n\r\n").encode() + f.read() + f"\r\n--{boundary}--\r\n".encode()
        req = urllib.request.Request(base + "/api/v2/torrents/add", data=body)
        req.add_header("Content-Type", f"multipart/form-data; boundary={boundary}")
        urllib.request.urlopen(req)
        h = api(base, "/api/v2/torrents/info")[0]["hash"]
        last_progress = 0.0
        for k in range(args.kills + 1):
            api(base, "/api/v2/torrents/addPeers", {"hashes": h, "peers": f"127.0.0.1:{qbt_port}"})
            target = (k + 1) / (args.kills + 1.5)
            start = time.time()
            while time.time() - start < 120:
                infos = api(base, "/api/v2/torrents/info")
                t = infos[0] if infos else None
                if t and (t["progress"] >= (target if k < args.kills else 1.0)):
                    break
                if int(time.time() - start) % 4 == 0 and t and t["num_seeds"] == 0:
                    api(base, "/api/v2/torrents/addPeers", {"hashes": h, "peers": f"127.0.0.1:{qbt_port}"})
                time.sleep(0.5)
            t = api(base, "/api/v2/torrents/info")[0]
            if k == args.kills:
                print(f"{'PASS' if t['progress'] >= 1.0 else 'FAIL'}: finished after {args.kills} kills "
                      f"({t['progress']*100:.1f}%, {t['state']})")
                ok &= t["progress"] >= 1.0
                break
            progress = t["progress"]
            time.sleep(1.5)  # let a resume-data save happen at times, not always
            proc.send_signal(signal.SIGKILL)
            proc.wait()
            print(f"killed at {progress*100:.1f}%")
            proc, base = start_xqb(args.xqb, home, webui_port, bt_port, log_path)
            # It must come back with the torrent and not lose (much of) what it had: what resume data covered, plus
            # whatever a recheck of the files finds.
            for _ in range(120):
                infos = api(base, "/api/v2/torrents/info")
                if infos and not infos[0]["state"].startswith("checking") and infos[0]["state"] != "checkingResumeData":
                    break
                time.sleep(0.25)
            infos = api(base, "/api/v2/torrents/info")
            back = infos[0]["progress"] if infos else -1
            kept = infos and back >= min(progress, last_progress) * 0.9
            print(f"{'PASS' if kept else 'FAIL'}: restart {k + 1} found the torrent at {back*100:.1f}% "
                  f"(had {progress*100:.1f}%)")
            ok &= bool(kept)
            last_progress = progress
        proc.send_signal(signal.SIGTERM)
        proc.wait(15)
        same = all(filecmp.cmp(os.path.join(src, f), os.path.join(home, "downloads", "payload", f), shallow=False)
                   for f in os.listdir(src))
        print(f"{'PASS' if same else 'FAIL'}: the download matches the source byte for byte")
        ok &= same
    finally:
        qbt.stop()
    print("crash:", "all passed" if ok else "FAILED (see " + log_path + ")")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
