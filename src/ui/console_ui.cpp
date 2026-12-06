// The console UI (console_ui.hpp). Everything is reachable with the controller alone: ImGui's gamepad navigation moves
// focus, and the shoulder buttons, triggers, X, Y and START are read directly for the actions the legend shows.
#include "ui/console_ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <format>

#include "core/version.hpp"
#include "imgui.h"
#include "platform/platform.hpp"
#include "libtorrent/version.hpp"
#include "net/addresses.hpp"
#include "qrcodegen.hpp"

namespace xqb::ui {

namespace stdfs = std::filesystem;

namespace {

const ImVec4 kAccent(0.0f, 0.55f, 0.85f, 1.0f); // qBittorrent's blue
const ImVec4 kGood(0.30f, 0.80f, 0.40f, 1.0f);
const ImVec4 kWarn(0.95f, 0.70f, 0.20f, 1.0f);
const ImVec4 kBad(0.95f, 0.35f, 0.30f, 1.0f);
const ImVec4 kDim(0.60f, 0.65f, 0.70f, 1.0f);
const ImVec4 kSeed(0.35f, 0.65f, 0.95f, 1.0f);

// Title-safe margins: 5% each side of 720p, which old TVs crop.
constexpr float kSafeX = 64, kSafeY = 36;

bool pressed(ImGuiKey k) { return ImGui::IsKeyPressed(k, false); }

ImVec4 kind_color(Row::Kind k)
{
	switch (k) {
	case Row::Kind::seeding: return kSeed;
	case Row::Kind::stopped: return kDim;
	case Row::Kind::queued: return kDim;
	case Row::Kind::checking: return kWarn;
	case Row::Kind::error: return kBad;
	case Row::Kind::metadata: return kWarn;
	default: return kGood;
	}
}

const char *kind_icon(Row::Kind k)
{
	switch (k) {
	case Row::Kind::seeding: return "^";
	case Row::Kind::stopped: return "||";
	case Row::Kind::queued: return "..";
	case Row::Kind::checking: return "~";
	case Row::Kind::error: return "!";
	case Row::Kind::metadata: return "?";
	default: return "v";
	}
}

// The places .torrent files and downloads can be: the console's drives, or the host's home in tests.
std::vector<std::string> roots()
{
#ifdef __XSDK__
	return { "hdd:/", "usb:/", "usb1:/", "usb2:/", "game:/" };
#else
	return { platform::default_save_path(), platform::data_dir(), "/tmp" };
#endif
}

std::string parent_of(const std::string &dir)
{
	std::string d = dir;
	while (d.size() > 1 && d.back() == '/')
		d.pop_back();
	const auto slash = d.rfind('/');
	if (slash == std::string::npos)
		return "";
	if (slash > 0 && d[slash - 1] == ':') // "hdd:/x" -> "hdd:/"
		return d.substr(0, slash + 1);
	return slash == 0 ? "/" : d.substr(0, slash);
}

std::string join(const std::string &dir, const std::string &name)
{
	return dir.empty() || dir.back() == '/' ? dir + name : dir + "/" + name;
}

} // namespace

ConsoleUi::ConsoleUi(App &app) : app_(app)
{
	const auto a = lan_ipv4_addresses();
	address_ = a.empty() ? "no network" : a[0];
}

void ConsoleUi::setup_style(float scale)
{
	ImGuiIO &io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad | ImGuiConfigFlags_NavEnableKeyboard;
	io.IniFilename = nullptr;
	io.LogFilename = nullptr;
	ImGui::StyleColorsDark();
	ImGuiStyle &s = ImGui::GetStyle();
	s.FontSizeBase = 22.0f * scale; // read across a room
	s.WindowRounding = 6;
	s.FrameRounding = 4;
	s.GrabRounding = 4;
	s.ChildRounding = 6;
	s.PopupRounding = 6;
	s.FramePadding = ImVec2(12, 8);
	s.ItemSpacing = ImVec2(12, 8);
	s.WindowPadding = ImVec2(16, 14);
	s.ScrollbarSize = 18;
	auto *c = s.Colors;
	c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.09f, 0.12f, 1.0f);
	c[ImGuiCol_ChildBg] = ImVec4(0.09f, 0.12f, 0.16f, 1.0f);
	c[ImGuiCol_PopupBg] = ImVec4(0.09f, 0.12f, 0.16f, 0.98f);
	c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.6f);
	c[ImGuiCol_Button] = ImVec4(0.14f, 0.22f, 0.30f, 1.0f);
	c[ImGuiCol_ButtonHovered] = kAccent;
	c[ImGuiCol_ButtonActive] = ImVec4(0.0f, 0.42f, 0.66f, 1.0f);
	c[ImGuiCol_Header] = ImVec4(0.14f, 0.22f, 0.30f, 1.0f);
	c[ImGuiCol_HeaderHovered] = ImVec4(0.0f, 0.45f, 0.70f, 1.0f);
	c[ImGuiCol_HeaderActive] = kAccent;
	c[ImGuiCol_Tab] = ImVec4(0.10f, 0.14f, 0.18f, 1.0f);
	c[ImGuiCol_TabSelected] = kAccent;
	c[ImGuiCol_TabHovered] = ImVec4(0.0f, 0.42f, 0.66f, 1.0f);
	c[ImGuiCol_PlotHistogram] = kGood;
	c[ImGuiCol_NavCursor] = ImVec4(1.0f, 0.85f, 0.2f, 1.0f); // bright focus ring, visible on a TV
	c[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.17f, 0.22f, 1.0f);
	c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
	c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.03f);
}

std::vector<std::vector<bool>> ConsoleUi::qr(const std::string &text)
{
	try {
		const auto code = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
		const auto n = static_cast<size_t>(code.getSize());
		std::vector<std::vector<bool>> out(n, std::vector<bool>(n));
		for (int y = 0; y < code.getSize(); y++)
			for (int x = 0; x < code.getSize(); x++)
				out[static_cast<size_t>(y)][static_cast<size_t>(x)] = code.getModule(x, y);
		return out;
	} catch (...) {
		return {};
	}
}

void ConsoleUi::draw_qr(const std::string &text, float size)
{
	const auto m = qr(text);
	if (m.empty())
		return;
	const int n = static_cast<int>(m.size()) + 8; // 4 modules of quiet zone each side
	const float cell = std::floor(size / static_cast<float>(n));
	const ImVec2 p = ImGui::GetCursorScreenPos();
	auto *dl = ImGui::GetWindowDrawList();
	dl->AddRectFilled(p, ImVec2(p.x + cell * static_cast<float>(n), p.y + cell * static_cast<float>(n)), IM_COL32_WHITE);
	for (size_t y = 0; y < m.size(); y++)
		for (size_t x = 0; x < m.size(); x++)
			if (m[y][x]) {
				const ImVec2 a(p.x + cell * static_cast<float>(x + 4), p.y + cell * static_cast<float>(y + 4));
				dl->AddRectFilled(a, ImVec2(a.x + cell, a.y + cell), IM_COL32_BLACK);
			}
	ImGui::Dummy(ImVec2(cell * static_cast<float>(n), cell * static_cast<float>(n)));
}

void ConsoleUi::toast(const std::string &text, bool error)
{
	toast_ = text;
	toast_error_ = error;
	toast_until_ = std::chrono::steady_clock::now() + std::chrono::seconds(4);
}

void ConsoleUi::prompt(const std::string &title, const std::string &initial, std::function<void(const std::string &)> done)
{
	text_title_ = title;
	std::snprintf(text_buf_, sizeof text_buf_, "%s", initial.c_str());
	text_done_ = std::move(done);
	open_text_ = true;
}

void ConsoleUi::confirm(const std::string &question, std::function<void()> yes)
{
	confirm_text_ = question;
	confirm_yes_ = std::move(yes);
	open_confirm_ = true;
}

void ConsoleUi::choose(const std::string &title, std::vector<std::string> options, std::function<void(int)> done)
{
	choice_title_ = title;
	choice_options_ = std::move(options);
	choice_done_ = std::move(done);
	open_choice_ = true;
}

void ConsoleUi::refresh()
{
	const auto now = std::chrono::steady_clock::now();
	const uint64_t gen = app_.session().generation();
	if (now - refreshed_ < std::chrono::milliseconds(500) && gen == generation_)
		return;
	refreshed_ = now;
	generation_ = gen;
	torrents_ = app_.session().torrents();
	rows_ = rows(torrents_, tab_, category_, "");
	categories_.clear();
	for (const auto &[name, o] : app_.session().categories())
		categories_.push_back(name);
	footer_ = ui::footer(app_, address_);
	if (!selected_.empty() && std::none_of(torrents_.begin(), torrents_.end(), [&](const auto &t) { return t.id == selected_; })) {
		selected_.clear();
		if (screen_ == Screen::details)
			screen_ = Screen::transfers;
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Frame

bool ConsoleUi::frame(float width, float height)
{
	refresh();
	const auto now = std::chrono::steady_clock::now();
	ImGui::SetNextWindowPos(ImVec2(kSafeX, kSafeY));
	ImGui::SetNextWindowSize(ImVec2(width - 2 * kSafeX, height - 2 * kSafeY));
	ImGui::Begin("xqbittorrent", nullptr,
		ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
			ImGuiWindowFlags_NoBringToFrontOnFocus);
	header();
	const float footer_h = ImGui::GetTextLineHeightWithSpacing() * 2 + ImGui::GetStyle().ItemSpacing.y * 2;
	ImGui::BeginChild("screen", ImVec2(0, -footer_h), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
	switch (screen_) {
	case Screen::transfers: draw_transfers(); break;
	case Screen::details: draw_details(); break;
	case Screen::add_browse: draw_add_browse(); break;
	case Screen::rss: draw_rss(); break;
	case Screen::rss_articles: draw_rss_articles(); break;
	case Screen::creator: draw_creator(); break;
	case Screen::settings: draw_settings(); break;
	case Screen::log: draw_log(); break;
	case Screen::about: draw_about(); break;
	}
	ImGui::EndChild();
	footer();
	menu_popup();
	actions_popup();
	confirm_popup();
	text_popup();
	choice_popup();
	open_popup_.clear();
	for (const char *p : { "Menu", "Actions", "Are you sure?", "Enter text", "Choose" })
		if (ImGui::IsPopupOpen(p))
			open_popup_ = p;
	ImGui::End();

	const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
	if (!popup && pressed(ImGuiKey_GamepadStart))
		open_menu_ = true;
	// B goes back from every screen but the transfer list.
	if (!popup && screen_ != Screen::transfers && pressed(ImGuiKey_GamepadFaceRight)) {
		if (screen_ == Screen::rss_articles)
			screen_ = Screen::rss;
		else
			screen_ = Screen::transfers;
	}
	if (ImGui::IsKeyDown(ImGuiKey_GamepadBack)) {
		if (back_held_since_ == std::chrono::steady_clock::time_point{})
			back_held_since_ = now;
		else if (now - back_held_since_ > std::chrono::seconds(1))
			want_quit_ = true;
	} else {
		back_held_since_ = {};
	}
	return !want_quit_;
}

void ConsoleUi::header()
{
	ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
	ImGui::TextUnformatted("xqbittorrent");
	ImGui::PopStyleColor();
	ImGui::SameLine();
	static const char *names[] = { "Transfers", "Torrent", "Add torrent", "RSS", "RSS", "Create torrent", "Settings",
		"Log", "About" };
	ImGui::TextDisabled("%s", names[static_cast<int>(screen_)]);
	const std::string right = std::format("{}   {}", footer_.down, footer_.up);
	ImGui::SameLine();
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(right.c_str()).x);
	ImGui::TextColored(footer_.alt_speed ? kWarn : kDim, "%s", right.c_str());
	ImGui::Separator();
}

void ConsoleUi::footer()
{
	ImGui::Separator();
	if (!toast_.empty() && std::chrono::steady_clock::now() < toast_until_) {
		ImGui::TextColored(toast_error_ ? kBad : kGood, "%s", toast_.c_str());
		return;
	}
	const char *legend = "A Select   B Back   START Menu   Hold BACK: quit";
	switch (screen_) {
	case Screen::transfers:
		legend = "A Details   X Stop/Start   Y Actions   LB/RB Tabs   LT/RT Category   START Menu";
		break;
	case Screen::details:
		legend = details_page_ == 1 ? "A Change priority   LB/RB Pages   X Stop/Start   Y Actions   B Back"
									: "LB/RB Pages   X Stop/Start   Y Actions   B Back";
		break;
	case Screen::add_browse: legend = "A Open / Add   Y Up a folder   B Back"; break;
	case Screen::rss: legend = "A Articles   X Refresh   Y Add feed   B Back"; break;
	case Screen::rss_articles: legend = "A Download   B Back"; break;
	default: break;
	}
	ImGui::TextDisabled("%s", legend);
	const std::string right = std::format("{}   {}   {}", footer_.dht, footer_.free_space,
		footer_.connection == "connected" ? "Connected" : footer_.connection == "firewalled" ? "Firewalled" : "Offline");
	ImGui::TextDisabled("%s", footer_.webui.empty() ? "" : ("WebUI " + footer_.webui).c_str());
	ImGui::SameLine();
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(right.c_str()).x);
	ImGui::TextColored(footer_.connection == "connected" ? kGood : footer_.connection == "firewalled" ? kWarn : kBad, "%s",
		right.c_str());
}

// ---------------------------------------------------------------------------------------------------------------
// Transfer list

void ConsoleUi::draw_transfers()
{
	const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
	// Tabs, with counts.
	const int ntabs = static_cast<int>(std::size(kTabs));
	int ti = 0;
	for (int i = 0; i < ntabs; i++)
		if (kTabs[i] == tab_)
			ti = i;
	if (!popup) {
		if (pressed(ImGuiKey_GamepadL1))
			tab_ = kTabs[(ti + ntabs - 1) % ntabs], refreshed_ = {};
		if (pressed(ImGuiKey_GamepadR1))
			tab_ = kTabs[(ti + 1) % ntabs], refreshed_ = {};
		// Triggers cycle the category filter: All, then each category.
		const int ncat = static_cast<int>(categories_.size()) + 1;
		int ci = 0;
		for (int i = 0; i < static_cast<int>(categories_.size()); i++)
			if (categories_[static_cast<size_t>(i)] == category_)
				ci = i + 1;
		if (pressed(ImGuiKey_GamepadL2))
			ci = (ci + ncat - 1) % ncat, category_ = ci ? categories_[static_cast<size_t>(ci - 1)] : "", refreshed_ = {};
		if (pressed(ImGuiKey_GamepadR2))
			ci = (ci + 1) % ncat, category_ = ci ? categories_[static_cast<size_t>(ci - 1)] : "", refreshed_ = {};
	}
	ImGui::TextDisabled("LB");
	ImGui::SameLine();
	for (Tab t : kTabs) {
		const bool active = t == tab_;
		const std::string label = std::format("{} {}", tab_name(t), count(torrents_, t));
		if (active)
			ImGui::PushStyleColor(ImGuiCol_Button, kAccent);
		if (ImGui::Button(label.c_str()))
			tab_ = t, refreshed_ = {};
		if (active)
			ImGui::PopStyleColor();
		ImGui::SameLine();
	}
	ImGui::TextDisabled("RB");
	ImGui::TextDisabled("LT/RT");
	ImGui::SameLine();
	ImGui::Text("Category: %s", category_.empty() ? "All" : category_.c_str());
	ImGui::Spacing();

	if (rows_.empty()) {
		ImGui::Spacing();
		ImGui::TextColored(kDim, torrents_.empty() ? "No torrents yet. Press START to add one: browse for a .torrent file,\n"
													 "type a magnet link, or open the WebUI from a PC (START > About)."
												   : "No torrents here.");
		return;
	}
	ImGui::BeginChild("list", ImVec2(0, 0), ImGuiChildFlags_NavFlattened);
	const float row_h = ImGui::GetTextLineHeight() * 2.0f + ImGui::GetStyle().FramePadding.y * 2.0f + 8;
	for (const auto &r : rows_) {
		ImGui::PushID(r.id.c_str());
		const ImVec2 start = ImGui::GetCursorScreenPos();
		const float w = ImGui::GetContentRegionAvail().x;
		const bool sel = r.id == selected_;
		if (ImGui::Selectable("##row", sel, ImGuiSelectableFlags_None, ImVec2(w, row_h)))
			selected_ = r.id, screen_ = Screen::details, details_page_ = 0;
		if (ImGui::IsItemFocused()) {
			selected_ = r.id;
			if (!popup && pressed(ImGuiKey_GamepadFaceLeft)) {
				auto it = std::find_if(torrents_.begin(), torrents_.end(), [&](const auto &t) { return t.id == r.id; });
				if (it != torrents_.end() && state_is_stopped(it->state)) {
					app_.session().start_torrents({ r.id });
					toast("Started: " + r.name);
				} else {
					app_.session().stop_torrents({ r.id });
					toast("Stopped: " + r.name);
				}
				refreshed_ = {};
			}
			if (!popup && pressed(ImGuiKey_GamepadFaceUp))
				open_actions_ = true;
		}
		auto *dl = ImGui::GetWindowDrawList();
		const float pad = 10;
		const float line = ImGui::GetTextLineHeight();
		// Line 1: state icon, name, size.
		dl->AddText(ImVec2(start.x + pad, start.y + pad), ImGui::GetColorU32(kind_color(r.kind)), kind_icon(r.kind));
		const float name_x = start.x + pad + 34;
		const std::string size_text = r.size;
		const float size_w = ImGui::CalcTextSize(size_text.c_str()).x;
		dl->PushClipRect(ImVec2(name_x, start.y), ImVec2(start.x + w - size_w - 2 * pad, start.y + row_h), true);
		dl->AddText(ImVec2(name_x, start.y + pad), ImGui::GetColorU32(ImGuiCol_Text), r.name.c_str());
		dl->PopClipRect();
		dl->AddText(ImVec2(start.x + w - size_w - pad, start.y + pad), ImGui::GetColorU32(kDim), size_text.c_str());
		// Line 2: progress bar, state, speeds, ETA, ratio.
		const float y2 = start.y + pad + line + 6;
		const float bar_w = 260;
		dl->AddRectFilled(ImVec2(name_x, y2 + 4), ImVec2(name_x + bar_w, y2 + line - 2), IM_COL32(40, 50, 60, 255), 3);
		dl->AddRectFilled(ImVec2(name_x, y2 + 4), ImVec2(name_x + bar_w * static_cast<float>(r.progress), y2 + line - 2),
			ImGui::GetColorU32(kind_color(r.kind)), 3);
		const std::string pct = std::format("{:.1f}%", r.progress * 100);
		dl->AddText(ImVec2(name_x + bar_w + 10, y2), ImGui::GetColorU32(ImGuiCol_Text), pct.c_str());
		std::string info = r.state_text;
		if (!r.speeds.empty())
			info += "   " + r.speeds;
		if (!r.eta.empty())
			info += "   ETA " + r.eta;
		info += "   Ratio " + r.ratio;
		if (!r.category.empty())
			info += "   [" + r.category + "]";
		dl->AddText(ImVec2(name_x + bar_w + 90, y2), ImGui::GetColorU32(kDim), info.c_str());
		ImGui::PopID();
	}
	ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------------------------
// Details

void ConsoleUi::draw_details()
{
	auto t = app_.session().torrent(selected_);
	if (!t) {
		screen_ = Screen::transfers;
		return;
	}
	const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
	static const char *pages[] = { "General", "Files", "Trackers", "Peers" };
	if (!popup) {
		if (pressed(ImGuiKey_GamepadL1))
			details_page_ = (details_page_ + 3) % 4;
		if (pressed(ImGuiKey_GamepadR1))
			details_page_ = (details_page_ + 1) % 4;
		if (pressed(ImGuiKey_GamepadFaceUp))
			open_actions_ = true;
		if (pressed(ImGuiKey_GamepadFaceLeft)) {
			if (state_is_stopped(t->state))
				app_.session().start_torrents({ t->id });
			else
				app_.session().stop_torrents({ t->id });
		}
	}
	ImGui::TextUnformatted(t->name.c_str());
	ImGui::ProgressBar(static_cast<float>(t->progress), ImVec2(-1, 0),
		std::format("{:.1f}%  {}", t->progress * 100, state_text(t->state)).c_str());
	ImGui::TextDisabled("LB");
	ImGui::SameLine();
	for (int i = 0; i < 4; i++) {
		if (i == details_page_)
			ImGui::PushStyleColor(ImGuiCol_Button, kAccent);
		if (ImGui::Button(pages[i]))
			details_page_ = i;
		if (i == details_page_)
			ImGui::PopStyleColor();
		ImGui::SameLine();
	}
	ImGui::TextDisabled("RB");
	ImGui::Separator();
	ImGui::BeginChild("page", ImVec2(0, 0), ImGuiChildFlags_NavFlattened);
	if (details_page_ == 0) {
		auto field = [](const char *k, const std::string &v) {
			ImGui::TextDisabled("%s", k);
			ImGui::SameLine(260);
			ImGui::TextWrapped("%s", v.c_str());
		};
		field("Size", bytes(t->size) + (t->size != t->total_size ? " of " + bytes(t->total_size) : ""));
		field("Downloaded", bytes(t->downloaded) + "  (" + bytes(t->downloaded_session) + " this session)");
		field("Uploaded", bytes(t->uploaded) + "  (" + bytes(t->uploaded_session) + " this session)");
		field("Speeds", "Down " + speed(t->dlspeed) + "   Up " + speed(t->upspeed));
		field("Limits", "Down " + (t->dl_limit > 0 ? speed(t->dl_limit) : std::string("inf")) + "   Up " +
				(t->up_limit > 0 ? speed(t->up_limit) : std::string("inf")));
		field("ETA", duration(t->eta));
		field("Ratio", t->ratio < 0 ? "inf" : std::format("{:.3f}", t->ratio));
		field("Peers", std::format("{} seeds ({} in swarm), {} leechers ({} in swarm)", t->num_seeds, t->num_complete,
						   t->num_leechs, t->num_incomplete));
		field("Availability", t->availability < 0 ? "-" : std::format("{:.2f}", t->availability));
		field("Save path", t->save_path);
		field("Category", t->category.empty() ? "-" : t->category);
		std::string tags;
		for (const auto &tag : t->tags)
			tags += (tags.empty() ? "" : ", ") + tag;
		field("Tags", tags.empty() ? "-" : tags);
		field("Pieces", std::format("{} x {} (have {})", t->pieces_num, bytes(t->piece_size), t->pieces_have));
		field("Info hash v1", t->infohash_v1.empty() ? "-" : t->infohash_v1);
		field("Info hash v2", t->infohash_v2.empty() ? "-" : t->infohash_v2);
		field("Options", std::string(t->seq_dl ? "Sequential  " : "") + (t->f_l_piece_prio ? "First/last pieces first  " : "") +
				(t->super_seeding ? "Super seeding  " : "") + (t->auto_tmm ? "Automatic management" : ""));
		if (!t->comment.empty())
			field("Comment", t->comment);
		if (!t->error.empty())
			field("Error", t->error);
	} else if (details_page_ == 1) {
		const auto files = app_.session().files(t->id);
		if (files.empty())
			ImGui::TextColored(kDim, "No metadata yet: the file list appears once peers send it.");
		for (const auto &f : files) {
			ImGui::PushID(f.index);
			const std::string label = std::format("{:<16} {:>5.1f}%  {:>10}   {}", priority_name(f.priority),
				f.progress * 100, bytes(f.size), f.name);
			if (ImGui::Selectable(label.c_str(), false)) {
				app_.session().set_file_priority(t->id, { f.index }, next_priority(f.priority));
			}
			if (!f.disk_name.empty() && ImGui::IsItemFocused())
				ImGui::SetTooltip("Stored as %s (the drive's name limit)", f.disk_name.c_str());
			ImGui::PopID();
		}
	} else if (details_page_ == 2) {
		for (const auto &tr : app_.session().trackers(t->id)) {
			static const char *status[] = { "Disabled", "Not contacted", "Working", "Updating", "Not working" };
			ImGui::Text("%s", tr.url.c_str());
			ImGui::SameLine();
			ImGui::TextColored(tr.status == 2 ? kGood : tr.status == 4 ? kBad : kDim, "  %s%s%s", status[std::clamp(tr.status, 0, 4)],
				tr.msg.empty() ? "" : ": ", tr.msg.c_str());
		}
		const auto seeds = app_.session().web_seeds(t->id);
		for (const auto &u : seeds)
			ImGui::Text("Web seed: %s", u.c_str());
		if (ImGui::Button("Add a tracker"))
			prompt("Tracker URL", "", [this, id = t->id](const std::string &url) {
				if (!url.empty())
					app_.session().add_trackers(id, { url });
			});
	} else {
		const auto peers = app_.session().peers(t->id);
		if (peers.empty())
			ImGui::TextColored(kDim, "Not connected to any peers.");
		for (const auto &p : peers)
			ImGui::Text("%-21s %-24.24s %5.1f%%  D %-12s U %-12s %s", (p.ip + ":" + std::to_string(p.port)).c_str(),
				p.client.c_str(), p.progress * 100, speed(p.dl_speed).c_str(), speed(p.up_speed).c_str(), p.flags.c_str());
		if (ImGui::Button("Add a peer"))
			prompt("Peer (address:port)", "", [this, id = t->id](const std::string &peer) {
				if (!peer.empty())
					app_.session().add_peers({ id }, { peer });
			});
	}
	ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------------------------
// Adding torrents: the file browser

void ConsoleUi::draw_add_browse()
{
	const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
	if (browse_dir_.empty()) {
		ImGui::TextUnformatted(browse_for_folder_ ? "Choose a folder:" : "Choose a drive:");
		for (const auto &r : roots())
			if (ImGui::Selectable(r.c_str()))
				browse_dir_ = r;
		return;
	}
	if (!popup && pressed(ImGuiKey_GamepadFaceUp))
		browse_dir_ = parent_of(browse_dir_);
	ImGui::Text("%s", browse_dir_.c_str());
	if (browse_for_folder_) {
		ImGui::SameLine();
		if (ImGui::Button("Use this folder")) {
			auto done = browse_done_;
			screen_ = Screen::transfers;
			if (done)
				done(browse_dir_);
		}
	}
	ImGui::Separator();
	std::vector<std::pair<std::string, bool>> entries; // name, is_dir
	std::error_code ec;
	for (const auto &e : stdfs::directory_iterator(browse_dir_, ec)) {
		const bool dir = e.is_directory(ec);
		const std::string name = e.path().filename().string();
		if (dir || (!browse_for_folder_ && (name.ends_with(".torrent") || name.ends_with(".magnet"))))
			entries.emplace_back(name, dir);
	}
	std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) {
		return a.second != b.second ? a.second : a.first < b.first;
	});
	ImGui::BeginChild("entries", ImVec2(0, 0), ImGuiChildFlags_NavFlattened);
	if (ImGui::Selectable(".. (up)"))
		browse_dir_ = parent_of(browse_dir_);
	for (const auto &[name, dir] : entries) {
		if (!ImGui::Selectable((dir ? "[" + name + "]" : name).c_str()))
			continue;
		const std::string path = join(browse_dir_, name);
		if (dir) {
			browse_dir_ = path;
		} else {
			AddParams p;
			if (name.ends_with(".magnet")) {
				std::ifstream in(path);
				std::getline(in, p.source);
			} else {
				p.source = path;
			}
			std::string error;
			const auto id = app_.session().add(p, &error);
			if (id)
				toast("Added " + name), screen_ = Screen::transfers;
			else
				toast(error, true);
		}
	}
	if (entries.empty())
		ImGui::TextColored(kDim, browse_for_folder_ ? "No folders here." : "No .torrent files here.");
	ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------------------------
// RSS

void ConsoleUi::draw_rss()
{
	const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
	auto &m = app_.rss();
	const bool processing = app_.prefs().value<bool>("rss_processing_enabled");
	const bool auto_dl = app_.prefs().value<bool>("rss_auto_downloading_enabled");
	if (ImGui::Checkbox("Fetch feeds", const_cast<bool *>(&processing)))
		app_.prefs().set({ { "rss_processing_enabled", !app_.prefs().value<bool>("rss_processing_enabled") } });
	ImGui::SameLine();
	if (ImGui::Checkbox("Download matching torrents automatically", const_cast<bool *>(&auto_dl)))
		app_.prefs().set({ { "rss_auto_downloading_enabled", !app_.prefs().value<bool>("rss_auto_downloading_enabled") } });
	if (!popup && pressed(ImGuiKey_GamepadFaceUp))
		prompt("Feed URL", "https://", [this](const std::string &url) {
			std::string err;
			if (!app_.rss().add_feed(url, "", 0, &err))
				toast(err, true);
		});
	ImGui::Separator();
	const auto feeds = m.feeds();
	if (feeds.empty())
		ImGui::TextColored(kDim, "No feeds. Press Y to add one (or add them in the WebUI's RSS tab, where the\n"
								 "download rules are edited too).");
	for (const auto &f : feeds) {
		const std::string label = std::format("{}{}   {} unread / {}{}", f.title.empty() ? f.path : f.title,
			f.loading ? "  (updating)" : "", f.unread, f.total, f.has_error ? "   - error" : "");
		if (ImGui::Selectable(label.c_str()))
			rss_feed_ = f.path, screen_ = Screen::rss_articles;
		if (ImGui::IsItemFocused() && !popup && pressed(ImGuiKey_GamepadFaceLeft)) {
			std::string err;
			m.refresh_item(f.path, &err);
		}
	}
	ImGui::Separator();
	const auto rules = m.rules();
	ImGui::TextDisabled("%zu download rule%s", rules.size(), rules.size() == 1 ? "" : "s");
	for (const auto &[name, r] : rules)
		ImGui::BulletText("%s%s: %s", name.c_str(), r.enabled ? "" : " (off)", r.must_contain.empty() ? "anything" : r.must_contain.c_str());
}

void ConsoleUi::draw_rss_articles()
{
	ImGui::TextUnformatted(rss_feed_.c_str());
	ImGui::Separator();
	auto articles = app_.rss().articles(rss_feed_);
	ImGui::BeginChild("articles", ImVec2(0, 0), ImGuiChildFlags_NavFlattened);
	for (const auto &a : articles) {
		ImGui::PushID(a.id.c_str());
		if (!a.is_read)
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
		else
			ImGui::PushStyleColor(ImGuiCol_Text, kDim);
		const bool chosen = ImGui::Selectable(a.title.c_str());
		ImGui::PopStyleColor();
		if (chosen) {
			if (a.torrent_url.empty()) {
				toast("This article has no torrent", true);
			} else {
				AddParams p;
				p.source = a.torrent_url;
				std::string error;
				if (app_.session().add(p, &error))
					toast("Adding " + a.title);
				else
					toast(error, true);
				std::string err;
				app_.rss().mark_as_read(rss_feed_, a.id, &err);
			}
		}
		ImGui::PopID();
	}
	ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------------------------
// Torrent creator

void ConsoleUi::draw_creator()
{
	ImGui::TextWrapped("Make a .torrent of a file or folder on the console. It's saved in %s/created, and seeded from "
					   "where it is if you choose.",
		app_.options().data_dir.c_str());
	ImGui::Spacing();
	if (ImGui::Button("Source"))
		browse_for_folder_ = true, browse_dir_.clear(), screen_ = Screen::add_browse,
		browse_done_ = [this](const std::string &dir) { creator_source_ = dir, screen_ = Screen::creator; };
	ImGui::SameLine();
	ImGui::Text("%s", creator_source_.empty() ? "(choose a folder)" : creator_source_.c_str());
	if (ImGui::Button("Trackers"))
		prompt("Tracker URLs (separate with spaces)", creator_trackers_, [this](const std::string &t) { creator_trackers_ = t; });
	ImGui::SameLine();
	ImGui::Text("%s", creator_trackers_.empty() ? "(none: DHT only)" : creator_trackers_.c_str());
	ImGui::Checkbox("Private torrent", &creator_private_);
	ImGui::Checkbox("Start seeding it", &creator_seed_);
	ImGui::Spacing();
	if (ImGui::Button("Create", ImVec2(220, 0))) {
		if (creator_source_.empty()) {
			toast("Choose a source folder first", true);
		} else {
			CreatorParams p;
			p.source_path = creator_source_;
			p.is_private = creator_private_;
			p.start_seeding = creator_seed_;
			std::vector<std::string> tier;
			std::stringstream ss(creator_trackers_);
			std::string url;
			while (ss >> url)
				tier.push_back(url);
			if (!tier.empty())
				p.trackers.push_back(tier);
			if (auto id = app_.creator().add(p))
				creator_task_ = *id;
		}
	}
	if (!creator_task_.empty())
		if (auto task = app_.creator().task(creator_task_)) {
			ImGui::Spacing();
			if (task->status == "Running" || task->status == "Queued")
				ImGui::ProgressBar(static_cast<float>(task->progress / 100), ImVec2(-1, 0), "Hashing pieces...");
			else if (task->status == "Finished")
				ImGui::TextColored(kGood, "Created %s", task->torrent_file_path.c_str());
			else
				ImGui::TextColored(kBad, "Failed: %s", task->error.c_str());
		}
}

// ---------------------------------------------------------------------------------------------------------------
// Settings: the preferences a console user is most likely to change; the WebUI has all of them.

void ConsoleUi::draw_settings()
{
	auto &prefs = app_.prefs();
	const nlohmann::json p = prefs.all();
	auto toggle = [&](const char *label, const char *key) {
		bool v = p.value(key, false);
		if (ImGui::Checkbox(label, &v))
			prefs.set({ { key, v } });
	};
	auto number = [&](const char *label, const char *key, int step, int lo, int hi, const char *unit) {
		int v = p.value(key, 0);
		ImGui::Text("%s", label);
		ImGui::SameLine(420);
		ImGui::PushID(key);
		if (ImGui::Button("-"))
			v = std::max(lo, v - step), prefs.set({ { key, v } });
		ImGui::SameLine();
		ImGui::Text("%8d %s", v, unit);
		ImGui::SameLine();
		if (ImGui::Button("+"))
			v = std::min(hi, v + step), prefs.set({ { key, v } });
		ImGui::PopID();
	};
	auto speed_limit = [&](const char *label, const char *key) {
		const int v = p.value(key, 0);
		ImGui::Text("%s", label);
		ImGui::SameLine(420);
		ImGui::PushID(key);
		const int kib = v / 1024;
		if (ImGui::Button("-"))
			prefs.set({ { key, std::max(0, (kib >= 1024 ? kib - 512 : kib - 64)) * 1024 } });
		ImGui::SameLine();
		ImGui::Text("%12s", v == 0 ? "Unlimited" : speed(v).c_str());
		ImGui::SameLine();
		if (ImGui::Button("+"))
			prefs.set({ { key, (kib >= 1024 ? kib + 512 : kib + 64) * 1024 } });
		ImGui::PopID();
	};
	ImGui::BeginChild("settings", ImVec2(0, 0), ImGuiChildFlags_NavFlattened);
	ImGui::SeparatorText("Downloads");
	ImGui::Text("Save to");
	ImGui::SameLine(420);
	if (ImGui::Button(p.value("save_path", std::string()).c_str()))
		browse_for_folder_ = true, browse_dir_.clear(), screen_ = Screen::add_browse,
		browse_done_ = [this](const std::string &dir) { app_.prefs().set({ { "save_path", dir } }); toast("Downloads go to " + dir); };
	toggle("Add torrents stopped", "add_stopped_enabled");
	toggle("Keep incomplete torrents in a separate folder", "temp_path_enabled");
	ImGui::Text("Watched folder");
	ImGui::SameLine(420);
	{
		std::string watched;
		if (p.contains("scan_dirs") && p["scan_dirs"].is_object() && !p["scan_dirs"].empty())
			watched = p["scan_dirs"].begin().key();
		if (ImGui::Button(watched.empty() ? "(none)" : watched.c_str()))
			browse_for_folder_ = true, browse_dir_.clear(), screen_ = Screen::add_browse,
			browse_done_ = [this](const std::string &dir) {
				app_.prefs().set({ { "scan_dirs", { { dir, 1 } } } });
				toast(".torrent files put in " + dir + " are added automatically");
			};
		if (!watched.empty()) {
			ImGui::SameLine();
			if (ImGui::Button("Stop watching"))
				prefs.set({ { "scan_dirs", nlohmann::json::object() } });
		}
	}
	ImGui::SeparatorText("Speed");
	speed_limit("Download limit", "dl_limit");
	speed_limit("Upload limit", "up_limit");
	speed_limit("Alternative download limit", "alt_dl_limit");
	speed_limit("Alternative upload limit", "alt_up_limit");
	{
		bool alt = app_.session().alt_speed();
		if (ImGui::Checkbox("Use the alternative limits now", &alt))
			app_.session().set_alt_speed(alt);
	}
	toggle("Switch to the alternative limits on a schedule (set the times in the WebUI)", "scheduler_enabled");
	ImGui::SeparatorText("Connection");
	number("Listening port", "listen_port", 1, 1024, 65535, "");
	number("Connections in all", "max_connec", 10, 20, 200, "");
	number("Connections per torrent", "max_connec_per_torrent", 5, 5, 150, "");
	toggle("Forward the port with UPnP / NAT-PMP", "upnp");
	ImGui::SeparatorText("BitTorrent");
	toggle("DHT (find peers without trackers)", "dht");
	toggle("Peer exchange", "pex");
	if (Session::lsd_supported())
		toggle("Local peer discovery", "lsd");
	{
		const int enc = p.value("encryption", 0);
		static const char *names[] = { "Allow encryption", "Require encryption", "Disable encryption" };
		ImGui::Text("Encryption");
		ImGui::SameLine(420);
		if (ImGui::Button(names[std::clamp(enc, 0, 2)]))
			prefs.set({ { "encryption", (enc + 1) % 3 } });
	}
	toggle("Queue torrents", "queueing_enabled");
	number("Active downloads", "max_active_downloads", 1, 1, 20, "");
	number("Active uploads", "max_active_uploads", 1, 1, 20, "");
	number("Active torrents", "max_active_torrents", 1, 1, 40, "");
	toggle("Stop seeding at a ratio", "max_ratio_enabled");
	{
		const double r = p.value("max_ratio", 1.0);
		ImGui::Text("Ratio");
		ImGui::SameLine(420);
		if (ImGui::Button("-##ratio"))
			prefs.set({ { "max_ratio", std::max(0.0, r - 0.5) } });
		ImGui::SameLine();
		ImGui::Text("%6.1f", r < 0 ? 0.0 : r);
		ImGui::SameLine();
		if (ImGui::Button("+##ratio"))
			prefs.set({ { "max_ratio", std::max(0.0, r) + 0.5 } });
	}
	ImGui::SeparatorText("WebUI");
	ImGui::Text("Address");
	ImGui::SameLine(420);
	ImGui::TextUnformatted(webui_url(app_, address_).c_str());
	ImGui::Text("Username");
	ImGui::SameLine(420);
	if (ImGui::Button(p.value("web_ui_username", std::string("admin")).c_str()))
		prompt("WebUI username", p.value("web_ui_username", std::string("admin")),
			[this](const std::string &u) {
				if (!u.empty())
					app_.prefs().set({ { "web_ui_username", u } });
			});
	ImGui::Text("Password");
	ImGui::SameLine(420);
	if (ImGui::Button("Change..."))
		prompt("New WebUI password (6 characters or more)", "", [this](const std::string &pw) {
			if (pw.size() < 6) {
				toast("The password must be at least 6 characters", true);
				return;
			}
			app_.prefs().set({ { "web_ui_password_pbkdf2", webui::hash_password(pw) } });
			toast("WebUI password changed");
		});
	ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------------------------
// Log and About

void ConsoleUi::draw_log()
{
	const auto lines = platform::recent_log();
	ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_NavFlattened);
	for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
		const ImVec4 color = it->type == platform::LogType::critical ? kBad
			: it->type == platform::LogType::warning               ? kWarn
			: it->type == platform::LogType::info                  ? kDim
																   : ImVec4(1, 1, 1, 1);
		ImGui::PushStyleColor(ImGuiCol_Text, color);
		ImGui::TextWrapped("%s", it->message.c_str());
		ImGui::PopStyleColor();
	}
	ImGui::EndChild();
}

void ConsoleUi::draw_about()
{
	const std::string url = webui_url(app_, address_);
	const float text_w = ImGui::GetContentRegionAvail().x - 340;
	ImGui::BeginGroup();
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + text_w);
	ImGui::Text("xqbittorrent %s", std::string(client_version()).c_str());
	ImGui::PushStyleColor(ImGuiCol_Text, kDim);
	ImGui::TextWrapped("qBittorrent for the Xbox 360. Unofficial: not affiliated with the qBittorrent project.");
	ImGui::PopStyleColor();
	ImGui::Spacing();
	ImGui::Text("This console:  %s", address_.c_str());
	ImGui::Text("Listening for peers on port %d", app_.prefs().value<int>("listen_port"));
	ImGui::Spacing();
	if (!url.empty()) {
		ImGui::Text("WebUI:  %s", url.c_str());
		ImGui::Text("Username:  %s", app_.prefs().value<std::string>("web_ui_username").c_str());
		if (const std::string temp = app_.webui() ? app_.webui()->temporary_password() : ""; !temp.empty()) {
			ImGui::Text("Password:  ");
			ImGui::SameLine();
			ImGui::TextColored(kWarn, "%s", temp.c_str());
			ImGui::TextColored(kDim, "A new one each start until you set one (Settings > WebUI).");
		} else {
			ImGui::TextColored(kDim, "Password: the one you set.");
		}
		ImGui::PushStyleColor(ImGuiCol_Text, kDim);
		ImGui::TextWrapped("Phone apps (nzb360, qBitController) and the *arr apps connect as to qBittorrent with these "
						   "details.");
		ImGui::PopStyleColor();
	} else {
		ImGui::TextColored(kBad, "The WebUI isn't running (see the log).");
	}
	ImGui::Spacing();
	const auto mem = platform::memory();
	ImGui::TextColored(kDim, "Memory: %s used, %s free", bytes(mem.used_bytes).c_str(), bytes(mem.free_bytes).c_str());
	ImGui::TextColored(kDim, "libtorrent %s, Boost.Asio, wolfSSL, Dear ImGui, xsdk", LIBTORRENT_VERSION);
	ImGui::PopTextWrapPos();
	ImGui::EndGroup();
	if (!url.empty()) {
		ImGui::SameLine(text_w + 40);
		ImGui::BeginGroup();
		draw_qr(url, 300);
		ImGui::TextDisabled("Scan to open the WebUI");
		ImGui::EndGroup();
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Popups

void ConsoleUi::menu_popup()
{
	if (open_menu_)
		ImGui::OpenPopup("Menu"), open_menu_ = false;
	ImGui::SetNextWindowSize(ImVec2(520, 0));
	if (!ImGui::BeginPopupModal("Menu", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize))
		return;
	auto item = [&](const char *label) { return ImGui::Button(label, ImVec2(-1, 0)); };
	if (item("Add a .torrent file from a drive")) {
		browse_for_folder_ = false, browse_dir_.clear(), screen_ = Screen::add_browse;
		ImGui::CloseCurrentPopup();
	}
	if (item("Add a magnet link or URL")) {
		ImGui::CloseCurrentPopup();
		prompt("Magnet link, info hash or .torrent URL", "magnet:?xt=urn:btih:", [this](const std::string &text) {
			AddParams p;
			p.source = text;
			if (p.source.size() == 40 && p.source.find(':') == std::string::npos)
				p.source = "magnet:?xt=urn:btih:" + p.source;
			std::string error;
			if (app_.session().add(p, &error))
				toast("Added");
			else
				toast(error, true);
		});
	}
	if (item("Start all"))
		app_.session().start_torrents({ "all" }), ImGui::CloseCurrentPopup();
	if (item("Stop all"))
		app_.session().stop_torrents({ "all" }), ImGui::CloseCurrentPopup();
	if (item(app_.session().alt_speed() ? "Normal speed limits" : "Alternative speed limits"))
		app_.session().set_alt_speed(!app_.session().alt_speed()), ImGui::CloseCurrentPopup();
	ImGui::Separator();
	const std::pair<const char *, Screen> screens[] = { { "Transfers", Screen::transfers }, { "RSS", Screen::rss },
		{ "Create a torrent", Screen::creator }, { "Settings", Screen::settings }, { "Log", Screen::log },
		{ "About / WebUI address", Screen::about } };
	for (const auto &[label, s] : screens)
		if (item(label))
			screen_ = s, ImGui::CloseCurrentPopup();
	ImGui::Separator();
	if (item("Quit xqbittorrent"))
		want_quit_ = true, ImGui::CloseCurrentPopup();
	if (item("Close (B)") || pressed(ImGuiKey_GamepadFaceRight))
		ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

void ConsoleUi::actions_popup()
{
	if (open_actions_)
		ImGui::OpenPopup("Actions"), open_actions_ = false;
	ImGui::SetNextWindowSize(ImVec2(560, 0));
	if (!ImGui::BeginPopupModal("Actions", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize))
		return;
	auto t = app_.session().torrent(selected_);
	if (!t) {
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}
	Session &s = app_.session();
	const std::string id = t->id;
	ImGui::TextWrapped("%s", t->name.c_str());
	ImGui::Separator();
	auto item = [&](const std::string &label) { return ImGui::Button(label.c_str(), ImVec2(-1, 0)); };
	const bool stopped = state_is_stopped(t->state);
	if (item(stopped ? "Start" : "Stop"))
		stopped ? s.start_torrents({ id }) : s.stop_torrents({ id }), ImGui::CloseCurrentPopup();
	if (item(t->force_start ? "Stop forcing" : "Force start"))
		s.force_start({ id }, !t->force_start), ImGui::CloseCurrentPopup();
	if (item("Remove")) {
		ImGui::CloseCurrentPopup();
		confirm("Remove \"" + t->name + "\" from the list? The files stay.", [this, id] { app_.session().remove({ id }, false); });
	}
	if (item("Remove and delete the files")) {
		ImGui::CloseCurrentPopup();
		confirm("Remove \"" + t->name + "\" and DELETE its files?", [this, id] { app_.session().remove({ id }, true); });
	}
	if (item("Force recheck"))
		s.recheck({ id }), ImGui::CloseCurrentPopup();
	if (item("Force reannounce"))
		s.reannounce({ id }), ImGui::CloseCurrentPopup();
	if (item("Category: " + (t->category.empty() ? std::string("none") : t->category))) {
		ImGui::CloseCurrentPopup();
		std::vector<std::string> opts = { "(none)" };
		for (const auto &c : categories_)
			opts.push_back(c);
		opts.push_back("New category...");
		choose("Category", opts, [this, id, n = opts.size()](int i) {
			if (i == 0)
				app_.session().set_category({ id }, "");
			else if (static_cast<size_t>(i) == n - 1)
				prompt("New category", "", [this, id](const std::string &name) {
					std::string err;
					if (!name.empty() && app_.session().create_category(name, {}, &err))
						app_.session().set_category({ id }, name);
					else if (!name.empty())
						toast(err, true);
				});
			else
				app_.session().set_category({ id }, categories_[static_cast<size_t>(i - 1)]);
		});
	}
	{
		std::string tags;
		for (const auto &tag : t->tags)
			tags += (tags.empty() ? "" : ", ") + tag;
		if (item("Tags: " + (tags.empty() ? std::string("none") : tags))) {
			ImGui::CloseCurrentPopup();
			prompt("Tags (comma-separated)", tags, [this, id](const std::string &text) {
				std::set<std::string> set;
				std::stringstream ss(text);
				std::string tag;
				while (std::getline(ss, tag, ',')) {
					tag.erase(0, tag.find_first_not_of(' '));
					tag.erase(tag.find_last_not_of(' ') + 1);
					if (!tag.empty())
						set.insert(tag);
				}
				app_.session().set_tags({ id }, set);
			});
		}
	}
	if (item("Move to another folder...")) {
		ImGui::CloseCurrentPopup();
		browse_for_folder_ = true, browse_dir_.clear(), screen_ = Screen::add_browse;
		browse_done_ = [this, id](const std::string &dir) {
			std::string err;
			if (app_.session().set_location({ id }, dir, &err))
				toast("Moving to " + dir);
			else
				toast(err, true);
		};
	}
	if (item(std::string(t->seq_dl ? "[x]" : "[ ]") + " Download in order"))
		s.toggle_sequential({ id }), ImGui::CloseCurrentPopup();
	if (item(std::string(t->f_l_piece_prio ? "[x]" : "[ ]") + " First and last pieces first"))
		s.toggle_first_last_piece({ id }), ImGui::CloseCurrentPopup();
	if (item(std::string(t->super_seeding ? "[x]" : "[ ]") + " Super seeding"))
		s.set_super_seeding({ id }, !t->super_seeding), ImGui::CloseCurrentPopup();
	if (item("Download limit: " + (t->dl_limit > 0 ? speed(t->dl_limit) : std::string("none")))) {
		ImGui::CloseCurrentPopup();
		choose("Download limit", { "None", "100 KiB/s", "500 KiB/s", "1 MiB/s", "2 MiB/s", "5 MiB/s" }, [this, id](int i) {
			static const int64_t v[] = { 0, 100 << 10, 500 << 10, 1 << 20, 2 << 20, 5 << 20 };
			app_.session().set_download_limit({ id }, v[i]);
		});
	}
	if (item("Upload limit: " + (t->up_limit > 0 ? speed(t->up_limit) : std::string("none")))) {
		ImGui::CloseCurrentPopup();
		choose("Upload limit", { "None", "50 KiB/s", "100 KiB/s", "500 KiB/s", "1 MiB/s", "2 MiB/s" }, [this, id](int i) {
			static const int64_t v[] = { 0, 50 << 10, 100 << 10, 500 << 10, 1 << 20, 2 << 20 };
			app_.session().set_upload_limit({ id }, v[i]);
		});
	}
	if (item("Queue: move to the top"))
		s.queue_top({ id }), ImGui::CloseCurrentPopup();
	if (item("Queue: move to the bottom"))
		s.queue_bottom({ id }), ImGui::CloseCurrentPopup();
	if (item("Rename...")) {
		ImGui::CloseCurrentPopup();
		prompt("Name", t->name, [this, id](const std::string &name) {
			if (!name.empty())
				app_.session().rename(id, name);
		});
	}
	if (item("Close (B)") || pressed(ImGuiKey_GamepadFaceRight))
		ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

void ConsoleUi::confirm_popup()
{
	if (open_confirm_)
		ImGui::OpenPopup("Are you sure?"), open_confirm_ = false;
	if (!ImGui::BeginPopupModal("Are you sure?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;
	ImGui::TextWrapped("%s", confirm_text_.c_str());
	ImGui::Spacing();
	if (ImGui::Button("Yes", ImVec2(160, 0))) {
		auto yes = confirm_yes_;
		ImGui::CloseCurrentPopup();
		if (yes)
			yes();
	}
	ImGui::SameLine();
	if (ImGui::Button("No", ImVec2(160, 0)) || pressed(ImGuiKey_GamepadFaceRight))
		ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

void ConsoleUi::text_popup()
{
	if (open_text_)
		ImGui::OpenPopup("Enter text"), open_text_ = false;
	ImGui::SetNextWindowSize(ImVec2(900, 0));
	if (!ImGui::BeginPopupModal("Enter text", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize))
		return;
	ImGui::TextUnformatted(text_title_.c_str());
	ImGui::SetNextItemWidth(-1);
	// On the console, activating the field opens XAM's keyboard (imgui-xenon's backend).
	if (ImGui::IsWindowAppearing())
		ImGui::SetKeyboardFocusHere();
	const bool enter = ImGui::InputText("##text", text_buf_, sizeof text_buf_, ImGuiInputTextFlags_EnterReturnsTrue);
	ImGui::TextDisabled("Press A on the field to type with the on-screen keyboard.");
	if (ImGui::Button("OK", ImVec2(160, 0)) || enter) {
		auto done = text_done_;
		const std::string text = text_buf_;
		ImGui::CloseCurrentPopup();
		if (done)
			done(text);
	}
	ImGui::SameLine();
	if (ImGui::Button("Cancel", ImVec2(160, 0)) || pressed(ImGuiKey_GamepadFaceRight))
		ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

void ConsoleUi::choice_popup()
{
	if (open_choice_)
		ImGui::OpenPopup("Choose"), open_choice_ = false;
	ImGui::SetNextWindowSize(ImVec2(480, 0));
	if (!ImGui::BeginPopupModal("Choose", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize))
		return;
	ImGui::TextUnformatted(choice_title_.c_str());
	ImGui::Separator();
	for (size_t i = 0; i < choice_options_.size(); i++)
		if (ImGui::Button(choice_options_[i].c_str(), ImVec2(-1, 0))) {
			auto done = choice_done_;
			ImGui::CloseCurrentPopup();
			if (done)
				done(static_cast<int>(i));
		}
	if (ImGui::Button("Cancel", ImVec2(-1, 0)) || pressed(ImGuiKey_GamepadFaceRight))
		ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

} // namespace xqb::ui
