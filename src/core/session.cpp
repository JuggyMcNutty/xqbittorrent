// qBittorrent's torrent model on libtorrent (session.hpp). Upstream references: src/base/bittorrent/sessionimpl.cpp
// (settings, alerts, share limits, queueing), torrentimpl.cpp (states, ETA, popularity), bencoderesumedatastorage.cpp
// (BT_backup layout), categoryoptions.cpp (categories.json).
#include "core/session.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>

#include <sys/statvfs.h>

#include <libtorrent/alert_types.hpp>
#include <libtorrent/announce_entry.hpp>
#include <libtorrent/bdecode.hpp>
#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/hex.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/peer_info.hpp>
#include <libtorrent/posix_disk_io.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/session_stats.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/write_resume_data.hpp>

#include "core/engine_settings.hpp"
#include "core/fs_rules.hpp"
#include "net/http_client.hpp"
#include "platform/platform.hpp"

namespace xqb {

namespace stdfs = std::filesystem;
using json = nlohmann::json;
using clock_type = std::chrono::steady_clock;

// ---------------------------------------------------------------------------------------------------------------
// States

const char *state_name(TorrentState s)
{
	switch (s) {
	case TorrentState::error: return "error";
	case TorrentState::missingFiles: return "missingFiles";
	case TorrentState::uploading: return "uploading";
	case TorrentState::stoppedUP: return "stoppedUP";
	case TorrentState::queuedUP: return "queuedUP";
	case TorrentState::stalledUP: return "stalledUP";
	case TorrentState::checkingUP: return "checkingUP";
	case TorrentState::forcedUP: return "forcedUP";
	case TorrentState::downloading: return "downloading";
	case TorrentState::metaDL: return "metaDL";
	case TorrentState::forcedMetaDL: return "forcedMetaDL";
	case TorrentState::stoppedDL: return "stoppedDL";
	case TorrentState::queuedDL: return "queuedDL";
	case TorrentState::stalledDL: return "stalledDL";
	case TorrentState::checkingDL: return "checkingDL";
	case TorrentState::forcedDL: return "forcedDL";
	case TorrentState::checkingResumeData: return "checkingResumeData";
	case TorrentState::moving: return "moving";
	default: return "unknown";
	}
}

bool state_is_downloading(TorrentState s)
{
	switch (s) {
	case TorrentState::downloading:
	case TorrentState::metaDL:
	case TorrentState::forcedMetaDL:
	case TorrentState::stalledDL:
	case TorrentState::checkingDL:
	case TorrentState::stoppedDL:
	case TorrentState::queuedDL:
	case TorrentState::forcedDL:
		return true;
	default:
		return false;
	}
}

bool state_is_seeding(TorrentState s)
{
	switch (s) {
	case TorrentState::uploading:
	case TorrentState::stalledUP:
	case TorrentState::checkingUP:
	case TorrentState::queuedUP:
	case TorrentState::forcedUP:
	case TorrentState::stoppedUP:
		return true;
	default:
		return false;
	}
}

bool state_is_stopped(TorrentState s) { return s == TorrentState::stoppedDL || s == TorrentState::stoppedUP; }

bool state_is_active(TorrentState s)
{
	return s == TorrentState::downloading || s == TorrentState::uploading || s == TorrentState::forcedDL ||
		s == TorrentState::forcedUP || s == TorrentState::metaDL || s == TorrentState::forcedMetaDL ||
		s == TorrentState::moving;
}

bool state_is_errored(TorrentState s) { return s == TorrentState::error || s == TorrentState::missingFiles; }

std::string to_hex_id(const lt::info_hash_t &hashes)
{
	// qBittorrent's TorrentID (InfoHash::toTorrentID): libtorrent's get_best(), the v2 hash cut to 20 bytes when
	// there is one, else the v1 hash. BT_backup's file names and the API's "hash" use it.
	return lt::aux::to_hex(hashes.get_best());
}

namespace {

int64_t now_s()
{
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
		.count();
}

std::string read_file(const stdfs::path &p)
{
	std::ifstream in(p, std::ios::binary);
	std::stringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

// Write to <path>.tmp, close, then rename over <path> (a power cut leaves one of the two; the console can't rename
// an open file).
bool write_file_atomic(const stdfs::path &path, const std::string &data)
{
	const stdfs::path tmp = path.string() + ".tmp";
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out)
			return false;
		out.write(data.data(), static_cast<std::streamsize>(data.size()));
		if (!out.flush())
			return false;
	}
	std::error_code ec;
	stdfs::rename(tmp, path, ec);
	if (ec) {
		stdfs::remove(path, ec);
		stdfs::rename(tmp, path, ec);
	}
	return !ec;
}

std::string bencode_str(const lt::entry &e)
{
	std::string out;
	lt::bencode(std::back_inserter(out), e);
	return out;
}

// qBittorrent's file priorities: 0 ignore, 1 normal, 6 high, 7 maximum (libtorrent's 0..7).
lt::download_priority_t to_lt_priority(int p)
{
	return lt::download_priority_t(static_cast<std::uint8_t>(std::clamp(p, 0, 7)));
}

std::string share_action_name(ShareAction a)
{
	switch (a) {
	case ShareAction::stop: return "Stop";
	case ShareAction::remove: return "Remove";
	case ShareAction::remove_with_content: return "RemoveWithContent";
	case ShareAction::super_seed: return "EnableSuperSeeding";
	default: return "Default";
	}
}

ShareAction share_action_from(const std::string &s)
{
	if (s == "Stop")
		return ShareAction::stop;
	if (s == "Remove")
		return ShareAction::remove;
	if (s == "RemoveWithContent")
		return ShareAction::remove_with_content;
	if (s == "EnableSuperSeeding")
		return ShareAction::super_seed;
	return ShareAction::use_default;
}

// Free memory below which adding a torrent is refused (core/session.cpp, add_locked).
constexpr int64_t kMinFreeForAdd = 48LL << 20;

bool is_url(const std::string &s) { return s.starts_with("http://") || s.starts_with("https://"); }

std::string join_path(const std::string &a, const std::string &b)
{
	if (a.empty())
		return b;
	if (a.back() == '/' || a.back() == '\\')
		return a + b;
	return a + "/" + b;
}

bool is_absolute(const std::string &p) { return p.starts_with("/") || p.find(':') != std::string::npos; }

} // namespace

// ---------------------------------------------------------------------------------------------------------------
// Torrent

struct Session::Torrent {
	std::string id;
	lt::torrent_handle handle;
	lt::torrent_status status;
	std::string name_override;
	std::string category;
	std::set<std::string> tags;
	std::string download_path; // incomplete-files folder, if one is used
	double ratio_limit = kUseGlobalRatio;
	int seeding_time_limit = kUseGlobalTime;
	int inactive_seeding_time_limit = kUseGlobalTime;
	std::string share_limits_mode = "Default";
	ShareAction share_action = ShareAction::use_default;
	bool auto_tmm = false;
	bool first_last_piece = false;
	bool has_finished = false;
	std::string stop_condition = "None";
	std::string content_layout = "Original";
	std::string comment;
	// qBittorrent's per-torrent SSL parameters (PEM, for SSL torrents), kept in the resume data as qBt-ssl*.
	std::string ssl_certificate, ssl_private_key, ssl_dh_params;
	// For files the volume needed to store under another name: index -> the name to show (core/fs_rules).
	std::map<int, std::string> display_names;
	// Kept here rather than asked of libtorrent: torrent_handle's getters are synchronous calls into its network
	// thread, which the posix disk back end also does its reads, writes and hashing on, so they can wait seconds
	// (a recheck) and must never be made under mu_.
	int64_t dl_limit = 0, up_limit = 0;
	bool need_save = false;
	bool removed = false;
	bool share_limit_handled = false;
};

// ---------------------------------------------------------------------------------------------------------------
// Construction, start and stop

Session::Session(std::string data_dir, Preferences &prefs) : data_dir_(std::move(data_dir)), prefs_(prefs) {}

Session::~Session() { stop(); }

std::string Session::resume_dir() const { return data_dir_ + "/BT_backup"; }

// BT_backup's file name for a torrent: its ID, as qBittorrent names them, unless the volume can't hold
// "<id>.fastresume.tmp" (FATX's 42 bytes: 40 + 15). Then the ID's first hex digits, as many as fit (27, 108 bits);
// loading takes the full ID from the resume data, not the name.
std::string Session::backup_stem(const std::string &id) const
{
	constexpr size_t kLongestSuffix = std::string_view(".fastresume.tmp").size();
	const size_t limit = fs::rules_for(resume_dir()).max_name_bytes;
	return id.size() + kLongestSuffix <= limit ? id : id.substr(0, limit - kLongestSuffix);
}

// Local peer discovery needs multicast, which XAM doesn't give titles: its start fails ("Protocol not available").
bool Session::lsd_supported()
{
#ifdef __XSDK__
	return false;
#else
	return true;
#endif
}

bool Session::start(std::string *error)
{
	std::error_code ec;
	stdfs::create_directories(resume_dir(), ec);
	if (ec) {
		*error = "can't create " + resume_dir() + ": " + ec.message();
		return false;
	}
	stdfs::create_directories(default_save_path(), ec);

	lt::session_params params;
	// The DHT routing table from the last run, so the DHT doesn't start cold.
	if (const std::string state = read_file(data_dir_ + "/session.state"); !state.empty()) {
		try {
			params = lt::read_session_params(lt::span<const char>(state.data(), static_cast<long>(state.size())),
				lt::session::save_dht_state);
		} catch (const std::exception &) {
		}
	}
	params.settings = engine::console_defaults();
	// What the preferences turn off must be off from the start: the session starts these services as it's made, and
	// apply_preferences() only comes after.
	{
		using sp = lt::settings_pack;
		const json p = prefs_.all();
		auto b = [&](const char *k) { return !p.contains(k) || !p[k].is_boolean() || p[k].get<bool>(); };
		params.settings.set_bool(sp::enable_dht, b("dht"));
		params.settings.set_bool(sp::enable_lsd, lsd_supported() && b("lsd"));
		params.settings.set_bool(sp::enable_upnp, b("upnp"));
		params.settings.set_bool(sp::enable_natpmp, b("upnp"));
	}
	// libtorrent-xenon's threaded posix back end: disk writes, reads and hashing on a thread of their own, not the
	// network thread (which spent ~90% of a 9 MB/s download on them). Taken at start; a restart changes it.
	if (prefs_.value<bool>("disk_thread"))
		params.disk_io_constructor = lt::posix_disk_io_threaded_constructor;
	// qBittorrent's "hashing_threads": with the threaded back end, how many threads hash pieces (taken at start).
	params.settings.set_int(lt::settings_pack::hashing_threads, std::clamp(prefs_.value<int>("hashing_threads"), 1, 4));
	auto id = engine::identity();
	params.settings.set_str(lt::settings_pack::peer_fingerprint, id.get_str(lt::settings_pack::peer_fingerprint));
	params.settings.set_str(lt::settings_pack::user_agent, id.get_str(lt::settings_pack::user_agent));
	session_ = std::make_unique<lt::session>(std::move(params));
	apply_preferences();
	load_state();
	load_saved();
	prefs_.on_change([this](const std::vector<std::string> &) { apply_preferences(); });
	thread_ = std::thread([this] { run(); });
	platform::log(std::format("session: started with {} torrents", torrents_.size()), platform::LogType::info);
	return true;
}

void Session::stop(std::chrono::milliseconds timeout)
{
	if (stopped_.exchange(true) || !session_)
		return;
	// Ask every torrent for resume data and wait for the answers, which the background thread writes.
	{
		std::lock_guard lock(mu_);
		for (auto &[id, t] : torrents_)
			if (t->handle.is_valid() && !t->removed) {
				outstanding_resume_++;
				t->handle.save_resume_data(lt::torrent_handle::save_info_dict | lt::torrent_handle::flush_disk_cache);
			}
	}
	const auto deadline = clock_type::now() + timeout;
	while (outstanding_resume_ > 0 && clock_type::now() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	if (outstanding_resume_ > 0)
		platform::log(std::format("session: {} torrents didn't save resume data in time", outstanding_resume_.load()),
			platform::LogType::warning);
	stopping_ = true;
	platform::log("session: stopping: alert thread", platform::LogType::info);
	if (thread_.joinable())
		thread_.join();
	platform::log("session: stopping: DHT state", platform::LogType::info);
	// The DHT state, for a warm start next time.
	try {
		const auto state = lt::write_session_params_buf(session_->session_state(lt::session::save_dht_state),
			lt::session::save_dht_state);
		write_file_atomic(data_dir_ + "/session.state", std::string(state.begin(), state.end()));
	} catch (const std::exception &) {
	}
	save_stats();
	platform::log("session: stopping: pause", platform::LogType::info);
	session_->pause();
	platform::log("session: stopping: libtorrent's session", platform::LogType::info);
	session_.reset();
	platform::log("session: stopped", platform::LogType::info);
}

// ---------------------------------------------------------------------------------------------------------------
// Preferences -> libtorrent

void Session::apply_preferences()
{
	if (!session_)
		return;
	using sp = lt::settings_pack;
	const json p = prefs_.all();
	auto i = [&](const char *k, int d = 0) { return p.contains(k) && p[k].is_number() ? p[k].get<int>() : d; };
	auto b = [&](const char *k, bool d = false) { return p.contains(k) && p[k].is_boolean() ? p[k].get<bool>() : d; };
	auto s = [&](const char *k) { return p.contains(k) && p[k].is_string() ? p[k].get<std::string>() : std::string(); };

	lt::settings_pack pack;
	const int port = i("listen_port", 6881);
	pack.set_str(sp::listen_interfaces, std::format("0.0.0.0:{}", port));
	pack.set_int(sp::connections_limit, std::max(i("max_connec", 150) <= 0 ? 150 : i("max_connec"), 2));
	pack.set_int(sp::unchoke_slots_limit, i("max_uploads", 20) <= 0 ? -1 : i("max_uploads"));
	const bool alt = alt_speed_;
	pack.set_int(sp::download_rate_limit, alt ? i("alt_dl_limit") : i("dl_limit"));
	pack.set_int(sp::upload_rate_limit, alt ? i("alt_up_limit") : i("up_limit"));
	pack.set_bool(sp::enable_dht, b("dht", true));
	pack.set_bool(sp::enable_lsd, lsd_supported() && b("lsd", true));
	pack.set_bool(sp::enable_upnp, b("upnp", true));
	pack.set_bool(sp::enable_natpmp, b("upnp", true));
	// qBittorrent's encryption: 0 prefer, 1 require, 2 disable.
	const int enc = i("encryption");
	const int policy = enc == 1 ? sp::pe_forced : enc == 2 ? sp::pe_disabled : sp::pe_enabled;
	pack.set_int(sp::out_enc_policy, policy);
	pack.set_int(sp::in_enc_policy, policy);
	pack.set_int(sp::allowed_enc_level, sp::pe_both);
	pack.set_bool(sp::prefer_rc4, enc == 1);
	pack.set_bool(sp::anonymous_mode, b("anonymous_mode"));
	// Queueing: off means no limits.
	const bool queueing = b("queueing_enabled", true);
	pack.set_int(sp::active_downloads, queueing ? i("max_active_downloads", 3) : -1);
	pack.set_int(sp::active_seeds, queueing ? i("max_active_uploads", 3) : -1);
	pack.set_int(sp::active_limit, queueing ? i("max_active_torrents", 5) : -1);
	pack.set_bool(sp::dont_count_slow_torrents, b("dont_count_slow_torrents"));
	pack.set_int(sp::inactive_down_rate, i("slow_torrent_dl_rate_threshold", 2) * 1024);
	pack.set_int(sp::inactive_up_rate, i("slow_torrent_ul_rate_threshold", 2) * 1024);
	pack.set_int(sp::auto_manage_startup, i("slow_torrent_inactive_timer", 60));
	pack.set_int(sp::active_checking, i("max_active_checking_torrents", 1));
	pack.set_bool(sp::rate_limit_ip_overhead, b("limit_tcp_overhead"));
	pack.set_bool(sp::announce_to_all_trackers, b("announce_to_all_trackers"));
	pack.set_bool(sp::announce_to_all_tiers, b("announce_to_all_tiers", true));
	pack.set_str(sp::announce_ip, s("announce_ip"));
	pack.set_int(sp::max_concurrent_http_announces, i("max_concurrent_http_announces", 50));
	pack.set_int(sp::stop_tracker_timeout, i("stop_tracker_timeout", 2));
	pack.set_bool(sp::validate_https_trackers, b("validate_https_tracker_certificate", true));
	pack.set_bool(sp::ssrf_mitigation, b("ssrf_mitigation", true));
	pack.set_bool(sp::no_connect_privileged_ports, b("block_peers_on_privileged_ports"));
	pack.set_bool(sp::allow_multiple_connections_per_ip, b("enable_multi_connections_from_same_ip"));
	pack.set_int(sp::peer_turnover, i("peer_turnover", 4));
	pack.set_int(sp::peer_turnover_cutoff, i("peer_turnover_cutoff", 90));
	pack.set_int(sp::peer_turnover_interval, i("peer_turnover_interval", 300));
	pack.set_int(sp::max_out_request_queue, i("request_queue_size", 250));
	pack.set_int(sp::max_allowed_in_request_queue, i("max_outstanding_block_requests", 500));
	pack.set_int(sp::connection_speed, i("connection_speed", 30));
	// The socket buffers, as qBittorrent passes them (0: the system's). Set on every peer socket as it's made.
	pack.set_int(sp::send_socket_buffer_size, i("socket_send_buffer_size"));
	pack.set_int(sp::recv_socket_buffer_size, i("socket_receive_buffer_size"));
	pack.set_int(sp::file_pool_size, std::clamp(i("file_pool_size", 8), 2, 16));
	pack.set_int(sp::send_buffer_watermark, i("send_buffer_watermark", 256) * 1024);
	pack.set_int(sp::send_buffer_low_watermark, i("send_buffer_low_watermark", 10) * 1024);
	pack.set_int(sp::send_buffer_watermark_factor, i("send_buffer_watermark_factor", 50));
	pack.set_int(sp::max_queued_disk_bytes, i("disk_queue_size", 2 * 1024 * 1024));
	pack.set_int(sp::checking_mem_usage, std::max(1, i("checking_memory_use", 16) * 64));
	pack.set_int(sp::seed_choking_algorithm, i("upload_choking_algorithm", 1));
	pack.set_int(sp::choking_algorithm, i("upload_slots_behavior") == 1 ? sp::rate_based_choker : sp::fixed_slots_choker);
	pack.set_int(sp::mixed_mode_algorithm, i("utp_tcp_mixed_mode") == 1 ? sp::peer_proportional : sp::prefer_tcp);
	// bittorrent_protocol: 0 TCP and uTP, 1 TCP, 2 uTP.
	const int proto = i("bittorrent_protocol");
	pack.set_bool(sp::enable_outgoing_tcp, proto != 2);
	pack.set_bool(sp::enable_incoming_tcp, proto != 2);
	pack.set_bool(sp::enable_outgoing_utp, proto != 1);
	pack.set_bool(sp::enable_incoming_utp, proto != 1);
	if (const std::string nodes = s("dht_bootstrap_nodes"); !nodes.empty()) {
		std::string list;
		std::stringstream ss(nodes);
		std::string node;
		while (std::getline(ss, node, ',')) {
			node.erase(0, node.find_first_not_of(' '));
			node.erase(node.find_last_not_of(' ') + 1);
			if (node.empty())
				continue;
			if (!list.empty())
				list += ",";
			list += node;
		}
		pack.set_str(sp::dht_bootstrap_nodes, list);
	}
	// Proxy (qBittorrent's types: None, HTTP, SOCKS5, SOCKS4).
	const std::string proxy = s("proxy_type");
	int ptype = sp::none;
	const bool auth = b("proxy_auth_enabled");
	if (proxy == "HTTP")
		ptype = auth ? sp::http_pw : sp::http;
	else if (proxy == "SOCKS5")
		ptype = auth ? sp::socks5_pw : sp::socks5;
	else if (proxy == "SOCKS4")
		ptype = sp::socks4;
	pack.set_int(sp::proxy_type, ptype);
	if (ptype != sp::none) {
		pack.set_str(sp::proxy_hostname, s("proxy_ip"));
		pack.set_int(sp::proxy_port, i("proxy_port", 8080));
		pack.set_str(sp::proxy_username, s("proxy_username"));
		pack.set_str(sp::proxy_password, s("proxy_password"));
		pack.set_bool(sp::proxy_hostnames, b("proxy_hostname_lookup", true));
		pack.set_bool(sp::proxy_peer_connections, b("proxy_peer_connections"));
		pack.set_bool(sp::proxy_tracker_connections, b("proxy_bittorrent", true));
	}
	session_->apply_settings(std::move(pack));

	// Per-torrent limits and PeX follow the global settings.
	std::lock_guard lock(mu_);
	const int per_conn = i("max_connec_per_torrent", 60);
	const int per_up = i("max_uploads_per_torrent", 4);
	const bool pex = b("pex", true);
	for (auto &[id, t] : torrents_) {
		if (!t->handle.is_valid())
			continue;
		t->handle.set_max_connections(per_conn <= 0 ? -1 : per_conn);
		t->handle.set_max_uploads(per_up <= 0 ? -1 : per_up);
		if (pex)
			t->handle.unset_flags(lt::torrent_flags::disable_pex);
		else
			t->handle.set_flags(lt::torrent_flags::disable_pex);
	}
	touch();
}

// ---------------------------------------------------------------------------------------------------------------
// Save paths, categories, tags

std::string Session::default_save_path() const
{
	std::string p = prefs_.value<std::string>("save_path");
	return p.empty() ? platform::default_save_path() : p;
}

std::string Session::category_save_path(const std::string &category) const
{
	if (category.empty())
		return default_save_path();
	std::string sub;
	{
		std::lock_guard lock(mu_);
		if (auto it = categories_.find(category); it != categories_.end())
			sub = it->second.save_path;
	}
	if (sub.empty())
		sub = category; // qBittorrent: <default>/<category>
	return is_absolute(sub) ? sub : join_path(default_save_path(), sub);
}

void Session::load_state()
{
	// categories.json, as qBittorrent writes it.
	try {
		const std::string text = read_file(data_dir_ + "/categories.json");
		if (!text.empty()) {
			const json j = json::parse(text);
			for (auto it = j.begin(); it != j.end(); ++it) {
				CategoryOptions o;
				if (it.value().is_object()) {
					o.save_path = it.value().value("save_path", "");
					if (it.value().contains("download_path")) {
						const auto &dp = it.value()["download_path"];
						if (dp.is_string()) {
							o.download_path = dp.get<std::string>();
							o.download_path_enabled = true;
						} else if (dp.is_boolean()) {
							o.download_path = "";
							o.download_path_enabled = false;
						}
					}
				}
				categories_[it.key()] = o;
			}
		}
	} catch (const std::exception &e) {
		platform::log(std::string("session: categories.json: ") + e.what(), platform::LogType::warning);
	}
	try {
		const std::string text = read_file(data_dir_ + "/tags.json");
		if (!text.empty())
			for (const auto &t : json::parse(text))
				if (t.is_string())
					tags_.insert(t.get<std::string>());
	} catch (const std::exception &) {
	}
	try {
		const std::string text = read_file(data_dir_ + "/stats.json");
		if (!text.empty()) {
			const json j = json::parse(text);
			alltime_dl_ = j.value("alltime_dl", int64_t{ 0 });
			alltime_ul_ = j.value("alltime_ul", int64_t{ 0 });
		}
	} catch (const std::exception &) {
	}
}

void Session::save_categories() const
{
	json j = json::object();
	{
		std::lock_guard lock(mu_);
		for (const auto &[name, o] : categories_) {
			json c = { { "save_path", o.save_path } };
			if (o.download_path)
				c["download_path"] = o.download_path_enabled ? json(*o.download_path) : json(false);
			j[name] = c;
		}
	}
	write_file_atomic(data_dir_ + "/categories.json", j.dump(1, '\t'));
}

void Session::save_tags() const
{
	json j = json::array();
	{
		std::lock_guard lock(mu_);
		for (const auto &t : tags_)
			j.push_back(t);
	}
	write_file_atomic(data_dir_ + "/tags.json", j.dump());
}

void Session::save_stats() const
{
	const auto st = stats();
	write_file_atomic(data_dir_ + "/stats.json",
		json{ { "alltime_dl", st.alltime_dl }, { "alltime_ul", st.alltime_ul } }.dump());
}

std::map<std::string, CategoryOptions> Session::categories() const
{
	std::lock_guard lock(mu_);
	return categories_;
}

std::set<std::string> Session::tags() const
{
	std::lock_guard lock(mu_);
	return tags_;
}

bool Session::create_category(const std::string &name, const CategoryOptions &options, std::string *error)
{
	if (name.empty() || name.starts_with('/') || name.ends_with('/') || name.find("//") != std::string::npos) {
		*error = "Incorrect category name";
		return false;
	}
	{
		std::lock_guard lock(mu_);
		if (categories_.contains(name)) {
			*error = "Category already exists";
			return false;
		}
		categories_[name] = options;
	}
	save_categories();
	touch();
	return true;
}

bool Session::edit_category(const std::string &name, const CategoryOptions &options, std::string *error)
{
	{
		std::lock_guard lock(mu_);
		auto it = categories_.find(name);
		if (it == categories_.end()) {
			*error = "Category doesn't exist";
			return false;
		}
		it->second = options;
	}
	save_categories();
	// Torrents in automatic mode follow their category's path.
	std::vector<std::shared_ptr<Torrent>> moving;
	{
		std::lock_guard lock(mu_);
		for (auto &[id, t] : torrents_)
			if (t->auto_tmm && t->category == name)
				moving.push_back(t);
	}
	const std::string path = category_save_path(name);
	for (auto &t : moving)
		t->handle.move_storage(path, lt::move_flags_t::dont_replace);
	touch();
	return true;
}

void Session::remove_categories(const std::vector<std::string> &names)
{
	{
		std::lock_guard lock(mu_);
		for (const auto &n : names) {
			categories_.erase(n);
			for (auto &[id, t] : torrents_)
				if (t->category == n) {
					t->category.clear();
					t->need_save = true;
				}
		}
	}
	save_categories();
	touch();
}

void Session::create_tags(const std::set<std::string> &tags)
{
	{
		std::lock_guard lock(mu_);
		for (const auto &t : tags)
			if (!t.empty())
				tags_.insert(t);
	}
	save_tags();
	touch();
}

void Session::delete_tags(const std::set<std::string> &tags)
{
	{
		std::lock_guard lock(mu_);
		for (const auto &tag : tags) {
			tags_.erase(tag);
			for (auto &[id, t] : torrents_)
				if (t->tags.erase(tag))
					t->need_save = true;
		}
	}
	save_tags();
	touch();
}

// ---------------------------------------------------------------------------------------------------------------
// Resume data (BT_backup)

void Session::write_resume(const std::string &id, const lt::add_torrent_params &p)
{
	std::shared_ptr<Torrent> t = find(id);
	if (!t)
		return;
	lt::entry data = lt::write_resume_data(p);
	// The metadata goes in its own .torrent, as qBittorrent keeps it.
	if (p.ti) {
		auto &dict = data.dict();
		lt::entry metadata(lt::entry::dictionary_t);
		auto &md = metadata.dict();
		for (const char *k : { "info", "creation date", "created by", "comment" }) {
			auto it = dict.find(k);
			if (it != dict.end()) {
				md[k] = std::move(it->second);
				dict.erase(it);
			}
		}
		write_file_atomic(resume_dir() + "/" + backup_stem(id) + ".torrent", bencode_str(metadata));
	}
	std::lock_guard lock(mu_);
	data["qBt-ratioLimit"] = static_cast<int64_t>(t->ratio_limit * 1000);
	data["qBt-seedingTimeLimit"] = t->seeding_time_limit;
	data["qBt-inactiveSeedingTimeLimit"] = t->inactive_seeding_time_limit;
	data["qBt-shareLimitsMode"] = t->share_limits_mode;
	data["qBt-shareLimitAction"] = share_action_name(t->share_action);
	data["qBt-category"] = t->category;
	lt::entry::list_type tags;
	for (const auto &tag : t->tags)
		tags.emplace_back(tag);
	data["qBt-tags"] = tags;
	data["qBt-name"] = t->name_override;
	data["qBt-comment"] = t->comment;
	if (!t->ssl_certificate.empty()) {
		data["qBt-sslCertificate"] = t->ssl_certificate;
		data["qBt-sslPrivateKey"] = t->ssl_private_key;
		data["qBt-sslDhParams"] = t->ssl_dh_params;
	}
	data["qBt-seedStatus"] = t->has_finished ? 1 : 0;
	data["qBt-contentLayout"] = t->content_layout;
	data["qBt-firstLastPiecePriority"] = t->first_last_piece ? 1 : 0;
	data["qBt-stopCondition"] = t->stop_condition;
	if (!t->auto_tmm) {
		data["qBt-savePath"] = p.save_path;
		data["qBt-downloadPath"] = t->download_path;
	}
	// This port's own: the names shown for files the volume stores under shorter ones.
	lt::entry::dictionary_type names;
	for (const auto &[idx, name] : t->display_names)
		names[std::to_string(idx)] = name;
	data["xqb-displayNames"] = names;
	write_file_atomic(resume_dir() + "/" + backup_stem(id) + ".fastresume", bencode_str(data));
}

void Session::save_resume(Torrent &t, bool flush)
{
	if (!t.handle.is_valid() || t.removed)
		return;
	outstanding_resume_++;
	t.handle.save_resume_data(lt::torrent_handle::save_info_dict |
		(flush ? lt::torrent_handle::flush_disk_cache : lt::resume_data_flags_t{}));
	t.need_save = false;
}

void Session::load_saved()
{
	std::error_code ec;
	std::vector<stdfs::path> files;
	for (const auto &e : stdfs::directory_iterator(resume_dir(), ec))
		if (e.path().extension() == ".fastresume")
			files.push_back(e.path());
	for (const auto &path : files) {
		const std::string stem = path.stem().string();
		const std::string buf = read_file(path);
		lt::error_code lec;
		lt::add_torrent_params atp =
			lt::read_resume_data(lt::span<const char>(buf.data(), static_cast<long>(buf.size())), lec);
		if (lec) {
			platform::log("session: can't read " + path.string() + ": " + lec.message(), platform::LogType::warning);
			continue;
		}
		const stdfs::path torrent_file = resume_dir() + "/" + stem + ".torrent";
		if (stdfs::exists(torrent_file, ec)) {
			auto ti = std::make_shared<lt::torrent_info>(torrent_file.string(), lec);
			if (!lec)
				atp.ti = ti;
		}
		// The ID from what the data says, as the name may be a shortened one (backup_stem).
		const lt::info_hash_t hashes = atp.ti ? atp.ti->info_hashes() : atp.info_hashes;
		const std::string id = hashes.has_v1() || hashes.has_v2() ? to_hex_id(hashes) : stem;
		auto t = std::make_shared<Torrent>();
		t->id = id;
		lt::bdecode_node root;
		if (!lt::bdecode(buf.data(), buf.data() + buf.size(), root, lec) && root.type() == lt::bdecode_node::dict_t) {
			t->category = std::string(root.dict_find_string_value("qBt-category"));
			t->name_override = std::string(root.dict_find_string_value("qBt-name"));
			t->comment = std::string(root.dict_find_string_value("qBt-comment"));
			t->ssl_certificate = std::string(root.dict_find_string_value("qBt-sslCertificate"));
			t->ssl_private_key = std::string(root.dict_find_string_value("qBt-sslPrivateKey"));
			t->ssl_dh_params = std::string(root.dict_find_string_value("qBt-sslDhParams"));
			t->has_finished = root.dict_find_int_value("qBt-seedStatus") != 0;
			t->first_last_piece = root.dict_find_int_value("qBt-firstLastPiecePriority") != 0;
			t->ratio_limit = root.dict_find_int_value("qBt-ratioLimit", static_cast<int64_t>(kUseGlobalRatio * 1000)) / 1000.0;
			t->seeding_time_limit = static_cast<int>(root.dict_find_int_value("qBt-seedingTimeLimit", kUseGlobalTime));
			t->inactive_seeding_time_limit =
				static_cast<int>(root.dict_find_int_value("qBt-inactiveSeedingTimeLimit", kUseGlobalTime));
			t->share_limits_mode = std::string(root.dict_find_string_value("qBt-shareLimitsMode", "Default"));
			t->share_action = share_action_from(std::string(root.dict_find_string_value("qBt-shareLimitAction")));
			t->content_layout = std::string(root.dict_find_string_value("qBt-contentLayout", "Original"));
			t->stop_condition = std::string(root.dict_find_string_value("qBt-stopCondition", "None"));
			const auto save_path = root.dict_find_string_value("qBt-savePath");
			t->auto_tmm = root.dict_find_string("qBt-savePath") == lt::bdecode_node();
			if (!save_path.empty())
				atp.save_path = std::string(save_path);
			t->download_path = std::string(root.dict_find_string_value("qBt-downloadPath"));
			if (auto tags = root.dict_find_list("qBt-tags"))
				for (int i = 0; i < tags.list_size(); i++)
					t->tags.insert(std::string(tags.list_string_value_at(i)));
			if (auto names = root.dict_find_dict("xqb-displayNames"))
				for (int i = 0; i < names.dict_size(); i++) {
					auto [k, v] = names.dict_at(i);
					t->display_names[std::atoi(std::string(k).c_str())] = std::string(v.string_value());
				}
		}
		if (t->auto_tmm)
			atp.save_path = category_save_path(t->category);
		t->dl_limit = std::max(0, atp.download_limit);
		t->up_limit = std::max(0, atp.upload_limit);
		if (!t->category.empty() && !categories_.contains(t->category))
			categories_[t->category] = {};
		for (const auto &tag : t->tags)
			tags_.insert(tag);
		lt::torrent_handle h = session_->add_torrent(std::move(atp), lec);
		if (lec) {
			platform::log("session: can't load " + id + ": " + lec.message(), platform::LogType::warning);
			continue;
		}
		t->handle = h;
		t->status = h.status();
		if (!t->ssl_certificate.empty())
			h.set_ssl_certificate_buffer(t->ssl_certificate, t->ssl_private_key, t->ssl_dh_params);
		std::lock_guard lock(mu_);
		torrents_[id] = t;
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Adding

std::optional<std::string> Session::add(const AddParams &params, std::string *error)
{
	lt::add_torrent_params atp;
	lt::error_code ec;
	if (!params.torrent_data.empty()) {
		auto ti = std::make_shared<lt::torrent_info>(
			lt::span<const char>(params.torrent_data.data(), static_cast<long>(params.torrent_data.size())), ec,
			lt::from_span);
		if (ec) {
			*error = "not a valid torrent: " + ec.message();
			return std::nullopt;
		}
		atp.ti = ti;
	} else if (params.source.starts_with("magnet:")) {
		atp = lt::parse_magnet_uri(params.source, ec);
		if (ec) {
			*error = "not a valid magnet link: " + ec.message();
			return std::nullopt;
		}
	} else if (is_url(params.source)) {
		// Fetched in the background (a .torrent URL can be slow, and the API answers at once, as upstream's does).
		AddParams copy = params;
		std::thread([this, copy]() mutable {
			HttpRequest req;
			req.url = copy.source;
			req.ca_pem = ca_bundle();
			req.timeout_ms = 30000;
			std::string err;
			for (int redirects = 0; redirects < 5; redirects++) {
				auto resp = http_request(req, &err);
				if (!resp) {
					platform::log("session: downloading " + copy.source + " failed: " + err, platform::LogType::warning);
					return;
				}
				if (resp->status >= 300 && resp->status < 400 && !resp->header("location").empty()) {
					const std::string loc = resp->header("location");
					if (loc.starts_with("magnet:")) {
						copy.source = loc;
						std::string e;
						if (!add(copy, &e))
							platform::log("session: " + e, platform::LogType::warning);
						return;
					}
					req.url = loc;
					continue;
				}
				if (resp->status != 200) {
					platform::log(std::format("session: downloading {} failed: HTTP {}", copy.source, resp->status),
						platform::LogType::warning);
					return;
				}
				copy.torrent_data.assign(resp->body.begin(), resp->body.end());
				copy.source.clear();
				std::string e;
				if (!add(copy, &e))
					platform::log("session: " + e, platform::LogType::warning);
				return;
			}
		}).detach();
		return std::string();
	} else if (!params.source.empty()) {
		auto ti = std::make_shared<lt::torrent_info>(params.source, ec);
		if (ec) {
			*error = "can't load " + params.source + ": " + ec.message();
			return std::nullopt;
		}
		atp.ti = ti;
	} else {
		*error = "nothing to add";
		return std::nullopt;
	}
	return add_locked(std::move(atp), params, error);
}

std::optional<std::string> Session::add_locked(lt::add_torrent_params atp, const AddParams &params,
	std::string *error)
{
	// The console's memory is 512 MB shared with the GPU: refuse new torrents before it runs out, rather than let an
	// allocation fail somewhere in libtorrent. (The host has plenty; the check never trips there.)
	if (const auto mem = platform::memory(); mem.free_bytes > 0 && mem.free_bytes < kMinFreeForAdd) {
		*error = std::format("Not enough free memory to add another torrent ({} MB free); remove some first",
			mem.free_bytes >> 20);
		platform::log("session: " + *error, platform::LogType::warning);
		return std::nullopt;
	}
	const lt::info_hash_t hashes = atp.ti ? atp.ti->info_hashes() : atp.info_hashes;
	const std::string id = to_hex_id(hashes);
	if (find(id)) {
		*error = "This torrent is already in the list";
		// qBittorrent merges trackers into the existing torrent when asked; do the same.
		if (prefs_.value<bool>("merge_trackers"))
			if (auto t = find(id))
				for (const auto &url : atp.trackers)
					t->handle.add_tracker(lt::announce_entry(url));
		return std::nullopt;
	}

	auto t = std::make_shared<Torrent>();
	t->id = id;
	t->category = params.category.value_or("");
	if (!t->category.empty()) {
		std::lock_guard lock(mu_);
		if (!categories_.contains(t->category)) {
			categories_[t->category] = {};
			t->need_save = true;
		}
	}
	t->tags = params.tags;
	t->auto_tmm = params.auto_tmm.value_or(prefs_.value<bool>("auto_tmm_enabled"));
	t->first_last_piece = params.first_last_piece.value_or(false);
	t->ratio_limit = params.ratio_limit;
	t->seeding_time_limit = params.seeding_time_limit;
	t->inactive_seeding_time_limit = params.inactive_seeding_time_limit;
	t->content_layout = params.content_layout.value_or(prefs_.value<std::string>("torrent_content_layout"));
	t->stop_condition = params.stop_condition.value_or(prefs_.value<std::string>("torrent_stop_condition"));
	if (params.rename)
		t->name_override = *params.rename;
	if (atp.ti)
		t->comment = atp.ti->comment();

	if (t->auto_tmm || !params.save_path || params.save_path->empty())
		atp.save_path = t->auto_tmm ? category_save_path(t->category) : default_save_path();
	else
		atp.save_path = *params.save_path;
	// An incomplete-files folder: download there, move on completion.
	const bool use_dl_path =
		params.download_path ? !params.download_path->empty() : prefs_.value<bool>("temp_path_enabled");
	if (use_dl_path) {
		t->download_path = params.download_path.value_or(prefs_.value<std::string>("temp_path"));
		if (!t->download_path.empty())
			atp.save_path = t->download_path;
	}

	// Flags: qBittorrent's "stopped" is paused and not auto-managed; started is auto-managed (queued by libtorrent).
	atp.flags &= ~lt::torrent_flags::duplicate_is_error;
	const bool stopped = params.stopped.value_or(prefs_.value<bool>("add_stopped_enabled"));
	if (stopped) {
		atp.flags |= lt::torrent_flags::paused;
		atp.flags &= ~lt::torrent_flags::auto_managed;
	} else {
		atp.flags |= lt::torrent_flags::auto_managed;
		atp.flags &= ~lt::torrent_flags::paused;
	}
	if (t->stop_condition == "MetadataReceived" && !atp.ti)
		atp.flags |= lt::torrent_flags::stop_when_ready;
	if (params.sequential.value_or(false))
		atp.flags |= lt::torrent_flags::sequential_download;
	if (params.skip_checking.value_or(false))
		atp.flags |= lt::torrent_flags::seed_mode;
	if (!prefs_.value<bool>("pex"))
		atp.flags |= lt::torrent_flags::disable_pex;
	if (params.dl_limit > 0)
		atp.download_limit = static_cast<int>(params.dl_limit), t->dl_limit = params.dl_limit;
	if (params.up_limit > 0)
		atp.upload_limit = static_cast<int>(params.up_limit), t->up_limit = params.up_limit;
	const int per_conn = prefs_.value<int>("max_connec_per_torrent");
	atp.max_connections = per_conn <= 0 ? -1 : per_conn;
	const int per_up = prefs_.value<int>("max_uploads_per_torrent");
	atp.max_uploads = per_up <= 0 ? -1 : per_up;
	// Extra trackers from the preferences.
	if (prefs_.value<bool>("add_trackers_enabled")) {
		std::stringstream ss(prefs_.value<std::string>("add_trackers"));
		std::string line;
		while (std::getline(ss, line))
			if (!line.empty() && line != "\r")
				atp.trackers.push_back(line.back() == '\r' ? line.substr(0, line.size() - 1) : line);
	}

	if (atp.ti) {
		// File priorities (as the add dialog chose them).
		const int n = atp.ti->num_files();
		if (!params.file_priorities.empty()) {
			atp.file_priorities.resize(static_cast<size_t>(n), lt::default_priority);
			for (int i = 0; i < n && i < static_cast<int>(params.file_priorities.size()); i++)
				atp.file_priorities[static_cast<size_t>(i)] = to_lt_priority(params.file_priorities[static_cast<size_t>(i)]);
		}
		// Fit the files to the volume they're going on.
		const fs::VolumeRules rules = fs::rules_for(atp.save_path);
		std::vector<std::string> paths;
		std::vector<int64_t> sizes;
		const auto &files = atp.ti->files();
		for (lt::file_index_t i : files.file_range()) {
			paths.push_back(files.file_path(i));
			sizes.push_back(files.file_size(i));
		}
		for (const auto &r : fs::plan_renames(paths, rules)) {
			atp.renamed_files[lt::file_index_t(r.file_index)] = r.new_path;
			t->display_names[r.file_index] = paths[static_cast<size_t>(r.file_index)];
		}
		const auto big = fs::oversized_files(sizes, rules);
		if (!big.empty()) {
			atp.file_priorities.resize(static_cast<size_t>(n), lt::default_priority);
			for (int i : big)
				atp.file_priorities[static_cast<size_t>(i)] = lt::dont_download;
			platform::log(std::format("session: {} files of \"{}\" are over 4 GB, which {} can't store; they're skipped",
							  big.size(), atp.ti->name(), rules.type),
				platform::LogType::warning);
		}
		if (!t->display_names.empty())
			platform::log(std::format("session: {} file names of \"{}\" shortened to fit {}", t->display_names.size(),
							  atp.ti->name(), rules.type),
				platform::LogType::info);
	}

	lt::error_code ec;
	lt::torrent_handle h = session_->add_torrent(std::move(atp), ec);
	if (ec) {
		*error = ec.message();
		return std::nullopt;
	}
	t->handle = h;
	t->status = h.status();
	if (params.add_to_top.value_or(prefs_.value<bool>("add_to_top_of_queue")))
		h.queue_position_top();
	{
		std::lock_guard lock(mu_);
		for (const auto &tag : t->tags)
			tags_.insert(tag);
		torrents_[id] = t;
	}
	if (t->first_last_piece && t->status.has_metadata) {
		// toggle_first_last_piece flips the flag and applies it: flip it back first.
		t->first_last_piece = false;
		toggle_first_last_piece({ id });
	}
	save_resume(*t, false);
	save_tags();
	if (t->need_save)
		save_categories();
	touch();
	platform::log(std::format("Added new torrent. Torrent: \"{}\"", t->name_override.empty() ? t->status.name : t->name_override),
		platform::LogType::normal);
	return id;
}

void Session::apply_volume_rules(Torrent &t)
{
	auto ti = t.handle.torrent_file();
	if (!ti)
		return;
	const fs::VolumeRules rules = fs::rules_for(t.status.save_path);
	std::vector<std::string> paths;
	std::vector<int64_t> sizes;
	const auto &files = ti->files();
	for (lt::file_index_t i : files.file_range()) {
		paths.push_back(files.file_path(i));
		sizes.push_back(files.file_size(i));
	}
	for (const auto &r : fs::plan_renames(paths, rules)) {
		{
			std::lock_guard lock(mu_);
			t.display_names[r.file_index] = paths[static_cast<size_t>(r.file_index)];
		}
		t.handle.rename_file(lt::file_index_t(r.file_index), r.new_path);
	}
	const auto big = fs::oversized_files(sizes, rules);
	for (int i : big)
		t.handle.file_priority(lt::file_index_t(i), lt::dont_download);
	t.need_save = true;
}

// ---------------------------------------------------------------------------------------------------------------
// The background thread: alerts, status updates, share limits, watch folders, scheduler, periodic saves

void Session::run()
{
	auto last_tick = clock_type::now() - std::chrono::seconds(10);
	auto last_resume = clock_type::now();
	auto last_watch = clock_type::now() - std::chrono::seconds(10);
	auto last_sched = clock_type::now() - std::chrono::minutes(1);
	while (!stopping_) {
		session_->wait_for_alert(std::chrono::milliseconds(250));
		handle_alerts();
		const auto now = clock_type::now();
		if (now - last_tick >= std::chrono::seconds(1)) {
			last_tick = now;
			session_->post_torrent_updates();
			session_->post_session_stats();
			periodic();
		}
		if (now - last_watch >= std::chrono::seconds(5)) {
			last_watch = now;
			scan_watch_folders();
		}
		if (now - last_sched >= std::chrono::seconds(30)) {
			last_sched = now;
			update_scheduler();
		}
		const int minutes = prefs_.value<int>("save_resume_data_interval");
		if (minutes > 0 && now - last_resume >= std::chrono::minutes(minutes)) {
			last_resume = now;
			std::vector<std::shared_ptr<Torrent>> list;
			{
				std::lock_guard lock(mu_);
				for (auto &[id, t] : torrents_)
					list.push_back(t);
			}
			// need_save_resume_data is a synchronous call into libtorrent: not under mu_.
			for (auto &t : list)
				if (t->handle.is_valid() && !t->removed && t->handle.need_save_resume_data())
					save_resume(*t, false);
			save_stats();
		}
	}
	// Drain the resume-data answers stop() is waiting for.
	const auto deadline = clock_type::now() + std::chrono::seconds(2);
	while (outstanding_resume_ > 0 && clock_type::now() < deadline) {
		session_->wait_for_alert(std::chrono::milliseconds(100));
		handle_alerts();
	}
}

namespace {
struct StatsIndices {
	int dht_nodes = -1, has_incoming = -1, queued_io = -1, peers = -1;
	// For the "perf_log" preference: where a transfer's time goes, logged every 5 s.
	int recv_payload = -1, recv_bytes = -1, write_time = -1, hash_time = -1, read_time = -1, blocks_written = -1,
		on_read = -1, down_disk = -1, down_unchoked = -1, down_requests = -1, redundant = -1;
	StatsIndices()
	{
		dht_nodes = lt::find_metric_idx("dht.dht_nodes");
		has_incoming = lt::find_metric_idx("net.has_incoming_connections");
		queued_io = lt::find_metric_idx("disk.queued_disk_jobs");
		peers = lt::find_metric_idx("peer.num_peers_connected");
		recv_payload = lt::find_metric_idx("net.recv_payload_bytes");
		recv_bytes = lt::find_metric_idx("net.recv_bytes");
		write_time = lt::find_metric_idx("disk.disk_write_time");
		hash_time = lt::find_metric_idx("disk.disk_hash_time");
		read_time = lt::find_metric_idx("disk.disk_read_time");
		blocks_written = lt::find_metric_idx("disk.num_blocks_written");
		on_read = lt::find_metric_idx("net.on_read_counter");
		down_disk = lt::find_metric_idx("peer.num_peers_down_disk");
		down_unchoked = lt::find_metric_idx("peer.num_peers_down_unchoked");
		down_requests = lt::find_metric_idx("peer.num_peers_down_requests");
		redundant = lt::find_metric_idx("net.recv_redundant_bytes");
	}
};
// The previous perf sample, to log differences.
struct PerfSample {
	std::chrono::steady_clock::time_point at{};
	std::vector<int64_t> c;
};
PerfSample g_perf_last;
std::atomic<int> g_dht_nodes{ 0 };
std::atomic<bool> g_has_incoming{ false };
std::atomic<int64_t> g_queued_io{ 0 };
std::atomic<int64_t> g_peers{ 0 };
} // namespace

void Session::handle_alerts()
{
	std::vector<lt::alert *> alerts;
	session_->pop_alerts(&alerts);
	static const StatsIndices idx;
	for (lt::alert *a : alerts) {
		if (auto *su = lt::alert_cast<lt::state_update_alert>(a)) {
			std::lock_guard lock(mu_);
			for (const auto &st : su->status) {
				const std::string id = to_hex_id(st.info_hashes);
				if (auto it = torrents_.find(id); it != torrents_.end())
					it->second->status = st;
			}
			touch();
		} else if (auto *ss = lt::alert_cast<lt::session_stats_alert>(a)) {
			const auto c = ss->counters();
			if (idx.dht_nodes >= 0)
				g_dht_nodes = static_cast<int>(c[static_cast<size_t>(idx.dht_nodes)]);
			if (idx.has_incoming >= 0)
				g_has_incoming = c[static_cast<size_t>(idx.has_incoming)] != 0;
			if (idx.queued_io >= 0)
				g_queued_io = c[static_cast<size_t>(idx.queued_io)];
			if (idx.peers >= 0)
				g_peers = c[static_cast<size_t>(idx.peers)];
			if (prefs_.value<bool>("perf_log")) {
				const auto now = std::chrono::steady_clock::now();
				auto at = [&](int i) { return i >= 0 ? c[static_cast<size_t>(i)] : 0; };
				auto was = [&](int i) {
					return i >= 0 && static_cast<size_t>(i) < g_perf_last.c.size() ? g_perf_last.c[static_cast<size_t>(i)] : 0;
				};
				const double dt = std::chrono::duration<double>(now - g_perf_last.at).count();
				if (!g_perf_last.c.empty() && dt >= 5) {
					auto per_s = [&](int i) { return (at(i) - was(i)) / dt; };
					// Disk times are microseconds summed over jobs: as a share of the wall clock, how busy the
					// network thread was with each (the posix back end runs disk jobs on it).
					auto busy = [&](int i) { return (at(i) - was(i)) / (dt * 1e4); };
					const double blocks = static_cast<double>(at(idx.blocks_written) - was(idx.blocks_written));
					platform::log(std::format(
									  "perf: payload {:.2f} MB/s (wire {:.2f}, redundant {:.2f}); disk busy write {:.0f}% "
									  "hash {:.0f}% read {:.0f}%, {:.2f} ms a block write; {:.0f} socket reads/s; peers "
									  "{} unchoking us, {} we request from, {} waiting on disk",
									  per_s(idx.recv_payload) / 1e6, per_s(idx.recv_bytes) / 1e6, per_s(idx.redundant) / 1e6,
									  busy(idx.write_time), busy(idx.hash_time), busy(idx.read_time),
									  blocks > 0 ? (at(idx.write_time) - was(idx.write_time)) / blocks / 1000.0 : 0.0,
									  per_s(idx.on_read), at(idx.down_unchoked), at(idx.down_requests), at(idx.down_disk)),
						platform::LogType::info);
				}
				if (g_perf_last.c.empty() || dt >= 5) {
					g_perf_last.at = now;
					g_perf_last.c.assign(c.begin(), c.end());
				}
			}
		} else if (auto *sr = lt::alert_cast<lt::save_resume_data_alert>(a)) {
			write_resume(to_hex_id(sr->params.info_hashes), sr->params);
			outstanding_resume_--;
		} else if (lt::alert_cast<lt::save_resume_data_failed_alert>(a)) {
			outstanding_resume_--;
		} else if (auto *mr = lt::alert_cast<lt::metadata_received_alert>(a)) {
			const std::string id = to_hex_id(mr->handle.info_hashes());
			if (auto t = find(id)) {
				t->status = mr->handle.status();
				apply_volume_rules(*t);
				if (t->stop_condition == "MetadataReceived") {
					t->handle.unset_flags(lt::torrent_flags::auto_managed);
					t->handle.pause();
				}
				save_resume(*t, false);
			}
			touch();
		} else if (auto *tf = lt::alert_cast<lt::torrent_finished_alert>(a)) {
			const std::string id = to_hex_id(tf->handle.info_hashes());
			if (auto t = find(id)) {
				const bool first = !t->has_finished;
				t->has_finished = true;
				// Leave the incomplete-files folder.
				if (!t->download_path.empty() && first) {
					const std::string dest = t->auto_tmm ? category_save_path(t->category) : default_save_path();
					t->handle.move_storage(dest, lt::move_flags_t::dont_replace);
					t->download_path.clear();
				}
				save_resume(*t, true);
				if (first)
					platform::log(std::string("Torrent download finished. Torrent: \"") + tf->torrent_name() + "\"",
						platform::LogType::normal);
			}
			touch();
		} else if (auto *cf = lt::alert_cast<lt::torrent_checked_alert>(a)) {
			const std::string id = to_hex_id(cf->handle.info_hashes());
			if (auto t = find(id); t && t->stop_condition == "FilesChecked") {
				t->handle.unset_flags(lt::torrent_flags::auto_managed);
				t->handle.pause();
				t->stop_condition = "None";
			}
			touch();
		} else if (auto *sm = lt::alert_cast<lt::storage_moved_alert>(a)) {
			platform::log(std::format("Moved torrent \"{}\" to \"{}\"", sm->torrent_name(), sm->storage_path()),
				platform::LogType::info);
			if (auto t = find(to_hex_id(sm->handle.info_hashes())))
				save_resume(*t, false);
			touch();
		} else if (auto *smf = lt::alert_cast<lt::storage_moved_failed_alert>(a)) {
			platform::log("Failed to move torrent: " + smf->message(), platform::LogType::critical);
			touch();
		} else if (auto *fr = lt::alert_cast<lt::file_renamed_alert>(a)) {
			if (auto t = find(to_hex_id(fr->handle.info_hashes())))
				save_resume(*t, false);
			touch();
		} else if (lt::alert_cast<lt::torrent_removed_alert>(a) || lt::alert_cast<lt::torrent_deleted_alert>(a)) {
			touch();
		} else if (auto *te = lt::alert_cast<lt::torrent_error_alert>(a)) {
			platform::log(te->message(), platform::LogType::critical);
			touch();
		} else if (auto *fe = lt::alert_cast<lt::file_error_alert>(a)) {
			platform::log(fe->message(), platform::LogType::critical);
			touch();
		} else if (auto *lf = lt::alert_cast<lt::listen_failed_alert>(a)) {
			platform::log(lf->message(), platform::LogType::critical);
		} else if (auto *ls = lt::alert_cast<lt::listen_succeeded_alert>(a)) {
			platform::log(ls->message(), platform::LogType::info);
		} else if (auto *tw = lt::alert_cast<lt::tracker_error_alert>(a)) {
			platform::log(tw->message(), platform::LogType::warning);
			touch();
		} else if (auto *pw = lt::alert_cast<lt::performance_alert>(a)) {
			if (prefs_.value<bool>("performance_warning"))
				platform::log(pw->message(), platform::LogType::warning);
		} else if (a->category() & lt::alert_category::error) {
			platform::log(a->message(), platform::LogType::warning);
		}
	}
}

void Session::periodic()
{
	enforce_share_limits();
	std::vector<std::shared_ptr<Torrent>> list;
	{
		std::lock_guard lock(mu_);
		for (auto &[id, t] : torrents_)
			if (t->need_save && !t->removed)
				list.push_back(t);
	}
	for (auto &t : list)
		save_resume(*t, false);
}

void Session::enforce_share_limits()
{
	const json p = prefs_.all();
	const double g_ratio = p.value("max_ratio_enabled", false) ? p.value("max_ratio", -1.0) : -1.0;
	const int g_seed = p.value("max_seeding_time_enabled", false) ? p.value("max_seeding_time", -1) : -1;
	const int g_inactive =
		p.value("max_inactive_seeding_time_enabled", false) ? p.value("max_inactive_seeding_time", -1) : -1;
	const int g_action = p.value("max_ratio_act", 0);
	const bool g_match_all = p.value("share_limits_mode", std::string("MatchAny")) == "MatchAll";

	std::vector<std::pair<std::shared_ptr<Torrent>, ShareAction>> act;
	{
		std::lock_guard lock(mu_);
		for (auto &[id, t] : torrents_) {
			const auto &st = t->status;
			if (!st.is_seeding || t->share_limit_handled || (st.flags & lt::torrent_flags::paused))
				continue;
			const double ratio = t->ratio_limit == kUseGlobalRatio ? g_ratio : t->ratio_limit;
			const int seed_min = t->seeding_time_limit == kUseGlobalTime ? g_seed : t->seeding_time_limit;
			const int idle_min =
				t->inactive_seeding_time_limit == kUseGlobalTime ? g_inactive : t->inactive_seeding_time_limit;
			const bool match_all =
				t->share_limits_mode == "Default" ? g_match_all : t->share_limits_mode == "MatchAll";
			std::vector<bool> hits;
			if (ratio >= 0) {
				const double r = st.all_time_download > 0
					? static_cast<double>(st.all_time_upload) / static_cast<double>(st.all_time_download)
					: (st.all_time_upload > 0 ? 9999.0 : 0.0);
				hits.push_back(r >= ratio);
			}
			if (seed_min >= 0)
				hits.push_back(st.seeding_duration.count() / 60 >= seed_min);
			if (idle_min >= 0) {
				const auto idle = lt::clock_type::now() - std::max(st.last_upload, st.last_download);
				hits.push_back(std::chrono::duration_cast<std::chrono::minutes>(idle).count() >= idle_min);
			}
			if (hits.empty())
				continue;
			const bool hit = match_all ? std::all_of(hits.begin(), hits.end(), [](bool b) { return b; })
									   : std::any_of(hits.begin(), hits.end(), [](bool b) { return b; });
			if (!hit)
				continue;
			const ShareAction a =
				t->share_action == ShareAction::use_default ? static_cast<ShareAction>(g_action) : t->share_action;
			t->share_limit_handled = true;
			act.emplace_back(t, a);
		}
	}
	for (auto &[t, a] : act) {
		const std::string name = t->status.name;
		switch (a) {
		case ShareAction::remove:
		case ShareAction::remove_with_content:
			platform::log("Torrent reached the share ratio limit. Removing: \"" + name + "\"", platform::LogType::info);
			remove({ t->id }, a == ShareAction::remove_with_content);
			break;
		case ShareAction::super_seed:
			set_super_seeding({ t->id }, true);
			break;
		default:
			platform::log("Torrent reached the share ratio limit. Stopping: \"" + name + "\"", platform::LogType::info);
			stop_torrents({ t->id });
			break;
		}
	}
}

void Session::scan_watch_folders()
{
	const json dirs = prefs_.get("scan_dirs");
	if (!dirs.is_object())
		return;
	for (auto it = dirs.begin(); it != dirs.end(); ++it) {
		const std::string dir = it.key();
		std::error_code ec;
		for (const auto &e : stdfs::directory_iterator(dir, ec)) {
			const std::string path = e.path().string();
			const std::string ext = e.path().extension().string();
			if (ext != ".torrent" && ext != ".magnet")
				continue;
			// Only take files whose size held still since the last scan (a copy over FTP may be in progress).
			const int64_t size = static_cast<int64_t>(e.file_size(ec));
			auto seen = watch_seen_.find(path);
			if (seen == watch_seen_.end() || seen->second != size) {
				watch_seen_[path] = size;
				continue;
			}
			watch_seen_.erase(path);
			AddParams p;
			if (ext == ".magnet") {
				std::string link = read_file(e.path());
				link.erase(link.find_last_not_of(" \r\n\t") + 1);
				p.source = link;
			} else {
				p.source = path;
			}
			// qBittorrent's watched-folder targets: 0 the folder itself, 1 the default path, or a path.
			const json &target = it.value();
			if (target.is_number() && target.get<int>() == 0)
				p.save_path = dir;
			else if (target.is_string())
				p.save_path = target.get<std::string>();
			std::string error;
			const auto id = add(p, &error);
			platform::log(id ? "Watched folder: added " + path : "Watched folder: " + path + ": " + error,
				id ? platform::LogType::info : platform::LogType::warning);
			// Done with it either way: renamed so it isn't taken again (a failed one keeps its name for a look).
			stdfs::rename(e.path(), path + (id ? ".added" : ".failed"), ec);
		}
	}
}

void Session::update_scheduler()
{
	if (!prefs_.value<bool>("scheduler_enabled")) {
		if (alt_speed_from_scheduler_) {
			alt_speed_from_scheduler_ = false;
			set_alt_speed(false);
		}
		return;
	}
	const std::time_t now = std::time(nullptr);
	std::tm tm{};
	localtime_r(&now, &tm);
	const int day = prefs_.value<int>("scheduler_days");
	// 0 every day, 1 weekdays, 2 weekends, 3..9 Monday..Sunday.
	const int wd = tm.tm_wday == 0 ? 7 : tm.tm_wday; // 1 Monday .. 7 Sunday
	bool today = day == 0 || (day == 1 && wd <= 5) || (day == 2 && wd >= 6) || (day >= 3 && day - 2 == wd);
	const int from = prefs_.value<int>("schedule_from_hour") * 60 + prefs_.value<int>("schedule_from_min");
	const int to = prefs_.value<int>("schedule_to_hour") * 60 + prefs_.value<int>("schedule_to_min");
	const int m = tm.tm_hour * 60 + tm.tm_min;
	const bool in = from <= to ? (m >= from && m < to) : (m >= from || m < to);
	const bool want = today && in;
	if (want != alt_speed_.load()) {
		alt_speed_from_scheduler_ = want;
		set_alt_speed(want);
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Reading

std::shared_ptr<Session::Torrent> Session::find(const std::string &id) const
{
	std::lock_guard lock(mu_);
	auto it = torrents_.find(id);
	return it == torrents_.end() ? nullptr : it->second;
}

std::vector<std::shared_ptr<Session::Torrent>> Session::select(const Ids &ids) const
{
	std::lock_guard lock(mu_);
	std::vector<std::shared_ptr<Torrent>> out;
	const bool all = std::find(ids.begin(), ids.end(), "all") != ids.end();
	for (const auto &[id, t] : torrents_)
		if (!t->removed && (all || std::find(ids.begin(), ids.end(), id) != ids.end()))
			out.push_back(t);
	return out;
}

TorrentInfo Session::describe(const Torrent &t) const
{
	const lt::torrent_status &st = t.status;
	TorrentInfo i;
	i.id = t.id;
	if (st.info_hashes.has_v1())
		i.infohash_v1 = lt::aux::to_hex(st.info_hashes.v1);
	if (st.info_hashes.has_v2())
		i.infohash_v2 = lt::aux::to_hex(st.info_hashes.v2);
	i.name = t.name_override.empty() ? st.name : t.name_override;
	if (i.name.empty())
		i.name = t.id;
	i.category = t.category;
	i.tags = t.tags;
	i.comment = t.comment;
	i.has_metadata = st.has_metadata;
	i.auto_tmm = t.auto_tmm;
	i.f_l_piece_prio = t.first_last_piece;
	i.seq_dl = static_cast<bool>(st.flags & lt::torrent_flags::sequential_download);
	i.super_seeding = static_cast<bool>(st.flags & lt::torrent_flags::super_seeding);
	const bool paused = static_cast<bool>(st.flags & lt::torrent_flags::paused);
	const bool auto_managed = static_cast<bool>(st.flags & lt::torrent_flags::auto_managed);
	const bool stopped = paused && !auto_managed;
	const bool queued = paused && auto_managed;
	const bool forced = !paused && !auto_managed;
	i.force_start = forced;
	i.save_path = st.save_path;
	i.download_path = t.download_path;
	i.total_size = st.total;
	i.size = st.total_wanted;
	i.completed = st.total_wanted_done;
	i.amount_left = st.total_wanted - st.total_wanted_done;
	i.progress = st.total_wanted > 0 ? static_cast<double>(st.total_wanted_done) / static_cast<double>(st.total_wanted)
									 : (st.is_seeding ? 1.0 : 0.0);
	i.downloaded = st.all_time_download;
	i.uploaded = st.all_time_upload;
	i.downloaded_session = st.total_payload_download;
	i.uploaded_session = st.total_payload_upload;
	i.total_wasted = st.total_failed_bytes + st.total_redundant_bytes;
	i.dlspeed = st.download_payload_rate;
	i.upspeed = st.upload_payload_rate;
	i.dl_limit = t.dl_limit;
	i.up_limit = t.up_limit;
	i.ratio = st.all_time_download > 0 ? static_cast<double>(st.all_time_upload) / static_cast<double>(st.all_time_download)
									   : (st.all_time_upload > 0 ? -1 : 0);
	if (i.ratio > 9998)
		i.ratio = -1;
	i.ratio_limit = t.ratio_limit;
	i.seeding_time_limit = t.seeding_time_limit;
	i.inactive_seeding_time_limit = t.inactive_seeding_time_limit;
	i.share_limits_mode = t.share_limits_mode;
	i.share_limit_action = share_action_name(t.share_action);
	i.availability = st.distributed_copies;
	i.num_seeds = st.num_seeds;
	i.num_complete = st.num_complete < 0 ? st.list_seeds : st.num_complete;
	i.num_leechs = st.num_peers - st.num_seeds;
	i.num_incomplete = st.num_incomplete < 0 ? st.list_peers - st.list_seeds : st.num_incomplete;
	i.connections = st.num_connections;
	i.connections_limit = st.connections_limit;
	i.queue_position = static_cast<int>(st.queue_position) < 0 ? 0 : static_cast<int>(st.queue_position) + 1;
	i.added_on = st.added_time;
	i.completion_on = st.completed_time > 0 ? st.completed_time : -1;
	i.seen_complete = st.last_seen_complete > 0 ? st.last_seen_complete : -1;
	i.time_active = st.active_duration.count();
	i.seeding_time = st.seeding_duration.count();
	i.reannounce = std::chrono::duration_cast<std::chrono::seconds>(st.next_announce).count();
	i.current_tracker = st.current_tracker;
	i.pieces_num = st.num_pieces;
	if (auto ti = st.torrent_file.lock()) {
		i.pieces_num = ti->num_pieces();
		i.piece_size = ti->piece_length();
		i.is_private = ti->priv();
		i.created_by = ti->creator();
		i.creation_date = ti->creation_date() > 0 ? ti->creation_date() : -1;
		if (i.comment.empty())
			i.comment = ti->comment();
	}
	i.pieces_have = st.num_pieces;
	{
		const auto last = std::max(st.last_upload, st.last_download);
		i.last_activity = last.time_since_epoch().count() > 0
			? now_s() - std::chrono::duration_cast<std::chrono::seconds>(lt::clock_type::now() - last).count()
			: st.added_time;
	}
	const int months = std::max<int64_t>(1, i.time_active / (30 * 24 * 3600));
	i.popularity = i.ratio < 0 ? 0 : i.ratio / months;
	// Content path: the file for a single-file torrent, the top folder otherwise.
	i.content_path = st.save_path;
	i.root_path = "";
	if (auto ti = st.torrent_file.lock()) {
		const auto &files = ti->files();
		int real = 0;
		lt::file_index_t first_real(0);
		for (lt::file_index_t f : files.file_range())
			if (!files.pad_file_at(f)) {
				if (real++ == 0)
					first_real = f;
			}
		if (real == 1) {
			i.content_path = join_path(st.save_path, files.file_path(first_real));
		} else {
			const std::string first = files.file_path(first_real);
			const auto slash = first.find('/');
			if (slash != std::string::npos) {
				i.root_path = join_path(st.save_path, first.substr(0, slash));
				i.content_path = i.root_path;
			}
		}
	}
	// ETA: remaining / current rate (qBittorrent averages; the API is polled often enough for this to be steady).
	if (!st.is_seeding && i.dlspeed > 0)
		i.eta = i.amount_left / i.dlspeed;
	else
		i.eta = 8640000;
	i.trackers_count = 0;
	if (st.errc) {
		i.error = st.errc.message();
	}
	// qBittorrent's state machine (TorrentImpl::updateState).
	if (st.state == lt::torrent_status::checking_resume_data)
		i.state = TorrentState::checkingResumeData;
	else if (st.moving_storage)
		i.state = TorrentState::moving;
	else if (st.errc && st.errc == boost::system::errc::no_such_file_or_directory)
		i.state = TorrentState::missingFiles;
	else if (st.errc)
		i.state = TorrentState::error;
	else if (!st.has_metadata)
		i.state = stopped ? TorrentState::stoppedDL
			: queued      ? TorrentState::queuedDL
			: forced      ? TorrentState::forcedMetaDL
						  : TorrentState::metaDL;
	else if (st.state == lt::torrent_status::checking_files && !stopped)
		i.state = t.has_finished ? TorrentState::checkingUP : TorrentState::checkingDL;
	else if (st.is_finished)
		i.state = stopped ? TorrentState::stoppedUP
			: queued      ? TorrentState::queuedUP
			: forced      ? TorrentState::forcedUP
			: st.upload_payload_rate > 0 ? TorrentState::uploading
										 : TorrentState::stalledUP;
	else
		i.state = stopped ? TorrentState::stoppedDL
			: queued      ? TorrentState::queuedDL
			: forced      ? TorrentState::forcedDL
			: st.download_payload_rate > 0 ? TorrentState::downloading
										   : TorrentState::stalledDL;
	return i;
}

std::vector<TorrentInfo> Session::torrents() const
{
	std::vector<std::shared_ptr<Torrent>> list;
	{
		std::lock_guard lock(mu_);
		for (const auto &[id, t] : torrents_)
			if (!t->removed)
				list.push_back(t);
	}
	std::vector<TorrentInfo> out;
	out.reserve(list.size());
	for (const auto &t : list) {
		std::lock_guard lock(mu_);
		out.push_back(describe(*t));
	}
	// magnet links and tracker counts need calls into the session; leave them for torrent() (the list is polled).
	return out;
}

std::optional<TorrentInfo> Session::torrent(const std::string &id) const
{
	auto t = find(id);
	if (!t || t->removed)
		return std::nullopt;
	TorrentInfo i;
	{
		std::lock_guard lock(mu_);
		i = describe(*t);
	}
	if (t->handle.is_valid()) {
		i.magnet_uri = lt::make_magnet_uri(t->handle);
		i.trackers_count = static_cast<int>(t->handle.trackers().size());
	}
	return i;
}

std::vector<FileInfo> Session::files(const std::string &id) const
{
	std::vector<FileInfo> out;
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return out;
	auto ti = t->handle.torrent_file();
	if (!ti)
		return out;
	const auto progress = t->handle.file_progress(lt::torrent_handle::piece_granularity);
	const auto prios = t->handle.get_file_priorities();
	const auto &files = ti->files();
	std::vector<int> avail;
	t->handle.piece_availability(avail);
	for (lt::file_index_t i : files.file_range()) {
		// Pad files (BEP 47) are libtorrent's, not the user's; qBittorrent hides them too.
		if (files.pad_file_at(i))
			continue;
		FileInfo f;
		f.index = static_cast<int>(i);
		const std::string disk = files.file_path(i);
		{
			std::lock_guard lock(mu_);
			auto it = t->display_names.find(f.index);
			f.name = it != t->display_names.end() ? it->second : disk;
		}
		if (f.name != disk)
			f.disk_name = disk;
		f.size = files.file_size(i);
		const int64_t done = static_cast<size_t>(f.index) < progress.size() ? progress[static_cast<size_t>(f.index)] : 0;
		f.progress = f.size > 0 ? static_cast<double>(done) / static_cast<double>(f.size) : 1.0;
		f.priority = static_cast<size_t>(f.index) < prios.size() ? static_cast<int>(static_cast<std::uint8_t>(prios[static_cast<size_t>(f.index)])) : 4;
		f.is_seed = f.progress >= 1.0;
		const auto range = files.map_file(i, 0, 0);
		const int first = static_cast<int>(range.piece);
		const int last = f.size > 0 ? static_cast<int>(files.map_file(i, f.size - 1, 0).piece) : first;
		f.piece_range = { first, last };
		if (!avail.empty() && f.size > 0) {
			int64_t sum = 0;
			int lowest = INT32_MAX;
			for (int p = first; p <= last && p < static_cast<int>(avail.size()); p++) {
				sum += avail[static_cast<size_t>(p)];
				lowest = std::min(lowest, avail[static_cast<size_t>(p)]);
			}
			f.availability = lowest == INT32_MAX ? -1 : static_cast<double>(lowest);
			(void)sum;
		}
		out.push_back(std::move(f));
	}
	return out;
}

std::vector<TrackerInfo> Session::trackers(const std::string &id) const
{
	std::vector<TrackerInfo> out;
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return out;
	for (const auto &ae : t->handle.trackers()) {
		TrackerInfo ti;
		ti.url = ae.url;
		ti.tier = ae.tier;
		bool working = false, updating = false, tried = false;
		std::string msg;
		for (const auto &ep : ae.endpoints)
			for (const auto &ih : ep.info_hashes) {
				if (ih.updating)
					updating = true;
				if (ih.fails == 0 && ih.start_sent)
					working = true;
				if (ih.start_sent || ih.fails > 0)
					tried = true;
				if (!ih.message.empty())
					msg = ih.message;
				else if (ih.last_error)
					msg = ih.last_error.message();
				ti.num_seeds = std::max(ti.num_seeds, ih.scrape_complete);
				ti.num_leeches = std::max(ti.num_leeches, ih.scrape_incomplete);
				ti.num_downloaded = std::max(ti.num_downloaded, ih.scrape_downloaded);
			}
		ti.status = updating ? 3 : working ? 2 : tried ? 4 : 1;
		ti.msg = msg;
		out.push_back(std::move(ti));
	}
	return out;
}

std::vector<PeerInfo> Session::peers(const std::string &id) const
{
	std::vector<PeerInfo> out;
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return out;
	std::vector<lt::peer_info> peers;
	t->handle.get_peer_info(peers);
	for (const auto &p : peers) {
		PeerInfo pi;
		pi.ip = p.ip.address().to_string();
		pi.port = p.ip.port();
		pi.client = p.client;
		pi.progress = p.progress;
		pi.dl_speed = p.payload_down_speed;
		pi.up_speed = p.payload_up_speed;
		pi.downloaded = p.total_download;
		pi.uploaded = p.total_upload;
		pi.connection = (p.flags & lt::peer_info::utp_socket) ? "μTP" : "BT";
		if (p.connection_type == lt::peer_info::web_seed || p.connection_type == lt::peer_info::http_seed)
			pi.connection = "Web";
		std::string flags;
		if (p.flags & lt::peer_info::interesting)
			flags += (p.flags & lt::peer_info::remote_choked) ? "d " : "D ";
		if (p.flags & lt::peer_info::remote_interested)
			flags += (p.flags & lt::peer_info::choked) ? "u " : "U ";
		if (p.flags & lt::peer_info::optimistic_unchoke)
			flags += "O ";
		if (p.flags & lt::peer_info::snubbed)
			flags += "S ";
		if (!(p.flags & lt::peer_info::local_connection))
			flags += "I ";
		if (p.flags & (lt::peer_info::rc4_encrypted | lt::peer_info::plaintext_encrypted))
			flags += "E ";
		if (p.source & lt::peer_info::dht)
			flags += "H ";
		if (p.source & lt::peer_info::pex)
			flags += "X ";
		if (p.source & lt::peer_info::lsd)
			flags += "L ";
		if (p.flags & lt::peer_info::utp_socket)
			flags += "P ";
		if (!flags.empty())
			flags.pop_back();
		pi.flags = flags;
		out.push_back(std::move(pi));
	}
	return out;
}

std::vector<int> Session::piece_states(const std::string &id) const
{
	std::vector<int> out;
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return out;
	const auto st = t->handle.status(lt::torrent_handle::query_pieces);
	out.resize(static_cast<size_t>(st.pieces.size()), 0);
	for (int i = 0; i < st.pieces.size(); i++)
		if (st.pieces.get_bit(lt::piece_index_t(i)))
			out[static_cast<size_t>(i)] = 2;
	for (const auto &dp : t->handle.get_download_queue())
		if (static_cast<size_t>(static_cast<int>(dp.piece_index)) < out.size())
			out[static_cast<size_t>(static_cast<int>(dp.piece_index))] = 1;
	return out;
}

std::vector<std::string> Session::piece_hashes(const std::string &id) const
{
	std::vector<std::string> out;
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return out;
	auto ti = t->handle.torrent_file();
	if (!ti || !ti->info_hashes().has_v1())
		return out;
	for (lt::piece_index_t i(0); i < lt::piece_index_t(ti->num_pieces()); ++i)
		out.push_back(lt::aux::to_hex(ti->hash_for_piece(i)));
	return out;
}

std::vector<std::string> Session::web_seeds(const std::string &id) const
{
	std::vector<std::string> out;
	if (auto t = find(id); t && t->handle.is_valid())
		for (const auto &u : t->handle.url_seeds())
			out.push_back(u);
	return out;
}

GlobalStats Session::stats() const
{
	GlobalStats g;
	{
		std::lock_guard lock(mu_);
		for (const auto &[id, t] : torrents_) {
			g.dl_rate += t->status.download_payload_rate;
			g.up_rate += t->status.upload_payload_rate;
			g.dl_session += t->status.total_payload_download;
			g.up_session += t->status.total_payload_upload;
		}
	}
	g.alltime_dl = alltime_dl_ + g.dl_session;
	g.alltime_ul = alltime_ul_ + g.up_session;
	g.dht_nodes = g_dht_nodes;
	g.alt_speed = alt_speed_;
	g.queued_io_jobs = g_queued_io;
	g.total_peer_connections = g_peers;
	if (session_) {
		const bool listening = session_->is_listening();
		g.connection_status = !listening ? "disconnected" : g_has_incoming ? "connected" : "firewalled";
		const auto settings = session_->get_settings();
		g.dl_limit = settings.get_int(lt::settings_pack::download_rate_limit);
		g.up_limit = settings.get_int(lt::settings_pack::upload_rate_limit);
	}
	struct statvfs vfs {};
	if (statvfs(default_save_path().c_str(), &vfs) == 0)
		g.free_space = static_cast<int64_t>(vfs.f_bavail) * static_cast<int64_t>(vfs.f_frsize);
	return g;
}

// ---------------------------------------------------------------------------------------------------------------
// Changing torrents

void Session::stop_torrents(const Ids &ids)
{
	for (auto &t : select(ids)) {
		t->handle.unset_flags(lt::torrent_flags::auto_managed);
		t->handle.pause(lt::torrent_handle::graceful_pause);
		t->need_save = true;
	}
	touch();
}

void Session::start_torrents(const Ids &ids)
{
	for (auto &t : select(ids)) {
		t->handle.set_flags(lt::torrent_flags::auto_managed);
		t->handle.resume();
		t->share_limit_handled = false;
		t->need_save = true;
	}
	touch();
}

void Session::force_start(const Ids &ids, bool on)
{
	for (auto &t : select(ids)) {
		if (on) {
			t->handle.unset_flags(lt::torrent_flags::auto_managed);
			t->handle.resume();
		} else {
			t->handle.set_flags(lt::torrent_flags::auto_managed);
		}
		t->need_save = true;
	}
	touch();
}

void Session::recheck(const Ids &ids)
{
	for (auto &t : select(ids))
		t->handle.force_recheck();
	touch();
}

void Session::reannounce(const Ids &ids)
{
	for (auto &t : select(ids)) {
		t->handle.force_reannounce();
		t->handle.force_dht_announce();
	}
}

void Session::remove(const Ids &ids, bool delete_files)
{
	for (auto &t : select(ids)) {
		t->removed = true;
		const std::string name = t->status.name;
		session_->remove_torrent(t->handle, delete_files ? lt::session::delete_files : lt::remove_flags_t{});
		std::error_code ec;
		stdfs::remove(resume_dir() + "/" + backup_stem(t->id) + ".fastresume", ec);
		stdfs::remove(resume_dir() + "/" + backup_stem(t->id) + ".torrent", ec);
		{
			std::lock_guard lock(mu_);
			torrents_.erase(t->id);
		}
		platform::log(std::format("Removed torrent{}. Torrent: \"{}\"", delete_files ? " and deleted its content" : "", name),
			platform::LogType::normal);
	}
	touch();
}

bool Session::set_location(const Ids &ids, const std::string &path, std::string *error)
{
	std::error_code ec;
	stdfs::create_directories(path, ec);
	if (!stdfs::is_directory(path, ec)) {
		*error = "Cannot create the folder " + path;
		return false;
	}
	for (auto &t : select(ids)) {
		t->auto_tmm = false;
		// The posix back end opens files per read and write, so none are held open: the console's rule that open
		// files can't be renamed doesn't get in the way of the move.
		t->handle.move_storage(path, lt::move_flags_t::dont_replace);
		t->need_save = true;
	}
	touch();
	return true;
}

void Session::set_save_path(const Ids &ids, const std::string &path)
{
	std::string err;
	set_location(ids, path, &err);
}

void Session::set_download_path(const Ids &ids, const std::string &path)
{
	for (auto &t : select(ids)) {
		t->download_path = path;
		if (!t->has_finished && !path.empty())
			t->handle.move_storage(path, lt::move_flags_t::dont_replace);
		t->need_save = true;
	}
	touch();
}

bool Session::set_category(const Ids &ids, const std::string &category)
{
	if (!category.empty()) {
		std::lock_guard lock(mu_);
		if (!categories_.contains(category))
			return false;
	}
	for (auto &t : select(ids)) {
		t->category = category;
		if (t->auto_tmm)
			t->handle.move_storage(category_save_path(category), lt::move_flags_t::dont_replace);
		t->need_save = true;
	}
	touch();
	return true;
}

void Session::add_tags(const Ids &ids, const std::set<std::string> &tags)
{
	create_tags(tags);
	for (auto &t : select(ids)) {
		std::lock_guard lock(mu_);
		t->tags.insert(tags.begin(), tags.end());
		t->need_save = true;
	}
	touch();
}

void Session::remove_tags(const Ids &ids, const std::set<std::string> &tags)
{
	for (auto &t : select(ids)) {
		std::lock_guard lock(mu_);
		if (tags.empty())
			t->tags.clear();
		for (const auto &tag : tags)
			t->tags.erase(tag);
		t->need_save = true;
	}
	touch();
}

void Session::set_tags(const Ids &ids, const std::set<std::string> &tags)
{
	create_tags(tags);
	for (auto &t : select(ids)) {
		std::lock_guard lock(mu_);
		t->tags = tags;
		t->need_save = true;
	}
	touch();
}

void Session::set_share_limits(const Ids &ids, double ratio, int seeding_minutes, int inactive_minutes)
{
	for (auto &t : select(ids)) {
		t->ratio_limit = ratio;
		t->seeding_time_limit = seeding_minutes;
		t->inactive_seeding_time_limit = inactive_minutes;
		t->share_limit_handled = false;
		t->need_save = true;
	}
	touch();
}

void Session::set_download_limit(const Ids &ids, int64_t bytes_per_s)
{
	for (auto &t : select(ids)) {
		t->handle.set_download_limit(bytes_per_s <= 0 ? -1 : static_cast<int>(bytes_per_s));
		t->dl_limit = std::max<int64_t>(0, bytes_per_s);
		t->need_save = true;
	}
	touch();
}

void Session::set_upload_limit(const Ids &ids, int64_t bytes_per_s)
{
	for (auto &t : select(ids)) {
		t->handle.set_upload_limit(bytes_per_s <= 0 ? -1 : static_cast<int>(bytes_per_s));
		t->up_limit = std::max<int64_t>(0, bytes_per_s);
		t->need_save = true;
	}
	touch();
}

void Session::toggle_sequential(const Ids &ids)
{
	for (auto &t : select(ids)) {
		if (t->handle.flags() & lt::torrent_flags::sequential_download)
			t->handle.unset_flags(lt::torrent_flags::sequential_download);
		else
			t->handle.set_flags(lt::torrent_flags::sequential_download);
		t->need_save = true;
	}
	touch();
}

void Session::set_sequential(const Ids &ids, bool on)
{
	for (auto &t : select(ids)) {
		if (on)
			t->handle.set_flags(lt::torrent_flags::sequential_download);
		else
			t->handle.unset_flags(lt::torrent_flags::sequential_download);
		t->need_save = true;
	}
	touch();
}

void Session::toggle_first_last_piece(const Ids &ids)
{
	for (auto &t : select(ids)) {
		t->first_last_piece = !t->first_last_piece;
		auto ti = t->handle.torrent_file();
		if (ti) {
			// Raise (or reset) the first and last piece of each wanted file, as TorrentImpl::applyFirstLastPiecePriority.
			auto prios = t->handle.get_piece_priorities();
			const auto fprios = t->handle.get_file_priorities();
			const auto &files = ti->files();
			for (lt::file_index_t i : files.file_range()) {
				if (files.file_size(i) == 0 || (static_cast<size_t>(static_cast<int>(i)) < fprios.size() &&
												   fprios[static_cast<size_t>(static_cast<int>(i))] == lt::dont_download))
					continue;
				const auto first = files.map_file(i, 0, 0).piece;
				const auto last = files.map_file(i, files.file_size(i) - 1, 0).piece;
				const auto p = t->first_last_piece ? lt::top_priority : lt::default_priority;
				prios[static_cast<size_t>(static_cast<int>(first))] = p;
				prios[static_cast<size_t>(static_cast<int>(last))] = p;
			}
			t->handle.prioritize_pieces(prios);
		}
		t->need_save = true;
	}
	touch();
}

void Session::set_super_seeding(const Ids &ids, bool on)
{
	for (auto &t : select(ids)) {
		if (on)
			t->handle.set_flags(lt::torrent_flags::super_seeding);
		else
			t->handle.unset_flags(lt::torrent_flags::super_seeding);
		t->need_save = true;
	}
	touch();
}

SslParams Session::ssl_parameters(const std::string &id) const
{
	std::lock_guard lock(mu_);
	auto it = torrents_.find(id);
	if (it == torrents_.end())
		return {};
	return { it->second->ssl_certificate, it->second->ssl_private_key, it->second->ssl_dh_params };
}

// qBittorrent's TorrentImpl::setSSLParameters: applied to libtorrent and kept in the resume data. The caller checks the
// PEM first (WebUI's torrents/setSSLParameters).
void Session::set_ssl_parameters(const std::string &id, const SslParams &p)
{
	auto t = find(id);
	if (!t)
		return;
	t->ssl_certificate = p.certificate;
	t->ssl_private_key = p.private_key;
	t->ssl_dh_params = p.dh_params;
	t->handle.set_ssl_certificate_buffer(p.certificate, p.private_key, p.dh_params);
	t->need_save = true;
	touch();
}

void Session::set_auto_tmm(const Ids &ids, bool on)
{
	for (auto &t : select(ids)) {
		t->auto_tmm = on;
		if (on)
			t->handle.move_storage(category_save_path(t->category), lt::move_flags_t::dont_replace);
		t->need_save = true;
	}
	touch();
}

bool Session::rename(const std::string &id, const std::string &name)
{
	auto t = find(id);
	if (!t)
		return false;
	t->name_override = name;
	t->need_save = true;
	touch();
	return true;
}

bool Session::rename_file(const std::string &id, const std::string &old_path, const std::string &new_path,
	std::string *error)
{
	auto t = find(id);
	if (!t || !t->handle.is_valid()) {
		*error = "Torrent not found";
		return false;
	}
	auto ti = t->handle.torrent_file();
	if (!ti) {
		*error = "Torrent has no metadata";
		return false;
	}
	const auto &files = ti->files();
	const fs::VolumeRules rules = fs::rules_for(t->status.save_path);
	bool found = false;
	for (lt::file_index_t i : files.file_range()) {
		std::string shown;
		{
			std::lock_guard lock(mu_);
			auto it = t->display_names.find(static_cast<int>(i));
			shown = it != t->display_names.end() ? it->second : files.file_path(i);
		}
		// A file, or a folder: every file under it.
		std::string renamed;
		if (shown == old_path)
			renamed = new_path;
		else if (shown.starts_with(old_path + "/"))
			renamed = new_path + shown.substr(old_path.size());
		else
			continue;
		found = true;
		const std::string disk = fs::fit_path(renamed, rules);
		{
			std::lock_guard lock(mu_);
			if (disk != renamed)
				t->display_names[static_cast<int>(i)] = renamed;
			else
				t->display_names.erase(static_cast<int>(i));
		}
		t->handle.rename_file(i, disk);
	}
	if (!found) {
		*error = "File not found: " + old_path;
		return false;
	}
	t->need_save = true;
	touch();
	return true;
}

bool Session::set_file_priority(const std::string &id, const std::vector<int> &files, int priority)
{
	auto t = find(id);
	if (!t || !t->handle.is_valid() || !t->handle.torrent_file())
		return false;
	auto prios = t->handle.get_file_priorities();
	for (int f : files)
		if (f >= 0 && static_cast<size_t>(f) < prios.size())
			prios[static_cast<size_t>(f)] = to_lt_priority(priority);
	t->handle.prioritize_files(prios);
	t->need_save = true;
	touch();
	return true;
}

void Session::queue_top(const Ids &ids)
{
	for (auto &t : select(ids))
		t->handle.queue_position_top();
	touch();
}

void Session::queue_bottom(const Ids &ids)
{
	for (auto &t : select(ids))
		t->handle.queue_position_bottom();
	touch();
}

void Session::queue_up(const Ids &ids)
{
	for (auto &t : select(ids))
		t->handle.queue_position_up();
	touch();
}

void Session::queue_down(const Ids &ids)
{
	for (auto &t : select(ids))
		t->handle.queue_position_down();
	touch();
}

bool Session::add_trackers(const std::string &id, const std::vector<std::string> &urls)
{
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return false;
	for (const auto &u : urls)
		if (!u.empty())
			t->handle.add_tracker(lt::announce_entry(u));
	t->need_save = true;
	touch();
	return true;
}

bool Session::edit_tracker(const std::string &id, const std::string &old_url, const std::string &new_url,
	std::string *error)
{
	auto t = find(id);
	if (!t || !t->handle.is_valid()) {
		*error = "Torrent not found";
		return false;
	}
	auto list = t->handle.trackers();
	bool found = false;
	for (auto &ae : list) {
		if (ae.url == new_url) {
			*error = "New tracker URL already exists";
			return false;
		}
		if (ae.url == old_url) {
			ae.url = new_url;
			found = true;
		}
	}
	if (!found) {
		*error = "Tracker not found";
		return false;
	}
	t->handle.replace_trackers(list);
	t->handle.force_reannounce();
	t->need_save = true;
	touch();
	return true;
}

bool Session::remove_trackers(const std::string &id, const std::vector<std::string> &urls)
{
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return false;
	auto list = t->handle.trackers();
	std::erase_if(list, [&](const lt::announce_entry &ae) {
		return std::find(urls.begin(), urls.end(), ae.url) != urls.end();
	});
	t->handle.replace_trackers(list);
	t->need_save = true;
	touch();
	return true;
}

void Session::add_peers(const Ids &ids, const std::vector<std::string> &peers)
{
	for (auto &t : select(ids))
		for (const auto &p : peers) {
			const auto colon = p.rfind(':');
			if (colon == std::string::npos)
				continue;
			boost::system::error_code ec;
			const auto addr = boost::asio::ip::make_address(p.substr(0, colon), ec);
			if (ec)
				continue;
			t->handle.connect_peer(
				lt::tcp::endpoint(addr, static_cast<unsigned short>(std::atoi(p.substr(colon + 1).c_str()))));
		}
}

bool Session::add_web_seeds(const std::string &id, const std::vector<std::string> &urls)
{
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return false;
	for (const auto &u : urls)
		t->handle.add_url_seed(u);
	t->need_save = true;
	touch();
	return true;
}

bool Session::remove_web_seeds(const std::string &id, const std::vector<std::string> &urls)
{
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return false;
	for (const auto &u : urls)
		t->handle.remove_url_seed(u);
	t->need_save = true;
	touch();
	return true;
}

std::vector<char> Session::export_torrent(const std::string &id) const
{
	auto t = find(id);
	if (!t || !t->handle.is_valid())
		return {};
	auto ti = t->handle.torrent_file_with_hashes();
	if (!ti)
		return {};
	lt::create_torrent ct(*ti);
	for (const auto &ae : t->handle.trackers())
		ct.add_tracker(ae.url, ae.tier);
	std::vector<char> out;
	lt::bencode(std::back_inserter(out), ct.generate());
	return out;
}

// ---------------------------------------------------------------------------------------------------------------
// Global speed

void Session::set_alt_speed(bool on)
{
	alt_speed_ = on;
	apply_preferences();
	platform::log(on ? "Alternative speed limits on" : "Alternative speed limits off", platform::LogType::info);
}

void Session::set_global_limits(std::optional<int64_t> dl, std::optional<int64_t> up)
{
	json changes = json::object();
	const bool alt = alt_speed_;
	if (dl)
		changes[alt ? "alt_dl_limit" : "dl_limit"] = std::max<int64_t>(0, *dl);
	if (up)
		changes[alt ? "alt_up_limit" : "up_limit"] = std::max<int64_t>(0, *up);
	prefs_.set(changes);
}

} // namespace xqb
