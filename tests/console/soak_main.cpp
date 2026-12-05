// xqb-soak.xex: tools/soak.cpp on the console, with its progress on screen. Writes PASS/FAIL to xqb-soak.log.
// soak.txt beside the .xex may hold "<torrents> <mb_each>" (default 40 x 16 MB on hdd:).
#include <chrono>
#include <fstream>
#include <thread>

#include "../../tools/soak.hpp"
#include "platform/progress.hpp"
#include "platform/xsdk/progress_screen.hpp"
#include "xsdk/log.h"

int main()
{
	int torrents = 40, size = 16;
	if (std::ifstream in("game:/soak.txt"); in)
		in >> torrents >> size;
	xqb::progress::set_title("xqbittorrent soak");
	xqb::progress::start_screen();
	std::string report;
	const bool ok = xqb::soak::run("hdd:/xqbt-soak", torrents, size, &report);
	xsdk_log_write("%s: soak: %s", ok ? "PASS" : "FAIL", report.c_str());
	xsdk_log_write("checks: %d passed, %d failed", ok ? 1 : 0, ok ? 0 : 1);
	xqb::progress::note(report);
	xqb::progress::finish(ok);
	std::this_thread::sleep_for(std::chrono::seconds(10));
	xqb::progress::stop_screen();
	return ok ? 0 : 1;
}
