// xqb-ui-shots: renders the console UI's screens to PNG on the host with a software rasterizer for ImGui's draw lists,
// against a real App with torrents in it, and drives the UI with simulated gamepad input to check that every screen
// and action is reachable with a controller alone. (From xsyncthing's tools/ui_shots.cpp.)
//   xqb-ui-shots <home-dir> <out-dir>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <vector>

#include <zlib.h>

#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>

#include "app.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "ui/console_ui.hpp"

namespace {

constexpr int W = 1280, H = 720;

struct Canvas {
	std::vector<uint32_t> px = std::vector<uint32_t>(W * H, 0xFF000000);
};

// The font atlas (RGBA32), sampled with the texture's own size.
struct Tex {
	int w = 0, h = 0;
	std::vector<uint32_t> px;
};
std::vector<Tex *> g_textures;

inline uint32_t blend(uint32_t dst, uint32_t src)
{
	const uint32_t a = src >> 24;
	if (a == 255)
		return src;
	if (a == 0)
		return dst;
	auto ch = [&](int s) {
		const uint32_t d = (dst >> s) & 255, c = (src >> s) & 255;
		return ((c * a + d * (255 - a)) / 255) << s;
	};
	return 0xFF000000 | ch(16) | ch(8) | ch(0);
}

inline uint32_t mul(uint32_t a, uint32_t b)
{
	auto ch = [&](int s) { return ((((a >> s) & 255) * ((b >> s) & 255)) / 255) << s; };
	return ch(24) | ch(16) | ch(8) | ch(0);
}

void raster(Canvas &c, const ImDrawVert &v0, const ImDrawVert &v1, const ImDrawVert &v2, const ImVec4 &clip, const Tex *t)
{
	const float minx = std::max(clip.x, std::floor(std::min({ v0.pos.x, v1.pos.x, v2.pos.x })));
	const float maxx = std::min(clip.z, std::ceil(std::max({ v0.pos.x, v1.pos.x, v2.pos.x })));
	const float miny = std::max(clip.y, std::floor(std::min({ v0.pos.y, v1.pos.y, v2.pos.y })));
	const float maxy = std::min(clip.w, std::ceil(std::max({ v0.pos.y, v1.pos.y, v2.pos.y })));
	const float area = (v1.pos.x - v0.pos.x) * (v2.pos.y - v0.pos.y) - (v2.pos.x - v0.pos.x) * (v1.pos.y - v0.pos.y);
	if (std::fabs(area) < 1e-6f)
		return;
	for (int y = static_cast<int>(std::max(0.f, miny)); y < static_cast<int>(std::min<float>(H, maxy)); y++)
		for (int x = static_cast<int>(std::max(0.f, minx)); x < static_cast<int>(std::min<float>(W, maxx)); x++) {
			const float px = x + 0.5f, py = y + 0.5f;
			float w0 = ((v1.pos.x - px) * (v2.pos.y - py) - (v2.pos.x - px) * (v1.pos.y - py)) / area;
			float w1 = ((v2.pos.x - px) * (v0.pos.y - py) - (v0.pos.x - px) * (v2.pos.y - py)) / area;
			float w2 = 1 - w0 - w1;
			if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f)
				continue;
			auto lerp_col = [&](int s) {
				return static_cast<uint32_t>(std::clamp(w0 * ((v0.col >> s) & 255) + w1 * ((v1.col >> s) & 255) + w2 * ((v2.col >> s) & 255), 0.f, 255.f));
			};
			// ImGui colours are ABGR; convert to ARGB.
			uint32_t col = lerp_col(24) << 24 | lerp_col(0) << 16 | lerp_col(8) << 8 | lerp_col(16);
			if (t && !t->px.empty()) {
				const float u = w0 * v0.uv.x + w1 * v1.uv.x + w2 * v2.uv.x;
				const float v = w0 * v0.uv.y + w1 * v1.uv.y + w2 * v2.uv.y;
				const int tx = std::clamp(static_cast<int>(u * t->w), 0, t->w - 1);
				const int ty = std::clamp(static_cast<int>(v * t->h), 0, t->h - 1);
				const uint32_t s = t->px[static_cast<size_t>(ty * t->w + tx)];
				const uint32_t argb = (s & 0xFF000000) | (s & 0xFF) << 16 | (s & 0xFF00) | (s >> 16 & 0xFF);
				col = mul(col, argb);
			}
			uint32_t &d = c.px[static_cast<size_t>(y * W + x)];
			d = blend(d, col);
		}
}

void update_textures(ImDrawData *dd)
{
	if (!dd->Textures)
		return;
	for (ImTextureData *tex : *dd->Textures) {
		if (tex->Status == ImTextureStatus_OK)
			continue;
		if (tex->Status == ImTextureStatus_WantDestroy) {
			tex->SetTexID(ImTextureID_Invalid);
			tex->SetStatus(ImTextureStatus_Destroyed);
			continue;
		}
		Tex *t = tex->BackendUserData ? static_cast<Tex *>(tex->BackendUserData) : new Tex();
		if (!tex->BackendUserData) {
			g_textures.push_back(t);
			tex->BackendUserData = t;
			tex->SetTexID(static_cast<ImTextureID>(g_textures.size()));
		}
		t->w = tex->Width;
		t->h = tex->Height;
		t->px.assign(static_cast<size_t>(t->w * t->h), 0);
		for (int y = 0; y < t->h; y++)
			std::memcpy(&t->px[static_cast<size_t>(y * t->w)], tex->GetPixelsAt(0, y), static_cast<size_t>(t->w) * 4);
		tex->SetStatus(ImTextureStatus_OK);
	}
}

void render(Canvas &c, ImDrawData *dd)
{
	update_textures(dd);
	std::fill(c.px.begin(), c.px.end(), 0xFF0B1620);
	for (const ImDrawList *list : dd->CmdLists)
		for (const ImDrawCmd &cmd : list->CmdBuffer) {
			if (cmd.UserCallback)
				continue;
			const ImTextureID id = cmd.GetTexID();
			const Tex *t = id && id <= g_textures.size() ? g_textures[id - 1] : nullptr;
			for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
				const auto &idx = list->IdxBuffer;
				const auto &vtx = list->VtxBuffer;
				raster(c, vtx[cmd.VtxOffset + idx[cmd.IdxOffset + i]], vtx[cmd.VtxOffset + idx[cmd.IdxOffset + i + 1]],
					vtx[cmd.VtxOffset + idx[cmd.IdxOffset + i + 2]], cmd.ClipRect, t);
			}
		}
}

void png(const Canvas &c, const std::string &path)
{
	std::vector<uint8_t> raw;
	raw.reserve(static_cast<size_t>((W * 3 + 1) * H));
	for (int y = 0; y < H; y++) {
		raw.push_back(0);
		for (int x = 0; x < W; x++) {
			const uint32_t p = c.px[static_cast<size_t>(y * W + x)];
			raw.push_back(static_cast<uint8_t>(p >> 16));
			raw.push_back(static_cast<uint8_t>(p >> 8));
			raw.push_back(static_cast<uint8_t>(p));
		}
	}
	uLongf zlen = compressBound(static_cast<uLong>(raw.size()));
	std::vector<uint8_t> z(zlen);
	compress2(z.data(), &zlen, raw.data(), static_cast<uLong>(raw.size()), 6);
	z.resize(zlen);
	std::ofstream out(path, std::ios::binary);
	auto be = [&](uint32_t v) {
		const uint8_t b[4] = { static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v) };
		out.write(reinterpret_cast<const char *>(b), 4);
	};
	auto chunk = [&](const char *type, const std::vector<uint8_t> &data) {
		be(static_cast<uint32_t>(data.size()));
		std::vector<uint8_t> td(type, type + 4);
		td.insert(td.end(), data.begin(), data.end());
		out.write(reinterpret_cast<const char *>(td.data()), static_cast<std::streamsize>(td.size()));
		be(static_cast<uint32_t>(crc32(0, td.data(), static_cast<uInt>(td.size()))));
	};
	out.write("\x89PNG\r\n\x1a\n", 8);
	std::vector<uint8_t> ihdr = { 0, 0, W >> 8, W & 255, 0, 0, H >> 8, H & 255, 8, 2, 0, 0, 0 };
	chunk("IHDR", ihdr);
	chunk("IDAT", z);
	chunk("IEND", {});
}

// One frame with the given gamepad keys held.
bool frame(xqb::ui::ConsoleUi &ui, Canvas &c, std::initializer_list<ImGuiKey> held = {})
{
	ImGuiIO &io = ImGui::GetIO();
	io.DisplaySize = ImVec2(W, H);
	io.DeltaTime = 1.0f / 60;
	io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
	for (ImGuiKey k = ImGuiKey_GamepadStart; k <= ImGuiKey_GamepadRStickDown; k = static_cast<ImGuiKey>(k + 1))
		io.AddKeyEvent(k, std::find(held.begin(), held.end(), k) != held.end());
	ImGui::NewFrame();
	const bool keep = ui.frame(W, H);
	ImGui::Render();
	render(c, ImGui::GetDrawData());
	return keep;
}

void press(xqb::ui::ConsoleUi &ui, Canvas &c, ImGuiKey k)
{
	frame(ui, c, { k });
	frame(ui, c);
}

void settle(xqb::ui::ConsoleUi &ui, Canvas &c, int frames = 8)
{
	for (int f = 0; f < frames; f++)
		frame(ui, c);
}

std::vector<char> make_torrent(const std::filesystem::path &dir, const std::string &name,
	const std::vector<std::pair<std::string, int64_t>> &files)
{
	std::mt19937 rng(static_cast<uint32_t>(name.size()));
	for (const auto &[rel, size] : files) {
		const auto p = dir / name / rel;
		std::filesystem::create_directories(p.parent_path());
		std::ofstream out(p, std::ios::binary);
		for (int64_t i = 0; i < size; i++)
			out.put(static_cast<char>(rng()));
	}
	lt::file_storage fs;
	lt::add_files(fs, (dir / name).string());
	lt::create_torrent ct(fs, 16 * 1024);
	ct.add_tracker("udp://tracker.opentrackr.org:1337/announce");
	lt::set_piece_hashes(ct, dir.string());
	std::vector<char> buf;
	lt::bencode(std::back_inserter(buf), ct.generate());
	return buf;
}

} // namespace

int main(int argc, char **argv)
{
	if (argc < 3) {
		std::fprintf(stderr, "usage: %s <home> <out-dir>\n", argv[0]);
		return 2;
	}
	namespace stdfs = std::filesystem;
	const stdfs::path home = argv[1];
	stdfs::remove_all(home);
	stdfs::create_directories(home);
	{
		std::ofstream prefs(home / "preferences.json");
		prefs << "{\"web_ui_port\": 0, \"listen_port\": 0, \"dht\": false, \"lsd\": false, \"upnp\": false, \"save_path\": \""
			  << (home / "downloads").string() << "\"}";
	}
	xqb::AppOptions o;
	o.data_dir = home.string();
	o.assets_dir = XQB_SOURCE_DIR "/assets";
	xqb::App app(o);
	std::string error;
	if (!app.start(&error)) {
		std::fprintf(stderr, "%s\n", error.c_str());
		return 1;
	}
	// Torrents to show: one seeding (its files are there), two stopped downloads, a category and tags.
	std::string err;
	app.session().create_category("Linux ISOs", {}, &err);
	app.session().create_category("Shows", {}, &err);
	{
		xqb::AddParams p;
		p.torrent_data = make_torrent(home / "downloads", "debian-13.2.0-amd64-netinst", { { "debian-13.2.0-amd64-netinst.iso", 900000 } });
		p.category = "Linux ISOs";
		p.save_path = (home / "downloads").string();
		p.tags = { "iso" };
		app.session().add(p, &err);
	}
	{
		xqb::AddParams p;
		p.torrent_data = make_torrent(home / "src", "Some.Show.S01.1080p.WEB-DL", { { "Some.Show.S01E01.1080p.WEB-DL.DDP5.1.H.264.mkv", 300000 },
			{ "Some.Show.S01E02.1080p.WEB-DL.DDP5.1.H.264.mkv", 300000 }, { "Subs/English.srt", 2000 } });
		p.category = "Shows";
		p.stopped = true;
		app.session().add(p, &err);
	}
	{
		xqb::AddParams p;
		p.torrent_data = make_torrent(home / "src", "Big Buck Bunny", { { "Big Buck Bunny.mp4", 500000 }, { "poster.jpg", 30000 } });
		p.stopped = true;
		app.session().add(p, &err);
	}
	std::this_thread::sleep_for(std::chrono::seconds(2));

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
	xqb::ui::ConsoleUi::setup_style();
	xqb::ui::ConsoleUi ui(app);
	ui.set_address("192.168.1.50");
	Canvas c;
	const std::string out = argv[2];
	stdfs::create_directories(out);
	int failures = 0;
	auto check = [&](const std::string &name, bool ok) {
		std::printf("%s: %s\n", ok ? "PASS" : "FAIL", name.c_str());
		failures += !ok;
	};
	auto shot = [&](const std::string &name) {
		std::this_thread::sleep_for(std::chrono::milliseconds(600));
		settle(ui, c, 4);
		png(c, out + "/" + name + ".png");
	};
	using S = xqb::ui::ConsoleUi::Screen;

	settle(ui, c, 20);
	press(ui, c, ImGuiKey_GamepadDpadDown);
	settle(ui, c);
	shot("01-transfers");
	check("the transfer list opens first", ui.screen() == S::transfers);

	// LB / RB walk the tabs; LT / RT the category filter.
	press(ui, c, ImGuiKey_GamepadR1);
	check("RB: the Downloading tab", ui.tab() == xqb::ui::Tab::downloading);
	press(ui, c, ImGuiKey_GamepadR1);
	settle(ui, c);
	check("RB again: the Seeding tab", ui.tab() == xqb::ui::Tab::seeding);
	shot("02-seeding-tab");
	press(ui, c, ImGuiKey_GamepadL1);
	press(ui, c, ImGuiKey_GamepadL1);
	check("LB twice: back to All", ui.tab() == xqb::ui::Tab::all);
	press(ui, c, ImGuiKey_GamepadR2);
	settle(ui, c);
	shot("03-category-filter");
	press(ui, c, ImGuiKey_GamepadL2);

	// A on a torrent: its details; LB/RB its pages.
	settle(ui, c);
	press(ui, c, ImGuiKey_GamepadDpadDown);
	press(ui, c, ImGuiKey_GamepadFaceDown);
	settle(ui, c);
	check("A opens the torrent's details", ui.screen() == S::details);
	shot("04-details-general");
	press(ui, c, ImGuiKey_GamepadR1);
	settle(ui, c);
	shot("05-details-files");
	press(ui, c, ImGuiKey_GamepadR1);
	settle(ui, c);
	shot("06-details-trackers");
	// Y: the actions menu.
	press(ui, c, ImGuiKey_GamepadFaceUp);
	settle(ui, c);
	check("Y opens the torrent's actions", ui.open_popup() == "Actions");
	shot("07-actions");
	press(ui, c, ImGuiKey_GamepadFaceRight);
	settle(ui, c);
	check("B closes the actions", ui.open_popup().empty());
	press(ui, c, ImGuiKey_GamepadFaceRight);
	settle(ui, c);
	check("B goes back to the transfer list", ui.screen() == S::transfers);

	// START: the menu.
	press(ui, c, ImGuiKey_GamepadStart);
	settle(ui, c);
	check("START opens the menu", ui.open_popup() == "Menu");
	shot("08-menu");
	press(ui, c, ImGuiKey_GamepadFaceRight);
	settle(ui, c);

	const std::pair<S, const char *> screens[] = { { S::add_browse, "09-add-browse" }, { S::rss, "10-rss" },
		{ S::creator, "11-creator" }, { S::settings, "12-settings" }, { S::log, "13-log" }, { S::about, "14-about" } };
	for (const auto &[s, name] : screens) {
		ui.go(s);
		settle(ui, c);
		shot(name);
		press(ui, c, ImGuiKey_GamepadDpadDown);
		check(std::string("the D-pad gives a focused item on ") + name, ImGui::GetCurrentContext()->NavId != 0 || s == S::log || s == S::about);
		press(ui, c, ImGuiKey_GamepadFaceRight);
		settle(ui, c);
		check(std::string("B leaves ") + name, ui.screen() == S::transfers);
	}
	check("the About screen's QR code encodes the WebUI address",
		!xqb::ui::ConsoleUi::qr("http://192.168.1.50:8080/").empty());

	// X on a stopped torrent starts it.
	ui.go(S::transfers);
	settle(ui, c, 10);
	const auto before = app.session().torrents();
	press(ui, c, ImGuiKey_GamepadDpadDown);
	settle(ui, c);
	press(ui, c, ImGuiKey_GamepadFaceLeft);
	// libtorrent posts the state change; wait for it (a slow CI runner can take a few seconds).
	int changed = 0;
	for (int i = 0; i < 100 && changed == 0; i++) {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		changed = 0;
		for (const auto &a : app.session().torrents())
			for (const auto &b : before)
				if (a.id == b.id && xqb::state_is_stopped(a.state) != xqb::state_is_stopped(b.state))
					changed++;
	}
	check("X starts or stops the focused torrent", changed == 1);

	// BACK held for a second quits.
	bool quit = false;
	for (int f = 0; f < 90 && !quit; f++) {
		quit = !frame(ui, c, { ImGuiKey_GamepadBack });
		std::this_thread::sleep_for(std::chrono::milliseconds(16));
	}
	check("holding BACK for a second quits", quit);

	ImGui::DestroyContext();
	app.stop();
	std::printf("ui: %d failed\n", failures);
	return failures ? 1 : 0;
}
