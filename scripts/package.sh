#!/bin/bash
# Packages a console release: xqbittorrent-<version>.zip with the .xex, the WebUI assets (names that FATX can't hold
# are left out and listed), the CA bundle, and the docs a user needs. Copy the zip's xqbittorrent/ folder to the
# console (for example Hdd:\Apps\xqbittorrent) and launch xqbittorrent.xex.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-$ROOT/build-xsdk}"
VERSION="${1:-$(git -C "$ROOT" describe --tags --always)}"
OUT="${OUT:-$ROOT/dist}"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)" # absolute: the zip is written from inside the staging folder
STAGE="$OUT/stage/xqbittorrent"
rm -rf "$OUT/stage"
mkdir -p "$STAGE"
# NO_XEX=1: the rest only (tests/interop/vuetorrent_check.py stages the WebUI this way, with no console build)
[ -n "${NO_XEX:-}" ] || cp "$BUILD/xqbittorrent.xex" "$STAGE/"
cp "$ROOT/assets/cacert.pem" "$STAGE/"
cp "$ROOT/LICENSE" "$STAGE/LICENSE.txt"
cp "$ROOT/THIRD_PARTY_NOTICES.md" "$STAGE/NOTICES.md"
cp "$ROOT/docs/INSTALL.md" "$STAGE/README.md"
# The WebUI (VueTorrent). A name FATX can't hold (over 42 bytes) is stored under src/core/fs_rules' short form of it,
# "<start>~<6 hex of FNV-1a>.<ext>", which the server looks for when the name itself isn't there (src/api/webui.cpp).
python3 - "$ROOT/assets/webui" "$STAGE/webui" <<'PY'
import os, shutil, sys
src, dst = sys.argv[1:]
FATX_MAX = 42


def fnv1a(b):
    h = 2166136261
    for c in b:
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


def fit(name):
    """fs_rules.cpp's fit_component for FATX, for the ASCII names a WebUI build has."""
    if len(name.encode()) <= FATX_MAX:
        return name
    tag = "~%06x" % (fnv1a(name.encode()) & 0xFFFFFF)
    dot = name.rfind(".")
    ext = name[dot:] if dot > 0 and len(name) - dot <= 9 and " " not in name[dot:] else ""
    start = name[: len(name) - len(ext)][: FATX_MAX - len(tag) - len(ext)].rstrip(". ")
    return start + tag + ext


renamed = []
for d, dirs, files in os.walk(src):
    rel = os.path.relpath(d, src)
    parts = [] if rel == "." else rel.split(os.sep)
    out_dir = os.path.join(dst, *[fit(p) for p in parts])
    os.makedirs(out_dir, exist_ok=True)
    for f in files:
        out = fit(f)
        if out != f:
            renamed.append((os.path.join(rel, f), out))
        if os.path.exists(os.path.join(out_dir, out)):
            sys.exit(f"two WebUI files fit to the same FATX name: {out}")
        shutil.copy2(os.path.join(d, f), os.path.join(out_dir, out))
print(f"webui: {len(renamed)} names fitted to FATX's 42 bytes")
PY
mkdir -p "$OUT"
rm -f "$OUT/xqbittorrent-$VERSION.zip"
(cd "$OUT/stage" && python3 -c "
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED) as z:
    for d, _, fs in os.walk('xqbittorrent'):
        for f in sorted(fs):
            z.write(os.path.join(d, f))
" "$OUT/xqbittorrent-$VERSION.zip")
rm -rf "$OUT/stage"
ls -l "$OUT/xqbittorrent-$VERSION.zip"
