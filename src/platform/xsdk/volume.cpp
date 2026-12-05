// The console's volumes: which file system a path is on, asked of the kernel (core/fs_rules.hpp has the rules).
#include <cctype>
#include <map>
#include <mutex>
#include <string>

#include "core/fs_rules.hpp"
#include "platform/platform.hpp"

extern "C" {
#include "xsdk/kernel.h"
}

namespace xqb::fs {

namespace {

// NtQueryVolumeInformationFile's attribute class (FileFsAttributeInformation = 5, xenia volume.h).
constexpr uint32_t kFsAttributeClass = 5;
struct FsAttributeInformation {
	uint32_t attributes;
	int32_t component_name_max_length;
	uint32_t name_length;
	char name[32];
};

std::string drive_of(const std::string &path)
{
	const auto colon = path.find(':');
	return colon == std::string::npos ? "game" : path.substr(0, colon);
}

std::string fs_name(const std::string &drive, int32_t *max_component)
{
	std::string root = drive + ":\\";
	ANSI_STRING name{ static_cast<uint16_t>(root.size()), static_cast<uint16_t>(root.size() + 1), root.data() };
	OBJECT_ATTRIBUTES attrs{};
	attrs.root_directory = OB_DOS_DEVICES;
	attrs.name = &name;
	IO_STATUS_BLOCK io{};
	HANDLE h = 0;
	NTSTATUS st = NtCreateFile(&h, GENERIC_READ | SYNCHRONIZE, &attrs, &io, nullptr, FILE_ATTRIBUTE_NORMAL,
		FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE);
	if (!NT_SUCCESS(st))
		return "";
	FsAttributeInformation info{};
	st = NtQueryVolumeInformationFile(h, &io, &info, sizeof info, kFsAttributeClass);
	NtClose(h);
	if (!NT_SUCCESS(st))
		return "";
	*max_component = info.component_name_max_length;
	const uint32_t n = info.name_length < sizeof info.name ? info.name_length : sizeof info.name;
	return std::string(info.name, n);
}

} // namespace

VolumeRules rules_for(const std::string &path)
{
	static std::mutex mu;
	static std::map<std::string, VolumeRules> cache;
	const std::string drive = drive_of(path);
	std::lock_guard lock(mu);
	if (auto it = cache.find(drive); it != cache.end())
		return it->second;
	int32_t max_component = 0;
	std::string type = fs_name(drive, &max_component);
	for (auto &c : type)
		c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	VolumeRules r;
	if (type.find("EXFAT") != std::string::npos)
		r = rules_named("exfat");
	else if (type.find("FAT32") != std::string::npos || (type.empty() && drive.starts_with("usb")) ||
		(type == "FAT" && drive.starts_with("usb")))
		r = rules_named("fat32");
	else
		r = rules_named("fatx");
	if (max_component > 0 && static_cast<size_t>(max_component) < r.max_name_bytes)
		r.max_name_bytes = static_cast<size_t>(max_component);
	platform::log("volume: " + drive + ": is " + r.type + " (kernel says \"" + type + "\", names up to " +
			std::to_string(r.max_name_bytes) + ")",
		platform::LogType::info);
	cache[drive] = r;
	return r;
}

} // namespace xqb::fs
