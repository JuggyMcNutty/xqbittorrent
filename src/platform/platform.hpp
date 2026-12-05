#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The seam between the portable core and the console. Each backend (src/platform/xsdk, src/platform/posix)
// implements these; the core never calls xsdk directly.
namespace xqb::platform {

// qBittorrent's log levels (Log::MsgType), as /api/v2/log/main reports them.
enum class LogType { normal = 1, info = 2, warning = 4, critical = 8 };

// Writes one line to the platform's log: the title's log on the console, stderr on the host.
void log(const std::string &line, LogType type = LogType::normal);

// Where xqbittorrent keeps its config, resume data and RSS state.
std::string data_dir();
// The default download folder.
std::string default_save_path();
// Where the WebUI assets and cacert.pem are (beside the .xex on the console).
std::string assets_dir();

// The last few hundred log lines, for /api/v2/log/main and the console UI's log screen.
struct LogLine {
	int64_t id = 0;
	int64_t timestamp_ms = 0; // unix
	LogType type = LogType::normal;
	std::string message;
};
std::vector<LogLine> recent_log(int64_t after_id = -1);

// Memory, for the soak tests and the UI's About screen. Free is what the title can still allocate (the console's
// free title pages; the host's MemAvailable), used is this process's (resident set on the host).
struct Memory {
	int64_t free_bytes = 0;
	int64_t used_bytes = 0;
	int64_t total_bytes = 0;
};
Memory memory();

// /api/v2/app/shutdown: the main loop picks this up and acts on it.
enum class RestartKind { none, restart, shutdown };
void request_restart(RestartKind kind);
RestartKind restart_requested();

} // namespace xqb::platform
