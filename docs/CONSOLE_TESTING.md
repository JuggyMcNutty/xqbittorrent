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
- [x] downloads from a PC seeding on the LAN and from public peers through the DHT: done by the app itself
      (`tools/hw_app.py`, below). `xqb-console-test`'s own check 4 (`seed.txt`) still hasn't been run
- [x] LSD: XAM delivers no multicast (the group join fails, "Protocol not available"); LSD is off on the console
- [x] `xqb-soak.xex` (2026-12-06): 40 torrents x 16 MB over loopback to `hdd:` in 660 s (1.0 MB/s), every file
      checked, and after a restart all 40 back complete from `BT_backup`. Free memory went from 442 MB to 435 MB at
      worst and stayed there (the "used" figure, the title's physical pages, stayed at 15 MB and doesn't seem to count
      the heap). The last torrent stalled for about 2 minutes with no peer connected before it finished; why isn't
      known
- [x] `xqbittorrent.xex` starts, runs with DHT/UPnP/NAT-PMP on, stops and exits (unattended, `autoexit.txt`); it brought
      the console down as it stopped until xsdk's thread_local destructors ran in the right order (below)
- [x] `xqbittorrent.xex` from a PC (`tools/hw_app.py`, 2026-12-06): the stock WebUI in Chromium (login, transfer
      list, Options, no script errors); 128-512 MB from a PC seeder on the LAN, 4.5-7.9 MB/s average and 8.3-10.2
      MB/s peak, rechecked whole; a restart brings it back from `BT_backup`; delete with files; `app/shutdown` ends the
      title. A public torrent added by HTTPS URL (Debian netinst, 809 MB) downloaded from real peers in 8 min 16 s
      (1.63 MB/s average, 5.86 MB/s peak, 14 peers; its tracker was down, the DHT found them, 304 nodes)
- [x] the controller UI at 720p on the console (`shot.txt`): tabs, footer with the WebUI's address, DHT nodes, free
      space, connection; and by hand on a TV with a controller (2026-12-06): adding `.torrent` files from `hdd:`,
      details, actions, magnet entry, settings, About, quitting and coming back
- [x] the USB gigabit adapter (`CUsbEnet_retail.xex` in DashLaunch's `launch.ini` before Xbdm): FTP runs past
      100 Mbit/s; a download from a PC 9-10 MB/s over TCP, XAM's 16 KB receive window the limit (below)
- [x] why loopback transfers top out near 3 MB/s: most likely the one disk. Over loopback the seeder reads and the
      leecher writes on the same HDD at once, so it seeks between them; a download from a PC on the LAN, which only
      writes, peaks at 8-10 MB/s on the same title and disk, and `xqb-bench` measured loopback TCP at 102 MB/s and
      SHA-1 at 135 MB/s. The soak's 1.0 MB/s, with 80 files and an 8-file pool, fits the same story (reopening FATX
      files is slow). Not measured directly: a seeder on a USB drive would confirm it

Fixed on hardware: IPv6 text parsing (LSD crashed at start), the title's socket limits (it got XAM's default 32),
`poll` over more than 64 sockets (XAM's select's limit), listening on 0.0.0.0 only, FIONREAD (XAM's MSG_PEEK
consumes the data), the open-file cache.

## Driving the app from a PC

`tools/hw_app.py` runs `xqbittorrent.xex` on the console and works it from the PC like a user would (see its header):
the WebUI in headless Chromium, a LAN download from `build-host/xqb-peer`, a restart, a public torrent. It needs
Playwright with Chromium and xsdk's network log listening:

```sh
python3 third_party/xsdk/tools/net_log.py --port 7371 --out /tmp/xqb-netlog &
XBDM_HOST=192.168.1.118 XQB_PC_ADDRESS=192.168.1.125 python3 tools/hw_app.py "$PWD" /tmp/xqb-netlog /tmp/xqb-hwapp
```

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

## Download speed (2026-12-06)

Through the USB gigabit adapter (`CUsbEnet_retail.xex` in DashLaunch's `launch.ini`, before Xbdm), 1 GB from a PC
seeding with `build-host/xqb-peer` (`tools/perf_run.py`, logs in `results/2026-12-06-console/perf-1gb-*.txt`):

| | Average | Peak | 5 s samples |
|---|---|---|---|
| TCP and uTP (qBittorrent's default) | 2.5-5.4 MB/s | 7-9 MB/s | 2-9 MB/s, erratic |
| TCP only | 9.1-10.1 MB/s | 9.7-11 MB/s | steady at 9.6 |
| TCP, disk on its own thread (hybrid torrent) | 12.7 MB/s | 13.8 MB/s | steady at 13.6 |
| TCP, disk and hashing each on a thread: v1 / v2 / hybrid | 22.2 / 21.3 / 18.4 MB/s | 26.0 / 24.2 / 20.8 MB/s | |
| Two hash threads (the console's defaults now): v1 / v2 / hybrid | 22.2 / 22.2 / 22.2 MB/s | 26.0 / 25.7 / 25.6 MB/s | |
| v1 with its big file 17 bytes off alignment, write-behind | 9.9 MB/s (5.05 before) | 11.1 MB/s | |

- **libtorrent prefers uTP between two libtorrent peers,** and on the console uTP is slow: every datagram is a call
  into XAM, and uTP's delay-based congestion control (LEDBAT) takes the console's slow draining for a congested link
  and backs off. The console's default for qBittorrent's "Peer connection protocol" is now TCP (it can be changed in
  the WebUI's options; peers can still reach us over uTP when it's set back to both).
- **XAM keeps the TCP receive window at 16 KB or less** (the PC saw `snd_wnd` 16-18 KB, often a few hundred bytes,
  and was receive-window limited 81% of the time), whatever `SO_RCVBUF` asks for: a 256 KB socket receive buffer
  changed nothing. So one connection tops out near 10 MB/s; a swarm adds connections.
- **Disk I/O and hashing run on threads of their own** (libtorrent-xenon's threaded posix back end, the
  `disk_thread` preference, on by default on the console): reads and writes on a disk thread (hardware thread 4),
  piece hashes on a hash thread (2). With both on the network thread it was about 45% writing and 45% hashing at 10
  MB/s; with only a disk thread, 12.7 MB/s on a hybrid torrent, the disk thread 68% hashing. With the hash thread as
  well, 1 GB from one PC seeder: v1 22.2 MB/s, v2 21.3, hybrid 18.4 (twice). `tools/hw_app.py` passed 14 of 14 with
  each (restart, recheck, part files, delete).
- **SHA-256 was the limit for v2 and hybrid torrents** with one hash thread (99% busy); two (qBittorrent's
  `hashing_threads`, 2 on the console, on hardware threads 2 and 5) took both to 22.2 MB/s. `xqb-bench` (each digest
  checked): SHA-1 libtorrent 134 MB/s, wolfCrypt 120, the kernel's `XeCryptSha` 155; SHA-256 libtorrent 40, wolfCrypt
  27, the kernel's `XeCryptSha256` (ordinal 0x313) 44. A hybrid torrent hashes everything with both. v1 torrents
  leave the hash thread a third busy.
- **Unaligned writes are slow:** 16 KiB writes kept open run at 28 MB/s, 4096 bytes off at 55 MB/s, but 512, 2048 or
  17 bytes off at 9-13 MB/s; splitting one at 4 KiB doesn't help, and bigger unaligned writes stay slow (`xqb-bench`).
  Growing a file: 16 KiB appends 25 MB/s, 17 bytes in 16 MB/s, 64 KiB appends 52 MB/s. A v1 torrent has no pad files,
  so a small file ahead of a big one (an `.nfo`) leaves every block of the big one unaligned: a 1 GB v1 download
  behind a 17-byte file ran at 5 MB/s. libtorrent-xenon now holds unaligned blocks and writes them in 64 KiB runs from
  a 4 KiB boundary (aligned blocks still go straight to disk; held data is written within 5 s, past 2 MiB, and before
  release, recheck, move, rename and delete): 9.9 MB/s, twice as fast, the rest the disk's own cost. Holding aligned
  blocks too cost 8% and was dropped. v2 and hybrid torrents pad files to piece boundaries and aren't affected.
- Tried and dropped, no difference under TCP: starting the engine's threads on another core than the UI's; Asio's
  reactor trying a read before waiting (as its epoll reactor does); reading on past the buffer until would-block in
  place of `FIONREAD` (slower over uTP).
- `perf_log` (a preference; `perf_run.py` sets it) logs where a transfer's time goes every 5 s: payload and wire rate,
  the network thread's share writing, hashing and reading, socket reads a second, and the peers.

## FATX's 42-byte names (2026-12-06)

The first runs on the console found three files whose names FATX can't hold (0xC0000033), so they were never
written:
- `BT_backup/<40 hex>.fastresume` and `.torrent` (51 and 48 bytes): no torrent survived a restart. On FATX they are
  now named with the ID's first 27 hex digits (so `.fastresume.tmp` fits too); loading takes the full ID from the data.
- libtorrent's part file `.<40 hex>.parts` (47): the pieces a skipped file shares with a wanted one. libtorrent-xenon
  uses 32 hex digits on xsdk.
- RSS's `articles/{uid}.json` (43, 47 while written): the uid's 32 hex digits on FATX.

`xqb_unit_tests` checks each under `XQB_FS_RULES=fatx`; `tools/hw_app.py` checks the restart on the console.

## The console dying after the app ended (2026-12-05/06)

The app's first runs ended cleanly (every check passed, `exit: status 0`), and then the console died: while
libtorrent's session was being destroyed, or on the dashboard a few seconds after. Off the network, needing a power
cycle. It took about 20 runs, each watched through `net_log.txt` (below) and for 3 minutes after, to find:

- It needed the DHT. With DHT, UPnP, NAT-PMP and LSD off the console lived; with the DHT on long enough to bootstrap
  it died, whatever else was on. Ruled out along the way: incoming UDP (a PC flooding port 6881, during and after a
  run), DNS (the DHT bootstrapped from addresses), LSD/UPnP/NAT-PMP, each step of stopping, handing XAM's network
  back (`WSACleanup`, `XNetCleanup`), and a run of 15 minutes (it died only once stopped). AddressSanitizer on the
  host, 64- and 32-bit, with the console's reactor and file cache, found nothing.
- Two runs that lived logged `free: NtFreeVirtualMemory(release) failed: 0xC000009F` (not a region's base) as the
  session went. Logging the caller there (addr2line on `build-xsdk/xqbittorrent`) gave the cause: libtorrent's
  network thread ending, xsdk running its thread-specific data destructors, libstdc++'s thread_local destructors
  running `~std::seed_seq` (libtorrent's random numbers, which the DHT uses) on storage that GCC's emulated TLS had
  freed just before. xsdk ran the destructors oldest key first, and emulated TLS's key is older. The freed pointer
  `~seed_seq` read was garbage: the kernel refused it, or it landed on another region's base and freed someone
  else's pages, and the console died seconds later.
- **Fixed in xsdk** (`src/pthread.c`, `run_key_destructors`): newest key first, as glibc's order has it; with tests in
  xsdk_test. Three runs with every service on lived after, with no `free:` line. Any xsdk title whose threads end
  with a `thread_local` that has a destructor was exposed; the fix goes upstream.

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
- **A crash on the console after a clean exit can be heap damage from before it:** a `free:` line in the log is the
  clue; log the caller there and resolve it with addr2line. Host sanitizers won't see what only xsdk's runtime does.
- **Watch the console after a run, not just the run:** a crash on the dashboard after a clean exit looks like a pass.
  `net_log.txt` beside the `.xex` (`192.168.1.125 7371`, and `third_party/xsdk/tools/net_log.py` on the PC) streams
  the log as it's written, so a dying console still leaves it.
- **`autoexit.txt` may hold seconds:** `240` runs the app for 4 minutes.
- **A long test outlives a short wait:** a title's log stays locked while it runs; `xbdm.py run --timeout` must cover
  the whole run, or wait again with `xbdm.wait_for_log`.
