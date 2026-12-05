#pragma once

#include <string>

namespace xqb::checks {

// Boost.Asio's reactor on this platform: an acceptor on 0.0.0.0, `clients` connections over loopback (16 at a time) each echoing a
// line, timers, and posts from another thread. Returns whether all of it completed in time; report says what happened.
bool asio_echo(int clients, std::string *report);

} // namespace xqb::checks
