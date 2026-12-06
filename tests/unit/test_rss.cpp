// RSS parsing and qBittorrent's auto-download rule matching (core/rss), and the torrent creator (core/creator).
#include "core/creator.hpp"
#include "core/preferences.hpp"
#include "core/rss.hpp"
#include "core/session.hpp"
#include "test.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace xqb::rss;

namespace {

Article art(const std::string &title, int64_t date = 1700000000)
{
	Article a;
	a.title = title;
	a.id = title;
	a.date = date;
	a.torrent_url = "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567";
	return a;
}

const std::string kSmart =
	"s(\\d+)e(\\d+)\n(\\d+)x(\\d+)\n(\\d{4}[.\\-]\\d{1,2}[.\\-]\\d{1,2})\n(\\d{1,2}[.\\-]\\d{1,2}[.\\-]\\d{4})";

} // namespace

TEST(rss_parses_rss2_atom_and_rdf)
{
	const std::string rss2 = R"(<?xml version="1.0"?>
<rss version="2.0"><channel><title>Shows</title><lastBuildDate>Mon, 01 Jan 2024 00:00:00 GMT</lastBuildDate>
<item><title>Show S01E01 1080p</title><guid>g1</guid><pubDate>Tue, 02 Jan 2024 10:00:00 +0100</pubDate>
<enclosure url="https://example.org/1.torrent" type="application/x-bittorrent" length="1"/></item>
<item><title>Show S01E02</title><link>magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa</link></item>
</channel></rss>)";
	auto r = parse_feed(rss2);
	CHECK(r.error.empty());
	CHECK_EQ(r.title, "Shows");
	CHECK_EQ(r.articles.size(), 2u);
	CHECK_EQ(r.articles[0].id, "g1");
	CHECK_EQ(r.articles[0].torrent_url, "https://example.org/1.torrent");
	CHECK_EQ(r.articles[0].date, 1704186000); // 09:00 UTC
	CHECK(r.articles[1].torrent_url.starts_with("magnet:"));

	const std::string atom = R"(<feed xmlns="http://www.w3.org/2005/Atom"><title>A</title>
<entry><title>Entry</title><id>urn:1</id><updated>2024-05-01T12:00:00Z</updated>
<link rel="enclosure" type="application/x-bittorrent" href="https://e/x.torrent"/><link href="https://e/page"/></entry></feed>)";
	r = parse_feed(atom);
	CHECK_EQ(r.articles.size(), 1u);
	CHECK_EQ(r.articles[0].torrent_url, "https://e/x.torrent");
	CHECK_EQ(r.articles[0].link, "https://e/page");
	CHECK_EQ(r.articles[0].date, 1714564800);

	const std::string rdf = R"(<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns="http://purl.org/rss/1.0/">
<channel><title>R</title></channel><item><title>I</title><link>https://r/i.torrent</link></item></rdf:RDF>)";
	r = parse_feed(rdf);
	CHECK_EQ(r.articles.size(), 1u);
	CHECK_EQ(r.articles[0].torrent_url, "https://r/i.torrent");

	CHECK(!parse_feed("<html><body/></html>").error.empty());
}

TEST(rss_dates)
{
	CHECK_EQ(parse_date("Wed, 02 Oct 2002 13:00:00 GMT"), 1033563600);
	CHECK_EQ(parse_date("02 Oct 2002 15:00:00 +0200"), 1033563600);
	CHECK_EQ(parse_date("2002-10-02T13:00:00Z"), 1033563600);
	CHECK_EQ(parse_date("2002-10-02T08:00:00-05:00"), 1033563600);
	CHECK_EQ(parse_date("garbage"), 0);
	CHECK_EQ(parse_date(format_rfc2822(1033563600)), 1033563600);
}

TEST(rss_rule_wildcards_and_regex)
{
	Rule r;
	r.must_contain = "show 1080p";
	CHECK(rule_matches(r, art("The.Show.S01E01.1080p.WEB"), kSmart, true));
	CHECK(!rule_matches(r, art("The.Show.S01E01.720p.WEB"), kSmart, true));
	r.must_contain = "show*1080p|other";
	CHECK(rule_matches(r, art("Other thing"), kSmart, true));
	r.must_not_contain = "720p|CAM";
	CHECK(!rule_matches(r, art("Other CAM"), kSmart, true));
	CHECK(rule_matches(r, art("other hd"), kSmart, true));

	Rule rx;
	rx.use_regex = true;
	rx.must_contain = "^The\\.Show\\.S\\d+E\\d+";
	CHECK(rule_matches(rx, art("The.Show.S02E10.x264"), kSmart, true));
	CHECK(!rule_matches(rx, art("A The.Show.S02E10"), kSmart, true));
	CHECK(wildcard_to_regex("a*b?.c") == "a.*b.\\.c");
}

TEST(rss_rule_episode_filter)
{
	Rule r;
	r.episode_filter = "1x2;8-15;20-;";
	CHECK(rule_matches(r, art("Show S01E02 720p"), kSmart, true));
	CHECK(rule_matches(r, art("Show 1x02"), kSmart, true));
	CHECK(!rule_matches(r, art("Show S01E03"), kSmart, true));
	CHECK(rule_matches(r, art("Show S01E09"), kSmart, true));
	CHECK(!rule_matches(r, art("Show S01E16"), kSmart, true));
	CHECK(rule_matches(r, art("Show S01E25"), kSmart, true));
	CHECK(rule_matches(r, art("Show S02E01"), kSmart, true)); // "20-" runs into later seasons
	r.episode_filter = "garbage";
	CHECK(!rule_matches(r, art("Show S01E02"), kSmart, true));
}

TEST(rss_rule_smart_filter_and_repacks)
{
	Rule r;
	r.smart_filter = true;
	std::vector<std::string> eps;
	CHECK(rule_matches(r, art("Show.S01E05.720p"), kSmart, true, &eps));
	CHECK_EQ(eps.size(), 1u);
	CHECK_EQ(eps[0], "1x5");
	r.previously_matched = eps;
	CHECK(!rule_matches(r, art("Show.S01E05.1080p"), kSmart, true));
	eps.clear();
	CHECK(rule_matches(r, art("Show.S01E05.REPACK.720p"), kSmart, true, &eps));
	CHECK_EQ(eps[0], "1x5-REPACK");
	CHECK(!rule_matches(r, art("Show.S01E05.REPACK.720p"), kSmart, false));
	CHECK(!rule_matches(r, art("No episode number here"), kSmart, true));
	eps.clear();
	CHECK(rule_matches(r, art("Daily 2024-03-05"), kSmart, true, &eps));
	CHECK_EQ(eps[0], "2024-03-05");
}

TEST(rss_rule_ignore_days_and_json_round_trip)
{
	Rule r;
	r.ignore_days = 2;
	r.last_match = 1700000000;
	CHECK(!rule_matches(r, art("x", 1700000000 + 86400), kSmart, true));
	CHECK(rule_matches(r, art("x", 1700000000 + 3 * 86400), kSmart, true));
	r.affected_feeds = { "https://f/1" };
	r.torrent_params = { { "category", "tv" }, { "save_path", "/x" } };
	const Rule back = Rule::from_json(r.to_json());
	CHECK_EQ(back.ignore_days, 2);
	CHECK_EQ(back.affected_feeds.size(), 1u);
	CHECK_EQ(back.torrent_params.value("category", ""), "tv");
	CHECK_EQ(back.last_match, 1700000000);
	// Older rules with top-level fields.
	const Rule old = Rule::from_json({ { "assignedCategory", "movies" }, { "addPaused", true } });
	CHECK_EQ(old.torrent_params.value("category", ""), "movies");
	CHECK_EQ(old.torrent_params.value("stopped", false), true);
}

TEST(rss_manager_tree_operations)
{
	const auto dir = std::filesystem::temp_directory_path() / "xqb-rss-tree";
	std::filesystem::remove_all(dir);
	std::filesystem::create_directories(dir);
	xqb::Preferences prefs((dir / "preferences.json").string());
	prefs.set({ { "listen_port", 0 }, { "dht", false }, { "lsd", false }, { "upnp", false } });
	xqb::Session session(dir.string(), prefs);
	std::string error;
	CHECK(session.start(&error));
	{
		Manager m(dir.string(), prefs, session);
		m.start();
		CHECK(m.add_folder("TV", &error));
		CHECK(!m.add_folder("TV", &error));
		CHECK(m.add_feed("http://127.0.0.1:1/feed.xml", "TV\\Local", 0, &error));
		CHECK(!m.add_feed("http://127.0.0.1:1/feed.xml", "Dup", 0, &error));
		CHECK(!m.add_feed("http://x/y", "Missing\\Feed", 0, &error));
		auto items = m.items(false);
		CHECK(items["TV"]["Local"]["url"] == "http://127.0.0.1:1/feed.xml");
		CHECK(m.move_item("TV\\Local", "Local", &error));
		CHECK(m.items(false).contains("Local"));
		Rule rule;
		rule.must_contain = "show";
		m.set_rule("r1", rule);
		CHECK(m.rename_rule("r1", "r2", &error));
		CHECK(m.rules().contains("r2"));
		m.stop();
	}
	{
		Manager m(dir.string(), prefs, session);
		m.start();
		CHECK(m.items(false).contains("Local"));
		CHECK(m.rules().contains("r2"));
		CHECK(m.remove_item("Local", &error));
		CHECK(!m.items(false).contains("Local"));
		m.stop();
	}
	session.stop();
	std::filesystem::remove_all(dir);
}

// On FATX (42-byte names) a feed's "{uid}.json" (43, 47 while it's written) becomes its 32 hex digits.
TEST(rss_articles_file_fits_fatx)
{
	const auto dir = std::filesystem::temp_directory_path() / "xqb-rss-fatx";
	std::filesystem::remove_all(dir);
	std::filesystem::create_directories(dir);
	setenv("XQB_FS_RULES", "fatx", 1);
	xqb::Preferences prefs((dir / "preferences.json").string());
	prefs.set({ { "listen_port", 0 }, { "dht", false }, { "lsd", false }, { "upnp", false } });
	xqb::Session session(dir.string(), prefs);
	std::string error;
	CHECK(session.start(&error));
	{
		Manager m(dir.string(), prefs, session);
		m.start();
		CHECK(m.add_feed("http://127.0.0.1:1/a.xml", "A", 0, &error));
		CHECK(m.set_feed_url("A", "http://127.0.0.1:1/b.xml", &error));
		m.stop();
	}
	size_t files = 0;
	for (const auto &e : std::filesystem::directory_iterator(dir / "rss" / "articles")) {
		CHECK(e.path().filename().string().size() <= 42);
		files++;
	}
	CHECK_EQ(files, 1u);
	{
		Manager m(dir.string(), prefs, session);
		m.start();
		CHECK(m.remove_item("A", &error));
		m.stop();
	}
	CHECK(std::filesystem::is_empty(dir / "rss" / "articles"));
	unsetenv("XQB_FS_RULES");
	session.stop();
	std::filesystem::remove_all(dir);
}

TEST(creator_makes_a_torrent)
{
	const auto dir = std::filesystem::temp_directory_path() / "xqb-creator";
	std::filesystem::remove_all(dir);
	std::filesystem::create_directories(dir / "src" / "folder");
	{
		std::ofstream(dir / "src" / "folder" / "a.txt") << std::string(100000, 'a');
		std::ofstream(dir / "src" / "folder" / ".hidden") << "x";
	}
	xqb::Preferences prefs((dir / "preferences.json").string());
	prefs.set({ { "listen_port", 0 }, { "dht", false }, { "lsd", false }, { "upnp", false } });
	xqb::Session session(dir.string(), prefs);
	std::string error;
	CHECK(session.start(&error));
	{
		xqb::TorrentCreator c(dir.string(), session);
		xqb::CreatorParams p;
		p.source_path = (dir / "src" / "folder").string();
		p.trackers = { { "udp://tracker.example:1337/announce" } };
		p.comment = "made by a test";
		p.is_private = true;
		p.start_seeding = true;
		const auto id = c.add(p);
		CHECK(id.has_value());
		for (int i = 0; i < 200; i++) {
			const auto t = c.task(*id);
			if (t && (t->status == "Finished" || t->status == "Failed"))
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		const auto t = c.task(*id);
		CHECK(t.has_value());
		CHECK_EQ(t->status, "Finished");
		CHECK_EQ(t->progress, 100.0);
		const auto bytes = c.file(*id);
		CHECK(bytes.has_value());
		CHECK(bytes->size() > 100);
		// Seeding it put it in the session.
		for (int i = 0; i < 100 && session.torrents().empty(); i++)
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		CHECK_EQ(session.torrents().size(), 1u);
		CHECK_EQ(session.files(session.torrents()[0].id).size(), 1u); // .hidden left out
	}
	session.stop();
	std::filesystem::remove_all(dir);
}
