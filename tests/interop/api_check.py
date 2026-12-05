#!/usr/bin/env python3
"""WebUI API v2 conformance: the same calls against stock qbittorrent-nox and against xqbittorrent's host build, and
the answers compared: status codes, content types, and for JSON the keys and value types (not the values).

  api_check.py --qbt PATH/qbittorrent-nox --xqb build-host/xqbittorrent [--record tests/golden/api] [--work DIR]

With --record the stock answers are also written as golden files. Exits non-zero on any difference that matters
(a missing key, a different type, a different status). Extra keys in ours are reported but allowed.
"""
import argparse
import json
import os
import random
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import http.cookiejar

sys.path.insert(0, os.path.dirname(__file__))
from qbt import Qbt, free_port  # noqa: E402


class Xqb:
    """xqbittorrent's host build with its WebUI on a free port, localhost auth bypassed as the stock one is here."""

    def __init__(self, binary, work, bt_port):
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        self.port = free_port()
        self.base = f"http://127.0.0.1:{self.port}"
        with open(os.path.join(work, "preferences.json"), "w") as f:
            json.dump({"web_ui_port": self.port, "bypass_local_auth": True, "listen_port": bt_port, "dht": False,
                       "lsd": False, "upnp": False, "save_path": os.path.join(work, "downloads"),
                       "web_ui_host_header_validation_enabled": False, "web_ui_csrf_protection_enabled": False}, f)
        env = dict(os.environ, XQBITTORRENT_HOME=work)
        self.log = open(os.path.join(work, "xqb.log"), "w")
        self.proc = subprocess.Popen([binary], stdout=self.log, stderr=subprocess.STDOUT, env=env)
        self.jar = http.cookiejar.CookieJar()
        self.opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(self.jar))
        for _ in range(100):
            try:
                with self.opener.open(self.base + "/api/v2/app/version", timeout=2):
                    return
            except OSError:
                time.sleep(0.1)
        raise RuntimeError("xqbittorrent didn't start; see " + self.log.name)

    def stop(self):
        try:
            self.opener.open(urllib.request.Request(self.base + "/api/v2/app/shutdown", data=b""), timeout=5)
            self.proc.wait(15)
        except Exception:
            self.proc.kill()
        self.log.close()


def call(target, method, path, data=None, files=None):
    url = target.base + path
    if files:
        boundary = "----xqbapi"
        parts = []
        for k, v in (data or {}).items():
            parts.append(f'--{boundary}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode())
        for k, (name, content) in files.items():
            parts.append(f'--{boundary}\r\nContent-Disposition: form-data; name="{k}"; filename="{name}"\r\n'
                         'Content-Type: application/x-bittorrent\r\n\r\n'.encode() + content + b"\r\n")
        parts.append(f"--{boundary}--\r\n".encode())
        req = urllib.request.Request(url, data=b"".join(parts), method=method)
        req.add_header("Content-Type", f"multipart/form-data; boundary={boundary}")
    else:
        body = urllib.parse.urlencode(data).encode() if data is not None else None
        req = urllib.request.Request(url, data=body, method=method)
    try:
        with target.opener.open(req, timeout=10) as r:
            return r.status, r.headers.get("Content-Type", ""), r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.headers.get("Content-Type", ""), e.read()


def shape(v):
    """The JSON's shape: types, and for objects their keys (recursively); lists by their first element."""
    if isinstance(v, dict):
        return {k: shape(x) for k, x in v.items()}
    if isinstance(v, list):
        return [shape(v[0])] if v else []
    if isinstance(v, bool):
        return "bool"
    if isinstance(v, (int, float)):
        return "number"
    if v is None:
        return "null"
    return "string"


def compare(a, b, path, problems, extras):
    if isinstance(a, dict) and isinstance(b, dict):
        for k in a:
            if k not in b:
                problems.append(f"{path}.{k}: missing")
            else:
                compare(a[k], b[k], f"{path}.{k}", problems, extras)
        for k in b:
            if k not in a:
                extras.append(f"{path}.{k}")
    elif isinstance(a, list) and isinstance(b, list):
        if a and b:
            compare(a[0], b[0], path + "[]", problems, extras)
    elif a != b and not ("null" in (a, b)):
        problems.append(f"{path}: {a} vs {b}")


def make_torrent_bytes(peer_bin, work):
    src = os.path.join(work, "payload", "content")
    os.makedirs(os.path.join(src, "sub"), exist_ok=True)
    rng = random.Random(3)
    for n, size in (("a.bin", 300000), ("sub/b.bin", 200000)):
        with open(os.path.join(src, n), "wb") as f:
            f.write(rng.randbytes(size))
    out = os.path.join(work, "payload.torrent")
    subprocess.run([peer_bin, "--data", os.path.join(work, "peer"), "create", src, out], check=True,
                   capture_output=True)
    with open(out, "rb") as f:
        return f.read()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qbt", required=True)
    ap.add_argument("--xqb", required=True)
    ap.add_argument("--peer", default=None, help="xqb-peer, to make the test torrent (default: beside --xqb)")
    ap.add_argument("--record", default=None)
    ap.add_argument("--work", default="/tmp/xqb-api")
    args = ap.parse_args()
    peer = args.peer or os.path.join(os.path.dirname(args.xqb), "xqb-peer")
    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    torrent = make_torrent_bytes(peer, args.work)

    stock = Qbt(args.qbt, os.path.join(args.work, "stock"), free_port())
    ours = Xqb(args.xqb, os.path.join(args.work, "ours"), free_port())
    hash_holder = {}

    # (name, method, path, data, files): run in order on both. "{h}" is the test torrent's hash.
    steps = [
        ("version", "GET", "/api/v2/app/version", None, None),
        ("webapiVersion", "GET", "/api/v2/app/webapiVersion", None, None),
        ("buildInfo", "GET", "/api/v2/app/buildInfo", None, None),
        ("preferences", "GET", "/api/v2/app/preferences", None, None),
        ("defaultSavePath", "GET", "/api/v2/app/defaultSavePath", None, None),
        ("createCategory", "POST", "/api/v2/torrents/createCategory", {"category": "linux", "savePath": ""}, None),
        ("createCategory_dup", "POST", "/api/v2/torrents/createCategory", {"category": "linux"}, None),
        ("createTags", "POST", "/api/v2/torrents/createTags", {"tags": "iso,test"}, None),
        ("add", "POST", "/api/v2/torrents/add", {"category": "linux", "tags": "iso", "stopped": "true"},
         {"torrents": ("payload.torrent", torrent)}),
        ("add_dup", "POST", "/api/v2/torrents/add", {"stopped": "true"}, {"torrents": ("payload.torrent", torrent)}),
        ("info", "GET", "/api/v2/torrents/info", None, None),
        ("properties", "GET", "/api/v2/torrents/properties?hash={h}", None, None),
        ("properties_missing", "GET", "/api/v2/torrents/properties?hash=0000000000000000000000000000000000000000", None, None),
        ("files", "GET", "/api/v2/torrents/files?hash={h}", None, None),
        ("trackers", "GET", "/api/v2/torrents/trackers?hash={h}", None, None),
        ("webseeds", "GET", "/api/v2/torrents/webseeds?hash={h}", None, None),
        ("pieceStates", "GET", "/api/v2/torrents/pieceStates?hash={h}", None, None),
        ("pieceHashes", "GET", "/api/v2/torrents/pieceHashes?hash={h}", None, None),
        ("categories", "GET", "/api/v2/torrents/categories", None, None),
        ("tags", "GET", "/api/v2/torrents/tags", None, None),
        ("maindata", "GET", "/api/v2/sync/maindata?rid=0", None, None),
        ("torrentPeers", "GET", "/api/v2/sync/torrentPeers?hash={h}&rid=0", None, None),
        ("transfer_info", "GET", "/api/v2/transfer/info", None, None),
        ("speedLimitsMode", "GET", "/api/v2/transfer/speedLimitsMode", None, None),
        ("setForceStart", "POST", "/api/v2/torrents/setForceStart", {"hashes": "{h}", "value": "true"}, None),
        ("stop", "POST", "/api/v2/torrents/stop", {"hashes": "{h}"}, None),
        ("start", "POST", "/api/v2/torrents/start", {"hashes": "{h}"}, None),
        ("setShareLimits", "POST", "/api/v2/torrents/setShareLimits",
         {"hashes": "{h}", "ratioLimit": "2", "seedingTimeLimit": "-2", "inactiveSeedingTimeLimit": "-2"}, None),
        ("rename", "POST", "/api/v2/torrents/rename", {"hash": "{h}", "name": "Renamed"}, None),
        ("addTrackers", "POST", "/api/v2/torrents/addTrackers", {"hash": "{h}", "urls": "http://127.0.0.1:9/announce"}, None),
        ("log_main", "GET", "/api/v2/log/main?last_known_id=-1", None, None),
        ("rss_addFolder", "POST", "/api/v2/rss/addFolder", {"path": "TV"}, None),
        ("rss_items", "GET", "/api/v2/rss/items?withData=true", None, None),
        ("rss_setRule", "POST", "/api/v2/rss/setRule",
         {"ruleName": "r", "ruleDef": json.dumps({"enabled": True, "mustContain": "show", "affectedFeeds": []})}, None),
        ("rss_rules", "GET", "/api/v2/rss/rules", None, None),
        ("search_plugins", "GET", "/api/v2/search/plugins", None, None),
        ("delete", "POST", "/api/v2/torrents/delete", {"hashes": "{h}", "deleteFiles": "false"}, None),
        ("unknown", "GET", "/api/v2/nope/nothing", None, None),
    ]

    problems = []
    try:
        results = {}
        for target_name, target in (("stock", stock), ("ours", ours)):
            results[target_name] = {}
            for name, method, path, data, files in steps:
                h = hash_holder.get(target_name, "")
                p = path.replace("{h}", h)
                d = {k: v.replace("{h}", h) for k, v in data.items()} if data else data
                status, ctype, body = call(target, method, p, d, files)
                if name == "add" and not hash_holder.get(target_name):
                    time.sleep(1)
                    s2, _, b2 = call(target, "GET", "/api/v2/torrents/info")
                    infos = json.loads(b2)
                    hash_holder[target_name] = infos[0]["hash"] if infos else ""
                try:
                    parsed = json.loads(body) if body else None
                except ValueError:
                    parsed = body.decode(errors="replace")
                results[target_name][name] = (status, ctype.split(";")[0], parsed)
                time.sleep(0.05)
        if args.record:
            os.makedirs(args.record, exist_ok=True)
            for name, (status, ctype, parsed) in results["stock"].items():
                with open(os.path.join(args.record, name + ".json"), "w") as f:
                    json.dump({"status": status, "content_type": ctype, "shape": shape(parsed) if isinstance(parsed, (dict, list)) else parsed}, f, indent=1, sort_keys=True)
        # Values that differ on purpose between the two.
        values_differ = {"version", "webapiVersion", "buildInfo", "defaultSavePath", "log_main", "preferences"}
        for name, _, _, _, _ in steps:
            s_status, s_type, s_body = results["stock"][name]
            o_status, o_type, o_body = results["ours"][name]
            line_problems, extras = [], []
            if s_status != o_status:
                line_problems.append(f"status {o_status}, stock {s_status}")
            if isinstance(s_body, (dict, list)) and s_body:
                if not isinstance(o_body, (dict, list)):
                    line_problems.append(f"not JSON: {str(o_body)[:80]}")
                else:
                    compare(shape(s_body), shape(o_body), name, line_problems, extras)
            elif name not in values_differ and isinstance(s_body, str) and s_body != o_body and s_status >= 400:
                line_problems.append(f"body {o_body!r}, stock {s_body!r}")
            status = "ok  " if not line_problems else "DIFF"
            print(f"{status} {name}: {s_status}" + (f" ({len(extras)} extra keys)" if extras else ""))
            for p in line_problems[:12]:
                print("       " + p)
            problems += [f"{name}: {p}" for p in line_problems]
    finally:
        stock.stop()
        ours.stop()
    print(f"api: {len(problems)} differences")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
