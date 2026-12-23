// Xbox can leave GameMedia at Full while another app plays music.
#ifndef SRB2_UWP_MUSIC_SESSIONS_HPP
#define SRB2_UWP_MUSIC_SESSIONS_HPP

#include <atomic>
#include <cstdint>

#include "uwp_background_music.h"

namespace srb2::audio
{
// A successful poll with no playing music restores the system level immediately.
// Allow six missed 250 ms polls before ignoring a stalled or unavailable service.
class MusicSessionState
{
public:
	void publish(bool playing, std::uint64_t sampled_ms) noexcept
	{
		until_.store(playing ? sampled_ms + 1500 : 0, std::memory_order_relaxed);
	}

	int level(int system_level, std::uint64_t now_ms) const noexcept
	{
		return now_ms < until_.load(std::memory_order_relaxed) ? UWP_BGM_MUTED : system_level;
	}

private:
	static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
	std::atomic<std::uint64_t> until_ {0};
};
}

#endif
