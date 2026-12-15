#ifndef SRB2_AUDIO_BACKGROUND_MUSIC_FADE_HPP
#define SRB2_AUDIO_BACKGROUND_MUSIC_FADE_HPP

#include <atomic>
#include <cstddef>

#include "filter.hpp"

namespace srb2::audio
{

enum class BackgroundMusicLevel : int
{
	kFull = 0,
	kLow = 1,
	kMuted = 2
};

constexpr float target_gain(BackgroundMusicLevel level) noexcept
{
	switch (level)
	{
	case BackgroundMusicLevel::kMuted:
		return 0.f;
	case BackgroundMusicLevel::kLow:
		return 0.25f;
	default:
		return 1.f;
	}
}

class BackgroundMusicFade final : public Filter<2, 2>
{
public:
	explicit BackgroundMusicFade(float fade_out_seconds = 0.5f, float fade_in_seconds = 0.75f,
		std::size_t sample_rate = kSampleRate) noexcept;

	// Only set_level and target_level may run concurrently with the audio callback.
	void set_level(BackgroundMusicLevel level) noexcept;
	BackgroundMusicLevel target_level() const noexcept;
	void reset_level(BackgroundMusicLevel level) noexcept;
	float current_gain() const noexcept { return static_cast<float>(current_gain_); }

	std::size_t filter(tcb::span<Sample<2>> input_buffer, tcb::span<Sample<2>> buffer) override final;

private:
	static_assert(std::atomic<int>::is_always_lock_free);
	std::atomic<int> target_level_ {static_cast<int>(BackgroundMusicLevel::kFull)};
	double current_gain_ = 1.0;
	float fade_out_seconds_;
	float fade_in_seconds_;
	std::size_t sample_rate_;
};

} // namespace srb2::audio

#endif
