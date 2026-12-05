#pragma once

#include <memory>
#include <string>

#include "api/webui.hpp"
#include "core/creator.hpp"
#include "core/preferences.hpp"
#include "core/rss.hpp"
#include "core/session.hpp"

// The whole program without its front end: preferences, the torrent session, RSS, the torrent creator and the
// WebUI, started and stopped in order. main_host.cpp runs it headless; main_xsdk.cpp adds the console UI on top.
namespace xqb {

struct AppOptions {
	std::string data_dir;
	std::string assets_dir;
	bool webui = true;
};

class App {
public:
	explicit App(AppOptions options);
	~App();

	bool start(std::string *error);
	// Saves resume data and stops everything (bounded: the console's Xbox Home leaves little time).
	void stop();

	Preferences &prefs() { return *prefs_; }
	Session &session() { return *session_; }
	rss::Manager &rss() { return *rss_; }
	TorrentCreator &creator() { return *creator_; }
	webui::WebUI *webui() { return webui_.get(); }
	const AppOptions &options() const { return options_; }

private:
	AppOptions options_;
	std::unique_ptr<Preferences> prefs_;
	std::unique_ptr<Session> session_;
	std::unique_ptr<rss::Manager> rss_;
	std::unique_ptr<TorrentCreator> creator_;
	std::unique_ptr<webui::WebUI> webui_;
	bool started_ = false;
};

} // namespace xqb
