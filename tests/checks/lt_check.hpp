#pragma once

#include <cstdint>
#include <string>

namespace xqb::checks {

// libtorrent end to end in one process: makes `bytes` of random data in `dir`/seed, a v1+v2 .torrent for it, seeds it
// from one session and downloads it into `dir`/leech with a second session over loopback, then compares the files.
// Checks the reactor, peer wire, piece picking, hashing and the posix disk I/O back end. report says what happened
// (time, rate).
bool lt_loopback_transfer(const std::string &dir, int64_t bytes, std::string *report, bool disk_thread = false);

// Downloads a torrent from a real peer: `magnet_or_file` (magnet link or .torrent path) into `dir`, with DHT, LSD and
// trackers on, and `peer` ("ip:port", optional) added directly. Waits until done or timeout_s. For the console test's
// seed.txt (a PC seeding on the LAN).
bool lt_download(const std::string &magnet_or_file, const std::string &dir, const std::string &peer, int timeout_s,
	std::string *report);

} // namespace xqb::checks
