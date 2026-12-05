# Architecture

```
+-----------------------------+   +--------------------------------+
| Console UI (src/ui, ImGui)  |   | qBittorrent WebUI (stock)      |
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
