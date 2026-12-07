# Assets shipped beside the .xex

- `webui/` — [VueTorrent](https://github.com/VueTorrent/VueTorrent) v2.38.0, the WebUI the console serves: its release
  build, unmodified (`webui/UPSTREAM` has the zip's address and sha256). GPL-3.0 (`webui/LICENSE`). Its names over 42
  bytes are stored under shorter ones on FATX by `scripts/package.sh`, and served under their own names.
- `qbt-webui/` — qBittorrent's own WebUI (`src/webui/www/{private,public}`), unmodified, from qBittorrent
  `release-5.3.1` (commit in `qbt-webui/UPSTREAM_COMMIT`). Not shipped: `tests/interop/gui_check.py` serves it as the
  alternative WebUI. GPL-2.0-or-later with the OpenSSL exception (`qbt-webui/COPYING`); bundled libraries (MooTools,
  vanilla-js-datepicker, …) under their own licences, see their headers. A user can still run it from the console by
  copying it beside the app and setting qBittorrent's alternative WebUI to it.
- `cacert.pem` — Mozilla's CA bundle (via curl), for HTTPS trackers, RSS feeds and `.torrent` URLs.
