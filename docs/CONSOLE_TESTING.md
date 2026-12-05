# Console testing

Real hardware decides; Xenia Canary is for crash and UI smoke tests.

## Titles

- `xqb-hello.xex` — Phase 0: logo, cleared screen, Back to quit.
- `xqb-console-test.xex` — the engine checks (Asio, libtorrent, wolfSSL). Writes `PASS`/`FAIL` lines to
  `xqb-console-test.log` beside the `.xex`.
- `xqbittorrent.xex` — the app; logs to `xqbittorrent.log` beside the `.xex`.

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
