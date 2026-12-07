# Unreleased (on `main`)

Fixes from the first runs on a console (JTAG Jasper, kernel 17559). **v0.1.0 doesn't work on hardware:** it crashes at
start (libtorrent's local peer discovery parses an IPv6 address, which xsdk's `inet_pton` refused). On `main`:

- IPv6 address text parsed and printed (`src/compat/inet.c`); the crash is gone
- titles ask XAM for 200 TCP + 32 UDP sockets (they got the default 32)
- Boost.Asio waits on more than 64 sockets (XAM's select's limit) in chunks
- libtorrent listens on 0.0.0.0 (XAM binds no single address)
- incoming data no longer lost after handshakes (XAM's `MSG_PEEK` consumes data; FIONREAD answers 0)
- large files 20 times faster: libtorrent keeps files open (reopening a big FATX file and seeking far costs 24-48 ms)
- the console no longer dies as the app stops after the DHT has run: xsdk freed a thread's thread_local storage before
  running its destructors (fixed in xsdk)
- local peer discovery is off on the console (XAM gives no multicast); the settings no longer offer it
- downloads four to eight times as fast: peers are reached over TCP by default on the console (uTP costs a call into
  XAM per packet and backs off from the console's slow draining), and disk writes and piece hashing each run on a
  thread of their own; 18-22 MB/s from a LAN seeder (v1 22, v2 21, hybrid 18), up from 2.5-5
- the WebUI's socket buffer sizes are applied (they were ignored); `perf_log` logs where a transfer's time goes
- torrents survive a restart on the internal HDD: resume data, libtorrent's part files and RSS articles were named
  past FATX's 42 bytes and never written

With these, the engine checks pass on hardware: a 2.3 GB torrent with a file past 2 GiB over loopback, wolfCrypt,
TLS and HTTPS. The app runs on hardware: the WebUI from a PC browser, downloads from a LAN seeder (18-22 MB/s) and from
real internet peers (a Debian ISO by HTTPS URL, through the DHT), a restart from `BT_backup`, shutdown from the WebUI,
the controller UI on a TV, the soak test.

# xqbittorrent v0.1.0 (alpha)

The first build of xqbittorrent: qBittorrent for the Xbox 360, as a native `.xex` for RGH/JTAG consoles, on the same
engine as qBittorrent (libtorrent 2.0) with qBittorrent's own WebUI and a controller UI for the TV.

> **Doesn't run on a console:** this release was made before any hardware run, and crashes at start there. Use
> `main` (above) until v0.1.1.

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
