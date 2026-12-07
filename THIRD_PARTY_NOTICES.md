# Third-party notices

xqbittorrent is GPL-3.0-or-later. It builds on, or ships, the components below under their own licences. This file
grows as components are added.

| Component | Use | Licence |
|---|---|---|
| [qBittorrent](https://github.com/qbittorrent/qBittorrent) release-5.3.1 | Behaviour reference; its WebUI (`assets/qbt-webui`, unmodified, with its vendored libraries — see their headers), used by the tests | GPL-2.0-or-later with the OpenSSL exception (WebUI assets); vendored libraries MIT and others |
| [VueTorrent](https://github.com/VueTorrent/VueTorrent) v2.38.0 | The WebUI the console serves (`assets/webui`, its release build, unmodified) | GPL-3.0 |
| [libtorrent-rasterbar](https://github.com/arvidn/libtorrent) 2.0.16 via libtorrent-xenon | BitTorrent engine | BSD-3-Clause |
| [Boost](https://www.boost.org) 1.90 via boost-xenon | Asio and the other libraries libtorrent uses | BSL-1.0 |
| [xsdk](https://github.com/xenosworks/xsdk) | Toolchain, runtime and console library (`third_party/xsdk`) | MIT (some files BSD-3-Clause; see its THIRD_PARTY_NOTICES.md) |
| [wolfSSL](https://github.com/wolfSSL/wolfssl) v5.9.4 | TLS and crypto (`third_party/wolfssl`, settings in `third_party/wolfssl-config`) | GPL-3.0 |
| [Dear ImGui](https://github.com/ocornut/imgui) via [imgui-xenon](https://github.com/xenosworks/imgui-xenon) | Console UI (`third_party/imgui`) | MIT |
| [QR Code generator](https://github.com/nayuki/QR-Code-generator) v1.8.0 | WebUI address QR code (`third_party/qrcodegen`) | MIT |
| [pugixml](https://github.com/zeux/pugixml) v1.16 | RSS/Atom parsing (`third_party/pugixml`) | MIT |
| [nlohmann/json](https://github.com/nlohmann/json) v3.12.0 | Config and API JSON (`third_party/include/nlohmann`) | MIT |
| Mozilla CA bundle (curl's `cacert.pem`) | Roots for HTTPS trackers and feeds (`assets/cacert.pem`) | MPL-2.0 |
| Parts of [xsyncthing](https://github.com/JuggyMcNutty/xsyncthing) | HTTP server/client, platform layer, console UI scaffolding | GPL-3.0-or-later |
