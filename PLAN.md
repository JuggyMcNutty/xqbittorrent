# xqbittorrent — qBittorrent for Xbox 360

> The plan as approved on 2026-12-04, kept for the record; its checkboxes and the Status section at the end say what was done. Paths under `src/base`, `src/webui` are upstream qBittorrent's. Current docs: README.md and docs/.

## Context
- **Goal:** a native Xbox 360 homebrew title (`.xex`, retail kernel, RGH/JTAG) that is a full BitTorrent client
  behaving like qBittorrent: same engine (libtorrent-rasterbar), same feature set and the stock qBittorrent WebUI, plus
  a controller-friendly 10-foot console UI. Built with [xsdk](https://github.com/xenosworks/xsdk).
- **Template:** `../xsyncthing` — same shape: portable C++23 core + thin `src/platform/{xsdk,posix}`, host build with
  unit/interop tests in CI, ImGui console UI, stock upstream web GUI served from the console, the same scripts.
- **Why not compile qBittorrent as-is:** it's Qt 6 (Core/Network/Sql/Gui) + libtorrent 2.0 on Boost. xsdk has no Qt.
  We port **libtorrent + Boost** (portable C++, BSD/Boost licensed) and write a **Qt-free qBittorrent app layer**
  that mirrors qBittorrent's `src/base/bittorrent` semantics and its WebUI API v2. Upstream qBittorrent is the
  behaviour reference; its WebUI (`src/webui/www`) ships unmodified.
- **Repo:** public `JuggyMcNutty/xqbittorrent`, **GPL-3.0** (compatible with qBittorrent GPL-2+, libtorrent BSD,
  wolfSSL GPL). README says unofficial, not affiliated with the qBittorrent project or Microsoft.
- **Decisions:** libtorrent+Boost port in forks (`libtorrent-xenon`, `boost-xenon`); stock WebUI + `/api/v2`;
  v1 = magnets/DHT/PEX/LSD, categories/tags/queueing/limits, RSS + auto-download, torrent creator; adding torrents via
  watch folder, `.torrent` file browser, magnet via XAM keyboard (and WebUI); long names shortened on FATX.

## Key findings
### xsdk (from `../xsyncthing/third_party/xsdk`: docs/PARITY.md, include/)
- GCC 15 `powerpc-xsdk-elf`, newlib, C++23 with exceptions/RTTI/threads/atomics/filesystem; `thread_local` emulated.
  ~512 MB RAM shared with the GPU; 1 MB default thread stacks.
- **Sockets:** IPv4 only; TCP/UDP, `poll`, `select` (only fds < 64!), `fcntl(O_NONBLOCK)`, `setsockopt`
  (`SO_REUSEADDR/KEEPALIVE/BROADCAST/RCVBUF/SNDBUF`), `getaddrinfo`, `getifaddrs` (one `eth0`), max 232 sockets
  (`xsdk_network_limits`). `SO_ERROR` emulated. **No** `pipe`/`socketpair`/`eventfd`/`ioctl`/`readv`/`writev`/
  `sendmsg`/`recvmsg`/signals/multicast. Binding 127.0.0.1 fails, but a 0.0.0.0 listener accepts loopback.
- **Files:** `hdd:`, `usb:`–`usb2:`; `pread/pwrite`, `ftruncate`, `fsync`, `statvfs`; `mmap` anonymous only (no file
  mappings). FATX: ≤42-char names; FAT32: ≤4 GB files; exFAT plugin (`plugins/exfat`) lifts both. An open file can't
  be renamed or removed.
- Foreground only; `xsdk_on_terminate` on Xbox Home. Ported libs: imgui-xenon, mbedtls-xenon, curl-xenon, SDL3.
### Reusable from xsyncthing (copy and rename namespace `xst` → `xqb`)
- `cmake/wolfssl.cmake`, `third_party/wolfssl-config/{user_settings.h,seed_xsdk.c}` — wolfSSL TLS 1.2/1.3 on xsdk.
- `src/api/http_server.{hpp,cpp}` — embedded HTTP/HTTPS server (WebUI); `src/net/http_client.*` — HTTP/1.1 client.
- `src/core/sha256.*`, `events.*`, `config.*` patterns; `src/platform/{platform.hpp,log_ring.cpp,progress.*}`,
  `src/platform/xsdk/{volume.cpp,console.cpp,addresses.cpp,progress_screen.cpp,platform.cpp}`,
  `src/platform/posix/*`; `src/main_xsdk.cpp`, `src/app.*`, `src/services.cpp` (service lifecycle).
- `src/ui/{console_ui,view}.*` — ImGui 720p, safe area, focus navigation, XAM keyboard, QR codes;
  `tools/ui_shots.cpp` (software-rendered screenshot tests driven by a simulated gamepad); `tools/xbdm.py`.
- `scripts/{bootstrap,build-xex,build-host,package}.sh`, `.github/workflows/ci.yml`, `docs/{BUILDING,INSTALL,
  CONSOLE_TESTING,COMPAT,ARCHITECTURE}.md` structure, `third_party/include/nlohmann` (JSON).

## Approach
### Engine: libtorrent-rasterbar 2.0.x on xsdk
- **boost-xenon** (header-only parts + Boost.System/Asio config; Boost 1.8x):
  - Asio on the **select reactor** with a patched **poll-based** backend (select can't take fds ≥ 64);
    `BOOST_ASIO_DISABLE_EPOLL/EVENTFD/SIGNAL_SET/SERIAL_PORT/LOCAL_SOCKETS`, `BOOST_ASIO_DISABLE_IPV6`-style guards.
  - Reactor interrupter: socket-pair interrupter patched to listen on `0.0.0.0:0` and connect to `127.0.0.1`.
  - Scatter/gather: `writev/readv/sendmsg/recvmsg` shims in a small `xqb_compat` lib (loop over buffers, or coalesce
    into one buffer) plus `sys/uio.h`, `net/if.h` gaps.
- **libtorrent-xenon** (2.0 branch):
  - `TORRENT_HAVE_MMAP=0` → posix disk I/O backend (pread/pwrite); IPv6 off; no `SO_BINDTODEVICE`, multicast-free
    LSD fallback (LSD uses multicast 239.192.152.143 → verify on console; if unsupported, LSD is reported disabled).
  - Crypto/TLS: wolfSSL with `OPENSSL_EXTRA` + `WOLFSSL_ASIO` (OpenSSL-compat API that Boost.Asio ssl and
    libtorrent's `TORRENT_USE_OPENSSL` path use) → HTTPS trackers, web seeds, SSL torrents. Stage 1 builds without
    TLS (libtorrent's built-in SHA-1/SHA-256) to de-risk.
  - Close files before rename/move (`file_pool` release in `move_storage`/`rename_file`) because of the open-file rule.
  - Conservative defaults for 512 MB: connections ≤ 200 (socket cap), disk cache/queue limits, `aio_threads` 2–4.
- **Filesystem rules** (FATX/FAT32/exFAT, reported per volume like xsyncthing's `volume.cpp`):
  - On FATX, files/dirs with names > 42 chars or illegal chars are renamed on add via libtorrent `rename_file` to
    `<first N chars>~<hash6>.<ext>`; the UI/WebUI show the original names.
  - Files > 4 GB on FAT32: refuse the location (or skip the file with priority 0) and show an error.

### qBittorrent app layer (`src/core`, Qt-free)
- `Session` wrapping `lt::session`: add (file/magnet/URL), pause/resume/recheck/reannounce/delete, move storage,
  file priorities, sequential/first-last pieces, super seeding, global/per-torrent/alt speed limits + scheduler,
  queueing, share ratio/seeding time limits and actions, categories (with save paths), tags, watch folders,
  auto torrent management, save-path/incomplete-path. State persisted as libtorrent resume data + qBittorrent's
  fields (category, tags, ratio limits…) in `hdd:\xqbittorrent\BT_backup\` (same layout as qBittorrent).
- `Preferences`: JSON config mirroring qBittorrent's `/api/v2/app/preferences` keys (one schema for UI + WebUI).
- `RSS`: feed manager + auto-downloader rules (qBittorrent's rule JSON format), XML via **pugixml**, HTTPS via the
  shared HTTP client.
- `TorrentCreator`: `lt::create_torrent` on a worker thread with progress.
- `Events`/sync: the `/api/v2/sync/maindata` incremental diff (rid-based), shared with the console UI.

### WebUI + API v2 (`src/api`)
- Reuse xsyncthing's HTTP server on port **8080**; serve stock `src/webui/www` from `game:\webui\`.
- Implement the API v2 subset the WebUI and common clients use: `auth/*`, `app/*` (version, preferences,
  defaultSavePath, buildInfo), `log/*`, `sync/maindata`, `sync/torrentPeers`, `transfer/*`, `torrents/*` (info,
  properties, trackers, webseeds, files, pieceStates, add, actions, categories, tags, rename, setLocation, …),
  `rss/*`, `torrentcreator/*`. `search/*` → stub returning "no plugins". Cookie SID auth, CSRF/host-header checks.

### Console UI (`src/ui`, ImGui, 10-foot)
- 720p, safe-area margins, big rows. LB/RB switch tabs: **All / Downloading / Seeding / Paused / Completed**,
  plus Categories/Tags filter. Each row: name, progress bar, ↓/↑ speed, ETA, ratio, state icon.
- A = details (General, Files with priority toggles, Trackers, Peers); X = pause/resume; Y = context menu
  (delete ± data, recheck, category, tags, move, sequential, limits); B = back; Start = main menu.
- Main menu: Add torrent (browse `.torrent` on hdd:/usb:, magnet via XAM keyboard, URL), RSS (feeds, rules),
  Create torrent, Settings (download paths, speed limits/alt, connections, DHT/PEX/LSD/encryption, queueing, WebUI
  on/off + credentials, watch folders), Log, About (IP/WebUI address + QR code of `http://<ip>:8080`).
- Footer: global ↓/↑ speed, DHT nodes, free space, button legend. UI reads the same in-process model as the API.

## Repo layout
```
xqbittorrent/
  README.md LICENSE(GPL-3.0) THIRD_PARTY_NOTICES.md CONTRIBUTING.md PLAN.md
  .github/workflows/ci.yml  CMakeLists.txt  cmake/{wolfssl,boost,libtorrent}.cmake
  third_party/  xsdk, imgui(-xenon), wolfssl, qrcodegen, boost-xenon, libtorrent-xenon, pugixml,
                include/nlohmann, qbittorrent-webui (pinned upstream, assets only), wolfssl-config/
  src/compat/   uio/readv/writev/sendmsg shims (xsdk only)
  src/core/     session, torrent, categories/tags, preferences, rss, creator, fs_rules, events
  src/api/      http_server, webui_api (api/v2)
  src/ui/       console_ui, screens, view
  src/platform/ xsdk/ posix/   src/main_xsdk.cpp src/main_host.cpp src/app.cpp
  tests/unit/ tests/interop/ (docker: stock qbittorrent-nox/transmission + opentracker) tests/console/
  tools/ ui_shots.cpp xbdm.py   scripts/ bootstrap.sh build-xex.sh build-host.sh package.sh
  docs/ ARCHITECTURE BUILDING INSTALL CONSOLE_TESTING COMPAT
```
Title ID `0x58514254` ("XQBT"); data in `hdd:\xqbittorrent\`; default downloads `hdd:\Downloads\`.

## Steps
### Phase 0: Repo and toolchain
- [x] `git init`; skeleton, LICENSE, README, `.gitmodules` (xsdk, imgui-xenon, wolfssl, qrcodegen, pugixml, …).
- [x] Copy scripts/CMake/CI from xsyncthing, rename; reuse the existing `~/xsdk-gcc` toolchain.
- [x] `gh repo create JuggyMcNutty/xqbittorrent --public`; topics (xbox360, qbittorrent, bittorrent, homebrew, xsdk).
- [x] Hello `.xex` builds and runs in Xenia/console.
### Phase 1: Boost + libtorrent port (biggest risk)
- [x] Fork `boost-xenon`: Asio poll reactor, loopback interrupter, config; build Asio echo test on console.
- [x] `src/compat` shims; fork `libtorrent-xenon`, build without TLS; console test `.xex`: download a torrent from a
      LAN seeder (static peer), then with tracker, then DHT magnet.
- [x] wolfSSL OpenSSL-compat build; HTTPS tracker + SSL check on console.
- [x] Measure throughput/memory on console; tune settings defaults.
### Phase 2: App layer (host-first)
- [x] Session, resume data, preferences, categories/tags, queueing/limits, watch folders, fs rules (FATX renames).
- [x] RSS + auto-downloader (pugixml), torrent creator.
- [x] Unit tests (fs name shortening, rule matching, maindata diff) + docker interop vs stock qbittorrent-nox.
### Phase 3: WebUI + API v2
- [x] HTTP server from xsyncthing, auth/SID, `sync/maindata`, then endpoint by endpoint; stock WebUI works in a browser
      against the host build; API conformance test against recorded qbittorrent-nox responses.
### Phase 4: Console platform + UI
- [x] Platform layer (volumes, terminate → save resume data, logs, addresses); Xenia smoke test.
- [x] Screens per the UI section; file browser; XAM keyboard; QR; ui_shots screenshot tests in CI.
### Phase 5: Hardening and release
- [x] Soak (many torrents, 200 peers, multi-GB on FATX/FAT32/exFAT), power-loss recovery (resume data), memory caps.
- [x] `docs/COMPAT.md` (supported vs qBittorrent: no IPv6, no search plugins, foreground only…); tag v0.1.0 with
      `.xex` + WebUI assets.

## Verification
- **Host CI:** unit tests; interop in docker — host build downloads from/seeds to stock qbittorrent-nox and
  transmission via local opentracker, magnet via DHT bootstrap node in the compose network, RSS from a local feed;
  WebUI API v2 tests (curl scripts + Python client `qbittorrent-api` against the host build); UI screenshots.
- **Console:** test `.xex` logs pass/fail to `game:\xqbittorrent_test.log` (Asio, libtorrent, wolfSSL); manual: add
  a magnet with the controller, download a Linux ISO to HDD (FATX long names) and USB exFAT, seed back to a PC,
  open the WebUI at `http://<xbox-ip>:8080` and use an *arr/nzb360 client.
- **Xenia Canary:** crash/UI smoke tests per milestone; real hardware decides.

## Risks
- Asio on xsdk (no pipes, select < 64 fds) — mitigated by poll reactor + loopback interrupter; spike first.
- LSD needs multicast — may be unsupported by XAM; probe in Phase 1.
- Memory (512 MB, shared GPU) with many torrents/peers — conservative defaults, soak tests.
- wolfSSL's OpenSSL compat with Boost.Asio ssl + libtorrent — fall back to HTTP-only trackers if it stalls.

## Status (2026-12-05, end of day)
All 16 steps are done on the host and in CI. On hardware (JTAG Jasper, 192.168.1.118, over XBDM): the hello title,
and every engine check (Asio, libtorrent 64 MB and 2.3 GB with a file past 2 GiB, wolfCrypt, TLS, HTTPS) pass, after
the fixes listed in RELEASE_NOTES.md. Not yet run on hardware: the app (`xqbittorrent.xex`: UI on a TV, WebUI from a
PC), a download from real peers (LAN seeder, public magnet), LSD (multicast), `xqb-soak.xex`. Loopback transfers run
at ~3 MB/s although disk, hashing and sockets each measure far faster (`xqb-bench.xex`): not yet explained.
docs/CONSOLE_TESTING.md has the checklist and the lessons; v0.1.0 doesn't run on hardware, v0.1.1 should follow the
app's first hardware run.
