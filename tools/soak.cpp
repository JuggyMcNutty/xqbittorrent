// xqb-soak: the Session under load, with memory watched (the console has 512 MB shared with the GPU).
//   xqb-soak <dir> [torrents] [mb_each]
// Makes `torrents` torrents of `mb_each` MB, seeds them all from one session and downloads them all into a second
// over loopback (so up to 2 x torrents x peers connections), checks every file, then restarts the leech session and
// checks it loads every torrent back from BT_backup as complete. Prints memory (platform::memory) every few seconds.
// The console build (tests/console/soak_main.cpp) runs the same with progress on screen.
#include "soak.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>
#include <thread>

#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>

#include "core/preferences.hpp"
#include "core/session.hpp"
#include "platform/platform.hpp"
#include "platform/progress.hpp"

namespace xqb::soak {

namespace stdfs = std::filesystem;

namespace {

int64_t mb(int64_t b) { return b >> 20; }

std::vector<char> make(const stdfs::path &root, const std::string &name, int64_t bytes, uint32_t seed)
{
	stdfs::create_directories(root / name);
	std::mt19937 rng(seed);
	{
		std::ofstream out(root / name / "data.bin", std::ios::binary);
		std::vector<char> block(1 << 16);
		for (int64_t left = bytes; left > 0;) {
			for (auto &c : block)
				c = static_cast<char>(rng());
			const auto n = static_cast<std::streamsize>(std::min<int64_t>(left, static_cast<int64_t>(block.size())));
			out.write(block.data(), n);
			left -= n;
		}
	}
	lt::file_storage fs;
	lt::add_files(fs, (root / name).string());
	lt::create_torrent ct(fs, 256 * 1024);
	lt::set_piece_hashes(ct, root.string());
	std::vector<char> buf;
	lt::bencode(std::back_inserter(buf), ct.generate());
	return buf;
}

void prefs_for(Preferences &p, const std::string &save)
{
	p.set({ { "listen_port", 0 }, { "dht", false }, { "lsd", false }, { "upnp", false }, { "save_path", save },
		{ "enable_multi_connections_from_same_ip", true }, { "queueing_enabled", false } });
}

} // namespace

bool run(const std::string &dir, int torrents, int mb_each, std::string *report)
{
	const stdfs::path root = dir;
	std::error_code ec;
	stdfs::remove_all(root, ec);
	stdfs::create_directories(root / "seed-data", ec);
	const auto m0 = platform::memory();
	progress::phase("making torrents", torrents, "torrents");
	std::vector<std::vector<char>> files;
	for (int i = 0; i < torrents; i++) {
		files.push_back(make(root / "seed-data", std::format("t{:03}", i), static_cast<int64_t>(mb_each) << 20, static_cast<uint32_t>(i + 1)));
		progress::advance();
	}

	Preferences seed_prefs((root / "seed-prefs.json").string());
	prefs_for(seed_prefs, (root / "seed-data").string());
	Session seeder((root / "seed-state").string(), seed_prefs);
	std::string error;
	if (!seeder.start(&error)) {
		*report = "seeder: " + error;
		return false;
	}
	std::vector<std::string> ids;
	for (auto &f : files) {
		AddParams p;
		p.torrent_data = f;
		p.skip_checking = true;
		ids.push_back(*seeder.add(p, &error));
	}
	int port = 0;
	for (int i = 0; i < 100 && !port; i++) {
		port = seeder.native().listen_port();
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}

	// The leech's preferences outlive each of its sessions (a Session keeps a reference).
	Preferences leech_prefs((root / "leech-prefs.json").string());
	prefs_for(leech_prefs, (root / "leech-data").string());
	const auto run_leech = [&](bool add) {
		auto leech = std::make_unique<Session>((root / "leech-state").string(), leech_prefs);
		leech->start(&error);
		if (add)
			for (auto &f : files) {
				AddParams p;
				p.torrent_data = f;
				leech->add(p, &error);
			}
		return leech;
	};

	auto leech = run_leech(true);
	const auto start = std::chrono::steady_clock::now();
	progress::phase("downloading over loopback", torrents, "torrents");
	int64_t peak_used = 0;
	int done = 0;
	auto last_print = start;
	while (std::chrono::steady_clock::now() - start < std::chrono::minutes(30)) {
		done = 0;
		for (const auto &t : leech->torrents())
			done += state_is_seeding(t.state) ? 1 : 0;
		progress::set_done(done);
		for (const auto &id : ids)
			leech->add_peers({ id }, { std::format("127.0.0.1:{}", port) });
		const auto m = platform::memory();
		peak_used = std::max(peak_used, m.used_bytes);
		if (std::chrono::steady_clock::now() - last_print > std::chrono::seconds(5)) {
			last_print = std::chrono::steady_clock::now();
			const auto st = leech->stats();
			platform::log(std::format("soak: {}/{} done, {} MB/s, {} peers, memory {} MB used, {} MB free", done, torrents,
				st.dl_rate / 1e6, st.total_peer_connections, mb(m.used_bytes), mb(m.free_bytes)));
		}
		if (done == torrents)
			break;
		std::this_thread::sleep_for(std::chrono::seconds(1));
	}
	const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	if (done != torrents) {
		*report = std::format("only {}/{} finished in {:.0f} s", done, torrents, secs);
		return false;
	}
	// Restart the leech: every torrent comes back complete from BT_backup.
	leech->stop();
	leech.reset();
	progress::phase("restarting and loading resume data", 0, "torrents");
	leech = run_leech(false);
	int back = 0;
	for (int i = 0; i < 300; i++) {
		back = 0;
		for (const auto &t : leech->torrents())
			back += state_is_seeding(t.state) ? 1 : 0;
		if (back == torrents)
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
	}
	leech->stop();
	seeder.stop();
	const auto m1 = platform::memory();
	*report = std::format("{} torrents x {} MB in {:.1f} s ({:.1f} MB/s); after restart {}/{} complete; memory peak {} "
						  "MB used (start {} MB, end {} MB)",
		torrents, mb_each, secs, static_cast<double>(torrents) * mb_each / secs, back, torrents, mb(peak_used),
		mb(m0.used_bytes), mb(m1.used_bytes));
	return back == torrents;
}

} // namespace xqb::soak

#ifndef XQB_SOAK_NO_MAIN
int main(int argc, char **argv)
{
	if (argc < 2) {
		std::fprintf(stderr, "usage: %s <dir> [torrents] [mb_each]\n", argv[0]);
		return 2;
	}
	const int n = argc > 2 ? std::atoi(argv[2]) : 40;
	const int size = argc > 3 ? std::atoi(argv[3]) : 4;
	std::string report;
	const bool ok = xqb::soak::run(argv[1], n, size, &report);
	std::printf("%s: soak: %s\n", ok ? "PASS" : "FAIL", report.c_str());
	return ok ? 0 : 1;
}
#endif
