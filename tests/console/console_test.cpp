// xqb-console-test.xex: the on-console engine checks. Copy it to the console and launch it; it writes PASS/FAIL lines
// to xqb-console-test.log beside it (xsdk names the log after the .xex), then "checks: <n> passed, <m> failed". It
// shows its progress on screen and ends by itself.
//
//   1. Boost.Asio: 100 loopback echo connections, timers and cross-thread posts on the poll-backed reactor
//   (later phases add libtorrent and wolfSSL checks here)
#include <chrono>
#include <format>
#include <string>
#include <thread>

#include "../checks/asio_check.hpp"
#include "core/version.hpp"
#include "platform/progress.hpp"
#include "platform/xsdk/progress_screen.hpp"
#include "xsdk/log.h"

namespace {

uint32_t passed;
uint32_t failed;

void check(const std::string &name, bool ok)
{
	xsdk_log_write("%s: %s", ok ? "PASS" : "FAIL", name.c_str());
	xqb::progress::note(std::string(ok ? "PASS  " : "FAIL  ") + name);
	xqb::progress::advance();
	passed += ok;
	failed += !ok;
}

void test_asio()
{
	std::string report;
	const bool ok = xqb::checks::asio_echo(100, &report);
	check("asio: 100 loopback echo clients, timers, posts (" + report + ")", ok);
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
	xsdk_log_write("checks: %u passed, %u failed", (unsigned)passed, (unsigned)failed);
	xqb::progress::note(std::format("{} passed, {} failed", passed, failed));
	xqb::progress::finish(failed == 0);
	std::this_thread::sleep_for(std::chrono::seconds(10));
	xqb::progress::stop_screen();
	return failed ? 1 : 0;
}
