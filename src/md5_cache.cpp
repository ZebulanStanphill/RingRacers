// [ZE]: Cache file digests across the server check, WAD load, and later launches.
#include "md5_cache.h"

#ifndef NOMD5
#include <array>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "addon_file.hpp"
#include "md5.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#endif
#ifdef _UWP
#include "i_uwpdata.h"
#else
extern "C" char srb2home[];
#endif

namespace
{
using addon_file::Metadata;
using Digest = std::array<unsigned char, MD5_LEN>;
using Bytes = std::vector<unsigned char>;
namespace fs = std::filesystem;

constexpr size_t MaxEntries = 8192;
constexpr size_t MaxPath = 4096;
constexpr uint32_t Version = 2;

struct Entry
{
	Metadata info;
	Digest digest;
	uint32_t flags = 0;
};

struct Cache
{
	fs::path path;
	uint64_t generation = 0;
	bool loaded = false;
	bool dirty = false;
	std::unordered_map<std::string, Entry> entries;
	std::deque<std::string> order;

	void Store(const std::string &key, const Entry &entry)
	{
		if (entries.insert_or_assign(key, entry).second)
			order.push_back(key);
		if (order.size() > MaxEntries)
		{
			entries.erase(order.front());
			order.pop_front();
		}
	}
};

std::mutex cacheMutex;
Cache cache;

fs::path DefaultPath()
{
#ifdef _UWP
	// [UWP]: Keep the cache in LocalState, even for add-ons on USB.
	const char *root = I_UWPLocalFolder();
#else
	const char *root = srb2home;
#endif
	if (!root || !*root)
		return {};
	auto path = addon_file::Path(root);
	return path.empty() ? path : path / "md5cache.dat";
}

std::string Key(const fs::path &path)
{
	// Include the working directory in persisted relative names. Strip
	// redundant "." segments without collapsing ".." through a symlink.
	std::error_code error;
	auto full = fs::absolute(path, error);
	if (error)
		return {};
	fs::path cleaned;
	for (const auto &part : full)
		if (!part.empty() && part != ".")
			cleaned /= part;
	if (!cleaned.empty())
		full = std::move(cleaned);
#ifdef _WIN32
	const auto &wide = full.make_preferred().native();
	const int len = static_cast<int>(wide.size());
	const int needed = len ? LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
		wide.c_str(), len, nullptr, 0, nullptr, nullptr, 0) : 0;
	if (!needed)
		return {};
	std::wstring lower(static_cast<size_t>(needed), L'\0');
	if (!LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
		wide.c_str(), len, lower.data(), needed, nullptr, nullptr, 0))
		return {};
	return fs::path(lower).u8string();
#else
	return full.native();
#endif
}

// Native fixed-width integers. A reader of the opposite endianness rejects
// the version. No struct padding or unaligned loads are part of the format.
template<class T>
void Append(Bytes &bytes, const T &value)
{
	const auto *p = reinterpret_cast<const unsigned char *>(&value);
	bytes.insert(bytes.end(), p, p + sizeof(value));
}

template<class T>
bool Take(const Bytes &bytes, size_t &pos, T &value)
{
	if (bytes.size() - pos < sizeof(value))
		return false;
	std::memcpy(&value, bytes.data() + pos, sizeof(value));
	pos += sizeof(value);
	return true;
}

uint32_t Checksum(const Bytes &bytes)
{
	uint32_t hash = 2166136261u;
	for (unsigned char byte : bytes)
		hash = (hash ^ byte) * 16777619u;
	return hash;
}

void Load()
{
	cache.loaded = true;
	if (cache.path.empty())
		return;
	std::ifstream file(cache.path, std::ios::binary | std::ios::ate);
	const auto length = file.tellg();
	if (length < 16 || length > static_cast<std::streamoff>(16 + MaxEntries * (MaxPath + 44)))
		return;
	Bytes bytes(static_cast<size_t>(length) - 4);
	uint32_t checksum;
	file.seekg(0);
	if (!file.read(reinterpret_cast<char *>(bytes.data()), bytes.size())
		|| !file.read(reinterpret_cast<char *>(&checksum), sizeof(checksum))
		|| checksum != Checksum(bytes) || std::memcmp(bytes.data(), "RRMD", 4))
		return;

	size_t pos = 4;
	uint32_t version, count;
	if (!Take(bytes, pos, version) || version != Version || !Take(bytes, pos, count) || count > MaxEntries)
		return;

	Cache parsed;
	for (uint32_t i = 0; i < count; ++i)
	{
		uint32_t size;
		if (!Take(bytes, pos, size) || !size || size > MaxPath || size > bytes.size() - pos)
			return;
		std::string key(reinterpret_cast<const char *>(bytes.data() + pos), size);
		pos += size;
		Entry entry;
		if (!Take(bytes, pos, entry.info.size) || !Take(bytes, pos, entry.info.modified)
			|| !Take(bytes, pos, entry.info.nanos) || !Take(bytes, pos, entry.flags)
			|| !Take(bytes, pos, entry.digest))
			return;
		parsed.Store(key, entry);
	}
	if (pos == bytes.size() && parsed.entries.size() == count)
	{
		cache.entries.swap(parsed.entries);
		cache.order.swap(parsed.order);
	}
}

// Called under cacheMutex. A layout lookup can precede the first hash.
Entry *Find(const std::string &key, const Metadata &info)
{
	if (!cache.loaded)
	{
		if (cache.path.empty())
			cache.path = DefaultPath();
		Load();
	}
	auto it = cache.entries.find(key);
	return it != cache.entries.end() && it->second.info == info ? &it->second : nullptr;
}

bool VerifiedLayout(const char *filename, bool mark)
{
	auto path = addon_file::Path(filename);
	Metadata info;
	if (!addon_file::Query(path, info))
		return false;
	auto key = Key(path);
	if (key.empty() || key.size() > MaxPath)
		return false;

	std::lock_guard<std::mutex> lock(cacheMutex);
	Entry *entry = Find(key, info);
	if (!entry)
		return false;
	if (mark && !(entry->flags & MD5_CACHE_FLAG_VERIFIED_PK3))
	{
		entry->flags |= MD5_CACHE_FLAG_VERIFIED_PK3;
		cache.dirty = true;
	}
	return (entry->flags & MD5_CACHE_FLAG_VERIFIED_PK3) != 0;
}

int Hash(const char *filename, void *out)
{
	FILE *file = std::fopen(filename, "rb");
	if (!file)
		return MD5_FILE_OPEN_ERROR;
	alignas(md5_uint32) Digest digest;
	int status = md5_stream(file, digest.data());
	if (std::fclose(file) != 0 || status)
		return MD5_FILE_READ_ERROR;
	std::memcpy(out, digest.data(), digest.size());
	return MD5_FILE_OK;
}
}

int M_IsPK3LayoutVerified(const char *filename)
{
	return VerifiedLayout(filename, false);
}

void M_MarkPK3LayoutVerified(const char *filename)
{
	VerifiedLayout(filename, true);
}

void M_SetMD5CachePath(const char *path)
{
	std::lock_guard<std::mutex> lock(cacheMutex);
	const uint64_t nextGen = cache.generation + 1;
	cache = {};
	cache.generation = nextGen;
	if (path)
		cache.path = addon_file::Path(path);
	else
		cache.path = DefaultPath();
	cache.loaded = cache.path.empty();
}

int M_GetFileMD5(const char *filename, void *out)
{
	auto path = addon_file::Path(filename);
	Metadata before, after;
	if (!addon_file::Query(path, before))
		return Hash(filename, out);
	auto key = Key(path);
	if (key.empty() || key.size() > MaxPath)
		return Hash(filename, out);

	uint64_t generation = 0;
	{
		std::lock_guard<std::mutex> lock(cacheMutex);
		if (const Entry *entry = Find(key, before))
		{
			std::memcpy(out, entry->digest.data(), MD5_LEN);
			return MD5_FILE_OK;
		}
		generation = cache.generation;
	}

	Digest digest;
	int result = Hash(filename, digest.data());
	if (result == MD5_FILE_OK)
	{
		std::memcpy(out, digest.data(), digest.size());
		if (addon_file::Query(path, after) && before == after)
		{
			std::lock_guard<std::mutex> lock(cacheMutex);
			if (cache.generation == generation)
			{
				cache.Store(key, {before, digest});
				cache.dirty = true;
			}
		}
	}
	return result;
}

void M_FlushMD5Cache(void)
{
	std::lock_guard<std::mutex> lock(cacheMutex);
	if (!cache.dirty || cache.path.empty())
		return;

	Bytes bytes{'R', 'R', 'M', 'D'};
	Append(bytes, Version);
	Append(bytes, static_cast<uint32_t>(cache.order.size()));
	for (const auto &key : cache.order)
	{
		const auto &entry = cache.entries.at(key);
		Append(bytes, static_cast<uint32_t>(key.size()));
		bytes.insert(bytes.end(), key.begin(), key.end());
		Append(bytes, entry.info.size);
		Append(bytes, entry.info.modified);
		Append(bytes, entry.info.nanos);
		Append(bytes, entry.flags);
		Append(bytes, entry.digest);
	}
	Append(bytes, Checksum(bytes));

	auto tmp = cache.path;
	tmp += ".tmp";
	// Never truncate a file through a leftover temporary symlink.
#ifdef _WIN32
	DeleteFileW(tmp.c_str());
	// _wopen + _O_EXCL works on MSVCRT (MinGW), UCRT, and UWP AppContainer,
	// whereas "wbx" in _wfopen is rejected by MSVCRT.
	const int fd = _wopen(tmp.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
	FILE *file = fd >= 0 ? _fdopen(fd, "wb") : nullptr;
	if (fd >= 0 && !file)
		_close(fd);
#else
	unlink(tmp.c_str());
	FILE *file = std::fopen(tmp.c_str(), "wbx");
#endif
	if (!file)
		return;
	bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
	written = std::fclose(file) == 0 && written;
#ifdef _WIN32
	if (written && MoveFileExW(tmp.c_str(), cache.path.c_str(), MOVEFILE_REPLACE_EXISTING))
		cache.dirty = false;
	else
		DeleteFileW(tmp.c_str());
#else
	if (written && std::rename(tmp.c_str(), cache.path.c_str()) == 0)
		cache.dirty = false;
	else
		unlink(tmp.c_str());
#endif
}
#endif
