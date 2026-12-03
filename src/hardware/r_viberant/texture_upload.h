// DR. ROBOTNIK'S RING RACERS
// This program is free software distributed under the GNU General Public License, version 2.

#ifndef RR_TEXTURE_UPLOAD_H
#define RR_TEXTURE_UPLOAD_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

// What the main thread works out about a texture when it queues the upload for the driver thread, and the names it
// gives the texture. No dependencies, so that a native test can run it against the driver's own loop.
namespace rr_viberant
{

// GLTextureFormat_t's values (hw_data.h)
enum TextureFormatValue : int
{
	kTexFormatP8 = 0x01, kTexFormatAP88 = 0x02, kTexFormatRGBA = 0x10, kTexFormatAlpha8 = 0x20,
	kTexFormatAlphaIntensity88 = 0x22,
};

// How many bytes of source data UpdateTextureInternal reads for a texture of this format: false for the formats it
// doesn't convert (it logs those), which the main thread uploads itself.
inline bool TextureSourceBytes(int format, size_t width, size_t height, size_t *bytes)
{
	switch (format)
	{
	case kTexFormatP8:
	case kTexFormatAlpha8:
		*bytes = width * height;
		return true;
	case kTexFormatAP88:
	case kTexFormatAlphaIntensity88:
		*bytes = width * height * 2;
		return true;
	case kTexFormatRGBA:
		*bytes = width * height * 4;
		return true;
	}
	return false;
}

// Whether UpdateTextureInternal's conversion finds a hole: a palette index equal to the chromakey in a texture that is
// chromakeyed. Those textures get TF_TRANSPARENT, which the main thread reads right after the upload. Only the formats
// that have palette indices can have holes; AP_88's index is the first byte of each pair.
inline bool TextureHasChromakeyHole(int format, const std::uint8_t *data, size_t width, size_t height, std::uint8_t chromakey)
{
	if (!data || !width || !height)
		return false;
	if (format == kTexFormatP8)
		return std::memchr(data, chromakey, width * height) != nullptr;
	if (format == kTexFormatAP88)
	{
		for (size_t i = 0, count = width * height; i < count; ++i)
			if (data[i * 2] == chromakey)
				return true;
	}
	return false;
}

// The names textures go by. The main thread reserves the name of a texture it queues, and the thread that owns the
// textures generates the others, so both draw from one counter and a name is never given twice. Names run from 1 to
// kNone - 1. Once the counter has been through all of them, a name must be checked against the textures that exist, which
// only the owning thread can do, so from then on Reserve gives none and the main thread uploads for itself.
class TextureNames
{
public:
	static constexpr std::uint32_t kNone = 0xFFFFFFFFu;

	// From any thread: a new name, or 0 for none
	std::uint32_t Reserve()
	{
		std::uint32_t name = next.load();
		do
		{
			// After the counter: a counter that restarted was marked as wrapped first
			if (wrapped.load() || name == 0 || name >= kNone - 1)
				return 0;
		} while (!next.compare_exchange_weak(name, name + 1));
		return name;
	}

	// From the thread that owns the textures. Takes the next name that isn't 0, kNone, or in use.
	template<class InUse>
	std::uint32_t Generate(InUse inUse)
	{
		std::uint32_t name;
		do
		{
			name = next.fetch_add(1);
			if (name + 1 == kNone)
			{
				wrapped.store(true);
				next.store(1);
			}
		} while (name == 0 || name == kNone || inUse(name));
		return name;
	}

	bool Wrapped() const { return wrapped.load(); }

	// The first name is for tests of the end of the range
	explicit TextureNames(std::uint32_t first = 1) : next(first) {}

private:
	std::atomic<std::uint32_t> next;
	std::atomic<bool> wrapped{false};
};

} // namespace rr_viberant

#endif
