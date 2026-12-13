// DR. ROBOTNIK'S RING RACERS ZE
//-----------------------------------------------------------------------------
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file  m_bench.cpp
/// \brief [ZE]: Benchmark (see m_bench.h)
///
/// A run is a list of steps, each one a replay played, or a race of bots run, with 3D models on, off, or as they are.
/// A replay is started with the game's own playdemo and timedemo machinery. A bot race is started like the Play menu
/// starts a single-player Match Race (a server of its own, then a map change) after the benchmark has set the bots'
/// level, the game speed, and the number of racers; the game seeds its random number generators from the step's seed
/// at the level's setup (M_BenchPrepareRace), and the local player's kart is driven by the bots' logic like the rest
/// (M_BenchPrepareBots). Each step is measured from when its level is ready until its replay ends or its race has run
/// its tics, and written down as one row of bench-results.csv in the game folder, with a checksum of where the step
/// ended. A bot race goes back to the title
/// screen after its step so that the next one starts the same way whatever came before. At the end of the run, the
/// settings it changed are put back, bench-results.txt gets the run's table, and the game stays on the title screen
/// or quits.

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "doomdef.h"
#include "command.h"
#include "console.h"
#include "d_clisrv.h"
#include "d_main.h"
#include "d_netcmd.h"
#include "doomstat.h"
#include "fork_version.h"
#include "g_demo.h"
#include "g_game.h"
#include "i_system.h"
#include "i_time.h"
#include "i_video.h"
#include "k_menu.h"
#include "k_profiles.h"
#include "m_cond.h"
#include "r_skins.h"
#include "m_bench.h"
#include "m_bench_core.hpp"
#include "m_misc.h"
#include "m_perfstats.h"
#include "m_random.h"
#include "p_mobj.h"
#include "r_main.h"
#include "z_zone.h"

// [UWP]: Mirror benchmark results into the Portal-accessible diagnostics folder.
#ifdef _UWP
#include "i_uwpdata.h"
// [UWP]: One-step test build only.
extern "C" void TT_ReportProbe(void);
#endif

#ifdef HWRENDER
#include "hardware/hw_batching.h"
#include "hardware/hw_driver.h"
#include "hardware/hw_main.h"
#endif

namespace fs = std::filesystem;

namespace
{

constexpr const char* kFolder = "bench"; // in the game folder
constexpr double kStartTimeoutSeconds = 10.0; // for a replay to start playing after its step is begun
constexpr double kRaceStartTimeoutSeconds = 90.0; // for a bot race's level to load (a slow machine loads a big map slowly)
constexpr INT32 kBotLevel = 6; // Lv.6: a middling level, in the range the Play menu offers for a Match Race
constexpr UINT8 kBotRacers = MAXPLAYERS; // the racers a bot race fills the grid with, counting the local player

// Bot steps are real Match Races. Let the game track them normally in memory, but
// retain the player's progress, including changes made since the last disk save.
// The three owned arrays are zone allocations without user pointers. Only copies
// are exposed to the run, which may freely resize or release them.
struct BenchProgress
{
	gamedata_t original;
	boolean net[MAXUNLOCKABLES];
	std::vector<recorddata_t> maps;
	std::vector<skinrecord_t> racers;
	std::vector<UINT16> cans;
	struct Profile
	{
		profile_t* owner;
		UINT32 wins, rounds;
	};
	std::vector<Profile> profiles;

	template <typename T>
	static T* Duplicate(const T* data, size_t count)
	{
		if (!data || !count)
			return nullptr;
		auto* copy = static_cast<T*>(Z_Malloc(count * sizeof(T), PU_STATIC, nullptr));
		std::memcpy(copy, data, count * sizeof(T));
		return copy;
	}

	BenchProgress() : original(*gamedata)
	{
		std::memcpy(net, netUnlocked, sizeof net);
		for (size_t i = 0; i < nummapheaders; ++i)
			maps.push_back(mapheaderinfo[i] ? mapheaderinfo[i]->records : recorddata_t{});
		for (INT32 i = 0; i < numskins; ++i)
			racers.push_back(skins[i]->records);
		for (UINT16 i = 0; i < numskincolors; ++i)
			cans.push_back(skincolors[i].cache_spraycan);
		for (INT32 i = 0; i < PR_GetNumProfiles(); ++i)
		{
			auto* p = PR_GetProfile(i);
			profiles.push_back({p, p ? p->wins : 0u, p ? p->rounds : 0u});
		}

		gamedata->spraycans = Duplicate(original.spraycans, original.numspraycans);
		gamedata->prisoneggpickups = Duplicate(original.prisoneggpickups, original.numprisoneggpickups);
		gamedata->challengegrid = Duplicate(original.challengegrid, original.challengegridwidth * CHALLENGEGRIDHEIGHT);
	}

	void Restore() const
	{
		Z_Free(gamedata->spraycans);
		Z_Free(gamedata->prisoneggpickups);
		Z_Free(gamedata->challengegrid);
		*gamedata = original;
		std::memcpy(netUnlocked, net, sizeof net);
		for (size_t i = 0; i < maps.size() && i < nummapheaders; ++i)
			if (mapheaderinfo[i])
				mapheaderinfo[i]->records = maps[i];
		for (size_t i = 0; i < racers.size() && i < static_cast<size_t>(numskins); ++i)
			skins[i]->records = racers[i];
		for (size_t i = 0; i < cans.size() && i < numskincolors; ++i)
			skincolors[i].cache_spraycan = cans[i];
		for (size_t i = 0; i < profiles.size(); ++i)
		{
			auto* p = PR_GetProfile(static_cast<INT32>(i));
			if (p && p == profiles[i].owner)
			{
				p->wins = profiles[i].wins;
				p->rounds = profiles[i].rounds;
			}
		}
	}
};

struct Run
{
	std::unique_ptr<BenchProgress> progress;
	bool active = false;
	bool transitioning = false; // between stopping one step's replay and starting the next
	bool quit = false; // when finished
	std::vector<bench::Step> steps;
	size_t index = 0; // of the current step
	std::vector<bench::Result> results;

	// Config saves can also happen mid-run, when restoring a network variable
	// through the console would be too late. Keep the actual text the config used.
	std::vector<std::pair<const consvar_t*, std::string>> config;

	// Settings put back at the end
	INT32 savedVidwait = 0;
	INT32 savedModels = 0;
	bool changedModels = false;
	INT32 savedKartbot = 0;
	INT32 savedKartspeed = 0;
	INT32 savedMaxplayers = 0;
	bool changedRace = false; // the bots' level, the game speed, and the number of racers were set for a bot race
	bool changedSingletics = false; // g_singletics was set for a bot race

	// The current step
	bool issued = false; // its replay was asked for, or its race was started
	bool ready = false; // its level is loaded, and measuring has started
	bool stepDone = false; // the current step has ended; the next frame records it and moves on
	bool startPending = false; // the next step starts at the next frame, from the title screen
	precise_t issuedAt = 0;
	precise_t startedAt = 0;
	precise_t endedAt = 0;
	size_t lastFramecount = 0;
	uint32_t checksum = 0; // of where the step ended
	bench::Accum accum;
	std::string date;
} g_run;

#ifdef _UWP
// [UWP]: One-shot auto-benchmark request staged from <LocalState>\autobench.txt before entering the main loop.
bool g_autoStartPending = false;
bool g_autoStartFailedQuit = false;
bench::Request g_autoStartRequest;
#endif

std::string HomePath(const std::string& relative)
{
	return std::string(srb2home) + PATHSEP + relative;
}

// [UWP]: Only the main thread resolves the cached LocalState directory.
#ifdef _UWP
std::string LocalBenchPath(const char* name)
{
	const char* localLogs = I_UWPLogsFolder();
	return localLogs ? std::string(localLogs) + PATHSEP + name : "";
}
#endif

// Start each run without results or a profile left over from an earlier run.
void ClearBenchFile(const std::string& path)
{
	std::error_code ec;
	fs::remove(fs::path(path), ec);
	if (ec && FIL_FileExists(path.c_str()))
	{
		CONS_Alert(CONS_WARNING, "BENCH: could not clear %s: %s\n", path.c_str(), ec.message().c_str());
	}
}

std::string Now()
{
	char buffer[32];
	const std::time_t now = std::time(nullptr);
	const std::tm* local = std::localtime(&now);

	if (!local || !std::strftime(buffer, sizeof buffer, "%Y-%m-%dT%H:%M:%S", local))
	{
		return "unknown";
	}
	return buffer;
}

// The names of the files in the bench folder (none if it isn't there)
std::vector<std::string> FolderFiles()
{
	std::vector<std::string> names;
	std::error_code error;

	for (fs::directory_iterator it(fs::path(HomePath(kFolder)), error), end; !error && it != end; it.increment(error))
	{
		std::error_code typeError;
		if (it->is_regular_file(typeError))
		{
			names.push_back(it->path().filename().string());
		}
	}
	return names;
}

bool CanToggleModels()
{
#ifdef HWRENDER
	return rendermode == render_opengl;
#else
	return false;
#endif
}

const char* RendererName()
{
	if (rendermode == render_soft)
	{
		return "Software";
	}
#ifdef HWRENDER
	if (rendermode == render_opengl)
	{
		return HWR_VibeRant() ? HWR_VIBERANT_NAME(HWR_Vulkan()) : "Legacy GL";
	}
#endif
	return "No renderer";
}

const bench::Step* CurrentStep()
{
	return g_run.active && g_run.index < g_run.steps.size() ? &g_run.steps[g_run.index] : nullptr;
}

bool CurrentIsBotRace()
{
	const bench::Step* step = CurrentStep();
	return step && step->kind == bench::StepKind::BotRace;
}

// Whether the level that the current step plays is the one running: its replay is playing, or its race is on
bool StepLevelRunning()
{
	const bench::Step* step = CurrentStep();

	if (!step || !g_run.issued || gamestate != GS_LEVEL)
	{
		return false;
	}
	if (step->kind == bench::StepKind::Replay)
	{
		return demo.playback;
	}

	// A race is on once all its racers are in: the level's title card (a wipe, which is drawn before the level has the
	// rest of its bots) is not the race
	if (!Playing() || demo.playback)
	{
		return false;
	}

	INT32 bots = 0;
	for (INT32 i = 0; i < MAXPLAYERS; i++)
	{
		if (playeringame[i] && players[i].bot)
		{
			bots++;
		}
	}
	return bots >= kBotRacers;
}

// Where the state of the game is, as a number that two runs that played the same way share: the tic, every synced random
// number generator, and for each racer its position, angle, rings, and place
uint32_t StateChecksum()
{
	bench::Checksum sum;

	sum.Add(static_cast<uint32_t>(leveltime));
	for (INT32 i = 0; i < PRNUMSYNCED; i++)
	{
		sum.Add(static_cast<uint32_t>(P_GetRandSeed(static_cast<pr_class_t>(i))));
	}

	for (INT32 i = 0; i < MAXPLAYERS; i++)
	{
		if (!playeringame[i])
		{
			continue;
		}

		const player_t& player = players[i];
		const mobj_t* mo = (player.mo && !P_MobjWasRemoved(player.mo)) ? player.mo : nullptr;

		sum.Add(static_cast<uint32_t>(i));
		sum.Add(mo ? static_cast<uint32_t>(mo->x) : 0u);
		sum.Add(mo ? static_cast<uint32_t>(mo->y) : 0u);
		sum.Add(mo ? static_cast<uint32_t>(mo->z) : 0u);
		sum.Add(mo ? static_cast<uint32_t>(mo->angle) : 0u);
		sum.Add(static_cast<uint32_t>(player.rings));
		sum.Add(static_cast<uint32_t>(player.position));
	}
	return sum.Value();
}

void PutBackSettings()
{
#ifdef HWRENDER
	if (g_run.changedModels && cv_glmodels.value != g_run.savedModels)
	{
		CV_SetValue(&cv_glmodels, g_run.savedModels);
	}
#endif
	g_run.changedModels = false;

	if (g_run.changedSingletics)
	{
		g_singletics = false;
		g_run.changedSingletics = false;
	}

	if (g_run.changedRace)
	{
		if (cv_kartbot.value != g_run.savedKartbot)
		{
			CV_SetValue(&cv_kartbot, g_run.savedKartbot);
		}
		if (cv_kartspeed.value != g_run.savedKartspeed)
		{
			CV_SetValue(&cv_kartspeed, g_run.savedKartspeed);
		}
		if (cv_maxplayers.value != g_run.savedMaxplayers)
		{
			CV_SetValue(&cv_maxplayers, g_run.savedMaxplayers);
		}
		g_run.changedRace = false;
	}

	if (cv_vidwait.value != g_run.savedVidwait)
	{
		CV_SetValue(&cv_vidwait, g_run.savedVidwait);
	}
}

// [ZE]: Share the table writer so each UWP destination can succeed independently.
void WriteTableToPath(const std::string& path, const std::string& text)
{
	if (FILE* file = std::fopen(path.c_str(), "w"))
	{
		std::fputs(text.c_str(), file);
		std::fclose(file);
		CONS_Printf("Benchmark table saved to '%s'\n", path.c_str());
	}
	else
	{
		CONS_Alert(CONS_WARNING, "BENCH: could not write %s\n", path.c_str());
	}
}

void WriteTable(bool stoppedEarly)
{
	if (g_run.results.empty())
	{
		return;
	}

	std::string text = bench::TableText(g_run.results);
	if (stoppedEarly)
	{
		text += "\nThe run was stopped before its last step.\n";
	}

	WriteTableToPath(HomePath("bench-results.txt"), text);
#ifdef _UWP
	// [UWP]: A failed USB write must not prevent the local mirror.
	const std::string local = LocalBenchPath("bench-results.txt");
	if (!local.empty())
		WriteTableToPath(local, text);
#endif
}

// Adds a step's row to bench-results.csv, which a run starts when there is none. A file with another header than this
// build's is left alone, since a row of other columns would make its columns wrong.
void AppendCsvToPath(const std::string& path, const bench::Result& result)
{
	const std::string header = bench::CsvHeader();
	bool needsHeader = !FIL_FileExists(path.c_str());

	if (!needsHeader)
	{
		char line[1024] = "";
		if (FILE* file = std::fopen(path.c_str(), "r"))
		{
			if (!std::fgets(line, sizeof line, file))
			{
				line[0] = '\0';
			}
			std::fclose(file);
		}

		std::string first = line;
		while (!first.empty() && (first.back() == '\n' || first.back() == '\r'))
		{
			first.pop_back();
		}
		if (first.empty())
		{
			needsHeader = true;
		}
		else if (first != header)
		{
			CONS_Alert(CONS_WARNING, "BENCH: %s has other columns than this build writes; move it away to start a new one\n",
				path.c_str());
			return;
		}
	}

	if (FILE* file = std::fopen(path.c_str(), "a"))
	{
		if (needsHeader)
		{
			std::fprintf(file, "%s\n", header.c_str());
		}
		std::fprintf(file, "%s\n", bench::CsvRow(result).c_str());
		std::fclose(file);
	}
	else
	{
		CONS_Alert(CONS_WARNING, "BENCH: could not write %s\n", path.c_str());
	}
}

void AppendCsv(const bench::Result& result)
{
	AppendCsvToPath(HomePath("bench-results.csv"), result);
#ifdef _UWP
	// [UWP]: Append every completed step to both result files.
	const std::string local = LocalBenchPath("bench-results.csv");
	if (!local.empty())
		AppendCsvToPath(local, result);
#endif
}

void LogResult(const bench::Result& r)
{
	const bench::Metrics& m = r.metrics;

	I_OutputMsg("BENCH: %s %s (%s, models %s, %s, %s): checksum %s, seed %s, %.2f s, %.1f fps, %" PRIu64 " tics, %" PRIu64 " frames; "
		"logic %.3f ms/tic (players %.3f, thinkers %.3f, bots %.3f), %.1f checks/tic at %.3f us each; 3D %.3f ms/frame, "
		"%.3f us/poly, %.0f polys/frame, %.1f draw calls/frame; sprites %.3f ms (sort %.3f), batches draw %.3f ms (sort %.3f), "
		"UI %.3f ms, swap %.3f ms\n",
		r.kind.c_str(), r.name.c_str(), r.mode.c_str(), r.models.c_str(), r.map.c_str(), r.renderer.c_str(), r.checksum.c_str(),
		r.seed.c_str(), m.wall_sec, m.avg_fps, m.tics, m.frames, m.logic_ms, m.players_ms, m.thinkers_ms, m.bots_ms,
		m.chk_per_tic, m.us_per_chk, m.r3d_ms, m.us_per_poly, m.polys_per_frame, m.drawcalls_per_frame, m.spritedraw_ms,
		m.spritesort_ms, m.batchdraw_ms, m.batchsort_ms, m.ui_ms, m.swap_ms);
}

// Records the step that has just ended, from the end time and the checksum it was given
void RecordStep()
{
	const bench::Step& step = g_run.steps[g_run.index];
	bench::Result result;
	const double seconds = static_cast<double>((g_run.endedAt ? g_run.endedAt : I_GetPreciseTime()) - g_run.startedAt)
		/ static_cast<double>(I_GetPrecisePrecision());
	const char* map = G_BuildMapName(gamemap);

	result.date = g_run.date;
	result.version = ForkVersion_String();
	result.kind = bench::KindName(step.kind);
	result.name = bench::StepName(step);
	result.mode = bench::PlaybackName(step.playback);
	result.models = bench::ModelsName(step.models);
	result.map = map ? map : "";
	result.resolution = std::to_string(vid.width) + "x" + std::to_string(vid.height);
	result.renderer = RendererName();
	result.seed = step.kind == bench::StepKind::BotRace ? bench::HexText(step.seed) : "-";
	result.checksum = bench::HexText(g_run.checksum);
	result.metrics = bench::Compute(g_run.accum, seconds, static_cast<double>(I_GetPrecisePrecision()));

	g_run.results.push_back(result);
	LogResult(result);
#ifdef _UWP
	// [UWP]: Outside the timing interval.
	TT_ReportProbe();
#endif
	AppendCsv(result);
}

// Ends the run: puts the settings back and writes the table. What happens next is up to the caller.
void FinishRun(bool stoppedEarly)
{
	if (g_run.progress)
	{
		g_run.progress->Restore();
		g_run.progress.reset();
	}
	g_run.active = false;
	g_run.issued = false;
	g_run.ready = false;
	g_run.stepDone = false;
	g_run.startPending = false;
	PutBackSettings();
#ifdef _UWP
	// [UWP]: The profile of what the run played, which the sampler writes beside the results
	I_UWPBenchProfileFinish(HomePath("bench-profile.txt").c_str());
#endif

	WriteTable(stoppedEarly);
	I_OutputMsg("BENCH: %s after %u of %u steps\n", stoppedEarly ? "stopped" : "finished", static_cast<unsigned>(g_run.results.size()),
		static_cast<unsigned>(g_run.steps.size()));
	CONS_Printf("Benchmark %s: %u of %u steps, results in '%s'\n", stoppedEarly ? "stopped" : "finished",
		static_cast<unsigned>(g_run.results.size()), static_cast<unsigned>(g_run.steps.size()), HomePath("bench-results.csv").c_str());
}

void StartNextStep();

// Sets what a bot race needs and the game doesn't take from the map command: Lv.6 bots, Gear 2, and 16 racers (the local player's kart and 15 bots), and the frame pacing of the step. All of it is put back when the run ends.
void SetRaceSettings(const bench::Step& step)
{
	if (!g_run.changedRace)
	{
		g_run.changedRace = true;
		g_run.savedKartbot = cv_kartbot.value;
		g_run.savedKartspeed = cv_kartspeed.value;
		g_run.savedMaxplayers = cv_maxplayers.value;
	}

	CV_SetValue(&cv_kartbot, kBotLevel);
	CV_SetValue(&cv_kartspeed, KARTSPEED_NORMAL);
	CV_SetValue(&cv_maxplayers, kBotRacers);

	g_run.changedSingletics = true;
	g_singletics = (step.playback == bench::Playback::Timedemo);
	if (step.playback == bench::Playback::Timedemo && cv_vidwait.value)
	{
		CV_SetValue(&cv_vidwait, 0);
	}
}

// Starts the race of a bot race step from the title screen, as the Play menu starts a single-player Match Race
void StartBotRace(const bench::Step& step, INT32 mapnum)
{
	SetRaceSettings(step);

	M_ClearMenus(true);
	restoreMenu = nullptr;
	cht_debug = 0;
	paused = false;

	SV_StartSinglePlayerServer(GT_RACE, false);
	D_MapChange(static_cast<UINT16>(mapnum), GT_RACE, false, true, 1, false, false);
}

// Asks the game to play the replay or run the race of the current step, or finishes the run if there is none left. A
// replay that can't be played, and a map that can't be raced, are skipped.
void StartNextStep()
{
	g_run.startPending = false;

	while (g_run.index < g_run.steps.size())
	{
		const bench::Step& step = g_run.steps[g_run.index];
		const std::string name = bench::StepName(step);
		INT32 mapnum = 0;

		if (step.kind == bench::StepKind::Replay)
		{
			menudemo_t info = {};

			std::snprintf(info.filepath, sizeof info.filepath, "%s" PATHSEP "%s", srb2home, step.replay.c_str());
			G_LoadDemoInfo(&info, true);

			if (info.type != MD_LOADED)
			{
				CONS_Alert(CONS_WARNING, "BENCH: skipping %s, which can't be played\n", name.c_str());
				I_OutputMsg("BENCH: skipping %s, which can't be played\n", name.c_str());
				g_run.index++;
				continue;
			}
			// A previous playdemo -addfiles must not switch mods under our progress snapshot.
			if (info.addonstatus)
			{
				CONS_Alert(CONS_WARNING, "BENCH: skipping %s, load its matching add-ons before starting the benchmark\n",
					name.c_str());
				g_run.index++;
				continue;
			}
		}
		else
		{
			char* realname = nullptr;

			mapnum = G_FindMapByNameOrCode(step.map.c_str(), &realname);
			Z_Free(realname);

			if (mapnum == 0 || !mapheaderinfo[mapnum - 1] || !(mapheaderinfo[mapnum - 1]->typeoflevel & G_TOLFlag(GT_RACE)))
			{
				CONS_Alert(CONS_WARNING, "BENCH: skipping %s, which isn't a race map this game has\n", name.c_str());
				I_OutputMsg("BENCH: skipping %s, which isn't a race map this game has\n", name.c_str());
				g_run.index++;
				continue;
			}
		}

#ifdef HWRENDER
		if (step.models != bench::kModelsNotApplicable && cv_glmodels.value != step.models)
		{
			g_run.changedModels = true;
			CV_SetValue(&cv_glmodels, step.models);
		}
#endif

		g_run.accum = bench::Accum();
		g_run.issued = true;
		g_run.ready = false;
		g_run.stepDone = false;
		g_run.issuedAt = g_run.startedAt = I_GetPreciseTime();
		g_run.endedAt = 0;
		g_run.date = Now();

		CONS_Printf("Benchmark step %u of %u: %s %s (%s, models %s)\n", static_cast<unsigned>(g_run.index + 1),
			static_cast<unsigned>(g_run.steps.size()), bench::KindName(step.kind), name.c_str(), bench::PlaybackName(step.playback),
			bench::ModelsName(step.models));
		I_OutputMsg("BENCH: step %u of %u: %s %s (%s, models %s)\n", static_cast<unsigned>(g_run.index + 1),
			static_cast<unsigned>(g_run.steps.size()), bench::KindName(step.kind), name.c_str(), bench::PlaybackName(step.playback),
			bench::ModelsName(step.models));

		if (step.kind == bench::StepKind::BotRace)
		{
			StartBotRace(step, mapnum);
		}
		else
		{
			if (demo.recording)
			{
				G_ResetDemoRecording();
			}
			if (step.playback == bench::Playback::Timedemo)
			{
				// Turns V-Sync off, and draws every tic once without waiting
				G_TimeDemo(step.replay.c_str());
			}
			else
			{
				G_DeferedPlayDemo(step.replay.c_str());
			}
		}
		return;
	}

	const bool quit = g_run.quit;

	FinishRun(false);
	if (quit)
	{
#ifdef _UWP
		// [UWP]: Wait for the sampler thread to finish writing bench-profile.txt before exiting.
		I_UWPBenchProfileWait(5000);
#endif
		COM_ImmedExecute("quit");
	}
	else
	{
		D_StartTitle();
	}
}

// Stops the replay that is playing without taking it for the player stopping it
void StopReplay()
{
	g_run.transitioning = true;
	G_StopDemo();
	g_run.transitioning = false;
}

// Leaves a bot race for the title screen, which clears its players and bots
void LeaveRace()
{
	g_run.transitioning = true;
	if (demo.recording)
	{
		G_ResetDemoRecording();
	}
	D_StartTitle();
	g_run.transitioning = false;
}

// Skips the bot race that was started but never got going, or whose level never loaded
void SkipBotRace(const char* why)
{
	const std::string name = bench::StepName(g_run.steps[g_run.index]);

	CONS_Alert(CONS_WARNING, "BENCH: %s %s, skipping it\n", name.c_str(), why);
	I_OutputMsg("BENCH: %s %s, skipping it\n", name.c_str(), why);
	g_run.issued = false;
	g_run.ready = false;
	LeaveRace();
	g_run.index++;
	g_run.startPending = true;
}

// The file a replay name given on the command line means, as the playdemo command takes it, or empty if there is none
std::string ResolveReplay(const std::string& target)
{
	std::string name = target;

	if (!bench::HasLmpExtension(name))
	{
		name += ".lmp";
	}

	for (const std::string& candidate : {name, std::string(kFolder) + "/" + name})
	{
		if (FIL_FileExists(HomePath(candidate).c_str()))
		{
			return candidate;
		}
	}
	return "";
}

// Whether a run can start now, saying why if not
bool CanStart()
{
	if (netgame)
	{
		CONS_Printf("You can't run a benchmark while in a netgame.\n");
		return false;
	}

	if (g_run.active)
	{
		CONS_Printf("A benchmark is running already; benchstop stops it.\n");
		return false;
	}

	if (gamestate == GS_LEVEL && !demo.playback)
	{
		CONS_Printf("Leave the level before running a benchmark.\n");
		return false;
	}
	return true;
}

bool Start(const bench::Request& request)
{
	std::vector<std::string> replays;

	if (request.suite != bench::Suite::Bots)
	{
		if (request.target.empty())
		{
			for (const std::string& name : bench::SortReplays(FolderFiles()))
			{
				replays.push_back(std::string(kFolder) + "/" + name);
			}

			if (replays.empty() && request.suite == bench::Suite::Replays)
			{
				CONS_Alert(CONS_ERROR, "No replays (.lmp files) in %s\n", HomePath(kFolder).c_str());
				return false;
			}
		}
		else
		{
			const std::string replay = ResolveReplay(request.target);

			if (replay.empty())
			{
				CONS_Alert(CONS_ERROR, "No replay '%s' in %s or its %s folder\n", request.target.c_str(), srb2home, kFolder);
				return false;
			}
			replays.push_back(replay);
		}
	}
	else if (!request.target.empty())
	{
		char* realname = nullptr;
		const INT32 mapnum = G_FindMapByNameOrCode(request.target.c_str(), &realname);

		Z_Free(realname);
		if (mapnum == 0)
		{
			CONS_Alert(CONS_ERROR, "Could not find any map described as '%s'.\n", request.target.c_str());
			return false;
		}
	}

	// A replay that is playing (the title screen's) is stopped first, so that starting the first step can't be
	// mistaken for the player stopping one
	if (demo.playback)
	{
		G_StopDemo();
	}

	g_run = Run();
	g_run.quit = request.quit;
	g_run.steps = bench::PlanRun(request, replays, CanToggleModels());
	g_run.savedVidwait = cv_vidwait.value;
#ifdef HWRENDER
	g_run.savedModels = cv_glmodels.value;
#endif

	if (g_run.steps.empty())
	{
		CONS_Alert(CONS_ERROR, "Nothing to run.\n");
		return false;
	}
	const auto remember = [](const consvar_t& var)
	{
		const char* value = var.revert.v.string ? var.revert.v.string : var.string;
		if ((var.flags & CV_SAVE) && value)
			g_run.config.emplace_back(&var, value);
	};
	remember(cv_vidwait);
#ifdef HWRENDER
	remember(cv_glmodels);
#endif
	remember(cv_maxplayers);
	remember(cv_kartbot);
	remember(cv_kartspeed);
	if (gamedata)
		g_run.progress = std::make_unique<BenchProgress>();
	g_run.active = true;

	ClearBenchFile(HomePath("bench-results.csv"));
	ClearBenchFile(HomePath("bench-results.txt"));
#ifdef _UWP
	// [UWP]: Clear the sampler's last benchmark profile before the new run starts.
	ClearBenchFile(HomePath("bench-profile.txt"));
	// [UWP]: Clear mirrors with the USB outputs, including a run stopped before its first step.
	for (const char* name : {"bench-results.csv", "bench-results.txt", "bench-profile.txt"})
	{
		const std::string local = LocalBenchPath(name);
		if (!local.empty())
			ClearBenchFile(local);
	}
#endif

	CONS_Printf("Benchmark: %u steps, %s, saving to '%s' and '%s'\n", static_cast<unsigned>(g_run.steps.size()),
		bench::PlaybackName(request.playback), HomePath("bench-results.csv").c_str(), HomePath("bench-results.txt").c_str());
	I_OutputMsg("BENCH: starting %u steps (%s) with %s on %s at %dx%d\n", static_cast<unsigned>(g_run.steps.size()),
		bench::PlaybackName(request.playback), ForkVersion_String(), RendererName(), vid.width, vid.height);

#ifdef _UWP
	// [UWP]: Samples of the run get their own profile
	I_UWPBenchProfileStart();
#endif
	StartNextStep();
	return true;
}

} // namespace

extern "C"
{

boolean M_BenchIsActive(void)
{
	return g_run.active;
}

const char* M_BenchConfigValue(const consvar_t* var, const char* normal)
{
	if (g_run.active)
	{
		for (const auto& saved : g_run.config)
			if (var == saved.first)
				return saved.second.c_str();
	}
	return normal;
}

boolean M_BenchIsTransitioning(void)
{
	return g_run.transitioning;
}

boolean M_BenchPrepareRace(void)
{
	const bench::Step* step = CurrentStep();

	if (!step || step->kind != bench::StepKind::BotRace || !g_run.issued)
	{
		return false;
	}

	// The game's own seeding at a level's start, from the step's seed (the two after the synced ones are for the HUD)
	P_ClearRandom(step->seed);
	P_SetRandSeed(PR_INTERPHUDRANDOM, step->seed ^ 0x5bd1e995u);
	P_SetRandSeed(PR_NUISANCE, step->seed ^ 0x1b873593u);
	return true;
}

INT32 M_BenchNetTics(INT32 realtics)
{
	const bench::Step* step = CurrentStep();

	if (!step || step->kind != bench::StepKind::BotRace || !g_run.issued)
	{
		return realtics;
	}

	// The game builds the bots' commands as it counts tics by the clock, and a frame that finds several tics due builds
	// them all from the one state, before any of them has run: so what the bots do would follow how late the frames
	// are. A bot race counts one tic per frame instead, when uncapped, and at most one per frame at the game's speed
	// (a frame that is late then loses the tics it missed, as the game does when it lags a lot).
	if (step->playback == bench::Playback::Timedemo)
	{
		return 1;
	}
	return realtics > 1 ? 1 : realtics;
}

void M_BenchPrepareBots(void)
{
	const bench::Step* step = CurrentStep();

	if (!step || step->kind != bench::StepKind::BotRace || !g_run.issued)
	{
		return;
	}

	// The local player's kart is driven by the bots' own logic like the other racers' (the one K_UpdateMatchRaceBots
	// then gives the bots' level and style), so that no control reaches the race, the view that follows the kart has
	// a race to show, and the checksum doesn't hang on a stick that drifts. The player is in the game by now (added
	// after the map change was asked for), and the bots are added right after this, to fill the other places.
	if (playeringame[consoleplayer])
	{
		players[consoleplayer].bot = true;
	}
}

void M_BenchAddTic(void)
{
	if (!g_run.active || g_run.stepDone)
	{
		return;
	}

	const bool bots = CurrentIsBotRace();

	if (!g_run.ready)
	{
		// The wipe after a level's load, which starts the measuring, doesn't happen when wipes are skipped: the first
		// tic of the level starts it then
		if (!StepLevelRunning())
		{
			return;
		}
		M_BenchOnLevelReady();
	}

	if (bots)
	{
		if (!Playing())
		{
			// Left for the title screen (by the player, from the menu): that stops the run
			CONS_Printf("Benchmark: the race was left before its end\n");
			M_BenchAbort();
			return;
		}
	}

	// Entering intermission / tally means the round has ended (for a bot race before its tic limit, or for a replay
	// whose tally screen stops reading demo tics until a player leaves it). Stop before counting the intermission tic.
	if (gamestate != GS_LEVEL)
	{
		g_run.checksum = StateChecksum();
		g_run.endedAt = I_GetPreciseTime();
		g_run.stepDone = true;
		return;
	}

	g_run.accum.AddTic(ps_tictime, ps_playerthink_time, ps_thinkertime, ps_botticcmd_time,
		ps_checkposition_calls > 0 ? static_cast<uint64_t>(ps_checkposition_calls) : 0);

	if (bots && static_cast<uint32_t>(leveltime) >= g_run.steps[g_run.index].ticLimit)
	{
		g_run.checksum = StateChecksum();
		g_run.endedAt = I_GetPreciseTime();
		g_run.stepDone = true;
	}
}

void M_BenchAddFrame(boolean displayed)
{
	if (!g_run.active)
	{
		return;
	}

	if (g_run.startPending)
	{
		// The previous step's race has been left for the title screen; this frame, it has been drawn
		StartNextStep();
		return;
	}

	if (g_run.stepDone)
	{
		// A bot race has run its tics, or a replay ended (at its end marker or intermission/tally): record it and go on
		// from the title screen
		const bool wasReplay = !CurrentIsBotRace();
		RecordStep();
		g_run.issued = false;
		g_run.ready = false;
		g_run.stepDone = false;
		if (wasReplay)
		{
			StopReplay();
		}
		LeaveRace();
		g_run.index++;
		g_run.startPending = true;
		return;
	}

	if (!g_run.ready)
	{
		const double waited = static_cast<double>(I_GetPreciseTime() - g_run.issuedAt) / static_cast<double>(I_GetPrecisePrecision());

		if (CurrentIsBotRace())
		{
			// A race whose level never loads must not leave the run waiting
			if (g_run.issued && !StepLevelRunning() && waited > kRaceStartTimeoutSeconds)
			{
				SkipBotRace("did not start");
			}
		}
		else if (g_run.issued && !demo.playback && waited > kStartTimeoutSeconds)
		{
			// A replay that never starts (it can't be played) must not leave the run waiting
			CONS_Alert(CONS_WARNING, "BENCH: %s did not start, skipping it\n", g_run.steps[g_run.index].replay.c_str());
			I_OutputMsg("BENCH: %s did not start, skipping it\n", g_run.steps[g_run.index].replay.c_str());
			StopReplay();
			g_run.index++;
			StartNextStep();
		}
		return;
	}

	if (!displayed)
	{
		return;
	}

	// The 3D view was drawn in this frame if the renderer counted another frame since the last one
	const bool world = framecount != g_run.lastFramecount;
	g_run.lastFramecount = framecount;

	g_run.accum.AddFrame(world, ps_rendercalltime, ps_uitime, ps_swaptime);

#ifdef HWRENDER
	if (world && rendermode == render_opengl)
	{
		// A pass drawn on the driver thread leaves its counts there until it has finished
		HWR_CollectBatchStats();
		g_run.accum.AddHardwareFrame(ps_hw_numpolys > 0 ? static_cast<uint64_t>(ps_hw_numpolys) : 0,
			ps_hw_numcalls > 0 ? static_cast<uint64_t>(ps_hw_numcalls) : 0, ps_hw_nodesorttime, ps_hw_nodedrawtime,
			ps_hw_spritesorttime, ps_hw_spritedrawtime, ps_hw_batchsorttime, ps_hw_batchdrawtime);
	}
#endif
}

void M_BenchOnLevelReady(void)
{
	// The wipe that follows a level's load (or the load itself) happened before this: leave it out of the step
	if (!g_run.active || g_run.ready || !StepLevelRunning())
	{
		return;
	}

	g_run.ready = true;
	g_run.accum = bench::Accum();
	g_run.startedAt = I_GetPreciseTime();
	g_run.lastFramecount = framecount;

	if (CurrentIsBotRace())
	{
		// Says what is racing, so that a log shows the race had its bots
		INT32 bots = 0, humans = 0;

		for (INT32 i = 0; i < MAXPLAYERS; i++)
		{
			if (!playeringame[i])
			{
				continue;
			}
			(players[i].bot ? bots : humans)++;
		}
		I_OutputMsg("BENCH: %d bots and %d human players racing, at Lv.%d in Gear %d, viewing player %d\n", bots, humans,
			cv_kartbot.value, gamespeed + 1, displayplayers[0]);
	}
}

void M_BenchOnDemoFinished(boolean completed)
{
	const bench::Step* step = CurrentStep();

	if (!step || step->kind != bench::StepKind::Replay || !g_run.issued || !demo.playback)
	{
		// Not a replay of ours (or not one that has started)
		return;
	}

	if (!completed)
	{
		CONS_Printf("Benchmark: the replay was stopped before its end\n");
		M_BenchAbort();
		G_StopDemo();
		D_StartTitle();
		return;
	}

	if (g_run.stepDone)
	{
		return;
	}

	// Defer stopping the replay and starting the next step to M_BenchAddFrame: G_ConsiderEndingDemoRead calls this
	// from inside P_Ticker, where G_StopDemo -> D_ClearState -> P_FreeLevelState frees PU_LEVEL before P_RunThinkers
	// finishes the tic.
	g_run.checksum = StateChecksum();
	g_run.endedAt = I_GetPreciseTime();
	g_run.stepDone = true;
}

void M_BenchAbort(void)
{
	if (!g_run.active)
	{
		return;
	}

	// A run that is stopped doesn't quit the game, even if it was asked to when it finished
	FinishRun(true);
}

#ifdef _UWP
void M_BenchCheckAutoStart(void)
{
	const char* local = I_UWPLocalFolder();
	if (!local || !*local)
	{
		return;
	}

	const std::string path = std::string(local) + PATHSEP + "autobench.txt";
	FILE* file = std::fopen(path.c_str(), "rb");
	if (!file)
	{
		return;
	}

	char buffer[4096];
	const size_t read = std::fread(buffer, 1, sizeof buffer, file);
	std::fclose(file);

	// Delete immediately so a crash or failed start can never leave the console in a benchmark boot loop.
	std::error_code ec;
	fs::remove(fs::path(path), ec);
	if (ec)
	{
		I_OutputMsg("BENCH: warning: could not remove %s: %s\n", path.c_str(), ec.message().c_str());
	}

	const std::string content(buffer, read);
	bench::Request request;
	const std::string error = bench::ParseAutoBench(content, request);
	if (!error.empty())
	{
		I_OutputMsg("BENCH: autobench.txt: %s (quitting)\n", error.c_str());
		g_autoStartFailedQuit = true;
		return;
	}

	g_autoStartRequest = request;
	g_autoStartPending = true;
	I_OutputMsg("BENCH: autobench.txt queued%s\n", request.quit ? " (will quit when finished)" : " (noquit)");
}

void M_BenchRunAutoStart(void)
{
	if (g_autoStartFailedQuit)
	{
		g_autoStartFailedQuit = false;
		COM_ImmedExecute("quit");
		return;
	}
	if (!g_autoStartPending)
	{
		return;
	}
	g_autoStartPending = false;
	const bench::Request request = g_autoStartRequest;
	if (!CanStart() || !Start(request))
	{
		if (request.quit)
		{
			I_OutputMsg("BENCH: autobench.txt could not start, quitting\n");
			COM_ImmedExecute("quit");
		}
	}
}
#endif

void M_BenchStopCommand(void)
{
	if (!g_run.active)
	{
		CONS_Printf("No benchmark is running.\n");
		return;
	}

	// A race is left before the settings go back, as they are netgame variables that are only set directly outside
	// a game
	if (CurrentIsBotRace())
	{
		LeaveRace();
		M_BenchAbort();
		return;
	}

	M_BenchAbort();

	if (demo.playback || demo.timing)
	{
		G_StopDemo();
	}
	D_StartTitle();
}

INT32 M_BenchCountReplays(void)
{
	return static_cast<INT32>(bench::SortReplays(FolderFiles()).size());
}

boolean M_BenchMenuVisible(void)
{
	// A release of the fork shows it only to someone who has put replays in the bench folder, but a build to test with
	// (which the Xbox app is before a release) always has bot races to run
	return M_BenchCountReplays() > 0 || !compforkrelease;
}

const char* M_BenchMenuQuestion(void)
{
	static std::string question;

	const size_t replays = static_cast<size_t>(M_BenchCountReplays());
	question = bench::ConfirmText(replays > 0 ? 0 : bench::DefaultMaps().size(), replays, CanToggleModels());
	return question.c_str();
}

void M_BenchMenuConfirm(INT32 choice)
{
	if (choice != MA_YES)
	{
		return;
	}

	M_ClearMenus(true);
	if (CanStart())
	{
		Start(bench::Request());
	}
}

void M_BenchCommand(void)
{
	bench::Request request;
	std::vector<std::string> args;

	if (!CanStart())
	{
		return;
	}

	for (size_t i = 1; i < COM_Argc(); i++)
	{
		args.push_back(COM_Argv(i));
	}

	const std::string error = bench::ParseRequest(args, request);
	if (!error.empty())
	{
		CONS_Printf("bench: %s\n"
			"bench [all|bots [map]|replays [file]|file.lmp] [on|off|both] [timedemo|realtime] [tics=N] [seed=HEX] [quit]\n",
			error.c_str());
		return;
	}

	Start(request);
}

} // extern "C"
