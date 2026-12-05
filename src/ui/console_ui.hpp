#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "app.hpp"
#include "ui/view.hpp"

// The controller-driven console UI: a 10-foot transfer list at 1280x720 inside the title-safe area, drawn with Dear
// ImGui. It reads the app through ui/view and changes it through the same Session, Preferences and RSS calls the
// WebUI API makes, so the two always agree.
//
//   Transfer list   LB / RB tabs (All, Downloading, Seeding, Stopped, Completed, Active, Errored)
//                   LT / RT category filter     D-pad / stick move      A details     X stop / start
//                   Y actions (delete, recheck, category, tags, move, limits…)       START menu
//   Details         LB / RB pages (General, Files, Trackers, Peers)     A on a file: cycle its priority      B back
//   Menu (START)    Add torrent (browse .torrent files, magnet link, URL), RSS, Create torrent, Settings, Log, About
//   BACK held 1 s   quit
// Text fields open XAM's on-screen keyboard.
namespace xqb::ui {

class ConsoleUi {
public:
	enum class Screen { transfers, details, add_browse, rss, rss_articles, creator, settings, log, about };

	explicit ConsoleUi(App &app);

	// Draws one frame (between ImGui::NewFrame and ImGui::Render). Returns false when the user asked to quit.
	bool frame(float width, float height);
	// Style for a television: large text, high contrast, a bright focus ring. Call once after ImGui::CreateContext.
	static void setup_style(float scale = 1.0f);

	Screen screen() const { return screen_; }
	void go(Screen s) { screen_ = s; }
	Tab tab() const { return tab_; }
	// The popup open at the end of the last frame ("" if none), for tests.
	const std::string &open_popup() const { return open_popup_; }
	// The console's address, for the About screen (the host's first LAN address in tests).
	void set_address(std::string a) { address_ = std::move(a); }

	// The QR code of a text as rows of modules (true = dark), from Nayuki's qrcodegen; empty on failure.
	static std::vector<std::vector<bool>> qr(const std::string &text);

private:
	void refresh();
	void header();
	void footer();
	void draw_transfers();
	void draw_details();
	void draw_add_browse();
	void draw_rss();
	void draw_rss_articles();
	void draw_creator();
	void draw_settings();
	void draw_log();
	void draw_about();
	void draw_qr(const std::string &text, float size);
	void menu_popup();
	void actions_popup();
	void confirm_popup();
	void text_popup();
	void choice_popup();
	void toast(const std::string &text, bool error = false);
	// Opens a text prompt (XAM's keyboard on the console); done gets the text if accepted.
	void prompt(const std::string &title, const std::string &initial, std::function<void(const std::string &)> done);
	void confirm(const std::string &question, std::function<void()> yes);
	void choose(const std::string &title, std::vector<std::string> options, std::function<void(int)> done);

	App &app_;
	Screen screen_ = Screen::transfers;
	Tab tab_ = Tab::all;
	std::string category_; // "" = all
	std::string address_;
	bool want_quit_ = false;
	std::chrono::steady_clock::time_point back_held_since_{};

	// Data refreshed a few times a second (Session calls lock; don't make them every frame).
	std::vector<TorrentInfo> torrents_;
	std::vector<Row> rows_;
	std::vector<std::string> categories_;
	Footer footer_;
	std::chrono::steady_clock::time_point refreshed_{};
	uint64_t generation_ = 0;

	// The selected torrent (the list's focus, and the details page's subject).
	std::string selected_;
	int details_page_ = 0; // 0 general, 1 files, 2 trackers, 3 peers

	// File browser for adding .torrent files and choosing folders.
	std::string browse_dir_;
	bool browse_for_folder_ = false;
	std::function<void(const std::string &)> browse_done_;

	// RSS screen.
	std::string rss_feed_;

	// Creator screen.
	std::string creator_source_;
	std::string creator_trackers_;
	bool creator_private_ = false;
	bool creator_seed_ = true;
	std::string creator_task_;

	// Popups.
	bool open_menu_ = false, open_actions_ = false, open_confirm_ = false, open_text_ = false, open_choice_ = false;
	std::string confirm_text_;
	std::function<void()> confirm_yes_;
	std::string text_title_;
	char text_buf_[1024] = {};
	std::function<void(const std::string &)> text_done_;
	std::string choice_title_;
	std::vector<std::string> choice_options_;
	std::function<void(int)> choice_done_;
	std::string open_popup_;

	std::string toast_;
	bool toast_error_ = false;
	std::chrono::steady_clock::time_point toast_until_{};
};

} // namespace xqb::ui
