#include "background_music_fade.hpp"

#include <algorithm>
#include <cmath>

namespace srb2::audio
{

BackgroundMusicFade::BackgroundMusicFade(float fade_out_seconds, float fade_in_seconds, std::size_t sample_rate) noexcept
	: fade_out_seconds_(fade_out_seconds), fade_in_seconds_(fade_in_seconds), sample_rate_(sample_rate)
{
}

void BackgroundMusicFade::set_level(BackgroundMusicLevel level) noexcept
{
	target_level_.store(static_cast<int>(level), std::memory_order_release);
}

BackgroundMusicLevel BackgroundMusicFade::target_level() const noexcept
{
	return static_cast<BackgroundMusicLevel>(target_level_.load(std::memory_order_acquire));
}

void BackgroundMusicFade::reset_level(BackgroundMusicLevel level) noexcept
{
	set_level(level);
	current_gain_ = target_gain(level);
}

std::size_t BackgroundMusicFade::filter(tcb::span<Sample<2>> input_buffer, tcb::span<Sample<2>> buffer)
{
	const std::size_t count = std::min(input_buffer.size(), buffer.size());
	const double target = target_gain(target_level());
	std::size_t i = 0;
	if (current_gain_ != target)
	{
		const bool fading_out = target < current_gain_;
		const float seconds = fading_out ? fade_out_seconds_ : fade_in_seconds_;
		if (!std::isfinite(seconds) || seconds <= 0.f || sample_rate_ == 0)
			current_gain_ = target;
		else
		{
			// Accumulate in double so rounding over tens of thousands of samples
			// cannot shift the endpoint by several frames at 44.1 kHz.
			const double step = 1.0 / (static_cast<double>(seconds) * static_cast<double>(sample_rate_));
			for (; i < count && current_gain_ != target; ++i)
			{
				if (std::abs(target - current_gain_) <= step * (1.0 + 1e-6))
					current_gain_ = target;
				else
					current_gain_ += fading_out ? -step : step;
				buffer[i] = input_buffer[i] * current_gain();
			}
		}
	}

	if (i == count)
		return count;

	// Filter::generate has already pulled the music, even when the entire buffer is silent.
	if (target == 0.0)
		std::fill(buffer.begin() + i, buffer.begin() + count, Sample<2> {0.f, 0.f});
	else if (target == 1.0)
	{
		if (input_buffer.data() != buffer.data())
			std::copy(input_buffer.begin() + i, input_buffer.begin() + count, buffer.begin() + i);
	}
	else
		for (; i < count; ++i)
			buffer[i] = input_buffer[i] * current_gain();
	return count;
}

} // namespace srb2::audio
