// Shared by the host unit tests and the console test title (tests/console/console_test.cpp).
#include "lt_check.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>
#include <thread>
#include <vector>

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/posix_disk_io.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>

#include "core/engine_settings.hpp"
#include "platform/platform.hpp"

namespace xqb::checks {

namespace {

namespace fs = std::filesystem;
using clock_type = std::chrono::steady_clock;

lt::settings_pack quiet_settings(const std::string &listen)
{
	// The app's own defaults (core/engine_settings), so the check measures what the app will run with.
	lt::settings_pack p = engine::console_defaults();
	p.set_str(lt::settings_pack::listen_interfaces, listen);
	p.set_bool(lt::settings_pack::enable_dht, false);
	p.set_bool(lt::settings_pack::enable_lsd, false);
	p.set_bool(lt::settings_pack::enable_upnp, false);
	p.set_bool(lt::settings_pack::enable_natpmp, false);
	p.set_bool(lt::settings_pack::allow_multiple_connections_per_ip, true);
	p.set_int(lt::settings_pack::alert_mask, lt::alert_category::error | lt::alert_category::status |
			lt::alert_category::connect | lt::alert_category::peer | lt::alert_category::storage |
			lt::alert_category::peer_log);
	// uTP over loopback adds nothing to this check; TCP is what the console's reactor is tested with.
	p.set_bool(lt::settings_pack::enable_outgoing_utp, false);
	p.set_bool(lt::settings_pack::enable_incoming_utp, false);
	return p;
}

bool write_random(const fs::path &path, int64_t bytes, uint32_t seed)
{
	std::ofstream out(path, std::ios::binary);
	std::mt19937 rng(seed);
	std::vector<char> block(64 * 1024);
	for (int64_t left = bytes; left > 0;) {
		for (auto &c : block)
			c = static_cast<char>(rng());
		const auto n = static_cast<std::streamsize>(std::min<int64_t>(left, static_cast<int64_t>(block.size())));
		out.write(block.data(), n);
		left -= n;
	}
	return static_cast<bool>(out);
}

bool same_files(const fs::path &a, const fs::path &b)
{
	std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
	if (!fa || !fb)
		return false;
	std::vector<char> ba(64 * 1024), bb(64 * 1024);
	while (true) {
		fa.read(ba.data(), static_cast<std::streamsize>(ba.size()));
		fb.read(bb.data(), static_cast<std::streamsize>(bb.size()));
		if (fa.gcount() != fb.gcount())
			return false;
		if (!std::equal(ba.begin(), ba.begin() + fa.gcount(), bb.begin()))
			return false;
		if (fa.gcount() == 0 || !fa)
			return fb.gcount() == 0 || !fb ? true : false;
	}
}

// The alerts a failed transfer explains itself with (both sessions'), newest last.
std::vector<std::string> g_alert_log;

void collect(lt::session &s, const char *who)
{
	std::vector<lt::alert *> alerts;
	s.pop_alerts(&alerts);
	// The first 120: a stalled transfer goes wrong at the start (handshake, bitfield, interest).
	for (auto *a : alerts)
		if (g_alert_log.size() < 120)
			g_alert_log.push_back(std::string(who) + ": " + a->message());
}

std::string first_error(lt::session &s)
{
	std::vector<lt::alert *> alerts;
	s.pop_alerts(&alerts);
	for (auto *a : alerts)
		if (a->category() & lt::alert_category::error)
			return a->message();
	return "";
}

} // namespace

bool lt_loopback_transfer(const std::string &dir, int64_t bytes, std::string *report, bool disk_thread, bool v1_only)
{
	std::error_code fs_ec;
	fs::remove_all(fs::path(dir) / "seed", fs_ec);
	fs::remove_all(fs::path(dir) / "leech", fs_ec);
	fs::create_directories(fs::path(dir) / "seed" / "payload", fs_ec);
	fs::create_directories(fs::path(dir) / "leech", fs_ec);
	const fs::path seed_dir = fs::path(dir) / "seed";
	// Two files, so piece boundaries cross a file boundary; the first at most 64 MiB, so a big run's second file goes
	// past 2 GiB (newlib's 32-bit off_t limit, which libtorrent-xenon works around).
	const int64_t a = std::min<int64_t>(bytes / 3, 64LL << 20), b = bytes - a;
	if (!write_random(seed_dir / "payload" / "a.bin", a, 1) || !write_random(seed_dir / "payload" / "b.bin", b, 2)) {
		*report = "couldn't write the payload";
		return false;
	}

	lt::file_storage files;
	lt::add_files(files, (seed_dir / "payload").string());
	lt::create_torrent ct(files, 256 * 1024, v1_only ? lt::create_torrent::v1_only : lt::create_flags_t{});
	lt::error_code ec;
	lt::set_piece_hashes(ct, seed_dir.string(), ec);
	if (ec) {
		*report = "set_piece_hashes: " + ec.message();
		return false;
	}
	std::vector<char> buf;
	lt::bencode(std::back_inserter(buf), ct.generate());
	auto ti = std::make_shared<lt::torrent_info>(buf, lt::from_span);

	lt::session_params seed_params(quiet_settings("0.0.0.0:0"));
	lt::session_params leech_params(quiet_settings("0.0.0.0:0"));
	if (disk_thread) {
		seed_params.disk_io_constructor = lt::posix_disk_io_threaded_constructor;
		leech_params.disk_io_constructor = lt::posix_disk_io_threaded_constructor;
	}
	lt::session seeder{ std::move(seed_params) };
	lt::session leecher{ std::move(leech_params) };

	lt::add_torrent_params sp;
	sp.ti = ti;
	sp.save_path = seed_dir.string();
	sp.flags |= lt::torrent_flags::seed_mode;
	auto seed_handle = seeder.add_torrent(sp);

	// Wait for the seeder's listen port.
	int port = 0;
	for (int i = 0; i < 100 && port == 0; i++) {
		port = seeder.listen_port();
		if (!port)
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	if (!port) {
		*report = "the seeder didn't listen: " + first_error(seeder);
		return false;
	}

	lt::add_torrent_params lp;
	lp.ti = ti;
	lp.save_path = (fs::path(dir) / "leech").string();
	lp.peers.emplace_back(boost::asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(port));
	auto leech_handle = leecher.add_torrent(lp);

	const auto start = clock_type::now();
	const auto deadline = start + std::chrono::seconds(std::max<int64_t>(60, bytes / (256 * 1024)));
	bool done = false;
	g_alert_log.clear();
	while (clock_type::now() < deadline) {
		collect(seeder, "seed");
		collect(leecher, "leech");
		const auto st = leech_handle.status();
		if (st.is_seeding) {
			done = true;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
	const double secs = std::chrono::duration<double>(clock_type::now() - start).count();
	const auto st = leech_handle.status();
	if (!done) {
		struct Cleanup {
			std::string dir;
			~Cleanup()
			{
				std::error_code e;
				fs::remove_all(fs::path(dir), e);
			}
		} cleanup{ dir };
		std::string err = first_error(leecher);
		if (err.empty())
			err = first_error(seeder);
		*report = std::format("not finished after {:.0f} s: {}/{} bytes, {} peers{}{}", secs, st.total_wanted_done,
			st.total_wanted, st.num_peers, err.empty() ? "" : "; ", err);
		std::vector<lt::peer_info> peers;
		leech_handle.get_peer_info(peers);
		for (const auto &p : peers)
			*report += std::format("\n  peer {} flags {:x} source {:x} down {} up {} queue {} reqs {}", p.ip.address().to_string(),
				static_cast<uint32_t>(p.flags), static_cast<uint32_t>(static_cast<std::uint8_t>(p.source)), p.total_download, p.total_upload,
				p.download_queue_length, p.requests_in_buffer);
		*report += std::format("\n  leech state {} seed state {}", static_cast<int>(st.state),
			static_cast<int>(seed_handle.status().state));
		for (const auto &l : g_alert_log)
			*report += "\n  " + l;
		return false;
	}
	// Close the leech's files before comparing (the console can't read some files another handle is writing).
	leecher.remove_torrent(leech_handle);
	seeder.remove_torrent(seed_handle);
	std::this_thread::sleep_for(std::chrono::milliseconds(500));
	const bool same = same_files(seed_dir / "payload" / "a.bin", fs::path(dir) / "leech" / "payload" / "a.bin") &&
		same_files(seed_dir / "payload" / "b.bin", fs::path(dir) / "leech" / "payload" / "b.bin");
	// Both copies go: the console's disk is shared with games, and the 3 GB run takes 6 GB.
	fs::remove_all(fs::path(dir), fs_ec);
	const auto mem = platform::memory();
	*report = std::format("{} bytes in {:.1f} s ({:.1f} MB/s), {} MB used, {} MB free{}", bytes, secs,
		bytes / secs / 1e6, mem.used_bytes >> 20, mem.free_bytes >> 20, same ? "" : "; the files differ");
	return same;
}

bool lt_download(const std::string &magnet_or_file, const std::string &dir, const std::string &peer, int timeout_s,
	std::string *report)
{
	lt::settings_pack p = quiet_settings("0.0.0.0:6881");
	p.set_bool(lt::settings_pack::enable_dht, true);
	p.set_bool(lt::settings_pack::enable_lsd, true);
	p.set_bool(lt::settings_pack::enable_outgoing_utp, true);
	p.set_bool(lt::settings_pack::enable_incoming_utp, true);
	lt::session s{ lt::session_params(p) };

	lt::add_torrent_params atp;
	lt::error_code ec;
	if (magnet_or_file.starts_with("magnet:")) {
		atp = lt::parse_magnet_uri(magnet_or_file, ec);
	} else {
		auto ti = std::make_shared<lt::torrent_info>(magnet_or_file, ec);
		if (!ec)
			atp.ti = ti;
	}
	if (ec) {
		*report = "bad torrent: " + ec.message();
		return false;
	}
	atp.save_path = dir;
	if (!peer.empty()) {
		const auto colon = peer.rfind(':');
		const auto address = boost::asio::ip::make_address(peer.substr(0, colon), ec);
		if (!ec && colon != std::string::npos)
			atp.peers.emplace_back(address, static_cast<unsigned short>(std::stoi(peer.substr(colon + 1))));
	}
	auto h = s.add_torrent(atp, ec);
	if (ec) {
		*report = "add_torrent: " + ec.message();
		return false;
	}
	const auto start = clock_type::now();
	while (clock_type::now() - start < std::chrono::seconds(timeout_s)) {
		if (h.status().is_seeding)
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(500));
	}
	const auto st = h.status();
	const double secs = std::chrono::duration<double>(clock_type::now() - start).count();
	*report = std::format("{}: {}/{} bytes in {:.0f} s ({:.2f} MB/s), {} peers", st.name, st.total_wanted_done,
		st.total_wanted, secs, st.total_wanted_done / std::max(secs, 0.1) / 1e6, st.num_peers);
	return st.is_seeding;
}

} // namespace xqb::checks
