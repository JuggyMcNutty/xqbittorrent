#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What a volume can store, and how torrent file names are made to fit it (docs/COMPAT.md). The console's volumes:
//   FATX (internal hard disk): names of at most 42 bytes from a small ASCII set, files under 4 GB
//   FAT32 (USB drives): 255-character names without "*:<>?\|, files under 4 GB
//   exFAT (USB or a reformatted disk, xsdk's plugin): FAT32's names, no size limit
namespace xqb::fs {

struct VolumeRules {
	std::string type = "posix"; // "posix", "fatx", "fat32", "exfat"
	size_t max_name_bytes = 255;
	int64_t max_file_size = INT64_MAX;
	bool ascii_only = false;      // FATX: names are single bytes from its character set
	std::string forbidden_chars; // besides '/', '\\' and control characters
};

// The rules of the volume path is on: the console asks the kernel (src/platform/xsdk/volume.cpp); the host is
// posix unless XQB_FS_RULES=fatx|fat32|exfat says otherwise (for tests).
VolumeRules rules_for(const std::string &path);
VolumeRules rules_named(std::string_view type);

// One path component made to fit: characters the volume refuses become '_', and a name over the limit becomes its
// start, '~', 6 hex digits of a hash of the whole original name, and its extension, kept if it's short
// ("A.Very.Long.Show.Name.S01E01.1080p~3fa2c1.mkv"). Deterministic, so a directory gets the same short name for
// every file in it. Returns the name unchanged if it already fits.
std::string fit_component(std::string_view name, const VolumeRules &rules);

// A '/'-separated path, each component fitted.
std::string fit_path(std::string_view path, const VolumeRules &rules);

// For each file of a torrent (its paths as the torrent names them), the path to store it under, if it must change.
struct Rename {
	int file_index;
	std::string new_path;
};
std::vector<Rename> plan_renames(const std::vector<std::string> &paths, const VolumeRules &rules);

// Indices of files too big for the volume (FAT32/FATX: 4 GB).
std::vector<int> oversized_files(const std::vector<int64_t> &sizes, const VolumeRules &rules);

} // namespace xqb::fs
