// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file  k_hud_track_sight.hpp
/// \brief Sight checks for the target HUD (k_hud_track.cpp): what a view asks of P_CheckSight, asked once per tic
///
/// The target HUD asks P_CheckSight(stplyr->mo, mobj) for every racer's nametag, every tracked object, and every
/// target it draws, on every frame, and the answer only changes when the game logic runs: the 2D HUD is drawn after
/// R_RestoreLevelInterpolators, so mobjs, sectors, FOFs, and polyobjects are all at their exact tic values (mobjs are
/// never interpolated in place), and the HUD hooks can't write to any of them. At 60 FPS over 35 Hz logic, the same
/// question is therefore asked about 1.7 times per tic, and twice in one frame for an object that is both tracked and
/// has a nametag. The cache answers it once per tic and per (looker, target) pair.
///
/// The cache is only as good as its invalidation, so it asks more than "has the tic changed". An entry is used only
/// while the level stamp (the tic, the level time, when the level started, which map and game state, and the sector
/// array) is the one it was stored under, and only while both mobjs still have the position, height, and subsector it
/// was stored with. Anything else asks P_CheckSight again. P_CheckSight reads nothing but those and the level's
/// geometry, which only the game logic moves, and its one side effect (a validcount that nothing else compares to
/// anything but itself within one walk) doesn't matter to the game, as it already differed with the frame rate.

#ifndef __K_HUD_TRACK_SIGHT_HPP__
#define __K_HUD_TRACK_SIGHT_HPP__

#include <array>
#include <cstddef>
#include <cstdint>

#include "doomdef.h"
#include "doomstat.h"
#include "g_game.h"
#include "g_state.h"
#include "p_mobj.h"
#include "p_tick.h"
#include "r_defs.h"
#include "r_state.h"

namespace srb2::hud_sight
{

// BEGIN SIGHT CACHE
// What P_CheckSight reads of a mobj
struct Pose
{
	fixed_t x, y, z, height;
	const subsector_t* subsector;

	static Pose of(const mobj_t* mobj) { return {mobj->x, mobj->y, mobj->z, mobj->height, mobj->subsector}; }

	bool operator==(const Pose& other) const
	{
		return x == other.x
			&& y == other.y
			&& z == other.z
			&& height == other.height
			&& subsector == other.subsector;
	}
};

// What identifies the level's state: the geometry P_CheckSight reads moves only when a tic runs, and a new level
// is a new level stamp even when it starts on the same tic with the same arrays.
struct LevelStamp
{
	tic_t gametic_;
	tic_t leveltime_;
	tic_t levelstart_;
	INT16 gamemap_;
	gamestate_t gamestate_;
	const sector_t* sectors_;
	size_t numsectors_;

	static LevelStamp now()
	{
		return {gametic, leveltime, levelstarttic, gamemap, gamestate, sectors, numsectors};
	}

	bool operator==(const LevelStamp& other) const
	{
		return gametic_ == other.gametic_
			&& leveltime_ == other.leveltime_
			&& levelstart_ == other.levelstart_
			&& gamemap_ == other.gamemap_
			&& gamestate_ == other.gamestate_
			&& sectors_ == other.sectors_
			&& numsectors_ == other.numsectors_;
	}
};

class SightCache
{
public:
	// Asks raw() whether looker sees target, or says what it said for the same pair earlier in this tic. raw() is
	// P_CheckSight. A pair that doesn't fit in the table (all kProbes slots from its home are taken by others) is
	// asked every time, which is as correct, only slower.
	template <typename Raw>
	bool check(const mobj_t* looker, const mobj_t* target, Raw&& raw)
	{
		if (looker == nullptr || target == nullptr)
		{
			return raw();
		}

		const LevelStamp now = LevelStamp::now();

		if (!valid_ || !(stamp_ == now))
		{
			slots_.fill(Slot {});
			stamp_ = now;
			valid_ = true;
		}

		const Pose lookerPose = Pose::of(looker);
		const Pose targetPose = Pose::of(target);

		Slot* open = nullptr;
		const std::size_t home = hash(looker, target);

		for (std::size_t probe = 0; probe < kProbes; ++probe)
		{
			Slot& slot = slots_[(home + probe) % kSlots];

			if (!slot.used)
			{
				open = &slot;
				break;
			}

			if (slot.looker == looker && slot.target == target)
			{
				if (slot.lookerPose == lookerPose && slot.targetPose == targetPose)
				{
					return slot.result;
				}

				// The same pair, but one of them isn't where the answer was found: ask again, and keep the newer answer.
				open = &slot;
				break;
			}
		}

		const bool result = raw();

		if (open != nullptr)
		{
			*open = Slot {true, looker, target, lookerPose, targetPose, result};
		}

		return result;
	}

private:
	static constexpr std::size_t kSlots = 128;
	static constexpr std::size_t kProbes = 32;

	struct Slot
	{
		bool used = false;
		const mobj_t* looker = nullptr;
		const mobj_t* target = nullptr;
		Pose lookerPose {};
		Pose targetPose {};
		bool result = false;
	};

	static std::size_t hash(const mobj_t* looker, const mobj_t* target)
	{
		std::uint64_t h = (static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(looker)) * 0x9E3779B97F4A7C15ULL)
			^ (static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target)) * 0xBF58476D1CE4E5B9ULL);
		h ^= h >> 30;
		h *= 0x94D049BB133111EBULL;
		return static_cast<std::size_t>(h >> 57);
	}

	std::array<Slot, kSlots> slots_ {};
	LevelStamp stamp_ {};
	bool valid_ = false;
};

// Whether a racer's nametag is drawn, which asks the cheapest question first: the tests that need only the racer (a
// spectator, hidden on this screen, too far), then where the tag lands on the screen, and only for a tag that does
// land on it, whether the racer can be seen. Racers behind the camera or off to the side are most of them, and the
// sight check is by far the most expensive of the three.
template <typename Candidate, typename Project, typename Seen>
bool nametag_shown(Candidate&& candidate, Project&& landsOnScreen, Seen&& inSight)
{
	if (!candidate())
	{
		return false;
	}

	if (!landsOnScreen())
	{
		return false;
	}

	return inSight();
}
// END SIGHT CACHE

} // namespace srb2::hud_sight

#endif // __K_HUD_TRACK_SIGHT_HPP__
