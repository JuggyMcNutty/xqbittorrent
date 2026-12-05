#pragma once

#include <string>

namespace xqb::soak {

// The soak run (tools/soak.cpp): `torrents` torrents of `mb_each` MB seeded and downloaded over loopback in one
// process, every file checked, the leech restarted from BT_backup. Returns whether everything completed.
bool run(const std::string &dir, int torrents, int mb_each, std::string *report);

} // namespace xqb::soak
