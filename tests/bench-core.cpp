/* What the benchmark decides and calculates (src/m_bench_core.hpp), without the engine: what the bench command asks for,
 * which replays and bot races run and in what order, the steps of a run, the averages of what a step measured (including
 * a step that measured nothing), the checksum of where a step ended, and the text written to bench-results.csv and
 * bench-results.txt. The header is the production one, not a copy. */
#include "m_bench_core.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static int failures = 0;

#define CHECK(condition) \
	do \
	{ \
		if (!(condition)) \
		{ \
			std::fprintf(stderr, "%s:%d: CHECK FAILED: %s\n", __FILE__, __LINE__, #condition); \
			failures++; \
		} \
	} while (0)

#define CHECK_EQ(actual, expected) \
	do \
	{ \
		const auto a_ = (actual); \
		const auto e_ = (expected); \
		if (!(a_ == e_)) \
		{ \
			std::fprintf(stderr, "%s:%d: CHECK FAILED: %s is not %s\n", __FILE__, __LINE__, #actual, #expected); \
			failures++; \
		} \
	} while (0)

#define CHECK_NEAR(actual, expected) \
	do \
	{ \
		const double a_ = (actual); \
		const double e_ = (expected); \
		if (!(std::fabs(a_ - e_) < 1e-9)) \
		{ \
			std::fprintf(stderr, "%s:%d: CHECK FAILED: %s is %.12g, not %.12g\n", __FILE__, __LINE__, #actual, a_, e_); \
			failures++; \
		} \
	} while (0)

using namespace bench;

static std::vector<std::string> Fields(const std::string& row)
{
	std::vector<std::string> fields(1);
	bool quoted = false;

	for (size_t i = 0; i < row.size(); i++)
	{
		const char c = row[i];
		if (quoted)
		{
			if (c == '"' && i + 1 < row.size() && row[i + 1] == '"')
			{
				fields.back() += '"';
				i++;
			}
			else if (c == '"')
			{
				quoted = false;
			}
			else
			{
				fields.back() += c;
			}
		}
		else if (c == '"')
		{
			quoted = true;
		}
		else if (c == ',')
		{
			fields.emplace_back();
		}
		else
		{
			fields.back() += c;
		}
	}
	return fields;
}

static std::vector<std::string> Lines(const std::string& text)
{
	std::vector<std::string> lines;
	size_t start = 0;

	while (start < text.size())
	{
		const size_t end = text.find('\n', start);
		lines.push_back(text.substr(start, end == std::string::npos ? std::string::npos : end - start));
		if (end == std::string::npos)
		{
			break;
		}
		start = end + 1;
	}
	return lines;
}

static void TestReplayDiscovery()
{
	CHECK(HasLmpExtension("a.lmp"));
	CHECK(HasLmpExtension("A.LMP"));
	CHECK(HasLmpExtension("ghz.Lmp"));
	CHECK(!HasLmpExtension(".lmp")); // no name
	CHECK(!HasLmpExtension("lmp"));
	CHECK(!HasLmpExtension("a.lmp.txt"));
	CHECK(!HasLmpExtension("a.txt"));
	CHECK(!HasLmpExtension(""));

	// Only replays, by name ignoring case, and by exact name when only the case differs
	const std::vector<std::string> sorted = SortReplays(
		{"b.lmp", "A.lmp", "a.LMP", "readme.txt", "c.lmp", "B.lmp", "ghz2.lmp", "ghz10.lmp", "notes", "x.lmp.bak"});
	const std::vector<std::string> expected = {"A.lmp", "a.LMP", "B.lmp", "b.lmp", "c.lmp", "ghz10.lmp", "ghz2.lmp"};
	CHECK_EQ(sorted, expected);

	// The order doesn't depend on the order the file system listed them in
	CHECK_EQ(SortReplays({"c.lmp", "b.lmp", "a.lmp"}), SortReplays({"a.lmp", "c.lmp", "b.lmp"}));
	CHECK(SortReplays({}).empty());
	CHECK(SortReplays({"readme.txt"}).empty());
}

static void TestStepPlanning()
{
	const std::vector<std::string> replays = {"bench/a.lmp", "bench/b.lmp"};

	// Both: each replay with models on, then off, replay by replay
	std::vector<Step> steps = PlanSteps(replays, Models::Both, Playback::Timedemo, true);
	CHECK_EQ(steps.size(), static_cast<size_t>(4));
	if (steps.size() == 4)
	{
		CHECK_EQ(steps[0].replay, std::string("bench/a.lmp"));
		CHECK_EQ(steps[0].models, 1);
		CHECK_EQ(steps[1].replay, std::string("bench/a.lmp"));
		CHECK_EQ(steps[1].models, 0);
		CHECK_EQ(steps[2].replay, std::string("bench/b.lmp"));
		CHECK_EQ(steps[2].models, 1);
		CHECK_EQ(steps[3].replay, std::string("bench/b.lmp"));
		CHECK_EQ(steps[3].models, 0);
		for (const Step& step : steps)
		{
			CHECK(step.playback == Playback::Timedemo);
		}
	}

	steps = PlanSteps(replays, Models::On, Playback::Realtime, true);
	CHECK_EQ(steps.size(), static_cast<size_t>(2));
	for (const Step& step : steps)
	{
		CHECK_EQ(step.models, 1);
		CHECK(step.playback == Playback::Realtime);
	}

	steps = PlanSteps(replays, Models::Off, Playback::Timedemo, true);
	CHECK_EQ(steps.size(), static_cast<size_t>(2));
	for (const Step& step : steps)
	{
		CHECK_EQ(step.models, 0);
	}

	// Without a models setting to switch, whatever was asked, one step per replay that leaves it alone
	for (Models models : {Models::On, Models::Off, Models::Both})
	{
		steps = PlanSteps(replays, models, Playback::Timedemo, false);
		CHECK_EQ(steps.size(), static_cast<size_t>(2));
		for (const Step& step : steps)
		{
			CHECK_EQ(step.models, kModelsNotApplicable);
		}
	}

	CHECK(PlanSteps({}, Models::Both, Playback::Timedemo, true).empty());

	CHECK_EQ(std::string(PlaybackName(Playback::Timedemo)), std::string("timedemo"));
	CHECK_EQ(std::string(PlaybackName(Playback::Realtime)), std::string("realtime"));
	CHECK_EQ(std::string(ModelsName(1)), std::string("on"));
	CHECK_EQ(std::string(ModelsName(0)), std::string("off"));
	CHECK_EQ(std::string(ModelsName(kModelsNotApplicable)), std::string("n/a"));
}

static void TestBotPlanning()
{
	const std::vector<std::string> maps = {"RR_JOYPOLIS", "RR_METROPOLIS"};

	std::vector<Step> steps = PlanBotSteps(maps, 0x1234u, 700, Models::Both, Playback::Timedemo, true);
	CHECK_EQ(steps.size(), static_cast<size_t>(4));
	if (steps.size() == 4)
	{
		CHECK_EQ(steps[0].map, std::string("RR_JOYPOLIS"));
		CHECK_EQ(steps[0].models, 1);
		CHECK_EQ(steps[1].map, std::string("RR_JOYPOLIS"));
		CHECK_EQ(steps[1].models, 0);
		CHECK_EQ(steps[2].map, std::string("RR_METROPOLIS"));
		CHECK_EQ(steps[3].models, 0);
		for (const Step& step : steps)
		{
			CHECK(step.kind == StepKind::BotRace);
			CHECK_EQ(step.seed, static_cast<uint32_t>(0x1234u));
			CHECK_EQ(step.ticLimit, static_cast<uint32_t>(700));
			CHECK(step.playback == Playback::Timedemo);
			CHECK_EQ(StepName(step), step.map);
		}
	}

	// Defaults, and one step a map without a models setting
	const std::vector<std::string> expectedDefaults = {
		"RR_JOYPOLIS",
		"RR_CITYESCAPE",
		"RR_SPEEDHIGHWAY",
		"RR_CARNIVALNIGHT",
		"RR_DEATHEGG",
		"RR_STORMRIG",
	};
	steps = PlanBotSteps(DefaultMaps(), kDefaultSeed, kDefaultTicLimit, Models::Both, Playback::Realtime, false);
	CHECK_EQ(steps.size(), expectedDefaults.size());
	CHECK_EQ(DefaultMaps().size(), expectedDefaults.size());
	for (size_t i = 0; i < steps.size() && i < expectedDefaults.size(); i++)
	{
		CHECK_EQ(steps[i].map, expectedDefaults[i]);
	}
	CHECK_EQ(kDefaultTicLimit, static_cast<uint32_t>(3500));
	CHECK_EQ(kDefaultSeed, static_cast<uint32_t>(0x5252424Eu));
	for (const Step& step : steps)
	{
		CHECK_EQ(step.models, kModelsNotApplicable);
		CHECK(step.playback == Playback::Realtime);
	}

	CHECK(PlanBotSteps({}, kDefaultSeed, 1, Models::On, Playback::Timedemo, true).empty());

	// A replay step's name is its file without the folder
	Step replay = PlanSteps({"bench/a.lmp"}, Models::On, Playback::Timedemo, true)[0];
	CHECK(replay.kind == StepKind::Replay);
	CHECK_EQ(StepName(replay), std::string("a.lmp"));
	CHECK_EQ(BaseName("C:\\x\\b.lmp"), std::string("b.lmp"));
	CHECK_EQ(BaseName("b.lmp"), std::string("b.lmp"));
	CHECK_EQ(std::string(KindName(StepKind::Replay)), std::string("replay"));
	CHECK_EQ(std::string(KindName(StepKind::BotRace)), std::string("bots"));
}

static Request Parse(const std::vector<std::string>& args, std::string* error = nullptr)
{
	Request request;
	const std::string result = ParseRequest(args, request);
	if (error)
	{
		*error = result;
	}
	else
	{
		CHECK(result.empty());
	}
	return request;
}

static void TestRequest()
{
	// No arguments: prefer replays, with bot races as the fallback
	Request request = Parse({});
	CHECK(request.suite == Suite::Default);
	CHECK(request.target.empty());
	CHECK(request.models == Models::Both);
	CHECK(request.playback == Playback::Timedemo);
	CHECK_EQ(request.seed, kDefaultSeed);
	CHECK_EQ(request.ticLimit, kDefaultTicLimit);
	CHECK(!request.quit);

	request = Parse({"bots", "RR_JOYPOLIS", "off", "realtime", "tics=350", "seed=ABCDEF", "-quit"});
	CHECK(request.suite == Suite::Bots);
	CHECK_EQ(request.target, std::string("RR_JOYPOLIS"));
	CHECK(request.models == Models::Off);
	CHECK(request.playback == Playback::Realtime);
	CHECK_EQ(request.ticLimit, static_cast<uint32_t>(350));
	CHECK_EQ(request.seed, static_cast<uint32_t>(0xABCDEFu));
	CHECK(request.quit);

	// Case doesn't matter for the words, 0x is accepted, and the order of the options doesn't matter
	request = Parse({"BOTS", "TICS=10", "Seed=0xdeadBEEF", "ON", "TimeDemo"});
	CHECK(request.suite == Suite::Bots);
	CHECK(request.target.empty());
	CHECK(request.models == Models::On);
	CHECK_EQ(request.ticLimit, static_cast<uint32_t>(10));
	CHECK_EQ(request.seed, static_cast<uint32_t>(0xDEADBEEFu));

	request = Parse({"replays"});
	CHECK(request.suite == Suite::Replays);
	CHECK(request.target.empty());
	request = Parse({"replays", "ghz.lmp", "both", "-quit"});
	CHECK(request.suite == Suite::Replays);
	CHECK_EQ(request.target, std::string("ghz.lmp"));
	CHECK(request.quit);

	// quit is the word for the game's command line, where -quit would be one of the game's own options
	request = Parse({"bots", "quit", "tics=5"});
	CHECK(request.quit);
	CHECK_EQ(request.ticLimit, static_cast<uint32_t>(5));
	CHECK(request.target.empty());

	// A file by itself still works, as before; all is the suite
	request = Parse({"ghz.lmp", "on"});
	CHECK(request.suite == Suite::Replays);
	CHECK_EQ(request.target, std::string("ghz.lmp"));
	CHECK(request.models == Models::On);
	request = Parse({"all", "off"});
	CHECK(request.suite == Suite::All);
	CHECK(request.models == Models::Off);

	// bots and replays are words only first: after it, a name is a name
	request = Parse({"replays", "bots"});
	CHECK_EQ(request.target, std::string("bots"));

	// Mistakes say what is wrong, and a number or a seed that isn't valid is not taken
	std::string error;
	Parse({"-fast"}, &error);
	CHECK(error.find("unknown option -fast") != std::string::npos);
	Parse({"bots", "a", "b"}, &error);
	CHECK(error.find("one map") != std::string::npos);
	Parse({"replays", "a", "b"}, &error);
	CHECK(error.find("one replay") != std::string::npos);
	for (const char* bad : {"tics=0", "tics=", "tics=-5", "tics=12x", "tics=1000001", "tics=99999999999"})
	{
		Parse({"bots", bad}, &error);
		CHECK(error.find("tics=") != std::string::npos);
	}
	for (const char* bad : {"seed=", "seed=0", "seed=0x0", "seed=xyz", "seed=123456789", "seed=0x"})
	{
		Parse({"bots", bad}, &error);
		CHECK(error.find("seed=") != std::string::npos);
	}
	Parse({"replays", "tics=5"}, &error);
	CHECK(error.find("bot races") != std::string::npos);
	Parse({"a.lmp", "seed=5"}, &error);
	CHECK(error.find("bot races") != std::string::npos);
	CHECK(Parse({"tics=1000000"}).ticLimit == kMaxTicLimit);
	CHECK(Parse({"tics=100"}).suite == Suite::Bots);
	CHECK(Parse({"seed=1"}).suite == Suite::Bots);
	CHECK(Parse({"all", "tics=100", "seed=1"}).suite == Suite::All);

	uint32_t value = 0;
	CHECK(ParseHex("FfFfFfFf", value) && value == 0xFFFFFFFFu);
	CHECK(ParseHex("1", value) && value == 1u);
	CHECK(!ParseHex("0000", value));
	CHECK(ParseCount("1", 5, value) && value == 1u);
	CHECK(!ParseCount("6", 5, value));

	// Bare bot options select bots instead of being ignored when replays exist.
	request = Parse({"tics=100", "seed=1234"});
	CHECK(request.suite == Suite::Bots);
	CHECK_EQ(request.ticLimit, static_cast<uint32_t>(100));
	CHECK_EQ(request.seed, static_cast<uint32_t>(0x1234));
	request = Parse({"all", "ghz.lmp"});
	CHECK(request.suite == Suite::Replays); // preserve the existing all-with-target behavior

	// The default plan plays only replays; all explicitly adds the bot races.
	const std::vector<std::string> replays = {"bench/a.lmp", "bench/b.lmp"};
	std::vector<Step> steps = PlanRun(Parse({}), replays, true);
	CHECK_EQ(steps.size(), static_cast<size_t>(4));
	for (size_t i = 0; i < steps.size() && i / 2 < replays.size(); i++)
	{
		CHECK(steps[i].kind == StepKind::Replay);
		CHECK_EQ(steps[i].replay, replays[i / 2]);
		CHECK_EQ(steps[i].models, i % 2 == 0 ? 1 : 0);
	}
	const size_t defaultCount = DefaultMaps().size();
	steps = PlanRun(Parse({"all"}), replays, true);
	CHECK_EQ(steps.size(), defaultCount * 2 + replays.size() * 2); // default maps and 2 replays, models on and off
	if (steps.size() == defaultCount * 2 + replays.size() * 2)
	{
		for (size_t i = 0; i < defaultCount * 2; i++)
		{
			CHECK(steps[i].kind == StepKind::BotRace);
			CHECK_EQ(steps[i].map, DefaultMaps()[i / 2]);
		}
		for (size_t i = 0; i < replays.size() * 2; i++)
		{
			CHECK(steps[defaultCount * 2 + i].kind == StepKind::Replay);
		}
		CHECK_EQ(steps[defaultCount * 2].replay, std::string("bench/a.lmp"));
	}

	steps = PlanRun(Parse({"bots", "RR_METROPOLIS", "on", "tics=99"}), replays, true);
	CHECK_EQ(steps.size(), static_cast<size_t>(1)); // the replays aren't run
	if (steps.size() == 1)
	{
		CHECK_EQ(steps[0].map, std::string("RR_METROPOLIS"));
		CHECK_EQ(steps[0].ticLimit, static_cast<uint32_t>(99));
		CHECK_EQ(steps[0].models, 1);
	}

	steps = PlanRun(Parse({"bots"}), replays, true);
	CHECK_EQ(steps.size(), defaultCount * 2);

	steps = PlanRun(Parse({"replays", "off", "realtime"}), replays, true);
	CHECK_EQ(steps.size(), static_cast<size_t>(2)); // the bot races aren't run
	for (const Step& step : steps)
	{
		CHECK(step.kind == StepKind::Replay);
		CHECK_EQ(step.models, 0);
		CHECK(step.playback == Playback::Realtime);
	}

	// Without replays, default and all fall back to bots; without models, a step each.
	for (const Request& fallback : {Parse({}), Parse({"all"}), Parse({"bots"})})
	{
		steps = PlanRun(fallback, {}, true);
		CHECK_EQ(steps.size(), defaultCount * 2);
		for (size_t i = 0; i < steps.size() && i / 2 < defaultCount; i++)
		{
			CHECK(steps[i].kind == StepKind::BotRace);
			CHECK_EQ(steps[i].map, DefaultMaps()[i / 2]);
		}
		CHECK_EQ(PlanRun(fallback, {}, false).size(), defaultCount);
	}
	CHECK_EQ(PlanRun(Parse({}), replays, false).size(), static_cast<size_t>(2));
	CHECK_EQ(PlanRun(Parse({"all"}), replays, false).size(), defaultCount + replays.size());
	steps = PlanRun(Parse({"tics=100", "seed=1234"}), replays, false);
	CHECK_EQ(steps.size(), defaultCount);
	for (const Step& step : steps)
	{
		CHECK(step.kind == StepKind::BotRace);
		CHECK_EQ(step.ticLimit, static_cast<uint32_t>(100));
		CHECK_EQ(step.seed, static_cast<uint32_t>(0x1234));
	}
	CHECK(PlanRun(Parse({"replays"}), {}, true).empty());
}

static void TestChecksum()
{
	// FNV-1a: the offset basis with nothing added, and the known value for a single zero byte widened to four
	CHECK_EQ(Checksum().Value(), static_cast<uint32_t>(2166136261u));
	Checksum zero;
	zero.Add(0);
	uint32_t expected = 2166136261u;
	for (int i = 0; i < 4; i++)
	{
		expected = (expected ^ 0u) * 16777619u;
	}
	CHECK_EQ(zero.Value(), expected);

	// The same values in the same order give the same number, whatever else was computed in between
	Checksum a, b;
	for (uint32_t v : {1u, 2u, 3u, 0xFFFFFFFFu})
	{
		a.Add(v);
		b.Add(v);
	}
	CHECK_EQ(a.Value(), b.Value());

	// A different value, a different order, or a missing value changes it
	Checksum changed, reordered, shorter;
	for (uint32_t v : {1u, 2u, 4u, 0xFFFFFFFFu})
	{
		changed.Add(v);
	}
	for (uint32_t v : {2u, 1u, 3u, 0xFFFFFFFFu})
	{
		reordered.Add(v);
	}
	for (uint32_t v : {1u, 2u, 3u})
	{
		shorter.Add(v);
	}
	CHECK(changed.Value() != a.Value());
	CHECK(reordered.Value() != a.Value());
	CHECK(shorter.Value() != a.Value());

	// Every byte counts: a change in the top byte of a value is seen
	Checksum low, high;
	low.Add(0x00000001u);
	high.Add(0x01000001u);
	CHECK(low.Value() != high.Value());

	CHECK_EQ(HexText(0), std::string("00000000"));
	CHECK_EQ(HexText(0xABCu), std::string("00000abc"));
	CHECK_EQ(HexText(0xDEADBEEFu), std::string("deadbeef"));
}

static void TestConfirmText()
{
	CHECK_EQ(ConfirmText(2, 3, true), std::string("Run 2 bot races (+ 3 replays), models on & off, uncapped?"));
	CHECK_EQ(ConfirmText(2, 1, true), std::string("Run 2 bot races (+ 1 replay), models on & off, uncapped?"));
	CHECK_EQ(ConfirmText(2, 0, true), std::string("Run 2 bot races, models on & off, uncapped?"));
	CHECK_EQ(ConfirmText(1, 0, false), std::string("Run 1 bot race, uncapped?"));
	CHECK_EQ(ConfirmText(0, 6, true), std::string("Run 6 replays, models on & off, uncapped?"));
	CHECK_EQ(ConfirmText(0, 1, false), std::string("Run 1 replay, uncapped?"));
	CHECK_EQ(ConfirmText(0, 2, true), std::string("Run 2 replays, models on & off, uncapped?"));
}

static bool Finite(const Metrics& m)
{
	for (double v : {m.wall_sec, m.avg_fps, m.logic_ms, m.players_ms, m.thinkers_ms, m.bots_ms, m.chk_per_tic,
			m.us_per_chk, m.r3d_ms, m.us_per_poly, m.polys_per_frame, m.drawcalls_per_frame, m.nodesort_ms, m.nodedraw_ms,
			m.spritesort_ms, m.spritedraw_ms, m.batchsort_ms, m.batchdraw_ms, m.ui_ms, m.swap_ms})
	{
		if (!std::isfinite(v))
		{
			return false;
		}
	}
	return true;
}

static void TestMetrics()
{
	// A timer of 1000 units per second, so a unit is a millisecond
	Accum a;
	a.AddTic(2, 1, 1, 0, 10);
	a.AddTic(4, 2, 1, 1, 20);
	a.AddTic(6, 3, 2, 2, 30);
	// Four displayed frames, three of them drawing the 3D view
	a.AddFrame(true, 10, 1, 2);
	a.AddHardwareFrame(100, 5, 1, 2, 3, 4, 5, 6);
	a.AddFrame(true, 20, 1, 2);
	a.AddHardwareFrame(200, 6, 1, 2, 3, 4, 5, 6);
	a.AddFrame(false, 999, 3, 4); // the 3D view wasn't drawn: its render time is not counted
	a.AddFrame(true, 30, 1, 2);
	a.AddHardwareFrame(300, 7, 7, 8, 9, 10, 11, 12);

	const Metrics m = Compute(a, 2.0, 1000.0);
	CHECK_NEAR(m.wall_sec, 2.0);
	CHECK_NEAR(m.avg_fps, 2.0); // 4 frames in 2 s
	CHECK_EQ(m.tics, static_cast<uint64_t>(3));
	CHECK_EQ(m.frames, static_cast<uint64_t>(4));
	CHECK_EQ(m.worldframes, static_cast<uint64_t>(3));
	CHECK_NEAR(m.logic_ms, 4.0);
	CHECK_NEAR(m.players_ms, 2.0);
	CHECK_NEAR(m.thinkers_ms, 4.0 / 3.0);
	CHECK_NEAR(m.bots_ms, 1.0);
	CHECK_NEAR(m.chk_per_tic, 20.0);
	CHECK_NEAR(m.us_per_chk, 12.0 * 1000.0 / 60.0); // 12 ms of logic over 60 checks
	CHECK_NEAR(m.r3d_ms, 20.0);
	CHECK_NEAR(m.us_per_poly, 60.0 * 1000.0 / 600.0);
	CHECK_NEAR(m.polys_per_frame, 200.0);
	CHECK_NEAR(m.drawcalls_per_frame, 6.0);
	CHECK_NEAR(m.nodesort_ms, 3.0);
	CHECK_NEAR(m.nodedraw_ms, 4.0);
	CHECK_NEAR(m.spritesort_ms, 5.0);
	CHECK_NEAR(m.spritedraw_ms, 6.0);
	CHECK_NEAR(m.batchsort_ms, 7.0);
	CHECK_NEAR(m.batchdraw_ms, 8.0);
	CHECK_NEAR(m.ui_ms, 6.0 / 4.0);
	CHECK_NEAR(m.swap_ms, 10.0 / 4.0);

	// A different timer scales every time and nothing else: 1,000,000 units per second makes a unit a microsecond
	const Metrics micro = Compute(a, 2.0, 1000000.0);
	CHECK_NEAR(micro.logic_ms, 4.0 / 1000.0);
	CHECK_NEAR(micro.us_per_chk, 12.0 / 60.0);
	CHECK_NEAR(micro.avg_fps, 2.0);
	CHECK_NEAR(micro.chk_per_tic, 20.0);
	CHECK_NEAR(micro.polys_per_frame, 200.0);

	// A step that measured nothing (a replay that ended at once, a software renderer, no checks) gives zeros
	for (double wall : {0.0, -1.0, 1.5})
	{
		for (double rate : {0.0, 1000.0})
		{
			const Metrics zero = Compute(Accum(), wall, rate);
			CHECK(Finite(zero));
			CHECK_NEAR(zero.avg_fps, 0.0);
			CHECK_NEAR(zero.logic_ms, 0.0);
			CHECK_NEAR(zero.us_per_chk, 0.0);
			CHECK_NEAR(zero.r3d_ms, 0.0);
			CHECK_NEAR(zero.us_per_poly, 0.0);
			CHECK_NEAR(zero.polys_per_frame, 0.0);
			CHECK_NEAR(zero.ui_ms, 0.0);
		}
	}
	CHECK_NEAR(Compute(Accum(), -1.0, 1000.0).wall_sec, 0.0);

	// Tics without checks: no division by the number of checks
	Accum tics;
	tics.AddTic(5, 1, 1, 1, 0);
	const Metrics nochecks = Compute(tics, 1.0, 1000.0);
	CHECK(Finite(nochecks));
	CHECK_NEAR(nochecks.logic_ms, 5.0);
	CHECK_NEAR(nochecks.us_per_chk, 0.0);

	// Frames that never drew the 3D view (a menu, a paused level): no 3D average, but UI and swap
	Accum noworld;
	noworld.AddFrame(false, 77, 2, 4);
	const Metrics flat = Compute(noworld, 1.0, 1000.0);
	CHECK(Finite(flat));
	CHECK_NEAR(flat.r3d_ms, 0.0);
	CHECK_NEAR(flat.ui_ms, 2.0);
	CHECK_NEAR(flat.swap_ms, 4.0);

	// Frames drawn by Software: a 3D time, and none of the hardware renderer's
	Accum software;
	software.AddFrame(true, 8, 1, 1);
	const Metrics soft = Compute(software, 1.0, 1000.0);
	CHECK_NEAR(soft.r3d_ms, 8.0);
	CHECK_NEAR(soft.us_per_poly, 0.0);
	CHECK_NEAR(soft.polys_per_frame, 0.0);

	// Counts are added exactly even when they are far beyond what a double holds exactly
	Accum big;
	big.AddTic(UINT64_C(1) << 60, 0, 0, 0, 1);
	big.AddTic(1, 0, 0, 0, 1);
	CHECK_EQ(big.logic, (UINT64_C(1) << 60) + 1);
}

static Result Sample()
{
	Result r;
	r.date = "2026-12-09T14:03:00";
	r.version = "v2.4_z0-dev (1a2b3c4d)";
	r.kind = "replay";
	r.name = "RR_GREENHILLS-sonic-Zeb.lmp";
	r.map = "RR_GREENHILLS";
	r.seed = "-";
	r.checksum = "0badf00d";
	r.mode = "timedemo";
	r.models = "on";
	r.resolution = "1920x1080";
	r.renderer = "VibeRant Vulkan";
	r.metrics.wall_sec = 12.3456;
	r.metrics.avg_fps = 301.234;
	r.metrics.tics = 3000;
	r.metrics.frames = 3719;
	r.metrics.worldframes = 3719;
	r.metrics.logic_ms = 0.5;
	r.metrics.bots_ms = 0.25;
	r.metrics.us_per_chk = 2.5;
	r.metrics.r3d_ms = 1.25;
	r.metrics.us_per_poly = 0.125;
	r.metrics.polys_per_frame = 10000;
	r.metrics.drawcalls_per_frame = 55;
	return r;
}

static void TestCsv()
{
	CHECK_EQ(CsvField("plain"), std::string("plain"));
	CHECK_EQ(CsvField("a,b"), std::string("\"a,b\""));
	CHECK_EQ(CsvField("say \"hi\""), std::string("\"say \"\"hi\"\"\""));
	CHECK_EQ(CsvField("two\nlines"), std::string("\"two\nlines\""));
	CHECK_EQ(CsvField(""), std::string(""));

	const std::vector<std::string> header = Fields(CsvHeader());
	CHECK_EQ(header.size(), static_cast<size_t>(34));
	CHECK_EQ(header[0], std::string("date"));
	CHECK_EQ(header[2], std::string("kind"));
	CHECK_EQ(header[3], std::string("name"));
	CHECK_EQ(header[9], std::string("seed"));
	CHECK_EQ(header[10], std::string("checksum"));
	CHECK_EQ(header[11], std::string("wall_sec"));
	CHECK_EQ(header[19], std::string("bots_ms"));
	CHECK_EQ(header[21], std::string("us_per_chk"));
	CHECK_EQ(header[33], std::string("swap_ms"));

	Result r = Sample();
	std::vector<std::string> row = Fields(CsvRow(r));
	CHECK_EQ(row.size(), header.size());
	if (row.size() == header.size())
	{
		CHECK_EQ(row[0], std::string("2026-12-09T14:03:00"));
		CHECK_EQ(row[1], std::string("v2.4_z0-dev (1a2b3c4d)"));
		CHECK_EQ(row[2], std::string("replay"));
		CHECK_EQ(row[3], std::string("RR_GREENHILLS-sonic-Zeb.lmp"));
		CHECK_EQ(row[5], std::string("timedemo"));
		CHECK_EQ(row[6], std::string("on"));
		CHECK_EQ(row[7], std::string("1920x1080"));
		CHECK_EQ(row[8], std::string("VibeRant Vulkan"));
		CHECK_EQ(row[9], std::string("-"));
		CHECK_EQ(row[10], std::string("0badf00d"));
		CHECK_EQ(row[11], std::string("12.346"));
		CHECK_EQ(row[12], std::string("301.23"));
		CHECK_EQ(row[13], std::string("3000"));
		CHECK_EQ(row[14], std::string("3719"));
		CHECK_EQ(row[16], std::string("0.5000"));
		CHECK_EQ(row[19], std::string("0.2500")); // bots_ms
		CHECK_EQ(row[21], std::string("2.5000")); // us_per_chk
		CHECK_EQ(row[22], std::string("1.2500")); // r3d_ms
		CHECK_EQ(row[23], std::string("0.1250")); // us_per_poly
		CHECK_EQ(row[24], std::string("10000.0"));
		CHECK_EQ(row[25], std::string("55.0"));
	}

	// A name with a comma keeps the columns in place
	r.name = "a,b \"c\".lmp";
	row = Fields(CsvRow(r));
	CHECK_EQ(row.size(), header.size());
	CHECK_EQ(row[3], std::string("a,b \"c\".lmp"));
	CHECK_EQ(row[11], std::string("12.346"));

	// A bot race's row has its seed and a map
	Result bots = Sample();
	bots.kind = "bots";
	bots.name = bots.map = "RR_JOYPOLIS";
	bots.seed = HexText(kDefaultSeed);
	bots.metrics.bots_ms = 1.5;
	row = Fields(CsvRow(bots));
	CHECK_EQ(row.size(), header.size());
	CHECK_EQ(row[2], std::string("bots"));
	CHECK_EQ(row[3], std::string("RR_JOYPOLIS"));
	CHECK_EQ(row[4], std::string("RR_JOYPOLIS"));
	CHECK_EQ(row[9], std::string("5252424e"));
	CHECK_EQ(row[19], std::string("1.5000"));

	// A step that measured nothing is written as zeros
	Result empty = Sample();
	empty.metrics = Compute(Accum(), 0.0, 0.0);
	for (const std::string& field : Fields(CsvRow(empty)))
	{
		CHECK(field.find("nan") == std::string::npos && field.find("inf") == std::string::npos);
	}
}

static void TestTable()
{
	CHECK(TableText({}).empty() || Lines(TableText({})).size() <= 2);

	std::vector<Result> results = {Sample(), Sample()};
	results[1].name = "short.lmp";
	results[1].checksum = "deadbeef";
	results[1].models = "off";
	results[1].metrics.avg_fps = 5.0;

	const std::vector<std::string> lines = Lines(TableText(results));
	// A title line, a blank line, the headings, and a line for each step
	CHECK_EQ(lines.size(), static_cast<size_t>(5));
	if (lines.size() == 5)
	{
		CHECK(lines[0].find("v2.4_z0-dev (1a2b3c4d)") != std::string::npos);
		CHECK(lines[0].find("VibeRant Vulkan") != std::string::npos);
		CHECK(lines[0].find("1920x1080") != std::string::npos);
		CHECK(lines[1].empty());
		// Columns line up: the headings and rows are as wide as each other
		CHECK_EQ(lines[3].size(), lines[2].size());
		CHECK_EQ(lines[4].size(), lines[2].size());
		CHECK(lines[2].find("name") == 0);
		CHECK(lines[2].find("checksum") != std::string::npos);
		CHECK(lines[3].find("0badf00d") != std::string::npos);
		CHECK(lines[4].find("deadbeef") != std::string::npos);
		CHECK(lines[3].find("RR_GREENHILLS-sonic-Zeb.lmp") == 0);
		CHECK(lines[4].find("short.lmp") == 0);
		CHECK(lines[3].find("301.2") != std::string::npos);
		CHECK(lines[4].find("5.0") != std::string::npos);
	}
}

static void TestAutoBench()
{
	// Empty, whitespace-only, or comment-only trigger files run the default suite and quit when finished.
	for (const std::string& content : {std::string(""), std::string("  \t\r\n  \n"), std::string("# comment\n   # second\r\n")})
	{
		Request r;
		CHECK_EQ(ParseAutoBench(content, r), std::string(""));
		CHECK(r.suite == Suite::Default);
		CHECK(r.target.empty());
		CHECK(r.models == Models::Both);
		CHECK(r.playback == Playback::Timedemo);
		CHECK(r.quit);
	}

	// UTF-8 BOM, leading comments, CRLF, and an optional leading "bench" keyword
	{
		Request r;
		const std::string text = "\xEF\xBB\xBF# header\r\n  BENCH bots RR_JOYPOLIS off tics=500 seed=1234abcd  \r\nignored second line\n";
		CHECK_EQ(ParseAutoBench(text, r), std::string(""));
		CHECK(r.suite == Suite::Bots);
		CHECK_EQ(r.target, std::string("RR_JOYPOLIS"));
		CHECK(r.models == Models::Off);
		CHECK(r.playback == Playback::Timedemo);
		CHECK_EQ(r.ticLimit, static_cast<uint32_t>(500));
		CHECK_EQ(r.seed, static_cast<uint32_t>(0x1234abcd));
		CHECK(r.quit);
	}

	// Explicit quit and -quit both succeed and keep quit=true
	for (const std::string& text : {std::string("all quit"), std::string("replays -quit")})
	{
		Request r;
		CHECK_EQ(ParseAutoBench(text, r), std::string(""));
		CHECK(r.quit);
	}

	// noquit leaves the game open on the title screen after finishing
	{
		Request r;
		CHECK_EQ(ParseAutoBench("bots noquit", r), std::string(""));
		CHECK(r.suite == Suite::Bots);
		CHECK(!r.quit);
	}

	// Combining quit and noquit is rejected
	{
		Request r;
		CHECK(!ParseAutoBench("bots quit noquit", r).empty());
	}

	// Invalid bench arguments still fail with an error
	{
		Request r;
		CHECK(!ParseAutoBench("bots tics=0", r).empty());
		CHECK(!ParseAutoBench("replays tics=100", r).empty());
		CHECK(!ParseAutoBench("--bogus", r).empty());
	}
}

int main()
{
	TestReplayDiscovery();
	TestStepPlanning();
	TestBotPlanning();
	TestRequest();
	TestAutoBench();
	TestChecksum();
	TestConfirmText();
	TestMetrics();
	TestCsv();
	TestTable();

	if (failures)
	{
		std::fprintf(stderr, "%d checks failed\n", failures);
		return 1;
	}
	std::printf("bench core: ok\n");
	return 0;
}
