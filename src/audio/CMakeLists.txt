target_sources(SRB2SDL2 PRIVATE
	chunk_load.cpp
	chunk_load.hpp
	expand_mono.cpp
	expand_mono.hpp
	filter.cpp
	filter.hpp
	gain.cpp
	gain.hpp
	mixer.cpp
	mixer.hpp
	music_player.cpp
	music_player.hpp
	ogg_player.cpp
	ogg_player.hpp
	ogg.cpp
	ogg.hpp
	resample.cpp
	resample.hpp
	sample.hpp
	sound_chunk.hpp
	sound_effect_player.cpp
	sound_effect_player.hpp
	source.hpp
	wav_player.cpp
	wav_player.hpp
	wav.cpp
	wav.hpp
	xmp_player.cpp
	xmp_player.hpp
	xmp.cpp
	xmp.hpp
)

# [UWP]: Fade only the music channel when another app plays music.
if(SRB2_CONFIG_UWP)
	target_sources(SRB2SDL2 PRIVATE background_music_fade.cpp background_music_fade.hpp)
endif()
