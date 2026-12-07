// qBittorrent's WebUI server and API v2 (webui.hpp). Upstream: src/webui/webapplication.cpp (files, sessions,
// protections), src/webui/api/{app,auth,log,sync,transfer,torrents,rss,search,torrentcreator,clientdata}controller.cpp.
// Answers are what qBittorrent 5.3 gives: status codes, JSON keys and the plain-text errors
// (tests/interop/api_check.py compares the two).
#include "api/webui.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>
#include <regex>
#include <sstream>

#include <sys/statvfs.h>

#include <libtorrent/hex.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/version.hpp>
#include <boost/version.hpp>

#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/version.h>
#include <wolfssl/wolfcrypt/asn_public.h>
#include <wolfssl/wolfcrypt/coding.h>
#include <wolfssl/wolfcrypt/hash.h>
#include <wolfssl/wolfcrypt/pwdbased.h>
#include <wolfssl/wolfcrypt/random.h>

#include "core/creator.hpp"
#include "core/fs_rules.hpp"
#include "core/preferences.hpp"
#include "core/rss.hpp"
#include "core/session.hpp"
#include "core/version.hpp"
#include "net/addresses.hpp"
#include "platform/platform.hpp"

namespace xqb::webui {

using json = nlohmann::json;
using http::Request;
using http::Response;
namespace stdfs = std::filesystem;

// qBittorrent 5.3.1's WebUI API version (app/webapiVersion).
constexpr const char *kWebApiVersion = "2.16.2";
// The qBittorrent version this port's API and WebUI follow; app/version answers it so clients that check versions
// (the *arr apps, nzb360) treat it as that qBittorrent.
constexpr const char *kQbtVersion = "v5.3.1";

// ---------------------------------------------------------------------------------------------------------------
// Passwords

namespace {

std::string b64(const uint8_t *data, size_t n)
{
	std::string out(n * 2 + 8, '\0');
	word32 len = static_cast<word32>(out.size());
	if (Base64_Encode_NoNl(data, static_cast<word32>(n), reinterpret_cast<byte *>(out.data()), &len) != 0)
		return "";
	out.resize(len);
	return out;
}

std::vector<uint8_t> unb64(const std::string &s)
{
	std::vector<uint8_t> out(s.size());
	word32 len = static_cast<word32>(out.size());
	if (Base64_Decode(reinterpret_cast<const byte *>(s.data()), static_cast<word32>(s.size()), out.data(), &len) != 0)
		return {};
	out.resize(len);
	return out;
}

std::vector<uint8_t> random_bytes(size_t n)
{
	std::vector<uint8_t> out(n);
	WC_RNG rng;
	if (wc_InitRng(&rng) == 0) {
		wc_RNG_GenerateBlock(&rng, out.data(), static_cast<word32>(n));
		wc_FreeRng(&rng);
	}
	return out;
}

std::string random_token(size_t bytes)
{
	static const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
	std::string out;
	for (uint8_t b : random_bytes(bytes))
		out += alphabet[b % 62];
	return out;
}

bool pbkdf2(const std::string &password, const std::vector<uint8_t> &salt, uint8_t out[64])
{
	return wc_PBKDF2(out, reinterpret_cast<const byte *>(password.data()), static_cast<int>(password.size()),
			   salt.data(), static_cast<int>(salt.size()), 100000, 64, WC_SHA512) == 0;
}

// Whether pem holds a PEM block of the type (a certificate, a private key) that wolfCrypt can read.
bool pem_parses(const std::string &pem, int type)
{
	DerBuffer *der = nullptr;
	int format = 0;
	const int r = wc_PemToDer(reinterpret_cast<const unsigned char *>(pem.data()), static_cast<long>(pem.size()), type, &der,
		nullptr, nullptr, &format);
	if (der)
		wc_FreeDer(&der);
	return r == 0;
}

} // namespace

std::string hash_password(const std::string &password)
{
	const auto salt = random_bytes(16);
	uint8_t out[64];
	if (!pbkdf2(password, salt, out))
		return "";
	return "@ByteArray(" + b64(salt.data(), salt.size()) + ":" + b64(out, sizeof out) + ")";
}

bool verify_password(const std::string &password, const std::string &stored_in)
{
	std::string stored = stored_in;
	if (stored.starts_with("@ByteArray(") && stored.ends_with(")"))
		stored = stored.substr(11, stored.size() - 12);
	const auto colon = stored.find(':');
	if (colon == std::string::npos)
		return false;
	const auto salt = unb64(stored.substr(0, colon));
	const auto key = unb64(stored.substr(colon + 1));
	uint8_t out[64];
	if (salt.empty() || key.size() != 64 || !pbkdf2(password, salt, out))
		return false;
	uint8_t diff = 0;
	for (size_t i = 0; i < 64; i++)
		diff |= static_cast<uint8_t>(out[i] ^ key[i]);
	return diff == 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Helpers

namespace {

struct ApiError {
	int status;
	std::string message;
};

Response ok_text(const std::string &body = "") { return Response::text(body, 200); }
// What upstream answers for actions that set no result: 204 No Content.
Response no_content()
{
	Response r;
	r.status = 204;
	return r;
}
Response ok_json(const json &j) { return Response::json(j.dump(), 200); }
Response error_response(int status, const std::string &message)
{
	return Response::text(message.empty() ? http::status_text(status) : message, status);
}

[[noreturn]] void fail(int status, const std::string &message = "") { throw ApiError{ status, message }; }

std::string lower(std::string s)
{
	for (auto &c : s)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

std::vector<std::string> split(const std::string &s, char sep)
{
	std::vector<std::string> out;
	std::string cur;
	for (char c : s) {
		if (c == sep) {
			if (!cur.empty())
				out.push_back(cur);
			cur.clear();
		} else {
			cur += c;
		}
	}
	if (!cur.empty())
		out.push_back(cur);
	return out;
}

std::vector<std::string> split_lines(const std::string &s)
{
	std::vector<std::string> out;
	for (auto line : split(s, '\n')) {
		while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
			line.pop_back();
		if (!line.empty())
			out.push_back(line);
	}
	return out;
}

std::string trim(const std::string &s)
{
	const auto a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos)
		return "";
	return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

std::optional<bool> parse_bool(const std::string &s)
{
	const std::string l = lower(trim(s));
	if (l == "true" || l == "1")
		return true;
	if (l == "false" || l == "0")
		return false;
	return std::nullopt;
}

std::optional<int64_t> parse_int(const std::string &s)
{
	if (trim(s).empty())
		return std::nullopt;
	try {
		size_t used = 0;
		const int64_t v = std::stoll(trim(s), &used);
		return v;
	} catch (...) {
		return std::nullopt;
	}
}

std::optional<double> parse_double(const std::string &s)
{
	if (trim(s).empty())
		return std::nullopt;
	try {
		return std::stod(trim(s));
	} catch (...) {
		return std::nullopt;
	}
}

std::string mime_type(const std::string &path)
{
	static const std::map<std::string, std::string> types = { { ".html", "text/html" }, { ".htm", "text/html" },
		{ ".js", "text/javascript" }, { ".mjs", "text/javascript" }, { ".css", "text/css" }, { ".json", "application/json" },
		{ ".png", "image/png" }, { ".gif", "image/gif" }, { ".svg", "image/svg+xml" }, { ".ico", "image/x-icon" },
		{ ".webp", "image/webp" }, { ".jpg", "image/jpeg" }, { ".txt", "text/plain" }, { ".woff", "font/woff" },
		{ ".woff2", "font/woff2" }, { ".ttf", "font/ttf" }, { ".eot", "application/vnd.ms-fontobject" },
		{ ".webmanifest", "application/manifest+json" }, { ".wasm", "application/wasm" } };
	const auto dot = path.rfind('.');
	if (dot != std::string::npos)
		if (auto it = types.find(lower(path.substr(dot))); it != types.end())
			return it->second;
	return "application/octet-stream";
}

bool translatable(const std::string &type) { return type.starts_with("text/") || type == "application/json"; }

std::string caching(const std::string &type)
{
	if (type.starts_with("image/"))
		return "private, max-age=604800";
	if (type == "text/css" || type == "text/javascript")
		return "private, max-age=43200";
	return "no-store";
}

// The headers qBittorrent sends on every response (WebApplication::configure): Cross-Origin-Opener-Policy,
// Referrer-Policy and the content security policy only with its own WebUI, not an alternative one.
void add_security_headers(Response &r, const Preferences &prefs, bool stock_ui)
{
	r.set("X-XSS-Protection", "1; mode=block");
	r.set("X-Content-Type-Options", "nosniff");
	const bool clickjacking = prefs.value<bool>("web_ui_clickjacking_protection_enabled");
	if (stock_ui) {
		r.set("Cross-Origin-Opener-Policy", "same-origin");
		r.set("Referrer-Policy", "same-origin");
	}
	if (clickjacking)
		r.set("X-Frame-Options", "SAMEORIGIN");
	std::string csp = stock_ui ? "default-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; script-src "
								 "'self' 'unsafe-inline'; object-src 'none'; form-action 'self'; frame-src 'self' blob:;"
							   : "";
	if (clickjacking)
		csp += std::string(csp.empty() ? "" : " ") + "frame-ancestors 'self';";
	if (!csp.empty())
		r.set("Content-Security-Policy", csp);
}

// application/x-www-form-urlencoded and multipart/form-data bodies.
struct Upload {
	std::string filename;
	std::string data;
};
void parse_body(const Request &req, std::map<std::string, std::string> &params, std::vector<Upload> &uploads)
{
	const std::string type = req.header("content-type");
	if (type.starts_with("application/x-www-form-urlencoded") || (type.empty() && req.method == "POST")) {
		std::istringstream qs(req.body);
		std::string kv;
		while (std::getline(qs, kv, '&')) {
			if (kv.empty())
				continue;
			const auto eq = kv.find('=');
			params[http::url_decode(kv.substr(0, eq))] = eq == std::string::npos ? "" : http::url_decode(kv.substr(eq + 1));
		}
	} else if (type.starts_with("multipart/form-data")) {
		auto bpos = type.find("boundary=");
		if (bpos == std::string::npos)
			return;
		std::string boundary = type.substr(bpos + 9);
		if (!boundary.empty() && boundary.front() == '"')
			boundary = boundary.substr(1, boundary.find('"', 1) - 1);
		const std::string delim = "--" + boundary;
		size_t pos = req.body.find(delim);
		while (pos != std::string::npos) {
			pos += delim.size();
			if (req.body.compare(pos, 2, "--") == 0)
				break;
			if (req.body.compare(pos, 2, "\r\n") == 0)
				pos += 2;
			const size_t head_end = req.body.find("\r\n\r\n", pos);
			if (head_end == std::string::npos)
				break;
			const std::string head = req.body.substr(pos, head_end - pos);
			const size_t next = req.body.find("\r\n" + delim, head_end + 4);
			if (next == std::string::npos)
				break;
			std::string content = req.body.substr(head_end + 4, next - head_end - 4);
			std::string name, filename;
			std::smatch m;
			static const std::regex name_re(R"re(name="([^"]*)")re", std::regex::icase);
			static const std::regex file_re(R"re(filename="([^"]*)")re", std::regex::icase);
			if (std::regex_search(head, m, file_re))
				filename = m[1];
			const std::string head_wo_filename = std::regex_replace(head, file_re, "");
			if (std::regex_search(head_wo_filename, m, name_re))
				name = m[1];
			if (!filename.empty() || name == "torrents")
				uploads.push_back({ filename.empty() ? name : filename, std::move(content) });
			else
				params[name] = std::move(content);
			pos = next + 2;
		}
	}
}

json torrent_json(const TorrentInfo &t)
{
	std::string tags;
	for (const auto &tag : t.tags)
		tags += (tags.empty() ? "" : ", ") + tag;
	return {
		{ "hash", t.id },
		{ "infohash_v1", t.infohash_v1 },
		{ "infohash_v2", t.infohash_v2 },
		{ "name", t.name },
		{ "has_metadata", t.has_metadata },
		{ "created_by", t.created_by },
		{ "creation_date", t.creation_date },
		{ "private", t.has_metadata ? json(t.is_private) : json() },
		{ "total_size", t.total_size },
		{ "pieces_num", t.pieces_num },
		{ "piece_size", t.piece_size },
		{ "magnet_uri", t.magnet_uri },
		{ "size", t.size },
		{ "progress", t.progress },
		{ "total_wasted", t.total_wasted },
		{ "pieces_have", t.pieces_have },
		{ "dlspeed", t.dlspeed },
		{ "upspeed", t.upspeed },
		{ "priority", t.queue_position },
		{ "num_seeds", t.num_seeds },
		{ "num_complete", t.num_complete },
		{ "num_leechs", t.num_leechs },
		{ "num_incomplete", t.num_incomplete },
		{ "state", state_name(t.state) },
		{ "eta", t.eta },
		{ "seq_dl", t.seq_dl },
		{ "f_l_piece_prio", t.f_l_piece_prio },
		{ "category", t.category },
		{ "tags", tags },
		{ "super_seeding", t.super_seeding },
		{ "force_start", t.force_start },
		{ "save_path", t.save_path },
		{ "download_path", t.download_path },
		{ "content_path", t.content_path },
		{ "root_path", t.root_path },
		{ "added_on", t.added_on },
		{ "completion_on", t.completion_on },
		{ "tracker", t.current_tracker },
		{ "trackers_count", t.trackers_count },
		{ "dl_limit", t.dl_limit },
		{ "up_limit", t.up_limit },
		{ "downloaded", t.downloaded },
		{ "uploaded", t.uploaded },
		{ "downloaded_session", t.downloaded_session },
		{ "uploaded_session", t.uploaded_session },
		{ "amount_left", t.amount_left },
		{ "completed", t.completed },
		{ "connections_count", t.connections },
		{ "connections_limit", t.connections_limit },
		{ "max_ratio", t.max_ratio },
		{ "max_seeding_time", t.max_seeding_time },
		{ "max_inactive_seeding_time", t.max_inactive_seeding_time },
		{ "ratio", t.ratio },
		{ "ratio_limit", t.ratio_limit },
		{ "popularity", t.popularity },
		{ "seeding_time_limit", t.seeding_time_limit },
		{ "inactive_seeding_time_limit", t.inactive_seeding_time_limit },
		{ "share_limits_mode", t.share_limits_mode },
		{ "share_limit_action", t.share_limit_action },
		{ "seen_complete", t.seen_complete },
		{ "auto_tmm", t.auto_tmm },
		{ "time_active", t.time_active },
		{ "seeding_time", t.seeding_time },
		{ "last_activity", t.last_activity },
		{ "availability", t.availability },
		{ "reannounce", t.reannounce },
		{ "comment", t.comment },
		{ "has_tracker_warning", false },
		{ "has_tracker_error", false },
		{ "has_other_announce_error", false },
	};
}

json category_json(const std::string &name, const CategoryOptions &o)
{
	json c = { { "name", name }, { "savePath", o.save_path }, { "download_path", json() }, { "ratio_limit", -2 },
		{ "seeding_time_limit", -2 }, { "inactive_seeding_time_limit", -2 }, { "share_limit_action", "Default" },
		{ "share_limits_mode", "Default" } };
	if (o.download_path)
		c["download_path"] = o.download_path_enabled ? json(*o.download_path) : json(false);
	return c;
}

bool filter_matches(const std::string &filter, const TorrentInfo &t)
{
	const TorrentState s = t.state;
	if (filter.empty() || filter == "all")
		return true;
	if (filter == "downloading")
		return state_is_downloading(s);
	if (filter == "seeding")
		return state_is_seeding(s);
	if (filter == "completed")
		return state_is_seeding(s);
	if (filter == "stopped" || filter == "paused")
		return state_is_stopped(s);
	if (filter == "running" || filter == "resumed")
		return !state_is_stopped(s);
	if (filter == "active")
		return state_is_active(s) || t.dlspeed > 0 || t.upspeed > 0;
	if (filter == "inactive")
		return !(state_is_active(s) || t.dlspeed > 0 || t.upspeed > 0);
	if (filter == "stalled")
		return s == TorrentState::stalledDL || s == TorrentState::stalledUP;
	if (filter == "stalled_uploading")
		return s == TorrentState::stalledUP;
	if (filter == "stalled_downloading")
		return s == TorrentState::stalledDL;
	if (filter == "checking")
		return s == TorrentState::checkingDL || s == TorrentState::checkingUP || s == TorrentState::checkingResumeData;
	if (filter == "moving")
		return s == TorrentState::moving;
	if (filter == "errored")
		return state_is_errored(s);
	return true;
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------
// Sessions

struct WebUI::SessionState {
	std::string id;
	std::chrono::steady_clock::time_point last_used;
	// sync/maindata's last snapshot, to send differences.
	int last_rid = 0;
	json last_torrents = json::object();
	json last_categories = json::object();
	std::set<std::string> last_tags;
	json last_server_state = json::object();
	// sync/torrentPeers', per torrent.
	std::map<std::string, std::pair<int, json>> peers;
};

struct WebUI::ApiCall {
	const Request &req;
	std::map<std::string, std::string> params;
	std::vector<Upload> uploads;
	SessionState *session = nullptr;
	std::string action;
	const std::string &p(const std::string &name) const
	{
		static const std::string empty;
		auto it = params.find(name);
		return it == params.end() ? empty : it->second;
	}
	bool has(const std::string &name) const { return params.contains(name); }
	const std::string &need(const std::string &name) const
	{
		if (!params.contains(name))
			fail(400, "Missing required parameter: " + name);
		return params.at(name);
	}
	std::vector<std::string> hashes(const std::string &name = "hashes") const
	{
		std::vector<std::string> out;
		for (auto &h : split(need(name), '|'))
			out.push_back(lower(trim(h)));
		return out;
	}
};

WebUI::WebUI(Services services) : svc_(std::move(services))
{
	cache_id_ = random_token(8);
}

WebUI::~WebUI() { stop(); }

uint16_t WebUI::port() const { return server_ ? server_->port() : 0; }

std::string WebUI::temporary_password() const
{
	std::lock_guard lock(mu_);
	return temp_password_;
}

bool WebUI::start(std::string *error)
{
	// No password yet: make one for this run and log it, as qBittorrent 4.6+ does.
	if (svc_.prefs->value<std::string>("web_ui_password_pbkdf2").empty()) {
		std::lock_guard lock(mu_);
		temp_password_ = random_token(9);
		platform::log("The WebUI administrator username is: " + svc_.prefs->value<std::string>("web_ui_username"),
			platform::LogType::info);
		platform::log("The WebUI administrator password was not set. A temporary password is provided for this "
					  "session: " +
				temp_password_,
			platform::LogType::warning);
	}
	server_ = std::make_unique<http::Server>([this](const Request &r) { return handle(r); }, 24);
	const int port = svc_.prefs->value<int>("web_ui_port");
	if (!server_->start("0.0.0.0", static_cast<uint16_t>(port > 0 ? port : 8080), nullptr, error)) {
		server_.reset();
		return false;
	}
	platform::log(std::format("WebUI: listening on port {}", server_->port()), platform::LogType::info);
	return true;
}

void WebUI::stop()
{
	if (server_)
		server_->stop();
	server_.reset();
}

std::string WebUI::session_cookie_name() const
{
	return "QBT_SID_" + std::to_string(svc_.prefs->value<int>("web_ui_port"));
}

bool WebUI::local_bypass(const Request &req) const
{
	if (!svc_.prefs->value<bool>("bypass_local_auth"))
		return false;
	const std::string ip = req.remote.substr(0, req.remote.rfind(':'));
	return ip == "127.0.0.1" || ip == "::1" || ip.starts_with("127.");
}

WebUI::SessionState *WebUI::find_session(const Request &req)
{
	std::lock_guard lock(mu_);
	const int timeout = svc_.prefs->value<int>("web_ui_session_timeout");
	const auto now = std::chrono::steady_clock::now();
	if (timeout > 0)
		std::erase_if(sessions_, [&](const auto &kv) { return now - kv.second->last_used > std::chrono::seconds(timeout); });
	// API key (qBittorrent 5.2+: "Authorization: Bearer <key>").
	const std::string key = svc_.prefs->value<std::string>("web_ui_api_key");
	if (const std::string a = req.header("authorization"); !key.empty() && a == "Bearer " + key) {
		auto &s = sessions_["apikey"];
		if (!s) {
			s = std::make_unique<SessionState>();
			s->id = "apikey";
		}
		s->last_used = now;
		return s.get();
	}
	auto it = req.cookies.find(session_cookie_name());
	if (it == req.cookies.end())
		it = req.cookies.find("SID"); // qBittorrent before 5.0
	if (it != req.cookies.end())
		if (auto s = sessions_.find(it->second); s != sessions_.end()) {
			s->second->last_used = now;
			return s->second.get();
		}
	return nullptr;
}

bool WebUI::banned(const std::string &ip)
{
	std::lock_guard lock(mu_);
	auto it = failures_.find(ip);
	if (it == failures_.end())
		return false;
	const int max = svc_.prefs->value<int>("web_ui_max_auth_fail_count");
	const int ban = svc_.prefs->value<int>("web_ui_ban_duration");
	if (max > 0 && it->second.first >= max) {
		if (std::chrono::steady_clock::now() - it->second.second < std::chrono::seconds(ban))
			return true;
		failures_.erase(it);
	}
	return false;
}

void WebUI::note_failure(const std::string &ip)
{
	std::lock_guard lock(mu_);
	auto &f = failures_[ip];
	f.first++;
	f.second = std::chrono::steady_clock::now();
}

// ---------------------------------------------------------------------------------------------------------------
// Requests

Response WebUI::handle(const Request &req)
{
	Response r;
	const std::string ip = req.remote.substr(0, req.remote.rfind(':'));
	// Host header validation (qBittorrent's DNS-rebinding protection): with a domain list other than "*", the Host
	// must be one of them or an IP address.
	if (svc_.prefs->value<bool>("web_ui_host_header_validation_enabled")) {
		const std::string domains = svc_.prefs->value<std::string>("web_ui_domain_list");
		std::string host = req.header("host");
		host = host.substr(0, host.rfind(':') == std::string::npos || host.back() == ']' ? host.size() : host.rfind(':'));
		const bool is_ip = std::regex_match(host, std::regex(R"(^\d{1,3}(\.\d{1,3}){3}$|^\[.*\]$)"));
		bool allowed = domains.empty() || domains == "*" || is_ip || host.empty() || host == "localhost";
		for (const auto &d : split(domains, ';'))
			if (lower(trim(d)) == lower(host) || trim(d) == "*")
				allowed = true;
		if (!allowed) {
			r = error_response(401, "Unauthorized");
			add_security_headers(r, *svc_.prefs, stock_webui());
			return r;
		}
	}
	SessionState *session = find_session(req);
	const bool authed = session || local_bypass(req);
	if (!session && authed) {
		// Local requests without login still keep sync state: one shared session for them.
		std::lock_guard lock(mu_);
		auto &s = sessions_["local"];
		if (!s) {
			s = std::make_unique<SessionState>();
			s->id = "local";
		}
		s->last_used = std::chrono::steady_clock::now();
		session = s.get();
	}

	if (req.path.starts_with("/api/v2/")) {
		// CSRF: a POST from another origin is refused (qBittorrent checks Origin and Referer against Host).
		if (svc_.prefs->value<bool>("web_ui_csrf_protection_enabled") && req.method == "POST") {
			const std::string host = req.header("host");
			for (const auto &h : { req.header("origin"), req.header("referer") }) {
				if (h.empty())
					continue;
				const auto scheme = h.find("://");
				std::string origin_host = scheme == std::string::npos ? h : h.substr(scheme + 3);
				origin_host = origin_host.substr(0, origin_host.find('/'));
				if (lower(origin_host) != lower(host)) {
					r = error_response(401, "Unauthorized");
					add_security_headers(r, *svc_.prefs, stock_webui());
					return r;
				}
			}
		}
		const std::string rest = req.path.substr(8);
		const auto slash = rest.find('/');
		const std::string scope = rest.substr(0, slash);
		const std::string action = slash == std::string::npos ? "" : rest.substr(slash + 1);
		if (!authed && !(scope == "auth" && action == "login")) {
			r = error_response(403, "Forbidden");
		} else if (banned(ip)) {
			r = error_response(403, "Your IP address has been banned after too many failed authentication attempts.");
		} else {
			r = api(req, scope, action, session);
		}
	} else {
		r = serve_file(req, authed);
	}
	add_security_headers(r, *svc_.prefs, stock_webui());
	return r;
}

Response WebUI::serve_file(const Request &req, bool authed)
{
	if (req.method != "GET" && req.method != "HEAD")
		return error_response(405, "Method Not Allowed");
	std::string path = req.path;
	if (path.find('\\') != std::string::npos)
		return error_response(400, "Bad Request");
	for (const auto &part : split(path, '/'))
		if (part == "." || part == "..")
			return error_response(400, "Bad Request");
	if (path == "/" || path.empty())
		path = "/index.html";
	const std::string root = webui_root();
	const bool stock = stock_webui();
	// A name the volume can't hold is stored under fs_rules' short form of it (scripts/package.sh does the same), so
	// look for that when the name itself isn't there: VueTorrent's font files run to 45 bytes, FATX holds 42.
	auto find = [](const std::string &dir, const std::string &rel) -> std::string {
		std::error_code e;
		const std::string direct = dir + rel;
		if (stdfs::is_regular_file(direct, e))
			return direct;
		// rel starts with '/', which fit_path would drop with the empty first part
		const std::string fitted = dir + "/" + fs::fit_path(std::string_view(rel).substr(1), fs::rules_named("fatx"));
		return stdfs::is_regular_file(fitted, e) ? fitted : std::string();
	};
	std::string local = authed ? find(root + "/private", path) : std::string();
	if (local.empty())
		local = find(root + "/public", path);
	if (local.empty())
		return error_response(404, "Not Found");
	// the type from the name asked for (a fitted name keeps its extension, but take no chances)
	const std::string type = mime_type(path);
	std::string body;
	{
		std::lock_guard lock(mu_);
		if (auto it = translated_.find(local); it != translated_.end())
			body = it->second;
	}
	if (body.empty()) {
		std::ifstream in(local, std::ios::binary);
		std::stringstream ss;
		ss << in.rdbuf();
		body = ss.str();
		if (stock && translatable(type)) {
			// WebApplication::translateDocument: no translations ship here, so each QBT_TR(text)QBT_TR[CONTEXT=x]
			// becomes its source text (with " as &#34;).
			const std::string locale = svc_.prefs->value<std::string>("locale");
			size_t pos = 0;
			while ((pos = body.find("${LANG}", pos)) != std::string::npos)
				body.replace(pos, 7, locale.substr(0, 2));
			pos = 0;
			while ((pos = body.find("${CACHEID}", pos)) != std::string::npos)
				body.replace(pos, 10, cache_id_);
			pos = 0;
			while ((pos = body.find("${LANGUAGE_OPTIONS}", pos)) != std::string::npos)
				body.replace(pos, 19, "<option value=\"en\">English</option>");
			std::string out;
			out.reserve(body.size());
			size_t i = 0;
			while (true) {
				const size_t start = body.find("QBT_TR(", i);
				if (start == std::string::npos) {
					out.append(body, i, std::string::npos);
					break;
				}
				const size_t end = body.find(")QBT_TR[CONTEXT=", start + 7);
				const size_t close = end == std::string::npos ? std::string::npos : body.find(']', end + 16);
				if (end == std::string::npos || close == std::string::npos) {
					out.append(body, i, std::string::npos);
					break;
				}
				out.append(body, i, start - i);
				std::string text = body.substr(start + 7, end - start - 7);
				size_t q = 0;
				while ((q = text.find('"', q)) != std::string::npos) {
					text.replace(q, 1, "&#34;");
					q += 5;
				}
				out += text;
				i = close + 1;
			}
			body = std::move(out);
			std::lock_guard lock(mu_);
			translated_[local] = body;
		}
	}
	Response r;
	r.body = std::move(body);
	r.set("Content-Type", type + (translatable(type) ? "; charset=UTF-8" : ""));
	r.set("Cache-Control", caching(type));
	return r;
}

// qBittorrent's alternative WebUI when it's set, else what ships beside the .xex (webui/).
std::string WebUI::webui_root() const
{
	if (svc_.prefs->value<bool>("alternative_webui_enabled") && !svc_.prefs->value<std::string>("alternative_webui_path").empty())
		return svc_.prefs->value<std::string>("alternative_webui_path");
	return svc_.assets_dir + "/webui";
}

// qBittorrent's own WebUI has a private/ folder (its pages after login); VueTorrent and the other alternatives don't.
bool WebUI::stock_webui() const
{
	std::error_code ec;
	return stdfs::is_directory(webui_root() + "/private", ec);
}

Response WebUI::api(const Request &req, const std::string &scope, const std::string &action, SessionState *session)
{
	ApiCall c{ req, {}, {}, session, action };
	// GET/HEAD take the query; POST the body (and qBittorrent ignores the query then, but clients mix them: take both).
	c.params = req.params;
	if (req.method == "POST")
		parse_body(req, c.params, c.uploads);
	else if (req.method != "GET" && req.method != "HEAD")
		return error_response(405, "Method Not Allowed");
	try {
		if (scope == "auth")
			return auth(c);
		if (scope == "app")
			return app(c);
		if (scope == "log")
			return log(c);
		if (scope == "sync")
			return sync(c);
		if (scope == "transfer")
			return transfer(c);
		if (scope == "torrents")
			return torrents(c);
		if (scope == "rss")
			return rss(c);
		if (scope == "search")
			return search(c);
		if (scope == "torrentcreator")
			return creator(c);
		if (scope == "clientdata")
			return clientdata(c);
		return error_response(404, "Not Found");
	} catch (const ApiError &e) {
		return error_response(e.status, e.message);
	} catch (const nlohmann::json::exception &e) {
		return error_response(400, e.what());
	}
}

// ---------------------------------------------------------------------------------------------------------------
// auth

Response WebUI::auth(ApiCall &c)
{
	const std::string ip = c.req.remote.substr(0, c.req.remote.rfind(':'));
	if (c.action == "login") {
		if (c.session) {
			Response r = ok_text("Ok.");
			return r;
		}
		if (banned(ip))
			fail(403, "Your IP address has been banned after too many failed authentication attempts.");
		const std::string user = c.p("username"), pass = c.p("password");
		const std::string stored = svc_.prefs->value<std::string>("web_ui_password_pbkdf2");
		bool good = user == svc_.prefs->value<std::string>("web_ui_username");
		if (good) {
			std::lock_guard lock(mu_);
			good = stored.empty() ? (!temp_password_.empty() && pass == temp_password_) : false;
		}
		if (!good && user == svc_.prefs->value<std::string>("web_ui_username") && !stored.empty())
			good = verify_password(pass, stored);
		if (!good) {
			note_failure(ip);
			platform::log("WebUI: login failure from " + ip, platform::LogType::warning);
			fail(401, "Fails.");
		}
		auto s = std::make_unique<SessionState>();
		s->id = random_token(32);
		s->last_used = std::chrono::steady_clock::now();
		const std::string sid = s->id;
		{
			std::lock_guard lock(mu_);
			failures_.erase(ip);
			sessions_[sid] = std::move(s);
		}
		Response r = ok_text("Ok.");
		r.set("Set-Cookie", session_cookie_name() + "=" + sid + "; HttpOnly; SameSite=Strict; path=/");
		return r;
	}
	if (c.action == "logout") {
		if (c.session) {
			std::lock_guard lock(mu_);
			sessions_.erase(c.session->id);
		}
		Response r = ok_text();
		r.set("Set-Cookie", session_cookie_name() + "=; path=/; expires=Thu, 01 Jan 1970 00:00:00 GMT");
		return r;
	}
	return error_response(404, "Not Found");
}

// ---------------------------------------------------------------------------------------------------------------
// app

Response WebUI::app(ApiCall &c)
{
	const std::string &a = c.action;
	if (a == "version")
		return ok_text(kQbtVersion);
	if (a == "webapiVersion")
		return ok_text(kWebApiVersion);
	if (a == "buildInfo") {
		return ok_json({ { "qt", "none" }, { "libtorrent", LIBTORRENT_VERSION ".0" },
			{ "boost", std::format("{}.{}.{}", BOOST_VERSION / 100000, BOOST_VERSION / 100 % 1000, BOOST_VERSION % 100) },
			{ "openssl", std::string("wolfSSL ") + LIBWOLFSSL_VERSION_STRING }, { "zlib", "none" },
			{ "bitness", static_cast<int>(sizeof(void *) * 8) },
#ifdef __XSDK__
			{ "platform", "xbox360" },
#else
			{ "platform", "linux" },
#endif
			{ "xqbittorrent", std::string(client_version()) } });
	}
	if (a == "shutdown") {
		platform::request_restart(platform::RestartKind::shutdown);
		return ok_text();
	}
	if (a == "preferences") {
		json p = svc_.prefs->all();
		p.erase("web_ui_password_pbkdf2");
		return ok_json(p);
	}
	if (a == "setPreferences") {
		json changes = json::parse(c.need("json"));
		if (changes.contains("web_ui_password")) {
			const std::string pw = changes["web_ui_password"].get<std::string>();
			changes.erase("web_ui_password");
			if (pw.size() < 6)
				fail(400, "The WebUI password must be at least 6 characters long.");
			changes["web_ui_password_pbkdf2"] = hash_password(pw);
			std::lock_guard lock(mu_);
			temp_password_.clear();
		}
		svc_.prefs->set(changes);
		return ok_text();
	}
	if (a == "defaultSavePath")
		return ok_text(svc_.session->default_save_path());
	if (a == "networkInterfaceList")
		return ok_json(json::array({ { { "name", "eth0" }, { "value", "eth0" } } }));
	if (a == "networkInterfaceAddressList")
		return ok_json(lan_ipv4_addresses());
	if (a == "sendTestEmail")
		fail(409, "Email notifications aren't available on this platform");
	if (a == "getFreeSpaceAtPath") {
		struct statvfs v {};
		if (statvfs(c.need("path").c_str(), &v) != 0)
			fail(409, "Unable to get free space at path");
		return ok_text(std::to_string(static_cast<int64_t>(v.f_bavail) * static_cast<int64_t>(v.f_frsize)));
	}
	if (a == "getDirectoryContent") {
		const std::string dir = c.need("dirPath");
		const std::string mode = c.has("mode") ? c.p("mode") : "all";
		std::error_code ec;
		if (!stdfs::is_directory(dir, ec))
			fail(404, "Directory doesn't exist");
		json out = json::array();
		for (const auto &e : stdfs::directory_iterator(dir, ec)) {
			const bool isdir = e.is_directory(ec);
			if ((mode == "dirs" && !isdir) || (mode == "files" && isdir))
				continue;
			out.push_back(e.path().string());
		}
		return ok_json(out);
	}
	if (a == "cookies")
		return ok_json(json::array());
	if (a == "setCookies")
		return ok_text();
	if (a == "rotateAPIKey") {
		const std::string key = "qbt_" + random_token(32);
		svc_.prefs->set({ { "web_ui_api_key", key } });
		return ok_json({ { "apiKey", key } });
	}
	if (a == "deleteAPIKey") {
		svc_.prefs->set({ { "web_ui_api_key", "" } });
		return no_content();
	}
	return error_response(404, "Not Found");
}

// ---------------------------------------------------------------------------------------------------------------
// log

Response WebUI::log(ApiCall &c)
{
	if (c.action == "main") {
		const int64_t last = parse_int(c.p("last_known_id")).value_or(-1);
		const bool normal = parse_bool(c.p("normal")).value_or(true), info = parse_bool(c.p("info")).value_or(true),
				   warning = parse_bool(c.p("warning")).value_or(true),
				   critical = parse_bool(c.p("critical")).value_or(true);
		json out = json::array();
		for (const auto &l : platform::recent_log(last)) {
			const bool want = (l.type == platform::LogType::normal && normal) || (l.type == platform::LogType::info && info) ||
				(l.type == platform::LogType::warning && warning) || (l.type == platform::LogType::critical && critical);
			if (want)
				out.push_back({ { "id", l.id }, { "message", l.message }, { "timestamp", l.timestamp_ms / 1000 },
					{ "type", static_cast<int>(l.type) } });
		}
		return ok_json(out);
	}
	if (c.action == "peers")
		return ok_json(json::array());
	return error_response(404, "Not Found");
}

// ---------------------------------------------------------------------------------------------------------------
// sync

json WebUI::maindata(SessionState &s, int rid)
{
	json torrents = json::object();
	for (const auto &t : svc_.session->torrents()) {
		json j = torrent_json(t);
		j.erase("hash");
		torrents[t.id] = j;
	}
	json categories = json::object();
	for (const auto &[name, o] : svc_.session->categories())
		categories[name] = category_json(name, o);
	const std::set<std::string> tags = svc_.session->tags();
	const GlobalStats st = svc_.session->stats();
	json trackers = json::object();
	const json server_state = {
		{ "alltime_dl", st.alltime_dl },
		{ "alltime_ul", st.alltime_ul },
		{ "average_time_queue", 0 },
		{ "connection_status", st.connection_status },
		{ "dht_nodes", st.dht_nodes },
		{ "dl_info_data", st.dl_session },
		{ "dl_info_speed", st.dl_rate },
		{ "dl_rate_limit", st.dl_limit },
		{ "free_space_on_disk", st.free_space },
		{ "global_ratio",
			st.alltime_dl > 0 ? std::format("{:.2f}", static_cast<double>(st.alltime_ul) / static_cast<double>(st.alltime_dl)) : "-" },
		{ "last_external_address_v4", "" },
		{ "last_external_address_v6", "" },
		{ "queued_io_jobs", st.queued_io_jobs },
		{ "queued_tracker_announces", 0 },
		{ "queueing", svc_.prefs->value<bool>("queueing_enabled") },
		{ "read_cache_hits", "0" },
		{ "read_cache_overload", "0" },
		{ "refresh_interval", svc_.prefs->value<int>("refresh_interval") },
		{ "request_latency", 0 },
		{ "session_state", false },
		{ "total_buffers_size", 0 },
		{ "total_peer_connections", st.total_peer_connections },
		{ "total_queued_size", 0 },
		{ "total_wasted_session", 0 },
		{ "up_info_data", st.up_session },
		{ "up_info_speed", st.up_rate },
		{ "up_rate_limit", st.up_limit },
		{ "use_alt_speed_limits", st.alt_speed },
		{ "use_subcategories", svc_.prefs->value<bool>("use_subcategories") },
		{ "write_cache_overload", "0" },
	};

	const bool full = rid == 0 || rid != s.last_rid;
	json out = { { "rid", (s.last_rid % 1000000) + 1 } };
	if (full) {
		out["full_update"] = true;
		out["torrents"] = torrents;
		out["categories"] = categories;
		out["tags"] = json(std::vector<std::string>(tags.begin(), tags.end()));
		out["trackers"] = trackers;
		out["server_state"] = server_state;
	} else {
		// Only what changed since the snapshot the client has: per torrent, the keys whose values differ.
		json changed = json::object();
		for (auto it = torrents.begin(); it != torrents.end(); ++it) {
			if (!s.last_torrents.contains(it.key())) {
				changed[it.key()] = it.value();
				continue;
			}
			const json &old = s.last_torrents[it.key()];
			json diff = json::object();
			for (auto f = it.value().begin(); f != it.value().end(); ++f)
				if (!old.contains(f.key()) || old[f.key()] != f.value())
					diff[f.key()] = f.value();
			if (!diff.empty())
				changed[it.key()] = diff;
		}
		if (!changed.empty())
			out["torrents"] = changed;
		json removed = json::array();
		for (auto it = s.last_torrents.begin(); it != s.last_torrents.end(); ++it)
			if (!torrents.contains(it.key()))
				removed.push_back(it.key());
		if (!removed.empty())
			out["torrents_removed"] = removed;
		json cat_changed = json::object();
		for (auto it = categories.begin(); it != categories.end(); ++it)
			if (!s.last_categories.contains(it.key()) || s.last_categories[it.key()] != it.value())
				cat_changed[it.key()] = it.value();
		if (!cat_changed.empty())
			out["categories"] = cat_changed;
		json cat_removed = json::array();
		for (auto it = s.last_categories.begin(); it != s.last_categories.end(); ++it)
			if (!categories.contains(it.key()))
				cat_removed.push_back(it.key());
		if (!cat_removed.empty())
			out["categories_removed"] = cat_removed;
		json tags_added = json::array(), tags_removed = json::array();
		for (const auto &t : tags)
			if (!s.last_tags.contains(t))
				tags_added.push_back(t);
		for (const auto &t : s.last_tags)
			if (!tags.contains(t))
				tags_removed.push_back(t);
		if (!tags_added.empty())
			out["tags"] = tags_added;
		if (!tags_removed.empty())
			out["tags_removed"] = tags_removed;
		json ss = json::object();
		for (auto it = server_state.begin(); it != server_state.end(); ++it)
			if (!s.last_server_state.contains(it.key()) || s.last_server_state[it.key()] != it.value())
				ss[it.key()] = it.value();
		if (!ss.empty())
			out["server_state"] = ss;
	}
	s.last_rid = out["rid"];
	s.last_torrents = std::move(torrents);
	s.last_categories = std::move(categories);
	s.last_tags = tags;
	s.last_server_state = server_state;
	return out;
}

Response WebUI::sync(ApiCall &c)
{
	SessionState fallback;
	SessionState &s = c.session ? *c.session : fallback;
	if (c.action == "maindata") {
		const int rid = static_cast<int>(parse_int(c.p("rid")).value_or(0));
		std::lock_guard lock(mu_);
		return ok_json(maindata(s, rid));
	}
	if (c.action == "torrentPeers") {
		const std::string id = lower(c.need("hash"));
		if (!svc_.session->torrent(id))
			fail(404, "Not Found");
		const int rid = static_cast<int>(parse_int(c.p("rid")).value_or(0));
		json peers = json::object();
		for (const auto &p : svc_.session->peers(id))
			peers[p.ip + ":" + std::to_string(p.port)] = {
				{ "client", p.client }, { "connection", p.connection }, { "country", "" }, { "country_code", "" },
				{ "dl_speed", p.dl_speed }, { "downloaded", p.downloaded }, { "files", "" }, { "flags", p.flags },
				{ "flags_desc", p.flags_desc }, { "ip", p.ip }, { "peer_id_client", p.peer_id_client }, { "port", p.port },
				{ "progress", p.progress }, { "relevance", p.relevance }, { "up_speed", p.up_speed },
				{ "uploaded", p.uploaded } };
		std::lock_guard lock(mu_);
		auto &[last_rid, last] = s.peers[id];
		json out = { { "rid", (last_rid % 1000000) + 1 }, { "show_flags", true } };
		if (rid == 0 || rid != last_rid) {
			out["full_update"] = true;
			out["peers"] = peers;
		} else {
			json changed = json::object(), removed = json::array();
			for (auto it = peers.begin(); it != peers.end(); ++it)
				if (!last.contains(it.key()) || last[it.key()] != it.value())
					changed[it.key()] = it.value();
			for (auto it = last.begin(); it != last.end(); ++it)
				if (!peers.contains(it.key()))
					removed.push_back(it.key());
			if (!changed.empty())
				out["peers"] = changed;
			if (!removed.empty())
				out["peers_removed"] = removed;
		}
		last_rid = out["rid"];
		last = peers;
		return ok_json(out);
	}
	return error_response(404, "Not Found");
}

// ---------------------------------------------------------------------------------------------------------------
// transfer

Response WebUI::transfer(ApiCall &c)
{
	const std::string &a = c.action;
	const GlobalStats st = svc_.session->stats();
	if (a == "info")
		return ok_json({ { "connection_status", st.connection_status }, { "dht_nodes", st.dht_nodes },
			{ "dl_info_data", st.dl_session }, { "dl_info_speed", st.dl_rate }, { "dl_rate_limit", st.dl_limit },
			{ "last_external_address_v4", "" }, { "last_external_address_v6", "" }, { "up_info_data", st.up_session },
			{ "up_info_speed", st.up_rate }, { "up_rate_limit", st.up_limit } });
	if (a == "speedLimitsMode")
		return ok_text(st.alt_speed ? "1" : "0");
	if (a == "toggleSpeedLimitsMode") {
		svc_.session->set_alt_speed(!st.alt_speed);
		return ok_text();
	}
	if (a == "setSpeedLimitsMode") {
		const auto mode = parse_int(c.need("mode"));
		if (!mode || (*mode != 0 && *mode != 1))
			fail(400, "`mode` must be 0 or 1");
		svc_.session->set_alt_speed(*mode == 1);
		return ok_text();
	}
	if (a == "downloadLimit")
		return ok_text(std::to_string(st.dl_limit));
	if (a == "uploadLimit")
		return ok_text(std::to_string(st.up_limit));
	if (a == "setDownloadLimit") {
		svc_.session->set_global_limits(parse_int(c.need("limit")).value_or(0), std::nullopt);
		return ok_text();
	}
	if (a == "setUploadLimit") {
		svc_.session->set_global_limits(std::nullopt, parse_int(c.need("limit")).value_or(0));
		return ok_text();
	}
	if (a == "getSpeedLimits" || a == "setSpeedLimits") {
		if (a == "setSpeedLimits") {
			json changes = json::object();
			for (const char *k : { "dl_limit", "up_limit", "alt_dl_limit", "alt_up_limit" })
				if (c.has(k))
					changes[k] = parse_int(c.p(k)).value_or(0);
			svc_.prefs->set(changes);
			return no_content();
		}
		const json p = svc_.prefs->all();
		return ok_json({ { "dl_limit", p["dl_limit"] }, { "up_limit", p["up_limit"] }, { "alt_dl_limit", p["alt_dl_limit"] },
			{ "alt_up_limit", p["alt_up_limit"] } });
	}
	if (a == "banPeers")
		return ok_text();
	if (a == "pauseSession" || a == "stopSession") {
		svc_.session->stop_torrents({ "all" });
		return no_content();
	}
	if (a == "resumeSession" || a == "startSession") {
		svc_.session->start_torrents({ "all" });
		return no_content();
	}
	return error_response(404, "Not Found");
}

// ---------------------------------------------------------------------------------------------------------------
// torrents

Response WebUI::torrents(ApiCall &c)
{
	Session &s = *svc_.session;
	const std::string &a = c.action;
	auto require_torrent = [&](const std::string &param = "hash") {
		const std::string id = lower(c.need(param));
		auto t = s.torrent(id);
		if (!t)
			fail(404, "Not Found");
		return *t;
	};

	if (a == "info") {
		std::vector<TorrentInfo> list = s.torrents();
		const std::string filter = c.p("filter");
		std::set<std::string> want;
		if (c.has("hashes"))
			for (auto &h : split(c.p("hashes"), '|'))
				want.insert(lower(h));
		json arr = json::array();
		for (const auto &t : list) {
			if (!filter_matches(filter, t))
				continue;
			if (c.has("category") && t.category != c.p("category"))
				continue;
			if (c.has("tag") && !(c.p("tag").empty() ? t.tags.empty() : t.tags.contains(c.p("tag"))))
				continue;
			if (!want.empty() && !want.contains(t.id))
				continue;
			if (c.has("private") && parse_bool(c.p("private")) && t.is_private != *parse_bool(c.p("private")))
				continue;
			arr.push_back(torrent_json(t));
		}
		if (c.has("sort")) {
			const std::string key = c.p("sort");
			std::stable_sort(arr.begin(), arr.end(), [&](const json &x, const json &y) {
				if (!x.contains(key) || !y.contains(key))
					return false;
				return x[key] < y[key];
			});
			if (parse_bool(c.p("reverse")).value_or(false))
				std::reverse(arr.begin(), arr.end());
		}
		const int64_t offset = parse_int(c.p("offset")).value_or(0);
		const int64_t limit = parse_int(c.p("limit")).value_or(0);
		if (offset != 0 || limit > 0) {
			const int64_t n = static_cast<int64_t>(arr.size());
			const int64_t start = offset < 0 ? std::max<int64_t>(0, n + offset) : std::min(offset, n);
			const int64_t end = limit > 0 ? std::min(n, start + limit) : n;
			arr = json(std::vector<json>(arr.begin() + start, arr.begin() + end));
		}
		return ok_json(arr);
	}
	if (a == "count")
		return ok_text(std::to_string(s.torrents().size()));
	if (a == "properties") {
		const TorrentInfo t = require_torrent();
		return ok_json({ { "addition_date", t.added_on }, { "availability", t.availability }, { "comment", t.comment },
			{ "completion_date", t.completion_on }, { "created_by", t.created_by }, { "creation_date", t.creation_date },
			{ "dl_limit", t.dl_limit > 0 ? t.dl_limit : -1 }, { "dl_speed", t.dlspeed },
			{ "dl_speed_avg", t.time_active > 0 ? t.downloaded_session / t.time_active : -1 },
			{ "download_path", t.download_path }, { "eta", t.eta }, { "has_metadata", t.has_metadata }, { "hash", t.id },
			{ "infohash_v1", t.infohash_v1 }, { "infohash_v2", t.infohash_v2 }, { "is_private", t.is_private },
			{ "last_seen", t.seen_complete }, { "name", t.name }, { "nb_connections", t.connections },
			{ "nb_connections_limit", t.connections_limit }, { "peers", t.num_leechs }, { "peers_total", t.num_incomplete },
			{ "piece_size", t.piece_size }, { "pieces_have", t.pieces_have }, { "pieces_num", t.pieces_num },
			{ "popularity", t.popularity }, { "private", t.is_private }, { "progress", t.progress },
			{ "reannounce", t.reannounce }, { "save_path", t.save_path }, { "seeding_time", t.seeding_time },
			{ "seeds", t.num_seeds }, { "seeds_total", t.num_complete }, { "share_ratio", t.ratio },
			{ "time_elapsed", t.time_active }, { "total_downloaded", t.downloaded },
			{ "total_downloaded_session", t.downloaded_session }, { "total_size", t.total_size },
			{ "total_uploaded", t.uploaded }, { "total_uploaded_session", t.uploaded_session },
			{ "total_wasted", t.total_wasted }, { "up_limit", t.up_limit > 0 ? t.up_limit : -1 },
			{ "up_speed", t.upspeed }, { "up_speed_avg", t.time_active > 0 ? t.uploaded_session / t.time_active : -1 } });
	}
	if (a == "trackers") {
		const TorrentInfo t = require_torrent();
		const GlobalStats st = s.stats();
		const json p = svc_.prefs->all();
		auto special = [&](const char *url, bool on) {
			return json{ { "msg", "" }, { "num_downloaded", 0 }, { "num_leeches", 0 }, { "num_peers", 0 }, { "num_seeds", 0 },
				{ "status", t.is_private || !on ? 0 : 2 }, { "tier", -1 }, { "url", url } };
		};
		json arr = json::array({ special("** [DHT] **", p.value("dht", true) && st.dht_nodes > 0),
			special("** [PeX] **", p.value("pex", true)), special("** [LSD] **", Session::lsd_supported() && p.value("lsd", true)) });
		for (const auto &tr : s.trackers(t.id))
			arr.push_back({ { "url", tr.url }, { "tier", tr.tier }, { "status", tr.status }, { "msg", tr.msg },
				{ "num_peers", tr.num_peers < 0 ? -1 : tr.num_peers }, { "num_seeds", tr.num_seeds },
				{ "num_leeches", tr.num_leeches }, { "num_downloaded", tr.num_downloaded } });
		return ok_json(arr);
	}
	// qBittorrent 5.1's per-torrent SSL parameters (TorrentsController::SSLParametersAction / setSSLParametersAction)
	if (a == "SSLParameters") {
		const TorrentInfo t = require_torrent();
		const SslParams p = s.ssl_parameters(t.id);
		return ok_json({ { "ssl_certificate", p.certificate }, { "ssl_private_key", p.private_key },
			{ "ssl_dh_params", p.dh_params } });
	}
	if (a == "setSSLParameters") {
		const TorrentInfo t = require_torrent();
		SslParams p{ c.need("ssl_certificate"), c.need("ssl_private_key"), c.need("ssl_dh_params") };
		// as SSLParameters::isValid: a certificate and a key that parse, and DH parameters given
		if (!pem_parses(p.certificate, CERT_TYPE) || !pem_parses(p.private_key, PRIVATEKEY_TYPE) || p.dh_params.empty())
			fail(400, "Bad Request");
		s.set_ssl_parameters(t.id, p);
		return ok_text();
	}
	if (a == "webseeds") {
		const TorrentInfo t = require_torrent();
		json arr = json::array();
		for (const auto &u : s.web_seeds(t.id))
			arr.push_back({ { "url", u } });
		return ok_json(arr);
	}
	if (a == "files") {
		const TorrentInfo t = require_torrent();
		std::set<int> indexes;
		if (c.has("indexes"))
			for (auto &i : split(c.p("indexes"), '|'))
				indexes.insert(static_cast<int>(parse_int(i).value_or(-1)));
		json arr = json::array();
		for (const auto &f : s.files(t.id)) {
			if (!indexes.empty() && !indexes.contains(f.index))
				continue;
			json j = { { "index", f.index }, { "name", f.name }, { "size", f.size }, { "progress", f.progress },
				{ "priority", f.priority }, { "piece_range", f.piece_range }, { "availability", f.availability } };
			if (f.is_seed || f.progress >= 1.0)
				j["is_seed"] = f.is_seed;
			else if (f.index == 0)
				j["is_seed"] = false;
			arr.push_back(j);
		}
		return ok_json(arr);
	}
	if (a == "pieceStates") {
		const TorrentInfo t = require_torrent();
		return ok_json(s.piece_states(t.id));
	}
	if (a == "pieceHashes") {
		const TorrentInfo t = require_torrent();
		return ok_json(s.piece_hashes(t.id));
	}
	if (a == "pieceAvailability") {
		const TorrentInfo t = require_torrent();
		return ok_json(json::array());
	}
	if (a == "stop" || a == "pause") {
		s.stop_torrents(c.hashes());
		return ok_text();
	}
	if (a == "start" || a == "resume") {
		s.start_torrents(c.hashes());
		return ok_text();
	}
	if (a == "delete") {
		s.remove(c.hashes(), parse_bool(c.p("deleteFiles")).value_or(false));
		return ok_text();
	}
	if (a == "recheck") {
		s.recheck(c.hashes());
		return ok_text();
	}
	if (a == "reannounce") {
		s.reannounce(c.has("hashes") ? c.hashes() : std::vector<std::string>{ "all" });
		return ok_text();
	}
	if (a == "add") {
		AddParams base;
		if (c.has("savepath") && !c.p("savepath").empty())
			base.save_path = c.p("savepath");
		if (c.has("downloadPath") && !c.p("downloadPath").empty())
			base.download_path = c.p("downloadPath");
		if (auto b = parse_bool(c.p("useDownloadPath")); b && !*b)
			base.download_path = "";
		if (c.has("category"))
			base.category = trim(c.p("category"));
		for (auto &tag : split(c.p("tags"), ','))
			if (!trim(tag).empty())
				base.tags.insert(trim(tag));
		if (c.has("rename") && !c.p("rename").empty())
			base.rename = c.p("rename");
		if (auto b = parse_bool(c.has("stopped") ? c.p("stopped") : c.p("paused")))
			base.stopped = *b;
		if (auto b = parse_bool(c.p("skip_checking")))
			base.skip_checking = *b;
		if (auto b = parse_bool(c.p("sequentialDownload")))
			base.sequential = *b;
		if (auto b = parse_bool(c.p("firstLastPiecePrio")))
			base.first_last_piece = *b;
		if (auto b = parse_bool(c.p("autoTMM")))
			base.auto_tmm = *b;
		if (auto b = parse_bool(c.p("addToTopOfQueue")))
			base.add_to_top = *b;
		if (c.has("contentLayout") && !c.p("contentLayout").empty())
			base.content_layout = c.p("contentLayout");
		if (c.has("stopCondition") && !c.p("stopCondition").empty())
			base.stop_condition = c.p("stopCondition");
		base.dl_limit = parse_int(c.p("dlLimit")).value_or(-1);
		base.up_limit = parse_int(c.p("upLimit")).value_or(-1);
		base.ratio_limit = parse_double(c.p("ratioLimit")).value_or(kUseGlobalRatio);
		base.seeding_time_limit = static_cast<int>(parse_int(c.p("seedingTimeLimit")).value_or(kUseGlobalTime));
		base.inactive_seeding_time_limit =
			static_cast<int>(parse_int(c.p("inactiveSeedingTimeLimit")).value_or(kUseGlobalTime));
		if (c.has("filePriorities"))
			for (auto &p : split(c.p("filePriorities"), ','))
				base.file_priorities.push_back(static_cast<int>(parse_int(p).value_or(1)));
		int success = 0, failure = 0, pending = 0;
		json ids = json::array();
		std::string last_error;
		auto one = [&](AddParams p) {
			std::string err;
			const auto id = s.add(p, &err);
			if (!id) {
				failure++;
				last_error = err;
			} else if (id->empty()) {
				pending++;
			} else {
				success++;
				ids.push_back(*id);
			}
		};
		for (const auto &u : split_lines(c.p("urls"))) {
			AddParams p = base;
			p.source = trim(u);
			// A bare info hash: qBittorrent takes it as a magnet link.
			if (std::regex_match(p.source, std::regex("^[0-9a-fA-F]{40}$|^[0-9a-fA-F]{64}$")))
				p.source = "magnet:?xt=urn:btih:" + p.source;
			one(p);
		}
		for (const auto &up : c.uploads) {
			AddParams p = base;
			p.torrent_data.assign(up.data.begin(), up.data.end());
			one(p);
		}
		if (success + pending == 0) {
			if (failure == 0)
				fail(400, "Missing torrent file or URL");
			fail(409, "Conflict");
		}
		return ok_json({ { "added_torrent_ids", ids }, { "failure_count", failure }, { "pending_count", pending },
			{ "success_count", success } });
	}
	if (a == "addTrackers") {
		const TorrentInfo t = require_torrent();
		s.add_trackers(t.id, split_lines(c.p("urls")));
		return no_content();
	}
	if (a == "editTracker") {
		const TorrentInfo t = require_torrent();
		std::string err;
		if (!s.edit_tracker(t.id, c.need("origUrl"), c.need("newUrl"), &err))
			fail(409, err);
		return no_content();
	}
	if (a == "removeTrackers") {
		const auto ids = c.has("hash") ? std::vector<std::string>{ lower(c.p("hash")) } : c.hashes();
		for (const auto &id : ids)
			s.remove_trackers(id, split(c.need("urls"), '|'));
		return no_content();
	}
	if (a == "addWebSeeds") {
		const TorrentInfo t = require_torrent();
		s.add_web_seeds(t.id, split(c.need("urls"), '|'));
		return ok_text();
	}
	if (a == "editWebSeed") {
		const TorrentInfo t = require_torrent();
		s.remove_web_seeds(t.id, { c.need("origUrl") });
		s.add_web_seeds(t.id, { c.need("newUrl") });
		return ok_text();
	}
	if (a == "removeWebSeeds") {
		const TorrentInfo t = require_torrent();
		s.remove_web_seeds(t.id, split(c.need("urls"), '|'));
		return ok_text();
	}
	if (a == "addPeers") {
		s.add_peers(c.hashes(), split(c.need("peers"), '|'));
		return ok_text();
	}
	if (a == "increasePrio" || a == "decreasePrio" || a == "topPrio" || a == "bottomPrio") {
		if (!svc_.prefs->value<bool>("queueing_enabled"))
			fail(409, "Torrent queueing must be enabled");
		const auto ids = c.hashes();
		if (a == "increasePrio")
			s.queue_up(ids);
		else if (a == "decreasePrio")
			s.queue_down(ids);
		else if (a == "topPrio")
			s.queue_top(ids);
		else
			s.queue_bottom(ids);
		return ok_text();
	}
	if (a == "filePrio") {
		const TorrentInfo t = require_torrent();
		const auto prio = parse_int(c.need("priority"));
		if (!prio || (*prio != 0 && *prio != 1 && *prio != 6 && *prio != 7))
			fail(400, "Priority is not valid");
		std::vector<int> files;
		for (auto &i : split(c.need("id"), '|')) {
			const auto idx = parse_int(i);
			if (!idx)
				fail(400, "File IDs must be integers");
			files.push_back(static_cast<int>(*idx));
		}
		if (!s.set_file_priority(t.id, files, static_cast<int>(*prio)))
			fail(409, "Torrent's metadata has not yet downloaded");
		return ok_text();
	}
	if (a == "downloadLimit" || a == "uploadLimit") {
		json out = json::object();
		for (const auto &id : c.hashes())
			if (auto t = s.torrent(id))
				out[id] = a == "downloadLimit" ? t->dl_limit : t->up_limit;
		return ok_json(out);
	}
	if (a == "setDownloadLimit") {
		s.set_download_limit(c.hashes(), parse_int(c.need("limit")).value_or(0));
		return ok_text();
	}
	if (a == "setUploadLimit") {
		s.set_upload_limit(c.hashes(), parse_int(c.need("limit")).value_or(0));
		return ok_text();
	}
	if (a == "setShareLimits") {
		for (const char *k : { "hashes", "ratioLimit", "seedingTimeLimit", "inactiveSeedingTimeLimit", "shareLimitAction",
				 "shareLimitsMode" })
			if (!c.has(k))
				fail(400, "Missing required parameters: shareLimitAction, shareLimitsMode");
		s.set_share_limits(c.hashes(), parse_double(c.need("ratioLimit")).value_or(kUseGlobalRatio),
			static_cast<int>(parse_int(c.need("seedingTimeLimit")).value_or(kUseGlobalTime)),
			static_cast<int>(parse_int(c.p("inactiveSeedingTimeLimit")).value_or(kUseGlobalTime)));
		return ok_text();
	}
	if (a == "setLocation") {
		std::string err;
		const std::string loc = trim(c.need("location"));
		if (loc.empty())
			fail(400, "Save path cannot be empty");
		if (!s.set_location(c.hashes(), loc, &err))
			fail(409, err);
		return ok_text();
	}
	if (a == "setSavePath") {
		s.set_save_path(c.hashes("id"), c.need("path"));
		return ok_text();
	}
	if (a == "setDownloadPath") {
		s.set_download_path(c.hashes("id"), c.need("path"));
		return ok_text();
	}
	if (a == "rename") {
		const TorrentInfo t = require_torrent();
		const std::string name = trim(c.need("name"));
		if (name.empty())
			fail(409, "Incorrect torrent name");
		s.rename(t.id, name);
		return ok_text();
	}
	if (a == "renameFile" || a == "renameFolder") {
		const TorrentInfo t = require_torrent();
		std::string err;
		if (!s.rename_file(t.id, c.need("oldPath"), c.need("newPath"), &err))
			fail(409, err);
		return ok_text();
	}
	if (a == "setCategory") {
		if (!s.set_category(c.hashes(), c.need("category")))
			fail(409, "Incorrect category name");
		return ok_text();
	}
	if (a == "categories") {
		json out = json::object();
		for (const auto &[name, o] : s.categories())
			out[name] = category_json(name, o);
		return ok_json(out);
	}
	if (a == "createCategory" || a == "editCategory") {
		const std::string name = trim(c.need("category"));
		CategoryOptions o;
		o.save_path = c.p("savePath");
		if (c.has("downloadPathEnabled")) {
			o.download_path_enabled = parse_bool(c.p("downloadPathEnabled")).value_or(false);
			o.download_path = c.p("downloadPath");
		}
		std::string err;
		const bool okay = a == "createCategory" ? s.create_category(name, o, &err) : s.edit_category(name, o, &err);
		if (!okay)
			fail(409, a == "createCategory" ? "Unable to create category" : "Unable to edit category");
		return ok_text();
	}
	if (a == "removeCategories") {
		s.remove_categories(split_lines(c.need("categories")));
		return ok_text();
	}
	if (a == "tags") {
		const auto tags = s.tags();
		return ok_json(std::vector<std::string>(tags.begin(), tags.end()));
	}
	if (a == "addTags" || a == "removeTags" || a == "setTags") {
		std::set<std::string> tags;
		for (auto &t : split(c.p("tags"), ','))
			if (!trim(t).empty())
				tags.insert(trim(t));
		if (a == "addTags")
			s.add_tags(c.hashes(), tags);
		else if (a == "removeTags")
			s.remove_tags(c.hashes(), tags);
		else {
			s.set_tags(c.hashes(), tags);
			return no_content();
		}
		return ok_text();
	}
	if (a == "createTags" || a == "deleteTags") {
		std::set<std::string> tags;
		for (auto &t : split(c.need("tags"), ','))
			if (!trim(t).empty())
				tags.insert(trim(t));
		if (a == "createTags")
			s.create_tags(tags);
		else
			s.delete_tags(tags);
		return ok_text();
	}
	if (a == "setAutoManagement") {
		s.set_auto_tmm(c.hashes(), parse_bool(c.p("enable")).value_or(false));
		return ok_text();
	}
	if (a == "toggleSequentialDownload") {
		s.toggle_sequential(c.hashes());
		return ok_text();
	}
	if (a == "toggleFirstLastPiecePrio") {
		s.toggle_first_last_piece(c.hashes());
		return ok_text();
	}
	if (a == "setForceStart") {
		s.force_start(c.hashes(), parse_bool(c.p("value")).value_or(false));
		return ok_text();
	}
	if (a == "setSuperSeeding") {
		s.set_super_seeding(c.hashes(), parse_bool(c.p("value")).value_or(false));
		return ok_text();
	}
	if (a == "export") {
		const TorrentInfo t = require_torrent();
		const auto bytes = s.export_torrent(t.id);
		if (bytes.empty())
			fail(409, "Unable to export torrent file");
		Response r;
		r.body.assign(bytes.begin(), bytes.end());
		r.set("Content-Type", "application/x-bittorrent");
		r.set("Content-Disposition", "attachment; filename=\"" + t.id + ".torrent\"");
		return r;
	}
	if (a == "parseMetadata") {
		if (c.uploads.empty())
			fail(400, "Must specify torrent file(s)");
		json arr = json::array();
		for (const auto &up : c.uploads) {
			lt::error_code ec;
			lt::torrent_info ti(lt::span<const char>(up.data.data(), static_cast<long>(up.data.size())), ec, lt::from_span);
			if (ec)
				fail(415, "'" + up.filename + "' is not a valid torrent file.");
			json files = json::array();
			for (lt::file_index_t i : ti.files().file_range())
				if (!ti.files().pad_file_at(i))
					files.push_back({ { "name", ti.files().file_path(i) }, { "size", ti.files().file_size(i) } });
			json trackers = json::array();
			for (const auto &tr : ti.trackers())
				trackers.push_back({ { "url", tr.url }, { "tier", tr.tier } });
			arr.push_back({ { "infohash_v1", ti.info_hashes().has_v1() ? lt::aux::to_hex(ti.info_hashes().v1) : "" },
				{ "infohash_v2", ti.info_hashes().has_v2() ? lt::aux::to_hex(ti.info_hashes().v2) : "" },
				{ "hash", to_hex_id(ti.info_hashes()) },
				{ "info", { { "files", files }, { "length", ti.total_size() }, { "name", ti.name() },
							  { "piece_length", ti.piece_length() }, { "pieces_num", ti.num_pieces() },
							  { "private", ti.priv() } } },
				{ "trackers", trackers }, { "url_seeds", json::array() } });
		}
		return ok_json(arr);
	}
	if (a == "fetchMetadata") {
		// Metadata for a magnet link would need a session torrent of its own; answer "pending" as upstream does while
		// it fetches, and let the WebUI's add dialog fall back to adding without a file list.
		const std::string source = trim(c.need("source"));
		lt::error_code ec;
		const auto atp = lt::parse_magnet_uri(source, ec);
		if (ec)
			fail(400, "Unable to parse '" + source + "'");
		Response r = Response::json(json{ { "infohash_v1", atp.info_hashes.has_v1() ? lt::aux::to_hex(atp.info_hashes.v1) : "" },
			{ "infohash_v2", atp.info_hashes.has_v2() ? lt::aux::to_hex(atp.info_hashes.v2) : "" },
			{ "hash", to_hex_id(atp.info_hashes) } }.dump());
		r.status = 202;
		return r;
	}
	if (a == "saveMetadata")
		fail(409, "Metadata is not yet available");
	return error_response(404, "Not Found");
}

// ---------------------------------------------------------------------------------------------------------------
// rss

Response WebUI::rss(ApiCall &c)
{
	rss::Manager &m = *svc_.rss;
	const std::string &a = c.action;
	std::string err;
	auto check = [&](bool okay) {
		if (!okay)
			fail(409, err);
		return ok_text();
	};
	if (a == "addFolder")
		return check(m.add_folder(c.need("path"), &err));
	if (a == "addFeed")
		return check(m.add_feed(c.need("url"), c.p("path"), parse_int(c.p("refreshInterval")).value_or(0), &err));
	if (a == "setFeedURL")
		return check(m.set_feed_url(c.need("path"), c.need("url"), &err));
	if (a == "setFeedRefreshInterval") {
		check(m.set_feed_refresh_interval(c.need("path"), parse_int(c.need("refreshInterval")).value_or(0), &err));
		return no_content();
	}
	if (a == "removeItem")
		return check(m.remove_item(c.need("path"), &err));
	if (a == "moveItem")
		return check(m.move_item(c.need("itemPath"), c.need("destPath"), &err));
	if (a == "items")
		return ok_json(m.items(parse_bool(c.p("withData")).value_or(false)));
	if (a == "markAsRead")
		return check(m.mark_as_read(c.need("itemPath"), c.p("articleId"), &err));
	if (a == "refreshItem")
		return check(m.refresh_item(c.need("itemPath"), &err));
	if (a == "setRule") {
		m.set_rule(c.need("ruleName"), rss::Rule::from_json(json::parse(c.need("ruleDef"))));
		return ok_text();
	}
	if (a == "renameRule")
		return check(m.rename_rule(c.need("ruleName"), c.need("newRuleName"), &err));
	if (a == "removeRule") {
		m.remove_rule(c.need("ruleName"));
		return ok_text();
	}
	if (a == "cloneRule") {
		const auto rules = m.rules();
		auto it = rules.find(c.need("ruleName"));
		if (it == rules.end())
			fail(409, "Rule doesn't exist");
		m.set_rule(c.need("newRuleName"), it->second);
		return ok_text();
	}
	if (a == "rules" || a == "exportRules") {
		json out = json::object();
		for (const auto &[name, r] : m.rules())
			out[name] = r.to_json();
		return ok_json(out);
	}
	if (a == "importRules") {
		const json j = json::parse(c.need("json"));
		for (auto it = j.begin(); it != j.end(); ++it)
			m.set_rule(it.key(), rss::Rule::from_json(it.value()));
		return no_content();
	}
	if (a == "matchingArticles")
		return ok_json(m.matching_articles(c.need("ruleName")));
	return error_response(404, "Not Found");
}

// ---------------------------------------------------------------------------------------------------------------
// search: an install with no plugins (they're Python scripts upstream)

Response WebUI::search(ApiCall &c)
{
	if (c.action == "plugins")
		return ok_json(json::array());
	if (c.action == "start")
		fail(409, "Search isn't available on this platform: no search plugins can be installed.");
	if (c.action == "status")
		return ok_json(json::array());
	if (c.action == "results")
		fail(404, "Not Found");
	if (c.action == "installPlugin" || c.action == "updatePlugins" || c.action == "enablePlugin" ||
		c.action == "uninstallPlugin")
		fail(409, "Search plugins need Python, which this platform doesn't have.");
	if (c.action == "stop" || c.action == "delete")
		fail(404, "Not Found");
	return error_response(404, "Not Found");
}

// ---------------------------------------------------------------------------------------------------------------
// torrentcreator

Response WebUI::creator(ApiCall &c)
{
	TorrentCreator &tc = *svc_.creator;
	auto task_json = [](const CreatorTask &t) {
		json trackers = json::array();
		for (const auto &tier : t.params.trackers)
			for (const auto &u : tier)
				trackers.push_back(u);
		json j = { { "taskID", t.id }, { "sourcePath", t.params.source_path }, { "pieceSize", t.params.piece_size },
			{ "private", t.params.is_private }, { "timeAdded", t.time_added }, { "format", t.params.format },
			{ "status", t.status }, { "comment", t.params.comment }, { "source", t.params.source },
			{ "trackers", trackers }, { "urlSeeds", t.params.url_seeds } };
		if (!t.params.torrent_file_path.empty())
			j["torrentFilePath"] = t.params.torrent_file_path;
		if (t.time_started)
			j["timeStarted"] = t.time_started;
		if (t.status == "Running")
			j["progress"] = t.progress;
		if (t.time_finished)
			j["timeFinished"] = t.time_finished;
		if (t.status == "Failed")
			j["errorMessage"] = t.error;
		return j;
	};
	if (c.action == "addTask") {
		CreatorParams p;
		p.source_path = c.need("sourcePath");
		p.torrent_file_path = c.p("torrentFilePath");
		p.is_private = parse_bool(c.p("private")).value_or(false);
		p.ignore_dotfiles = parse_bool(c.p("ignoreDotfiles")).value_or(true);
		if (c.has("format") && !c.p("format").empty())
			p.format = lower(c.p("format"));
		p.piece_size = static_cast<int>(parse_int(c.p("pieceSize")).value_or(0));
		p.comment = c.p("comment");
		p.source = c.p("source");
		// trackers: one URL a line, a blank line between tiers.
		std::vector<std::string> tier;
		std::stringstream ss(c.p("trackers"));
		std::string line;
		while (std::getline(ss, line)) {
			line = trim(line);
			if (line.empty()) {
				if (!tier.empty())
					p.trackers.push_back(tier), tier.clear();
			} else {
				tier.push_back(line);
			}
		}
		if (!tier.empty())
			p.trackers.push_back(tier);
		p.url_seeds = split_lines(c.p("urlSeeds"));
		p.start_seeding = parse_bool(c.p("startSeeding")).value_or(p.torrent_file_path.empty());
		const auto id = tc.add(p);
		if (!id)
			fail(409, "Too many active tasks");
		return ok_json({ { "taskID", *id } });
	}
	if (c.action == "status") {
		json arr = json::array();
		if (c.has("taskID")) {
			auto t = tc.task(c.p("taskID"));
			if (!t)
				fail(404, "Not Found");
			arr.push_back(task_json(*t));
		} else {
			for (const auto &t : tc.tasks())
				arr.push_back(task_json(t));
		}
		return ok_json(arr);
	}
	if (c.action == "torrentFile") {
		const auto bytes = tc.file(c.need("taskID"));
		if (!bytes)
			fail(409, "Torrent creation is still unfinished.");
		Response r;
		r.body.assign(bytes->begin(), bytes->end());
		r.set("Content-Type", "application/x-bittorrent");
		return r;
	}
	if (c.action == "deleteTask") {
		if (!tc.remove(c.need("taskID")))
			fail(404, "Not Found");
		return ok_text();
	}
	return error_response(404, "Not Found");
}

// ---------------------------------------------------------------------------------------------------------------
// clientdata: the WebUI's own settings, kept as a JSON object (qBittorrent 5.1+)

Response WebUI::clientdata(ApiCall &c)
{
	const std::string path = svc_.data_dir + "/clientdata.json";
	json store = json::object();
	{
		std::ifstream in(path);
		if (in)
			try {
				store = json::parse(in);
			} catch (...) {
			}
	}
	if (c.action == "load") {
		if (!c.has("keys"))
			return ok_json(store);
		json out = json::object();
		for (const auto &k : json::parse(c.p("keys")))
			if (k.is_string() && store.contains(k.get<std::string>()))
				out[k.get<std::string>()] = store[k.get<std::string>()];
		return ok_json(out);
	}
	if (c.action == "store") {
		const json changes = json::parse(c.need("data"));
		for (auto it = changes.begin(); it != changes.end(); ++it) {
			if (it.value().is_null())
				store.erase(it.key());
			else
				store[it.key()] = it.value();
		}
		std::ofstream out(path, std::ios::trunc);
		out << store.dump();
		return no_content();
	}
	return error_response(404, "Not Found");
}

} // namespace xqb::webui
