#!/usr/bin/env python3
"""One LAN download with the app's perf log on (docs/CONSOLE_TESTING.md, "Download speed"): launches
xqbittorrent.xex, turns "perf_log" on (and any other preferences given as JSON), adds a torrent seeded by xqb-peer on
the PC, and prints the average and peak and the console's perf lines. Needs what tools/hw_app.py needs; also samples
the PC side of the TCP connections with ss (tools/ss_sample.sh) into WORK/ss.log.

  perf_run.py REPO NETLOG WORK [--mb N] [--format v1|v2|hybrid] [--small-bytes N] [--prefs JSON] [--start-prefs JSON]
              [--seeders N]
"""
import argparse, glob, json, os, shutil, subprocess, sys, time, urllib.request

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__))))
ap = argparse.ArgumentParser()
ap.add_argument("repo")
ap.add_argument("netlog")
ap.add_argument("work")
ap.add_argument("--mb", type=int, default=1024)
ap.add_argument("--prefs", default="{}")
ap.add_argument("--seeders", type=int, default=1)
ap.add_argument("--format", default="hybrid", help="the torrent's: v1, v2 or hybrid (xqb-peer create)")
ap.add_argument("--small-bytes", type=int, default=16384,
                help="the small file ahead of the payload; not a multiple of 4096 leaves a v1 torrent's payload unaligned")
ap.add_argument("--start-prefs", default="{}", help="preferences.json written before launch (ones taken at start)")
a = ap.parse_args()
sys.path.insert(0, os.path.join(a.repo, "tools"))
import hw_app  # noqa: E402

CONSOLE, PC, BASE = hw_app.CONSOLE, hw_app.PC, hw_app.BASE
env = dict(os.environ, XBDM_HOST=CONSOLE)
xbdm = [sys.executable, os.path.join(a.repo, "tools/xbdm.py")]
os.makedirs(a.work, exist_ok=True)
with open(os.path.join(a.work, "net_log.txt"), "w") as f:
    f.write(f"{PC} 7371\n")
subprocess.run(xbdm + ["rmtree", r"Hdd:\xqbittorrent"], env=env, capture_output=True)
subprocess.run(xbdm + ["rmtree", r"Hdd:\Downloads"], env=env, capture_output=True)
if json.loads(a.start_prefs):
    with open(os.path.join(a.work, "preferences.json"), "w") as f:
        json.dump(json.loads(a.start_prefs), f)
    subprocess.run(xbdm + ["mkdir", r"Hdd:\xqbittorrent"], env=env, capture_output=True)
    subprocess.run(xbdm + ["put", os.path.join(a.work, "preferences.json"), r"Hdd:\xqbittorrent\preferences.json"],
                   env=env, check=True, capture_output=True)
    print("start preferences:", a.start_prefs, flush=True)
started = time.time()
subprocess.run(xbdm + ["run", os.path.join(a.repo, "build-xsdk/xqbittorrent.xex"), r"Hdd:\Apps\xqbittorrent",
               "--extra", os.path.join(a.work, "net_log.txt"), "--no-autoexit", "--no-wait"], env=env, capture_output=True)
pw = None
log = None
for _ in range(120):
    log = hw_app.latest_netlog(a.netlog, started)
    if log:
        for line in open(log, errors="replace"):
            if "temporary password is provided for this session:" in line:
                pw = line.rsplit(":", 1)[1].strip()
    if pw:
        break
    time.sleep(1)
for _ in range(60):
    try:
        urllib.request.urlopen(BASE + "/", timeout=3)
        break
    except OSError:
        time.sleep(1)
api = hw_app.Api(pw)
prefs = {"perf_log": True}
prefs.update(json.loads(a.prefs))
api.post("app/setPreferences", {"json": json.dumps(prefs)})
print("preferences:", prefs, flush=True)

# The payload: one big file, made once per size.
peer_bin = os.path.join(a.repo, "build-host/xqb-peer")
src = os.path.join(a.work, f"perf{a.mb}", f"Perf payload {a.mb} MB")
big = os.path.join(src, "payload.bin")
tfile = os.path.join(a.work, f"perf{a.mb}-{a.format}.torrent")
if not os.path.exists(big) or os.path.getsize(big) != a.mb << 20:
    os.makedirs(src, exist_ok=True)
    with open(big, "wb") as f:
        for _ in range(a.mb):
            f.write(os.urandom(1 << 20))
    for old in glob.glob(os.path.join(a.work, f"perf{a.mb}-*.torrent")):
        os.remove(old)
# A second, small file: libtorrent loads a v2 torrent of a folder holding one file as a single-file torrent named
# after the file, so the seeder looked for it one level up and never had the data. 16 KiB exactly: a v1 torrent has no
# pad files, and a file before the payload that isn't a multiple of the disk's sectors leaves every block of it
# unaligned, which the console writes at a third of the speed (xqb-bench: 28 MB/s aligned, 8.8 MB/s 17 bytes off).
small = os.path.join(src, "readme.txt")
if not os.path.exists(small) or os.path.getsize(small) != a.small_bytes:
    with open(small, "wb") as f:
        f.write(b"perf_run payload\n".ljust(a.small_bytes, b".")[:a.small_bytes])
    for old in glob.glob(os.path.join(a.work, f"perf{a.mb}-*.torrent")):
        os.remove(old)
    for old in glob.glob(os.path.join(a.work, f"perf{a.mb}-*.torrent")):
        os.remove(old)
if not os.path.exists(tfile):
    subprocess.run([peer_bin, "--data", os.path.join(a.work, "create"), "--format", a.format, "create", src, tfile], check=True,
                   capture_output=True)
api.post("torrents/add", {}, {"torrents": ("p.torrent", open(tfile, "rb").read())})
seeders = []
for i in range(a.seeders):
    # A fresh state folder each run: xqb-peer restores the last run's torrent from its BT_backup, then refuses the
    # add as a duplicate and exits, leaving the console without a seeder.
    shutil.rmtree(os.path.join(a.work, f"seed{i}"), ignore_errors=True)
    seeders.append(subprocess.Popen([peer_bin, "--data", os.path.join(a.work, f"seed{i}"), "--port", str(6990 + i),
                                     "--peer", f"{CONSOLE}:6881", "seed", tfile, os.path.dirname(src), "--seconds", "1800"],
                                    stdout=open(os.path.join(a.work, f"seeder{i}.log"), "w"), stderr=subprocess.STDOUT))
sampler = subprocess.Popen([os.path.join(a.repo, "tools/ss_sample.sh")], stdout=open(os.path.join(a.work, "ss.log"), "w"),
                           stderr=subprocess.STDOUT)
t0 = time.time()
peak = 0
done = False
while time.time() - t0 < 1200:
    for t in api.get("torrents/info"):
        if t["name"].startswith("Perf payload"):
            peak = max(peak, t["dlspeed"])
            if t["progress"] >= 1.0:
                done = True
    if done:
        break
    time.sleep(2)
took = time.time() - t0
sampler.terminate()
for s in seeders:
    s.terminate()
    s.wait(30)
print(f"RESULT: {a.mb} MB {'complete' if done else 'INCOMPLETE'} in {took:.0f} s: {a.mb * 1.048576 / took:.2f} MB/s "
      f"average, {peak / 1e6:.2f} MB/s peak", flush=True)
time.sleep(6)
for line in open(log, errors="replace"):
    if line.startswith("perf:"):
        print(line.rstrip())
api.post("torrents/delete", {"hashes": "all", "deleteFiles": "true"})
time.sleep(3)
try:
    api.post("app/shutdown")
except OSError:
    pass
for _ in range(60):
    if "exit: status" in open(log, errors="replace").read():
        break
    time.sleep(1)
print("exit:", [l.strip() for l in open(log, errors="replace") if l.startswith("exit:")])
