# Console testing

Real hardware decides; Xenia Canary is for crash and UI smoke tests.

## Titles

- `xqb-hello.xex` — Phase 0: logo, cleared screen, Back to quit.
- `xqb-console-test.xex` — the engine checks (Asio, libtorrent, wolfSSL). Writes `PASS`/`FAIL` lines to
  `xqb-console-test.log` beside the `.xex`.
- `xqbittorrent.xex` — the app; logs to `xqbittorrent.log` beside the `.xex`.

## What xqb-console-test checks

| # | Check | Host equivalent |
|---|---|---|
| 1 | Boost.Asio: 100 loopback echo clients, timers, cross-thread posts (poll-backed reactor, loopback interrupter) | `asio_echo_100_clients` in both unit-test binaries |
| 2 | libtorrent: 64 MB and 3 GB seeded and downloaded over loopback to `hdd:`, byte-compared; reports MB/s and memory | `libtorrent_loopback_transfer_8mb` |
| 3 | wolfCrypt's suite; TLS loopback through Boost.Asio ssl; HTTPS GET to torrent.ubuntu.com verified against `cacert.pem` | `tls_*` (`XQB_NETWORK_TESTS=1` for the real one) |
| 4 | With `seed.txt` (magnet or `game:/x.torrent`, then optional `ip:port`): a real download with DHT, LSD, trackers | — |

Copy `cacert.pem` beside the `.xex` for check 3. `skip-big.txt` skips the 3 GB transfer, `skip-wolfcrypt.txt` the
wolfCrypt suite.

## Results on hardware (JTAG Jasper, kernel 17559, 2026-12-05)

Logs in `results/2026-12-05-console/`.

- [x] `xqb-hello.xex`: 720p, first frame correct
- [x] `xqb-console-test.xex`: Asio (90 loopback clients), libtorrent 64 MB (2.8 MB/s) and 2.3 GB with one file past
      2 GiB (3.1 MB/s), both compared byte for byte; wolfCrypt's suite (101 s); TLS loopback and a verified HTTPS GET
- [x] `xqb-bench.xex`: SHA-1 135 MB/s (kernel 155), SHA-256 41 MB/s, HDD 75 MB/s write / 145 MB/s read, loopback TCP
      102 MB/s. On FATX, opening a big file and seeking far costs 24-48 ms past 1 GB, hence libtorrent-xenon's
      open-file cache (the 2.3 GB transfer went from 0.16 to 3.1 MB/s)
- [ ] check 4 against a PC seeding on the LAN, then a public magnet (DHT)
- [ ] LSD: whether XAM delivers multicast (239.192.152.143:6771)
- [ ] `xqb-soak.xex`
- [ ] `xqbittorrent.xex`: the controller UI, and the WebUI from a PC browser
- [ ] why loopback transfers top out near 3 MB/s when disk, hashing and sockets are each far faster

Fixed on hardware: IPv6 text parsing (LSD crashed at start), the title's socket limits (it got XAM's default 32),
`poll` over more than 64 sockets (XAM's select's limit), listening on 0.0.0.0 only, FIONREAD (XAM's MSG_PEEK
consumes the data), the open-file cache.

## Running over XBDM (JTAG/RGH with the debug monitor)

`tools/xbdm.py` copies a title over, launches it, waits for its log to finish and prints the log:

```sh
export XBDM_HOST=192.168.1.118
python3 tools/xbdm.py info
python3 tools/xbdm.py run build-xsdk/xqbittorrent.xex 'Hdd:\Apps\xqbittorrent' --timeout 120
python3 tools/xbdm.py run build-xsdk/xqb-console-test.xex 'Hdd:\Apps\xqbt-test' --extra seed.txt --timeout 300
```

- It waits for the console to sit on the dashboard before copying or launching. Launching while the console is still
  booting (`lhelper.xex` running) hung it once.
- It drops an `autoexit.txt` beside the `.xex`. When that file is there, `xqbittorrent.xex` ends by itself after
  300 frames, so its log closes and can be fetched. A running title keeps its log locked: XBDM answers
  `414- access denied`.
- It exits 0 if the log ends without any `FAIL` line.

Results are kept in `results/<date>-console/`.
