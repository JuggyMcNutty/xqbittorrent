#include "ui/view.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

namespace xqb::ui {

const char *tab_name(Tab t)
{
	switch (t) {
	case Tab::all: return "All";
	case Tab::downloading: return "Downloading";
	case Tab::seeding: return "Seeding";
	case Tab::stopped: return "Stopped";
	case Tab::completed: return "Completed";
	case Tab::active: return "Active";
	case Tab::errored: return "Errored";
	}
	return "";
}

bool tab_matches(Tab t, const TorrentInfo &i)
{
	switch (t) {
	case Tab::all: return true;
	case Tab::downloading: return state_is_downloading(i.state);
	case Tab::seeding: return state_is_seeding(i.state) && !state_is_stopped(i.state);
	case Tab::stopped: return state_is_stopped(i.state);
	case Tab::completed: return state_is_seeding(i.state);
	case Tab::active: return state_is_active(i.state) || i.dlspeed > 0 || i.upspeed > 0;
	case Tab::errored: return state_is_errored(i.state);
	}
	return true;
}

std::string bytes(int64_t n)
{
	if (n < 0)
		return "Unknown";
	static const char *units[] = { "B", "KiB", "MiB", "GiB", "TiB", "PiB" };
	double v = static_cast<double>(n);
	int u = 0;
	while (v >= 1024 && u < 5) {
		v /= 1024;
		u++;
	}
	return u == 0 ? std::format("{} B", n) : std::format("{:.{}f} {}", v, v < 10 ? 2 : v < 100 ? 1 : 0, units[u]);
}

std::string speed(int64_t b) { return bytes(b) + "/s"; }

std::string duration(int64_t s)
{
	if (s < 0 || s >= 8640000)
		return "inf";
	if (s < 60)
		return "< 1m";
	const int64_t m = s / 60, h = m / 60, d = h / 24;
	if (d > 0)
		return std::format("{}d {}h", d, h % 24);
	if (h > 0)
		return std::format("{}h {}m", h, m % 60);
	return std::format("{}m", m);
}

std::string state_text(TorrentState s)
{
	switch (s) {
	case TorrentState::downloading: return "Downloading";
	case TorrentState::forcedDL: return "[F] Downloading";
	case TorrentState::metaDL: return "Downloading metadata";
	case TorrentState::forcedMetaDL: return "[F] Downloading metadata";
	case TorrentState::stalledDL: return "Stalled";
	case TorrentState::uploading: return "Seeding";
	case TorrentState::forcedUP: return "[F] Seeding";
	case TorrentState::stalledUP: return "Seeding (idle)";
	case TorrentState::queuedDL:
	case TorrentState::queuedUP: return "Queued";
	case TorrentState::checkingDL:
	case TorrentState::checkingUP: return "Checking";
	case TorrentState::checkingResumeData: return "Checking resume data";
	case TorrentState::stoppedDL: return "Stopped";
	case TorrentState::stoppedUP: return "Completed";
	case TorrentState::moving: return "Moving";
	case TorrentState::missingFiles: return "Missing files";
	case TorrentState::error: return "Error";
	default: return "Unknown";
	}
}

Row row(const TorrentInfo &t)
{
	Row r;
	r.id = t.id;
	r.name = t.name;
	r.state_text = state_text(t.state);
	r.progress = t.progress;
	r.size = t.size > 0 ? bytes(t.size) : "-";
	if (t.dlspeed > 0 || t.upspeed > 0)
		r.speeds = std::format("Down {}  Up {}", speed(t.dlspeed), speed(t.upspeed));
	r.eta = state_is_downloading(t.state) && !state_is_stopped(t.state) ? duration(t.eta) : "";
	r.ratio = t.ratio < 0 ? "inf" : std::format("{:.2f}", t.ratio);
	r.category = t.category;
	for (const auto &tag : t.tags)
		r.tags += (r.tags.empty() ? "" : ", ") + tag;
	using K = Row::Kind;
	switch (t.state) {
	case TorrentState::metaDL:
	case TorrentState::forcedMetaDL: r.kind = K::metadata; break;
	case TorrentState::uploading:
	case TorrentState::forcedUP:
	case TorrentState::stalledUP: r.kind = K::seeding; break;
	case TorrentState::stoppedDL:
	case TorrentState::stoppedUP: r.kind = K::stopped; break;
	case TorrentState::queuedDL:
	case TorrentState::queuedUP: r.kind = K::queued; break;
	case TorrentState::checkingDL:
	case TorrentState::checkingUP:
	case TorrentState::checkingResumeData:
	case TorrentState::moving: r.kind = K::checking; break;
	case TorrentState::error:
	case TorrentState::missingFiles: r.kind = K::error; break;
	default: r.kind = K::downloading;
	}
	return r;
}

std::vector<Row> rows(const std::vector<TorrentInfo> &torrents, Tab tab, const std::string &category,
	const std::string &search)
{
	std::vector<const TorrentInfo *> list;
	auto lower = [](std::string s) {
		for (auto &c : s)
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return s;
	};
	const std::string needle = lower(search);
	for (const auto &t : torrents) {
		if (!tab_matches(tab, t))
			continue;
		if (!category.empty() && t.category != category)
			continue;
		if (!needle.empty() && lower(t.name).find(needle) == std::string::npos)
			continue;
		list.push_back(&t);
	}
	std::stable_sort(list.begin(), list.end(), [](const TorrentInfo *a, const TorrentInfo *b) {
		const int qa = a->queue_position == 0 ? INT32_MAX : a->queue_position;
		const int qb = b->queue_position == 0 ? INT32_MAX : b->queue_position;
		if (qa != qb)
			return qa < qb;
		return a->name < b->name;
	});
	std::vector<Row> out;
	out.reserve(list.size());
	for (auto *t : list)
		out.push_back(row(*t));
	return out;
}

int count(const std::vector<TorrentInfo> &torrents, Tab tab)
{
	return static_cast<int>(std::count_if(torrents.begin(), torrents.end(), [&](const auto &t) { return tab_matches(tab, t); }));
}

std::string webui_url(App &app, const std::string &console_address)
{
	if (!app.webui())
		return "";
	return std::format("http://{}:{}/", console_address, app.webui()->port());
}

Footer footer(App &app, const std::string &console_address)
{
	const GlobalStats g = app.session().stats();
	Footer f;
	f.down = std::format("Down {}", speed(g.dl_rate));
	f.up = std::format("Up {}", speed(g.up_rate));
	if (g.dl_limit > 0)
		f.down += std::format(" [{}]", speed(g.dl_limit));
	if (g.up_limit > 0)
		f.up += std::format(" [{}]", speed(g.up_limit));
	f.dht = std::format("DHT: {} nodes", g.dht_nodes);
	f.free_space = g.free_space >= 0 ? "Free: " + bytes(g.free_space) : "";
	f.address = console_address;
	f.webui = webui_url(app, console_address);
	f.alt_speed = g.alt_speed;
	f.connection = g.connection_status;
	return f;
}

int next_priority(int p)
{
	switch (p) {
	case 0: return 1;
	case 1: return 6;
	case 6: return 7;
	default: return 0;
	}
}

const char *priority_name(int p)
{
	switch (p) {
	case 0: return "Do not download";
	case 6: return "High";
	case 7: return "Maximum";
	default: return "Normal";
	}
}

} // namespace xqb::ui
