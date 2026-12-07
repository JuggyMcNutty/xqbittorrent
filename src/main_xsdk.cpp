// The console title: xqbittorrent (the same App as the host build: session, RSS, creator, WebUI on :8080) with the
// controller UI (src/ui) at 720p. Back held quits; Xbox Home stops cleanly too, saving resume data first. Logs to
// xqbittorrent.log beside the .xex. For unattended runs (tools/xbdm.py): autoexit.txt ends the title after 300
// frames, stop.txt at the next check, and shot.txt steps through every screen saving game:/shot-<n>.ppm.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <format>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "app.hpp"

#include <libtorrent/posix_disk_io.hpp>
#include "core/version.hpp"
#include "imgui.h"
#include "imgui_impl_xsdk.h"
#include "platform/platform.hpp"
#include "platform/xsdk/console.hpp"
#include "ui/console_ui.hpp"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/texture.h"

namespace {

constexpr uint32_t kSplashMs = 1500;
constexpr uint32_t kBuffers = 2;
constexpr uint32_t kSwapInterval = 1;
// The Guide's first opening held a frame up 2.7 s (xsdk:docs/HARDWARE.md, "The Guide, milestone 37").
constexpr uint32_t kBeginTimeoutMs = 5000;
constexpr uint32_t kClearArgb = 0xFF0B1620;
constexpr uint32_t kAutoExitFrames = 300;

uint32_t passed;
uint32_t failed;
std::atomic<bool> g_home{ false };

void check(const char *name, bool ok)
{
	xsdk_log_write("%s: %s", ok ? "PASS" : "FAIL", name);
	passed += ok;
	failed += !ok;
}

bool exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0;
}

// Writes the frame just presented to game:/shot-<n>.ppm, read back untiled row by row as xsdk's template does.
void save_screenshot(uint32_t address, uint32_t width, uint32_t height, int n)
{
	XsdkTexture frame;
	if (!NT_SUCCESS(xsdk_texture_init(&frame, XSDK_FORMAT_A8R8G8B8, width, height, 1, true)))
		return;
	xsdk_texture_attach(&frame, xsdk_present_pixels(address));
	const std::string path = std::format("game:/shot-{}.ppm", n);
	FILE *f = std::fopen(path.c_str(), "wb");
	if (!f)
		return;
	std::fprintf(f, "P6\n%u %u\n255\n", (unsigned)width, (unsigned)height);
	std::vector<uint32_t> row(width);
	std::vector<uint8_t> rgb(width * 3);
	for (uint32_t y = 0; y < height; y++) {
		xsdk_texture_download_rows(&frame, 0, y, 1, row.data(), width * 4);
		for (uint32_t x = 0; x < width; x++) {
			const uint32_t p = __builtin_bswap32(row[x]); // stored B, G, R, A
			rgb[x * 3] = static_cast<uint8_t>(p >> 16);
			rgb[x * 3 + 1] = static_cast<uint8_t>(p >> 8);
			rgb[x * 3 + 2] = static_cast<uint8_t>(p);
		}
		std::fwrite(rgb.data(), 1, rgb.size(), f);
	}
	std::fclose(f);
	xsdk_log_write("xqbittorrent: saved %s", path.c_str());
}

// Xbox Home: the title is frozen; only flag it. Resume data is saved on the way out (and every few minutes anyway).
void on_home() { g_home = true; }

void run(xqb::App &app, uint32_t width, uint32_t height)
{
	xqb::ui::ConsoleUi ui(app);
	const bool auto_exit = exists("game:/autoexit.txt");
	// autoexit.txt may hold how many seconds to run (for hardware experiments); else 300 frames.
	uint32_t auto_exit_frames = kAutoExitFrames;
	if (FILE *f = auto_exit ? std::fopen("game:/autoexit.txt", "r") : nullptr) {
		unsigned seconds = 0;
		if (std::fscanf(f, "%u", &seconds) == 1 && seconds > 5)
			auto_exit_frames = seconds * 60;
		std::fclose(f);
	}
	const auto started = std::chrono::steady_clock::now();
	const bool shots = exists("game:/shot.txt");
	constexpr int kShots = 8;
	int shot = 0;
	for (uint32_t frame = 0;; frame++) {
		if (g_home)
			return;
		// A heartbeat a minute, so the log (and the network log) shows when a console that dies under the title stopped.
		if (frame % 3600 == 0)
			xsdk_log_write("xqbittorrent: up %lld s, frame %u",
				(long long)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started)
					.count(),
				(unsigned)frame);
		if (auto_exit && frame >= (shots ? 60u + 90u * kShots : auto_exit_frames)) {
			check("xqbittorrent: presented frames until autoexit", true);
			return;
		}
		if (frame % 60 == 0 && exists("game:/stop.txt")) {
			xsdk_log_write("xqbittorrent: stop.txt found, stopping");
			::remove("game:/stop.txt");
			return;
		}
		if (xqb::platform::restart_requested() == xqb::platform::RestartKind::shutdown) {
			xsdk_log_write("xqbittorrent: shutdown requested from the WebUI");
			return;
		}
		if (shots && frame > 60 && frame % 45 == 0 && shot < kShots) {
			// Simulate RB for one frame: the next screen.
			INPUT_GAMEPAD pad = {};
			if (frame % 90 == 0)
				pad.buttons = INPUT_GAMEPAD_RIGHT_SHOULDER;
			ImGui_ImplXsdk_ProcessGamepad(&pad);
		}
		ImGui_ImplXsdk_NewFrame(width, height);
		ImGui::NewFrame();
		const bool keep = ui.frame(static_cast<float>(width), static_cast<float>(height));
		ImGui::Render();
		uint32_t target = 0;
		const NTSTATUS status = xsdk_present_begin(&target, kBeginTimeoutMs);
		if (!NT_SUCCESS(status)) {
			xsdk_log_write("xqbittorrent: xsdk_present_begin failed: 0x%08X", (unsigned)status);
			return;
		}
		xsdk_gpu_set_target(width, height);
		ImGui_ImplXsdk_RenderDrawData(ImGui::GetDrawData());
		xsdk_gpu_resolve(target, width, height, kClearArgb);
		if (shots && frame > 60 && frame % 90 == 45 && shot < kShots) {
			xsdk_gpu_wait(xsdk_gpu_fence(), 1000);
			save_screenshot(target, width, height, shot++);
		}
		xsdk_present_end();
		if (frame == 0)
			check("xqbittorrent: the first UI frame was presented", true);
		if (!keep) {
			xsdk_log_write("xqbittorrent: quit from the UI");
			return;
		}
	}
}

} // namespace

int main()
{
	xqb::platform::log(std::format("xqbittorrent: {} {} starting", xqb::client_name(), xqb::client_version()));
	const NTSTATUS splash = xsdk_splash_show(kSplashMs);
	if (!NT_SUCCESS(splash))
		xsdk_log_write("xqbittorrent: xsdk_splash_show failed: 0x%08X", (unsigned)splash);

	NTSTATUS status = xsdk_gpu_open();
	check("xqbittorrent: xsdk_gpu_open", NT_SUCCESS(status));
	if (!NT_SUCCESS(status))
		return 1;
	uint32_t width = 0;
	uint32_t height = 0;
	status = xsdk_present_open(XSDK_DISPLAY_720P, kBuffers, kSwapInterval, &width, &height);
	check("xqbittorrent: xsdk_present_open", NT_SUCCESS(status));
	if (!NT_SUCCESS(status))
		return 1;

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	xqb::ui::ConsoleUi::setup_style();
	const bool imgui = ImGui_ImplXsdk_Init();
	check("xqbittorrent: ImGui_ImplXsdk_Init", imgui);

	xqb::console::on_home(on_home);
	// With the "disk_thread" preference, libtorrent's disk thread does the writes and reads (on hardware thread 4) and
	// its hash threads the hashing (2, then 5, then 3): away from the UI and the network thread (both on 0), the first
	// two on cores of their own (a core's two hardware threads each get about half of it).
	lt::set_disk_thread_start_hook([](int which) {
		static constexpr unsigned kPlaces[] = { 4, 2, 5, 3, 1 };
		xqb::console::place_current_thread(kPlaces[std::clamp(which, 0, 4)]);
	});
	// The engine's threads on hardware threads 2-5; the UI keeps 0 (console.hpp).
	xqb::console::place_current_thread(0);
	xqb::AppOptions o;
	o.data_dir = xqb::platform::data_dir();
	o.assets_dir = xqb::platform::assets_dir();
	xqb::App app(o);
	std::string error;
	const bool started = app.start(&error);
	check("xqbittorrent: the session starts", started);
	if (!started)
		xsdk_log_write("xqbittorrent: %s", error.c_str());

	if (imgui && started)
		run(app, width, height);

	// A watchdog: if stopping hangs, end the title anyway rather than leave the console stuck in it.
	std::atomic<bool> stopped{ false };
	std::thread watchdog([&] {
		for (int i = 0; i < 200 && !stopped; i++)
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		if (!stopped) {
			xsdk_log_write("xqbittorrent: stopping took over 20 s; ending the title");
			xsdk_log_write("checks: %u passed, %u failed", (unsigned)passed, (unsigned)failed + 1);
			_exit(2);
		}
	});
	const auto stop_start = std::chrono::steady_clock::now();
	app.stop();
	stopped = true;
	watchdog.join();
	xsdk_log_write("xqbittorrent: stopped in %lld ms",
		(long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - stop_start)
			.count());
	check("xqbittorrent: the session stops and saves resume data", true);

	// Each step is logged: a hang here leaves only the log (over the network with net_log.txt).
	xsdk_log_write("xqbittorrent: teardown: ImGui");
	if (imgui)
		ImGui_ImplXsdk_Shutdown();
	ImGui::DestroyContext();
	xsdk_log_write("xqbittorrent: teardown: present");
	xsdk_present_close();
	xsdk_log_write("xqbittorrent: teardown: GPU");
	xsdk_gpu_close();
	xsdk_log_write("xqbittorrent: teardown: done");
	xsdk_log_write("checks: %u passed, %u failed", (unsigned)passed, (unsigned)failed);
	return failed ? 1 : 0;
}
