#pragma once

#include <libtorrent/settings_pack.hpp>

namespace xqb::engine {

// libtorrent's settings for this platform, before the user's preferences are applied on top (core/preferences).
//
// The console's limits drive them (docs/COMPAT.md):
//   - 512 MB shared with the GPU: small alert queue, peer lists and send buffers; at most 2 MB of queued disk writes
//   - 232 sockets (xsdk_network_limits asks XAM for 200 TCP + 32 UDP): 150 peer connections, leaving room for
//     trackers, the WebUI and DNS
//   - 32 file descriptors in all: libtorrent's file pool at 8
//   - IPv4 only: listen on 0.0.0.0
//   - the posix disk back end does its I/O on the network thread, so aio/hashing threads don't apply there
// On the host the same values apply, so tests see what the console does.
lt::settings_pack console_defaults();

// The client identification: peer ID prefix -XQ<version>- and user agent "xqbittorrent/<version>". It doesn't claim
// to be qBittorrent (-qB): private trackers whitelist clients on purpose.
lt::settings_pack identity();

} // namespace xqb::engine
