#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "doomdef.h"
#include "doomstat.h"
#include "d_main.h"
#include "i_system.h"
#include "d_netfil_index.h"
#include "md5_cache.h"
#include "md5.h"
#include "d_netfil_index.cpp"

namespace fs = std::filesystem;
extern "C"
{
extern int search_stats;
filestatus_t original_findfile(char *, const char *, const UINT8 *, boolean);
}

char srb2home[256] = "../home", srb2path[256] = "../install";
boolean modifiedgame;
UINT16 mainwads, musicwads, numwadfiles;
wadfile_t *wadfiles[MAX_WADFILES];
INT32 fileneedednum;
fileneeded_t fileneeded[MAX_WADFILES];

static precise_t ticks, step;
static int flushes;
static std::vector<std::string> hashes;
alignas(md5_uint32) static UINT8 wanted[16];

precise_t I_GetPreciseTime(void) { return ticks += step; }
UINT64 I_GetPrecisePrecision(void) { return 1000; }
void M_FlushMD5Cache(void) { ++flushes; }

int M_GetFileMD5(const char *name, void *digest)
{
	hashes.emplace_back(name);
	FILE *file = fopen(name, "rb");
	assert(file);
	alignas(md5_uint32) UINT8 actual[16];
	assert(!md5_stream(file, actual));
	fclose(file);
	memcpy(digest, actual, sizeof actual);
	return MD5_FILE_OK;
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

static Result lookup(const char *name, bool original = false, UINT32 size = 4)
{
	char path[MAX_WADPATH];
	strcpy(path, name);
	hashes.clear();
	auto status = original ? original_findfile(path, "addons", wanted, true) : CL_FindIndexedFile(path, wanted, size);
	std::vector<std::string> attempts;
	for (const auto &candidate : hashes)
		if (!original || size == UINT32_MAX || fs::file_size(candidate) == size)
			attempts.push_back(candidate);
	return {status, path, attempts};
}

static void need(int i, const char *name)
{
	auto &item = fileneeded[i];
	item = {};
	item.status = FS_NOTCHECKED;
	item.totalsize = 4;
	strcpy(item.filename, name);
	memcpy(item.md5sum, wanted, sizeof wanted);
}

static void batches()
{
	CL_ResetFileCheck();
	char loadedName[] = "dir/loaded";
	wadfile_t loaded{};
	loaded.filename = loadedName;
	loaded.important = true;
	memcpy(loaded.md5sum, wanted, sizeof wanted);
	wadfiles[1] = &loaded;
	numwadfiles = 2;
	fileneedednum = 3;
	need(0, "LOADED");
	need(1, "same");
	need(2, "absent");
	int before = flushes;
	step = 1;
	assert(CL_CheckFiles() == 0 && flushes == before + 1);
	assert(fileneeded[0].status == FS_OPEN && fileneeded[1].status == FS_FOUND);
	assert(fileneeded[2].status == FS_NOTFOUND);

	need(0, "same");
	need(1, "loaded");
	need(2, "local");
	search_stats = 0;
	before = flushes;
	step = 16;
	assert(CL_CheckFiles() == 4 && flushes == before);
	assert(fileneeded[0].status == FS_FOUND && fileneeded[1].status == FS_NOTCHECKED);
	int probes = search_stats;
	assert(probes > 0);
	assert(CL_CheckFiles() == 4 && fileneeded[1].status == FS_OPEN);
	assert(CL_CheckFiles() == 1 && flushes == before + 1);
	assert(search_stats == probes); // Retained across tics.

	step = 0;
	numwadfiles = MAX_WADFILES - 1;
	need(0, "loaded");
	need(1, "same");
	fileneedednum = 2;
	assert(CL_CheckFiles() == 1);
	fileneeded[1].status = FS_FALLBACK;
	assert(CL_CheckFiles() == 0);
	fileneedednum = 3;
	need(2, "wrong");
	assert(CL_CheckFiles() == 3);
	assert(fileneeded[2].status == FS_MD5SUMBAD);

	modifiedgame = true;
	mainwads = 1;
	numwadfiles = 2;
	fileneedednum = 1;
	need(0, "loaded");
	search_stats = 0;
	assert(CL_CheckFiles() == 1 && fileneeded[0].status == FS_OPEN);
	fileneeded[0].md5sum[0] ^= 1;
	assert(CL_CheckFiles() == 2 && search_stats == 0);
	wadfiles[1] = nullptr;
}

int main()
{
	char tmp[] = "/tmp/rr-index-XXXXXX";
	auto cwd = fs::current_path();
	assert(mkdtemp(tmp));
	fs::current_path(tmp);
	for (auto dir : {"home/addons", "home/media", "home/luafiles", "home/logs",
			"install/sub/.git", "install/sub/logs", "work/addons"})
		fs::create_directories(dir);
	for (auto dir : {"home/media", "home/logs", "home/luafiles", "install/sub/.git"})
		std::ofstream(fs::path(dir) / "hidden") << "good";
	for (auto path : {"home/addons/Same", "home/same", "install/same", "work/same",
			"install/sub/logs/nested", "install/second", "work/second", "work/local", "install/retry"})
		std::ofstream(path) << "good";
	std::ofstream("home/addons/second") << "short";
	std::ofstream("home/retry") << "nope";
	std::ofstream("home/size") << "x";
	std::ofstream("home/wrong") << "nope";
	std::ofstream("install/wrong") << "fail";
	fs::create_symlink("same", "work/link");
	fs::create_symlink("absent", "work/broken");
	for (int i = 0; i < 100; ++i)
		std::ofstream("home/addons/other" + std::to_string(i)) << "x";
	fs::current_path("work");
	md5_buffer("good", 4, wanted);
	for (auto name : {"same", "SECOND", "retry", "size", "wrong", "missing", "hidden", "nested", "local", "link", "broken"})
		assert(lookup(name) == lookup(name, true));

	auto expected = lookup("second", true);
	assert(expected.path == "../install/second" && expected.attempts.size() == 1);
	assert(lookup("size").status == FS_MD5SUMBAD && hashes.empty());
	assert(lookup("wrong").status == FS_MD5SUMBAD && hashes.size() == 2);
	assert(lookup("same").path == "../home/addons/Same");
	assert(lookup("retry").path == "../install/retry" && hashes.size() == 2);
	assert(lookup("hidden").status == FS_NOTFOUND);
	assert(lookup("local").path == "./local");

	// Controls allow the wrong-size read, lose a bad-digest result,
	// and select a later valid duplicate.
	assert(!(lookup("second", false, UINT32_MAX) == expected));
	auto missing = files->extract("size");
	assert(!(lookup("size") == lookup("size", true)));
	files->insert(std::move(missing));
	auto &duplicates = files->at("same");
	std::reverse(duplicates.begin(), duplicates.end());
	assert(!(lookup("same") == lookup("same", true)));
	std::reverse(duplicates.begin(), duplicates.end());
	assert(!files->at("other99").front().hasSize);

	// A partial page keeps the snapshot, and the next list invalidates it.
	std::ofstream("new") << "good";
	D_ParseFileneeded(0, nullptr, 1);
	assert(lookup("new").status == FS_NOTFOUND);
	D_ParseFileneeded(0, nullptr, 0);
	assert(lookup("new").status == FS_FOUND);

	CL_ResetFileCheck();
	fs::create_directory_symlink("home", "../alias");
	strcpy(srb2path, "../alias");
	assert(lookup("wrong").status == FS_MD5SUMBAD && hashes.size() == 1);
	CL_ResetFileCheck();
	strcpy(srb2path, "../work");
	std::ofstream("localbad") << "nope";
	assert(lookup("localbad").status == FS_MD5SUMBAD && hashes.size() == 1);
	CL_ResetFileCheck();
	strcpy(srb2path, "../install");

	// No path truncation or out-of-bounds writes for a deep candidate.
	fs::path deep = "../home";
	for (int i = 0; i < 6; ++i)
		deep /= std::string(190, 'a' + i);
	fs::create_directories(deep);
	std::ofstream(deep.parent_path().parent_path() / "long") << "good";
	assert(lookup("long").status == FS_MD5SUMBAD && hashes.empty());
	batches();
	fs::current_path(cwd);
	fs::remove_all(tmp);
}
