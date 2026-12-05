#include "core/fs_rules.hpp"
#include "test.hpp"

using namespace xqb::fs;

TEST(fs_rules_short_names_are_kept)
{
	const auto fatx = rules_named("fatx");
	CHECK_EQ(fit_component("ubuntu-24.04.iso", fatx), "ubuntu-24.04.iso");
	CHECK_EQ(fit_component("Season 1", fatx), "Season 1");
}

TEST(fs_rules_fatx_long_names_fit_42_bytes_and_keep_extension)
{
	const auto fatx = rules_named("fatx");
	const std::string name = "The.Very.Long.Show.Name.S01E01.1080p.WEB-DL.DDP5.1.H.264-GROUP.mkv";
	const std::string out = fit_component(name, fatx);
	CHECK(out.size() <= 42);
	CHECK(out.ends_with(".mkv"));
	CHECK(out.starts_with("The.Very.Long.Show.Name"));
	CHECK(out.find('~') != std::string::npos);
	// Deterministic, and different names don't collide on the same start.
	CHECK_EQ(fit_component(name, fatx), out);
	const std::string other = "The.Very.Long.Show.Name.S01E02.1080p.WEB-DL.DDP5.1.H.264-GROUP.mkv";
	CHECK(fit_component(other, fatx) != out);
}

TEST(fs_rules_fatx_replaces_characters_it_refuses)
{
	const auto fatx = rules_named("fatx");
	CHECK_EQ(fit_component("a+b=c,d;e.txt", fatx), "a_b_c_d_e.txt");
	CHECK_EQ(fit_component("Café.txt", fatx), "Caf__.txt"); // two UTF-8 bytes, each refused
	CHECK_EQ(fit_component("name.", fatx), "name_");
}

TEST(fs_rules_fat32_keeps_unicode_and_long_names)
{
	const auto fat32 = rules_named("fat32");
	CHECK_EQ(fit_component("Café — 日本語.txt", fat32), "Café — 日本語.txt");
	CHECK_EQ(fit_component("what?.txt", fat32), "what_.txt");
	const std::string long_name(300, 'x');
	CHECK(fit_component(long_name, fat32).size() <= 255);
}

TEST(fs_rules_paths_and_rename_plans)
{
	const auto fatx = rules_named("fatx");
	const std::vector<std::string> paths = {
		"Short/a.txt",
		"A Folder Name That Is Definitely Longer Than Forty-Two Bytes/b.txt",
		"A Folder Name That Is Definitely Longer Than Forty-Two Bytes/c.txt",
	};
	const auto plan = plan_renames(paths, fatx);
	CHECK_EQ(plan.size(), 2u);
	CHECK_EQ(plan[0].file_index, 1);
	// Files in the same long folder land in the same shortened folder.
	const auto dir1 = plan[0].new_path.substr(0, plan[0].new_path.find('/'));
	const auto dir2 = plan[1].new_path.substr(0, plan[1].new_path.find('/'));
	CHECK_EQ(dir1, dir2);
	CHECK(dir1.size() <= 42);
	CHECK(plan_renames(paths, rules_named("posix")).empty());
}

TEST(fs_rules_oversized_files_on_fat)
{
	const std::vector<int64_t> sizes = { 100, 5LL * 1024 * 1024 * 1024, 4294967295LL, 4294967296LL };
	const auto big = oversized_files(sizes, rules_named("fat32"));
	CHECK_EQ(big.size(), 2u);
	CHECK_EQ(big[0], 1);
	CHECK_EQ(big[1], 3);
	CHECK(oversized_files(sizes, rules_named("exfat")).empty());
}
