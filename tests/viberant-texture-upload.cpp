// What the main thread works out when it queues a texture upload for the VibeRant driver thread
// (src/hardware/r_viberant/texture_upload.h), against frozen copies of the driver's own loops.
#include "hardware/r_viberant/texture_upload.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <set>
#include <thread>
#include <vector>

using namespace rr_viberant;

namespace
{

constexpr std::uint32_t kChromakeyed = 0x10, kTransparent = 0x40; // hw_defs.h's TF_CHROMAKEYED and TF_TRANSPARENT
constexpr std::uint8_t kKey = 255;                                // HWR_PATCHES_CHROMAKEY_COLORINDEX

// A frozen copy of the conversion loop in UpdateTextureInternal (r_viberant.cpp) for the palette formats, keeping only
// what it does to the flags and what it reads: the index it tests, the alpha byte it skips.
std::uint32_t FrozenFlags(int format, const std::uint8_t *img, int w, int h, std::uint32_t flags, size_t *read)
{
	const std::uint8_t *start = img;
	if (format == kTexFormatP8 || format == kTexFormatAP88)
	{
		for (int j = 0; j < h; j++)
		{
			for (int i = 0; i < w; i++)
			{
				if (*img == kKey && (flags & kChromakeyed))
					flags |= kTransparent; // there is a hole in it
				img++;
				if (format == kTexFormatAP88)
					img++;
			}
		}
	}
	else if (format == kTexFormatRGBA)
		img += (size_t)w * h * 4;
	else if (format == kTexFormatAlphaIntensity88)
		img += (size_t)w * h * 2;
	else if (format == kTexFormatAlpha8)
		img += (size_t)w * h;
	*read = (size_t)(img - start);
	return flags;
}

// What the queue does in its place
std::uint32_t QueuedFlags(int format, const std::uint8_t *data, int w, int h, std::uint32_t flags,
	bool (*hole)(int, const std::uint8_t *, size_t, size_t, std::uint8_t), size_t *bytes)
{
	size_t size = 0;
	const bool supported = TextureSourceBytes(format, (size_t)w, (size_t)h, &size);
	assert(supported);
	*bytes = size;
	if ((flags & kChromakeyed) && hole(format, data, (size_t)w, (size_t)h, kKey))
		flags |= kTransparent;
	return flags;
}

// Negative controls: a scan that treats AP_88's alpha byte as an index, one that ignores the second pixel's index, and
// one that never finds a hole
bool WrongAlphaAsIndex(int format, const std::uint8_t *data, size_t w, size_t h, std::uint8_t key)
{
	if (format == kTexFormatAP88)
	{
		for (size_t i = 0; i < w * h * 2; ++i)
			if (data[i] == key)
				return true;
		return false;
	}
	return TextureHasChromakeyHole(format, data, w, h, key);
}

bool WrongSkipsLast(int format, const std::uint8_t *data, size_t w, size_t h, std::uint8_t key)
{
	const size_t count = w * h;
	if (format == kTexFormatP8)
		return count > 1 && std::memchr(data, key, count - 1) != nullptr;
	if (format == kTexFormatAP88)
	{
		for (size_t i = 0; i + 1 < count; ++i)
			if (data[i * 2] == key)
				return true;
		return false;
	}
	return false;
}

bool WrongNever(int, const std::uint8_t *, size_t, size_t, std::uint8_t) { return false; }

struct Counts
{
	int differences = 0, holes = 0, plain = 0;
};

Counts Compare(bool (*hole)(int, const std::uint8_t *, size_t, size_t, std::uint8_t), int seeds)
{
	Counts counts;
	const int formats[] = {kTexFormatP8, kTexFormatAP88, kTexFormatRGBA, kTexFormatAlpha8, kTexFormatAlphaIntensity88};
	for (int seed = 0; seed < seeds; ++seed)
	{
		std::mt19937 random(seed);
		const int format = formats[random() % 5];
		const int w = 1 + (int)(random() % 40), h = 1 + (int)(random() % 40);
		size_t bytes = 0;
		TextureSourceBytes(format, (size_t)w, (size_t)h, &bytes);
		std::vector<std::uint8_t> data(bytes);
		// Mostly not the key, with a few of the keys placed at random, and alpha bytes that are the key
		const int rate = (int)(random() % 4);
		for (auto &b : data)
			b = (std::uint8_t)(random() % 200);
		if (rate)
			for (size_t i = 0; i < bytes; ++i)
				if (random() % (size_t)(bytes * 3 / rate + 1) == 0)
					data[i] = kKey;
		if (format == kTexFormatAP88 && random() % 2)
			for (size_t i = 1; i < bytes; i += 2)
				data[i] = kKey; // opaque, and no index is the key
		for (std::uint32_t flags : {0u, kChromakeyed, kChromakeyed | 0x8u, kTransparent})
		{
			size_t read = 0, queued = 0;
			const std::uint32_t before = FrozenFlags(format, data.data(), w, h, flags, &read);
			const std::uint32_t after = QueuedFlags(format, data.data(), w, h, flags, hole, &queued);
			// The loop reads exactly the bytes the queue copies
			assert(read == queued);
			counts.differences += before != after;
			counts.holes += (before & kTransparent) && !(flags & kTransparent);
			counts.plain += !(before & kTransparent);
		}
	}
	return counts;
}

// 8 bytes per pixel is wider than anything the game makes; a texture of 65535 x 65535 is the most the format fields allow
void Sizes()
{
	size_t bytes = 0;
	assert(TextureSourceBytes(kTexFormatP8, 64, 64, &bytes) && bytes == 4096);
	assert(TextureSourceBytes(kTexFormatAlpha8, 64, 32, &bytes) && bytes == 2048);
	assert(TextureSourceBytes(kTexFormatAP88, 64, 64, &bytes) && bytes == 8192);
	assert(TextureSourceBytes(kTexFormatAlphaIntensity88, 3, 5, &bytes) && bytes == 30);
	assert(TextureSourceBytes(kTexFormatRGBA, 64, 64, &bytes) && bytes == 16384);
	assert(TextureSourceBytes(kTexFormatRGBA, 65535, 65535, &bytes) && bytes == (size_t)65535 * 65535 * 4);
	// INTENSITY_8 and anything else is logged by the driver, not converted
	assert(!TextureSourceBytes(0x21, 8, 8, &bytes));
	assert(!TextureSourceBytes(0, 8, 8, &bytes));
	assert(!TextureSourceBytes(0x03, 8, 8, &bytes));
	// No data, or no size, has no holes
	const std::uint8_t key[4] = {kKey, kKey, kKey, kKey};
	assert(!TextureHasChromakeyHole(kTexFormatP8, nullptr, 2, 2, kKey));
	assert(!TextureHasChromakeyHole(kTexFormatP8, key, 0, 2, kKey));
	assert(!TextureHasChromakeyHole(kTexFormatP8, key, 2, 0, kKey));
	assert(TextureHasChromakeyHole(kTexFormatP8, key, 2, 2, kKey));
	// RGBA has no indices, and AP_88's second byte is alpha
	assert(!TextureHasChromakeyHole(kTexFormatRGBA, key, 1, 1, kKey));
	assert(!TextureHasChromakeyHole(kTexFormatAlpha8, key, 2, 2, kKey));
	const std::uint8_t alphaOnly[4] = {1, kKey, 2, kKey};
	assert(!TextureHasChromakeyHole(kTexFormatAP88, alphaOnly, 2, 1, kKey));
	const std::uint8_t second[4] = {1, 0, kKey, 0};
	assert(TextureHasChromakeyHole(kTexFormatAP88, second, 2, 1, kKey));
}

void Names()
{
	// In order, with nothing in use
	{
		TextureNames names;
		assert(names.Reserve() == 1 && names.Reserve() == 2);
		assert(names.Generate([](std::uint32_t) { return false; }) == 3);
		assert(names.Reserve() == 4);
		// A generated name that is in use is skipped, and a reserved one never is
		assert(names.Generate([](std::uint32_t n) { return n == 5 || n == 6; }) == 7);
		assert(!names.Wrapped());
	}
	// The end of the range: Reserve stops before the last name, which Generate uses, and the wrap is permanent
	{
		TextureNames names(TextureNames::kNone - 4);
		assert(names.Reserve() == TextureNames::kNone - 4);
		assert(names.Reserve() == TextureNames::kNone - 3);
		assert(names.Reserve() == TextureNames::kNone - 2);
		assert(names.Reserve() == 0); // kNone - 1 is Generate's
		assert(!names.Wrapped());
		std::set<std::uint32_t> inUse = {1, 2, 4};
		const auto taken = [&](std::uint32_t n) { return inUse.count(n) != 0; };
		assert(names.Generate(taken) == TextureNames::kNone - 1);
		assert(names.Wrapped());
		assert(names.Reserve() == 0 && names.Reserve() == 0);
		assert(names.Generate(taken) == 3); // 1 and 2 are in use, 0 never is a name
		assert(names.Generate(taken) == 5);
		assert(names.Reserve() == 0);
	}
	// A counter that starts at the last name has no names to reserve, and generating from it wraps at once
	{
		TextureNames names(TextureNames::kNone - 1);
		assert(names.Reserve() == 0);
		assert(names.Generate([](std::uint32_t) { return false; }) == TextureNames::kNone - 1);
		assert(names.Wrapped());
	}
	// Reserving from several threads while another generates gives no name twice
	{
		TextureNames names;
		constexpr int kThreads = 4, kEach = 50000;
		std::vector<std::vector<std::uint32_t>> got(kThreads + 1);
		std::vector<std::thread> threads;
		for (int t = 0; t < kThreads; ++t)
			threads.emplace_back([&, t] { for (int i = 0; i < kEach; ++i) got[t].push_back(names.Reserve()); });
		for (int i = 0; i < kEach; ++i)
			got[kThreads].push_back(names.Generate([](std::uint32_t) { return false; }));
		for (auto &thread : threads)
			thread.join();
		std::set<std::uint32_t> all;
		for (auto &list : got)
			for (auto name : list)
			{
				assert(name >= 1 && name < TextureNames::kNone);
				assert(all.insert(name).second);
			}
		assert(all.size() == (size_t)(kThreads + 1) * kEach);
	}
	// Negative control: a counter that reads and then writes, rather than adding in one step, gives names twice
	{
		bool duplicated = false;
		for (int round = 0; round < 50 && !duplicated; ++round)
		{
			std::atomic<std::uint32_t> racy{1};
			std::vector<std::vector<std::uint32_t>> got(4);
			std::vector<std::thread> threads;
			for (int t = 0; t < 4; ++t)
				threads.emplace_back([&, t] {
					for (int i = 0; i < 100000; ++i)
					{
						const std::uint32_t name = racy.load();
						racy.store(name + 1);
						got[t].push_back(name);
					}
				});
			for (auto &thread : threads)
				thread.join();
			std::set<std::uint32_t> all;
			for (auto &list : got)
				for (auto name : list)
					duplicated |= !all.insert(name).second;
		}
		assert(duplicated);
	}
	// Reserving across the wrap: a name is never reserved after Generate wraps, or twice before
	{
		for (int round = 0; round < 50; ++round)
		{
			TextureNames names(TextureNames::kNone - 20000);
			std::vector<std::vector<std::uint32_t>> got(3);
			std::vector<std::thread> threads;
			for (int t = 0; t < 2; ++t)
				threads.emplace_back([&, t] { for (int i = 0; i < 30000; ++i) got[t].push_back(names.Reserve()); });
			// Generate runs through the end of the range, and for a little past it
			for (int i = 0; i < 40000 && !names.Wrapped(); ++i)
				got[2].push_back(names.Generate([](std::uint32_t) { return false; }));
			for (int i = 0; i < 100; ++i)
				got[2].push_back(names.Generate([](std::uint32_t n) { return n < 5; }));
			for (auto &thread : threads)
				thread.join();
			std::set<std::uint32_t> all;
			size_t count = 0;
			for (auto &list : got)
				for (auto name : list)
					if (name)
					{
						++count;
						all.insert(name);
					}
			// Every name from Reserve, and every name Generate took before it wrapped, is distinct. (The ones after the wrap
			// start over, and in the game are checked against the textures that exist.)
			assert(all.size() == count);
			// None of Reserve's names is from after the wrap
			for (int t = 0; t < 2; ++t)
				for (auto name : got[t])
					assert(name == 0 || name >= TextureNames::kNone - 20000);
			assert(names.Wrapped());
			assert(names.Reserve() == 0);
		}
	}
}

} // namespace

int main()
{
	Sizes();

	const Counts real = Compare(TextureHasChromakeyHole, 4000);
	assert(real.differences == 0);
	// The scenes do have holes, and have none
	std::printf("holes %d, no holes %d\n", real.holes, real.plain);
	assert(real.holes > 500 && real.plain > 1000);

	// Each defect shows
	assert(Compare(WrongAlphaAsIndex, 4000).differences > 0);
	assert(Compare(WrongSkipsLast, 4000).differences > 0);
	assert(Compare(WrongNever, 4000).differences > 0);

	Names();
	std::puts("viberant texture upload ok");
	return 0;
}
