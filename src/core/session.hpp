#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <libtorrent/session.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_status.hpp>

#include "core/preferences.hpp"

// qBittorrent's torrent model on libtorrent, without Qt (upstream: src/base/bittorrent/sessionimpl.cpp,
// torrentimpl.cpp). One Session per process; the WebUI API and the console UI both call it, from any thread.
//
// State on disk, in qBittorrent's layout under the data directory:
//   BT_backup/<id>.fastresume  libtorrent resume data plus qBittorrent's qBt-* keys (category, tags, share limits…)
//   BT_backup/<id>.torrent     the metadata, kept apart as qBittorrent does
//   categories.json            {name: {save_path, download_path, ratio_limit, …}}
//   tags.json                  ["tag", …]
//   stats.json                 all-time totals
namespace xqb {

// qBittorrent's torrent states (BitTorrent::TorrentState), as the API names them.
enum class TorrentState {
	unknown,
	forcedDL,
	downloading,
	forcedMetaDL,
	metaDL,
	stalledDL,
	forcedUP,
	uploading,
	stalledUP,
	checkingResumeData,
	queuedDL,
	queuedUP,
	checkingUP,
	checkingDL,
	stoppedDL,
	stoppedUP,
	moving,
	missingFiles,
	error,
};
const char *state_name(TorrentState s);
bool state_is_downloading(TorrentState s);
bool state_is_seeding(TorrentState s);
bool state_is_stopped(TorrentState s);
bool state_is_active(TorrentState s);
bool state_is_errored(TorrentState s);

// qBittorrent's share limit values: ratio and minutes; -2 "use the global limit", -1 "no limit".
constexpr double kUseGlobalRatio = -2;
constexpr double kNoRatioLimit = -1;
constexpr int kUseGlobalTime = -2;
constexpr int kNoTimeLimit = -1;
enum class ShareAction { use_default = -1, stop = 0, remove = 1, super_seed = 2, remove_with_content = 3 };

struct CategoryOptions {
	std::string save_path;                    // relative to the default save path if not absolute; "" = default
	std::optional<std::string> download_path; // nullopt: as the global setting; "" with enabled=false: off
	bool download_path_enabled = false;
};

struct FileInfo {
	int index = 0;
	std::string name;      // the path the torrent gives (shown to the user)
	std::string disk_name; // where it's stored, if the volume needed a shorter name
	int64_t size = 0;
	double progress = 0;
	int priority = 1; // qBittorrent's: 0 skip, 1 normal, 6 high, 7 max
	bool is_seed = false;
	std::vector<int> piece_range;
	double availability = -1;
};

struct TrackerInfo {
	std::string url;
	int tier = 0;
	int status = 0; // 0 disabled, 1 not contacted, 2 working, 3 updating, 4 not working
	int num_peers = -1, num_seeds = -1, num_leeches = -1, num_downloaded = -1;
	std::string msg;
};

struct PeerInfo {
	std::string ip;
	int port = 0;
	std::string client, peer_id_client, connection, flags, flags_desc, country, country_code, files;
	double progress = 0, relevance = 0;
	int64_t dl_speed = 0, up_speed = 0, downloaded = 0, uploaded = 0;
};

// One torrent as the API and the UI see it: libtorrent's status plus qBittorrent's fields.
struct SslParams {
	std::string certificate, private_key, dh_params;
};

struct TorrentInfo {
	std::string id; // qBittorrent's torrent ID: the truncated v2 info hash if there is one, else v1, as hex
	std::string infohash_v1, infohash_v2;
	std::string name, magnet_uri, comment, created_by, category, current_tracker;
	std::set<std::string> tags;
	std::string save_path, download_path, content_path, root_path;
	TorrentState state = TorrentState::unknown;
	bool has_metadata = false, is_private = false, seq_dl = false, f_l_piece_prio = false, super_seeding = false,
		 force_start = false, auto_tmm = false;
	int64_t total_size = 0, size = 0, completed = 0, amount_left = 0, downloaded = 0, uploaded = 0,
			downloaded_session = 0, uploaded_session = 0, total_wasted = 0;
	int64_t dlspeed = 0, upspeed = 0, dl_limit = 0, up_limit = 0;
	double progress = 0, ratio = 0, availability = -1, popularity = 0;
	double ratio_limit = kUseGlobalRatio, max_ratio = -1;
	int seeding_time_limit = kUseGlobalTime, inactive_seeding_time_limit = kUseGlobalTime;
	int max_seeding_time = -1, max_inactive_seeding_time = -1;
	std::string share_limits_mode = "Default", share_limit_action = "Default";
	int64_t eta = 8640000; // qBittorrent's "infinity"
	int queue_position = 0;  // 1-based; 0 when not queued
	int num_seeds = 0, num_complete = 0, num_leechs = 0, num_incomplete = 0, connections = 0, connections_limit = 0;
	int pieces_num = 0, piece_size = 0, pieces_have = 0, trackers_count = 0;
	int64_t added_on = 0, completion_on = -1, seen_complete = -1, last_activity = 0, creation_date = -1;
	int64_t time_active = 0, seeding_time = 0, reannounce = 0;
	std::string error;
};

struct GlobalStats {
	int64_t dl_rate = 0, up_rate = 0, dl_session = 0, up_session = 0;
	int64_t alltime_dl = 0, alltime_ul = 0;
	int dht_nodes = 0;
	std::string connection_status = "disconnected"; // connected / firewalled / disconnected
	bool alt_speed = false;
	int64_t dl_limit = 0, up_limit = 0;
	int64_t free_space = -1;
	int64_t queued_io_jobs = 0, read_cache_hits = 0, total_peer_connections = 0;
};

struct AddParams {
	std::string source; // magnet link, .torrent path or http(s) URL of a .torrent
	std::vector<char> torrent_data; // or the .torrent's bytes (WebUI uploads)
	std::optional<std::string> save_path, download_path, category, rename;
	std::set<std::string> tags;
	std::optional<bool> stopped, skip_checking, sequential, first_last_piece, auto_tmm, add_to_top;
	std::optional<std::string> content_layout, stop_condition;
	int64_t dl_limit = -1, up_limit = -1;
	double ratio_limit = kUseGlobalRatio;
	int seeding_time_limit = kUseGlobalTime, inactive_seeding_time_limit = kUseGlobalTime;
	std::vector<int> file_priorities;
};

class Session {
public:
	Session(std::string data_dir, Preferences &prefs);
	~Session();
	Session(const Session &) = delete;
	Session &operator=(const Session &) = delete;

	// Starts libtorrent, loads the saved torrents and starts the background thread. Returns false (error set) if the
	// data directory can't be used.
	bool start(std::string *error);
	// Saves resume data for every torrent (waits up to timeout), then stops libtorrent. Safe to call twice.
	void stop(std::chrono::milliseconds timeout = std::chrono::seconds(10));

	// Adding. Returns the new torrent's ID, or nullopt with error ("already added" is an error, as upstream's
	// "Fails." answer). URLs are fetched in the background: the ID is then empty and the torrent appears later.
	std::optional<std::string> add(const AddParams &params, std::string *error);

	// Reading.
	std::vector<TorrentInfo> torrents() const;
	std::optional<TorrentInfo> torrent(const std::string &id) const;
	std::vector<FileInfo> files(const std::string &id) const;
	std::vector<TrackerInfo> trackers(const std::string &id) const;
	std::vector<PeerInfo> peers(const std::string &id) const;
	std::vector<int> piece_states(const std::string &id) const; // 0 missing, 1 downloading, 2 have
	std::vector<std::string> piece_hashes(const std::string &id) const;
	std::vector<std::string> web_seeds(const std::string &id) const;
	GlobalStats stats() const;
	std::map<std::string, CategoryOptions> categories() const;
	std::set<std::string> tags() const;
	// Monotonic counter bumped whenever any torrent, category or tag changes (the sync API and UI poll it).
	uint64_t generation() const { return generation_.load(); }

	// Changing torrents; ids may be {"all"}. Unknown IDs are skipped.
	using Ids = std::vector<std::string>;
	void stop_torrents(const Ids &ids);
	void start_torrents(const Ids &ids);
	void force_start(const Ids &ids, bool on);
	void recheck(const Ids &ids);
	void reannounce(const Ids &ids);
	void remove(const Ids &ids, bool delete_files);
	bool set_location(const Ids &ids, const std::string &path, std::string *error);
	void set_save_path(const Ids &ids, const std::string &path);
	void set_download_path(const Ids &ids, const std::string &path);
	bool set_category(const Ids &ids, const std::string &category);
	void add_tags(const Ids &ids, const std::set<std::string> &tags);
	void remove_tags(const Ids &ids, const std::set<std::string> &tags);
	void set_tags(const Ids &ids, const std::set<std::string> &tags);
	void set_share_limits(const Ids &ids, double ratio, int seeding_minutes, int inactive_minutes);
	void set_download_limit(const Ids &ids, int64_t bytes_per_s);
	void set_upload_limit(const Ids &ids, int64_t bytes_per_s);
	void toggle_sequential(const Ids &ids);
	void set_sequential(const Ids &ids, bool on);
	void toggle_first_last_piece(const Ids &ids);
	void set_super_seeding(const Ids &ids, bool on);
	// qBittorrent's per-torrent SSL parameters (torrents/SSLParameters, setSSLParameters), PEM text.
	SslParams ssl_parameters(const std::string &id) const;
	void set_ssl_parameters(const std::string &id, const SslParams &p);
	void set_auto_tmm(const Ids &ids, bool on);
	bool rename(const std::string &id, const std::string &name);
	bool rename_file(const std::string &id, const std::string &old_path, const std::string &new_path,
		std::string *error);
	bool set_file_priority(const std::string &id, const std::vector<int> &files, int priority);
	void queue_top(const Ids &ids);
	void queue_bottom(const Ids &ids);
	void queue_up(const Ids &ids);
	void queue_down(const Ids &ids);
	bool add_trackers(const std::string &id, const std::vector<std::string> &urls);
	bool edit_tracker(const std::string &id, const std::string &old_url, const std::string &new_url,
		std::string *error);
	bool remove_trackers(const std::string &id, const std::vector<std::string> &urls);
	void add_peers(const Ids &ids, const std::vector<std::string> &peers);
	bool add_web_seeds(const std::string &id, const std::vector<std::string> &urls);
	bool remove_web_seeds(const std::string &id, const std::vector<std::string> &urls);
	std::vector<char> export_torrent(const std::string &id) const;

	// Categories and tags.
	bool create_category(const std::string &name, const CategoryOptions &options, std::string *error);
	bool edit_category(const std::string &name, const CategoryOptions &options, std::string *error);
	void remove_categories(const std::vector<std::string> &names);
	void create_tags(const std::set<std::string> &tags);
	void delete_tags(const std::set<std::string> &tags);

	// Global speed.
	void set_alt_speed(bool on);
	bool alt_speed() const { return alt_speed_; }
	void set_global_limits(std::optional<int64_t> dl, std::optional<int64_t> up);

	// Takes changed preferences into the engine (called by the Preferences listener).
	void apply_preferences();
	// False on the console, where LSD stays off whatever the preferences say.
	static bool lsd_supported();

	// Save paths: the default, and a category's (absolute).
	std::string default_save_path() const;
	std::string category_save_path(const std::string &category) const;

	lt::session &native() { return *session_; }

private:
	struct Torrent;
	void run();
	void handle_alerts();
	void periodic();
	void scan_watch_folders();
	void enforce_share_limits();
	void update_scheduler();
	void save_resume(Torrent &t, bool flush);
	void write_resume(const std::string &id, const lt::add_torrent_params &p);
	void load_saved();
	void save_categories() const;
	void save_tags() const;
	void save_stats() const;
	void load_state();
	void apply_volume_rules(Torrent &t);
	std::optional<std::string> add_locked(lt::add_torrent_params atp, const AddParams &params, std::string *error);
	std::vector<std::shared_ptr<Torrent>> select(const Ids &ids) const;
	std::shared_ptr<Torrent> find(const std::string &id) const;
	TorrentInfo describe(const Torrent &t) const;
	void touch() { generation_++; }
	std::string resume_dir() const;
	std::string backup_stem(const std::string &id) const;

	std::string data_dir_;
	Preferences &prefs_;
	std::unique_ptr<lt::session> session_;
	mutable std::mutex mu_;
	std::map<std::string, std::shared_ptr<Torrent>> torrents_;
	std::map<std::string, CategoryOptions> categories_;
	std::set<std::string> tags_;
	std::atomic<uint64_t> generation_{ 1 };
	std::atomic<bool> alt_speed_{ false };
	bool alt_speed_from_scheduler_ = false;
	int64_t alltime_dl_ = 0, alltime_ul_ = 0;
	int64_t session_dl_base_ = 0, session_ul_base_ = 0;
	std::thread thread_;
	std::atomic<bool> stopping_{ false };
	std::atomic<bool> stopped_{ false };
	std::condition_variable cv_;
	std::atomic<int> outstanding_resume_{ 0 };
	std::map<std::string, int64_t> watch_seen_; // watch-folder file -> size last seen, to wait for complete copies
};

std::string to_hex_id(const lt::info_hash_t &hashes);

} // namespace xqb
