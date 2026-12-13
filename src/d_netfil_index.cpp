// [ZE]: Build the server add-on index in findfile order. Only matching
// basenames need file sizes, even for a very large search tree.
#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "addon_file.hpp"
#include "doomdef.h"
#include "d_main.h"
#include "d_netfil_index.h"
#include "filesrch.h"
#include "md5_cache.h"

namespace
{
struct Candidate
{
	std::string path;
	uint64_t size = 0;
	bool hasSize = false;
};

using Index = std::unordered_map<std::string, std::vector<Candidate>>;
std::optional<Index> files;

std::string BasenameKey(const char *name)
{
	std::string key(name);
	for (char &c : key)
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
	return key;
}

void Record(const char *name, const char *path)
{
	(*files)[BasenameKey(name)].push_back({path});
}

void Build()
{
	files.emplace();
	std::vector<std::filesystem::path> visited;
	const char *roots[] = {srb2home, srb2path, "."};
	for (size_t i = 0; i < 3; ++i)
	{
		const char *root = roots[i];
		if (i < 2 && !std::strcmp(root, "."))
			continue;

		// Deduplicate only successful resolutions. Keep the original spelling
		// in the search and in returned paths, including the "./" prefix.
		std::error_code error;
		auto resolved = std::filesystem::canonical(addon_file::Path(root), error);
		if (!error && !resolved.empty())
		{
			if (std::find(visited.begin(), visited.end(), resolved) != visited.end())
				continue;
			visited.push_back(resolved);
		}
		M_VisitSearchFiles(root, "addons", 10, Record);
	}
}
}

filestatus_t CL_FindIndexedFile(char *filename, const UINT8 *wanted, UINT32 expected_size)
{
	if (!files)
		Build();
	auto match = files->find(BasenameKey(filename));
	if (match == files->end())
		return FS_NOTFOUND;

	for (auto &candidate : match->second)
	{
		if (candidate.path.size() >= MAX_WADPATH)
			continue;
#ifndef NOMD5
		if (expected_size != UINT32_MAX)
		{
			// _finddata_t may only have a 32-bit size. Ask for the full
			// size lazily on every platform, once per matching candidate.
			if (!candidate.hasSize)
			{
				addon_file::Metadata info;
				if (addon_file::Query(addon_file::Path(candidate.path.c_str()), info))
				{
					candidate.size = info.size;
					candidate.hasSize = true;
				}
			}
			if (candidate.hasSize && candidate.size != expected_size)
				continue;
		}
#else
		(void)expected_size;
#endif
		if (checkfilemd5(candidate.path.data(), wanted) == FS_FOUND)
		{
			std::memcpy(filename, candidate.path.c_str(), candidate.path.size() + 1);
			return FS_FOUND;
		}
	}
	return FS_MD5SUMBAD;
}

void CL_ResetFileCheck(void)
{
	files.reset();
	M_FlushMD5Cache();
}
