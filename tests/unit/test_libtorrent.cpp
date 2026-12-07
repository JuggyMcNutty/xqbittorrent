#include "../checks/lt_check.hpp"
#include "test.hpp"

#include <cstdio>
#include <filesystem>

TEST(libtorrent_loopback_transfer_8mb)
{
	const auto dir = std::filesystem::temp_directory_path() / "xqb-lt-loopback";
	std::string report;
	const bool ok = xqb::checks::lt_loopback_transfer(dir.string(), 8 * 1024 * 1024 + 12345, &report);
	std::fprintf(stderr, "  libtorrent: %s\n", report.c_str());
	CHECK(ok);
	std::filesystem::remove_all(dir);
}

// The same through libtorrent-xenon's threaded posix back end (the "disk_thread" preference): writes and hashing on a
// disk thread of their own, so every piece still has to pass its hash and the files compare equal.
TEST(libtorrent_loopback_transfer_8mb_disk_thread)
{
	const auto dir = std::filesystem::temp_directory_path() / "xqb-lt-loopback-dt";
	std::string report;
	const bool ok = xqb::checks::lt_loopback_transfer(dir.string(), 8 * 1024 * 1024 + 12345, &report, true);
	std::fprintf(stderr, "  libtorrent (disk thread): %s\n", report.c_str());
	CHECK(ok);
	std::filesystem::remove_all(dir);
}

// A v1 torrent through the threaded back end: no pad files, so the second file starts at an odd offset and every block
// of it is unaligned in it. Every piece must still pass its hash and the files compare equal.
TEST(libtorrent_loopback_transfer_8mb_v1_unaligned)
{
	const auto dir = std::filesystem::temp_directory_path() / "xqb-lt-loopback-v1";
	std::string report;
	const bool ok = xqb::checks::lt_loopback_transfer(dir.string(), 8 * 1024 * 1024 + 12345, &report, true, true);
	std::fprintf(stderr, "  libtorrent (v1, unaligned): %s\n", report.c_str());
	CHECK(ok);
	std::filesystem::remove_all(dir);
}
