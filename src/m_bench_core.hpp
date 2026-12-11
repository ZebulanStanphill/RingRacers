// DR. ROBOTNIK'S RING RACERS ZE
//-----------------------------------------------------------------------------
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file  m_bench_core.hpp
/// \brief [ZE]: What the benchmark (m_bench.cpp) decides and calculates, apart from the game: what its command line
///        asks for, which replays and bot races to run and in what order, the steps of a run, the averages of what a
///        step measured, the checksum of where a step ended, and the text of its results. It includes nothing of the
///        engine, so tests/bench-core.cpp compiles this very file.

#ifndef __M_BENCH_CORE_HPP__
#define __M_BENCH_CORE_HPP__

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace bench
{

// timedemo draws one frame per tic without waiting; realtime plays at the normal speed
enum class Playback
{
	Timedemo,
	Realtime,
};

// Which settings of 3D models a replay is run with
enum class Models
{
	On,
	Off,
	Both,
};

constexpr int kModelsNotApplicable = -1; // the renderer has no 3D models setting, or it is left alone

// A step plays a replay, or runs a race of bots from a fixed random seed for a fixed number of tics
enum class StepKind
{
	Replay,
	BotRace,
};

constexpr uint32_t kDefaultSeed = 0x5252424Eu; // "RRBN"
constexpr uint32_t kDefaultTicLimit = 3500; // 100 seconds of race
constexpr uint32_t kMaxTicLimit = 1000000;

// The maps a run of bot races uses when it isn't given one: dense combat/sprites/polygons, massive geometry and
// collision checks, high draw calls and solid midtextures, FOFs/water/scrollers, map Lua and moving polyobjects, and
// heavy portals with precipitation.
inline std::vector<std::string> DefaultMaps()
{
	return {
		"RR_JOYPOLIS",
		"RR_CITYESCAPE",
		"RR_SPEEDHIGHWAY",
		"RR_CARNIVALNIGHT",
		"RR_DEATHEGG",
		"RR_STORMRIG",
	};
}

struct Step
{
	StepKind kind = StepKind::Replay;
	std::string replay; // Replay: as the playdemo command takes it, relative to the game folder
	std::string map; // BotRace: a name the map command takes, like RR_JOYPOLIS
	uint32_t seed = kDefaultSeed; // BotRace: what the game's random number generators start from
	uint32_t ticLimit = kDefaultTicLimit; // BotRace: the race stops at this many tics (or when it ends)
	Playback playback = Playback::Timedemo;
	int models = kModelsNotApplicable; // 1 on, 0 off, kModelsNotApplicable
};

inline std::string Lower(std::string text)
{
	for (char& c : text)
	{
		if (c >= 'A' && c <= 'Z')
		{
			c = static_cast<char>(c - 'A' + 'a');
		}
	}
	return text;
}

inline bool HasLmpExtension(const std::string& name)
{
	return name.size() > 4 && Lower(name.substr(name.size() - 4)) == ".lmp";
}

// The replays among names, in the order they run: by name ignoring case (so the order doesn't depend on the file
// system), and then by the exact name for names that differ only in case
inline std::vector<std::string> SortReplays(const std::vector<std::string>& names)
{
	std::vector<std::string> replays;

	for (const std::string& name : names)
	{
		if (HasLmpExtension(name))
		{
			replays.push_back(name);
		}
	}

	std::sort(replays.begin(), replays.end(), [](const std::string& a, const std::string& b)
	{
		const std::string la = Lower(a);
		const std::string lb = Lower(b);
		return la != lb ? la < lb : a < b;
	});
	return replays;
}

// The 3D models settings a step is run with: on, then off, with Models::Both. Without a 3D models setting to switch
// (canToggleModels false) there is one step that leaves it alone, whatever models says.
inline std::vector<int> ModelSettings(Models models, bool canToggleModels)
{
	std::vector<int> settings;

	if (!canToggleModels)
	{
		settings.push_back(kModelsNotApplicable);
		return settings;
	}
	if (models == Models::On || models == Models::Both)
	{
		settings.push_back(1);
	}
	if (models == Models::Off || models == Models::Both)
	{
		settings.push_back(0);
	}
	return settings;
}

// A file's name without its folder
inline std::string BaseName(const std::string& path)
{
	const size_t slash = path.find_last_of("/\\");
	return slash == std::string::npos ? path : path.substr(slash + 1);
}

// What a step is called in the results: a replay's file name, or a bot race's map
inline std::string StepName(const Step& step)
{
	return step.kind == StepKind::Replay ? BaseName(step.replay) : step.map;
}

// The steps that play replays: each replay once, or twice (models on, then off) with Models::Both
inline std::vector<Step> PlanSteps(const std::vector<std::string>& replays, Models models, Playback playback,
	bool canToggleModels)
{
	std::vector<Step> steps;

	for (const std::string& replay : replays)
	{
		for (int setting : ModelSettings(models, canToggleModels))
		{
			Step step;
			step.kind = StepKind::Replay;
			step.replay = replay;
			step.playback = playback;
			step.models = setting;
			steps.push_back(step);
		}
	}
	return steps;
}

// The steps that run bot races: each map once, or twice (models on, then off) with Models::Both
inline std::vector<Step> PlanBotSteps(const std::vector<std::string>& maps, uint32_t seed, uint32_t ticLimit,
	Models models, Playback playback, bool canToggleModels)
{
	std::vector<Step> steps;

	for (const std::string& map : maps)
	{
		for (int setting : ModelSettings(models, canToggleModels))
		{
			Step step;
			step.kind = StepKind::BotRace;
			step.map = map;
			step.seed = seed;
			step.ticLimit = ticLimit;
			step.playback = playback;
			step.models = setting;
			steps.push_back(step);
		}
	}
	return steps;
}

// Which steps the bench command runs
enum class Suite
{
	Default, // replays when present, otherwise the default bot races
	All, // the bot races, and then every replay of the bench folder
	Bots,
	Replays,
};

// What the arguments of the bench command ask for
struct Request
{
	Suite suite = Suite::Default;
	std::string target; // a map (Suite::Bots) or a replay's name or path (Suite::Replays), or empty for the defaults
	Models models = Models::Both;
	Playback playback = Playback::Timedemo;
	uint32_t seed = kDefaultSeed;
	uint32_t ticLimit = kDefaultTicLimit;
	bool quit = false;
};

// A whole number of decimal digits, 1 to max
inline bool ParseCount(const std::string& text, uint32_t max, uint32_t& value)
{
	if (text.empty() || text.size() > 9)
	{
		return false;
	}

	uint32_t result = 0;
	for (char c : text)
	{
		if (c < '0' || c > '9')
		{
			return false;
		}
		result = result * 10 + static_cast<uint32_t>(c - '0');
	}
	if (result < 1 || result > max)
	{
		return false;
	}
	value = result;
	return true;
}

// One to eight hexadecimal digits, with or without 0x, that aren't all zero (a seed of zero means the default one)
inline bool ParseHex(const std::string& text, uint32_t& value)
{
	std::string digits = Lower(text);

	if (digits.size() > 2 && digits[0] == '0' && digits[1] == 'x')
	{
		digits = digits.substr(2);
	}
	if (digits.empty() || digits.size() > 8)
	{
		return false;
	}

	uint32_t result = 0;
	for (char c : digits)
	{
		uint32_t digit;
		if (c >= '0' && c <= '9')
		{
			digit = static_cast<uint32_t>(c - '0');
		}
		else if (c >= 'a' && c <= 'f')
		{
			digit = static_cast<uint32_t>(c - 'a' + 10);
		}
		else
		{
			return false;
		}
		result = (result << 4) | digit;
	}
	if (result == 0)
	{
		return false;
	}
	value = result;
	return true;
}

// Reads the arguments of the bench command (not the command's own name) into request. The first one may be bots,
// replays, or all; a name that isn't one of the words is a replay. Returns an empty string, or what is wrong.
inline std::string ParseRequest(const std::vector<std::string>& args, Request& request)
{
	bool haveTarget = false;
	bool haveBotOptions = false;

	for (size_t i = 0; i < args.size(); i++)
	{
		const std::string& original = args[i];
		const std::string arg = Lower(original);

		if (i == 0 && arg == "bots")
		{
			request.suite = Suite::Bots;
		}
		else if (i == 0 && arg == "replays")
		{
			request.suite = Suite::Replays;
		}
		else if (i == 0 && arg == "all")
		{
			request.suite = Suite::All;
		}
		else if (arg == "on")
		{
			request.models = Models::On;
		}
		else if (arg == "off")
		{
			request.models = Models::Off;
		}
		else if (arg == "both")
		{
			request.models = Models::Both;
		}
		else if (arg == "timedemo")
		{
			request.playback = Playback::Timedemo;
		}
		else if (arg == "realtime")
		{
			request.playback = Playback::Realtime;
		}
		else if (arg == "-quit" || arg == "quit")
		{
			// On the game's command line (+bench ...), a word that starts with - ends the command's arguments
			// and is an option of the game, so quit is the word there
			request.quit = true;
		}
		else if (arg.compare(0, 5, "tics=") == 0)
		{
			if (!ParseCount(arg.substr(5), kMaxTicLimit, request.ticLimit))
			{
				return "tics= takes a number from 1 to " + std::to_string(kMaxTicLimit);
			}
			haveBotOptions = true;
		}
		else if (arg.compare(0, 5, "seed=") == 0)
		{
			if (!ParseHex(arg.substr(5), request.seed))
			{
				return "seed= takes 1 to 8 hexadecimal digits that aren't all zero";
			}
			haveBotOptions = true;
		}
		else if (!arg.empty() && arg[0] == '-')
		{
			return "unknown option " + original;
		}
		else if (haveTarget)
		{
			return "only one " + std::string(request.suite == Suite::Bots ? "map" : "replay") + " at a time (" + request.target
				+ " is given already)";
		}
		else
		{
			request.target = original;
			haveTarget = true;
		}
	}

	// A replay named without bots or replays is the replay alone
	if (haveTarget && (request.suite == Suite::Default || request.suite == Suite::All))
	{
		request.suite = Suite::Replays;
	}
	// Bare bot options explicitly request bot races, even when replays are available.
	if (haveBotOptions && request.suite == Suite::Default)
	{
		request.suite = Suite::Bots;
	}
	if (haveBotOptions && request.suite == Suite::Replays)
	{
		return "tics= and seed= are for bot races";
	}
	return "";
}

// Parses the contents of a one-shot autobench.txt trigger file into a benchmark Request.
// Ignores an optional UTF-8 BOM, blank lines, and lines starting with '#'; splits the first active line on ASCII
// whitespace, drops an optional leading "bench" keyword, and sets request.quit = true unless "noquit" is present.
inline std::string ParseAutoBench(const std::string& content, Request& request)
{
	request = Request();

	size_t pos = 0;
	if (content.size() >= 3
		&& static_cast<unsigned char>(content[0]) == 0xEF
		&& static_cast<unsigned char>(content[1]) == 0xBB
		&& static_cast<unsigned char>(content[2]) == 0xBF)
	{
		pos = 3;
	}

	auto isSpace = [](char c) -> bool
	{
		return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
	};

	std::string activeLine;
	while (pos < content.size())
	{
		const size_t nl = content.find('\n', pos);
		const size_t end = nl == std::string::npos ? content.size() : nl;
		size_t start = pos;
		while (start < end && isSpace(content[start]))
		{
			start++;
		}
		size_t stop = end;
		while (stop > start && isSpace(content[stop - 1]))
		{
			stop--;
		}
		if (start < stop && content[start] != '#')
		{
			activeLine = content.substr(start, stop - start);
			break;
		}
		if (nl == std::string::npos)
		{
			break;
		}
		pos = nl + 1;
	}

	std::vector<std::string> tokens;
	size_t i = 0;
	while (i < activeLine.size())
	{
		while (i < activeLine.size() && isSpace(activeLine[i]))
		{
			i++;
		}
		const size_t start = i;
		while (i < activeLine.size() && !isSpace(activeLine[i]))
		{
			i++;
		}
		if (i > start)
		{
			tokens.push_back(activeLine.substr(start, i - start));
		}
	}

	if (!tokens.empty() && Lower(tokens[0]) == "bench")
	{
		tokens.erase(tokens.begin());
	}

	bool stay = false;
	std::vector<std::string> filtered;
	filtered.reserve(tokens.size());
	for (const std::string& token : tokens)
	{
		if (Lower(token) == "noquit")
		{
			stay = true;
		}
		else
		{
			filtered.push_back(token);
		}
	}

	const std::string error = ParseRequest(filtered, request);
	if (!error.empty())
	{
		return error;
	}
	if (stay && request.quit)
	{
		return "cannot combine quit and noquit";
	}
	request.quit = !stay;
	return "";
}

// The steps of a run: the bot races of the request (its map, or the default ones), and then the replays that were
// found for it, as each part is asked for
inline std::vector<Step> PlanRun(const Request& request, const std::vector<std::string>& replays, bool canToggleModels)
{
	std::vector<Step> steps;

	if (request.suite == Suite::Bots || request.suite == Suite::All
		|| (request.suite == Suite::Default && replays.empty()))
	{
		const std::vector<std::string> maps = request.target.empty() ? DefaultMaps() : std::vector<std::string>{request.target};
		steps = PlanBotSteps(maps, request.seed, request.ticLimit, request.models, request.playback, canToggleModels);
	}
	if (request.suite != Suite::Bots)
	{
		const std::vector<Step> played = PlanSteps(replays, request.models, request.playback, canToggleModels);
		steps.insert(steps.end(), played.begin(), played.end());
	}
	return steps;
}

// The Extras menu's question: replays when found, otherwise the default bot races
inline std::string ConfirmText(size_t botRaces, size_t replays, bool canToggleModels)
{
	std::string text = "Run ";

	if (botRaces > 0)
	{
		text += std::to_string(botRaces) + (botRaces == 1 ? " bot race" : " bot races");
		if (replays > 0)
		{
			text += " (+ " + std::to_string(replays) + (replays == 1 ? " replay)" : " replays)");
		}
	}
	else
	{
		text += std::to_string(replays) + (replays == 1 ? " replay" : " replays");
	}
	text += canToggleModels ? ", models on & off, uncapped?" : ", uncapped?";
	return text;
}

// FNV-1a over 32-bit values (four bytes each, least significant first): the fingerprint of where a step ended. Two runs
// of one step that played the same way give the same value.
class Checksum
{
public:
	void Add(uint32_t value)
	{
		for (int shift = 0; shift < 32; shift += 8)
		{
			hash_ = (hash_ ^ ((value >> shift) & 0xFFu)) * 16777619u;
		}
	}

	uint32_t Value() const
	{
		return hash_;
	}

private:
	uint32_t hash_ = 2166136261u;
};

inline std::string HexText(uint32_t value)
{
	char buffer[16];
	std::snprintf(buffer, sizeof buffer, "%08x", static_cast<unsigned>(value));
	return buffer;
}

// What was added up during a step, in the units of the game's precise timer (precise_t); Metrics says how many per second
struct Accum
{
	uint64_t tics = 0;
	uint64_t logic = 0, players = 0, thinkers = 0, bots = 0; // per tic
	uint64_t checkpositions = 0;
	uint64_t frames = 0; // frames that were displayed
	uint64_t ui = 0, swap = 0; // per displayed frame
	uint64_t worldframes = 0; // frames that drew the 3D view
	uint64_t render = 0;
	uint64_t hwframes = 0; // world frames of the hardware renderer
	uint64_t hwpolys = 0, hwcalls = 0;
	uint64_t hwnodesort = 0, hwnodedraw = 0, hwspritesort = 0, hwspritedraw = 0, hwbatchsort = 0, hwbatchdraw = 0;

	void AddTic(uint64_t ticTime, uint64_t playerThink, uint64_t thinkerTime, uint64_t botTime, uint64_t checks)
	{
		tics++;
		logic += ticTime;
		players += playerThink;
		thinkers += thinkerTime;
		bots += botTime;
		checkpositions += checks;
	}

	// A displayed frame; renderTime is for a frame that drew the 3D view (world true)
	void AddFrame(bool world, uint64_t renderTime, uint64_t uiTime, uint64_t swapTime)
	{
		frames++;
		ui += uiTime;
		swap += swapTime;
		if (world)
		{
			worldframes++;
			render += renderTime;
		}
	}

	// What the hardware renderer counted for a frame that drew the 3D view
	void AddHardwareFrame(uint64_t polys, uint64_t calls, uint64_t nodeSort, uint64_t nodeDraw, uint64_t spriteSort,
		uint64_t spriteDraw, uint64_t batchSort, uint64_t batchDraw)
	{
		hwframes++;
		hwpolys += polys;
		hwcalls += calls;
		hwnodesort += nodeSort;
		hwnodedraw += nodeDraw;
		hwspritesort += spriteSort;
		hwspritedraw += spriteDraw;
		hwbatchsort += batchSort;
		hwbatchdraw += batchDraw;
	}
};

// The averages that are written down. A count that is zero gives zero rather than a division by zero.
struct Metrics
{
	double wall_sec = 0;
	double avg_fps = 0;
	uint64_t tics = 0, frames = 0, worldframes = 0;
	double logic_ms = 0, players_ms = 0, thinkers_ms = 0, bots_ms = 0; // per tic
	double chk_per_tic = 0, us_per_chk = 0; // us_per_chk: logic time per P_CheckPosition call
	double r3d_ms = 0; // per frame that drew the 3D view
	double us_per_poly = 0, polys_per_frame = 0, drawcalls_per_frame = 0; // hardware renderer, per its world frame
	double nodesort_ms = 0, nodedraw_ms = 0, spritesort_ms = 0, spritedraw_ms = 0, batchsort_ms = 0, batchdraw_ms = 0;
	double ui_ms = 0, swap_ms = 0; // per displayed frame
};

inline double Divide(double total, double count)
{
	return count > 0 ? total / count : 0;
}

inline Metrics Compute(const Accum& a, double wallSeconds, double unitsPerSecond)
{
	Metrics m;
	const double ms = unitsPerSecond > 0 ? 1000.0 / unitsPerSecond : 0; // timer units to milliseconds

	m.wall_sec = wallSeconds > 0 ? wallSeconds : 0;
	m.avg_fps = Divide(static_cast<double>(a.frames), m.wall_sec);
	m.tics = a.tics;
	m.frames = a.frames;
	m.worldframes = a.worldframes;

	m.logic_ms = Divide(a.logic * ms, a.tics);
	m.players_ms = Divide(a.players * ms, a.tics);
	m.thinkers_ms = Divide(a.thinkers * ms, a.tics);
	m.bots_ms = Divide(a.bots * ms, a.tics);
	m.chk_per_tic = Divide(static_cast<double>(a.checkpositions), a.tics);
	m.us_per_chk = Divide(a.logic * ms * 1000.0, a.checkpositions);

	m.r3d_ms = Divide(a.render * ms, a.worldframes);
	m.us_per_poly = Divide(a.render * ms * 1000.0, a.hwpolys);
	m.polys_per_frame = Divide(static_cast<double>(a.hwpolys), a.hwframes);
	m.drawcalls_per_frame = Divide(static_cast<double>(a.hwcalls), a.hwframes);
	m.nodesort_ms = Divide(a.hwnodesort * ms, a.hwframes);
	m.nodedraw_ms = Divide(a.hwnodedraw * ms, a.hwframes);
	m.spritesort_ms = Divide(a.hwspritesort * ms, a.hwframes);
	m.spritedraw_ms = Divide(a.hwspritedraw * ms, a.hwframes);
	m.batchsort_ms = Divide(a.hwbatchsort * ms, a.hwframes);
	m.batchdraw_ms = Divide(a.hwbatchdraw * ms, a.hwframes);

	m.ui_ms = Divide(a.ui * ms, a.frames);
	m.swap_ms = Divide(a.swap * ms, a.frames);
	return m;
}

// One finished step, as written to bench-results.csv
struct Result
{
	std::string date; // like 2026-12-09T14:03:00
	std::string version; // of the build
	std::string kind; // replay or bots
	std::string name; // a replay's file name without its folder, or a bot race's map
	std::string map;
	std::string mode; // timedemo or realtime
	std::string models; // on, off, or n/a
	std::string resolution; // like 1920x1080
	std::string renderer;
	std::string seed; // a bot race's random seed in hexadecimal, or - for a replay
	std::string checksum; // of where the step ended, in hexadecimal
	Metrics metrics;
};

inline const char* KindName(StepKind kind)
{
	return kind == StepKind::Replay ? "replay" : "bots";
}

inline const char* PlaybackName(Playback playback)
{
	return playback == Playback::Timedemo ? "timedemo" : "realtime";
}

inline const char* ModelsName(int models)
{
	return models == kModelsNotApplicable ? "n/a" : (models ? "on" : "off");
}

// A CSV field, in quotes when it has a comma, a quote, or a line break
inline std::string CsvField(const std::string& text)
{
	if (text.find_first_of(",\"\r\n") == std::string::npos)
	{
		return text;
	}

	std::string quoted = "\"";
	for (char c : text)
	{
		if (c == '"')
		{
			quoted += '"';
		}
		quoted += c;
	}
	return quoted + "\"";
}

inline std::string Format(const char* format, double value)
{
	char buffer[64];
	std::snprintf(buffer, sizeof buffer, format, value);
	return buffer;
}

inline std::string CsvHeader()
{
	return "date,version,kind,name,map,mode,models,resolution,renderer,seed,checksum,wall_sec,avg_fps,tics,frames,"
		"worldframes,logic_ms,"
		"players_ms,thinkers_ms,bots_ms,chk_per_tic,us_per_chk,r3d_ms,us_per_poly,polys_per_frame,drawcalls_per_frame,"
		"nodesort_ms,nodedraw_ms,spritesort_ms,spritedraw_ms,batchsort_ms,batchdraw_ms,ui_ms,swap_ms";
}

// A row of the CSV, in the order of CsvHeader, without a line break
inline std::string CsvRow(const Result& r)
{
	const Metrics& m = r.metrics;
	std::string row;

	for (const std::string& text : {r.date, r.version, r.kind, r.name, r.map, r.mode, r.models, r.resolution, r.renderer,
			r.seed, r.checksum})
	{
		row += CsvField(text) + ",";
	}

	row += Format("%.3f", m.wall_sec) + "," + Format("%.2f", m.avg_fps) + "," + std::to_string(m.tics) + ","
		+ std::to_string(m.frames) + "," + std::to_string(m.worldframes) + "," + Format("%.4f", m.logic_ms) + ","
		+ Format("%.4f", m.players_ms) + "," + Format("%.4f", m.thinkers_ms) + "," + Format("%.4f", m.bots_ms) + ","
		+ Format("%.1f", m.chk_per_tic) + "," + Format("%.4f", m.us_per_chk) + "," + Format("%.4f", m.r3d_ms) + ","
		+ Format("%.4f", m.us_per_poly) + "," + Format("%.1f", m.polys_per_frame) + ","
		+ Format("%.1f", m.drawcalls_per_frame) + "," + Format("%.4f", m.nodesort_ms) + ","
		+ Format("%.4f", m.nodedraw_ms) + "," + Format("%.4f", m.spritesort_ms) + ","
		+ Format("%.4f", m.spritedraw_ms) + "," + Format("%.4f", m.batchsort_ms) + ","
		+ Format("%.4f", m.batchdraw_ms) + "," + Format("%.4f", m.ui_ms) + "," + Format("%.4f", m.swap_ms);
	return row;
}

inline std::string Pad(const std::string& text, size_t width, bool right)
{
	if (text.size() >= width)
	{
		return text;
	}
	const std::string spaces(width - text.size(), ' ');
	return right ? spaces + text : text + spaces;
}

// bench-results.txt: the steps of one run as an aligned table
inline std::string TableText(const std::vector<Result>& results)
{
	static const char* const kHeads[] = {"name", "kind", "map", "mode", "models", "wall s", "fps", "logic ms", "bots ms",
		"us/chk", "3D ms", "us/poly", "polys", "sprites ms", "batch ms", "checksum"};
	constexpr size_t kColumns = sizeof kHeads / sizeof kHeads[0];
	constexpr size_t kFirstNumber = 5, kLastNumber = 14; // right-aligned

	std::vector<std::vector<std::string>> rows;
	for (const Result& r : results)
	{
		const Metrics& m = r.metrics;
		rows.push_back({r.name, r.kind, r.map, r.mode, r.models, Format("%.2f", m.wall_sec), Format("%.1f", m.avg_fps),
			Format("%.3f", m.logic_ms), Format("%.3f", m.bots_ms), Format("%.3f", m.us_per_chk), Format("%.3f", m.r3d_ms),
			Format("%.3f", m.us_per_poly), Format("%.0f", m.polys_per_frame), Format("%.3f", m.spritedraw_ms),
			Format("%.3f", m.batchdraw_ms), r.checksum});
	}

	size_t widths[kColumns];
	for (size_t i = 0; i < kColumns; i++)
	{
		widths[i] = std::string(kHeads[i]).size();
		for (const auto& row : rows)
		{
			widths[i] = std::max(widths[i], row[i].size());
		}
	}

	std::string text;
	if (!results.empty())
	{
		text += results[0].version + " on " + results[0].renderer + " at " + results[0].resolution + ", "
			+ results[0].date + "\n\n";
	}
	for (size_t i = 0; i < kColumns; i++)
	{
		text += Pad(kHeads[i], widths[i], i >= kFirstNumber && i <= kLastNumber) + (i + 1 < kColumns ? "  " : "\n");
	}
	for (const auto& row : rows)
	{
		for (size_t i = 0; i < kColumns; i++)
		{
			text += Pad(row[i], widths[i], i >= kFirstNumber && i <= kLastNumber) + (i + 1 < kColumns ? "  " : "\n");
		}
	}
	return text;
}

} // namespace bench

#endif
