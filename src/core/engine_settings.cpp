#include "core/engine_settings.hpp"

#include <libtorrent/alert.hpp>
#include <libtorrent/fingerprint.hpp>

#include "core/version.hpp"
#include "xqb/version.h"

namespace xqb::engine {

lt::settings_pack console_defaults()
{
	using sp = lt::settings_pack;
	lt::settings_pack p;
	p.set_str(sp::listen_interfaces, "0.0.0.0:6881");
	// Sockets: XAM gives 200 TCP and 32 UDP (src/platform/xsdk/console.cpp).
	p.set_int(sp::connections_limit, 150);
	p.set_int(sp::listen_queue_size, 16);
	// Files: 32 descriptors for the whole title.
	p.set_int(sp::file_pool_size, 8);
	// Memory.
	p.set_int(sp::alert_queue_size, 1000);
	p.set_int(sp::max_peerlist_size, 1000);
	p.set_int(sp::max_paused_peerlist_size, 200);
	p.set_int(sp::send_buffer_watermark, 256 * 1024);
	p.set_int(sp::send_buffer_low_watermark, 10 * 1024);
	p.set_int(sp::max_queued_disk_bytes, 2 * 1024 * 1024);
	p.set_int(sp::max_out_request_queue, 250);
	p.set_int(sp::max_allowed_in_request_queue, 500);
	p.set_int(sp::dht_max_peers, 200);
	p.set_int(sp::dht_max_torrents, 500);
	p.set_int(sp::dht_max_dht_items, 200);
	// Disk: the posix back end runs its jobs on the network thread; keep threads few if mmap is ever used.
	p.set_int(sp::aio_threads, 2);
	p.set_int(sp::hashing_threads, 1);
	// What qBittorrent's defaults are (SessionImpl's initial settings), where they differ from libtorrent's.
	p.set_int(sp::active_downloads, 3);
	p.set_int(sp::active_seeds, 5);
	p.set_int(sp::active_limit, 5 + 3 + 2);
	p.set_bool(sp::enable_upnp, true);
	p.set_bool(sp::enable_natpmp, true);
	p.set_bool(sp::enable_dht, true);
	p.set_bool(sp::enable_lsd, true);
	p.set_bool(sp::announce_to_all_trackers, false);
	p.set_bool(sp::announce_to_all_tiers, true);
	p.set_int(sp::alert_mask, lt::alert_category::error | lt::alert_category::status | lt::alert_category::storage |
			lt::alert_category::file_progress | lt::alert_category::tracker | lt::alert_category::connect |
			lt::alert_category::ip_block | lt::alert_category::performance_warning | lt::alert_category::dht);
	return p;
}

lt::settings_pack identity()
{
	lt::settings_pack p;
	p.set_str(lt::settings_pack::peer_fingerprint,
		lt::generate_fingerprint("XQ", XQB_VERSION_MAJOR, XQB_VERSION_MINOR, XQB_VERSION_PATCH, 0));
	p.set_str(lt::settings_pack::user_agent, std::string(client_name()) + "/" + std::string(client_version()).substr(1));
	return p;
}

} // namespace xqb::engine
