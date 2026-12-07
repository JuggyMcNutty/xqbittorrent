# xqbittorrent

**qBittorrent for the Xbox 360.** xqbittorrent is a native homebrew title (`.xex`) for RGH/JTAG consoles: a full
BitTorrent client on the same engine as [qBittorrent](https://www.qbittorrent.org) (libtorrent-rasterbar), with a
controller-friendly console UI and a WebUI served from the console
([VueTorrent](https://github.com/VueTorrent/VueTorrent), on qBittorrent's API).

> **Unofficial.** xqbittorrent is an independent port. It is not affiliated with or endorsed by the qBittorrent
> project, and not affiliated with or endorsed by Microsoft. Xbox and Xbox 360 are trademarks of Microsoft.

![The console UI](docs/img/console/01-transfers.png)

## Status

**Alpha.** The engine runs on a real console: on a JTAG Jasper (kernel 17559), libtorrent seeds and downloads over
loopback to the internal HDD (a 2.3 GB torrent with one file past 2 GiB, byte for byte), and TLS reaches HTTPS
trackers with verified certificates. The app runs there too: the WebUI from a PC, downloads from a LAN seeder and
from real internet peers (a Debian ISO through the DHT), restarts from `BT_backup`, the controller UI on a TV. Everything is also tested on Linux in CI against stock qBittorrent.
[docs/CONSOLE_TESTING.md](docs/CONSOLE_TESTING.md) has the hardware results and what's left; [docs/COMPAT.md](docs/COMPAT.md)
what matches qBittorrent.

> **Use `main`, not v0.1.0, on a console.** v0.1.0 was released before the first hardware run and crashes at start
> there (fixed since: see RELEASE_NOTES.md). A v0.1.1 release is due once the app has run on hardware.

| Area | State |
|---|---|
| Boost.Asio and libtorrent 2.0 on xsdk ([boost-xenon](https://github.com/JuggyMcNutty/boost-xenon), [libtorrent-xenon](https://github.com/JuggyMcNutty/libtorrent-xenon)) | **on hardware:** Asio (90 clients), libtorrent 64 MB and 2.3 GB over loopback, wolfCrypt, TLS + HTTPS |
| Downloading/seeding with stock qBittorrent 5.3.1, both directions, FATX names | CI (`tests/interop/run.py`) |
| qBittorrent's model: states, BT_backup, categories, tags, queueing, limits, share limits, watched folders | done; unit tests |
| RSS with qBittorrent's auto-download rules; torrent creator | done; unit tests |
| WebUI API v2 (0 differences from stock qbittorrent-nox, call by call); VueTorrent and qBittorrent's own WebUI | CI (`api_check.py`; `vuetorrent_check.py`, `gui_check.py` in Chromium) |
| Recovery after power loss (SIGKILL mid-download, three times) | CI (`crash_check.py`) |
| Controller UI at 720p | done; rendered and driven by a simulated gamepad in CI; not yet seen on a TV |
| On a real console | engine checks, WebUI from a PC, LAN and internet downloads, restart, soak, controller UI on a TV ([list](docs/CONSOLE_TESTING.md)) |

## Goals for v1

- Download and seed torrents: `.torrent` files, magnet links, DHT, PEX, local peer discovery, HTTP(S) and UDP trackers
- qBittorrent's organisation: categories, tags, queueing, speed and share-ratio limits, watch folders
- RSS feeds with qBittorrent's auto-download rules; a torrent creator
- A 10-foot console UI driven by the controller (720p)
- qBittorrent's `/api/v2` at `http://<xbox-ip>:8080`, with VueTorrent as the WebUI, so browsers and remote apps work
- Storage on the internal HDD (FATX), USB drives (FAT32) and exFAT volumes

## How it works

qBittorrent is a Qt application, and there is no Qt for the console. Its engine, libtorrent-rasterbar, is portable
C++ on Boost.Asio, so xqbittorrent ports **libtorrent** and **Boost.Asio** to [xsdk](https://github.com/xenosworks/xsdk)
and puts a Qt-free application layer on top that mirrors qBittorrent's behaviour and its WebUI API.
Upstream qBittorrent is the behaviour reference.

The core is portable and also builds on Linux, where the unit and interop tests run in CI.

## Using it

- **On the TV:** LB/RB switch tabs (All, Downloading, Seeding, …), LT/RT the category; A opens a torrent, X stops or
  starts it, Y has the rest (delete, recheck, category, tags, move, limits). START opens the menu: add a `.torrent` from
  a drive, type a magnet link with the on-screen keyboard, RSS, create a torrent, settings, and About, which shows the
  WebUI's address, a QR code for it, and the login.
- **From a PC or phone:** the WebUI (VueTorrent) at `http://<xbox-ip>:8080/`. Apps that talk to qBittorrent
  (nzb360, qBitController, Sonarr/Radarr) connect the same way.
- **Watched folder:** drop `.torrent` files in it (over FTP, say) and they're added.

## Console limitations

- **Foreground only.** The title has to be running to download or seed.
- **IPv4 only.** The console's network stack has no IPv6.
- **No local peer discovery:** it needs multicast, which the console doesn't give titles.
- **FATX** (internal HDD) keeps names of at most 42 characters: longer names are shortened on disk
  (`<start>~<hash>.<ext>`); the UI and WebUI show the real names. Use exFAT to keep the real names on disk.
- **FAT32** can't hold files over 4 GB.
- **No search plugins** (they are Python upstream).
- **Limits:** 150 connections (XAM gives 232 sockets), a small file pool (xsdk has 32 descriptors), and libtorrent's
  buffers kept small for 512 MB of memory shared with the GPU.
- **Speed:** from a PC seeder on the LAN, 18-22 MB/s (SHA-256 limits v2 and hybrid torrents); from
  internet peers, 1.6 MB/s average and 5.9 MB/s peak on one public torrent (before TCP became the default). uTP is
  slow on the console, so peers are reached over TCP by default.

## Building

See [docs/BUILDING.md](docs/BUILDING.md). In short, on Linux:

```sh
git clone --recursive https://github.com/JuggyMcNutty/xqbittorrent
cd xqbittorrent
scripts/bootstrap.sh        # builds the xsdk GCC toolchain into ~/xsdk-gcc (takes a while)
scripts/build-xex.sh        # builds build-xsdk/xqbittorrent.xex
scripts/build-host.sh       # builds and tests the portable core on the host
```

## Layout

```
src/core/      session, torrents, categories/tags, preferences, RSS, torrent creator, filesystem rules
src/api/       HTTP server and the WebUI API v2
src/ui/        console UI
src/compat/    POSIX gaps filled for Boost.Asio and libtorrent on xsdk
src/platform/  xsdk (console) and posix (host) backends
assets/webui/  VueTorrent, the WebUI the console serves, unmodified
assets/qbt-webui/  qBittorrent's own WebUI, unmodified (the tests serve it)
tests/unit/    host unit tests      tests/interop/  against stock qbittorrent-nox      tests/console/  console titles
tests/checks/  checks shared by the unit tests and the console test title
tools/         xbdm.py (run titles on a console), ui_shots, soak, xqb-peer
results/       logs from console runs
```

## Licence

GPL-3.0-or-later. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
