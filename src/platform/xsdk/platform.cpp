#include "platform/platform.hpp"

#include "xsdk/log.h"

namespace xqb::platform {

void remember_log(const std::string &line, LogType type);

void log(const std::string &line, LogType type)
{
	remember_log(line, type);
	xsdk_log_write("%s", line.c_str());
}

// The internal hard disk, which every console with homebrew has.
std::string data_dir() { return "hdd:/xqbittorrent"; }
std::string default_save_path() { return "hdd:/Downloads"; }
std::string assets_dir() { return "game:"; }

} // namespace xqb::platform

extern "C" {
#include "xsdk/kernel.h"
#include "xsdk/net.h"
}

// The network limits xqbittorrent asks XAM for: enough sockets for peers, trackers, DHT and the WebUI, and the largest
// buffers XAM takes (xsdk net.h). Here, in a file every title links (platform::log), not beside the console helpers: a
// title that doesn't use those would otherwise get libxsdk's weak default, XAM's 32 sockets.
extern "C" const XsdkNetworkLimits xsdk_network_limits = { 200, 32, 63, 63 };

namespace xqb::platform {

// The kernel's page counts (4 KB pages): what the title section has free, and what it has committed.
Memory memory()
{
	Memory m;
	MM_QUERY_STATISTICS_RESULT stats{};
	stats.size = sizeof stats;
	if (!NT_SUCCESS(MmQueryStatistics(&stats)))
		return m;
	constexpr int64_t kPage = 4096;
	m.total_bytes = static_cast<int64_t>(stats.total_physical_pages) * kPage;
	m.free_bytes = static_cast<int64_t>(stats.title.available_pages) * kPage;
	m.used_bytes = static_cast<int64_t>(stats.title.physical_pages) * kPage;
	return m;
}

} // namespace xqb::platform
