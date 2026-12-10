// The layout of the objects (src/p_mobj.h): precipmobj_t and degenmobj_t share a prefix with mobj_t that shared code
// reads through an mobj_t pointer, and the fields the collision, interpolation, and sprite code read together are
// packed onto few cache lines. Runs without the engine: it includes only the headers that declare the structures.
// The same facts are compile-time checks in src/p_mobj.c; this test also shows its own checks catch a layout that
// breaks them (the master layout, a field out of place, a structure that grew).
#include "doomdef.h"
#include "p_mobj.h"
#include "r_defs.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#define CHECK(cond) \
	do \
	{ \
		if (!(cond)) \
		{ \
			std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
			assert(false); \
			std::abort(); \
		} \
	} while (0)

// Every field precipmobj_t shares with mobj_t, at one offset (except precipflags, which takes pmomz's place).
#define SHARED_FIELDS(X) \
	X(thinker) \
	X(x) \
	X(y) \
	X(z) \
	X(radius) \
	X(height) \
	X(old_x) \
	X(old_y) \
	X(old_z) \
	X(old_x2) \
	X(old_y2) \
	X(old_z2) \
	X(type) \
	X(info) \
	X(bnext) \
	X(bprev) \
	X(angle) \
	X(pitch) \
	X(roll) \
	X(old_angle) \
	X(old_pitch) \
	X(old_roll) \
	X(old_angle2) \
	X(old_pitch2) \
	X(old_roll2) \
	X(rollangle) \
	X(sprite) \
	X(frame) \
	X(sprite2) \
	X(anim_duration) \
	X(renderflags) \
	X(spritexscale) \
	X(spriteyscale) \
	X(spritexoffset) \
	X(spriteyoffset) \
	X(old_spritexscale) \
	X(old_spriteyscale) \
	X(old_spritexoffset) \
	X(old_spriteyoffset) \
	X(floorspriteslope) \
	X(lightlevel) \
	X(touching_sectorlist) \
	X(subsector) \
	X(floorz) \
	X(ceilingz) \
	X(floorrover) \
	X(ceilingrover) \
	X(floordrop) \
	X(ceilingdrop) \
	X(momx) \
	X(momy) \
	X(momz) \
	X(tics) \
	X(state) \
	X(flags)

#define SHARED_COUNT 55
static_assert(SHARED_COUNT == 0
#define X(f) + 1
	SHARED_FIELDS(X)
#undef X
	, "the list of shared fields");

#define SIZE_OF(t, f) sizeof(((t *)nullptr)->f)

static constexpr size_t kLine = 64;

struct Layout
{
	size_t mobj_size;
	std::map<std::string, size_t> mobj; // offset of each mobj_t field
	std::map<std::string, size_t> size; // size of each mobj_t field
	std::map<std::string, size_t> precip; // offset of each precipmobj_t field (named as in mobj_t)
	std::map<std::string, size_t> degen;
};

static Layout real_layout()
{
	Layout l;
	l.mobj_size = sizeof(mobj_t);
#define X(f) \
	l.mobj[#f] = offsetof(mobj_t, f); \
	l.size[#f] = SIZE_OF(mobj_t, f); \
	l.precip[#f] = offsetof(precipmobj_t, f);
	SHARED_FIELDS(X)
#undef X
	l.precip["pmomz"] = offsetof(precipmobj_t, precipflags);
	l.mobj["pmomz"] = offsetof(mobj_t, pmomz);
	l.size["pmomz"] = SIZE_OF(mobj_t, pmomz);
	l.degen["thinker"] = offsetof(degenmobj_t, thinker);
	l.degen["x"] = offsetof(degenmobj_t, x);
	l.degen["y"] = offsetof(degenmobj_t, y);
	l.degen["z"] = offsetof(degenmobj_t, z);
#define H(f) \
	l.mobj[#f] = offsetof(mobj_t, f); \
	l.size[#f] = SIZE_OF(mobj_t, f);
	H(flags2) H(eflags) H(frozen) H(punt_ref) H(player) H(reappear) H(health) H(snext) H(sprev)
	H(scale) H(old_scale) H(old_scale2) H(resetinterp)
	H(hitlag) H(destscale) H(owner) H(target) H(tracer) H(hnext) H(hprev) H(itnext)
#undef H
	return l;
}

static size_t end_of(const Layout &l, const char *f) { return l.mobj.at(f) + l.size.at(f); }

// What is wrong with the shared prefix; empty if nothing.
static std::vector<std::string> shared_problems(const Layout &l)
{
	std::vector<std::string> out;
	for (const auto &[name, off] : l.precip)
	{
		if (l.mobj.at(name) != off)
			out.push_back("precipmobj_t." + name + " is at " + std::to_string(off) + ", mobj_t's at " + std::to_string(l.mobj.at(name)));
	}
	for (const auto &[name, off] : l.degen)
	{
		if (l.mobj.at(name) != off)
			out.push_back("degenmobj_t." + name + " is at " + std::to_string(off) + ", mobj_t's at " + std::to_string(l.mobj.at(name)));
	}
	return out;
}

static size_t line_of(size_t offset) { return offset / kLine; }

// How many cache lines (counted from the start of the structure) the fields touch.
static size_t lines_touched(const Layout &l, std::initializer_list<const char *> fields)
{
	std::set<size_t> lines;
	for (const char *f : fields)
	{
		for (size_t line = line_of(l.mobj.at(f)); line <= line_of(end_of(l, f) - 1); line++)
			lines.insert(line);
	}
	return lines.size();
}

// What is wrong with the packing of the hot fields (x64 only); empty if nothing.
static std::vector<std::string> hot_problems(const Layout &l)
{
	std::vector<std::string> out;
	if (l.mobj_size > 784)
		out.push_back("mobj_t is " + std::to_string(l.mobj_size) + " bytes, past the level pool's 784");
	if (end_of(l, "radius") - l.mobj.at("x") != 16 || end_of(l, "radius") > 64)
		out.push_back("x, y, z, and radius are not contiguous in the first cache line");
	if (lines_touched(l, {"x", "y", "z", "radius"}) != 1)
		out.push_back("x, y, z, and radius are on more than one cache line");
	if (l.mobj.at("bnext") != end_of(l, "radius"))
		out.push_back("bnext does not immediately follow radius");
#ifndef PARANOIA
	if (lines_touched(l, {"x", "y", "z", "radius", "bnext"}) != 1 || end_of(l, "bnext") > 64)
		out.push_back("position, radius, and bnext do not fit in the first cache line");
#endif
	if (lines_touched(l, {"flags", "flags2", "eflags", "frozen", "punt_ref", "player", "reappear", "scale",
	                      "resetinterp", "hitlag", "destscale", "owner", "target", "tracer", "hnext", "hprev", "itnext"}) > 3)
		out.push_back("thinker entry checks touch more than three cache lines");
	const char *previous = "resetinterp";
	for (const char *field : {"hitlag", "destscale", "owner", "target", "tracer", "hnext", "hprev", "itnext"})
	{
		if (l.mobj.at(field) != end_of(l, previous))
			out.push_back(std::string(field) + " does not immediately follow " + previous);
		previous = field;
	}
	const size_t flags = l.mobj.at("flags");
	for (const char *f : {"flags", "flags2", "eflags", "frozen", "punt_ref", "player", "reappear", "health", "snext",
	                      "sprev", "scale", "old_scale", "old_scale2", "resetinterp"})
	{
		if (l.mobj.at(f) < flags || end_of(l, f) > flags + 72)
			out.push_back(std::string(f) + " is not within 72 bytes of flags");
	}
	// R_ResetMobjInterpolationState (from R_UpdateMobjInterpolators) reads these beside the position fields.
	if (lines_touched(l, {"scale", "old_scale", "old_scale2", "resetinterp", "player"}) != 1)
		out.push_back("the interpolation fields are on more than one cache line");
	// The position, flags, and the rest of what P_CheckPosition and HWR_Subsector read of an object: four lines, 0, 1, 4, and 5.
	if (lines_touched(l, {"x", "y", "z", "radius", "height", "flags", "flags2", "eflags", "frozen", "reappear", "punt_ref",
	                      "player"}) > 4)
		out.push_back("collision reads touch more than four cache lines");
	if (lines_touched(l, {"flags", "flags2", "eflags", "frozen"}) != 1)
		out.push_back("flags, flags2, eflags, and frozen are on more than one cache line");
	return out;
}

static void expect_clean(const char *what, const std::vector<std::string> &problems)
{
	for (const std::string &p : problems)
		std::fprintf(stderr, "%s: %s\n", what, p.c_str());
	CHECK(problems.empty());
}

static void expect_caught(const char *what, const std::vector<std::string> &problems)
{
	if (problems.empty())
		std::fprintf(stderr, "negative control not caught: %s\n", what);
	CHECK(!problems.empty());
}

// Writes each shared field of a precipmobj_t by its own name and reads the bytes back where mobj_t says it is.
static void shared_bytes_round_trip()
{
	precipmobj_t precip;
	std::memset(&precip, 0, sizeof precip);
	unsigned char tag = 1;
#define X(f) \
	std::memset(reinterpret_cast<unsigned char *>(&precip) + offsetof(precipmobj_t, f), tag++, SIZE_OF(precipmobj_t, f));
	SHARED_FIELDS(X)
#undef X
	std::memset(reinterpret_cast<unsigned char *>(&precip) + offsetof(precipmobj_t, precipflags), tag++, SIZE_OF(precipmobj_t, precipflags));
	// No field was overwritten by a later one: each still reads back its own tag at mobj_t's offset.
	tag = 1;
#define X(f) \
	{ \
		const unsigned char *p = reinterpret_cast<const unsigned char *>(&precip) + offsetof(mobj_t, f); \
		for (size_t i = 0; i < SIZE_OF(precipmobj_t, f); i++) \
			CHECK(p[i] == tag); \
		tag++; \
	}
	SHARED_FIELDS(X)
#undef X
	{
		const unsigned char *p = reinterpret_cast<const unsigned char *>(&precip) + offsetof(mobj_t, pmomz);
		for (size_t i = 0; i < SIZE_OF(precipmobj_t, precipflags); i++)
			CHECK(p[i] == tag);
	}
}

static void sector_origin_round_trip()
{
	degenmobj_t origin;
	std::memset(&origin, 0, sizeof origin);
	origin.x = 0x11111111;
	origin.y = 0x22222222;
	origin.z = 0x33333333;
	const unsigned char *base = reinterpret_cast<const unsigned char *>(&origin);
	fixed_t v;
	std::memcpy(&v, base + offsetof(mobj_t, x), sizeof v);
	CHECK(v == 0x11111111);
	std::memcpy(&v, base + offsetof(mobj_t, y), sizeof v);
	CHECK(v == 0x22222222);
	std::memcpy(&v, base + offsetof(mobj_t, z), sizeof v);
	CHECK(v == 0x33333333);
}

int main()
{
	const Layout real = real_layout();
	expect_clean("shared prefix", shared_problems(real));
	shared_bytes_round_trip();
	sector_origin_round_trip();

	// The placement of the hot fields is for 64-bit builds, where the structure is 760 bytes in Release and 768 with PARANOIA (at most the 784-byte pools in z_zone.cpp).
	if (sizeof(void *) != 8)
	{
		std::printf("mobj-layout: not a 64-bit build, hot field placement not checked\n");
		return 0;
	}
	expect_clean("hot fields", hot_problems(real));

	// Negative controls: the checks above must fail on layouts that break each rule.
	{
		Layout l = real;
		l.precip["radius"] += 4;
		expect_caught("precipmobj_t.radius out of place", shared_problems(l));
	}
	{
		Layout l = real;
		l.precip["flags"] = 264;
		expect_caught("precipmobj_t.flags at an old offset", shared_problems(l));
	}
	{
		Layout l = real;
		l.degen["z"] += 4;
		expect_caught("degenmobj_t.z out of place", shared_problems(l));
	}
	{
		Layout l = real;
		l.degen["x"] = 0;
		expect_caught("degenmobj_t.x out of place", shared_problems(l));
	}
	{
		Layout l = real;
		l.mobj["height"] = 268; // as if precipmobj_t moved but mobj_t did not (the master layout)
		expect_caught("mobj_t.height at the master offset", shared_problems(l));
	}
	// The master layout: radius after ceilingdrop, the rest scattered.
	Layout master = real;
	master.mobj["radius"] = 264;
	master.mobj["frozen"] = 744;
	master.mobj["reappear"] = 748;
	master.mobj["punt_ref"] = 752;
	master.mobj["player"] = 424;
	master.mobj["health"] = 392;
	master.mobj["snext"] = 352;
	master.mobj["sprev"] = 360;
	master.mobj["scale"] = 484;
	master.mobj["old_scale"] = 488;
	master.mobj["old_scale2"] = 492;
	master.mobj["resetinterp"] = 528;
	expect_caught("the master layout", hot_problems(master));
	{
		// Only radius and height moved beside the position, as in the first change
		Layout l = master;
		l.mobj["radius"] = 60;
		expect_caught("radius moved but the other hot fields scattered", hot_problems(l));
	}
	{
		Layout l = real;
		l.mobj_size = 792;
		expect_caught("mobj_t grew past the pool block", hot_problems(l));
	}
	{
		Layout l = real;
		l.mobj["radius"] = 64;
		expect_caught("radius on the second line", hot_problems(l));
	}
	for (const char *f : {"frozen", "reappear", "punt_ref", "player", "health", "snext", "sprev", "scale", "old_scale",
	                      "old_scale2", "resetinterp"})
	{
		Layout l = real;
		l.mobj[f] += 128; // one hot field far from the rest
		expect_caught(f, hot_problems(l));
	}
	{
		Layout l = real;
		l.mobj["resetinterp"] = 528;
		expect_caught("resetinterp left behind", hot_problems(l));
	}

	{
		Layout l = real;
		l.mobj["bnext"] = 96;
		expect_caught("bnext left on line 1", hot_problems(l));
	}
	for (const auto &[field, offset] : std::map<std::string, size_t>{{"owner", 752}, {"hitlag", 616}})
	{
		Layout l = real;
		l.mobj[field] = offset;
		expect_caught(field.c_str(), hot_problems(l));
	}
	for (const char *field : {"tracer", "destscale"})
	{
		Layout l = real;
		l.mobj[field] += 64;
		expect_caught(field, hot_problems(l));
	}

	std::printf("mobj-layout: mobj_t %zu bytes, precipmobj_t %zu bytes, flags at %zu; %zu cache lines for the interpolation fields\n",
		sizeof(mobj_t), sizeof(precipmobj_t), offsetof(mobj_t, flags),
		lines_touched(real, {"scale", "old_scale", "old_scale2", "resetinterp", "player"}));
	for (const char *field : {"x", "y", "z", "radius", "bnext", "flags", "resetinterp", "hitlag", "destscale",
	                          "owner", "target", "tracer", "hnext", "hprev", "itnext"})
		std::printf("  %s: 0x%zx..0x%zx\n", field, real.mobj.at(field), end_of(real, field) - 1);
	std::printf("  thinker_t: %zu bytes\n", sizeof(thinker_t));
	return 0;
}
