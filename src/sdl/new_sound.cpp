// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// Copyright (C) 2025 by Ronald "Eidolon" Kinard
// Copyright (C) 2025 by Kart Krew
//
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------

#include <algorithm>
// [UWP]: For timing the sound preload.
#include <chrono>
#include <cmath>
#include <memory>
// [UWP]: For holding the sound bytes.
#include <vector>

#include <SDL.h>
#include <tracy/tracy/Tracy.hpp>

#ifdef _UWP
// [UWP]: Apply the GameMedia sound level to the music branch.
#include "../audio/background_music_fade.hpp"
// [UWP]: Only run labeled pauses when requested for this launch.
#include <cstdio>
#include <string>
#endif
#include "../audio/chunk_load.hpp"
#include "../audio/gain.hpp"
#include "../audio/mixer.hpp"
#include "../audio/music_player.hpp"
#include "../audio/resample.hpp"
#include "../audio/sound_chunk.hpp"
#include "../audio/sound_effect_player.hpp"
#include "../cxxutil.hpp"
#include "../io/streams.hpp"

#ifdef SRB2_CONFIG_ENABLE_WEBM_MOVIES
#include "../m_avrecorder.hpp"
#endif

#include "../doomdef.h"
#include "../i_sound.h"
// [UWP]: For I_OutputMsg in the sound preload.
#include "../i_system.h"
#ifdef _UWP
// [UWP]: One-shot audio timing diagnostic.
#include "../i_uwpdata.h"
#include "../uwp_xaudio_probe.h"
#include <mutex>
#include "../console.h"
#endif
#include "../m_misc.h"
#include "../s_sound.h"
#include "../sounds.h"
#include "../w_wad.h"
#include "../z_zone.h"

using std::make_shared;
using std::make_unique;
using std::shared_ptr;
using std::unique_ptr;
using std::vector;

using srb2::audio::Gain;
using srb2::audio::Mixer;
using srb2::audio::MusicPlayer;
using srb2::audio::Resampler;
using srb2::audio::Sample;
using srb2::audio::SoundChunk;
using srb2::audio::SoundEffectPlayer;
using srb2::audio::Source;
using namespace srb2;
using namespace srb2::io;

namespace
{
class SdlAudioStream final
{
	SDL_AudioStream* stream_;
public:
	SdlAudioStream(const SDL_AudioFormat format, const Uint8 channels, const int src_rate, const SDL_AudioFormat dst_format, const Uint8 dst_channels, const int dst_rate) noexcept
	{
		stream_ = SDL_NewAudioStream(format, channels, src_rate, dst_format, dst_channels, dst_rate);
	}
	SdlAudioStream(const SdlAudioStream&) = delete;
	SdlAudioStream(SdlAudioStream&&) = default;
	SdlAudioStream& operator=(const SdlAudioStream&) = delete;
	SdlAudioStream& operator=(SdlAudioStream&&) = default;
	~SdlAudioStream()
	{
		SDL_FreeAudioStream(stream_);
	}

	void put(tcb::span<const std::byte> buf)
	{
		int result = SDL_AudioStreamPut(stream_, buf.data(), buf.size_bytes());
		if (result < 0)
		{
			char errbuf[512];
			SDL_GetErrorMsg(errbuf, sizeof(errbuf));
			throw std::runtime_error(errbuf);
		}
	}

	size_t available() const
	{
		int result = SDL_AudioStreamAvailable(stream_);
		if (result < 0)
		{
			char errbuf[512];
			SDL_GetErrorMsg(errbuf, sizeof(errbuf));
			throw std::runtime_error(errbuf);
		}
		return result;
	}

	size_t get(tcb::span<std::byte> out)
	{
		int result = SDL_AudioStreamGet(stream_, out.data(), out.size_bytes());
		if (result < 0)
		{
			char errbuf[512];
			SDL_GetErrorMsg(errbuf, sizeof(errbuf));
			throw std::runtime_error(errbuf);
		}
		return result;
	}

	void clear() noexcept
	{
		SDL_AudioStreamClear(stream_);
	}
};

class SdlVoiceStreamPlayer : public Source<2>
{
	SdlAudioStream stream_;
	float volume_ = 1.0f;
	float sep_ = 0.0f;
	bool terminal_ = true;

public:
	SdlVoiceStreamPlayer() : stream_(AUDIO_F32SYS, 1, 48000, AUDIO_F32SYS, 2, 44100) {}
	virtual ~SdlVoiceStreamPlayer() = default;

	virtual std::size_t generate(tcb::span<Sample<2>> buffer) override
	{
		size_t written = stream_.get(tcb::as_writable_bytes(buffer)) / sizeof(Sample<2>);

		for (size_t i = written; i < buffer.size(); i++)
		{
			buffer[i] = {0.f, 0.f};
		}

		// Apply gain de-popping if the last generation was terminal
		if (terminal_)
		{
			for (size_t i = 0; i < std::min<size_t>(16, written); i++)
			{
				buffer[i].amplitudes[0] *= (float)(i) / 16;
				buffer[i].amplitudes[1] *= (float)(i) / 16;
			}
			terminal_ = false;
		}

		if (written < buffer.size())
		{
			terminal_ = true;
		}

		for (size_t i = 0; i < written; i++)
		{
			float sep_pan = ((sep_ + 1.f) / 2.f) * (3.14159 / 2.f);

			float left_scale = std::cos(sep_pan);
			float right_scale = std::sin(sep_pan);
			buffer[i] = {std::clamp(buffer[i].amplitudes[0] * volume_ * left_scale, -1.f, 1.f), std::clamp(buffer[i].amplitudes[1] * volume_ * right_scale, -1.f, 1.f)};
		}

		return buffer.size();
	};

	SdlAudioStream& stream() noexcept { return stream_; }

	void set_properties(float volume, float sep) noexcept
	{
		volume_ = volume;
		sep_ = sep;
	}
};

} // namespace

// extern in i_sound.h
UINT8 sound_started = false;

static unique_ptr<Gain<2>> master_gain;
static shared_ptr<Mixer<2>> master;
static shared_ptr<Mixer<2>> mixer_sound_effects;
static shared_ptr<Mixer<2>> mixer_music;
static shared_ptr<Mixer<2>> mixer_voice;
static shared_ptr<MusicPlayer> music_player;
static shared_ptr<Resampler<2>> resample_music_player;
static shared_ptr<Gain<2>> gain_sound_effects;
static shared_ptr<Gain<2>> gain_music_player;
static shared_ptr<Gain<2>> gain_music_channel;
static shared_ptr<Gain<2>> gain_voice_channel;

static vector<shared_ptr<SoundEffectPlayer>> sound_effect_channels;
static vector<shared_ptr<SdlVoiceStreamPlayer>> player_voice_channels;

#ifdef SRB2_CONFIG_ENABLE_WEBM_MOVIES
static shared_ptr<srb2::media::AVRecorder> av_recorder;
#endif

static void (*music_fade_callback)();

// [UWP]: Keep the mixer lock recursive for nested song callbacks.
#ifdef _UWP
static std::recursive_mutex output_mutex;
static bool reported_output;
// [UWP]: Only the split test renders music on a second output.
static unique_ptr<Gain<2>> music_master;
static bool split_output, media_output;
#else
static SDL_AudioDeviceID g_device_id;
#endif // [UWP]: SDL output ID only exists on desktop.
static SDL_AudioDeviceID g_input_device_id;

#ifdef _UWP
namespace
{

// [UWP]: Only the main thread logs changes. The audio thread follows the monitor independently.
using srb2::audio::BackgroundMusicFade;
using srb2::audio::BackgroundMusicLevel;
shared_ptr<BackgroundMusicFade> background_music_fade;
int g_last_logged_bgm_level = UWP_BGM_FULL;

BackgroundMusicLevel to_bgm_level(int level)
{
	switch (level)
	{
	case UWP_BGM_MUTED:
		return BackgroundMusicLevel::kMuted;
	case UWP_BGM_LOW:
		return BackgroundMusicLevel::kLow;
	default:
		return BackgroundMusicLevel::kFull;
	}
}

const char* bgm_level_name(int level)
{
	switch (level)
	{
	case UWP_BGM_MUTED:
		return "Muted";
	case UWP_BGM_LOW:
		return "Low";
	default:
		return "Full";
	}
}

// [UWP]: The raw bytes of every lump of sounds.pk3, read once at startup. sounds.pk3 stays on the USB drive (the
// internal storage is small and shared), where a first play of a sound in a race would stall on a read of ~18 MB/s.
// Written once by I_UWPPreloadSounds, then only read, by the main thread that calls I_GetSfx.
struct HeldSounds
{
	UINT16 wad = UINT16_MAX;
	std::vector<std::byte> bytes;
	std::vector<size_t> offset; // by lump number
	std::vector<size_t> length; // by lump number; 0 if not held
};

HeldSounds g_held_sounds;

// The held bytes of the lump, or an empty span if it is not one of sounds.pk3's that was read
tcb::span<std::byte> held_sound(lumpnum_t lumpnum)
{
	const HeldSounds& held = g_held_sounds;
	const UINT16 lump = LUMPNUM(lumpnum);
	if (WADFILENUM(lumpnum) != held.wad || lump >= held.length.size() || held.length[lump] == 0)
		return {};
	// Not modified by loading a chunk from it
	return {const_cast<std::byte*>(held.bytes.data()) + held.offset[lump], held.length[lump]};
}

} // namespace

// [UWP]: Consume the trigger before delaying so normal launches stay fast.
static bool audio_probe;
static void audio_stage(const char* label)
{
	if (audio_probe)
	{
		CON_UWPAudioStage(label);
		I_OutputMsg("UWP audio test: end %s, GameMedia %s\n", label, bgm_level_name(I_UWPGetBackgroundMusicLevel()));
	}
}

void I_UWPPreloadSounds(void)
{
	// [UWP]: A missing trigger leaves startup unchanged.
	const char* local = I_UWPLocalFolder();
	if (local && *local)
	{
		const auto path = std::string(local) + PATHSEP + "ze-audio-probe.txt";
		if (auto* file = std::fopen(path.c_str(), "rb"))
		{
			const int mode = std::fgetc(file);
			std::fclose(file);
			audio_probe = std::remove(path.c_str()) == 0;
			split_output = audio_probe && mode == 'S';
			media_output = audio_probe && mode == 'M';
		}
	}
	audio_stage("A - Before sound preload");
	const auto start = std::chrono::steady_clock::now();
	constexpr size_t kMaxBytes = 512u * 1024 * 1024;

	UINT16 wad = UINT16_MAX;
	for (UINT16 i = 0; i < numwadfiles && wad == UINT16_MAX; i++)
	{
		if (!wadfiles[i] || wadfiles[i]->type != RET_PK3)
			continue;
		const char* name = wadfiles[i]->filename;
		for (const char* c = name; *c; c++)
		{
			if (*c == '/' || *c == '\\')
				name = c + 1;
		}
		if (!stricmp(name, "sounds.pk3"))
			wad = i;
	}
	if (wad == UINT16_MAX)
	{
		I_OutputMsg("UWP: sounds: sounds.pk3 is not loaded, so sounds are read as they are first played\n");
		return;
	}

	const wadfile_t* file = wadfiles[wad];
	struct Item
	{
		unsigned long position;
		UINT16 lump;
	};
	std::vector<Item> items;
	size_t total = 0;
	for (UINT16 lump = 0; lump < file->numlumps; lump++)
	{
		const lumpinfo_t& info = file->lumpinfo[lump];
		if (!info.fullname || info.size == 0)
			continue; // a folder, or empty
		items.push_back({info.position, lump});
		total += info.size;
	}
	if (total > kMaxBytes)
	{
		I_OutputMsg("UWP: sounds: sounds.pk3 is %.1f MB, too much to hold in memory\n", total / (1024.0 * 1024.0));
		return;
	}
	// So that the drive is read forward
	std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.position < b.position; });

	HeldSounds held;
	held.bytes.resize(total);
	held.offset.assign(file->numlumps, 0);
	held.length.assign(file->numlumps, 0);
	size_t used = 0;
	size_t read = 0;
	size_t failed = 0;
	for (const Item& item : items)
	{
		const size_t size = file->lumpinfo[item.lump].size;
		if (W_ReadLumpHeaderPwad(wad, item.lump, held.bytes.data() + used, 0, 0) == size)
		{
			held.offset[item.lump] = used;
			held.length[item.lump] = size;
			used += size;
			read++;
		}
		else
			failed++; // left to be read when it is played
	}
	held.bytes.resize(used);
	held.wad = wad;
	g_held_sounds = std::move(held);

	I_OutputMsg("UWP: sounds: read %u lumps, %.1f MB into memory in %.1f s\n", (unsigned)read, used / (1024.0 * 1024.0),
		std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
	if (failed)
		I_OutputMsg("UWP: sounds: %u lumps could not be read, and are read when played\n", (unsigned)failed);
}
#endif

void* I_GetSfx(sfxinfo_t* sfx)
{
	if (sfx->lumpnum == LUMPERROR)
		sfx->lumpnum = S_GetSfxLumpNum(sfx);
	sfx->length = W_LumpLength(sfx->lumpnum);

#ifdef _UWP
	// [UWP]: sounds.pk3's lumps are already in memory
	if (tcb::span<std::byte> held = held_sound(sfx->lumpnum); !held.empty())
	{
		std::optional<SoundChunk> chunk = srb2::audio::try_load_chunk(held);

		if (!chunk)
			return nullptr;

		return new SoundChunk {std::move(*chunk)};
	}
#endif

	std::byte* lump = static_cast<std::byte*>(W_CacheLumpNum(sfx->lumpnum, PU_SOUND));
	auto _ = srb2::finally([lump]() { Z_Free(lump); });

	tcb::span<std::byte> data_span(lump, sfx->length);
	std::optional<SoundChunk> chunk = srb2::audio::try_load_chunk(data_span);

	if (!chunk)
		return nullptr;

	SoundChunk* heap_chunk = new SoundChunk {std::move(*chunk)};

	return heap_chunk;
}

void I_FreeSfx(sfxinfo_t* sfx)
{
	if (sfx->data)
	{
		SoundChunk* chunk = static_cast<SoundChunk*>(sfx->data);
		auto _ = srb2::finally([chunk]() { delete chunk; });

		// Stop any channels playing this chunk
		for (auto& player : sound_effect_channels)
		{
			if (player->is_playing_chunk(chunk))
			{
				player->reset();
			}
		}
	}
	sfx->data = nullptr;
	sfx->lumpnum = LUMPERROR;
}

namespace
{

class SdlAudioLockHandle
{
public:
#ifdef _UWP
	// [UWP]: Serialize the XAudio2 producer with engine-side updates.
	SdlAudioLockHandle() { output_mutex.lock(); }
	~SdlAudioLockHandle() { output_mutex.unlock(); }
#else
	SdlAudioLockHandle() { SDL_LockAudioDevice(g_device_id); }
	~SdlAudioLockHandle() { SDL_UnlockAudioDevice(g_device_id); }
#endif // [UWP]: SDL only owns desktop output.
};

#ifdef TRACY_ENABLE
static const char* kAudio = "Audio";
#endif

void audio_callback(void* userdata, Uint8* buffer, int len)
{
#ifdef _UWP
	// [UWP]: XAudio2 calls this from a dedicated buffer producer.
	SdlAudioLockHandle lock;
	tracy::SetThreadName("XAudio2 mixer");
#else
	tracy::SetThreadName("SDL Audio Thread");
#endif
#ifdef _UWP
	I_UWPNoteThreadProcessor(UWPTHREAD_AUDIO); // [UWP]: Count where the audio thread ran, once per callback
#endif
	FrameMarkStart(kAudio);
	ZoneScoped;
	floatdenormalstate_t dtzstate = M_EnterFloatDenormalToZero();
	auto dtzrestore = srb2::finally([dtzstate] { M_ExitFloatDenormalToZero(dtzstate); });

	// The SDL Audio lock is implied to be held during callback.

	try
	{
		Sample<2>* float_buffer = reinterpret_cast<Sample<2>*>(buffer);
		size_t float_len = len / 8;

		for (size_t i = 0; i < float_len; i++)
		{
			float_buffer[i] = Sample<2> {0.f, 0.f};
		}

		if (!master_gain)
			return;

#ifdef _UWP
		// [UWP]: Follow changes even while the main thread is busy loading.
		if (background_music_fade)
			background_music_fade->set_level(to_bgm_level(I_UWPGetBackgroundMusicLevel()));
#endif
#ifdef _UWP
		// [UWP]: Only the music producer receives a non-null context.
		if (userdata)
			music_master->generate(tcb::span {float_buffer, float_len});
		else
#endif
			master_gain->generate(tcb::span {float_buffer, float_len});

		for (size_t i = 0; i < float_len; i++)
		{
			float_buffer[i] = {
				std::clamp(float_buffer[i].amplitudes[0], -1.f, 1.f),
				std::clamp(float_buffer[i].amplitudes[1], -1.f, 1.f),
			};
		}
#ifdef SRB2_CONFIG_ENABLE_WEBM_MOVIES
		if (!userdata && av_recorder) // [UWP]: Avoid duplicate recorder frames during the split test.
			av_recorder->push_audio_samples(tcb::span {float_buffer, float_len});
#endif
	}
	catch (...)
	{
	}

	FrameMarkEnd(kAudio);

	return;
}

void initialize_sound()
{
#ifdef _UWP
	// [UWP]: Display the completed step before the next audio operation.
	audio_stage("B - Sounds loaded");
#endif
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0)
	{
		CONS_Alert(CONS_ERROR, "Error initializing SDL Audio: %s\n", SDL_GetError());
		return;
	}

#ifndef _UWP
	// [UWP]: SDL output is disabled in this audio experiment.
	SDL_AudioSpec desired {};
	desired.format = AUDIO_F32SYS;
	desired.channels = 2;
	desired.samples = cv_soundmixingbuffersize.value;
	desired.freq = 44100;
	desired.callback = audio_callback;

#endif
#ifdef _UWP
	// [UWP]: Measure GameMedia before opening XAudio2 in case the stream changes audio priority.
	audio_stage("C - SDL ready");
	int initial_level;
	const int result = I_UWPStartBackgroundMusicMonitor(&initial_level);
	if (result == 0)
		I_OutputMsg("UWP: background music monitor: monitoring GameMedia (before opening output: %s)\n",
			bgm_level_name(initial_level));
	else
		I_OutputMsg("UWP: background music monitor: unavailable (0x%08X); game music will stay at full volume\n",
			static_cast<unsigned>(result));
	// [UWP]: Display the completed step before the next audio operation.
	audio_stage("D - Monitor ready");
	// [UWP]: No SDL output fallback in the comparison.
	int hr = I_XAOpen(audio_callback, media_output || split_output, split_output);
	I_OutputMsg("UWP: XAudio2 %s %s open 0x%08X, GameMedia %s\n",
		media_output || split_output ? "GameMedia" : "GameEffects", split_output ? "music" : "combined",
		static_cast<unsigned>(hr), bgm_level_name(I_UWPGetBackgroundMusicLevel()));
	if (split_output && hr >= 0)
	{
		audio_stage("E1 - Music output open");
		I_OutputMsg("UWP: XAudio2 music samples before effects: %llu\n", I_XAPlayed(true));
		hr = I_XAOpen(audio_callback, false, false);
		I_OutputMsg("UWP: XAudio2 GameEffects open 0x%08X\n", static_cast<unsigned>(hr));
	}
	initial_level = I_UWPGetBackgroundMusicLevel();
	if (hr < 0)
	{
		I_XAClose();
		I_UWPStopBackgroundMusicMonitor();
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		return;
	}
	reported_output = false;
	audio_stage(split_output ? "E2 - Both outputs open" : "E - XAudio2 open");
	I_OutputMsg("UWP: XAudio2 samples played at E: %llu\n", I_XAPlayed());
#else
	if ((g_device_id = SDL_OpenAudioDevice(NULL, SDL_FALSE, &desired, NULL, 0)) == 0)
	{
		CONS_Alert(CONS_ERROR, "Failed to open SDL Audio device: %s\n", SDL_GetError());
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		return;
	} // [UWP]: Desktop output failure path.
	SDL_PauseAudioDevice(g_device_id, SDL_FALSE);
#endif // [UWP]: Keep desktop playback on SDL.

	{
		SdlAudioLockHandle _;

		master_gain = make_unique<Gain<2>>();
		master = make_shared<Mixer<2>>();
		master_gain->bind(master);
		mixer_sound_effects = make_shared<Mixer<2>>();
		mixer_music = make_shared<Mixer<2>>();
		mixer_voice = make_shared<Mixer<2>>();
		music_player = make_shared<MusicPlayer>();
		resample_music_player = make_shared<Resampler<2>>(music_player, 1.f);
		gain_sound_effects = make_shared<Gain<2>>();
		gain_music_player = make_shared<Gain<2>>();
		gain_music_channel = make_shared<Gain<2>>();
		gain_voice_channel = make_shared<Gain<2>>();
		gain_sound_effects->bind(mixer_sound_effects);
		gain_music_player->bind(resample_music_player);
		gain_music_channel->bind(mixer_music);
		gain_voice_channel->bind(mixer_voice);
		master->add_source(gain_sound_effects);
#ifdef _UWP
		// [UWP]: Start at the reported level so music already muted at launch never plays aloud.
		background_music_fade = make_shared<BackgroundMusicFade>();
		background_music_fade->bind(gain_music_channel);
		background_music_fade->reset_level(to_bgm_level(initial_level));
		g_last_logged_bgm_level = initial_level;
		if (split_output)
		{
			music_master = make_unique<Gain<2>>();
			music_master->bind(background_music_fade);
		}
		else
			master->add_source(background_music_fade);
#else
		master->add_source(gain_music_channel);
#endif // [UWP]: Voice and sound effects bypass the music fade.
		master->add_source(gain_voice_channel);
		mixer_music->add_source(gain_music_player);
		sound_effect_channels.clear();
		for (size_t i = 0; i < static_cast<size_t>(cv_numChannels.value); i++)
		{
			shared_ptr<SoundEffectPlayer> player = make_shared<SoundEffectPlayer>();
			sound_effect_channels.push_back(player);
			mixer_sound_effects->add_source(player);
		}
		player_voice_channels.clear();
		for (size_t i = 0; i < MAXPLAYERS; i++)
		{
			shared_ptr<SdlVoiceStreamPlayer> player = make_shared<SdlVoiceStreamPlayer>();
			player_voice_channels.push_back(player);
			mixer_voice->add_source(player);
		}
	}

	sound_started = true;
#ifdef _UWP
	// [UWP]: The callback is running, before the first song.
	audio_stage("F - Mixer running");
	audio_probe = false;
#endif
}

} // namespace

void I_StartupSound(void)
{
	if (!sound_started)
		initialize_sound();
}

void I_ShutdownSound(void)
{
#ifdef _UWP
	// [UWP]: Join the producer before releasing the mix.
	I_XAClose();
	music_master.reset();
#else
	if (g_device_id)
	{
		SDL_CloseAudioDevice(g_device_id);
		g_device_id = 0;
	}
#endif // [UWP]: Capture remains on SDL.
	if (g_input_device_id)
	{
		SDL_CloseAudioDevice(g_input_device_id);
		g_input_device_id = 0;
	}

#ifdef _UWP
	// [UWP]: The audio callback has stopped, so it can no longer read the monitor or the filter.
	I_UWPStopBackgroundMusicMonitor();
	background_music_fade = nullptr;
	g_last_logged_bgm_level = UWP_BGM_FULL;
#endif

	master_gain = nullptr;
	master = nullptr;
	mixer_sound_effects = nullptr;
	mixer_music = nullptr;
	mixer_voice = nullptr;
	music_player = nullptr;
	resample_music_player = nullptr;
	gain_sound_effects = nullptr;
	gain_music_player = nullptr;
	gain_music_channel = nullptr;
	gain_voice_channel = nullptr;
	sound_effect_channels.clear();
	player_voice_channels.clear();

	SDL_QuitSubSystem(SDL_INIT_AUDIO);

	sound_started = false;
}

void I_UpdateSound(void)
{
#ifdef _UWP
	// [UWP]: Confirm that the output voice really consumed samples.
	if (!reported_output && (I_XAPlayed() || I_XAError()))
	{
		I_OutputMsg("UWP: XAudio2 samples played: %llu, error 0x%08X\n",
			I_XAPlayed(), static_cast<unsigned>(I_XAError()));
		if (split_output)
			I_OutputMsg("UWP: XAudio2 music samples played: %llu, error 0x%08X\n",
				I_XAPlayed(true), static_cast<unsigned>(I_XAError(true)));
		reported_output = true;
	}
	// [UWP]: Keep logging off the audio and WinRT callback threads.
	const int level = I_UWPGetBackgroundMusicLevel();
	if (level != g_last_logged_bgm_level)
	{
		I_OutputMsg("UWP: background music monitor: sound level changed from %s to %s\n",
			bgm_level_name(g_last_logged_bgm_level), bgm_level_name(level));
		g_last_logged_bgm_level = level;
	}
#endif

	// The SDL audio lock is re-entrant, so it is safe to lock twice
	// for the "fade to stop music" callback later.
	SdlAudioLockHandle _;

	if (music_fade_callback && !music_player->fading())
	{
		auto old_callback = music_fade_callback;
		music_fade_callback = nullptr;
		(old_callback());
	}
	return;
}

//
//  SFX I/O
//

INT32 I_StartSound(sfxenum_t id, UINT8 vol, UINT8 sep, UINT8 pitch, UINT8 priority, INT32 channel)
{
	(void) pitch;
	(void) priority;

	SdlAudioLockHandle _;

	if (channel >= 0 && static_cast<size_t>(channel) >= sound_effect_channels.size())
		return -1;

	shared_ptr<SoundEffectPlayer> player_channel;
	if (channel < 0)
	{
		// find a free sfx channel
		for (size_t i = 0; i < sound_effect_channels.size(); i++)
		{
			if (sound_effect_channels[i]->finished())
			{
				player_channel = sound_effect_channels[i];
				channel = i;
				break;
			}
		}
	}
	else
	{
		player_channel = sound_effect_channels[channel];
	}

	if (!player_channel)
		return -1;

	SoundChunk* chunk = static_cast<SoundChunk*>(S_sfx[id].data);
	if (chunk == nullptr)
		return -1;

	float vol_float = static_cast<float>(vol) / 255.f;
	float sep_float = static_cast<float>(sep) / 127.f - 1.f;

	player_channel->start(chunk, vol_float, sep_float);

	return channel;
}

void I_StopSound(INT32 handle)
{
	SdlAudioLockHandle _;

	if (sound_effect_channels.empty())
		return;

	if (handle < 0)
		return;

	size_t index = handle;

	if (index >= sound_effect_channels.size())
		return;

	sound_effect_channels[index]->reset();
}

boolean I_SoundIsPlaying(INT32 handle)
{
	SdlAudioLockHandle _;

	// Handle is channel index
	if (sound_effect_channels.empty())
		return 0;

	if (handle < 0)
		return 0;

	size_t index = handle;

	if (index >= sound_effect_channels.size())
		return 0;

	return sound_effect_channels[index]->finished() ? 0 : 1;
}

void I_UpdateSoundParams(INT32 handle, UINT8 vol, UINT8 sep, UINT8 pitch)
{
	(void) pitch;

	SdlAudioLockHandle _;

	if (sound_effect_channels.empty())
		return;

	if (handle < 0)
		return;

	size_t index = handle;

	if (index >= sound_effect_channels.size())
		return;

	shared_ptr<SoundEffectPlayer>& channel = sound_effect_channels[index];
	if (!channel->finished())
	{
		float vol_float = static_cast<float>(vol) / 255.f;
		float sep_float = static_cast<float>(sep) / 127.f - 1.f;
		channel->update(vol_float, sep_float);
	}
}

void I_SetSfxVolume(int volume)
{
	SdlAudioLockHandle _;
	float vol = static_cast<float>(volume) / 100.f;

	if (gain_sound_effects)
	{
		gain_sound_effects->gain(std::clamp(vol * vol * vol, 0.f, 1.f));
	}
}

void I_SetVoiceVolume(int volume)
{
	SdlAudioLockHandle _;
	float vol = static_cast<float>(volume) / 100.f;

	if (gain_voice_channel)
	{
		gain_voice_channel->gain(std::clamp(vol * vol * vol, 0.f, 1.f));
	}
}

void I_SetMasterVolume(int volume)
{
	SdlAudioLockHandle _;
	float vol = static_cast<float>(volume) / 100.f;

	if (master_gain)
	{
		master_gain->gain(std::clamp(vol * vol * vol, 0.f, 1.f));
#ifdef _UWP
		// [UWP]: Apply the same master volume to both outputs.
		if (music_master)
			music_master->gain(std::clamp(vol * vol * vol, 0.f, 1.f));
#endif
	}
}

/// ------------------------
//  MUSIC SYSTEM
/// ------------------------

void I_InitMusic(void)
{
	if (!sound_started)
		initialize_sound();

	SdlAudioLockHandle _;

	if (music_player != nullptr)
		*music_player = audio::MusicPlayer();
}

void I_ShutdownMusic(void)
{
	SdlAudioLockHandle _;

	if (music_player)
		*music_player = audio::MusicPlayer();
}

/// ------------------------
//  MUSIC PROPERTIES
/// ------------------------

const char* I_SongType(void)
{
	if (!music_player)
		return nullptr;

	SdlAudioLockHandle _;

	std::optional<audio::MusicType> music_type = music_player->music_type();

	if (music_type == std::nullopt)
	{
		return nullptr;
	}

	switch (*music_type)
	{
	case audio::MusicType::kOgg:
		return "OGG";
	case audio::MusicType::kMod:
		return "Mod";
	default:
		return nullptr;
	}
}

boolean I_SongPlaying(void)
{
	if (!music_player)
		return false;

	SdlAudioLockHandle _;

	return music_player->music_type().has_value();
}

boolean I_SongPaused(void)
{
	if (!music_player)
		return false;

	SdlAudioLockHandle _;

	return !music_player->playing();
}

/// ------------------------
//  MUSIC EFFECTS
/// ------------------------

boolean I_SetSongSpeed(float speed)
{
	if (resample_music_player)
	{
		resample_music_player->ratio(speed);
		return true;
	}

	return false;
}

/// ------------------------
//  MUSIC SEEKING
/// ------------------------

UINT32 I_GetSongLength(void)
{
	if (!music_player)
		return 0;

	SdlAudioLockHandle _;

	std::optional<float> duration = music_player->duration_seconds();

	if (!duration)
		return 0;

	return static_cast<UINT32>(std::round(*duration * 1000.f));
}

boolean I_SetSongLoopPoint(UINT32 looppoint)
{
	if (!music_player)
		return 0;

	SdlAudioLockHandle _;

	if (music_player->music_type() == audio::MusicType::kOgg)
	{
		music_player->loop_point_seconds(looppoint / 1000.f);
		return true;
	}

	return false;
}

UINT32 I_GetSongLoopPoint(void)
{
	if (!music_player)
		return 0;

	SdlAudioLockHandle _;

	std::optional<float> loop_point_seconds = music_player->loop_point_seconds();

	if (!loop_point_seconds)
		return 0;

	return static_cast<UINT32>(std::round(*loop_point_seconds * 1000.f));
}

boolean I_SetSongPosition(UINT32 position)
{
	if (!music_player)
		return false;

	SdlAudioLockHandle _;

	music_player->seek(position / 1000.f);
	return true;
}

UINT32 I_GetSongPosition(void)
{
	if (!music_player)
		return 0;

	SdlAudioLockHandle _;

	std::optional<float> position_seconds = music_player->position_seconds();

	if (!position_seconds)
		return 0;

	return static_cast<UINT32>(std::round(*position_seconds * 1000.f));
}

void I_UpdateSongLagThreshold(void)
{
}

void I_UpdateSongLagConditions(void)
{
}

/// ------------------------
//  MUSIC PLAYBACK
/// ------------------------

namespace
{
void print_walk_ex_stack(const std::exception& ex)
{
	CONS_Alert(CONS_WARNING, "  Caused by: %s\n", ex.what());
	try
	{
		std::rethrow_if_nested(ex);
	}
	catch (const std::exception& ex)
	{
		print_walk_ex_stack(ex);
	}
}

void print_ex(const std::exception& ex)
{
	CONS_Alert(CONS_WARNING, "Exception loading music: %s\n", ex.what());
	try
	{
		std::rethrow_if_nested(ex);
	}
	catch (const std::exception& ex)
	{
		print_walk_ex_stack(ex);
	}
}
} // namespace

boolean I_LoadSong(char* data, size_t len)
{
	if (!music_player)
		return false;

	tcb::span<std::byte> data_span(reinterpret_cast<std::byte*>(data), len);
	audio::MusicPlayer new_player;
	try
	{
		new_player = audio::MusicPlayer {data_span};
	}
	catch (const std::exception& ex)
	{
		print_ex(ex);
		return false;
	}

	if (music_fade_callback && music_player->fading())
	{
		auto old_callback = music_fade_callback;
		music_fade_callback = nullptr;
		(old_callback)();
	}

	SdlAudioLockHandle _;

	try
	{
		*music_player = std::move(new_player);
	}
	catch (const std::exception& ex)
	{
		print_ex(ex);
		return false;
	}

	if (gain_music_player)
	{
		// Reset song volume to 1.0 for newly loaded songs.
		gain_music_player->gain(1.0);
	}

	return true;
}

void I_UnloadSong(void)
{
	if (!music_player)
		return;

	if (music_fade_callback && music_player->fading())
	{
		auto old_callback = music_fade_callback;
		music_fade_callback = nullptr;
		(old_callback)();
	}

	SdlAudioLockHandle _;

	*music_player = audio::MusicPlayer();
}

boolean I_PlaySong(boolean looping)
{
	if (!music_player)
		return false;

	SdlAudioLockHandle _;

	music_player->play(looping);

	return true;
}

void I_StopSong(void)
{
	if (!music_player)
		return;

	SdlAudioLockHandle _;

	music_player->stop();
}

void I_PauseSong(void)
{
	if (!music_player)
		return;

	SdlAudioLockHandle _;

	music_player->pause();
}

void I_ResumeSong(void)
{
	if (!music_player)
		return;

	SdlAudioLockHandle _;

	music_player->unpause();
}

void I_SetMusicVolume(int volume)
{
	float vol = static_cast<float>(volume) / 100.f;

	if (gain_music_channel)
	{
		// Music channel volume is interpreted as logarithmic rather than linear.
		// We approximate by cubing the gain level so vol 50 roughly sounds half as loud.
		gain_music_channel->gain(std::clamp(vol * vol * vol, 0.f, 1.f));
	}
}

void I_SetCurrentSongVolume(int volume)
{
	float vol = static_cast<float>(volume) / 100.f;

	if (gain_music_player)
	{
		// However, different from music channel volume, musicdef volumes are explicitly linear.
		gain_music_player->gain(std::max(vol, 0.f));
	}
}

boolean I_SetSongTrack(int track)
{
	(void) track;
	return false;
}

/// ------------------------
//  MUSIC FADING
/// ------------------------

void I_SetInternalMusicVolume(UINT8 volume)
{
	if (!music_player)
		return;

	SdlAudioLockHandle _;

	float gain = volume / 100.f;
	music_player->internal_gain(gain);
}

void I_StopFadingSong(void)
{
	if (!music_player)
		return;

	SdlAudioLockHandle _;

	music_player->stop_fade();
}

boolean I_FadeSongFromVolume(UINT8 target_volume, UINT8 source_volume, UINT32 ms, void (*callback)(void))
{
	if (!music_player)
		return false;

	SdlAudioLockHandle _;

	float source_gain = source_volume / 100.f;
	float target_gain = target_volume / 100.f;
	float seconds = ms / 1000.f;

	music_player->fade_from_to(source_gain, target_gain, seconds);

	if (music_fade_callback)
		music_fade_callback();
	music_fade_callback = callback;

	return true;
}

boolean I_FadeSong(UINT8 target_volume, UINT32 ms, void (*callback)(void))
{
	if (!music_player)
		return false;

	SdlAudioLockHandle _;

	float target_gain = target_volume / 100.f;
	float seconds = ms / 1000.f;

	music_player->fade_to(target_gain, seconds);

	if (music_fade_callback)
		music_fade_callback();
	music_fade_callback = callback;

	return true;
}

static void stop_song_cb(void)
{
	if (!music_player)
		return;

	SdlAudioLockHandle _;

	music_player->stop();
}

boolean I_FadeOutStopSong(UINT32 ms)
{
	return I_FadeSong(0.f, ms, stop_song_cb);
}

boolean I_FadeInPlaySong(UINT32 ms, boolean looping)
{
	if (I_PlaySong(looping))
		return I_FadeSongFromVolume(100, 0, ms, nullptr);
	else
		return false;
}

void I_UpdateAudioRecorder(void)
{
#ifdef SRB2_CONFIG_ENABLE_WEBM_MOVIES
	// must be locked since av_recorder is used by audio_callback
	SdlAudioLockHandle _;

	av_recorder = g_av_recorder;
#endif
}

boolean I_SoundInputIsEnabled(void)
{
	return g_input_device_id != 0;
}

boolean I_SoundInputSetEnabled(boolean enabled)
{
	if (g_input_device_id == 0 && enabled)
	{
		if (!sound_started || SDL_GetNumAudioDevices(true) == 0)
		{
			return false;
		}

		SDL_AudioSpec input_desired {};
		input_desired.format = AUDIO_F32SYS;
		input_desired.channels = 1;
		input_desired.samples = 1024;
		input_desired.freq = 48000;
		SDL_AudioSpec input_obtained {};
		g_input_device_id = SDL_OpenAudioDevice(nullptr, SDL_TRUE, &input_desired, &input_obtained, 0);
		if (!g_input_device_id)
		{
			CONS_Alert(CONS_WARNING, "Failed to open input audio device: %s\n", SDL_GetError());
			return false;
		}
		if (input_obtained.freq != 48000 || input_obtained.format != AUDIO_F32SYS || input_obtained.channels != 1)
		{
			CONS_Alert(CONS_WARNING, "Input audio device has unexpected unusable format: %s\n", SDL_GetError());
			return false;
		}
		SDL_PauseAudioDevice(g_input_device_id, SDL_FALSE);
	}
	else if (g_input_device_id != 0 && !enabled)
	{
		SDL_PauseAudioDevice(g_input_device_id, SDL_TRUE);
		SDL_ClearQueuedAudio(g_input_device_id);
		SDL_CloseAudioDevice(g_input_device_id);
		g_input_device_id = 0;
	}

	return enabled;
}

UINT32 I_SoundInputDequeueSamples(void *data, UINT32 len)
{
	if (!g_input_device_id)
	{
		return 0;
	}

	UINT32 ret = SDL_DequeueAudio(g_input_device_id, data, len);
	return ret;
}

UINT32 I_SoundInputRemainingSamples(void)
{
	if (!g_input_device_id)
	{
		return 0;
	}
	UINT32 avail = SDL_GetQueuedAudioSize(g_input_device_id);
	return avail / sizeof(float);
}

void I_QueueVoiceFrameFromPlayer(INT32 playernum, void *data, UINT32 len, boolean terminal)
{
	if (!sound_started)
	{
		return;
	}

	SdlAudioLockHandle _;
	SdlVoiceStreamPlayer* player = player_voice_channels.at(playernum).get();
	player->stream().put(tcb::span((std::byte*)data, len));
}

void I_SetPlayerVoiceProperties(INT32 playernum, float volume, float sep)
{
	if (!sound_started)
	{
		return;
	}

	SdlAudioLockHandle _;
	SdlVoiceStreamPlayer* player = player_voice_channels.at(playernum).get();
	player->set_properties(volume * volume * volume, sep);
}

void I_ResetVoiceQueue(INT32 playernum)
{
	if (!sound_started)
	{
		return;
	}

	SdlAudioLockHandle _;
	SdlVoiceStreamPlayer* player = player_voice_channels.at(playernum).get();
	player->stream().clear();
}
