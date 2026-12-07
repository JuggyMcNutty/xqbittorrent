#include "core/preferences.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>

#include "platform/platform.hpp"

namespace xqb {

using json = nlohmann::json;

Preferences::Preferences(std::string path) : path_(std::move(path)), data_(defaults()) {}

json Preferences::defaults()
{
	// qBittorrent 5.x's defaults (src/base/bittorrent/sessionimpl.cpp, src/base/preferences.cpp), except:
	//   save_path         the console's download folder
	//   max_connec        150 (the console has 232 sockets; qBittorrent's 500)
	//   max_connec_per_torrent 60, max_uploads 20 (qBittorrent's 100, 20)
	//   upnp              on, as upstream
	//   web_ui_address    any, web_ui_port 8080, bypass_local_auth off
	//   save_resume_data_interval 5 (minutes, as upstream: power can go any time on a console)
	return json{
		// Behaviour
		{ "locale", "en" },
		{ "performance_warning", false },
		{ "confirm_torrent_deletion", true },
		{ "file_log_enabled", false },
		{ "status_bar_external_ip", false },
		{ "refresh_interval", 1500 },
		{ "app_instance_name", "" },
		// Downloads
		{ "torrent_content_layout", "Original" },
		{ "add_to_top_of_queue", false },
		{ "add_stopped_enabled", false },
		{ "torrent_stop_condition", "None" },
		{ "merge_trackers", false },
		{ "auto_delete_mode", 0 },
		{ "preallocate_all", false },
		{ "incomplete_files_ext", false },
		{ "use_unwanted_folder", false },
		{ "auto_tmm_enabled", false },
		{ "torrent_changed_tmm_enabled", true },
		{ "save_path_changed_tmm_enabled", false },
		{ "category_changed_tmm_enabled", false },
		{ "use_subcategories", false },
		{ "save_path", platform::default_save_path() },
		{ "temp_path_enabled", false },
		{ "temp_path", platform::default_save_path() + "/temp" },
		{ "use_category_paths_in_manual_mode", false },
		{ "export_dir", "" },
		{ "export_dir_fin", "" },
		{ "scan_dirs", json::object() },
		{ "excluded_file_names_enabled", false },
		{ "excluded_file_names", "" },
		{ "mail_notification_enabled", false },
		{ "autorun_enabled", false },
		{ "autorun_on_torrent_added_enabled", false },
		{ "torrent_content_remove_option", "Delete" },
		// Connection
		// qBittorrent's "Peer connection protocol": 0 TCP and uTP, 1 TCP, 2 uTP. TCP on the console: XAM costs a call
		// per UDP datagram, and uTP's delay-based control backs off from the console's slow draining; a LAN download
		// ran at 2.5-5 MB/s over uTP and 9-10 MB/s over TCP (docs/CONSOLE_TESTING.md).
#ifdef __XSDK__
		{ "bittorrent_protocol", 1 },
#else
		{ "bittorrent_protocol", 0 },
#endif
		{ "listen_port", 6881 },
		{ "random_port", false },
		{ "upnp", true },
		{ "max_connec", 150 },
		{ "max_connec_per_torrent", 60 },
		{ "max_uploads", 20 },
		{ "max_uploads_per_torrent", 4 },
		{ "proxy_type", "None" },
		{ "proxy_ip", "" },
		{ "proxy_port", 8080 },
		{ "proxy_auth_enabled", false },
		{ "proxy_username", "" },
		{ "proxy_password", "" },
		{ "proxy_hostname_lookup", true },
		{ "proxy_bittorrent", true },
		{ "proxy_peer_connections", false },
		{ "proxy_rss", true },
		{ "proxy_misc", true },
		{ "ip_filter_enabled", false },
		{ "ip_filter_path", "" },
		{ "ip_filter_trackers", false },
		{ "banned_IPs", "" },
		// Speed
		{ "dl_limit", 0 },
		{ "up_limit", 0 },
		{ "alt_dl_limit", 10240 },
		{ "alt_up_limit", 10240 },
		{ "limit_utp_rate", true },
		{ "limit_tcp_overhead", false },
		{ "limit_lan_peers", true },
		{ "scheduler_enabled", false },
		{ "schedule_from_hour", 8 },
		{ "schedule_from_min", 0 },
		{ "schedule_to_hour", 20 },
		{ "schedule_to_min", 0 },
		{ "scheduler_days", 0 },
		// BitTorrent
		{ "dht", true },
		{ "pex", true },
		{ "lsd", true },
		{ "encryption", 0 },
		{ "anonymous_mode", false },
		{ "max_active_checking_torrents", 1 },
		{ "queueing_enabled", true },
		{ "max_active_downloads", 3 },
		{ "max_active_torrents", 5 },
		{ "max_active_uploads", 3 },
		{ "dont_count_slow_torrents", false },
		{ "slow_torrent_dl_rate_threshold", 2 },
		{ "slow_torrent_ul_rate_threshold", 2 },
		{ "slow_torrent_inactive_timer", 60 },
		{ "max_ratio_enabled", false },
		{ "max_ratio", -1 },
		{ "max_seeding_time_enabled", false },
		{ "max_seeding_time", -1 },
		{ "max_inactive_seeding_time_enabled", false },
		{ "max_inactive_seeding_time", -1 },
		{ "share_limits_mode", "MatchAny" },
		{ "max_ratio_act", 0 },
		{ "add_trackers_enabled", false },
		{ "add_trackers", "" },
		{ "add_trackers_from_url_enabled", false },
		{ "add_trackers_url", "" },
		{ "add_trackers_url_list", "" },
		// RSS
		{ "rss_refresh_interval", 30 },
		{ "rss_fetch_delay", 2 },
		{ "rss_max_articles_per_feed", 50 },
		{ "rss_processing_enabled", false },
		{ "rss_auto_downloading_enabled", false },
		{ "rss_download_repack_proper_episodes", true },
		{ "rss_smart_episode_filters", "s(\\d+)e(\\d+)\n(\\d+)x(\\d+)\n(\\d{4}[.\\-]\\d{1,2}[.\\-]\\d{1,2})\n(\\d{1,2}[.\\-]\\d{1,2}[.\\-]\\d{4})" },
		// WebUI
		{ "web_ui_domain_list", "*" },
		{ "web_ui_address", "*" },
		{ "web_ui_port", 8080 },
		{ "web_ui_upnp", false },
		{ "use_https", false },
		{ "web_ui_https_cert_path", "" },
		{ "web_ui_https_key_path", "" },
		{ "web_ui_username", "admin" },
		{ "bypass_local_auth", false },
		{ "bypass_auth_subnet_whitelist_enabled", false },
		{ "bypass_auth_subnet_whitelist", "" },
		{ "web_ui_max_auth_fail_count", 5 },
		{ "web_ui_ban_duration", 3600 },
		{ "web_ui_session_timeout", 3600 },
		{ "web_ui_sessions_count_limit", 50 },
		{ "web_ui_api_key", "" },
		{ "alternative_webui_enabled", false },
		{ "alternative_webui_path", "" },
		{ "web_ui_clickjacking_protection_enabled", true },
		{ "web_ui_csrf_protection_enabled", true },
		{ "web_ui_secure_cookie_enabled", true },
		{ "web_ui_host_header_validation_enabled", true },
		{ "web_ui_use_custom_http_headers_enabled", false },
		{ "web_ui_custom_http_headers", "" },
		{ "web_ui_reverse_proxy_enabled", false },
		{ "web_ui_reverse_proxies_list", "" },
		{ "dyndns_enabled", false },
		// Advanced (the ones the console's engine settings take from here)
		{ "resume_data_storage_type", "Legacy" },
		{ "memory_working_set_limit", 256 },
		{ "current_network_interface", "" },
		{ "current_interface_name", "" },
		{ "current_interface_address", "" },
		{ "save_resume_data_interval", 5 },
		{ "save_statistics_interval", 15 },
		{ "torrent_file_size_limit", 100 * 1024 * 1024 },
		{ "confirm_torrent_recheck", true },
		{ "recheck_completed_torrents", false },
		{ "resolve_peer_host_names", false },
		{ "resolve_peer_countries", false },
		{ "reannounce_when_address_changed", false },
		{ "enable_embedded_tracker", false },
		{ "embedded_tracker_port", 9000 },
		{ "ignore_ssl_errors", false },
		{ "start_paused", false },
		{ "bdecode_depth_limit", 100 },
		{ "bdecode_token_limit", 10000000 },
		{ "async_io_threads", 2 },
		// On the console, two: SHA-256 runs at ~40 MB/s there and one hash thread limited v2 and hybrid torrents.
#ifdef __XSDK__
		{ "hashing_threads", 2 },
#else
		{ "hashing_threads", 1 },
#endif
		{ "file_pool_size", 8 },
		{ "checking_memory_use", 16 },
		{ "disk_cache", -1 },
		{ "disk_cache_ttl", 60 },
		{ "disk_queue_size", 2 * 1024 * 1024 },
		{ "disk_io_type", 0 },
		{ "disk_io_read_mode", 1 },
		{ "disk_io_write_mode", 1 },
		{ "enable_coalesce_read_write", false },
		{ "enable_piece_extent_affinity", false },
		{ "enable_upload_suggestions", false },
		{ "send_buffer_watermark", 256 },
		{ "send_buffer_low_watermark", 10 },
		{ "send_buffer_watermark_factor", 50 },
		{ "connection_speed", 30 },
		{ "socket_send_buffer_size", 0 },
		{ "socket_receive_buffer_size", 0 },
		{ "socket_backlog_size", 16 },
		{ "outgoing_ports_min", 0 },
		{ "outgoing_ports_max", 0 },
		{ "upnp_lease_duration", 0 },
		{ "peer_tos", 4 },
		{ "utp_tcp_mixed_mode", 0 },
		{ "hostname_cache_ttl", 1200 },
		{ "idn_support_enabled", false },
		{ "enable_multi_connections_from_same_ip", false },
		{ "validate_https_tracker_certificate", true },
		{ "ssrf_mitigation", true },
		{ "block_peers_on_privileged_ports", false },
		{ "upload_slots_behavior", 0 },
		{ "upload_choking_algorithm", 1 },
		{ "announce_to_all_trackers", false },
		{ "announce_to_all_tiers", true },
		{ "announce_ip", "" },
		{ "announce_port", 0 },
		{ "max_concurrent_http_announces", 50 },
		{ "stop_tracker_timeout", 2 },
		{ "peer_turnover", 4 },
		{ "peer_turnover_cutoff", 90 },
		{ "peer_turnover_interval", 300 },
		{ "request_queue_size", 250 },
		{ "max_outstanding_block_requests", 500 },
		// Stored for the WebUI's options dialog; this port has no file log, mail, DynDNS, I2P, autorun or search.
		{ "autorun_on_torrent_added_program", "" },
		{ "autorun_program", "" },
		{ "confirm_remove_all_tags", true },
		{ "confirm_remove_tracker_from_all_torrents", true },
		{ "delete_torrent_content_files", false },
		{ "dyndns_domain", "changeme.dyndns.org" },
		{ "dyndns_password", "" },
		{ "dyndns_service", 0 },
		{ "dyndns_username", "" },
		{ "embedded_tracker_port_forwarding", false },
		{ "enable_multi_connections_from_same_peer_id", false },
		{ "file_log_age", 1 },
		{ "file_log_age_type", 1 },
		{ "file_log_backup_enabled", true },
		{ "file_log_delete_old", true },
		{ "file_log_max_size", 65 },
		{ "file_log_path", "logs" },
		{ "i2p_address", "127.0.0.1" },
		{ "i2p_enabled", false },
		{ "i2p_inbound_length", 3 },
		{ "i2p_inbound_length_variance", 0 },
		{ "i2p_inbound_quantity", 3 },
		{ "i2p_mixed_mode", false },
		{ "i2p_outbound_length", 3 },
		{ "i2p_outbound_length_variance", 0 },
		{ "i2p_outbound_quantity", 3 },
		{ "i2p_pex_enabled", true },
		{ "i2p_port", 7656 },
		{ "mail_notification_auth_enabled", false },
		{ "mail_notification_email", "" },
		{ "mail_notification_encryption_type", "SMTPS" },
		{ "mail_notification_password", "" },
		{ "mail_notification_sender", "" },
		{ "mail_notification_smtp", "" },
		{ "mail_notification_username", "" },
		{ "mark_of_the_web", false },
		{ "python_executable_path", "" },
		{ "remove_torrent_file_backup", false },
		{ "seeding_outgoing_connections", true },
		{ "shutdown_timeout", -1 },
		{ "ssl_enabled", false },
		{ "ssl_listen_port", 6882 },
		{ "store_search_job_results", false },
		{ "store_search_jobs", false },
		{ "torrent_files_backup_dir", "backup" },
		{ "torrent_files_backup_enabled", false },
		{ "torrent_files_finished_backup_dir", "backup" },
		{ "torrent_files_finished_backup_dir_enabled", false },
		{ "webtorrent_stun_server", "stun.l.google.com:19302" },
		// This port's own: log where a transfer's time goes every 5 s (src/core/session.cpp).
		{ "perf_log", false },
		// This port's own: disk I/O and hashing on a thread of their own (libtorrent-xenon's threaded posix back end),
		// taken at start. On the console a 1 GB LAN download went from 10.1 to 12.7 MB/s with it.
#ifdef __XSDK__
		{ "disk_thread", true },
#else
		{ "disk_thread", false },
#endif
		{ "dht_bootstrap_nodes",
			"dht.libtorrent.org:25401, dht.transmissionbt.com:6881, router.bittorrent.com:6881" },
	};
}

void Preferences::load()
{
	std::ifstream in(path_);
	if (!in)
		return;
	try {
		const json stored = json::parse(in);
		std::lock_guard lock(mu_);
		for (auto it = stored.begin(); it != stored.end(); ++it)
			data_[it.key()] = it.value();
	} catch (const json::exception &e) {
		platform::log(std::string("preferences: ") + path_ + " is unreadable (" + e.what() + "); using defaults",
			platform::LogType::warning);
	}
}

bool Preferences::save() const
{
	std::string text;
	{
		std::lock_guard lock(mu_);
		text = data_.dump(1, '\t');
	}
	// Write then rename, so a power cut leaves the old or the new file (the console can't rename open files, so the
	// stream is closed first).
	const std::string tmp = path_ + ".tmp";
	{
		std::ofstream out(tmp, std::ios::trunc);
		if (!out)
			return false;
		out << text;
		if (!out.flush())
			return false;
	}
	std::error_code ec;
	std::filesystem::rename(tmp, path_, ec);
	if (ec) {
		std::filesystem::remove(path_, ec);
		std::filesystem::rename(tmp, path_, ec);
	}
	return !ec;
}

json Preferences::all() const
{
	std::lock_guard lock(mu_);
	return data_;
}

json Preferences::get(const std::string &key) const
{
	std::lock_guard lock(mu_);
	auto it = data_.find(key);
	return it == data_.end() ? json() : *it;
}

void Preferences::set(const json &changes)
{
	std::vector<std::string> changed;
	std::vector<Listener> listeners;
	{
		std::lock_guard lock(mu_);
		for (auto it = changes.begin(); it != changes.end(); ++it) {
			if (it.key() == "web_ui_password")
				continue; // kept apart, hashed (core/webui_auth)
			if (data_.contains(it.key()) && data_[it.key()] == it.value())
				continue;
			data_[it.key()] = it.value();
			changed.push_back(it.key());
		}
		listeners = listeners_;
	}
	if (changed.empty())
		return;
	save();
	for (auto &l : listeners)
		l(changed);
}

void Preferences::on_change(Listener listener)
{
	std::lock_guard lock(mu_);
	listeners_.push_back(std::move(listener));
}

} // namespace xqb
