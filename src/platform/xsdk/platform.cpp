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
