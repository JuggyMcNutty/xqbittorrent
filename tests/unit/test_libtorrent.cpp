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
