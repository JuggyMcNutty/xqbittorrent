# xqbittorrent

**qBittorrent for the Xbox 360.** xqbittorrent is a native homebrew title (`.xex`) for RGH/JTAG consoles: a full
BitTorrent client on the same engine as [qBittorrent](https://www.qbittorrent.org) (libtorrent-rasterbar), with a
controller-friendly console UI and qBittorrent's own WebUI served from the console.

> **Unofficial.** xqbittorrent is an independent port. It is not affiliated with or endorsed by the qBittorrent
> project, and not affiliated with or endorsed by Microsoft. Xbox and Xbox 360 are trademarks of Microsoft.

![The console UI](docs/img/console/01-transfers.png)

## Status

**Alpha, not yet run on hardware.** Everything is built for the console and tested on the Linux host, including the
console's own networking code paths, against stock qBittorrent in CI. The console titles still have to be run on a
JTAG/RGH console ([docs/CONSOLE_TESTING.md](docs/CONSOLE_TESTING.md)). See [docs/COMPAT.md](docs/COMPAT.md) for what
matches qBittorrent.

| Area | State |
|---|---|
| Boost.Asio and libtorrent 2.0 on xsdk ([boost-xenon](https://github.com/JuggyMcNutty/boost-xenon), [libtorrent-xenon](https://github.com/JuggyMcNutty/libtorrent-xenon)) | built for the console; console reactor tested on the host |
| Downloading/seeding with stock qBittorrent 5.3.1, both directions, FATX names | CI (`tests/interop/run.py`) |
| qBittorrent's model: states, BT_backup, categories, tags, queueing, limits, share limits, watched folders | done; unit tests |
| RSS with qBittorrent's auto-download rules; torrent creator | done; unit tests |
| Stock WebUI + API v2 (0 differences from stock qbittorrent-nox, call by call) | CI (`api_check.py`, `gui_check.py` in Chromium) |
| Recovery after power loss (SIGKILL mid-download, three times) | CI (`crash_check.py`) |
| Controller UI at 720p | done; rendered and driven by a simulated gamepad in CI |
| On a real console | pending |

## Goals for v1

- Download and seed torrents: `.torrent` files, magnet links, DHT, PEX, local peer discovery, HTTP(S) and UDP trackers
- qBittorrent's organisation: categories, tags, queueing, speed and share-ratio limits, watch folders
- RSS feeds with qBittorrent's auto-download rules; a torrent creator
- A 10-foot console UI driven by the controller (720p)
- qBittorrent's stock WebUI and its `/api/v2` at `http://<xbox-ip>:8080`, so browsers and remote apps work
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
- **From a PC or phone:** the WebUI at `http://<xbox-ip>:8080/`, as qBittorrent's. Apps that talk to qBittorrent
  (nzb360, qBitController, Sonarr/Radarr) connect the same way.
- **Watched folder:** drop `.torrent` files in it (over FTP, say) and they're added.

## Console limitations

- **Foreground only.** The title has to be running to download or seed.
- **IPv4 only.** The console's network stack has no IPv6.
- **FATX** (internal HDD) keeps names of at most 42 characters: longer names are shortened on disk
  (`<start>~<hash>.<ext>`); the UI and WebUI show the real names. Use exFAT to keep the real names on disk.
- **FAT32** can't hold files over 4 GB.
- **No search plugins** (they are Python upstream).
- **Limits:** 150 connections (XAM gives 232 sockets), a small file pool (xsdk has 32 descriptors), and libtorrent's
  buffers kept small for 512 MB of memory shared with the GPU.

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
assets/webui/  qBittorrent's WebUI, unmodified
```

## Licence

GPL-3.0-or-later. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
