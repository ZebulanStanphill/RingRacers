#include <cassert>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include "filesrch.h"

namespace fs = std::filesystem;
extern "C"
{
extern int search_stats, force_unknown, fallback_stats;
filestatus_t original_filesearch(char *, const char *, const char *, const UINT8 *, boolean, int);
}

static std::vector<std::string> checked;
filestatus_t checkfilemd5(char *path, const UINT8 *wanted)
{
	checked.emplace_back(path);
	return !wanted || std::ifstream(path).get() == *wanted ? FS_FOUND : FS_MD5SUMBAD;
}

struct Result
{
	filestatus_t status;
	std::string path;
	std::vector<std::string> attempts;

	bool operator==(const Result &other) const
	{
		return status == other.status && path == other.path && attempts == other.attempts;
	}
};

static Result search(decltype(filesearch) *func, const char *name, const char *priority = "addons",
	int depth = 10, bool full = true, bool verify = true)
{
	const UINT8 wanted[16] = {'g'};
	char path[1024];
	strcpy(path, name);
	checked.clear();
	auto status = func(path, "root", priority, verify ? wanted : nullptr, full, depth);
	return {status, path, checked};
}

int main()
{
	char tmp[] = "/tmp/rr-search-XXXXXX";
	const auto cwd = fs::current_path();
	assert(mkdtemp(tmp));
	fs::current_path(tmp);
	for (auto dir : {"addons", "logs", "media", "luafiles", ".git", "other/.git", "other/logs", "deep/a/b"})
		fs::create_directories(fs::path("root") / dir);
	for (auto dir : {"logs", "media", "luafiles", ".git", "other/.git"})
		std::ofstream(fs::path("root") / dir / "hidden") << "good";
	std::ofstream("root/addons/Dup") << "bad";
	std::ofstream("root/dup") << "good";
	std::ofstream("root/other/logs/Ok") << "good";
	std::ofstream("root/deep/a/b/map") << "good";
	std::ofstream("root/addons/first") << "good";
	std::ofstream("root/first") << "good";
	std::ofstream("root/wrong") << "bad";
	fs::create_directory("outside");
	std::ofstream("outside/linked") << "good";
	fs::create_directory_symlink("../outside", "root/linkdir");
	fs::create_symlink("../outside/linked", "root/linkfile");
	fs::create_symlink("missing", "root/broken");

	for (int unknown : {0, 1})
	{
		force_unknown = unknown;
		for (auto name : {"DUP", "ok", "MAP", "first", "wrong", "linked", "linkfile", "hidden", "broken", "absent"})
			for (const char *priority : {"addons", "other", "missing", static_cast<const char *>(nullptr)})
				for (int depth : {1, 2, 3, 4, 10})
					for (bool full : {false, true})
						for (bool verify : {false, true})
						{
							auto expected = search(original_filesearch, name, priority, depth, full, verify);
							assert(search(filesearch, name, priority, depth, full, verify) == expected);
						}
	}

	assert(search(filesearch, "dup").attempts.size() == 2);
	assert(search(filesearch, "hidden").status == FS_NOTFOUND);
	assert(search(filesearch, "wrong").status == FS_MD5SUMBAD);
	assert(search(filesearch, "linked").status == FS_FOUND);
	// Controls change the depth, drop the digest, and discard the full path.
	assert(!(search(filesearch, "map", "addons", 3) == search(original_filesearch, "map")));
	assert(!(search(filesearch, "dup", "addons", 10, true, false) == search(original_filesearch, "dup")));
	assert(!(search(filesearch, "first", "addons", 10, false) == search(original_filesearch, "first")));

	for (int i = 0; i < 100; ++i)
		std::ofstream("root/file" + std::to_string(i)) << "good";
	search_stats = fallback_stats = 0;
	search(filesearch, "absent");
	assert(search_stats >= 100);
	force_unknown = 0;
	search_stats = fallback_stats = 0;
	search(filesearch, "absent");
	// Only the priority directory and the three links need probing on a
	// filesystem with d_type. Unknown types must always take the slow path.
	assert(search_stats == 1 + fallback_stats);
	fs::current_path(cwd);
	fs::remove_all(tmp);
}
