// The host build: xqbittorrent headless, with the WebUI, like qbittorrent-nox. For tests (tests/interop) and for
// trying the WebUI without a console. Data in $XQBITTORRENT_HOME (default ~/.local/state/xqbittorrent).
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <thread>

#include "app.hpp"
#include "platform/platform.hpp"

namespace {
std::atomic<bool> g_stop{ false };
void on_signal(int) { g_stop = true; }
} // namespace

int main()
{
	std::signal(SIGINT, on_signal);
	std::signal(SIGTERM, on_signal);
	xqb::AppOptions o;
	o.data_dir = xqb::platform::data_dir();
	o.assets_dir = xqb::platform::assets_dir();
	xqb::App app(o);
	std::string error;
	if (!app.start(&error)) {
		std::fprintf(stderr, "xqbittorrent: %s\n", error.c_str());
		return 1;
	}
	if (app.webui())
		std::fprintf(stderr, "WebUI: http://127.0.0.1:%u/\n", static_cast<unsigned>(app.webui()->port()));
	while (!g_stop && xqb::platform::restart_requested() == xqb::platform::RestartKind::none)
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
	app.stop();
	return 0;
}
