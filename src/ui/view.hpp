#pragma once

// The console UI's view of the app: what the screens show, taken from the same Session, Preferences and RSS manager
// the WebUI API uses, and the formatting a TV needs. Nothing here keeps state of its own, so the UI and the WebUI
// always agree. Portable: the host runs it in tests and in the screenshot tool.
#include <cstdint>
#include <string>
#include <vector>

#include "app.hpp"

namespace xqb::ui {

// The transfer list's tabs, as qBittorrent's status filter names them.
enum class Tab { all, downloading, seeding, stopped, completed, active, errored };
constexpr Tab kTabs[] = { Tab::all, Tab::downloading, Tab::seeding, Tab::stopped, Tab::completed, Tab::active,
	Tab::errored };
const char *tab_name(Tab t);
bool tab_matches(Tab t, const TorrentInfo &info);

// A torrent's row: what the list shows, formatted.
struct Row {
	std::string id, name, state_text, size, speeds, eta, ratio, category, tags;
	double progress = 0; // 0..1
	enum class Kind { downloading, seeding, stopped, queued, checking, error, metadata } kind = Kind::downloading;
};
Row row(const TorrentInfo &t);

// The rows of a tab, filtered by category ("" all, or a name) and by a search text, in queue order then name.
std::vector<Row> rows(const std::vector<TorrentInfo> &torrents, Tab tab, const std::string &category,
	const std::string &search);
int count(const std::vector<TorrentInfo> &torrents, Tab tab);

// The footer's numbers.
struct Footer {
	std::string down, up, dht, free_space, address, webui;
	bool alt_speed = false;
	std::string connection; // connected / firewalled / disconnected
};
Footer footer(App &app, const std::string &console_address);

// Units as qBittorrent shows them: "1.5 MiB", "820 KiB/s", "∞" for no ETA.
std::string bytes(int64_t n);
std::string speed(int64_t bytes_per_s);
std::string duration(int64_t seconds);
std::string state_text(TorrentState s);

// The file priorities the Files tab cycles through with A: normal -> high -> maximum -> skip -> normal.
int next_priority(int p);
const char *priority_name(int p);

// The WebUI's address for the About screen and its QR code: "http://<address>:<port>/".
std::string webui_url(App &app, const std::string &console_address);

} // namespace xqb::ui
