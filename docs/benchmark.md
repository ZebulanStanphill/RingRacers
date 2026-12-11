# Benchmark

The `bench` console command runs the same work again and again so that two builds (or two renderers, or 3D models on
and off) can be compared on it: races of CPU bots from a fixed random seed, and replays. It writes down how long the
game logic and the renderer took on each step, and a checksum of where each step ended. It is on every platform.
It only starts what the game already does and reads timers: physics, items, bots, random numbers, tic rate, and how
a replay plays back are the game's own, and nothing the benchmark does feeds back into them.

## Bot races

A bot race is an ordinary single-player Match Race, started the way the Play menu starts one, with these settings that
the benchmark sets before it starts and puts back when the run ends:

- Bots at Lv.6 (`bots`), Gear 2 (`gamespeed`), and 16 racers (`maxplayers`). The game adds 15 CPU bots, and the benchmark
  has the local player's kart driven by the same bot logic (the way a kart is steered after the finish line, with the
  bots' level and style), so all 16 race the whole time on the full CPU bot AI, with the game's own physics,
  collision, items, thinkers, HUD, and 3D view. No control reaches the race (a stick that drifts doesn't turn a kart), and
  the camera follows that kart as it races, so what is drawn is the same in every run. The local player isn't made a
  spectator, and the view isn't moved to another racer: in a single-player game a spectator is a full kart in the
  field (the game skips spectators' collision only in netgames).
- The synced random number generators start from a fixed seed (`5252424e` unless `seed=` says otherwise). The game seeds
  them at a level's setup, and the benchmark gives that call its seed in place of the clock's. The bots' characters
  are picked from those numbers, so they are the same in every run, but only among the characters this save has
  unlocked: **compare builds on the same save data**, or the bots will be different characters.
- The race stops after 3,500 tics (100 seconds of racing, `tics=` changes it), or when the level ends before that. The
  game goes back to the title screen after each race, so the next one starts the same way whatever came before.

The six default maps cover the main game-logic and rendering paths:

- `RR_JOYPOLIS`: dense 16-racer combat, high polygon count, and heavy sprite drawing.
- `RR_CITYESCAPE`: largest map geometry (linedefs, sectors, slopes, portals, and horizons) and highest `P_CheckPosition` collision rate.
- `RR_SPEEDHIGHWAY`: highest draw-call and batch-draw load, solid midtextures, translucent FOFs, and heavy player physics.
- `RR_CARNIVALNIGHT`: heaviest FOF and swimmable-water physics, conveyors/scrollers, portals, polyobjects, and map Lua.
- `RR_DEATHEGG`: heaviest map Lua scripts, moving polyobjects, slopes, FOFs, and multiple skyboxes.
- `RR_STORMRIG`: heaviest portals, weather precipitation (`precipmobj_t`), heavy bot AI, and heavy 3D/sprite rendering.

## Replays

Put `.lmp` replays in `bench/` in the game folder (the folder with `ringconfig.cfg`; `E:\ringracers\ringracers\` on Xbox).
`bench` runs every `.lmp` file there by name, ignoring case. A replay that needs add-ons is played with them added,
as `playdemo -addfiles` does, and one that can't be played (missing, corrupt, from an incompatible version) is
skipped with a warning, and the run goes on. Staff ghosts, which are inside `staffghosts.pk3`, can be extracted
from it (each `.lmp` in it is a replay) into `bench/`. A replay saves its own random seeds, which is why it needs none
from the benchmark.

## Running it

```
bench [all|bots [map]|replays [file]|file.lmp] [on|off|both] [timedemo|realtime] [tics=N] [seed=HEX] [quit]
benchstop
```

- `bench` by itself: every replay in `bench/`, or the bot races on the six default maps if there are no replays.
- `bench all`: the bot races on the six default maps, and then every replay in `bench/`.
- `bench bots [map]`: only bot races, on the default maps or on `map` (any name the `map` command takes).
  `tics=N` (1 to 1,000,000) and `seed=HEX` (1 to 8 hexadecimal digits) are for bot races.
  Either option without a suite keyword selects `bots`.
- `bench replays [file]`: only replays, every one in `bench/`, or `file` by its name or its path from the game folder
  (`.lmp` is added if left off), looked for in the game folder and then in `bench/`. `bench file.lmp` still works.
- `on`, `off`, `both` (the default): which settings of `gr_models` (3D models) to run each step with, `both` meaning
  on and then off. Without a hardware renderer (Software), there is no such setting, and each step runs once.
- `timedemo` (the default): one frame per tic as fast as the machine goes, with V-Sync off and no frame rate cap,
  like the `timedemo` command; a step takes a fraction of its length. `realtime`: the normal 35 tics per second,
  with the game's frame pacing and V-Sync as set.
- `quit` (`-quit` also works in the console): quits the game when the run is finished (not when it is stopped). Use `quit` on the game's command line, like `+bench bots RR_JOYPOLIS off tics=350 quit`: there a word that starts with `-` ends the command's arguments and is one of the game's own options.
- `benchstop` stops a run. So does stopping a replay yourself (Esc, `stopdemo`, `exitgame`), or leaving a race for the
  title screen. Either puts back what a run changes (`gr_models`, `vid_wait`, and for bot races `bots`, `gamespeed`,
  and `maxplayers`) and returns to the title screen.

The Extras menu lists "Benchmark" (last) and asks before running the defaults ("Run 3 replays, models on & off,
uncapped?", or "Run 6 bot races, models on & off, uncapped?" without replays), so a controller is all it takes on Xbox.
A release of the fork shows it only when `bench/` has replays, so other players see no change; any other build (the Xbox app before a release, a
development build) always shows it, since the bot races need no files.

Run it from the title screen or a menu: not inside a level, and not in a netgame. Don't touch the controls during a
run; they can't reach a race or a replay, but the menu and the console would stop it.

### Hands-free runs on Xbox

Because UWP apps on Xbox do not accept command-line arguments from Xbox Device Portal, placing a one-shot file named
`autobench.txt` in `<LocalState>` (uploadable via Device Portal without touching the USB drive) starts a benchmark
automatically on the next launch and exits cleanly when it finishes:

- The game reads `<LocalState>\autobench.txt` once after startup finishes and deletes it immediately so a crash or
  bad argument cannot boot-loop the console.
- An empty file (or comments starting with `#` only) runs the default suite with `quit`.
- Otherwise, the first non-empty, non-comment line is parsed as `bench` arguments (with an optional leading `bench`
  word ignored) and `quit` enabled automatically unless `noquit` is passed—for example `bots`, `all`, `replays`, or
  `bots RR_JOYPOLIS off tics=500`.
- When a run finishes with `quit`, the game waits for the Xbox sampling profiler to finish writing `bench-profile.txt`
  and flushes `uwp-profile.txt` and `latest-log.txt` (both USB and `<LocalState>\logs`) before exiting back to Dev Home.

## Results

In the game folder:

- `bench-results.csv`: a fresh file for each run, with a header and one appended row for each step finished.
- `bench-results.txt`: the table of the last run. The previous table is removed when a run starts.
- `latest-log.txt`: a `BENCH:` line for each step with the numbers and the checksum, plus what happened (skipped steps,
  stops).
- On Xbox, `bench-profile.txt`: the sampling profile of the whole run, in the format of `uwp-profile.txt` (see
  `uwp/tools/profile-report.py`), with samples while a level played only. VibeRant D3D's 3D view is split into
  "3D view (models on)" and "3D view (models off)".

On Xbox, all three benchmark output files are also written to `<LocalState>\logs` for retrieval through Xbox
Device Portal. The local copies are written even when the USB destination cannot be opened, and profiles are
published after a complete write. `latest-log.txt` and `uwp-profile.txt` are mirrored there too.

Each run clears the previous benchmark CSV, table, and Xbox profile before it starts, including the local mirrors,
so an interrupted run leaves no stale results or profile from an earlier run.

A step is measured from when its level is ready (after the loading and the wipe) to when its replay ends or its race
has run its tics. The columns of the CSV:

| column | what |
| --- | --- |
| `date`, `version`, `kind`, `name`, `map`, `mode`, `models`, `resolution`, `renderer` | the step; `kind` is `replay` or `bots`, `name` the replay's file or the race's map, `models` is `n/a` without a models setting |
| `seed` | a bot race's random seed in hexadecimal, `-` for a replay |
| `checksum` | where the step ended, in hexadecimal (see below) |
| `wall_sec`, `avg_fps` | seconds of the step on the clock; displayed frames per second |
| `tics`, `frames`, `worldframes` | tics run, frames displayed, frames that drew the 3D view |
| `logic_ms`, `players_ms`, `thinkers_ms`, `bots_ms` | per tic: the whole tic, players' thinking, the thinkers, and the bots' commands |
| `chk_per_tic`, `us_per_chk` | `P_CheckPosition` calls per tic; microseconds of tic time per call |
| `r3d_ms` | per frame that drew the 3D view |
| `us_per_poly`, `polys_per_frame`, `drawcalls_per_frame` | hardware renderer: 3D time per polygon, polygons and draw calls per 3D frame |
| `nodesort_ms`, `nodedraw_ms`, `spritesort_ms`, `spritedraw_ms`, `batchsort_ms`, `batchdraw_ms` | hardware renderer, per 3D frame |
| `ui_ms`, `swap_ms` | per displayed frame: the 2D layer, and presenting |

All times are on the main thread. Under VibeRant, the sorting and drawing of a batch can run on the driver thread,
which the main thread's numbers don't include.

### Counting tics

The game builds each bot's commands as it counts tics by the clock, and a frame that finds several tics due builds all
of them from the one state, before any has run, so how the bots drive would follow how late the frames are (a loaded
machine gave a different checksum on most runs). A bot race counts one tic per frame instead: exactly that when
uncapped (`timedemo`), and at most that in `realtime`, where a frame that is late loses the tics it missed, as the game
does when it lags a lot. A race then plays the same on any machine, loaded or not, in either mode (the same
bot race gave the same checksum in `timedemo` and in `realtime`), and `realtime` is slower than 35 tics per second
only when the machine can't keep up. Replays are not changed: they are played the way the game plays them.

### The checksum

The checksum is FNV-1a over the tic, the synced random number generators' seeds, and each player's slot, position,
angle, rings, and place at the end of the step. Two runs of one step that played the same way have the same checksum:
run a bot race twice on one build, and the checksums must match, or something other than the game's own state
(an input, the clock, a different save) got into the race. Two builds that must play the same (an optimization of
the renderer, or of logic that is proven to give the same result) must have the same checksum on each step, and a
different one means they played differently, so their times are of different work. It isn't a proof of the same
behavior, only a check that nothing visible to it moved.

## Comparing

`uwp/tools/bench-compare.py base.csv test.csv` prints each step's base and test values and the change in percent for
the wall time, frames per second, logic time, the bots' share of it, time per check, 3D time, time per polygon, sprite
drawing, and batch sorting and drawing, and whether the checksums are `SAME` or `DIFFER!`. Steps match by name, kind,
mode, and models, and the last row of each counts. With `--profiles base-profile.txt base.map test-profile.txt
test.map` it also lists, for the game logic, the 3D view (models on, models off), 2D, and the driver thread, the
functions whose time changed most.

Numbers compare when the steps, the renderer, the resolution, the settings, and the save data are the same, and the
machine is otherwise idle. Run a step more than once: a row of one run is not a measurement of the spread.
