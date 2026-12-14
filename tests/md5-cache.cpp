#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <unistd.h>
#include "md5.h"

extern "C" { char srb2home[256] = ""; }
static int hashes;
static bool changeDuringRead, readError;
static int counted(FILE *file, void *out)
{
	++hashes;
	int status = md5_stream(file, out);
	if (changeDuringRead)
		std::ofstream("changing", std::ios::app) << "!";
	return readError ? 1 : status;
}

#define md5_stream counted
#include "md5_cache.cpp"
#undef md5_stream

static Digest expected(const std::string &text)
{
	alignas(md5_uint32) Digest digest;
	md5_buffer(text.data(), text.size(), digest.data());
	return digest;
}

static bool matches(const char *path, const std::string &text, int reads)
{
	int before = hashes;
	Digest actual;
	return M_GetFileMD5(path, actual.data()) == MD5_FILE_OK
		&& actual == expected(text) && hashes - before == reads;
}

static Bytes readCache()
{
	std::ifstream in("cache", std::ios::binary);
	assert(in);
	return Bytes(std::istreambuf_iterator<char>(in), {});
}

int main()
{
	char dir[] = "/tmp/rr-md5-XXXXXX";
	auto cwd = fs::current_path();
	assert(mkdtemp(dir));
	fs::current_path(dir);
	M_SetMD5CachePath("cache");
	std::ofstream("addon") << "one";
	assert(matches("addon", "one", 1));
	assert(matches("addon", "one", 0));
	assert(matches("./addon", "one", 0));
	assert(matches("././addon", "one", 0));
	auto time = fs::last_write_time("addon");
	std::ofstream("addon") << "four";
	fs::last_write_time("addon", time);
	assert(matches("addon", "four", 1));
	std::ofstream("addon") << "five";
	fs::last_write_time("addon", time + std::chrono::seconds(2));
	assert(matches("addon", "five", 1));
	M_FlushMD5Cache();
	assert(!fs::exists("cache.tmp"));
	const auto saved = readCache();
	M_SetMD5CachePath("cache");
	assert(matches("addon", "five", 0));
	fs::remove("cache");
	M_FlushMD5Cache();
	assert(!fs::exists("cache")); // A hit alone does not dirty the cache.

	// A checksum-valid v1 entry has no flags. Reject it and rebuild in v2.
	Bytes legacy = saved;
	legacy.resize(legacy.size() - sizeof(uint32_t));
	const uint32_t oldVersion = 1;
	std::memcpy(legacy.data() + 4, &oldVersion, sizeof oldVersion);
	const auto flags = legacy.end() - MD5_LEN - sizeof(uint32_t);
	legacy.erase(flags, flags + sizeof(uint32_t));
	Append(legacy, Checksum(legacy));
	std::ofstream("cache", std::ios::binary).write(reinterpret_cast<char *>(legacy.data()), legacy.size());
	M_SetMD5CachePath("cache");
	assert(!M_IsPK3LayoutVerified("addon") && matches("addon", "five", 1));
	M_FlushMD5Cache();
	assert(readCache() == saved);
	M_MarkPK3LayoutVerified("addon");
	assert(cache.dirty && M_IsPK3LayoutVerified("./addon"));
	M_FlushMD5Cache();
	M_SetMD5CachePath("cache");
	assert(M_IsPK3LayoutVerified("addon") && matches("addon", "five", 0));
	assert(!cache.dirty && !M_IsPK3LayoutVerified("absent"));

	// Corrupt magic, version, count, and length with a valid checksum,
	// then corrupt a digest and truncate the data without updating it.
	for (int i : {0, 4, 8, 12, -1, -2})
	{
		Bytes bytes = saved;
		if (i >= 0)
		{
			bytes[i] ^= 0xff;
			bytes.resize(bytes.size() - 4);
			Append(bytes, Checksum(bytes));
		}
		else if (i == -1)
			bytes[bytes.size() - 5] ^= 1;
		else
			bytes.resize(bytes.size() / 2);
		std::ofstream("cache", std::ios::binary).write(reinterpret_cast<char *>(bytes.data()), bytes.size());
		M_SetMD5CachePath("cache");
		assert(matches("addon", "five", 1));
		M_FlushMD5Cache();
		assert(readCache() == saved);
	}

	// Negative controls. Forge a stale digest under valid metadata, then
	// simulate ignoring a size change by updating only the cached size.
	auto &entry = cache.entries.at(Key("addon"));
	entry.digest[0] ^= 1;
	assert(!matches("addon", "five", 0));
	entry.digest[0] ^= 1;
	time = fs::last_write_time("addon");
	std::ofstream("addon") << "seven";
	fs::last_write_time("addon", time);
	entry.info.size = 5;
	assert(!matches("addon", "seven", 0));

	M_SetMD5CachePath("missing/cache");
	std::ofstream("changing") << "x";
	changeDuringRead = true;
	assert(matches("changing", "x", 1));
	assert(cache.entries.empty());
	changeDuringRead = false;
	Digest out;
	assert(M_GetFileMD5("absent", out.data()) == MD5_FILE_OPEN_ERROR);
	readError = true;
	assert(M_GetFileMD5("changing", out.data()) == MD5_FILE_READ_ERROR);
	assert(cache.entries.empty());
	readError = false;
	assert(matches("changing", "x!", 1));
	M_FlushMD5Cache();
	assert(matches("changing", "x!", 0));

	M_SetMD5CachePath("cache");
	assert(matches("addon", "seven", 1));
	// Fill the real capacity without creating thousands of tiny files.
	for (size_t i = 0; i < MaxEntries - 1; ++i)
		cache.Store(std::to_string(i), {});
	assert(matches("addon", "seven", 0));
	assert(matches("changing", "x!", 1));
	assert(cache.entries.size() == MaxEntries && cache.order.front() == "0");
	M_FlushMD5Cache();
	M_SetMD5CachePath("cache");
	assert(matches("changing", "x!", 0));
	assert(matches("addon", "seven", 1));

	fs::current_path(cwd);
	fs::remove_all(dir);
}
