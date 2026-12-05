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
