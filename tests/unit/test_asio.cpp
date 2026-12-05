#include "../checks/asio_check.hpp"
#include "test.hpp"

#include <cstdio>

// The reactor the console uses (poll-backed select reactor, loopback interrupter) when built with
// BOOST_ASIO_XSDK_REACTOR_ON_HOST (the xqb_unit_tests_xsdk_reactor target), or Linux's epoll otherwise.
TEST(asio_echo_100_clients)
{
	std::string report;
	const bool ok = xqb::checks::asio_echo(100, &report);
	std::fprintf(stderr, "  asio: %s\n", report.c_str());
	CHECK(ok);
}
