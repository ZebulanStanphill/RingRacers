// [ZE]: File metadata shared by add-on checks and the digest cache.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#ifdef _WIN32
#include "addon_winpath.h"
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace addon_file
{
inline std::filesystem::path Path(const char *name)
{
#ifdef _WIN32
	const int count = M_WidenAddonPath(name, nullptr, 0);
	std::wstring wide(count, L'\0');
	if (!count || !M_WidenAddonPath(name, wide.data(), count))
		return {};
	wide.pop_back();
	return wide;
#else
	return name;
#endif
}

struct Metadata
{
	uint64_t size;
	int64_t modified;
	uint32_t nanos;

	bool operator==(const Metadata &other) const
	{
		return size == other.size && modified == other.modified && nanos == other.nanos;
	}
};

inline bool Query(const std::filesystem::path &path, Metadata &info)
{
#ifdef _WIN32
	WIN32_FILE_ATTRIBUTE_DATA data;
	// Attributes of a reparse point need not describe the target we read.
	if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)
		|| (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
		return false;
	info.size = (uint64_t{data.nFileSizeHigh} << 32) | data.nFileSizeLow;
	const auto &time = data.ftLastWriteTime;
	info.modified = static_cast<int64_t>((uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime);
	info.nanos = 0;
#else
	struct stat data;
	if (stat(path.c_str(), &data) != 0 || !S_ISREG(data.st_mode))
		return false;
	info.size = data.st_size;
	info.modified = data.st_mtime;
#if defined(__APPLE__)
	info.nanos = static_cast<uint32_t>(data.st_mtimespec.tv_nsec);
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
	info.nanos = static_cast<uint32_t>(data.st_mtim.tv_nsec);
#else
	info.nanos = 0;
#endif
#endif
	return true;
}
}
