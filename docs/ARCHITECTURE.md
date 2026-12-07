# Architecture

## Why a port

qBittorrent is a Qt application, and there is no Qt for the console. Its engine, libtorrent-rasterbar, is portable C++
on Boost.Asio, so xqbittorrent ports libtorrent ([libtorrent-xenon](https://github.com/JuggyMcNutty/libtorrent-xenon))
and Boost.Asio ([boost-xenon](https://github.com/JuggyMcNutty/boost-xenon)) to
[xsdk](https://github.com/xenosworks/xsdk) and puts a Qt-free application layer on top that mirrors qBittorrent's behaviour and its WebUI API. Upstream
qBittorrent is the behaviour reference. The core is portable and also builds on Linux, where the unit and interop
tests run in CI.

## Layout

```
src/core/          session, torrents, categories/tags, preferences, RSS, torrent creator, filesystem rules
src/api/           HTTP server and the WebUI API v2
src/ui/            console UI
src/compat/        POSIX gaps filled for Boost.Asio and libtorrent on xsdk
src/platform/      xsdk (console) and posix (host) backends
assets/webui/      VueTorrent, the WebUI the console serves, unmodified
assets/qbt-webui/  qBittorrent's own WebUI, unmodified (the tests serve it)
tests/unit/        host unit tests
tests/interop/     against stock qbittorrent-nox, and the WebUIs in headless Chromium
tests/console/     console titles (engine checks, bench, soak)
tests/checks/      checks shared by the unit tests and the console test title
tools/             xbdm.py (run titles on a console), hw_app.py and perf_run.py (drive the app on a console),
                   ui_shots, soak, xqb-peer
results/           logs from console runs
```

## Pieces

```
+-----------------------------+   +--------------------------------+
| Console UI (src/ui, ImGui)  |   | WebUI (VueTorrent)             |
+--------------+--------------+   +---------------+----------------+
               |  in-process                      | HTTP(S) :8080, /api/v2
               v                                  v
        +------+----------------------------------+------+
        |  App layer (src/core): Session, torrents,       |<--- WebUI API (src/api)
        |  categories/tags, preferences, RSS, creator     |
        +------+-----------------------------+------------+
               |                             |
        libtorrent-rasterbar 2.0        HTTP client + wolfSSL
        (Boost.Asio, posix disk I/O)    (RSS, .torrent URLs)
               |                             |
        +------+-----------------------------+------------+
        |  Platform (src/platform/{xsdk,posix}),           |
        |  src/compat (POSIX gaps on xsdk)                 |
        +-------------------------------------------------+
```

- **One source of truth.** The console UI and the WebUI API both read and change the same in-process Session.
- **Portable core.** Everything above the platform layer builds on the Linux host, so it's tested there against
  stock qBittorrent (`tests/interop`). The console's own code paths (the reactor, the open-file cache) build on the
  host too, behind switches (`BOOST_ASIO_XSDK_REACTOR_ON_HOST`, `TORRENT_FD_FILE_POINTER`), and have test binaries.
- **Console constraints** are handled in `src/compat`, the libtorrent/Boost ports and the filesystem rules
  (`src/core/fs_rules`): IPv4 only, no pipes, `select` limited to 64 sockets, no file mappings, FATX's 42-character
  names, no rename of open files, foreground only, 32 file descriptors, 32-bit `off_t`.

## Where things are

| | |
|---|---|
| `src/app.*` | starts and stops everything; `main_xsdk.cpp` (console, with the UI) and `main_host.cpp` (headless) |
| `src/core/session.*` | qBittorrent's torrent model on libtorrent: states, `BT_backup`, categories, tags, limits, watched folders |
| `src/core/preferences.*` | `/api/v2/app/preferences`' keys and defaults, saved as `preferences.json` |
| `src/core/engine_settings.*` | libtorrent's settings sized for the console |
| `src/core/fs_rules.*` | FATX/FAT32/exFAT name and size rules; `src/platform/xsdk/volume.cpp` asks the kernel which a path is on |
| `src/core/rss.*`, `creator.*` | RSS + auto-download rules; the torrent creator |
| `src/api/webui.*` | the WebUI server and every `/api/v2` endpoint; `http_server.*` underneath |
| `src/ui/` | the console UI (`console_ui`) and what it shows (`view`) |
| `src/compat/` | POSIX names and calls xsdk lacks |
| `tests/checks/` | the engine checks run both by the host unit tests and by `xqb-console-test.xex` |
