# xqbittorrent — agent notes

**qBittorrent for the Xbox 360**: a native homebrew title (`.xex`) for
RGH/JTAG consoles — the libtorrent-rasterbar engine, a controller-friendly
console UI, and qBittorrent's own WebUI served from the console. Unofficial
port; `README.md` is the user-facing doc.

- **Build** (`scripts/`, same contract as `../xsyncthing`): `bootstrap.sh`
  (xsdk toolchain into `~/xsdk-gcc` + libxsdk.a, once per machine),
  `build-host.sh` (host build + `ctest`), `build-xex.sh` (console `.xex`),
  `package.sh` (release zip). `docs/BUILDING.md` is authoritative.
- The xsdk submodule is **our fork** (`JuggyMcNutty/xsdk`, upstream plus our
  fixes, kept merged); xsdk bugs get fixed there first.
- **FATX filenames are 42 bytes max** — everything the title serves or writes
  must fit (`package.sh` carries the checker).
- Host `ctest` is the pre-flight; console behavior is verified on hardware.