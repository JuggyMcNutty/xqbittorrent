// qBittorrent's RSS reader and auto-downloader (rss.hpp). Upstream: src/base/rss/rss_parser.cpp (formats),
// rss_autodownloadrule.cpp (matching), rss_session.cpp and rss_feed.cpp (storage and refresh).
#include "core/rss.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>
#include <regex>
#include <sstream>

#include <pugixml.hpp>

#include "core/fs_rules.hpp"
#include "core/preferences.hpp"
#include "core/session.hpp"
#include "net/http_client.hpp"
#include "platform/platform.hpp"

namespace xqb::rss {

using json = nlohmann::json;
namespace stdfs = std::filesystem;

// ---------------------------------------------------------------------------------------------------------------
// Dates

namespace {

int month_index(std::string m)
{
	static const char *names[] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
	for (auto &c : m)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	for (int i = 0; i < 12; i++)
		if (m.starts_with(names[i]))
			return i;
	return -1;
}

int64_t timegm_utc(int y, int mon, int d, int h, int mi, int s)
{
	// Days from civil (Howard Hinnant's), so it doesn't depend on the C library's timegm.
	y -= mon <= 2;
	const int64_t era = (y >= 0 ? y : y - 399) / 400;
	const int64_t yoe = y - era * 400;
	const int64_t doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	const int64_t days = era * 146097 + doe - 719468;
	return days * 86400 + h * 3600 + mi * 60 + s;
}

int zone_offset_s(const std::string &z)
{
	if (z.empty() || z == "Z" || z == "GMT" || z == "UT" || z == "UTC")
		return 0;
	static const std::map<std::string, int> named = { { "EST", -5 }, { "EDT", -4 }, { "CST", -6 }, { "CDT", -5 },
		{ "MST", -7 }, { "MDT", -6 }, { "PST", -8 }, { "PDT", -7 } };
	if (auto it = named.find(z); it != named.end())
		return it->second * 3600;
	if ((z[0] == '+' || z[0] == '-') && z.size() >= 5) {
		std::string digits;
		for (char c : z.substr(1))
			if (std::isdigit(static_cast<unsigned char>(c)))
				digits += c;
		if (digits.size() >= 4) {
			const int h = std::stoi(digits.substr(0, 2)), m = std::stoi(digits.substr(2, 2));
			return (z[0] == '-' ? -1 : 1) * (h * 3600 + m * 60);
		}
	}
	return 0;
}

} // namespace

int64_t parse_date(const std::string &text)
{
	if (text.empty())
		return 0;
	// ISO 8601: 2024-05-01T12:34:56Z / +02:00, or a plain date.
	{
		static const std::regex iso(R"(^\s*(\d{4})-(\d{2})-(\d{2})(?:[T ](\d{2}):(\d{2})(?::(\d{2}))?(?:\.\d+)?)?\s*(Z|[+-]\d{2}:?\d{2})?)");
		std::smatch m;
		if (std::regex_search(text, m, iso)) {
			const int64_t t = timegm_utc(std::stoi(m[1]), std::stoi(m[2]), std::stoi(m[3]),
				m[4].matched ? std::stoi(m[4]) : 0, m[5].matched ? std::stoi(m[5]) : 0,
				m[6].matched ? std::stoi(m[6]) : 0);
			return t - zone_offset_s(m[7].matched ? m[7].str() : "");
		}
	}
	// RFC 2822: [Wed, ]02 Oct 2002 13:00[:00] GMT
	{
		static const std::regex rfc(R"((\d{1,2})\s+([A-Za-z]{3})[A-Za-z]*\s+(\d{2,4})\s+(\d{1,2}):(\d{2})(?::(\d{2}))?\s*([A-Za-z]+|[+-]\d{4})?)");
		std::smatch m;
		if (std::regex_search(text, m, rfc)) {
			int y = std::stoi(m[3]);
			if (y < 100)
				y += y < 50 ? 2000 : 1900;
			const int mon = month_index(m[2]);
			if (mon < 0)
				return 0;
			const int64_t t = timegm_utc(y, mon + 1, std::stoi(m[1]), std::stoi(m[4]), std::stoi(m[5]),
				m[6].matched ? std::stoi(m[6]) : 0);
			return t - zone_offset_s(m[7].matched ? m[7].str() : "");
		}
	}
	return 0;
}

std::string format_rfc2822(int64_t unix_s)
{
	const std::time_t t = static_cast<std::time_t>(unix_s);
	std::tm tm{};
	gmtime_r(&t, &tm);
	char buf[64];
	std::strftime(buf, sizeof buf, "%a, %d %b %Y %H:%M:%S +0000", &tm);
	return buf;
}

// ---------------------------------------------------------------------------------------------------------------
// Articles and parsing

json Article::to_json() const
{
	json j = { { "id", id }, { "date", format_rfc2822(date) }, { "title", title }, { "isRead", is_read } };
	if (!author.empty())
		j["author"] = author;
	if (!description.empty())
		j["description"] = description;
	if (!torrent_url.empty())
		j["torrentURL"] = torrent_url;
	if (!link.empty())
		j["link"] = link;
	return j;
}

Article Article::from_json(const json &j)
{
	Article a;
	a.id = j.value("id", "");
	a.title = j.value("title", "");
	a.author = j.value("author", "");
	a.description = j.value("description", "");
	a.torrent_url = j.value("torrentURL", "");
	a.link = j.value("link", "");
	a.is_read = j.value("isRead", false);
	if (j.contains("date")) {
		if (j["date"].is_number())
			a.date = j["date"].get<int64_t>();
		else if (j["date"].is_string())
			a.date = parse_date(j["date"].get<std::string>());
	}
	return a;
}

namespace {

std::string child_text(const pugi::xml_node &n, const char *name)
{
	for (auto c : n.children())
		if (std::string_view(c.name()) == name || std::string_view(c.name()).ends_with(std::string(":") + name))
			return c.text().get();
	return "";
}

void finish_article(Article &a)
{
	// qBittorrent: the GUID is the id; failing that, the torrent URL, the link, the title.
	if (a.id.empty())
		a.id = !a.torrent_url.empty() ? a.torrent_url : !a.link.empty() ? a.link : a.title;
	if (a.torrent_url.empty() && (a.link.starts_with("magnet:") || a.link.ends_with(".torrent")))
		a.torrent_url = a.link;
	if (a.date == 0)
		a.date = std::time(nullptr);
}

} // namespace

ParseResult parse_feed(const std::string &xml)
{
	ParseResult r;
	pugi::xml_document doc;
	const auto res = doc.load_buffer(xml.data(), xml.size(), pugi::parse_default | pugi::parse_ws_pcdata_single);
	if (!res) {
		r.error = std::string("XML: ") + res.description();
		return r;
	}
	const auto root = doc.document_element();
	const std::string_view root_name = root.name();
	if (root_name == "rss" || root_name.ends_with("RDF")) {
		// RSS 2.0 (rss/channel/item) and RSS 1.0 (rdf:RDF/channel + item siblings).
		const auto channel = root.child("channel");
		r.title = child_text(channel, "title");
		r.last_build_date = child_text(channel, "lastBuildDate");
		std::vector<pugi::xml_node> items;
		for (auto n : channel.children("item"))
			items.push_back(n);
		for (auto n : root.children("item"))
			items.push_back(n);
		for (auto item : items) {
			Article a;
			a.title = child_text(item, "title");
			a.description = child_text(item, "description");
			a.link = child_text(item, "link");
			a.id = child_text(item, "guid");
			a.author = child_text(item, "author");
			if (a.author.empty())
				a.author = child_text(item, "creator");
			std::string date = child_text(item, "pubDate");
			if (date.empty())
				date = child_text(item, "date");
			a.date = parse_date(date);
			if (auto enc = item.child("enclosure"); enc && std::string_view(enc.attribute("type").value()) == "application/x-bittorrent")
				a.torrent_url = enc.attribute("url").value();
			if (a.torrent_url.empty())
				if (auto enc = item.child("enclosure"))
					a.torrent_url = enc.attribute("url").value();
			// torrent:magnetURI (common on public trackers' feeds)
			if (const std::string magnet = child_text(item, "magnetURI"); !magnet.empty() && a.torrent_url.empty())
				a.torrent_url = magnet;
			finish_article(a);
			r.articles.push_back(std::move(a));
		}
	} else if (root_name == "feed") {
		r.title = child_text(root, "title");
		r.last_build_date = child_text(root, "updated");
		for (auto entry : root.children("entry")) {
			Article a;
			a.title = child_text(entry, "title");
			a.id = child_text(entry, "id");
			a.description = child_text(entry, "summary");
			if (a.description.empty())
				a.description = child_text(entry, "content");
			a.author = child_text(entry.child("author"), "name");
			std::string date = child_text(entry, "updated");
			if (date.empty())
				date = child_text(entry, "published");
			a.date = parse_date(date);
			for (auto link : entry.children("link")) {
				const std::string rel = link.attribute("rel").value();
				const std::string href = link.attribute("href").value();
				if (rel == "enclosure" || std::string_view(link.attribute("type").value()) == "application/x-bittorrent")
					a.torrent_url = href;
				else if (rel.empty() || rel == "alternate")
					a.link = href;
			}
			finish_article(a);
			r.articles.push_back(std::move(a));
		}
	} else {
		r.error = "not an RSS or Atom feed";
	}
	return r;
}

// ---------------------------------------------------------------------------------------------------------------
// Rules

json Rule::to_json() const
{
	// AddTorrentParams as qBittorrent serializes it, with this rule's settings over the defaults.
	json params = { { "category", "" }, { "download_limit", -1 }, { "download_path", "" },
		{ "inactive_seeding_time_limit", -2 }, { "operating_mode", "AutoManaged" }, { "ratio_limit", -2 },
		{ "save_path", "" }, { "seed_mode", false }, { "seeding_time_limit", -2 }, { "share_limit_action", "Default" },
		{ "share_limits_mode", "Default" }, { "ssl_certificate", "" }, { "ssl_dh_params", "" }, { "ssl_private_key", "" },
		{ "tags", json::array() }, { "upload_limit", -1 } };
	for (auto it = torrent_params.begin(); it != torrent_params.end(); ++it)
		params[it.key()] = it.value();
	return json{ { "enabled", enabled }, { "priority", priority }, { "useRegex", use_regex },
		{ "mustContain", must_contain }, { "mustNotContain", must_not_contain }, { "episodeFilter", episode_filter },
		{ "affectedFeeds", affected_feeds }, { "lastMatch", last_match ? format_rfc2822(last_match) : "" },
		{ "ignoreDays", ignore_days }, { "smartFilter", smart_filter }, { "previouslyMatchedEpisodes", previously_matched },
		// The deprecated top-level copies qBittorrent still writes, for older clients.
		{ "addPaused", torrent_params.contains("stopped") ? torrent_params["stopped"] : json() },
		{ "savePath", torrent_params.value("save_path", "") },
		{ "assignedCategory", torrent_params.value("category", "") },
		{ "torrentContentLayout", torrent_params.contains("content_layout") ? torrent_params["content_layout"] : json() },
		{ "torrentParams", params } };
}

Rule Rule::from_json(const json &j)
{
	Rule r;
	r.enabled = j.value("enabled", true);
	r.priority = j.value("priority", 0);
	r.use_regex = j.value("useRegex", false);
	r.must_contain = j.value("mustContain", "");
	r.must_not_contain = j.value("mustNotContain", "");
	r.episode_filter = j.value("episodeFilter", "");
	if (j.contains("affectedFeeds") && j["affectedFeeds"].is_array())
		for (const auto &f : j["affectedFeeds"])
			if (f.is_string())
				r.affected_feeds.push_back(f.get<std::string>());
	if (j.contains("lastMatch") && j["lastMatch"].is_string())
		r.last_match = parse_date(j["lastMatch"].get<std::string>());
	r.ignore_days = j.value("ignoreDays", 0);
	r.smart_filter = j.value("smartFilter", false);
	if (j.contains("previouslyMatchedEpisodes") && j["previouslyMatchedEpisodes"].is_array())
		for (const auto &e : j["previouslyMatchedEpisodes"])
			if (e.is_string())
				r.previously_matched.push_back(e.get<std::string>());
	if (j.contains("torrentParams") && j["torrentParams"].is_object())
		r.torrent_params = j["torrentParams"];
	// Older rules keep these at the top level.
	if (!r.torrent_params.contains("save_path") && j.contains("savePath") && j["savePath"].is_string() &&
		!j["savePath"].get<std::string>().empty())
		r.torrent_params["save_path"] = j["savePath"];
	if (!r.torrent_params.contains("category") && j.contains("assignedCategory") && j["assignedCategory"].is_string() &&
		!j["assignedCategory"].get<std::string>().empty())
		r.torrent_params["category"] = j["assignedCategory"];
	if (!r.torrent_params.contains("stopped") && j.contains("addPaused") && j["addPaused"].is_boolean())
		r.torrent_params["stopped"] = j["addPaused"];
	return r;
}

std::string wildcard_to_regex(const std::string &wildcard)
{
	std::string out;
	for (size_t i = 0; i < wildcard.size(); i++) {
		const char c = wildcard[i];
		switch (c) {
		case '*': out += ".*"; break;
		case '?': out += "."; break;
		case '[': {
			const size_t close = wildcard.find(']', i + 1);
			if (close == std::string::npos) {
				out += "\\[";
				break;
			}
			std::string cls = wildcard.substr(i + 1, close - i - 1);
			if (!cls.empty() && cls[0] == '!')
				cls[0] = '^';
			out += "[" + cls + "]";
			i = close;
			break;
		}
		default:
			if (std::strchr("\\^$.|+(){}", c))
				out += '\\';
			out += c;
		}
	}
	return out;
}

namespace {

std::regex make_regex(const std::string &pattern)
{
	return std::regex(pattern, std::regex::ECMAScript | std::regex::icase);
}

bool regex_finds(const std::string &pattern, const std::string &text)
{
	try {
		return std::regex_search(text, make_regex(pattern));
	} catch (const std::regex_error &) {
		return false;
	}
}

std::vector<std::string> split(const std::string &s, char sep)
{
	std::vector<std::string> out;
	std::string cur;
	for (char c : s) {
		if (c == sep) {
			out.push_back(cur);
			cur.clear();
		} else {
			cur += c;
		}
	}
	out.push_back(cur);
	return out;
}

bool matches_expression(const Rule &rule, const std::string &title, const std::string &expression)
{
	if (expression.empty())
		return true;
	if (rule.use_regex)
		return regex_finds(expression, title);
	// Every whitespace-separated wildcard must be found (order doesn't matter).
	std::istringstream ss(expression);
	std::string token;
	while (ss >> token)
		if (!regex_finds(wildcard_to_regex(token), title))
			return false;
	return true;
}

// The expressions of a must/must-not field: a regex is one expression; wildcards split on '|'.
std::vector<std::string> expressions(const Rule &rule, const std::string &field)
{
	if (field.empty())
		return {};
	if (rule.use_regex)
		return { field };
	return split(field, '|');
}

bool matches_episode_filter(const std::string &filter, const std::string &title)
{
	if (filter.empty())
		return true;
	std::smatch m;
	static const std::regex shape(R"(^(\d{1,4})x(.*;)$)", std::regex::icase);
	if (!std::regex_match(filter, m, shape))
		return false;
	const std::string season = m[1];
	const int season_ours = std::stoi(season);
	for (std::string episode : split(m[2], ';')) {
		if (episode.empty())
			continue;
		while (episode.size() > 1 && episode[0] == '0')
			episode.erase(0, 1);
		if (episode.find('-') != std::string::npos) {
			static const std::regex p1(R"(\bs0?(\d{1,4})[ -_\.]?e(0?\d{1,4})(?:\D|\b))", std::regex::icase);
			static const std::regex p2(R"(\b(\d{1,4})x(0?\d{1,4})(?:\D|\b))", std::regex::icase);
			std::smatch em;
			if (!std::regex_search(title, em, p1) && !std::regex_search(title, em, p2))
				continue;
			const int season_theirs = std::stoi(em[1]);
			const int episode_theirs = std::stoi(em[2]);
			if (episode.back() == '-') {
				const int from = std::stoi(episode.substr(0, episode.size() - 1));
				if ((season_theirs == season_ours && episode_theirs >= from) || season_theirs > season_ours)
					return true;
			} else {
				const auto range = split(episode, '-');
				if (range.size() != 2 || range[0].empty() || range[1].empty())
					continue;
				const int first = std::stoi(range[0]), last = std::stoi(range[1]);
				if (first > last)
					continue;
				if (season_theirs == season_ours && first <= episode_theirs && episode_theirs <= last)
					return true;
			}
		} else {
			const std::string exp =
				std::format(R"(\b(?:s0?{0}[ -_\.]?e0?{1}|{0}x0?{1})(?:\D|\b))", season, episode);
			if (regex_finds(exp, title))
				return true;
		}
	}
	return false;
}

// The episode key qBittorrent's smart filter records: the regex's captures, numbers without leading zeros, joined
// with 'x'.
std::string episode_key(const std::string &smart_regex, const std::string &title)
{
	// The preference holds one regex a line; upstream joins them with '|'.
	std::string joined;
	for (const auto &line : split(smart_regex, '\n')) {
		std::string l = line;
		if (!l.empty() && l.back() == '\r')
			l.pop_back();
		if (l.empty())
			continue;
		if (!joined.empty())
			joined += "|";
		joined += "(?:" + l + ")";
	}
	if (joined.empty())
		return "";
	std::smatch m;
	try {
		if (!std::regex_search(title, m, make_regex(joined)))
			return "";
	} catch (const std::regex_error &) {
		return "";
	}
	std::vector<std::string> parts;
	for (size_t i = 1; i < m.size(); i++) {
		if (!m[i].matched || m[i].length() == 0)
			continue;
		std::string cap = m[i];
		const bool numeric = std::all_of(cap.begin(), cap.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
		if (numeric)
			cap = std::to_string(std::stoll(cap));
		parts.push_back(cap);
	}
	std::string out;
	for (size_t i = 0; i < parts.size(); i++)
		out += (i ? "x" : "") + parts[i];
	return out;
}

bool contains_icase(const std::string &hay, const std::string &needle)
{
	return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [](char a, char b) {
		return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
	}) != hay.end();
}

} // namespace

bool rule_matches(const Rule &rule, const Article &article, const std::string &smart_episode_regex,
	bool download_repacks, std::vector<std::string> *episodes)
{
	if (rule.ignore_days > 0 && rule.last_match > 0 && article.date < rule.last_match + rule.ignore_days * 86400)
		return false;
	const std::string &title = article.title;
	const auto must = expressions(rule, rule.must_contain);
	if (!must.empty() && std::none_of(must.begin(), must.end(), [&](const auto &e) { return matches_expression(rule, title, e); }))
		return false;
	const auto must_not = expressions(rule, rule.must_not_contain);
	if (std::any_of(must_not.begin(), must_not.end(), [&](const auto &e) { return matches_expression(rule, title, e); }))
		return false;
	if (!matches_episode_filter(rule.episode_filter, title))
		return false;
	if (rule.smart_filter) {
		const std::string ep = episode_key(smart_episode_regex, title);
		if (ep.empty())
			return false;
		const auto seen = [&](const std::string &k) {
			return std::find(rule.previously_matched.begin(), rule.previously_matched.end(), k) !=
				rule.previously_matched.end();
		};
		if (seen(ep)) {
			if (!download_repacks)
				return false;
			const bool repack = contains_icase(title, "REPACK"), proper = contains_icase(title, "PROPER");
			if (!repack && !proper)
				return false;
			const std::string full = ep + (repack ? "-REPACK" : "") + (proper ? "-PROPER" : "");
			if (seen(full))
				return false;
			if (episodes) {
				episodes->push_back(full);
				if (repack && proper) {
					episodes->push_back(ep + "-REPACK");
					episodes->push_back(ep + "-PROPER");
				}
			}
			return true;
		}
		if (episodes)
			episodes->push_back(ep);
	}
	return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Manager: the feed tree, refreshing, processing

namespace {

std::string new_uid()
{
	std::random_device rd;
	std::mt19937_64 rng((static_cast<uint64_t>(rd()) << 32) ^ rd() ^ static_cast<uint64_t>(std::time(nullptr)));
	const uint64_t a = rng(), b = rng();
	return std::format("{{{:08x}-{:04x}-4{:03x}-{:04x}-{:012x}}}", a >> 32, (a >> 16) & 0xFFFF, a & 0xFFF,
		((b >> 48) & 0x3FFF) | 0x8000, b & 0xFFFFFFFFFFFFULL);
}

std::string read_file(const std::string &p)
{
	std::ifstream in(p, std::ios::binary);
	std::stringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

bool write_file(const std::string &path, const std::string &data)
{
	const std::string tmp = path + ".tmp";
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out)
			return false;
		out << data;
		if (!out.flush())
			return false;
	}
	std::error_code ec;
	stdfs::rename(tmp, path, ec);
	if (ec) {
		stdfs::remove(path, ec);
		stdfs::rename(tmp, path, ec);
	}
	return !ec;
}

// A feed's articles file: "<uid>.json", as qBittorrent names it, unless the volume can't hold "<uid>.json.tmp"
// ("{8-4-4-4-12}" is 38 bytes, so 47 with both suffixes; FATX holds 42). Then the uid's 32 hex digits alone.
std::string articles_name(const std::string &dir, const std::string &uid)
{
	constexpr size_t kSuffixes = std::string_view(".json.tmp").size();
	if (uid.size() + kSuffixes <= xqb::fs::rules_for(dir).max_name_bytes)
		return uid + ".json";
	std::string hex;
	for (char c : uid)
		if (std::isxdigit(static_cast<unsigned char>(c)))
			hex.push_back(c);
	return hex + ".json";
}

bool is_feed(const json &item) { return item.is_object() && item.contains("uid") && item["uid"].is_string(); }

} // namespace

Manager::Manager(std::string data_dir, Preferences &prefs, Session &session)
	: dir_(std::move(data_dir) + "/rss"), prefs_(prefs), session_(session)
{
}

Manager::~Manager() { stop(); }

void Manager::start()
{
	std::error_code ec;
	stdfs::create_directories(dir_ + "/articles", ec);
	load();
	thread_ = std::thread([this] { run(); });
}

void Manager::stop()
{
	if (stopping_.exchange(true))
		return;
	cv_.notify_all();
	if (thread_.joinable())
		thread_.join();
}

void Manager::load()
{
	std::lock_guard lock(mu_);
	try {
		const std::string text = read_file(dir_ + "/feeds.json");
		if (!text.empty())
			tree_ = json::parse(text);
	} catch (const std::exception &e) {
		platform::log(std::string("rss: feeds.json: ") + e.what(), platform::LogType::warning);
	}
	if (!tree_.is_object())
		tree_ = json::object();
	std::vector<std::pair<std::string, const json *>> all;
	collect_feeds(tree_, "", all);
	for (const auto &[path, item] : all) {
		FeedState f;
		f.uid = (*item)["uid"];
		f.url = item->value("url", "");
		f.refresh_interval_s = item->value("refreshInterval", int64_t{ 0 });
		try {
			const std::string text = read_file(dir_ + "/articles/" + articles_name(dir_ + "/articles", f.uid));
			if (!text.empty())
				for (const auto &a : json::parse(text))
					f.articles.push_back(Article::from_json(a));
		} catch (const std::exception &) {
		}
		f.title = path.substr(path.rfind('\\') == std::string::npos ? 0 : path.rfind('\\') + 1);
		feeds_[f.uid] = std::move(f);
	}
	try {
		const std::string text = read_file(dir_ + "/download_rules.json");
		if (!text.empty()) {
			const json j = json::parse(text);
			for (auto it = j.begin(); it != j.end(); ++it)
				rules_[it.key()] = Rule::from_json(it.value());
		}
	} catch (const std::exception &e) {
		platform::log(std::string("rss: download_rules.json: ") + e.what(), platform::LogType::warning);
	}
}

void Manager::save_tree() const { write_file(dir_ + "/feeds.json", tree_.dump(1, '\t')); }

void Manager::save_articles(const FeedState &f) const
{
	json arr = json::array();
	for (const auto &a : f.articles) {
		json j = a.to_json();
		j["date"] = a.date; // stored as a number; the API formats it
		arr.push_back(j);
	}
	write_file(dir_ + "/articles/" + articles_name(dir_ + "/articles", f.uid), arr.dump());
}

void Manager::save_rules() const
{
	json j = json::object();
	for (const auto &[name, r] : rules_)
		j[name] = r.to_json();
	write_file(dir_ + "/download_rules.json", j.dump(1, '\t'));
}

void Manager::collect_feeds(const json &folder, const std::string &prefix,
	std::vector<std::pair<std::string, const json *>> &out) const
{
	for (auto it = folder.begin(); it != folder.end(); ++it) {
		const std::string path = prefix.empty() ? it.key() : prefix + "\\" + it.key();
		if (is_feed(it.value()))
			out.emplace_back(path, &it.value());
		else if (it.value().is_object())
			collect_feeds(it.value(), path, out);
	}
}

json *Manager::find_item(const std::string &path, json **parent, std::string *leaf)
{
	json *cur = &tree_;
	json *par = nullptr;
	std::string name;
	size_t i = 0;
	while (i <= path.size()) {
		const size_t sep = path.find('\\', i);
		name = path.substr(i, sep == std::string::npos ? std::string::npos : sep - i);
		if (!cur->is_object() || is_feed(*cur) || !cur->contains(name)) {
			if (sep == std::string::npos) {
				if (parent)
					*parent = cur->is_object() && !is_feed(*cur) ? cur : nullptr;
				if (leaf)
					*leaf = name;
			}
			return nullptr;
		}
		par = cur;
		cur = &(*cur)[name];
		if (sep == std::string::npos)
			break;
		i = sep + 1;
	}
	if (parent)
		*parent = par;
	if (leaf)
		*leaf = name;
	return cur;
}

const json *Manager::find_item(const std::string &path) const
{
	return const_cast<Manager *>(this)->find_item(path, nullptr, nullptr);
}

bool Manager::add_folder(const std::string &path, std::string *error)
{
	std::lock_guard lock(mu_);
	json *parent = nullptr;
	std::string leaf;
	if (find_item(path, &parent, &leaf)) {
		*error = "RSS item with given path already exists";
		return false;
	}
	if (!parent || leaf.empty()) {
		*error = "Parent folder doesn't exist";
		return false;
	}
	(*parent)[leaf] = json::object();
	save_tree();
	return true;
}

bool Manager::add_feed(const std::string &url, const std::string &path_in, int64_t refresh_s, std::string *error)
{
	std::string path = path_in.empty() ? url : path_in;
	std::string uid;
	{
		std::lock_guard lock(mu_);
		for (const auto &[u, f] : feeds_)
			if (f.url == url) {
				*error = "RSS feed with given URL already exists";
				return false;
			}
		json *parent = nullptr;
		std::string leaf;
		if (find_item(path, &parent, &leaf)) {
			*error = "RSS item with given path already exists";
			return false;
		}
		if (!parent || leaf.empty()) {
			*error = "Parent folder doesn't exist";
			return false;
		}
		uid = new_uid();
		json item = { { "uid", uid }, { "url", url } };
		if (refresh_s > 0)
			item["refreshInterval"] = refresh_s;
		(*parent)[leaf] = item;
		FeedState f;
		f.uid = uid;
		f.url = url;
		f.title = leaf;
		f.refresh_interval_s = refresh_s;
		feeds_[uid] = f;
		save_tree();
		refresh_queue_.push_back(uid);
	}
	cv_.notify_all();
	return true;
}

bool Manager::set_feed_url(const std::string &path, const std::string &url, std::string *error)
{
	std::lock_guard lock(mu_);
	json *item = find_item(path, nullptr, nullptr);
	if (!item || !is_feed(*item)) {
		*error = "Feed doesn't exist";
		return false;
	}
	for (const auto &[u, f] : feeds_)
		if (f.url == url && u != (*item)["uid"].get<std::string>()) {
			*error = "RSS feed with given URL already exists";
			return false;
		}
	(*item)["url"] = url;
	auto &f = feeds_[(*item)["uid"]];
	f.url = url;
	f.articles.clear();
	save_articles(f);
	save_tree();
	refresh_queue_.push_back(f.uid);
	cv_.notify_all();
	return true;
}

bool Manager::set_feed_refresh_interval(const std::string &path, int64_t seconds, std::string *error)
{
	std::lock_guard lock(mu_);
	json *item = find_item(path, nullptr, nullptr);
	if (!item || !is_feed(*item)) {
		*error = "Feed doesn't exist";
		return false;
	}
	if (seconds > 0)
		(*item)["refreshInterval"] = seconds;
	else
		item->erase("refreshInterval");
	feeds_[(*item)["uid"]].refresh_interval_s = seconds;
	save_tree();
	return true;
}

bool Manager::remove_item(const std::string &path, std::string *error)
{
	std::lock_guard lock(mu_);
	json *parent = nullptr;
	std::string leaf;
	json *item = find_item(path, &parent, &leaf);
	if (!item || !parent) {
		*error = "Item doesn't exist";
		return false;
	}
	std::vector<std::pair<std::string, const json *>> gone;
	if (is_feed(*item))
		gone.emplace_back(path, item);
	else
		collect_feeds(*item, path, gone);
	for (const auto &[p, f] : gone) {
		const std::string uid = (*f)["uid"];
		feeds_.erase(uid);
		std::error_code ec;
		stdfs::remove(dir_ + "/articles/" + articles_name(dir_ + "/articles", uid), ec);
	}
	parent->erase(leaf);
	save_tree();
	return true;
}

bool Manager::move_item(const std::string &from, const std::string &to, std::string *error)
{
	std::lock_guard lock(mu_);
	json *src_parent = nullptr;
	std::string src_leaf;
	json *item = find_item(from, &src_parent, &src_leaf);
	if (!item || !src_parent) {
		*error = "Item doesn't exist";
		return false;
	}
	json *dst_parent = nullptr;
	std::string dst_leaf;
	if (find_item(to, &dst_parent, &dst_leaf)) {
		*error = "RSS item with given path already exists";
		return false;
	}
	if (!dst_parent || dst_leaf.empty()) {
		*error = "Parent folder doesn't exist";
		return false;
	}
	json moved = *item;
	src_parent->erase(src_leaf);
	// The destination parent pointer may have moved if it was inside the source; look it up again.
	find_item(to, &dst_parent, &dst_leaf);
	if (!dst_parent) {
		*error = "Can't move a folder into itself";
		(*src_parent)[src_leaf] = moved;
		return false;
	}
	(*dst_parent)[dst_leaf] = moved;
	save_tree();
	return true;
}

json Manager::items(bool with_data) const
{
	std::lock_guard lock(mu_);
	std::function<json(const json &)> walk = [&](const json &folder) {
		json out = json::object();
		for (auto it = folder.begin(); it != folder.end(); ++it) {
			if (is_feed(it.value())) {
				json f = { { "uid", it.value()["uid"] }, { "url", it.value().value("url", "") } };
				if (it.value().contains("refreshInterval"))
					f["refreshInterval"] = it.value()["refreshInterval"];
				if (with_data) {
					auto st = feeds_.find(it.value()["uid"]);
					if (st != feeds_.end()) {
						f["title"] = st->second.title;
						f["lastBuildDate"] = st->second.last_build_date;
						f["isLoading"] = st->second.loading;
						f["hasError"] = st->second.has_error;
						json arts = json::array();
						for (const auto &a : st->second.articles)
							arts.push_back(a.to_json());
						f["articles"] = arts;
					}
				}
				out[it.key()] = f;
			} else if (it.value().is_object()) {
				out[it.key()] = walk(it.value());
			}
		}
		return out;
	};
	return walk(tree_);
}

bool Manager::mark_as_read(const std::string &path, const std::string &article_id, std::string *error)
{
	std::lock_guard lock(mu_);
	const json *item = find_item(path);
	if (!item) {
		*error = "Item doesn't exist";
		return false;
	}
	std::vector<std::pair<std::string, const json *>> targets;
	if (is_feed(*item))
		targets.emplace_back(path, item);
	else
		collect_feeds(*item, path, targets);
	for (const auto &[p, f] : targets) {
		auto it = feeds_.find((*f)["uid"]);
		if (it == feeds_.end())
			continue;
		for (auto &a : it->second.articles)
			if (article_id.empty() || a.id == article_id)
				a.is_read = true;
		save_articles(it->second);
	}
	return true;
}

bool Manager::refresh_item(const std::string &path, std::string *error)
{
	std::lock_guard lock(mu_);
	const json *item = find_item(path);
	if (!item) {
		*error = "Item doesn't exist";
		return false;
	}
	std::vector<std::pair<std::string, const json *>> targets;
	if (is_feed(*item))
		targets.emplace_back(path, item);
	else
		collect_feeds(*item, path, targets);
	for (const auto &[p, f] : targets)
		refresh_queue_.push_back((*f)["uid"]);
	cv_.notify_all();
	return true;
}

void Manager::set_rule(const std::string &name, const Rule &rule)
{
	{
		std::lock_guard lock(mu_);
		rules_[name] = rule;
		save_rules();
	}
	// A new or changed rule runs over what the feeds already have, as upstream's does.
	std::vector<std::string> uids;
	{
		std::lock_guard lock(mu_);
		for (const auto &[u, f] : feeds_)
			uids.push_back(u);
	}
	for (const auto &u : uids)
		process(u);
}

bool Manager::rename_rule(const std::string &name, const std::string &new_name, std::string *error)
{
	std::lock_guard lock(mu_);
	auto it = rules_.find(name);
	if (it == rules_.end()) {
		*error = "Rule doesn't exist";
		return false;
	}
	if (rules_.contains(new_name)) {
		*error = "Rule with that name already exists";
		return false;
	}
	rules_[new_name] = it->second;
	rules_.erase(name);
	save_rules();
	return true;
}

void Manager::remove_rule(const std::string &name)
{
	std::lock_guard lock(mu_);
	rules_.erase(name);
	save_rules();
}

std::map<std::string, Rule> Manager::rules() const
{
	std::lock_guard lock(mu_);
	return rules_;
}

std::string Manager::feed_name_by_uid(const std::string &uid) const
{
	std::vector<std::pair<std::string, const json *>> all;
	collect_feeds(tree_, "", all);
	for (const auto &[path, item] : all)
		if ((*item)["uid"] == uid)
			return path.substr(path.rfind('\\') == std::string::npos ? 0 : path.rfind('\\') + 1);
	return uid;
}

json Manager::matching_articles(const std::string &rule_name) const
{
	std::lock_guard lock(mu_);
	json out = json::object();
	auto rit = rules_.find(rule_name);
	if (rit == rules_.end())
		return out;
	const Rule &rule = rit->second;
	const std::string smart = prefs_.value<std::string>("rss_smart_episode_filters");
	const bool repacks = prefs_.value<bool>("rss_download_repack_proper_episodes");
	for (const auto &[uid, f] : feeds_) {
		if (std::find(rule.affected_feeds.begin(), rule.affected_feeds.end(), f.url) == rule.affected_feeds.end())
			continue;
		json titles = json::array();
		for (const auto &a : f.articles)
			if (rule_matches(rule, a, smart, repacks))
				titles.push_back(a.title);
		out[feed_name_by_uid(uid)] = titles;
	}
	return out;
}

std::vector<Manager::FeedView> Manager::feeds() const
{
	std::lock_guard lock(mu_);
	std::vector<FeedView> out;
	std::vector<std::pair<std::string, const json *>> all;
	collect_feeds(tree_, "", all);
	for (const auto &[path, item] : all) {
		auto it = feeds_.find((*item)["uid"]);
		if (it == feeds_.end())
			continue;
		FeedView v;
		v.path = path;
		v.title = it->second.title;
		v.url = it->second.url;
		v.uid = it->second.uid;
		v.loading = it->second.loading;
		v.has_error = it->second.has_error;
		v.total = static_cast<int>(it->second.articles.size());
		v.unread = static_cast<int>(std::count_if(it->second.articles.begin(), it->second.articles.end(),
			[](const Article &a) { return !a.is_read; }));
		out.push_back(std::move(v));
	}
	return out;
}

std::vector<Article> Manager::articles(const std::string &path) const
{
	std::lock_guard lock(mu_);
	const json *item = find_item(path);
	if (!item || !is_feed(*item))
		return {};
	auto it = feeds_.find((*item)["uid"]);
	return it == feeds_.end() ? std::vector<Article>{} : it->second.articles;
}

void Manager::refresh_feed(const std::string &uid)
{
	std::string url;
	{
		std::lock_guard lock(mu_);
		auto it = feeds_.find(uid);
		if (it == feeds_.end())
			return;
		url = it->second.url;
		it->second.loading = true;
	}
	HttpRequest req;
	req.url = url;
	req.ca_pem = ca_bundle();
	req.timeout_ms = 30000;
	req.headers["User-Agent"] = "xqbittorrent";
	std::string err;
	std::optional<HttpResponse> resp;
	for (int redirects = 0; redirects < 5; redirects++) {
		resp = http_request(req, &err);
		if (resp && resp->status >= 300 && resp->status < 400 && !resp->header("location").empty()) {
			req.url = resp->header("location");
			continue;
		}
		break;
	}
	ParseResult parsed;
	if (!resp)
		parsed.error = err;
	else if (resp->status != 200)
		parsed.error = std::format("HTTP {}", resp->status);
	else
		parsed = parse_feed(resp->body);
	int added = 0;
	{
		std::lock_guard lock(mu_);
		auto it = feeds_.find(uid);
		if (it == feeds_.end())
			return;
		FeedState &f = it->second;
		f.loading = false;
		f.last_refresh = std::chrono::steady_clock::now();
		f.has_error = !parsed.error.empty() && parsed.articles.empty();
		if (!parsed.title.empty())
			f.title = parsed.title;
		f.last_build_date = parsed.last_build_date;
		const int max_articles = std::max(1, prefs_.value<int>("rss_max_articles_per_feed"));
		for (auto &a : parsed.articles) {
			if (std::any_of(f.articles.begin(), f.articles.end(), [&](const Article &x) { return x.id == a.id; }))
				continue;
			f.articles.push_back(std::move(a));
			added++;
		}
		std::sort(f.articles.begin(), f.articles.end(), [](const Article &x, const Article &y) { return x.date > y.date; });
		if (static_cast<int>(f.articles.size()) > max_articles)
			f.articles.resize(static_cast<size_t>(max_articles));
		save_articles(f);
	}
	if (!parsed.error.empty())
		platform::log(std::format("rss: failed to refresh {}: {}", url, parsed.error), platform::LogType::warning);
	else
		platform::log(std::format("RSS feed at '{}' updated. Added {} new articles.", url, added), platform::LogType::info);
	process(uid);
}

void Manager::process(const std::string &uid)
{
	if (!prefs_.value<bool>("rss_auto_downloading_enabled"))
		return;
	const std::string smart = prefs_.value<std::string>("rss_smart_episode_filters");
	const bool repacks = prefs_.value<bool>("rss_download_repack_proper_episodes");
	struct Job {
		std::string url, rule, title;
		json params;
	};
	std::vector<Job> jobs;
	{
		std::lock_guard lock(mu_);
		auto fit = feeds_.find(uid);
		if (fit == feeds_.end())
			return;
		FeedState &f = fit->second;
		// Rules in priority order (upstream sorts descending).
		std::vector<std::pair<std::string, Rule *>> ordered;
		for (auto &[name, r] : rules_)
			ordered.emplace_back(name, &r);
		std::stable_sort(ordered.begin(), ordered.end(), [](auto &a, auto &b) { return a.second->priority > b.second->priority; });
		bool rules_changed = false;
		for (auto &a : f.articles) {
			if (a.is_read || a.torrent_url.empty())
				continue;
			for (auto &[name, rule] : ordered) {
				if (!rule->enabled ||
					std::find(rule->affected_feeds.begin(), rule->affected_feeds.end(), f.url) == rule->affected_feeds.end())
					continue;
				std::vector<std::string> episodes;
				if (!rule_matches(*rule, a, smart, repacks, &episodes))
					continue;
				rule->last_match = std::time(nullptr);
				for (auto &e : episodes)
					rule->previously_matched.push_back(e);
				rules_changed = true;
				a.is_read = true;
				jobs.push_back({ a.torrent_url, name, a.title, rule->torrent_params });
				break;
			}
		}
		if (rules_changed) {
			save_rules();
			save_articles(f);
		}
	}
	for (const auto &j : jobs) {
		AddParams p;
		p.source = j.url;
		if (j.params.contains("save_path") && j.params["save_path"].is_string() && !j.params["save_path"].get<std::string>().empty())
			p.save_path = j.params["save_path"].get<std::string>();
		if (j.params.contains("category") && j.params["category"].is_string() && !j.params["category"].get<std::string>().empty())
			p.category = j.params["category"].get<std::string>();
		if (j.params.contains("stopped") && j.params["stopped"].is_boolean())
			p.stopped = j.params["stopped"].get<bool>();
		if (j.params.contains("tags") && j.params["tags"].is_array())
			for (const auto &t : j.params["tags"])
				if (t.is_string())
					p.tags.insert(t.get<std::string>());
		if (j.params.contains("content_layout") && j.params["content_layout"].is_string())
			p.content_layout = j.params["content_layout"].get<std::string>();
		std::string err;
		const auto id = session_.add(p, &err);
		platform::log(id ? std::format("RSS: rule \"{}\" matched \"{}\"; adding it", j.rule, j.title)
						 : std::format("RSS: rule \"{}\" matched \"{}\", but adding it failed: {}", j.rule, j.title, err),
			id ? platform::LogType::info : platform::LogType::warning);
	}
}

void Manager::run()
{
	auto next_all = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!stopping_) {
		std::vector<std::string> todo;
		{
			std::unique_lock lock(mu_);
			cv_.wait_for(lock, std::chrono::seconds(5), [&] { return stopping_ || !refresh_queue_.empty(); });
			if (stopping_)
				return;
			todo.swap(refresh_queue_);
			const auto now = std::chrono::steady_clock::now();
			if (prefs_.value<bool>("rss_processing_enabled")) {
				const int global_min = std::max(1, prefs_.value<int>("rss_refresh_interval"));
				for (auto &[uid, f] : feeds_) {
					const auto interval = f.refresh_interval_s > 0 ? std::chrono::seconds(f.refresh_interval_s)
																	: std::chrono::seconds(global_min * 60);
					if (!f.loading && (f.last_refresh == std::chrono::steady_clock::time_point{} ? now >= next_all
																									: now - f.last_refresh >= interval))
						todo.push_back(uid);
				}
			}
		}
		std::sort(todo.begin(), todo.end());
		todo.erase(std::unique(todo.begin(), todo.end()), todo.end());
		const int delay = std::max(0, prefs_.value<int>("rss_fetch_delay"));
		for (size_t i = 0; i < todo.size() && !stopping_; i++) {
			if (i > 0 && delay > 0)
				std::this_thread::sleep_for(std::chrono::seconds(delay));
			refresh_feed(todo[i]);
		}
	}
}

} // namespace xqb::rss
