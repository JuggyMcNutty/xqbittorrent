// xqb-console-test.xex: the on-console engine checks. Copy it to the console and launch it; it writes PASS/FAIL lines
// to xqb-console-test.log beside it (xsdk names the log after the .xex), then "checks: <n> passed, <m> failed". It
// shows its progress on screen and ends by itself.
//
//   1. Boost.Asio: 100 loopback echo connections, timers and cross-thread posts on the poll-backed reactor
//   2. libtorrent over loopback: 64 MB seeded by one session and downloaded by another, on the hard disk
//      (hdd:/xqbt-test), compared byte for byte; then 2.3 GB with one file past 2 GiB, unless skip-big.txt is
//      beside the .xex (needs 4.6 GB free)
//   3. wolfCrypt's own test suite (skip with skip-wolfcrypt.txt), then TLS through Boost.Asio's ssl on wolfSSL:
//      a loopback handshake, and an HTTPS GET from torrent.ubuntu.com verified against game:/cacert.pem
//   4. if seed.txt is beside the .xex: its first line is a magnet link or a .torrent path (game:/...), the optional
//      second line a peer "ip:port" (a PC seeding on the LAN). Downloads it to hdd:/xqbt-test/download with DHT, LSD
//      and trackers on, for up to 10 minutes.
#include <chrono>
#include <format>
#include <string>
#include <thread>

#include <fstream>

#include <sys/statvfs.h>

#include "../checks/asio_check.hpp"
#include "../checks/lt_check.hpp"
#include "../checks/tls_check.hpp"

#include <wolfssl/wolfcrypt/settings.h>
#include <wolfcrypt/test/test.h>
#include "core/version.hpp"
#include "platform/progress.hpp"
#include "platform/xsdk/progress_screen.hpp"
#include "xsdk/log.h"

namespace {

uint32_t passed;
uint32_t failed;

// xsdk's log takes lines of up to 512 bytes: write a long report line by line.
void check(const std::string &name, bool ok)
{
	const auto nl = name.find('\n');
	xsdk_log_write("%s: %s", ok ? "PASS" : "FAIL", name.substr(0, nl).c_str());
	for (size_t i = nl; i != std::string::npos && i < name.size();) {
		const auto next = name.find('\n', i + 1);
		xsdk_log_write("%s", name.substr(i + 1, next == std::string::npos ? std::string::npos : next - i - 1).c_str());
		i = next;
	}
	xqb::progress::note(std::string(ok ? "PASS  " : "FAIL  ") + name);
	xqb::progress::advance();
	passed += ok;
	failed += !ok;
}

void test_asio()
{
	std::string report;
	const bool ok = xqb::checks::asio_echo(90, &report);
	check("asio: 90 loopback echo clients, timers, posts (" + report + ")", ok);
}

void test_libtorrent()
{
	std::string report;
	bool ok = xqb::checks::lt_loopback_transfer("hdd:/xqbt-test/loop", 64LL * 1024 * 1024 + 4321, &report);
	check("libtorrent: 64 MB over loopback to hdd: (" + report + ")", ok);
	if (!std::ifstream("game:/skip-big.txt")) {
		// 2.3 GiB: a 64 MiB file and a 2.24 GiB one, so a single file goes past 2 GiB. Two copies (seed and download)
		// need 4.6 GiB free on hdd:.
		constexpr int64_t kBig = 2355LL * 1024 * 1024 + 4321;
		struct statvfs v {};
		const int64_t free_bytes =
			statvfs("hdd:/", &v) == 0 ? static_cast<int64_t>(v.f_bavail) * static_cast<int64_t>(v.f_frsize) : -1;
		if (free_bytes >= 0 && free_bytes < 2 * kBig + (256LL << 20)) {
			check(std::format("libtorrent: 2.3 GB over loopback skipped: {} MB free on hdd:, {} MB needed", free_bytes >> 20,
					  (2 * kBig + (256LL << 20)) >> 20),
				false);
		} else {
			xqb::progress::phase("libtorrent: 2.3 GB over loopback (tens of minutes)", 0, "checks");
			ok = xqb::checks::lt_loopback_transfer("hdd:/xqbt-test/big", kBig, &report);
			check("libtorrent: 2.3 GB over loopback to hdd:, one file past 2 GiB (" + report + ")", ok);
		}
	}
}

void test_tls()
{
	if (!std::ifstream("game:/skip-wolfcrypt.txt")) {
		xqb::progress::phase("wolfCrypt's test suite (about a minute)", 0, "checks");
		const auto start = std::chrono::steady_clock::now();
		const int ret = wolfcrypt_test(nullptr);
		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start)
							.count();
		check(std::format("wolfCrypt's test suite (returned {}, {} ms)", ret, ms), ret == 0);
	}
	xqb::progress::phase("TLS: Boost.Asio ssl on wolfSSL", 0, "checks");
	std::string report;
	bool ok = xqb::checks::tls_loopback(&report);
	check("tls: loopback handshake and echo (" + report + ")", ok);
	ok = xqb::checks::tls_https_get("torrent.ubuntu.com", "/", "game:/cacert.pem", &report);
	check("tls: HTTPS GET, chain and name verified (" + report + ")", ok);
}

void test_download()
{
	std::ifstream in("game:/seed.txt");
	if (!in)
		return;
	std::string torrent, peer;
	std::getline(in, torrent);
	std::getline(in, peer);
	xqb::progress::phase("libtorrent: downloading seed.txt's torrent", 0, "checks");
	std::string report;
	const bool ok = xqb::checks::lt_download(torrent, "hdd:/xqbt-test/download", peer, 600, &report);
	check("libtorrent: download from the LAN/internet (" + report + ")", ok);
}

} // namespace

int main()
{
	xsdk_log_write("xqb-console-test: %s %s", std::string(xqb::client_name()).c_str(),
		std::string(xqb::client_version()).c_str());
	xqb::progress::set_title("xqbittorrent console tests");
	xqb::progress::start_screen();
	xqb::progress::phase("Boost.Asio", 0, "checks");
	test_asio();
	xqb::progress::phase("libtorrent: 64 MB over loopback", 0, "checks");
	test_libtorrent();
	test_tls();
	test_download();
	xsdk_log_write("checks: %u passed, %u failed", (unsigned)passed, (unsigned)failed);
	xqb::progress::note(std::format("{} passed, {} failed", passed, failed));
	xqb::progress::finish(failed == 0);
	std::this_thread::sleep_for(std::chrono::seconds(10));
	xqb::progress::stop_screen();
	return failed ? 1 : 0;
}
