#include "core/fs_rules.hpp"

#include <cstdlib>
#include <format>

namespace xqb::fs {

namespace {

// FATX's character set: letters, digits, space and !#$%&'()-.@[]^_`{}~ (xsdk docs/HARDWARE.md; xenia's FATX code).
bool fatx_allowed(unsigned char c)
{
	if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
		return true;
	static constexpr std::string_view kExtra = " !#$%&'()-.@[]^_`{}~";
	return kExtra.find(static_cast<char>(c)) != std::string_view::npos;
}

uint32_t fnv1a(std::string_view s)
{
	uint32_t h = 2166136261u;
	for (unsigned char c : s)
		h = (h ^ c) * 16777619u;
	return h;
}

// Cuts s to at most n bytes without splitting a UTF-8 sequence.
std::string_view cut_utf8(std::string_view s, size_t n)
{
	if (s.size() <= n)
		return s;
	while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80)
		n--;
	return s.substr(0, n);
}

} // namespace

VolumeRules rules_named(std::string_view type)
{
	VolumeRules r;
	if (type == "fatx") {
		r.type = "fatx";
		r.max_name_bytes = 42;
		r.max_file_size = 0xFFFFFFFFLL;
		r.ascii_only = true;
	} else if (type == "fat32") {
		r.type = "fat32";
		r.max_name_bytes = 255;
		r.max_file_size = 0xFFFFFFFFLL;
		r.forbidden_chars = R"("*:<>?|)";
	} else if (type == "exfat") {
		r.type = "exfat";
		r.max_name_bytes = 255;
		r.forbidden_chars = R"("*:<>?|)";
	}
	return r;
}

#ifndef __XSDK__
VolumeRules rules_for(const std::string &)
{
	const char *forced = std::getenv("XQB_FS_RULES");
	return rules_named(forced ? forced : "posix");
}
#endif

std::string fit_component(std::string_view name, const VolumeRules &rules)
{
	std::string out;
	out.reserve(name.size());
	for (unsigned char c : name) {
		bool ok = c >= 0x20 && c != 0x7F && c != '/' && c != '\\' &&
			rules.forbidden_chars.find(static_cast<char>(c)) == std::string::npos;
		if (rules.ascii_only)
			ok = ok && fatx_allowed(c);
		out.push_back(ok ? static_cast<char>(c) : '_');
	}
	// FATX and FAT drop trailing dots and spaces; a name of only those would vanish.
	if (rules.type != "posix")
		while (!out.empty() && (out.back() == '.' || out.back() == ' '))
			out.back() = '_';
	if (out.size() <= rules.max_name_bytes && out == name)
		return out;
	if (out.size() <= rules.max_name_bytes)
		return out;
	// "<start>~<hash6><.ext>", the extension kept if it's at most 8 bytes and has no spaces.
	const std::string tag = std::format("~{:06x}", fnv1a(name) & 0xFFFFFF);
	std::string ext;
	if (const auto dot = out.rfind('.'); dot != std::string::npos && dot > 0 && out.size() - dot <= 9 &&
		out.find(' ', dot) == std::string::npos)
		ext = out.substr(dot);
	const size_t room = rules.max_name_bytes - tag.size() - ext.size();
	std::string start(cut_utf8(std::string_view(out).substr(0, out.size() - ext.size()), room));
	while (!start.empty() && (start.back() == '.' || start.back() == ' '))
		start.pop_back();
	return start + tag + ext;
}

std::string fit_path(std::string_view path, const VolumeRules &rules)
{
	std::string out;
	size_t i = 0;
	while (i <= path.size()) {
		const size_t slash = path.find('/', i);
		const auto part = path.substr(i, slash == std::string_view::npos ? std::string_view::npos : slash - i);
		if (!out.empty())
			out.push_back('/');
		out += part.empty() ? std::string() : fit_component(part, rules);
		if (slash == std::string_view::npos)
			break;
		i = slash + 1;
	}
	return out;
}

std::vector<Rename> plan_renames(const std::vector<std::string> &paths, const VolumeRules &rules)
{
	std::vector<Rename> out;
	if (rules.type == "posix")
		return out;
	for (size_t i = 0; i < paths.size(); i++) {
		std::string fitted = fit_path(paths[i], rules);
		if (fitted != paths[i])
			out.push_back({ static_cast<int>(i), std::move(fitted) });
	}
	return out;
}

std::vector<int> oversized_files(const std::vector<int64_t> &sizes, const VolumeRules &rules)
{
	std::vector<int> out;
	for (size_t i = 0; i < sizes.size(); i++)
		if (sizes[i] > rules.max_file_size)
			out.push_back(static_cast<int>(i));
	return out;
}

} // namespace xqb::fs
