// xqb-peer: the app's Session as a command-line peer, for interop tests against stock clients (tests/interop).
//
//   xqb-peer --data DIR [--port N] [--format v1|v2|hybrid] create SOURCE OUT.torrent
//        make a torrent of SOURCE (hybrid, v1+v2, unless --format says otherwise)
//   xqb-peer --data DIR [--port N] [--peer IP:PORT] get TORRENT|MAGNET SAVE [--timeout S]
//        download into SAVE, connecting to --peer; exits 0 when complete
//   xqb-peer --data DIR [--port N] seed TORRENT SAVE --seconds S    seed SAVE's copy for S seconds
//
// Prints one JSON object per second with the torrent's state, and a final {"result": ...}. DHT, LSD and UPnP are off.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/creator.hpp"
#include "core/preferences.hpp"
#include "core/session.hpp"

using json = nlohmann::json;

namespace {

int usage()
{
	std::fprintf(stderr, "usage: xqb-peer --data DIR [--port N] [--peer IP:PORT] create|get|seed ...\n");
	return 2;
}

void print(const json &j)
{
	std::printf("%s\n", j.dump().c_str());
	std::fflush(stdout);
}

json status_of(const xqb::TorrentInfo &t)
{
	return { { "id", t.id }, { "name", t.name }, { "state", xqb::state_name(t.state) }, { "progress", t.progress },
		{ "dlspeed", t.dlspeed }, { "upspeed", t.upspeed }, { "peers", t.connections }, { "uploaded", t.uploaded } };
}

} // namespace

int main(int argc, char **argv)
{
	std::string data, peer, cmd;
	int port = 0, timeout = 120, seconds = 30;
	std::string format = "hybrid";
	std::vector<std::string> args;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		if (a == "--data" && i + 1 < argc)
			data = argv[++i];
		else if (a == "--port" && i + 1 < argc)
			port = std::atoi(argv[++i]);
		else if (a == "--peer" && i + 1 < argc)
			peer = argv[++i];
		else if (a == "--timeout" && i + 1 < argc)
			timeout = std::atoi(argv[++i]);
		else if (a == "--seconds" && i + 1 < argc)
			seconds = std::atoi(argv[++i]);
		else if (a == "--format" && i + 1 < argc)
			format = argv[++i];
		else if (cmd.empty())
			cmd = a;
		else
			args.push_back(a);
	}
	if (data.empty() || cmd.empty())
		return usage();
	std::filesystem::create_directories(data);
	xqb::Preferences prefs(data + "/preferences.json");
	prefs.set({ { "listen_port", port }, { "dht", false }, { "lsd", false }, { "upnp", false },
		{ "save_path", data + "/downloads" }, { "enable_multi_connections_from_same_ip", true } });
	xqb::Session session(data, prefs);
	std::string error;
	if (!session.start(&error)) {
		print({ { "result", "error" }, { "error", error } });
		return 1;
	}

	int rc = 0;
	if (cmd == "create" && args.size() == 2) {
		xqb::TorrentCreator creator(data, session);
		xqb::CreatorParams p;
		p.source_path = args[0];
		p.torrent_file_path = args[1];
		p.piece_size = 64 * 1024;
		p.format = format;
		const auto id = creator.add(p);
		for (int i = 0; i < 6000; i++) {
			const auto t = creator.task(*id);
			if (t && (t->status == "Finished" || t->status == "Failed")) {
				print({ { "result", t->status }, { "error", t->error }, { "file", t->torrent_file_path } });
				rc = t->status == "Finished" ? 0 : 1;
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
	} else if ((cmd == "get" || cmd == "seed") && args.size() == 2) {
		xqb::AddParams p;
		p.source = args[0];
		p.save_path = args[1];
		p.skip_checking = cmd == "seed";
		const auto id = session.add(p, &error);
		if (!id || id->empty()) {
			print({ { "result", "error" }, { "error", error } });
			session.stop();
			return 1;
		}
		if (!peer.empty())
			session.add_peers({ *id }, { peer });
		const auto start = std::chrono::steady_clock::now();
		const int limit = cmd == "get" ? timeout : seconds;
		bool done = false;
		auto last_peer = start;
		while (std::chrono::steady_clock::now() - start < std::chrono::seconds(limit)) {
			std::this_thread::sleep_for(std::chrono::seconds(1));
			const auto t = session.torrent(*id);
			if (!t)
				break;
			print(status_of(*t));
			if (cmd == "get" && xqb::state_is_seeding(t->state) && t->progress >= 1.0) {
				done = true;
				break;
			}
			// Reconnect if the other side dropped (e.g. while it was still checking its files).
			if (!peer.empty() && t->connections == 0 && std::chrono::steady_clock::now() - last_peer > std::chrono::seconds(3)) {
				session.add_peers({ *id }, { peer });
				last_peer = std::chrono::steady_clock::now();
			}
		}
		if (cmd == "get") {
			print({ { "result", done ? "complete" : "timeout" } });
			rc = done ? 0 : 1;
		} else {
			const auto t = session.torrent(*id);
			print({ { "result", "seeded" }, { "uploaded", t ? t->uploaded : 0 } });
		}
	} else {
		session.stop();
		return usage();
	}
	session.stop();
	return rc;
}
