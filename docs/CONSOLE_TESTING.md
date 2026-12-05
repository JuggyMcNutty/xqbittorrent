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

## Pending on hardware

These were built and pass on the host (both reactors), but haven't run on a console yet:

- [ ] `xqb-hello.xex` shows the splash and a cleared screen (Phase 0)
- [ ] `xqb-console-test.xex` checks 1–3 pass; record MB/s and free memory from check 2
- [ ] check 4 against a PC seeding on the LAN, then a public magnet (DHT)
- [ ] LSD: whether XAM delivers multicast (239.192.152.143:6771); if not, LSD stays off on the console
- [ ] tune `src/core/engine_settings.cpp` from the measured numbers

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
