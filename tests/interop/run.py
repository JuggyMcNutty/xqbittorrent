#!/usr/bin/env python3
"""Interop: xqbittorrent's Session (build-host/xqb-peer) against a stock qbittorrent-nox, both directions.

  run.py --qbt PATH/qbittorrent-nox --xqb build-host/xqb-peer [--size MB] [--work DIR] [--fatx]

1. xqb-peer creates a torrent (v1+v2 hybrid) of random files; qbittorrent-nox downloads it from xqb-peer.
2. qbittorrent-nox seeds a second payload (its own torrent made by xqb-peer's creator, checked by qBittorrent);
   xqb-peer downloads it from qbittorrent-nox.
Both payloads are compared byte for byte. --fatx makes xqb-peer apply the console's FATX name rules (long names
shortened), so the transfer works across different on-disk names.
"""
import argparse
import filecmp
import json
import os
import random
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(__file__))
from qbt import Qbt, free_port  # noqa: E402


def make_payload(root, mb, long_names):
    rng = random.Random(1)
    os.makedirs(root, exist_ok=True)
    names = ["a.bin", "sub/b.bin", "sub/deeper/c.bin"]
    if long_names:
        names.append("A.Long.Episode.Name.That.FATX.Cannot.Store.As.Is.S01E01.mkv")
    total = mb * 1024 * 1024
    for i, n in enumerate(names):
        size = total // len(names) + i * 1000
        path = os.path.join(root, n)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(rng.randbytes(size))
    return names


def fatx_name(name):
    """core/fs_rules.cpp's fit_component for FATX, for names of allowed characters only."""
    if len(name.encode()) <= 42:
        return name
    h = 2166136261
    for c in name.encode():
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    tag = "~%06x" % (h & 0xFFFFFF)
    dot = name.rfind(".")
    ext = name[dot:] if dot > 0 and len(name) - dot <= 9 and " " not in name[dot:] else ""
    start = name[: len(name) - len(ext)][: 42 - len(tag) - len(ext)].rstrip(". ")
    return start + tag + ext


def same_tree(a, b, names):
    return all(filecmp.cmp(os.path.join(a, n), os.path.join(b, n), shallow=False) for n in names)


def run_peer(args, env, *cmd, check=True):
    p = subprocess.run([args.xqb, *cmd], capture_output=True, text=True, env=env)
    lines = [json.loads(l) for l in p.stdout.splitlines() if l.startswith("{")]
    if check and p.returncode != 0:
        sys.stderr.write(p.stdout[-4000:] + p.stderr[-4000:])
        raise SystemExit(f"xqb-peer {cmd[0]} failed")
    return lines, p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qbt", required=True)
    ap.add_argument("--xqb", required=True)
    ap.add_argument("--size", type=int, default=24)
    ap.add_argument("--work", default="/tmp/xqb-interop")
    ap.add_argument("--fatx", action="store_true")
    args = ap.parse_args()

    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    env = dict(os.environ)
    if args.fatx:
        env["XQB_FS_RULES"] = "fatx"
    xqb_port, qbt_port = free_port(), free_port()
    qbt = Qbt(args.qbt, os.path.join(args.work, "qbt"), qbt_port)
    ok = True
    try:
        ver = qbt.get("app/version")
        print(f"stock qBittorrent {ver}, BitTorrent port {qbt_port}; xqb-peer on {xqb_port}")

        # 1. xqb-peer seeds, qBittorrent downloads.
        seed_src = os.path.join(args.work, "seed1", "payload1")
        names = make_payload(seed_src, args.size, args.fatx)
        tfile = os.path.join(args.work, "payload1.torrent")
        run_peer(args, env, "--data", os.path.join(args.work, "x-create"), "create", seed_src, tfile)
        seed_copy = None
        if args.fatx:
            # On the console the seed's long names are already stored shortened (it downloaded them, or they were
            # copied to FATX); store them so here too, and keep the originals to compare with.
            seed_copy = os.path.join(args.work, "seed1-original")
            shutil.copytree(seed_src, seed_copy)
            for n in names:
                short = fatx_name(os.path.basename(n))
                if short != os.path.basename(n):
                    os.rename(os.path.join(seed_src, n), os.path.join(seed_src, os.path.dirname(n), short))
        seeder = subprocess.Popen(
            [args.xqb, "--data", os.path.join(args.work, "x-seed"), "--port", str(xqb_port), "seed", tfile,
             os.path.dirname(seed_src), "--seconds", "300"],
            stdout=subprocess.PIPE, text=True, env=env)
        time.sleep(2)
        with open(tfile, "rb") as f:
            qbt.post("torrents/add", {"savepath": os.path.join(args.work, "qbt-dl1")}, files={"torrents": ("p1.torrent", f.read())})
        time.sleep(1)
        h = qbt.torrents()[0]["hash"]
        qbt.post("torrents/addPeers", {"hashes": h, "peers": f"127.0.0.1:{xqb_port}"})
        start = time.time()
        while time.time() - start < 180:
            t = qbt.get("torrents/info", hashes=h)[0]
            if t["progress"] >= 1.0:
                break
            if int(time.time() - start) % 5 == 0:
                qbt.post("torrents/addPeers", {"hashes": h, "peers": f"127.0.0.1:{xqb_port}"})
            time.sleep(1)
        dt = time.time() - start
        t = qbt.get("torrents/info", hashes=h)[0]
        seeder.terminate()
        seeder.wait(15)
        got = os.path.join(args.work, "qbt-dl1", "payload1")
        r1 = t["progress"] >= 1.0 and same_tree(seed_copy or seed_src, got, names)
        print(f"{'PASS' if r1 else 'FAIL'}: qBittorrent downloaded from xqbittorrent "
              f"({t['progress']*100:.0f}%, {args.size} MB in {dt:.1f} s, state {t['state']})")
        ok &= r1

        # 2. qBittorrent seeds, xqb-peer downloads.
        src2 = os.path.join(args.work, "qbt-seed", "payload2")
        names2 = make_payload(src2, args.size, args.fatx)
        tfile2 = os.path.join(args.work, "payload2.torrent")
        run_peer(args, env, "--data", os.path.join(args.work, "x-create2"), "create", src2, tfile2)
        with open(tfile2, "rb") as f:
            qbt.post("torrents/add", {"savepath": os.path.dirname(src2)}, files={"torrents": ("p2.torrent", f.read())})
        start = time.time()
        while time.time() - start < 60:
            ts = [t for t in qbt.torrents() if t["name"] == "payload2"]
            if ts and ts[0]["progress"] >= 1.0 and ts[0]["state"] not in ("checkingUP", "checkingDL", "checkingResumeData"):
                break
            time.sleep(0.5)
        dl2 = os.path.join(args.work, "x-dl2")
        start = time.time()
        lines, p = run_peer(args, env, "--data", os.path.join(args.work, "x-get"), "--port", str(free_port()),
                            "--peer", f"127.0.0.1:{qbt_port}", "get", tfile2, dl2, "--timeout", "180", check=False)
        dt = time.time() - start
        result = lines[-1].get("result") if lines else "no output"
        if args.fatx:
            # The long name was shortened on disk: compare by the files xqb-peer reports instead of by name.
            r2 = result == "complete"
            short = [n for n in names2 if len(os.path.basename(n)) <= 42]
            r2 &= same_tree(src2, os.path.join(dl2, "payload2"), short)
            longs = [f for f in os.listdir(os.path.join(dl2, "payload2")) if "~" in f]
            r2 &= len(longs) == 1 and len(longs[0]) <= 42
            if longs:
                r2 &= filecmp.cmp(os.path.join(src2, names2[-1]), os.path.join(dl2, "payload2", longs[0]), shallow=False)
        else:
            r2 = result == "complete" and same_tree(src2, os.path.join(dl2, "payload2"), names2)
        print(f"{'PASS' if r2 else 'FAIL'}: xqbittorrent downloaded from qBittorrent ({result}, {args.size} MB in {dt:.1f} s)")
        if not r2:
            sys.stderr.write(p.stdout[-3000:] + p.stderr[-3000:])
        ok &= r2
    finally:
        qbt.stop()
    print("interop:", "all passed" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
