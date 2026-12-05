# xqbittorrent v0.1.0 (alpha)

The first build of xqbittorrent: qBittorrent for the Xbox 360, as a native `.xex` for RGH/JTAG consoles, on the same
engine as qBittorrent (libtorrent 2.0) with qBittorrent's own WebUI and a controller UI for the TV.

> **Not yet run on a console.** This release is built for the console and tested on Linux in CI, including the
> console's own networking and file code paths, against stock qBittorrent 5.3.1. Please report what happens on yours
> (the log is `xqbittorrent.log` beside the `.xex`). `xqb-console-test.xex` in the zip checks the engine on hardware.

**Install:** unzip `xqbittorrent-v0.1.0.zip`, copy the `xqbittorrent` folder to the console, and launch
`xqbittorrent.xex`. START > About shows the WebUI's address and its temporary password.

## What's in it

- **Torrents:** `.torrent` files, magnet links, DHT, PeX, local discovery, HTTP/HTTPS/UDP trackers, web seeds, uTP,
  encryption, v1/v2/hybrid torrents
- **qBittorrent's organisation:** categories, tags, queueing, speed and alternative limits with a scheduler, share
  limits, watched folders, an incomplete-files folder, RSS with qBittorrent's auto-download rules, a torrent creator
- **The stock qBittorrent WebUI** at `http://<xbox-ip>:8080/`, and its API for phone apps and the *arr apps
- **A controller UI:** transfer list with tabs and categories, torrent details (files with priorities, trackers,
  peers), actions, a `.torrent` file browser, magnet entry with the on-screen keyboard, RSS, settings, log, About with
  a QR code for the WebUI
- **Storage:** the internal HDD (FATX: long names shortened on disk, real names shown), FAT32 and exFAT USB drives,
  files past 2 GB
- **Recovery after power loss:** resume data in qBittorrent's `BT_backup` format

## Known limits

IPv4 only; no search plugins; foreground only; up to 150 connections. See `docs/COMPAT.md` in the repository.
