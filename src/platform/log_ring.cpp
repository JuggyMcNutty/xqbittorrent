// The parts of the platform layer both backends share: the in-memory log ring and the restart request.
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>

#include "platform/platform.hpp"

namespace xqb::platform {

namespace {
std::mutex g_mu;
std::deque<LogLine> g_lines;
int64_t g_next_id = 0;
std::atomic<int> g_restart{ 0 };
} // namespace

void remember_log(const std::string &line, LogType type)
{
	const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::system_clock::now().time_since_epoch());
	std::lock_guard lock(g_mu);
	g_lines.push_back({ g_next_id++, now.count(), type, line });
	while (g_lines.size() > 1000)
		g_lines.pop_front();
}

std::vector<LogLine> recent_log(int64_t after_id)
{
	std::lock_guard lock(g_mu);
	std::vector<LogLine> out;
	for (const auto &l : g_lines)
		if (l.id > after_id)
			out.push_back(l);
	return out;
}

void request_restart(RestartKind kind) { g_restart = static_cast<int>(kind); }
RestartKind restart_requested() { return static_cast<RestartKind>(g_restart.load()); }

} // namespace xqb::platform
