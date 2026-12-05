# Assets shipped beside the .xex

- `webui/` — qBittorrent's WebUI (`src/webui/www/{private,public}`), unmodified, from qBittorrent `release-5.3.1`
  (commit in `webui/UPSTREAM_COMMIT`). GPL-2.0-or-later with the OpenSSL exception (`webui/COPYING`); bundled
  libraries (MooTools, vanilla-js-datepicker, …) under their own licences, see their headers.
- `cacert.pem` — Mozilla's CA bundle (via curl), for HTTPS trackers, RSS feeds and `.torrent` URLs.
