// Drive the production filter and mixer without an audio device or WinRT.
#include "audio/background_music_fade.hpp"
#include "audio/gain.hpp"
#include "audio/mixer.hpp"
#include "uwp_music_sessions.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

namespace
{
using namespace srb2::audio;
using Level = BackgroundMusicLevel;
using Stereo = Sample<2>;
constexpr float kEpsilon = 2e-7f;

// Split ramps across callbacks, including one that spans the end of the ramp.
std::vector<Stereo> render(BackgroundMusicFade& fade, std::size_t count)
{
	std::vector<Stereo> input(257, Stereo {1.f, -0.5f});
	std::vector<Stereo> output(count);
	for (std::size_t i = 0; i < count; i += input.size())
	{
		const auto n = std::min(input.size(), count - i);
		assert(fade.filter(input, {output.data() + i, n}) == n);
	}
	for (const auto& sample : output)
		assert(sample.amplitudes[1] == -0.5f * sample.amplitudes[0]);
	assert(output.back().amplitudes[0] == fade.current_gain());
	return output;
}

bool smooth(const std::vector<Stereo>& samples, float previous, float max_step)
{
	for (const auto& sample : samples)
	{
		const float gain = sample.amplitudes[0];
		if (!std::isfinite(gain) || std::abs(gain - previous) > max_step + kEpsilon)
			return false;
		previous = gain;
	}
	return true;
}

void ramp(BackgroundMusicFade& fade, Level level, float end, std::size_t frames)
{
	const float start = fade.current_gain();
	fade.set_level(level);
	assert(fade.target_level() == level);
	assert(fade.current_gain() == start);
	const auto samples = render(fade, frames + 512);
	const float step = (end - start) / frames;
	assert(smooth(samples, start, std::abs(step)));
	float previous = start;
	for (std::size_t i = 0; i < frames; ++i)
	{
		const float gain = samples[i].amplitudes[0];
		assert(step < 0 ? gain < previous : gain > previous);
		assert(std::abs(gain - (start + step * (i + 1))) < kEpsilon);
		previous = gain;
	}
	assert(samples[frames - 2].amplitudes[0] != end);
	for (std::size_t i = frames - 1; i < samples.size(); ++i)
		assert(samples[i].amplitudes[0] == end);
}

void defaults()
{
	BackgroundMusicFade fade;
	assert(fade.target_level() == Level::kFull && fade.current_gain() == 1.f);
	Stereo input[] = {{0.f, -0.f}, {-0.375f, 0.13f}, {1.2f, -1.5f}};
	Stereo output[3] {};
	assert(fade.filter(input, output) == 3);
	assert(std::memcmp(input, output, sizeof(input)) == 0);

	fade.reset_level(Level::kMuted);
	assert(fade.target_level() == Level::kMuted && fade.current_gain() == 0.f);
	for (const auto& sample : render(fade, 1024))
		assert(sample.amplitudes[0] == 0.f && sample.amplitudes[1] == 0.f);

	constexpr std::size_t out = kSampleRate / 2;
	constexpr std::size_t in = 3 * kSampleRate / 4;
	ramp(fade, Level::kFull, 1.f, in);
	ramp(fade, Level::kMuted, 0.f, out);
	ramp(fade, Level::kFull, 1.f, in);

	// Negative control. A switch that mutes instantly has the right endpoints but must fail smoothness.
	std::vector<Stereo> jump(out, Stereo {0.f, 0.f});
	jump.front() = Stereo {1.f, -0.5f};
	assert(!smooth(jump, 1.f, 1.f / out));
}

void duck_and_reverse()
{
	BackgroundMusicFade fade(0.5f, 0.75f, 128);
	ramp(fade, Level::kLow, 0.25f, 48);
	ramp(fade, Level::kMuted, 0.f, 16);
	ramp(fade, Level::kLow, 0.25f, 24);
	ramp(fade, Level::kFull, 1.f, 72);

	fade.set_level(Level::kMuted);
	assert(smooth(render(fade, 32), 1.f, 1.f / 64));
	assert(fade.current_gain() == 0.5f);
	fade.set_level(Level::kFull);
	assert(smooth(render(fade, 24), 0.5f, 1.f / 96));
	assert(fade.current_gain() == 0.75f);
	ramp(fade, Level::kMuted, 0.f, 48);
	ramp(fade, static_cast<Level>(99), 1.f, 96);
}

void sessions()
{
	MusicSessionState state;
	BackgroundMusicFade fade(0.5f, 0.75f, 128);
	assert(state.level(UWP_BGM_FULL, 0) == UWP_BGM_FULL);
	assert(state.level(UWP_BGM_LOW, 50) == UWP_BGM_LOW);
	state.publish(true, 100);
	assert(state.level(UWP_BGM_FULL, 120) == UWP_BGM_MUTED);
	assert(state.level(UWP_BGM_LOW, 120) == UWP_BGM_MUTED);
	ramp(fade, static_cast<Level>(state.level(UWP_BGM_FULL, 120)), 0.f, 64);
	state.publish(true, 350);
	assert(state.level(UWP_BGM_FULL, 1600) == UWP_BGM_MUTED);
	state.publish(false, 1601);
	assert(state.level(UWP_BGM_MUTED, 1601) == UWP_BGM_MUTED);
	assert(state.level(UWP_BGM_LOW, 1601) == UWP_BGM_LOW);
	ramp(fade, static_cast<Level>(state.level(UWP_BGM_FULL, 1601)), 1.f, 96);

	// A stalled worker must not hold the music silent. A late result
	// carries its original sampling time, not the time the query finished.
	state.publish(true, 2000);
	assert(state.level(UWP_BGM_FULL, 3499) == UWP_BGM_MUTED);
	assert(state.level(UWP_BGM_FULL, 3500) == UWP_BGM_FULL);
	state.publish(true, 2500);
	assert(state.level(UWP_BGM_LOW, 14000) == UWP_BGM_LOW);
}

void instant(BackgroundMusicFade& fade)
{
	fade.set_level(Level::kMuted);
	assert(render(fade, 1).front().amplitudes[0] == 0.f);
	fade.set_level(Level::kFull);
	assert(render(fade, 1).front().amplitudes[0] == 1.f);
}

struct Constant : Source<2>
{
	std::size_t frames = 0;

	std::size_t generate(tcb::span<Stereo> buffer) override
	{
		frames += buffer.size();
		std::fill(buffer.begin(), buffer.end(), Stereo {1.f, 1.f});
		return buffer.size();
	}
};

void isolation()
{
	auto music = std::make_shared<Constant>();
	auto volume = std::make_shared<Gain<2>>();
	auto fade = std::make_shared<BackgroundMusicFade>(0.5f, 0.75f, 128);
	volume->bind(music);
	fade->bind(volume);
	Mixer<2> master;
	master.add_source(fade);
	master.add_source(std::make_shared<Constant>()); // Sound effects

	Stereo output[128];
	auto mix = [&] {
		const auto before = music->frames;
		assert(master.generate(output) == 128);
		assert(music->frames == before + 128);
		for (const auto& sample : output)
			assert(sample.amplitudes[0] == sample.amplitudes[1]);
		return output[127].amplitudes[0];
	};
	assert(mix() == 2.f);
	volume->gain(0.5f);
	assert(mix() == 1.5f); // Gain interpolates to the user's volume within the block.
	fade->set_level(Level::kLow);
	assert(mix() == 1.125f);
	fade->set_level(Level::kMuted);
	assert(mix() == 1.f);
	volume->gain(0.25f);
	assert(mix() == 1.f);
	for (const auto& sample : output)
		assert(sample.amplitudes[0] == 1.f);
	fade->set_level(Level::kFull);
	assert(mix() == 1.25f);
}
} // namespace

int main()
{
	defaults();
	sessions();
	duck_and_reverse();
	BackgroundMusicFade zero_duration(0.f, 0.f);
	BackgroundMusicFade negative_duration(-1.f, -1.f);
	BackgroundMusicFade nan_duration(std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity());
	BackgroundMusicFade zero_rate(0.5f, 0.75f, 0);
	instant(zero_duration);
	instant(negative_duration);
	instant(nan_duration);
	instant(zero_rate);
	isolation();
}
