#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

// qBittorrent's RSS reader and auto-downloader without Qt (upstream: src/base/rss). Feeds sit in a tree of folders
// addressed by paths with '\' between names, as the WebUI sends them ("Shows\\Some Feed"). On disk, under
// <data>/rss:
//   feeds.json            the tree: folders are objects, feeds {"uid", "url", "refreshInterval"?}
//   articles/<uid>.json   each feed's articles: [{id, date, title, author, description, torrentURL, link, isRead}]
//   download_rules.json   qBittorrent's rule format (AutoDownloadRule::toJsonObject)
namespace xqb {

class Preferences;
class Session;

namespace rss {

// One article, as qBittorrent's Article::data() keys it.
struct Article {
	std::string id, title, author, description, torrent_url, link;
	int64_t date = 0; // unix seconds
	bool is_read = false;
	nlohmann::json to_json() const; // date as RFC 2822, as the API sends it
	static Article from_json(const nlohmann::json &j);
};

// Parses RSS 2.0, RSS 1.0 (RDF) and Atom. Returns false (error set) if the XML is unusable; articles parsed before an
// error are kept, as upstream keeps them.
struct ParseResult {
	std::string title, last_build_date;
	std::vector<Article> articles;
	std::string error;
};
ParseResult parse_feed(const std::string &xml);

// Dates: RFC 2822 ("Wed, 02 Oct 2002 13:00:00 GMT") and ISO 8601 / RFC 3339; 0 if unrecognised.
int64_t parse_date(const std::string &text);
std::string format_rfc2822(int64_t unix_s);

// An auto-download rule, as qBittorrent stores it.
struct Rule {
	bool enabled = true;
	int priority = 0;
	bool use_regex = false;
	std::string must_contain, must_not_contain; // '|'-separated expressions
	std::string episode_filter;                 // "1x2;8-15;20-;"
	std::vector<std::string> affected_feeds;    // feed URLs
	int64_t last_match = 0;
	int ignore_days = 0;
	bool smart_filter = false;
	std::vector<std::string> previously_matched;
	nlohmann::json torrent_params = nlohmann::json::object(); // save_path, category, stopped, tags, …

	nlohmann::json to_json() const;
	static Rule from_json(const nlohmann::json &j);
};

// The matching of AutoDownloadRule::matches. smart_episode_regex is the preference rss_smart_episode_filters, one
// regex a line. Records into *episodes the episode keys a match would add to previously_matched.
bool rule_matches(const Rule &rule, const Article &article, const std::string &smart_episode_regex,
	bool download_repacks, std::vector<std::string> *episodes = nullptr);
// Qt's wildcardToRegularExpression (unanchored): * any run, ? one character, [...] a class.
std::string wildcard_to_regex(const std::string &wildcard);

class Manager {
public:
	Manager(std::string data_dir, Preferences &prefs, Session &session);
	~Manager();

	void start();
	void stop();

	// The API's operations (/api/v2/rss/*). Each returns false with error set (upstream's 409 Conflict text).
	bool add_folder(const std::string &path, std::string *error);
	bool add_feed(const std::string &url, const std::string &path, int64_t refresh_interval_s, std::string *error);
	bool set_feed_url(const std::string &path, const std::string &url, std::string *error);
	bool set_feed_refresh_interval(const std::string &path, int64_t seconds, std::string *error);
	bool remove_item(const std::string &path, std::string *error);
	bool move_item(const std::string &from, const std::string &to, std::string *error);
	nlohmann::json items(bool with_data) const;
	bool mark_as_read(const std::string &path, const std::string &article_id, std::string *error);
	bool refresh_item(const std::string &path, std::string *error);

	void set_rule(const std::string &name, const Rule &rule);
	bool rename_rule(const std::string &name, const std::string &new_name, std::string *error);
	void remove_rule(const std::string &name);
	std::map<std::string, Rule> rules() const;
	// {feed name: [article titles]} of articles the rule would take.
	nlohmann::json matching_articles(const std::string &rule_name) const;

	// Feeds' unread counts (for the console UI).
	struct FeedView {
		std::string path, title, url, uid;
		bool loading = false, has_error = false;
		int unread = 0, total = 0;
	};
	std::vector<FeedView> feeds() const;
	std::vector<Article> articles(const std::string &path) const;

	// Runs the rules over one feed's articles (after a refresh) and adds matches to the session.
	void process(const std::string &uid);

private:
	struct FeedState {
		std::string uid, url, title, last_build_date;
		int64_t refresh_interval_s = 0;
		bool loading = false, has_error = false;
		std::vector<Article> articles; // newest first
		std::chrono::steady_clock::time_point last_refresh{};
	};
	nlohmann::json *find_item(const std::string &path, nlohmann::json **parent, std::string *leaf);
	const nlohmann::json *find_item(const std::string &path) const;
	void collect_feeds(const nlohmann::json &folder, const std::string &prefix,
		std::vector<std::pair<std::string, const nlohmann::json *>> &out) const;
	void refresh_feed(const std::string &uid);
	void save_tree() const;
	void save_articles(const FeedState &f) const;
	void save_rules() const;
	void load();
	void run();
	std::string feed_name_by_uid(const std::string &uid) const;

	std::string dir_;
	Preferences &prefs_;
	Session &session_;
	mutable std::mutex mu_;
	nlohmann::json tree_ = nlohmann::json::object();
	std::map<std::string, FeedState> feeds_; // by uid
	std::map<std::string, Rule> rules_;
	std::thread thread_;
	std::atomic<bool> stopping_{ false };
	std::condition_variable cv_;
	std::vector<std::string> refresh_queue_;
};

} // namespace rss
} // namespace xqb
