# xqbittorrent

**qBittorrent for the Xbox 360.** A native homebrew app for RGH/JTAG consoles: a full BitTorrent client on
qBittorrent's engine (libtorrent), with a controller UI for the TV and a WebUI
([VueTorrent](https://github.com/VueTorrent/VueTorrent)) for your phone or PC.

> Unofficial. Not affiliated with the qBittorrent project or Microsoft.

| On the TV | From a browser |
|---|---|
| ![The console UI](docs/img/console/01-transfers.png) | ![VueTorrent](docs/img/webui-vuetorrent.png) |

## Features

- Torrent files, magnet links, DHT, PeX, HTTP/HTTPS/UDP trackers, v1/v2/hybrid torrents
- qBittorrent's categories, tags, queueing, speed and share limits, watched folders, RSS auto-download, torrent creator
- qBittorrent's WebUI API, so VueTorrent, nzb360, qBitController and Sonarr/Radarr all work
- Downloads to the internal HDD or USB drives (FAT32, exFAT); about 22 MB/s over a USB gigabit adapter, near the
  built-in port's 11 MB/s without one

## Install

1. Download `xqbittorrent-<version>.zip` from [Releases](https://github.com/JuggyMcNutty/xqbittorrent/releases).
2. Copy the `xqbittorrent` folder to the console, for example `Hdd:\Apps\xqbittorrent`.
3. Launch `xqbittorrent.xex`. **START > About** shows the WebUI address (with a QR code) and its password.

Controls and the rest are in [docs/INSTALL.md](docs/INSTALL.md).

## Limitations

- Torrents only run while the app is open; the Xbox 360 has no background apps.
- IPv4 only, no local peer discovery, no search plugins.
- The internal HDD (FATX) holds names of up to 42 characters, so longer ones are shortened on disk (the UI shows the
  real names). FATX and FAT32 can't hold files over 4 GB; exFAT USB drives have neither limit.

More in [docs/COMPAT.md](docs/COMPAT.md).

## Building

```sh
git clone --recursive https://github.com/JuggyMcNutty/xqbittorrent
cd xqbittorrent
scripts/bootstrap.sh    # the xsdk toolchain, once (takes a while)
scripts/build-xex.sh    # build-xsdk/xqbittorrent.xex
scripts/build-host.sh   # the portable core on Linux, with its tests
```

See [docs/BUILDING.md](docs/BUILDING.md). How it's put together is in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md),
and hardware test results in [docs/CONSOLE_TESTING.md](docs/CONSOLE_TESTING.md).

## Licence

GPL-3.0-or-later. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
