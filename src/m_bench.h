// DR. ROBOTNIK'S RING RACERS ZE
//-----------------------------------------------------------------------------
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file  m_bench.h
/// \brief [ZE]: Benchmark: plays the replays in the game folder's bench folder (or one replay), and runs races of 16
///        CPU bots from a fixed random seed, and writes how long the game logic and the renderer took to
///        bench-results.csv, bench-results.txt, and the log, with a checksum of where each step ended.
///
/// A replay plays back as it always does. A bot race is an ordinary single-player Match Race of the game's own bots,
/// started from a fixed seed with the local player's kart driven by the bots' logic: its physics, items, bots, and
/// collision are the game's, and nothing here changes them. The hooks in the game call these every frame and tic, and
/// do nothing while no benchmark runs.

#ifndef __M_BENCH_H__
#define __M_BENCH_H__

#include "doomtype.h"

#ifdef __cplusplus
extern "C" {
#endif

// The bench and benchstop console commands
void M_BenchCommand(void);
void M_BenchStopCommand(void);

// Whether a benchmark is running, and whether it is between two of its steps (so a replay it stops itself isn't
// taken for the player stopping one)
boolean M_BenchIsActive(void);
boolean M_BenchIsTransitioning(void);

// The value to save for a setting the benchmark temporarily overrides.
struct consvar_t;
const char *M_BenchConfigValue(const struct consvar_t *var, const char *normal);

// After each game tic, and after each pass of the main loop (displayed: it drew a frame)
void M_BenchAddTic(void);
void M_BenchAddFrame(boolean displayed);

// The step's level has loaded and its wipe is done: start measuring from here
void M_BenchOnLevelReady(void);

// A bot race's level is about to be set up (G_InitNew): seeds the random number generators with the step's seed.
// Returns whether it did; false, with nothing changed, outside a bot race.
boolean M_BenchPrepareRace(void);

// How many tics NetUpdate counts for the time that has passed (realtics, from the clock): the same, outside a bot race.
// A bot race counts one per frame when uncapped, and at most one per frame otherwise, so that the bots' commands
// don't depend on how late the frames are.
INT32 M_BenchNetTics(INT32 realtics);

// A bot race's level is set up, and the game is about to add its bots (P_PostLoadLevel): hands the local player's kart
// to the bots' logic. Does nothing outside a bot race.
void M_BenchPrepareBots(void);

// The replay that is playing has ended (completed) or been stopped (not completed). Records the step, and starts
// the next one or finishes the run.
void M_BenchOnDemoFinished(boolean completed);

// Stops a run now, putting back the settings it changed
void M_BenchAbort(void);

#ifdef _UWP
// [UWP]: Checks <LocalState>\autobench.txt once at startup, deletes it immediately so it cannot loop, and queues
// the requested benchmark to begin on the first main-loop frame (via M_BenchRunAutoStart) and exit cleanly when done.
void M_BenchCheckAutoStart(void);
void M_BenchRunAutoStart(void);
#endif

// How many replays are in the bench folder
INT32 M_BenchCountReplays(void);

// For the Extras menu: whether to list Benchmark (there are replays in the bench folder, or this is not a release of
// the fork, so a build to test with needs no files copied), what it asks, and what to do with the answer (runs the
// bot races and every replay with the defaults)
boolean M_BenchMenuVisible(void);
const char *M_BenchMenuQuestion(void);
void M_BenchMenuConfirm(INT32 choice);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
