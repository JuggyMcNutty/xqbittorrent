# xqbittorrent for the Xbox 360

qBittorrent for the Xbox 360: a BitTorrent client for RGH/JTAG consoles, on the same engine as qBittorrent
(libtorrent), with a controller UI and qBittorrent's WebUI. It's unofficial, and not affiliated with the qBittorrent
project or Microsoft.

## Install

1. Copy the `xqbittorrent` folder from the zip to the console, for example to `Hdd:\Apps\xqbittorrent\`. The `.xex`,
   `webui\` and `cacert.pem` must stay together.
2. Launch `xqbittorrent.xex` from your dashboard (Aurora, FreeStyle Dash, XeXMenu…).

Settings, resume data and RSS state are kept in `Hdd:\xqbittorrent\`, so they survive reinstalling. Downloads go to
`Hdd:\Downloads\` unless you choose another folder.

## Limitations

- **Torrents only run while xqbittorrent is running.** The Xbox 360 doesn't run apps in the background.
- **IPv4 only.**
- **The internal HDD (FATX)** stores names of up to 42 characters: longer names are shortened on disk. The real names
  are shown in the UI and the WebUI. USB drives formatted as exFAT keep the real names.
- **FAT32 USB drives** can't hold files over 4 GB.
