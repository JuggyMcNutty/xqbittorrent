# xqbittorrent for the Xbox 360

qBittorrent for the Xbox 360: a BitTorrent client for RGH/JTAG consoles, on the same engine as qBittorrent
(libtorrent), with a controller UI and a WebUI (VueTorrent). It's unofficial, and not affiliated with the qBittorrent
project or Microsoft.

## Install

1. Copy the `xqbittorrent` folder from the zip to the console, for example to `Hdd:\Apps\xqbittorrent\`. The `.xex`,
   `webui\` and `cacert.pem` must stay together.
2. Launch `xqbittorrent.xex` from your dashboard (Aurora, FreeStyle Dash, XeXMenu…).

Settings, resume data and RSS state are kept in `Hdd:\xqbittorrent\`, so they survive reinstalling. Downloads go to
`Hdd:\Downloads\` unless you choose another folder.

## First start

START > **About** shows the console's address, the WebUI's address (with a QR code) and its login. Until you set a
password (START > Settings > WebUI), a new temporary one is made each start and shown there.

## Controls

| | |
|---|---|
| LB / RB | tabs: All, Downloading, Seeding, Stopped, Completed, Active, Errored |
| LT / RT | category filter |
| D-pad / left stick | move |
| A | open a torrent (on its Files page: change a file's priority) |
| X | stop / start |
| Y | actions: delete, recheck, category, tags, move, limits, order, rename |
| START | menu: add a torrent (from a drive, or a magnet link), RSS, create a torrent, settings, log, about |
| B | back |
| BACK (hold) | quit |

Text fields open the console's keyboard.

## Adding torrents

- START > **Add a .torrent file from a drive**, then pick it on `hdd:` or a USB drive
- START > **Add a magnet link or URL**, and type or paste it
- a **watched folder** (Settings): drop `.torrent` or `.magnet` files in it, over FTP for instance
- the **WebUI** from a PC or phone, or apps that talk to qBittorrent

## Limitations

- **Torrents only run while xqbittorrent is running.** The Xbox 360 doesn't run apps in the background.
- **IPv4 only.**
- **The internal HDD (FATX)** stores names of up to 42 characters: longer names are shortened on disk. The real names
  are shown in the UI and the WebUI. USB drives formatted as exFAT keep the real names.
- **FAT32 USB drives** can't hold files over 4 GB.
