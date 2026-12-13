#include <array>
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>
#include "md5.h"

extern "C" int baseline(FILE *, void *);
extern "C" void configure_reads(int, size_t);

struct Result
{
	std::array<unsigned, 4> digest{};
	int status;
	long position;

	bool operator==(const Result &other) const
	{
		return digest == other.digest && status == other.status && position == other.position;
	}
};

static Result run(FILE *file, long offset, int (*hash)(FILE *, void *))
{
	clearerr(file);
	assert(fseek(file, offset, SEEK_SET) == 0);
	Result result;
	result.status = hash(file, result.digest.data());
	result.position = ftell(file);
	return result;
}

int main()
{
	std::mt19937 rng(772);
	std::vector<unsigned char> data(600000);
	for (auto &byte : data)
		byte = rng();

	std::vector<size_t> sizes{0, 1, 55, 56, 63, 64, 128, 4095, 4096, 4097,
		65536, 262143, 262144, 262145, 524288, 600000};
	for (int i = 0; i < 20; ++i)
		sizes.push_back(rng() % data.size());
	for (auto size : sizes)
	{
		FILE *f = tmpfile();
		assert(f && fwrite(data.data(), 1, size, f) == size);
		for (long offset : {0L, 17L})
		{
			auto expected = run(f, offset, baseline);
			assert(!expected.status);
			for (int fail : {0, 1})
				for (size_t limit : {307, 262144})
				{
					configure_reads(fail, limit);
					assert(run(f, offset, md5_stream) == expected);
				}
			if (size > static_cast<size_t>(offset))
				assert(!(run(f, offset + 1, md5_stream) == expected));
		}
		fclose(f);
	}
	FILE *bad = fopen("/dev/null", "wb");
	assert(bad);
	auto expected = run(bad, 0, baseline);
	assert(expected.status == 1 && ferror(bad));
	for (int fail : {0, 1})
	{
		configure_reads(fail, 262144);
		auto actual = run(bad, 0, md5_stream);
		assert(actual == expected && ferror(bad));
		actual.status = 0;
		assert(!(actual == expected));
	}
	fclose(bad);
}
