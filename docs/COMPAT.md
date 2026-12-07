# Compatibility with qBittorrent

xqbittorrent follows qBittorrent 5.3.1 (the release its WebUI comes from) on libtorrent-rasterbar 2.0.16. This page
lists what matches, what differs and why. "Checked" means a test in this repository covers it; see the last column.

## Engine

| | State | Checked by |
|---|---|---|
| Downloading and seeding with stock qBittorrent, both directions | Same engine (libtorrent 2.0) | `tests/interop/run.py` (CI) |
| v1, v2 and hybrid torrents; magnet links; bare info hashes | Yes | `torrents/add` in `tests/interop/api_check.py` |
| DHT, PeX, trackers (HTTP, HTTPS, UDP), web seeds | Yes | HTTPS: `tls_https_get_real_tracker` |
| Local peer discovery | Host yes; console no: XAM gives titles no multicast (joining the group fails, "Protocol not available"), so it stays off there and the console's settings don't offer it | — |
| uTP, encryption (prefer / require / off), proxies (HTTP, SOCKS4/5) | Yes, from the preferences | — |
| UPnP / NAT-PMP port forwarding | Yes. On the console NAT-PMP finds no gateway (XAM doesn't give its address), so only UPnP can forward | — |
| SSL torrents | Built in (wolfSSL), untested | — |
| I2P | No (left out of the build) | — |
| IPv6 | No: the console's network stack has none | — |
| Client ID | `-XQxyz0-`, user agent `xqbittorrent/x.y.z` (it doesn't claim to be qBittorrent) | — |

## qBittorrent's model

| | State | Checked by |
|---|---|---|
| Torrent states as the API names them (`downloading`, `stalledUP`, `queuedDL`, `checkingResumeData`, …) | Yes, by qBittorrent's rules | `tests/unit/test_session.cpp` |
| Torrent IDs (`hash`): the v2 hash cut to 40 hex digits for v2/hybrid torrents, else v1 | Yes | `api_check.py` |
| Resume data in `BT_backup/<id>.fastresume` + `.torrent`, with `qBt-*` keys | Yes; the files are qBittorrent's format | `session_resume_data_survives_a_restart` |
| Recovery after power loss | Yes: resume data every 5 minutes and on exit; anything newer is rechecked | `tests/interop/crash_check.py` (CI) |
| Categories (`categories.json`, save paths, automatic torrent management) and tags | Yes | unit tests, `api_check.py` |
| Queueing, speed limits, alternative limits and their scheduler | Yes | — |
| Share limits (ratio, seeding time, inactive time; stop / remove / remove with files / super seed) | Yes | — |
| Incomplete-files folder, add stopped, stop conditions, content layout, add to top of queue | Yes | — |
| Watched folders (`.torrent` and `.magnet`) | Yes; a file is taken once its size holds still for 5 s, then renamed `.added` / `.failed` | `session_watch_folder_adds_torrents` |
| RSS feeds and qBittorrent's auto-download rules (wildcards, regex, episode filters, smart filter, repacks) | Yes, with upstream's matching | `tests/unit/test_rss.cpp` |
| Torrent creator | Yes | `creator_makes_a_torrent` |
| Search | No: the plugins are Python. The API answers as an install with none | — |
| Mail notifications, run external program, DynDNS, file log | No (stored for the options dialog only) | — |
| IP filter files | No | — |

## WebUI and API v2

The WebUI is [VueTorrent](https://github.com/VueTorrent/VueTorrent) (v2.38.0, its release build, unmodified), served
from `webui/` beside the `.xex` at `http://<console>:8080/` the way qBittorrent serves an alternative WebUI (no content
security policy; its files as they are). Of the 93 `/api/v2` endpoints it calls, every one is answered (search as an
install with no plugins). `tests/interop/vuetorrent_check.py` logs in to it in headless Chromium from the release
zip's layout, sees a torrent and its files, and opens the settings; `tools/hw_app.py` does the same against the
console. qBittorrent's own WebUI (`assets/qbt-webui`) still works as the alternative WebUI: `tests/interop/gui_check.py`
drives it. `tests/interop/api_check.py` makes the same API calls of xqbittorrent and of stock qbittorrent-nox and
compares the answers (status codes, content types, every JSON key and its type): 0 differences. All run in CI.

- Logins as qBittorrent's: the password stored as PBKDF2-SHA512 in qBittorrent's format; until one is set, a temporary
  one is made at each start and shown on the console's About screen (and in the log), as qBittorrent 4.6+ does.
- `QBT_SID_<port>` cookie sessions, API keys (`Authorization: Bearer`), the host-header, CSRF and clickjacking
  protections, bans after failed logins.
- VueTorrent ships its own translations; qBittorrent's own WebUI, when used, is English only.
- Per-torrent SSL parameters (`torrents/SSLParameters`, `setSSLParameters`, qBittorrent 5.1) are kept in the resume
  data as qBittorrent's `qBt-ssl*` keys.
- `app/version` answers `v5.3.1` so clients that check versions (the *arr apps, nzb360) treat it as that qBittorrent;
  `app/buildInfo` says what it really is.
- `torrents/fetchMetadata` (the add dialog's file list for a magnet link) answers "pending" without fetching:
  magnets are added without choosing files first. `torrents/pieceAvailability` and `log/peers` answer empty.

## Storage on the console

| Volume | Names | Largest file |
|---|---|---|
| Internal HDD (FATX) | 42 bytes from FATX's character set. Longer names are stored as `<start>~<6 hex>.<ext>` and others' characters as `_`; the UI and WebUI show the real names (`fs_rules`, kept in resume data as `xqb-displayNames`). Peers see the torrent's names as usual | 4 GB: bigger files are skipped (priority 0) with a log message |
| USB, FAT32 | 255 characters, not `"*:<>?\|` | 4 GB, as above |
| exFAT (USB, or a reformatted HDD through xsdk's plugin) | 255 characters | No limit |

libtorrent reads and writes through the kernel's 64-bit file calls (newlib's `off_t` is 32 bits on xsdk), so files past
2 GB work: on hardware, `xqb-console-test.xex` downloaded a 2.3 GB torrent whose second file is 2.24 GiB, byte for
byte. Files stay open between reads and writes (libtorrent-xenon's open-file cache, `file_pool_size`, 8 by default):
on FATX, reopening a big file and seeking far into it costs 24–48 ms past 1 GB, which made large torrents 20 times
slower. Cached files are closed before a move, rename or delete, which the console can't do to an open file.

## Limits on the console

- **Foreground only.** Torrents run while the title is open; the dashboard stops them (resume data is saved).
- **Sockets:** XAM gives 200 TCP and 32 UDP sockets; the defaults are 150 connections in all, 60 per torrent.
- **Files:** xsdk has 32 descriptors for the whole title; libtorrent's file pool is 8.
- **Memory:** 512 MB shared with the GPU. Defaults keep libtorrent's buffers small (2 MB disk queue, 1000-entry alert
  queue and peer lists), and adding a torrent is refused under 48 MB free. The host soak (150 torrents) peaks at about
  115 MB; the console's own figure comes from `xqb-soak.xex`.
- **Performance** (`xqb-bench.xex`, Jasper): SHA-1 135 MB/s (the kernel's `XeCryptSha` 155), SHA-256 41 MB/s, HDD
  75 MB/s sequential write and 145 MB/s read, loopback TCP 102 MB/s. A loopback transfer (seed and download in one
  title) runs at about 3 MB/s, well below all of these: why is still open. The network is 100 Mbit/s.

## What still needs a console

See [CONSOLE_TESTING.md](CONSOLE_TESTING.md): the engine checks pass on hardware; the app itself, downloads from real
peers, local peer discovery, the soak and the speed are still to do.
