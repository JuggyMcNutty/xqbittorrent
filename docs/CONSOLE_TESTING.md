# Console testing

Real hardware decides; Xenia Canary is for crash and UI smoke tests.

## Titles

- `xqb-hello.xex` — Phase 0: logo, cleared screen, Back to quit.
- `xqb-console-test.xex` — the engine checks (Asio, libtorrent, wolfSSL). Writes `PASS`/`FAIL` lines to
  `xqb-console-test.log` beside the `.xex`.
- `xqb-bench.xex` — timings: hashing, HDD files (including a 2.5 GB one), loopback sockets. Needs 2.6 GB free.
- `xqb-soak.xex` — many torrents over loopback, memory watched, restart from `BT_backup` (`soak.txt`: "<torrents>
  <MB each>", default 40 × 16).
- `xqbittorrent.xex` — the app; logs to `xqbittorrent.log` beside the `.xex`.

## What xqb-console-test checks

| # | Check | Host equivalent |
|---|---|---|
| 1 | Boost.Asio: 100 loopback echo clients, timers, cross-thread posts (poll-backed reactor, loopback interrupter) | `asio_echo_100_clients` in both unit-test binaries |
| 2 | libtorrent: 64 MB, then 2.3 GB (one file past 2 GiB) seeded and downloaded over loopback to `hdd:`, byte-compared, then deleted; reports MB/s and memory | `libtorrent_loopback_transfer_8mb` (also in `xqb_unit_tests_fd`, with the open-file cache) |
| 3 | wolfCrypt's suite; TLS loopback through Boost.Asio ssl; HTTPS GET to torrent.ubuntu.com verified against `cacert.pem` | `tls_*` (`XQB_NETWORK_TESTS=1` for the real one) |
| 4 | With `seed.txt` (magnet or `game:/x.torrent`, then optional `ip:port`): a real download with DHT, LSD, trackers | — |

Copy `cacert.pem` beside the `.xex` for check 3. `skip-big.txt` skips the 2.3 GB transfer (about 13 minutes, needs
4.6 GB free on `hdd:`; it fails with a message if there isn't), `skip-wolfcrypt.txt` the wolfCrypt suite (about
100 s). Files beside the `.xex` stay there between runs: remove skip files you no longer want
(`python3 tools/xbdm.py rm 'Hdd:\Apps\xqbt-test\skip-big.txt'`).

## Results on hardware (JTAG Jasper, kernel 17559, 2026-12-05)

Logs in `results/2026-12-05-console/`.

- [x] `xqb-hello.xex`: 720p, first frame correct
- [x] `xqb-console-test.xex`: Asio (90 loopback clients), libtorrent 64 MB (2.8 MB/s) and 2.3 GB with one file past
      2 GiB (3.1 MB/s), both compared byte for byte; wolfCrypt's suite (101 s); TLS loopback and a verified HTTPS GET
- [x] `xqb-bench.xex`: SHA-1 135 MB/s (kernel 155), SHA-256 41 MB/s, HDD 75 MB/s write / 145 MB/s read, loopback TCP
      102 MB/s. On FATX, opening a big file and seeking far costs 24-48 ms past 1 GB, hence libtorrent-xenon's
      open-file cache (the 2.3 GB transfer went from 0.16 to 3.1 MB/s)
- [ ] check 4 against a PC seeding on the LAN (`seed.txt`), then a public magnet (DHT). Not run: it needs a seeder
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
python3 tools/xbdm.py run build-xsdk/xqb-hello.xex 'Hdd:\Apps\xqbt-test' --no-autoexit --no-wait   # stays up: Back quits
python3 tools/xbdm.py run build-xsdk/xqb-console-test.xex 'Hdd:\Apps\xqbt-test' --extra assets/cacert.pem --timeout 2400
python3 tools/xbdm.py run build-xsdk/xqb-bench.xex 'Hdd:\Apps\xqbt-test' --timeout 900
python3 tools/xbdm.py run build-xsdk/xqbittorrent.xex 'Hdd:\Apps\xqbittorrent' --extra assets/cacert.pem --timeout 120
python3 tools/xbdm.py rmtree 'Hdd:\xqbt-test'      # what the tests leave on hdd:, if a run was cut short
```

`xqbittorrent.xex` also needs its `webui/` folder beside it for the WebUI (use `scripts/package.sh`'s zip, or
`xbdm.py putdir`).

- It waits for the console to sit on the dashboard before copying or launching. Launching while the console is still
  booting (`lhelper.xex` running) hung it once.
- It drops an `autoexit.txt` beside the `.xex`. When that file is there, `xqbittorrent.xex` ends by itself after
  300 frames, so its log closes and can be fetched. A running title keeps its log locked: XBDM answers
  `414- access denied`.
- It exits 0 if the log ends without any `FAIL` line.

Results are kept in `results/<date>-console/`.

## Lessons from the first hardware runs

- **XAM's `MSG_PEEK` consumes data.** Never peek: `ioctl(FIONREAD)` in `src/compat` answers 0.
- **A title gets XAM's default 32 sockets** unless it defines `xsdk_network_limits` in a file it links for sure
  (it's in `src/platform/xsdk/platform.cpp`).
- **XAM's select takes 64 sockets a call**, and xsdk's `poll` sits on it: boost-xenon's reactor polls in chunks.
- **XAM binds only 0.0.0.0**, not even the console's own address.
- **Reopening a big FATX file costs more the further in you seek** (24–48 ms past 1 GB): keep files open.
- **xsdk's log lines are cut at 512 bytes**; long reports are logged line by line.
- **The HDD fills up:** tests delete what they write; check `drivefreespace` (see `tools/xbdm.py`) after a cut-short
  run.
- **A long test outlives a short wait:** a title's log stays locked while it runs; `xbdm.py run --timeout` must cover
  the whole run, or wait again with `xbdm.wait_for_log`.
