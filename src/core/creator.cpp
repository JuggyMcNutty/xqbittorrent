#include "core/creator.hpp"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>

#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>

#include "core/session.hpp"
#include "platform/platform.hpp"

namespace xqb {

namespace stdfs = std::filesystem;

namespace {

int64_t now_s()
{
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
		.count();
}

std::string new_id()
{
	static std::mt19937_64 rng(std::random_device{}());
	return std::format("{:016x}", rng());
}

constexpr size_t kMaxTasks = 32;

} // namespace

TorrentCreator::TorrentCreator(std::string data_dir, Session &session)
	: data_dir_(std::move(data_dir)), session_(session)
{
	thread_ = std::thread([this] { run(); });
}

TorrentCreator::~TorrentCreator()
{
	stopping_ = true;
	cv_.notify_all();
	if (thread_.joinable())
		thread_.join();
}

std::optional<std::string> TorrentCreator::add(const CreatorParams &params)
{
	std::lock_guard lock(mu_);
	size_t active = 0;
	for (const auto &[id, t] : tasks_)
		if (t.status == "Queued" || t.status == "Running")
			active++;
	if (active >= kMaxTasks)
		return std::nullopt;
	CreatorTask t;
	t.id = new_id();
	t.params = params;
	t.time_added = now_s();
	tasks_[t.id] = t;
	queue_.push_back(t.id);
	cv_.notify_all();
	return t.id;
}

std::vector<CreatorTask> TorrentCreator::tasks() const
{
	std::lock_guard lock(mu_);
	std::vector<CreatorTask> out;
	for (const auto &[id, t] : tasks_)
		out.push_back(t);
	return out;
}

std::optional<CreatorTask> TorrentCreator::task(const std::string &id) const
{
	std::lock_guard lock(mu_);
	auto it = tasks_.find(id);
	if (it == tasks_.end())
		return std::nullopt;
	return it->second;
}

std::optional<std::vector<char>> TorrentCreator::file(const std::string &id) const
{
	std::string path;
	{
		std::lock_guard lock(mu_);
		auto it = tasks_.find(id);
		if (it == tasks_.end() || it->second.status != "Finished")
			return std::nullopt;
		path = it->second.torrent_file_path;
	}
	std::ifstream in(path, std::ios::binary);
	if (!in)
		return std::nullopt;
	return std::vector<char>(std::istreambuf_iterator<char>(in), {});
}

bool TorrentCreator::remove(const std::string &id)
{
	std::lock_guard lock(mu_);
	auto it = tasks_.find(id);
	if (it == tasks_.end() || it->second.status == "Running")
		return false;
	std::erase(queue_, id);
	tasks_.erase(it);
	return true;
}

void TorrentCreator::run()
{
	while (!stopping_) {
		std::string id;
		{
			std::unique_lock lock(mu_);
			cv_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
			if (stopping_)
				return;
			id = queue_.front();
			queue_.pop_front();
			auto &t = tasks_[id];
			t.status = "Running";
			t.time_started = now_s();
		}
		create(id);
	}
}

void TorrentCreator::create(const std::string &id)
{
	CreatorParams p;
	{
		std::lock_guard lock(mu_);
		p = tasks_[id].params;
	}
	auto fail = [&](const std::string &error) {
		std::lock_guard lock(mu_);
		auto &t = tasks_[id];
		t.status = "Failed";
		t.error = error;
		t.time_finished = now_s();
		platform::log("Torrent creation failed: " + error, platform::LogType::warning);
	};
	try {
		std::string source = p.source_path;
		while (source.size() > 1 && (source.back() == '/' || source.back() == '\\'))
			source.pop_back();
		std::error_code ec;
		if (!stdfs::exists(source, ec)) {
			fail("Source doesn't exist: " + source);
			return;
		}
		lt::file_storage files;
		const bool ignore_dot = p.ignore_dotfiles;
		lt::add_files(files, source, [ignore_dot](const std::string &path) {
			if (!ignore_dot)
				return true;
			const auto name = stdfs::path(path).filename().string();
			return name.empty() || name[0] != '.';
		});
		if (files.num_files() == 0) {
			fail("No files to create a torrent from");
			return;
		}
		lt::create_flags_t flags{};
		if (p.format == "v1")
			flags |= lt::create_torrent::v1_only;
		else if (p.format == "v2")
			flags |= lt::create_torrent::v2_only;
		lt::create_torrent ct(files, p.piece_size, flags);
		for (size_t tier = 0; tier < p.trackers.size(); tier++)
			for (const auto &url : p.trackers[tier])
				ct.add_tracker(url, static_cast<int>(tier));
		for (const auto &u : p.url_seeds)
			ct.add_url_seed(u);
		ct.set_creator("xqbittorrent");
		ct.set_comment(p.comment.c_str());
		ct.set_priv(p.is_private);
		const std::string parent = stdfs::path(source).parent_path().string();
		const int pieces = ct.num_pieces();
		lt::set_piece_hashes(ct, parent.empty() ? "." : parent, [&](lt::piece_index_t done) {
			std::lock_guard lock(mu_);
			tasks_[id].progress = 100.0 * (static_cast<int>(done) + 1) / std::max(1, pieces);
		});
		lt::entry e = ct.generate();
		if (!p.source.empty())
			e["info"]["source"] = p.source;
		std::vector<char> buf;
		lt::bencode(std::back_inserter(buf), e);

		std::string out = p.torrent_file_path;
		if (out.empty()) {
			stdfs::create_directories(data_dir_ + "/created", ec);
			out = data_dir_ + "/created/" + stdfs::path(source).filename().string() + ".torrent";
		}
		{
			std::ofstream f(out, std::ios::binary | std::ios::trunc);
			if (!f) {
				fail("Can't write " + out);
				return;
			}
			f.write(buf.data(), static_cast<std::streamsize>(buf.size()));
		}
		{
			std::lock_guard lock(mu_);
			auto &t = tasks_[id];
			t.status = "Finished";
			t.progress = 100;
			t.torrent_file_path = out;
			t.piece_size = ct.piece_length();
			t.time_finished = now_s();
		}
		platform::log("Torrent created: " + out, platform::LogType::info);
		if (p.start_seeding) {
			AddParams a;
			a.torrent_data = buf;
			a.save_path = parent;
			a.skip_checking = true;
			std::string error;
			if (!session_.add(a, &error))
				platform::log("Couldn't seed the created torrent: " + error, platform::LogType::warning);
		}
	} catch (const std::exception &e) {
		fail(e.what());
	}
}

} // namespace xqb
