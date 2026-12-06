#include "app.hpp"

#include <filesystem>
#include <format>

#include "core/version.hpp"
#include "platform/platform.hpp"

namespace xqb {

App::App(AppOptions options) : options_(std::move(options)) {}

App::~App() { stop(); }

bool App::start(std::string *error)
{
	std::error_code ec;
	std::filesystem::create_directories(options_.data_dir, ec);
	platform::log(std::format("{} {} starting; data in {}", client_name(), client_version(), options_.data_dir),
		platform::LogType::info);
	prefs_ = std::make_unique<Preferences>(options_.data_dir + "/preferences.json");
	prefs_->load();
	session_ = std::make_unique<Session>(options_.data_dir, *prefs_);
	if (!session_->start(error))
		return false;
	rss_ = std::make_unique<rss::Manager>(options_.data_dir, *prefs_, *session_);
	rss_->start();
	creator_ = std::make_unique<TorrentCreator>(options_.data_dir, *session_);
	if (options_.webui) {
		webui::Services s;
		s.prefs = prefs_.get();
		s.session = session_.get();
		s.rss = rss_.get();
		s.creator = creator_.get();
		s.data_dir = options_.data_dir;
		s.assets_dir = options_.assets_dir;
		webui_ = std::make_unique<webui::WebUI>(s);
		std::string werr;
		// The WebUI failing (port taken) isn't fatal: the console UI still works.
		if (!webui_->start(&werr)) {
			platform::log("WebUI: can't start: " + werr, platform::LogType::critical);
			webui_.reset();
		}
	}
	started_ = true;
	return true;
}

void App::stop()
{
	if (!started_)
		return;
	started_ = false;
	// Each step is logged: a console that hangs on the way out leaves only its log (CONSOLE_TESTING.md).
	platform::log("stopping: WebUI", platform::LogType::info);
	if (webui_)
		webui_->stop();
	platform::log("stopping: RSS", platform::LogType::info);
	if (rss_)
		rss_->stop();
	platform::log("stopping: torrent creator", platform::LogType::info);
	creator_.reset();
	platform::log("stopping: session", platform::LogType::info);
	if (session_)
		session_->stop(std::chrono::seconds(8));
	platform::log("stopped", platform::LogType::info);
}

} // namespace xqb
