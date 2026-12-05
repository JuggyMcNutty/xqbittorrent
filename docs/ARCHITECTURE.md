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
  stock qBittorrent and Transmission.
- **Console constraints** are handled in `src/compat`, the libtorrent/Boost ports and the filesystem rules
  (`src/core/fs_rules`): IPv4 only, no pipes, `select` limited to 64 sockets, no file mappings, FATX's 42-character
  names, no rename of open files, foreground only.
