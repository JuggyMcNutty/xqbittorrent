#include "../checks/tls_check.hpp"
#include "test.hpp"

#include <cstdio>
#include <cstdlib>

#include "platform/platform.hpp"

TEST(tls_loopback_asio_ssl_on_wolfssl)
{
	std::string report;
	const bool ok = xqb::checks::tls_loopback(&report);
	std::fprintf(stderr, "  tls loopback: %s\n", report.c_str());
	CHECK(ok);
}

// Needs the internet; set XQB_NETWORK_TESTS=1 to run it.
TEST(tls_https_get_real_tracker)
{
	if (!std::getenv("XQB_NETWORK_TESTS"))
		return;
	std::string report;
	const bool ok = xqb::checks::tls_https_get("torrent.ubuntu.com", "/", xqb::platform::assets_dir() + "/cacert.pem",
		&report);
	std::fprintf(stderr, "  https: %s\n", report.c_str());
	CHECK(ok);
}
