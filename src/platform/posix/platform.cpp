#include "platform/platform.hpp"

#include <cstdio>
#include <cstdlib>

namespace xqb::platform {

void remember_log(const std::string &line, LogType type);

void log(const std::string &line, LogType type)
{
	remember_log(line, type);
	std::fprintf(stderr, "%s\n", line.c_str());
}

std::string data_dir()
{
	if (const char *dir = std::getenv("XQBITTORRENT_HOME"))
		return dir;
	if (const char *home = std::getenv("HOME"))
		return std::string(home) + "/.local/state/xqbittorrent";
	return ".";
}

std::string default_save_path()
{
	if (const char *dir = std::getenv("XQBITTORRENT_DOWNLOADS"))
		return dir;
	return data_dir() + "/Downloads";
}

std::string assets_dir()
{
	if (const char *dir = std::getenv("XQBITTORRENT_ASSETS"))
		return dir;
	return XQB_SOURCE_DIR "/assets";
}

} // namespace xqb::platform

#include <fstream>
#include <sstream>

namespace xqb::platform {

Memory memory()
{
	Memory m;
	std::ifstream meminfo("/proc/meminfo");
	std::string key;
	int64_t kb = 0;
	std::string unit;
	while (meminfo >> key >> kb >> unit) {
		if (key == "MemAvailable:")
			m.free_bytes = kb * 1024;
		else if (key == "MemTotal:")
			m.total_bytes = kb * 1024;
	}
	std::ifstream status("/proc/self/status");
	std::string line;
	while (std::getline(status, line))
		if (line.starts_with("VmRSS:")) {
			std::istringstream(line.substr(6)) >> kb;
			m.used_bytes = kb * 1024;
		}
	return m;
}

} // namespace xqb::platform
