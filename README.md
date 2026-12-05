# xqbittorrent

**qBittorrent for the Xbox 360.** xqbittorrent is a native homebrew title (`.xex`) for RGH/JTAG consoles: a full
BitTorrent client on the same engine as [qBittorrent](https://www.qbittorrent.org) (libtorrent-rasterbar), with a
controller-friendly console UI and qBittorrent's own WebUI served from the console.

> **Unofficial.** xqbittorrent is an independent port. It is not affiliated with or endorsed by the qBittorrent
> project, and not affiliated with or endorsed by Microsoft. Xbox and Xbox 360 are trademarks of Microsoft.

## Status

**Pre-alpha, under construction.** See [PLAN.md](PLAN.md).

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

## Console limitations

- **Foreground only.** The title has to be running to download or seed.
- **IPv4 only.** The console's network stack has no IPv6.
- **FATX** (internal HDD) keeps names of at most 42 characters: longer names are shortened on disk
  (`<start>~<hash>.<ext>`); the UI and WebUI show the real names. Use exFAT to keep the real names on disk.
- **FAT32** can't hold files over 4 GB.
- **No search plugins** (they are Python upstream).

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
