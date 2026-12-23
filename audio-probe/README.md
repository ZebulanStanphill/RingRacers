# Game Audio Test

Standalone Xbox foreground control with no extra capabilities. Install separately from Audio Probe. Set LocalState/mode.txt to silent, graph-effects, graph-music, player-effects, player-music, player-auto-music, xa-music, or xa-effects. Start Audio Probe, launch this app, then compare both LocalState/probe.log files using Unix milliseconds. Each fresh launch waits five seconds before opening audio and stops measuring at 20 seconds. The player modes disable command management except for player-auto-music. The level is the WinRT SoundLevel value. Positions are milliseconds. XAudio2 reports consumed stereo frames.

The startup comparison uses xa-music and xa-late-music (30 seconds).
Insert gpu, sdl, or gpu-sdl before music to create a D3D12 device,
initialize the game's SDL audio subsystem, or do both at tick two.
GameAudioCaps uses the same binary with build 461's capabilities and
target SDK version. Both packages keep the test identity.

The crossover uses the #467 executable. Version 1.0.2 tests target
19041 alone. Version 1.0.3 tests the capabilities with target 26100.

GameAudioCaps 1.0.4 removes only the microphone capability from
1.0.3.468. Compare xa-music and xa-late-gpu-sdl-music in Game mode
against the original runs with Audio Probe #457 in the background.

For the capability search, variants.py uses the payload from 1.0.4.469.
Packages are numbered in increasing install order. The first two controls
repeat all seven declarations and none. Test the four non-network
capabilities separately from the three network capabilities. Narrow a
failing group with the smaller groups and singletons. Confirm a suspect
by removing only that capability from the original seven. Check the
memory budget on every launch and keep App and Game results separate.

Version 1.1 compares the GameMedia, Media, and GameEffects levels with
the playback status and media type of system media sessions. The test
requests globalMediaControl, reads no content metadata, and never sends
media commands. Use xa-effects with the separate Audio Probe playing,
then close Audio Probe and check for a transition in the foreground log.
