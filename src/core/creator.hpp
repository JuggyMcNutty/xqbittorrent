#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// qBittorrent's torrent creator (upstream: src/base/bittorrent/torrentcreator.cpp, torrentcreationmanager.cpp): tasks
// queued and run one at a time on a worker thread, with progress, as /api/v2/torrentcreator/* exposes them.
namespace xqb {

class Session;

struct CreatorParams {
	std::string source_path;       // a file or a folder
	std::string torrent_file_path; // where to write the .torrent; empty: <data>/created/<name>.torrent
	bool is_private = false;
	bool ignore_dotfiles = true;
	std::string format = "hybrid"; // "v1", "v2", "hybrid"
	int piece_size = 0;            // bytes; 0 picks one
	std::string comment, source;
	std::vector<std::vector<std::string>> trackers; // tiers
	std::vector<std::string> url_seeds;
	bool start_seeding = false;
};

struct CreatorTask {
	std::string id;
	CreatorParams params;
	std::string status = "Queued"; // Queued, Running, Finished, Failed
	double progress = 0;           // 0..100
	std::string error, torrent_file_path;
	int64_t time_added = 0, time_started = 0, time_finished = 0; // unix seconds
	int piece_size = 0;
};

class TorrentCreator {
public:
	TorrentCreator(std::string data_dir, Session &session);
	~TorrentCreator();

	// Returns the task's ID, or nullopt if too many are queued (upstream answers 409 "Too many active tasks").
	std::optional<std::string> add(const CreatorParams &params);
	std::vector<CreatorTask> tasks() const;
	std::optional<CreatorTask> task(const std::string &id) const;
	// The .torrent bytes of a finished task.
	std::optional<std::vector<char>> file(const std::string &id) const;
	bool remove(const std::string &id);

private:
	void run();
	void create(const std::string &id);

	std::string data_dir_;
	Session &session_;
	mutable std::mutex mu_;
	std::condition_variable cv_;
	std::map<std::string, CreatorTask> tasks_;
	std::deque<std::string> queue_;
	std::atomic<bool> stopping_{ false };
	std::thread thread_;
};

} // namespace xqb
