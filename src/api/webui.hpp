#pragma once

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/http_server.hpp"

// qBittorrent's WebUI server (upstream: src/webui/webapplication.cpp) and its API v2 (src/webui/api/*): the stock WebUI
// from <assets>/webui with its QBT_TR(...) strings filled in, cookie sessions (QBT_SID_<port>), API keys, the
// host-header, CSRF and clickjacking protections, and every /api/v2 endpoint the WebUI calls. Search plugins answer
// as an install with none (they're Python upstream).
namespace xqb {

class Preferences;
class Session;
class TorrentCreator;
namespace rss {
class Manager;
}

namespace webui {

// The WebUI password, stored as qBittorrent stores it: PBKDF2-HMAC-SHA512, 100000 iterations, 16-byte salt,
// "@ByteArray(<salt b64>:<hash b64>)" (src/base/utils/password.cpp).
std::string hash_password(const std::string &password);
bool verify_password(const std::string &password, const std::string &stored);

struct Services {
	Preferences *prefs = nullptr;
	Session *session = nullptr;
	rss::Manager *rss = nullptr;
	TorrentCreator *creator = nullptr;
	std::string data_dir;
	// has webui/ (the WebUI the app serves: VueTorrent on the console) and, in the source tree, qbt-webui/ (qBittorrent's
	// own); each has public/ and, for qBittorrent's, private/
	std::string assets_dir;
};

class WebUI {
public:
	explicit WebUI(Services services);
	~WebUI();

	// Listens on web_ui_port (all interfaces). If no password is set yet, a random one is made and logged, as
	// qBittorrent 4.6+ does; the console UI shows it.
	bool start(std::string *error);
	void stop();
	uint16_t port() const;
	// The temporary password made at start, if one was (shown on the console's About screen).
	std::string temporary_password() const;

	// Answers one request (the HTTP server calls it; tests call it directly).
	http::Response handle(const http::Request &req);

private:
	struct ApiCall;
	struct SessionState;
	http::Response serve_file(const http::Request &req, bool authed);
	// Where the WebUI's files are, and whether it's qBittorrent's own (which gets its CSP and translation) or an
	// alternative one such as VueTorrent (qBittorrent's "alternative WebUI": no CSP, files as they are).
	std::string webui_root() const;
	bool stock_webui() const;
	http::Response api(const http::Request &req, const std::string &scope, const std::string &action,
		SessionState *session);
	std::string session_cookie_name() const;
	SessionState *find_session(const http::Request &req);
	bool local_bypass(const http::Request &req) const;
	bool banned(const std::string &ip);
	void note_failure(const std::string &ip);

	// The scopes.
	http::Response app(ApiCall &c);
	http::Response auth(ApiCall &c);
	http::Response log(ApiCall &c);
	http::Response sync(ApiCall &c);
	http::Response transfer(ApiCall &c);
	http::Response torrents(ApiCall &c);
	http::Response rss(ApiCall &c);
	http::Response search(ApiCall &c);
	http::Response creator(ApiCall &c);
	http::Response clientdata(ApiCall &c);

	nlohmann::json maindata(SessionState &s, int rid);

	Services svc_;
	std::unique_ptr<http::Server> server_;
	mutable std::mutex mu_;
	std::map<std::string, std::unique_ptr<SessionState>> sessions_;
	std::map<std::string, std::pair<int, std::chrono::steady_clock::time_point>> failures_; // ip -> count, ban start
	std::string temp_password_;
	std::string cache_id_;
	std::map<std::string, std::string> translated_; // path -> file with QBT_TR filled in
};

} // namespace webui
} // namespace xqb
