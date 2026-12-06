// The Session (core/session) end to end on the host: adding, states, categories and tags, limits, resume data across
// a restart, the watch folder, and FATX's name rules applied to a torrent.
#include "core/preferences.hpp"
#include "core/session.hpp"
#include "test.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>

namespace stdfs = std::filesystem;

namespace {

struct TempDir {
	stdfs::path path;
	explicit TempDir(const char *name)
	{
		path = stdfs::temp_directory_path() / name;
		stdfs::remove_all(path);
		stdfs::create_directories(path);
	}
	~TempDir() { stdfs::remove_all(path); }
};

// A torrent of `files` (relative path -> size), written under dir/content, with its .torrent bytes.
std::vector<char> make_torrent(const stdfs::path &dir, const std::vector<std::pair<std::string, int64_t>> &files)
{
	std::mt19937 rng(7);
	for (const auto &[rel, size] : files) {
		const auto p = dir / "content" / rel;
		stdfs::create_directories(p.parent_path());
		std::ofstream out(p, std::ios::binary);
		for (int64_t i = 0; i < size; i++)
			out.put(static_cast<char>(rng()));
	}
	lt::file_storage fs;
	lt::add_files(fs, (dir / "content").string());
	lt::create_torrent ct(fs, 16 * 1024);
	ct.add_tracker("http://127.0.0.1:1/announce");
	lt::set_piece_hashes(ct, dir.string());
	std::vector<char> buf;
	lt::bencode(std::back_inserter(buf), ct.generate());
	return buf;
}

template <typename F>
bool wait_for(F pred, int ms = 5000)
{
	for (int i = 0; i < ms / 20; i++) {
		if (pred())
			return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	return pred();
}

} // namespace

TEST(session_add_stop_start_remove)
{
	TempDir dir("xqb-session-basic");
	xqb::Preferences prefs((dir.path / "preferences.json").string());
	prefs.set({ { "save_path", (dir.path / "dl").string() }, { "listen_port", 0 }, { "dht", false }, { "lsd", false },
		{ "upnp", false } });
	xqb::Session s(dir.path.string(), prefs);
	std::string error;
	CHECK(s.start(&error));

	xqb::AddParams p;
	p.torrent_data = make_torrent(dir.path / "src", { { "a.bin", 50000 }, { "sub/b.bin", 70000 } });
	p.category = "linux";
	p.tags = { "iso", "test" };
	p.stopped = true;
	const auto id = s.add(p, &error);
	CHECK(id.has_value());
	CHECK_EQ(id->size(), 40u);

	auto t = s.torrent(*id);
	CHECK(t.has_value());
	CHECK_EQ(t->name, "content");
	CHECK_EQ(t->category, "linux");
	CHECK(t->tags.contains("iso"));
	CHECK(s.categories().contains("linux"));
	CHECK(s.tags().contains("test"));
	CHECK(wait_for([&] { return xqb::state_is_stopped(s.torrent(*id)->state); }));
	CHECK_EQ(s.files(*id).size(), 2u);

	// Adding the same torrent again fails, as qBittorrent's API does.
	CHECK(!s.add(p, &error).has_value());

	s.start_torrents({ *id });
	CHECK(wait_for([&] { return !xqb::state_is_stopped(s.torrent(*id)->state); }));
	s.stop_torrents({ "all" });
	CHECK(wait_for([&] { return xqb::state_is_stopped(s.torrent(*id)->state); }));

	s.set_download_limit({ *id }, 100 * 1024);
	CHECK(wait_for([&] { return s.torrent(*id)->dl_limit == 100 * 1024; }));
	s.set_share_limits({ *id }, 2.0, 60, -1);
	CHECK_EQ(s.torrent(*id)->ratio_limit, 2.0);
	CHECK(s.rename(*id, "Renamed"));
	CHECK_EQ(s.torrent(*id)->name, "Renamed");

	s.remove({ *id }, false);
	CHECK(!s.torrent(*id).has_value());
	CHECK(!stdfs::exists(dir.path / "BT_backup" / (*id + ".fastresume")));
	s.stop();
}

TEST(session_resume_data_survives_a_restart)
{
	TempDir dir("xqb-session-resume");
	std::string id;
	{
		xqb::Preferences prefs((dir.path / "preferences.json").string());
		prefs.set({ { "save_path", (dir.path / "dl").string() }, { "listen_port", 0 }, { "dht", false },
			{ "lsd", false }, { "upnp", false } });
		xqb::Session s(dir.path.string(), prefs);
		std::string error;
		CHECK(s.start(&error));
		std::string err;
		xqb::CategoryOptions films;
		films.save_path = "Films";
		CHECK(s.create_category("movies", films, &err));
		xqb::AddParams p;
		p.torrent_data = make_torrent(dir.path / "src", { { "movie.mkv", 40000 } });
		p.category = "movies";
		p.auto_tmm = true;
		p.tags = { "hd" };
		p.stopped = true;
		id = *s.add(p, &error);
		s.set_share_limits({ id }, 1.5, -1, -1);
		CHECK_EQ(s.torrent(id)->save_path, (dir.path / "dl" / "Films").string());
		s.stop();
	}
	CHECK(stdfs::exists(dir.path / "BT_backup" / (id + ".fastresume")));
	CHECK(stdfs::exists(dir.path / "BT_backup" / (id + ".torrent")));
	CHECK(stdfs::exists(dir.path / "categories.json"));
	{
		xqb::Preferences prefs((dir.path / "preferences.json").string());
		prefs.load();
		xqb::Session s(dir.path.string(), prefs);
		std::string error;
		CHECK(s.start(&error));
		auto t = s.torrent(id);
		CHECK(t.has_value());
		CHECK_EQ(t->category, "movies");
		CHECK(t->tags.contains("hd"));
		CHECK(t->auto_tmm);
		CHECK_EQ(t->ratio_limit, 1.5);
		CHECK(s.categories().at("movies").save_path == "Films");
		CHECK(wait_for([&] { return xqb::state_is_stopped(s.torrent(id)->state); }));
		s.stop();
	}
}

TEST(session_watch_folder_adds_torrents)
{
	TempDir dir("xqb-session-watch");
	const auto watch = dir.path / "watch";
	stdfs::create_directories(watch);
	xqb::Preferences prefs((dir.path / "preferences.json").string());
	prefs.set({ { "save_path", (dir.path / "dl").string() }, { "listen_port", 0 }, { "dht", false }, { "lsd", false },
		{ "upnp", false }, { "add_stopped_enabled", true }, { "scan_dirs", { { watch.string(), 1 } } } });
	xqb::Session s(dir.path.string(), prefs);
	std::string error;
	CHECK(s.start(&error));
	const auto bytes = make_torrent(dir.path / "src", { { "w.bin", 20000 } });
	{
		std::ofstream out(watch / "dropped.torrent", std::ios::binary);
		out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
	}
	// Two scans five seconds apart: the first sees the file, the second takes it once its size held still.
	CHECK(wait_for([&] { return s.torrents().size() == 1; }, 15000));
	CHECK(wait_for([&] { return stdfs::exists(watch / "dropped.torrent.added"); }, 2000));
	s.stop();
}

// FATX holds names of at most 42 bytes: BT_backup's "<40 hex>.fastresume" (51) and ".torrent" (48) are shortened, and a
// restart still finds the torrent under its full ID.
TEST(session_fatx_resume_data_survives_a_restart)
{
	TempDir dir("xqb-session-fatx-resume");
	setenv("XQB_FS_RULES", "fatx", 1);
	std::string id;
	{
		xqb::Preferences prefs((dir.path / "preferences.json").string());
		prefs.set({ { "save_path", (dir.path / "dl").string() }, { "listen_port", 0 }, { "dht", false },
			{ "lsd", false }, { "upnp", false } });
		xqb::Session s(dir.path.string(), prefs);
		std::string error;
		CHECK(s.start(&error));
		xqb::AddParams p;
		p.torrent_data = make_torrent(dir.path / "src", { { "a.bin", 50000 } });
		p.stopped = true;
		p.tags = { "kept" };
		id = *s.add(p, &error);
		CHECK_EQ(id.size(), 40u);
		s.stop();
	}
	size_t backups = 0;
	for (const auto &e : stdfs::directory_iterator(dir.path / "BT_backup")) {
		CHECK(e.path().filename().string().size() <= 42);
		backups++;
	}
	CHECK_EQ(backups, 2u);
	{
		xqb::Preferences prefs((dir.path / "preferences.json").string());
		prefs.load();
		xqb::Session s(dir.path.string(), prefs);
		std::string error;
		CHECK(s.start(&error));
		auto t = s.torrent(id);
		CHECK(t.has_value());
		if (t)
			CHECK(t->tags.contains("kept"));
		s.remove({ id }, false);
		s.stop();
	}
	CHECK(stdfs::is_empty(dir.path / "BT_backup"));
	unsetenv("XQB_FS_RULES");
}

TEST(session_fatx_rules_shorten_long_names)
{
	TempDir dir("xqb-session-fatx");
	setenv("XQB_FS_RULES", "fatx", 1);
	xqb::Preferences prefs((dir.path / "preferences.json").string());
	prefs.set({ { "save_path", (dir.path / "dl").string() }, { "listen_port", 0 }, { "dht", false }, { "lsd", false },
		{ "upnp", false } });
	xqb::Session s(dir.path.string(), prefs);
	std::string error;
	CHECK(s.start(&error));
	xqb::AddParams p;
	const std::string long_name = "A.Really.Long.Episode.Name.That.FATX.Cannot.Hold.S01E01.mkv";
	p.torrent_data = make_torrent(dir.path / "src", { { long_name, 30000 }, { "ok.txt", 10 } });
	p.skip_checking = false;
	const auto id = s.add(p, &error);
	CHECK(id.has_value());
	const auto files = s.files(*id);
	CHECK_EQ(files.size(), 2u);
	bool saw = false;
	for (const auto &f : files)
		if (f.name == "content/" + long_name) {
			saw = true;
			CHECK(!f.disk_name.empty());
			const auto leaf = f.disk_name.substr(f.disk_name.rfind('/') + 1);
			CHECK(leaf.size() <= 42);
			CHECK(leaf.ends_with(".mkv"));
		}
	CHECK(saw);
	unsetenv("XQB_FS_RULES");
	s.stop();
}
