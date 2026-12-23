# Native regression tests

The native suite checks production engine code on Linux, macOS, or WSL without
game assets, an Xbox, SDL, Direct3D, or vcpkg. To run it, use the commands below
with Python 3.9+, Git, CMake 3.24+, and Clang (`clang`, `clang++`, and
the AddressSanitizer and UndefinedBehaviorSanitizer runtimes). Ubuntu's Clang and
Apple's Command Line Tools work. The first configuration needs network access to fetch pinned glslang and
SPIRV-Cross sources. This harness does not support native MSVC/clang-cl. The
Windows `warp` job compiles the VibeRant driver with its Direct3D 12 backend and
shaders. The Build workflow (`.github/workflows/build.yml`, `uwp/build.ps1`)
builds and packages the UWP app.

## Running

From the repository root:

```sh
cmake -S tests -B build/regression \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/regression --parallel 4
ctest --test-dir build/regression --output-on-failure --output-junit results.xml
```

Set `RR_SOURCE_DIR` to extract and test production code from another checkout.
By default, the tests use this checkout. `cmake --build` regenerates harnesses when tested engine files or
templates change. Variants built with `_UWP` also define `HAVE_VIBERANT`, as UWP
builds have the VibeRant driver by default; engine code under `HAVE_VIBERANT`
does not assume `_UWP` (see "VibeRant without `_UWP`" under Coverage). The standalone test project does not configure the
engine's normal CMake project or change its source files.

The hardware driver is selected at run time by `HWR_VibeRant()`
(`src/hardware/hw_driver.h`): the constant 1 with `_UWP`, the constant 0 without
`HAVE_VIBERANT`, and the setting `hwr_viberant` with `HAVE_VIBERANT` but not `_UWP`, a build
that has both drivers. The `_uwp` and `_desktop` variants therefore run the
VibeRant and OpenGL behavior, respectively. A variant named `_both` is
built with `HAVE_VIBERANT` only, links the engine's own `hw_driver.c` (through
`tests/hw-driver.cpp`) and sets `hwr_viberant` to true and then false in one
executable, expecting the `_uwp` results and then the `_desktop` ones.

The native tests have no desktop variant of VibeRant D3D: engine CMake
enables it by default with `SRB2_CONFIG_UWP`, which defines `_UWP`, and in Windows
desktop builds made with MSVC or clang-cl (the `windows` job's, which builds the desktop
presenter). The shader compilation commands define no `_UWP` or Direct3D macro,
since the HLSL reads none; its one conditional, `RR_VULKAN`, is defined only by the
commands that compile it to SPIR-V for the Vulkan and Metal backends (it leaves out the
root signature attribute). The Windows WARP harness compiles the driver's C++ with
`_UWP`, except that its second executable, which runs the desktop presenter, is
compiled without it (below).

The WARP harness runs the same scenes with `gr_driverthread` off and on.
A held present keeps the worker busy while the caller overwrites vertices,
indices, surfaces, a transform, and a sky loop. Readback checks the original
pixels. A second scene sends more than the test ring's 16 KiB capacity before
readback and checks wrap and sync counts. A sequence of 16 frames checks that
every frame presents and that at most one present is outstanding. A third holds the
worker while texture uploads and an update are queued, overwrites the pixels the caller
gave, and checks that the draws afterward show the original ones (so nothing waited
for the worker, which would hang the held present), that the names are given at once
and not given twice, that `TF_TRANSPARENT` is set for a chromakeyed hole and for
nothing else, and that a delete, a flush, and a second upload after queued ones find
every texture.

A desktop variant (built without `_UWP`) exists only where the extracted code
differs under `_UWP`: it is the one check that the UWP changes stay off desktop
builds. Those are `online_desktop_hw`, `menu_desktop`, `intro_desktop`, `transparency_desktop`, `front_bbox_desktop`, `semibright_light_desktop`, `skybox_visibility_desktop`, and `software_switch_desktop`.
Driver selection at run time also has `_both` variants: `transparency_both`, `front_bbox_both`,
`semibright_light_both`, `sky_claim_both`, and `horizon_cache_both`.
Where the preprocessed code is identical, one executable tests every runtime
setting (for example, both renderers).

Sanitizers are enabled by default and any reported undefined behavior fails the
test. Use `-DRR_SANITIZERS=OFF` only for a toolchain without sanitizer support.
Assertions remain enabled in every build configuration, including Release.
For one group, use a filter such as `ctest --test-dir build/regression -R '^online_' -V`.

## Coverage

Use the CTest filter under Running to select the cases below by name.

- **Background music.** `background_music_fade` checks stereo passthrough,
  a silent start, the exact fade lengths at 44.1 kHz, quarter volume, changes
  of direction, zero rates and durations, and unknown levels. An abrupt mute
  must fail the per-sample smoothness check. The production mixer keeps sound
  effects at full volume and advances the music source while muted. Changing
  the music volume still scales the result independently. The session tests
  cover renewed playback, immediate restoration on pause, system volume
  overrides, and expiry after a stalled query. Xbox testing must
  cover GameMedia notifications, startup with music playing, and shutdown.

- **Zone tag ranges.** `zone_tags`, `zone_tags_paranoia`, and
  `zone_tags_zdebug` use the engine's allocation, iteration, freeing, and
  heap checks. They count automatic checks, exercise inclusive and reversed
  ranges, and verify that owners clear only for freed blocks. The tests
  count calls to stub level pools, validate the heap after each operation,
  and break an owner pointer to prove explicit checks detect it.

- **Archive loading.** `archive_load` runs the production loader through
  file registration, with game-data, console, and zone hooks, and compares
  names, hashes, offsets, sizes, compression, importance, and alerts with
  the frozen readers from f94c66a195. It counts directory and local-header
  reads, checks the single name allocation, and exercises shutdown, shader
  lookup, early music checks before zone initialization, duplicate files,
  and mismatched digests. Cases include blacklisted folders, WADNAME,
  ZWAD, unsupported compression, corrupt entries, holes, and oversized
  contents. Altered offsets and hashes must fail the comparison.
  Both `archive_load` and `archive_load_uwp` reload a persisted layout
  flag, require zero warm local-header seeks, and read each stored lump
  twice. They check the exact first and subsequent data offsets, including
  local extras, and require a new scan after size or timestamp changes.
  Holding metadata fixed while corrupting signatures and offsets tests
  the remaining warm checks. The UWP variant stubs the background queue
  and header cache, and checks main-file deferral and CRC retention.

- **Server add-on verification.** `netfil_index` compares the indexed search
  with frozen `findfile` and `filesearch` on three roots. It checks order,
  exclusions, links, duplicate roots, path limits, status, and the exact
  sequence of hashes after filtering wrong sizes. Controls disable the size
  check, remove a basename, and reverse duplicates. A simulated clock runs
  the production check across tics and in a single batch, including loaded
  files, download fallback, the WAD limit, and modified games. New file lists
  invalidate the snapshot while continuation pages retain it.

- **Directory search.** `filesearch` compares statuses, returned names,
  and the exact candidate sequence with the original search. It covers
  priority and excluded folders, case, depth limits, duplicate names,
  file and directory symlinks, broken links, and forced unknown types.
  It counts metadata probes and checks that changing depth, skipping digest
  verification, or dropping the directory from the result is detected.
  Depth one is the smallest defined input. The original indexes its
  directory stack at depth minus one before it starts reading entries.

- **File digest cache.** `md5_cache` counts calls to the production hash
  routine on hits, misses, size-only and time-only changes, interrupted
  reads, and a change during hashing. It reloads an isolated cache, checks
  oldest-entry eviction, tests failed writes, and rejects malformed headers,
  corrupt digests, a checksum-valid version 1 file, and truncation. Controls plant a stale digest and forge
  matching size metadata to show the comparison catches both.

- **MD5 stream reads.** `md5_stream` compares the digest, stream position,
  and error result with the frozen 4 KiB loop on seeded random data, padding
  and buffer boundaries, nonzero offsets, short reads, and read errors.
  It forces allocation failure and checks that skipping a byte or ignoring
  a read error fails the comparison.

- **Debug HUD screen selection.** `debug_hud_screen` runs the production
  `ST_drawDebugInfo` prefix up to the tic-rate check. It checks that the initial
  value of zero, negative settings, and invalid screen or player indices leave
  `stplyr` intact. Valid settings check split-screen clamping, player
  selection, and the early return for a player without a map object.

- **Director debugger screen selection.** `director_debugger` runs the production
  `K_DrawDirectorDebugger` and checks which view supplies the displayed
  distance. It covers all four one-based settings, clamping to the last active
  split screen, invalid startup settings and screen indices, and the disabled
  debugger.

- **Lua enum names.** `lua_enums` compares `lib_getenum` with the frozen
  function from `f94c66a19`. It checks both lookup modes, each built-in
  name, aliases, truncation, case changes, random strings, and fresh,
  duplicate, hidden, and reused slots. Lua stand-ins record integers,
  registry accesses, action addresses, errors, and global reads. A padded
  HUD fixture lets both versions finish a miss under ASan. The engine has
  21 names but compares up to 30 pointers. Short player sprite inputs also
  have readable padding for the original fourth-byte test. Five controls
  remove a hash chain and one makes a later duplicate win.

- **Lua integer constants.** `lua_constants` compares the production index and
  terminal enum lookup with the earlier linear scan, using every entry in the
  engine's constant table. It checks case-sensitive keys, embedded NUL bytes,
  seeded random byte strings, and misses in normal and math-library mode.
  Directed cases cover collisions, duplicate names with different values,
  reinitialization, a full index, and a constant past its capacity. The test
  executes the production enum library initializer with Lua API stand-ins to
  check that the index is ready when the metatable is installed and that
  normal misses still reach dynamic globals on every read. Six negative
  controls break duplicate handling, collision handling, full-table fallback,
  slot clearing, dynamic lookup, and initialization.

- **Lua mobj field names.** `mobj_fields` compares the production field index
  with the frozen `Lua_optoption` scan in `fixtures/mobj-fields-baseline.c`.
  Every built-in name, case changes, prefixes, suffixes, embedded NUL bytes,
  custom names, and 60,000 seeded random byte strings must return the same
  original index or `-1`. Real field collisions and long custom keys sharing
  a built-in's bucket exercise probing and full-name comparison. Lua API
  stand-ins compare the string-check call, stack argument, default pointer,
  and error outcome for strings, converted numbers, missing arguments, nil,
  booleans, and tables. The production library initializer must make all
  names available before registering a metatable, including on repeated
  installations. Generation also checks the getter and setter call sites
  and their original defaults. Five negative controls break collision
  comparison, returned indices, defaults, argument selection, and
  initialization. The test covers field-name resolution. The getter and setter
  operations on game objects and custom variables are outside its scope.

- **Waypoint pathfinding.** `pathfind` compares the production A* search with
  the frozen copy in `fixtures/pathfind-baseline.c`. Both use the production
  binary heap, extracted by `generate.py` along with the search. It checks the return
  value, path order, scores, predecessor links, setup capacities, and every
  callback and its arguments. It runs four searches on each of 1,200 seeded
  graphs that alternate between large and small to exercise scratch reuse.
  The graphs include ties, duplicate edges, self-loops, null neighbors, and
  rejected edges. Directed cases cover the one-node path, empty neighbor
  lists, missing costs, and a cheaper route to an already closed node.
  Three generated negative controls verify that the comparison detects an
  error. Skipping the closed flag changes the returned path in the cheaper
  route case. Leaving the lookup table uncleared changes the results of
  shorter searches on the same seeded graph after an exhaustive search.
  Rebasing every predecessor to the start changes the returned path when a
  five-node chain forces the node array to move.

- **Finish distance reuse:** `waypoint_memo` extracts the production code that
  stores waypoint distances to the finish line (`k_waypoint.cpp`) and runs it
  beside a stand-in search that reads the same inputs as the real one (the
  graph, and each waypoint mobj's `x`, `y`, `z`, `extravalue1`, and `lastlook`)
  and counts its calls. 100 seeded random graphs run 60 passes each: arm,
  ask for every source several times in random order, end or abort, and change
  a value only outside an armed pass, as a script could. Every answer must
  equal a fresh search. Directed cases check that a hit runs no search and
  leaves the path as the caller had it; that an `extravalue1`, `lastlook`, or
  `z` change drops the entries (each checked alone); that after an abort every
  call searches and stores nothing, even when a value changes and is restored
  within the pass; that other destinations, sources outside the heap, a NULL
  source, and `DBG_GAMELOGIC` output are plain searches; that failures are
  never stored; that a missing or removed mobj, no finish line, or a finish
  line outside the heap does not arm; and that another level's graph, or a
  cleared memo, reuses nothing. Ten generated negative controls (ignoring
  `lastlook`, `extravalue1`, or `z`; keeping entries after a change; storing
  failures; reading while unarmed; storing while unarmed; ignoring the graph's identity or the debug
  flag; and a reset that keeps entries) must each be caught. The test cannot
  cover what no value can show, which is the audit in the commit message that
  nothing reachable from the pass writes those fields. A build with
  `-DK_FINISH_DISTANCE_VERIFY` also runs the real search on every hit and
  checks the guarded values when the pass ends.

- **Waypoint distance bound:** `waypoint_best` compiles the production
  `K_GetBestWaypointForMobj`, `K_GetWaypointIsEnabled`, and `FixedHypot` (with the
  engine's own sine and arctangent tables) and compares the function with a frozen copy
  of the earlier one (`fixtures/waypoint-best-baseline.inc`). The sight check and the
  finish line comparison it calls are deterministic stand-ins that record every call.
  40,000 random levels of up to 40 waypoints (coordinates near the player, across the
  whole 32-bit range, on a grid, with the player and many waypoints at one place, and with
  waypoints at the same position as another) have enabled, removed, and disabled waypoint
  mobjs, radii that are zero, negative (whole and fractional), default, near the distances
  the positions give, or extreme, shortcuts, links to the hint, a hint outside the heap or
  none, and a finish line or none. The old and new functions must return the same waypoint
  and make the same calls with the same arguments in the same order, and the new one must
  measure fewer than three quarters as many distances in total. A first part checks, for
  the engine's real tables, that the divisor `FixedHypot` uses is between 46,340 and
  65,536 for every one of the 2,049 table indexes, and that `FixedHypot` is never below its
  larger argument for sampled pairs over the range the bound uses (every pair up to 65,535
  was checked once outside the test: 2,147,516,416 of them, none below). Six generated
  negative controls (a radius test one step too strict, a closest-distance test one step too
  strict, only the first branch considered, only the second, a bound that sums the two
  distances, and a radius rounded down instead of toward zero) must each be caught.

- **Hypot multiplier:** `hypot_multiplier` compiles the production `FixedHypot` (with the macros and the generated table
  `t_hypotmul.c` it includes) next to a frozen copy that divides twice (`fixtures/fixed-hypot-baseline.c`), with the
  engine's own `FixedDiv`, `FixedDiv2`, and sine and arctangent tables. It first recomputes all 2,049 entries from those
  tables (`ceil(2^79 / d)`, with divisors between 46,340 and 65,536, and the limit of the multiplication path equal to the
  smallest divisor times 16,384), checks for each that the remainder term is below one for every dividend below 2^47, and
  runs the multiplier's division against real division for 165 million dividends (boundaries of every divisor, and
  `q * d` and `q * d + d - 1` for the first 40,000 quotients, for every index). Then it compares both functions on
  every pair of arguments up to 2,200, on boundary values of `x` for each of the 2,049 slope indexes with the `y`
  that selects that index (and its neighbors, swapped, and negated), and on 6 million random pairs at all scales, around
  the limit, and with both signs: about 39 million pairs, none different. Pairs with an argument of exactly
  `INT32_MIN`, where upstream indexes `tantoangle[]` outside the table, are left out. For them `generate.py` checks the
  text instead: `FixedHypot` must hand them to `FixedHypotUpstream` before its first `abs` (after an `abs` of
  `INT32_MIN`, which is undefined, a compiler may assume they can't occur and drop the test), and `FixedHypotUpstream`
  must be the frozen copy's code, comments and whitespace aside. Six controls (the test removed, commented out, moved
  after the `abs`, or testing only `x`, and the copy with a changed constant or without its swap) must each be rejected.
  Eight generated negative controls (the shift one less or one more, the multiplier rounded down, the limit raised to
  `INT32_MAX` or by one step, an index one bit coarser, the neighboring entry, and a dividend cut to 32 bits) must each
  be caught.
  `python3 tools/hypotmul.py > src/t_hypotmul.c` regenerates the table.

- **Angle to fixed point:** `angle_fixed` compiles the production `AngleFixed` and its 32-entry table (the section of
  `tables.c` that starts at `// [ZE]: AngleFixed's table.`) next to a frozen copy of upstream's loop that halves a weight
  for every bit (`fixtures/angle-fixed-baseline.c`). It first checks the constants the argument uses (the loop starts at
  bit 31 with 45 << 18, angles and fixed-point values are 32 bits, and the largest result, 524,287 * 45 + 41, fits).
  Then it compares both functions on edge cases, every bit alone and in pairs, every run of bits from either end, all 32
  patterns of bits 12 to 8 (the table's index) over several high parts and low bytes, every one of the 2^24 values of the
  bits above the low byte with the low byte clear and with it set (the result doesn't depend on the low byte), and 3
  million random angles: about 36.6 million, none different. The low byte and the rest of the argument cover the whole
  range by construction (the result is a function of `af >> 8`, and bit k's weight is fixed), and a one-off run of the
  two functions over all 2^32 angles on four threads also found no difference. Ten generated negative controls (the
  table's bit-12 entries rounded up, its last entry, and an entry in its first row, the high shift one less or one more,
  the high weight 46, the index shifted one bit either way, its mask cut to four bits, and the low byte's top bit
  added) must each be caught.

- **Fixed point to angle:** `fixed_angle` compiles the production `AngleAdj`, `FixedAngleC`, 45-entry table, and
  `FixedAngle` (the section of `tables.c` that starts at `static FUNCMATH angle_t AngleAdj(`) next to frozen copies of
  upstream's (`fixtures/fixed-angle-baseline.c`): `FixedAngle` as the loop that subtracts a halved weight from `|fa|` as
  often as it fits, and `AngleAdj` as it computed a division, remainder, and distance on every call. It first checks the
  constants the argument uses (the loop starts at 180 degrees and bit 31, 360 degrees is 45 << 19, and the remainder 44
  spends the weight 22 twice). Then it compares `FixedAngle` with the copy, and `FixedAngleC` with 15 factors (including
  large terminating factors where `wf * 2` overflows signed 32-bit in `AngleAdj`),
  on `INT32_MIN`, `INT32_MAX`, and their neighbors, every multiple of 360 degrees and every argument within 100 of one
  (the sum of weights wraps to 0 there, and just below, and `AngleAdj` finishes them), all 200,001 values from -100,000
  to 100,000, all 45 remainders over every quotient to 20,000 and over the quotients next to each power of two and the
  largest one, 2 million random quotients and remainders, a stride of 997 through all 2^32 values, and 6 million random
  values with a random number of low bits cleared: about 20 million arguments, none different. A one-off run of the two
  `FixedAngle` functions over every one of the 2^32 arguments on eight threads (GCC at `-O2` and Clang at `-O2 -fwrapv`)
  also found no difference. Nineteen generated negative controls (six entries of the table, the low and high shifts one
  off each way, the divisor 44, `INT32_MIN` not returning 0, a negative argument not inverted, the absolute value dropped,
  `AngleAdj` skipped, its weight halved, its divisor or remainder wrong, and its final inversion dropped) must each be
  caught. The test builds with `-fwrapv`: for the arguments just below a multiple of 360 degrees, upstream's `AngleAdj`
  multiplies a distance by `FRACUNIT` past 32 bits (unchanged here), which the UWP Xbox build wraps with `-fwrapv`.
- **Line openings:** `line_opening` compiles the production `P_LineOpening` (with the helpers that read its heights through
  a lazily found point, the section of `p_maputl.c` that starts at `// [ZE]: P_LineOpening's closest point on the line`),
  `P_FoFOpening`, and `P_MidtextureIsSolid` from `p_maputl.c` and the slope getters from `p_slopes.c`, next to a frozen copy
  of upstream's `P_LineOpening` that finds the closest point on the line for every two-sided line
  (`fixtures/line-opening-baseline.c`). The level-dependent callees (`P_MobjFloorZ` and `P_MobjCeilingZ`, with the
  object's radius changing their answer, `P_ClosestPointOnLine`, the midtexture bounds, the water-run check, and the
  tripwire check) are the harness's stand-ins, the same for every version. Every stand-in call is logged, and every
  `P_ClosestPointOnLine` call is counted with its arguments. Each scene (sectors with and without slopes, shared slopes and
  equal heights for the tie-breaker that sets the radius to 1, up to four FOFs with flat and sloped tops and bottoms in all
  the flag kinds, solid and tripwire midtextures, polyobject lines with every combination of `POF_TESTHEIGHT`,
  `POF_CLIPPLANES`, and `POF_SOLID`, one-sided lines, polyobject lines with no object, and all three `fofType`s) is run
  through both versions, and the production version must return every `opening_t` field the frozen copy returns, make the
  same stand-in calls in the same order (including the bounds asked for at the midtexture's point), leave the object
  as it was, and call `P_ClosestPointOnLine` at most once, with the same arguments the frozen copy used, and exactly
  once when a sector edge slopes, the midtexture is solid, or a vertex delta wraps to `INT32_MIN` (preserving upstream's `FixedHypot` fault point) and never for a one-sided line, a non-`INT32_MIN` polyobject line, a line with no
  object, or a flat line with flat FOFs. About 560,000 scenes: none different, with the scenes counted by kind (flat, flat
  with FOFs, sector slopes, midtexture, both, FOF slopes read and not read, polyobject, one-sided, no object, and `INT32_MIN` delta) checked to
  be large enough. Eight extra scenes wrap both axes, reverse the endpoints, and cover the one-sided
  return. For a two-sided line with either delta at `INT32_MIN`, the closest-point stand-in must run before any
  other logged call. Nineteen generated negative controls (each of the four sector and FOF slope readers and the
  midtexture not finding the point, each of the four flat heights read from the wrong field, a point found for a flat
  ceiling or a flat FOF top, the point not remembered, the point found at swapped coordinates, the point found for every
  two-sided line as upstream did, a delayed call on a sloped line, either half of the `INT32_MIN` vertex-delta guard
  dropped, and the back sector's ceiling or floor read from the front) must each be caught.
- **Draw distance bounds:** `thing_dist_bounds` compiles the production `R_ThingWithinDist` (extracted from
  `r_things.cpp`) next to a frozen copy of upstream's, which computes the distance with `R_PointToDist` first
  (`fixtures/thing-dist-baseline.c`). `R_PointToDist` and `R_PointToDist2` are the real ones from `r_main.cpp`, and
  `FixedHypot` is the real production function (with `FixedDiv` and the engine's sine and arctangent tables), counted at every
  call. An argument of exactly `INT32_MIN` has no defined result in upstream's `FixedHypot` (it indexes `tantoangle[]`
  outside the table), so the harness gives those calls a pseudo-random result that depends on the arguments alone: both
  versions make the same call there, so what it returns doesn't matter. The test first checks what the bounds rest on:
  that the 2,049 divisors lie between 46,340 and 65,536, that `65,536^2 <= d * (65,536 + index * 32)` for every one, that
  `FixedHypot` at 46,340 << 14 really can return more than `hi + lo` (so the guard is needed), and, for about 4.6 million
  pairs, that `hi <= FixedHypot(dx, dy)` always and `FixedHypot(dx, dy) <= hi + lo` below that point. Then it compares both
  functions on about 18 million cases: thing and view coordinates wrapping around `INT32_MAX` and `INT32_MIN`, every pair
  of boundary offsets (zero, one, `INT32_MIN`, powers of two, the saturation point and its neighbors) with every limit that
  matters (0, negative, `INT32_MIN`, `INT32_MAX`, and around `hi`, `hi + lo`, and the distance itself) and every set of flags,
  every slope index with `hi` near the saturation point and near `d * 16,384`, and random offsets at map scale, over the full
  32 bits, with a chosen slope, around the saturation point, and with an `INT32_MIN` offset. The results must be identical,
  and where the bounds decide (the limit is 0, the thing has `MF_DRAWFROMFARAWAY`, `hi` is above the limit, or `hi` is below
  the saturation point and `hi + lo` within the limit, computed apart from the production text in 64 bits) no distance
  may be computed. Twenty-two generated negative controls (the flag or the zero limit not tested, the wrong flag, the
  early return always taken, an `INT32_MIN` offset not excluded or only one of the two, the lower bound with `>=` or a limit one
  higher or answering true or taken on the smaller offset, the upper bound taken on the larger one as `lo`, the saturation
  guard removed or inclusive or too loose, the sum compared with `<`, without `lo`, or with a quarter of it, the upper
  bound answering false, the final comparison with `<` or always true, and the distance computed first) must each be caught.
  The test builds with `-fwrapv`, like the engine, because `R_PointToDist2` subtracts signed coordinates.

- **Texture animation step:** `texture_anim` compiles the production `P_AnimateTextures` (the texture animation part of
  `P_UpdateSpecials`, which divides once per animation) and `anim_t` from `p_spec.c`, and compares the function with a
  frozen copy of the earlier loop (`fixtures/texture-anim-baseline.c`, two divisions per frame). Leveltime, the animation
  list, and the translation table are the harness's. The whole table must match after every call: for every speed from 1
  to 100 and frame count from 1 to 64, with and without `istexture`, at about 160 times each (the first 40 tics, the
  wraps of the frame number and their neighbors, powers of two, long races, and the last 70 values of the 32-bit range,
  where `leveltime / speed + numpics` wraps at speed 1); frame counts up to 65,536 at speeds up to `UINT32_MAX`; frame
  counts of 0 or below (never defined, but the earlier loop wrote nothing); 400,000 random lists of up to 11 animations
  with overlapping ranges, so the order of writes matters; and every tic of a 20-minute race. Nine generated negative
  controls (the wrap guard removed or one step loose, no starting remainder, no wrap to 0 or one frame early, `istexture`
  ignored, the last frame skipped, the step taken before the write, and leveltime not divided by speed) must each be caught.

- **Target HUD sight checks:** `target_sight` extracts the production sight cache and nametag order from
  `src/k_hud_track_sight.hpp` (between its `BEGIN SIGHT CACHE` and `END SIGHT CACHE` markers) and runs them against
  stubs of the engine's tic, level, sector array, and mobj fields, and a stand-in for `P_CheckSight` that counts its
  calls and answers from a hash of what the cache's argument says the answer depends on (the level stamp, and each
  mobj's identity, position, height, and subsector). A nametag decision must ask its tests in order, racer then
  screen then sight, and never ask for sight when the racer failed the first or the tag landed off the screen. The cache
  must answer a pair again in the same tic without asking (a false answer too), keep four split-screen views' answers
  to themselves, including views at one spot, and ask again after any one of the tic, level time, level start, map,
  game state, sector array, or sector count changes (each tried alone, and changing it back), after any field of
  either mobj's pose changes, and for a missing mobj always. Pairs past the table's capacity must still be answered
  correctly, and six seeds of 4,000 random steps (queries, tics, level changes, and pose changes) must always equal
  the stand-in's answer now. Twenty-nine negative controls (copies of the production text with one piece changed:
  each stamp field not compared or not read, each pose field not compared, a key without the looker or the target,
  a hit that ignores the poses, a table that is not cleared or never filled, a stamp that is not updated, a false
  answer stored as true, and sight asked before the screen, the racer, or without the screen test) must each fail a
  check. `generate.py` also checks, with comments stripped, that `k_hud_track.cpp` calls `P_CheckSight` exactly once, in
  `is_in_sight` with the view player as looker, that `K_drawTargetHUD` decides a nametag with one
  `nametag_shown` call whose arguments are the racer test, the projection (which says whether the tag is on the
  screen), and the sight check, in that order, and that the earlier `is_player_nametag_on_screen` is gone. What the test
  doesn't cover: that `K_drawTargetHUD` and its draws run as before is shown by the pushes it makes (checked as text),
  and the real `P_CheckSight` is a stub.

- **Blockmap line walks:** `block_lines` compares the production walks and the
  three callback rejection prefixes against a frozen pre-table walk. The
  production walks are the per-cell line table (`P_BuildLineCells`), the batch
  that filters eight lines at once, checks candidates at full precision,
  and leaves rejected lines' stamps unset
  (`P_BlockLinesBatchStart` and `P_BlockLinesBatchCell`), and the original walk
  that both fall back to, each run twice, with SSE2 and with the scalar lane
  test. It checks callback order and live query boxes, early stop and abort
  results, final polyobject stamps, and the line stamps, which may differ only
  in a line the walk left unstamped because its box misses the query, across
  1,500 seeded scenes with 320 lines each (some with polyobject lines in the
  cells, so a batch mixes the table with cells walked line by line), 3,000
  more per mode whose coordinates are `INT32_MIN`, `INT32_MAX`, their
  neighbors, small values around zero, or any 32-bit value (so padding lanes
  and unions meet extreme boxes, and half the query boxes are inverted), and
  102 directed cases with one to 17 entries at six coordinate ranges. These
  include padding at the minimum query bottom, an overlap of one fixed-point
  unit, and touching edges in the same bucket. Other directed cases cover
  unions, duplicate entries, a diagonal shared by several cells, a skipped cell,
  more cells than a batch records, an invalid blockmap that must leave the
  table unbuilt, a hook that changes the query or clears the mover after
  earlier cells rejected a line, a hook that starts its own walk (with its own
  box) and returns to the outer one, and a polyobject line that is moved and
  rolled back through the live box accessor. The reference keeps its own boxes
  and stamps. Giving its line a different box reveals a missing overlapping
  callback. Half the scenes clear `g_tm.thing` from a callback, as a script
  hook can: the earlier walk then read through the cleared pointer at the very
  next line, distant or not, and the batch must fault at that same line (an
  exception stands in for the fault). Thirteen copies of the walks or the
  builder with one change each must each fail the comparison. The test counts
  failures for rejecting equal buckets in SSE2 or scalar code, accepting coarse
  matches without checking exact bounds, ignoring the upper four lanes,
  counting a touching edge as an overlap, a skip test that ignores the mover,
  a batch that doesn't notice a changed box or a cleared mover, a batch
  that skips stamps inside a callback's own walk, a resolve that leaves the
  last entry unstamped, a batch that forgets how far it got in its cell, a
  union that drops part of a line, and lanes holding the neighboring entry's
  box. The test supplies its own query box and mover, so `generate.py` also
  fails unless `p_map.c` has exactly the three batches, each passing the box
  its callback tests, unless the only files under `src/` (any `.c`, `.cpp`,
  `.h`, `.hpp`, or `.inl`) that name `linechecks` or its element type
  `linecheck_t`, however they index it, are the ones audited in `p_maputl.c`
  ("Skipping stamps"), and unless `lib_searchBlockmap` raises
  `P_BlockLinesDepth` right before its call of the Lua callback and lowers it
  right after. Generation also feeds the audit made-up files that touch a stamp
  through a nested index, a pointer sum, a local pointer, and a header inline
  function, and the depth check the production text with each of the two
  statements removed or commented out and with the increment after the call,
  and fails if any is let through. The union control substitutes the left edge
  for the right without doing arithmetic on extreme coordinates. The
  `block_lines_paranoia` variant also checks that the accessor calls `I_Error`
  for a synthetic line and a one-past-end pointer.

- **Sector line scan:** `sector_lines_simd` compares `P_SectorSlopeLineHeight`,
  the loop over a sector's lines that `P_MobjFloorZ` and `P_MobjCeilingZ` run to
  find where a slope meets the lines of a special sector (`perfect`), and the
  builder of its per-sector table of line bounds (`P_BuildSectorLineBoxes`),
  against a frozen copy of upstream's loop. The scan runs with SSE2 and with the
  scalar lane test. For every query, in both `lowest` modes, the answer and the
  list of calls the scan makes (`P_BoxOnLineSide` and `HighestOnLine`, with
  their arguments, in order) must match, across sectors of 0, 1, 2, 3, 4, 5, 7,
  8, 9, 15, 16, 17, and 100 lines with queries on, one short of, and one past
  every edge of a line's box (the grid cases give neighbors shared edges),
  700 seeded random levels (a third with polyobject lines), and 500 more
  whose lines and queries sit at `INT32_MIN`, `INT32_MAX`, and their neighbors,
  with radii that wrap and boxes that invert (the test is built with `-fwrapv`,
  as the UWP Xbox build is; MSVC wraps in practice). The same queries also run after a polyobject's lines
  move (a sector that has one must read live bounds), with a sector's list
  replaced by another that holds the same lines in the other order, with a sector that isn't one
  of the level's, and with no table at all; each of those must take the
  per-line path. Each sector's list of line pointers is followed by four extra
  pointers that a scan must never visit. The table's layout is checked
  directly (aligned arrays, the live bounds in list order, padding no box
  overlaps). Nine copies of the scan or the builder each with one piece
  broken must each fail, and the test prints how often: a lane test that
  counts a touching edge as overlap (in SSE2 and in scalar), one that leaves
  out the top side, one that swaps top and bottom, one that swaps left and
  right, an entry used though the sector's list is no longer the one it was
  built from, a builder that keeps a sector with a polyobject line, one that
  stores the lines in reverse, and padding that overlaps everything paired
  with a scan that doesn't mask the tail (the padding and the mask each keep
  the other from mattering, so the control breaks both). The test supplies its
  own `P_BoxOnLineSide` and `HighestOnLine`, so `generate.py` also fails unless
  `P_MobjFloorZ` and `P_MobjCeilingZ` each hand their loop to the helper with
  their own arguments and have no loop of their own.

- **Blockmap thing checks.** `thing_check_order` runs the collision guards from
  `PIT_CheckThing` through the point just before the paper-collision test.
  It compares skips and the radius sum on fall-through with frozen upstream
  guards when both coordinate differences, their absolute values, and the
  radius sum fit in signed 32-bit values. The 100,000 seeded random scenarios vary
  self-collision, spectators, hitlag, collision flags, respawn through a punt
  reference, positions, and radii. The test compares the extracted early
  distance check and its frozen predecessor with a 64-bit model on every
  random scenario and on 197 directed cases, including cases around the
  arithmetic limits.
  The model requires the early check to defer to the original guards on every
  out-of-range input. The full guard comparison also runs on seven directed cases.
  A call count confirms that a distant thing bypasses the hitlag and respawn
  helpers. Generated negative controls detect a missed skip at a touching edge
  on either axis, choosing the smaller magnitude, accepting an out-of-range
  magnitude or an underflowing radius sum, and falling through while respawning.

- **Blockmap thing walk.** `thing_walk` compares the position check's own walk over a cell's things
  (`P_BlockThingsIteratorCheck`) with a frozen copy of upstream's `P_BlockThingsIterator` calling
  `PIT_CheckThing`. The stand-in callback begins with `PIT_CheckThing`'s opening tests, extracted from
  `p_map.c`, and then records the references of every object at the call and does something a game callback or a script
  hook can do: stop, abort, remove the next or the current thing, unlink the next thing, clear, remove, or
  switch `g_tm.thing`, move the query point, or take a reference. Each of 40,000 seeded scenarios visits up to
  eight cells, including ones outside the map, with removed things, the moving object in the chain, and a NULL
  or removed `g_tm.thing`. The walks must give the same results, the same sequence of calls past the opening tests,
  the same references at each, and the same final references, chains, and query. The
  `g_tm.thing` read throws when NULL, as it faults in the game. Generated negative controls detect a skip without
  the `g_tm.thing` test, one without the test of a removed next thing, and a walk that keeps its reference on an
  exit from the skipped path or at the end of the chain. Four more controls omit the post-callback mover validity
  refresh, assume the cell head is alive, drop `MF_SPRING` from the collidable-flags mask, or ignore `MF_NOCLIPTHING`
  in the skip test (eight controls in all). Nine directed scenarios cover removed heads, nearby non-collidable and
  `MF_NOCLIPTHING` things, nearby `MF_SPRING` things, callbacks that clear, remove, or replace the mover, and invalid
  movers on entry. The removed-head and non-collidable/`MF_NOCLIPTHING` cases also require that the opening-test call
  is skipped: calling it would have the same observable outcome, so those controls need an entry-count check. (A
  removed, non-NULL `g_tm.thing` can't have a behavior-only control: the first call stops, so skipping before it is not
  observable.) `generate.py` also fails unless the extracted opening up to the respawning check has exactly one stop,
  six continues, and the collidable-flags guard.

- **Conveyors.** `scroll_carry` compares the production `T_Scroll` (extracted from `p_spec.c`) with a frozen copy of
  upstream's, `fixtures/scroll-baseline.c`, on 60,000 seeded scenes and 16 hand-made ones. A scene has up to six
  sectors with lines (0 to 4 each, with specials around the FOF range's limits, so the last-line `is3dblock` test is
  exercised, including a sector with no lines), FOFs (missing, not existing, or listed after another with the same
  master), things that are clipless, floating, both, pushed already, or ordinary, tag lists that name empty,
  populated, and control sectors, and one to three scrollers of every type, with and without a control sector, a
  velocity, and exclusivity. The stand-in `P_DoScrollMove` pushes as upstream's does and, per thing, can also move
  one of its list entries to another sector's list or change another thing's flags (more than upstream's does, since
  upstream's only changes momentum and `eflags`), so what the walk reads after a push is still exercised. The Z functions are stand-ins that read only the thing and the sector (what
  the audit in the commit shows of the real ones). Every push (thing, arguments, order), thing flag and momentum,
  list order, offset, and scroller state must match. A counter on the sector's FOF list shows the production code
  reading it fewer times, and a counter on the Z functions shows it never asking about a clipless or floating
  thing. Generated negative controls each fail on both scroller types: a skip that also drops solid things, an
  empty-list skip that also leaves one-thing sectors, one that tests the control sector's list, a last-line test
  that stays true once a FOF line was seen, and a skip of clipless things that stops the walk. `generate.py` also
  fails unless the skips appear four and two times, as the controls expect.

- **Metal presenter, a window out of sight:** `metal_present_seen` runs the production
  decision of VibeRant Metal's presenter (`metal/mtl_present_seen.h`, plain C++; the
  presenter itself only builds on macOS) against a model of a `CAMetalLayer` with three
  drawables and a display that, per refresh, takes a drawable from a window it serves
  (to show it, or to let it go) and none from one it doesn't, with Metal's reports
  coming at once (a Mac's own GPU) or a second late (a runner's virtual display), all
  of them or one in four. A window in sight gets every frame. A window the system
  wrongly calls out of sight is shown a frame per refresh, with no gap longer than
  two, with any of these kinds of report.
  A window that really is out of sight gets two probes at most and never makes the
  game wait, where reports are prompt; where they are late, the game waits a second
  ten times in the first ten minutes and once per five minutes after. A window whose
  drawables the system takes without showing them (a locked screen) gets frames at
  that pace, and nothing waits. A window the system hands drawables back to slowly
  makes the game wait six times in the first minute and four in the ten after. No probe goes out while two drawables are unaccounted for unless reports are late,
  the pause after a slow probe doubles from one second to five minutes and ends after
  thirty quick ones or when the window is in sight, a minimized or hidden window gets
  nothing, `-mtlunseen` presents regardless, and a layer in sight without a drawable
  is left alone for a quarter of a second doubling to four. The model's own negative
  controls pass (no probes: the picture freezes under a wrong report; going by the
  count with late reports, all or a quarter of them: gaps of most of a second), and
  defects put into the header one at a time (not kept) each failed an assertion. What a real layer and
  display do is not covered here: `capture.py`'s `blind` scenes are for that ("Metal
  frames" and "On a Mac", below).

- **Metal presenter, what a drawable holds:** `metal_present_check` runs the production
  comparison behind `-mtlcheck` (`metal/mtl_present_check.h`, plain C++) on drawables
  made from a frame using the driver's placement: at the frame's own
  size, a level's rounding apart, centered in a larger drawable, a 320x200 frame as
  Fit and as Integer on a 1024x768 screen, and a 1280x720 frame made smaller and
  larger. Each must match. The following must fail: a black drawable, red and blue
  swapped, upside down, another frame, moved by four pixels, scaled where it was meant
  at its own size, filtered half a pixel off, ten levels too bright, a pixel outside
  the rectangle that isn't black, and a rectangle that isn't in the drawable. Five
  defects put into the header one at a time (not kept) each failed an assertion.
  `metal_capture_judging` (`tests/metal-frames/test_capture.py`) checks how
  `capture.py` judges the run log ("Metal frames", below).

- **Texture atlas:** `viberant_texture_atlas` tests the production shelf allocator
  with rounded dimensions, full pages, fence-deferred frees, coalescing, and
  empty-page reset. GPU sampling and Xbox resource creation timing require
  renderer captures and device testing; see [atlas notes](../docs/viberant-texture-atlas.md).

- **Driver queue offsets.** `viberant_queue_offset` compares the real
  queue offset and record address with the old remainder for the normal
  ring, every permitted test capacity, and random 64-bit positions.
  It runs the production enqueue template with synchronous wait and
  publication stubs to check padding, payloads, wrap counts, and exact
  fits. It rejects a smaller normal ring and a mask for irregular sizes.
  This test covers address calculations and record layout only.
- **Texture uploads on the driver thread:** `viberant_texture_upload` tests what the
  main thread works out when it queues an upload (`texture_upload.h`, a header with no
  dependencies). The bytes it copies equal what the driver's conversion reads, for each
  format it converts, and a format it doesn't convert is refused. Its chromakey scan sets
  `TF_TRANSPARENT` exactly where a frozen copy of the conversion loop in
  `UpdateTextureInternal` does, on 4,000 seeded textures of every format with holes and
  without (an alpha byte equal to the chromakey is not a hole, a texture that isn't
  chromakeyed has none). The name counter is checked in order, at the end of its range
  (`Reserve` stops before the last name and never gives a name again after `Generate`
  wraps), and from four threads reserving while another generates, where no name comes
  twice. Negative controls show the comparisons can fail: a scan that reads AP_88's alpha
  byte as an index, one that skips the last pixel, one that finds nothing, and a counter
  that reads and then writes.

- **Plane polygon loops:** `plane_polygon_loops` runs the production plane polygon
  construction and seg adjustment on a four-subsector map whose partitions cross a
  quarter of a unit apart. It checks that each polygon has exactly its GL seg loop's
  corners, that the T-join pass leaves loop polygons alone, that dented and unclosed
  loops fall back to the BSP cut while a rounding-sized dent is accepted, that a loop
  starting with GL segs is complete, and that a leaf the BSP walk skips still gets its
  loop. It also moves polyobjects as the game leaves them, to a spawn spot far from
  their anchor, never moved, and two sharing a vertex with different anchors, and
  checks that every polygon (and the polygon points of every seg) is made of the map's
  own corners, where the node builder saw the polyobjects, and that the live vertices
  end bit for bit where they were, a shared one included. Prevents seams of void
  between a floor's subsectors where BSP partitions cross within the merge tolerance,
  found on Test Run's bowl, and Balloon Park's funnel hidden by the floor of the
  sliding blocks' control sector, which reached from the map's polyobject to where the
  blocks had moved.

- **Startup intro input:** `intro_uwp` and `intro_desktop` execute the production
  intro ticker/responder at immediate and 17/18-tic boundaries, preserving the
  disclaimer visibility and progression guards, natural durations, key mapping
  and event latch behavior. `startup_gamepads` executes the initial SDL
  controller-added event drain and open handler against mocks, checking failed
  opens, instance IDs, preserved buttons, and no duplicate opens. The pre-fix
  ticker fails the UWP immediate associates-card skip case. See
  [timing analysis and device limitations](../docs/uwp-intro-skip.md).

- **Floor sprites under the floor:** `splat_clear` executes the production
  `HWR_FloorOverFloorSprite` and `HWR_ClearFloorUnderSprite` (cut from
  `hw_main.c`) and their calls in `HWR_DrawSprite` after
  `HWR_SpriteVertices`, with the level's `P_FloorzAtPos`, `P_CeilingzAtPos`, and
  `P_BaseStepUp` stubbed. For a level and a sloped sprite (a camera that isn't over
  its center), a floor exactly the clearance under the sprite, far under it, or a
  hair above the clearance must leave the corners bit for bit as they were. A
  rise at any one of the 25 sample points (interior, edge, or corner) must move
  all four corners toward the camera along their lines of sight by one common
  share, onto a plane parallel to the sprite's and raised by 1.25 times the
  clearance it needed, with the picture unmoved. The largest rise wins; one
  of more than a step is another floor and is ignored, even beside a smaller
  one that counts, while one of exactly a step counts. A camera under the plane,
  in it, or above it by less than the clearance leaves the quad alone, a camera
  barely above it clamps the share to a quarter, and an edge-on sprite is left
  alone. A flipped sprite on a ceiling asks `P_CeilingzAtPos` (and an upright one
  only `P_FloorzAtPos`), and moves toward a camera below it. The points asked
  must be the grid over the quad, including its four corners and its center,
  with the object's `z` and height. The call must happen after
  `HWR_SpriteVertices` and only for a floor sprite. Prevents a sneaker panel on
  Robotnik Coaster's track from being hidden by the floor under it in the
  hardware renderers.

- **Upside-down walls:** `upright_wall` executes the production cut of a
  one-sided wall to the part whose top is above its bottom, and the call that
  uses it. For VibeRant, a wall of a sector whose ceiling is below its floor
  (Ice Paradise's sky barrier) or with no height must not be drawn, and a wall
  whose top and bottom cross along a slope must become the triangle up to the
  crossing, with positions and texture coordinates taken from each edge. Legacy
  GL must draw every wall as it is, and both must leave the wall untouched for
  the sky walls that follow.

- **Quit signals:** `quit_signal` executes the production handler of SIGINT and
  SIGTERM. The first signal must set only `I_QuitSignaled` for the event loop and leave
  the program and handler in place. The second must exit immediately without
  running exit handlers. The old handler ran the whole shutdown from inside the signal, which
  could hang or crash when the signal had interrupted an allocation or a
  graphics driver call.

- **Input queue overflow:** `event_queue` executes the production `D_PostEvent` and
  gamepad device bookkeeping. A pad's added event followed by 0 to 1000 axis
  events with nothing reading the queue (stick movement during the loading
  screen) must still register the pad once, and the newest 127 events must
  survive in order. The pre-fix queue wrapped at 128 events and lost the added
  event, so the pad's input was ignored. It checks removal and a second pad across an overflow, and bookkeeping
  that posts its own event.

- **Xbox Fullscreen row:** `video_fullscreen` and `video_fullscreen_uwp` execute
  the production SDL device-family query, menu definition, removal helper, and
  refresh function through the opening hook in `M_InitOptions`. Only Xbox in the UWP variant removes Fullscreen; desktop,
  mobile, and unknown UWP families retain it. Check all other rows stay in order,
  the spacer directly precedes Screen Scaling after removal, repeated refreshes
  do nothing, and the helper handles empty, absent, first, and last items.
  SDL's device-family result is mocked; real device detection and menu drawing
  require the UWP app on a device.

- **Renderer setting at startup:** `renderer_setting`, `renderer_setting_uwp`,
  `renderer_setting_both` (a desktop build with only the Direct3D 12 backend),
  `renderer_setting_vulkan` (Vulkan only, as on Linux),
  `renderer_setting_metal` (Metal only, as on macOS), and
  `renderer_setting_all` (both backends, as on Windows) execute production
  setting callbacks and the SDL command-line selection block with real renderer
  mappings and driver lifetime bookkeeping. Fresh child processes check every
  setting the build lists, `-software`, `-opengl`, `-d3d12`, `-vulkan`, and `-metal` where
  available, and `-renderer` with every listed name, and that the selected driver and backend start.
  The Metal-only case also checks the exact list of settings and the default the
  production `cvars.cpp` gives the variable, and every variant checks that the
  name of a renderer the build doesn't list selects nothing.
  Config-only cases execute the callback and model applying its queued setting
  without creating SDL contexts or initializing a GPU driver.
  Check stale startup queues, repeated changes before a frame, command-line
  priority, and load failure. Desktop cases start each hardware renderer
  separately, switch through Software, then select each other one (the other
  driver, or VibeRant's other backend): no switch is queued, the saved setting
  survives, and the exact restart notice is printed. A failed
  start cannot unlock the driver choice. These native tests do not verify real
  Windows driver initialization, menu drawing/popups, or presentation.

- **Renderer description:** `renderer_description_both`, `renderer_description_vulkan`,
  `renderer_description_metal`, and `renderer_description_all` (the same four kinds of
  desktop build) execute the production `M_RefreshAdvancedVideoOptions` with the
  production `vaopt_e` for every renderer setting the build has, while Software, Legacy
  GL, or a VibeRant renderer runs. The lines above the Renderer row must describe the
  renderer the setting names, and with Software, which names no hardware renderer, the VibeRant renderer
  the build lists first: never VibeRant D3D in a build without it, which is what a Linux
  or macOS build said. The options heading must name the renderer that runs. Menu drawing
  is not covered.

- **VibeRant rolled sprites:** `sprite_brightmap` also executes the geometry-only
  helper and the extracted HLSL integer `RollSource` function. For all angles
  1–71, both horizontal flips, asymmetric patches with holes, transparent
  patches, and default/frame/default-slot pivots, compare canvas crop, dimensions,
  offsets, and pixels against production CPU rotation (itself checked against the
  vanilla fixture), and verify that `RotatedPatch_Geometry` produces identical
  results with null column pointers (reading no pixel data). Check cache hits and zone owner clearing, and pixel-unit UVs
  and padded base-texture texel scales. No rotated bitmap is needed by this path.
  The geometry array costs 9 KiB per used sprite viewing-angle slot and uses
  `PU_ROLL_GEOMETRY` (a level tag) with a zone owner pointer. Both level
  teardown and rotated-patch purges on WAD reload clear the cache;
  it must not use `PU_PATCH_ROTATED`, whose destructor expects a patch object.
  A surface payload enters the existing immutable draw-constant ring, and batching
  splits when that payload changes. Light slices interpolate the same
  canvas-pixel coordinates. The existing software sprite pixel shader handles
  rotation, so there are no additional PSOs to prewarm. Its base/brightmap
  sampling uses the same mapped source texel and retains size-mismatch fallback.
  CPU rotation remains for paper/floor sprites, linkdraw sprites, shaders off,
  active custom sprite shaders, every non-nearest or mipmapped filter mode, and
  art over 1024 pixels or pivots outside ±4096 pixels. Models, precipitation,
  shadows and non-VibeRant builds retain their paths. The five-second VibeRant perf line
  reports submitted shader/CPU rolled sprites and geometry computations.
  Windows WARP's `roll-sprite` scene compares every target pixel with a CPU
  inverse-mapped patch uploaded through the ordinary masked path, including a
  brightmap, both flips, an off-center pivot, and 5/45/90/135/265/355-degree angles.
  WARP, Xbox visuals and the performance improvement must be checked on Windows
  and the device; native tests do not measure those.


- **UDP send failures:** execute production `SOCK_Send` and `SOCK_SendToAddr`
  against a `sendto` mock, with host POSIX errors and the extracted production
  Winsock aliases (including raw 10065/10051). Check successful sends, would-block,
  refusal, host/network-unreachable drops, recovery on the next send, disconnected
  peers, broadcast/socket selection, address lengths, and fatal unexpected errors.
  Against the pre-fix sender both executables abort on the first unreachable
  error. These checks run under ASan/UBSan; live netcode retries/timeouts
  and Xbox behavior remain untested. Run with `ctest -R '^udp_send_'`.

- **Encore post-image selection:** execute full production `P_CalcChasePostImg`
  and `P_CalcPostImg` with real engine headers, plus chase water/heat helpers.
  Check heat, water, no distortion and water priority with and without Encore,
  independent mirroring, first-person gravity flip, FOF bounds/eligibility
  (including views below, at, and above a heat FOF), awayview selection (with the
  awayview object and the player's own eyes on opposite sides of the water, so the
  awayview height is checked in first person and chase), matching split views and
  untouched unrelated views.
  Flat FOF heights, heat-tag lookup and removed-object detection are dependency
  stubs; these checks validate selection, not rendered pixels.

- **Online catch-up and title card:** the production packet sender, tic expansion,
  title-card function, client-state enum, packet structs, and server `PingUpdate`.
  Check all eligibility/missed-packet combinations, low-byte wraparound across
  the client receive window, packet contents/length, per-clock-tic rate limiting,
  and preservation of simulation tics. Check that only online UWP VibeRant D3D
  clients defer the blocking title, while hosts, Software, desktop and demos keep
  it; also check clock refresh after an offline load. A delayed-loading simulation
  tests the server's delay-limit decision with production keepalives and
  another healthy remote player, across three load durations and two limits.
  Compile/run UWP hardware and desktop hardware variants; the desktop one
  checks that the online changes stay off desktop builds.
- **Options slide:** production reset, tick, quit, and color-change functions with
  actual menu structures. Exercise exact and skipped completion tics, clock
  wraparound, repeat target changes, resets during a slide, and instant wipes.
  The desktop variant compiles upstream's timing branch and checks that it is
  unchanged on desktop.
- **Frame capture tic list:** `frame_capture` runs the header behind the engine's `-shottics`
  capture mode (`src/frame_capture.hpp`; the mode itself is `src/d_framecapture.cpp`). Check that
  a list of level times is read into ascending tics without repeats, that an empty list, an
  empty item, a sign, a decimal, a hex number, a suffix, a space, a ten-digit number and a list
  over the limit of 1024 are refused, and that screenshot names are `<MAP>_<tic>.png` with the
  map's name cleaned to letters, digits, `_` and `-`, so no map name can name another
  directory and the same replay and tic always give the same file, and that the time between
  two frames is one tic while capturing and the measured time otherwise. The capture itself (one
  frame per tic, the screenshot, the exit) needs a game with its data and a renderer, so it is
  covered by running it, not here; see "Capture mode" in
  [tests/frame-compare/README.md](frame-compare/README.md).
- **Bounded diagnostics:** production trace implementation and frame-window
  selection. Check fade expiry/event caps, title sample caps, both frame windows
  (with their line caps empty, so the edges of the title window and of the 10-20 s
  race window are decided by the clocks alone), load resets, tics across the unlogged gap, camera/presentation snapshots, missing
  player objects, unpresented frames, and that tracing
  leaves the player's object unchanged. One executable runs every case with
  Software and with the hardware renderer, which differ only in the present slot the trace
  reports. With the hardware renderer, a fake driver thread runs queued commands in order but
  several frames behind, and the present slot is read on it, behind each frame's present, so the
  main thread never waits while a window is open. The checks: each line carries the slots its own
  frame's present left and the lines come out in frame order; a window's closing frame, a level
  load, and `UWPTraceFlush` (the renderer change and the shutdown) each wait once and log what is
  left; the 17th waiting line (the driver module would take more) waits, logs the older lines first,
  and says so; a module that refuses a read, a missing driver thread (one that stopped with lines
  waiting too), and an abandoned thread (its lines come out with what the driver has, its reads
  are forgotten) each keep the lines whole and in order; and lines count against the caps when
  they are queued. Eleven negative controls (`trace_*_control`, generated from the production text
  with one part broken: reading on the main thread, waiting every frame, not waiting at a window's
  close or a level load, a flush that does nothing, newest line first, reading the slot when the line
  is logged, an off-by-one in the backlog's room, no drain before a line with no thread, keeping
  reads of an abandoned thread, and counting lines when they are logged) must each fail a check,
  which prints `CHECK FAILED:` and exits with 1, never aborting.
- **Add-on shader translation:** compile the production GLSL adapter, glslang
  parser/linker and SPIRV-Cross emitter from `r_viberant/`. Translate 36 shader/layout
  pairs with reordered varyings, uniforms/initializers, matrices and fragment
  coordinates; reject invalid interfaces, malformed sources and invalid
  layouts, then verify compiler recovery. The 1 MB source limit is checked with a
  valid shader padded by a comment: either stage translates at exactly 1 MB and is
  refused, for its size, one byte over. Check the expected constant-buffer
  declarations, std140 pack offsets and resource slots directly, with every
  register in space 0. Native translation emits 79 general Shader Model 5.1
  stages to `translated-shaders`; Windows CI compiles these and the smoke-test
  add-on's 19 stages there as SM5.1, for 98 total (the 79 include one stand-in screen
  effect fragment, from `TranslateScreenEffect`, which the screen-effect scenes below draw).
  `custom_shader_dispatch` runs the production VibeRant loader, compiler,
  cleaner and shader selection with translation, shader compilation and pipeline
  creation stubbed. With no add-on loaded nothing is translated or created and
  the built-ins are selected. A fragment-only replacement gets the real built-in
  vertex stage for the polygon, sky, and model layouts and is selected per layout;
  recompiling without a change translates nothing. A replacement that fails to
  translate, to compile either stage on any one layout, or to create a pipeline
  on any one layout is discarded whole, with its pipelines, leaving the built-ins
  (and other types' replacements) in use; a later good load works again. Sprite
  clipping shares the sprite replacement, a custom model shader is kept for lit
  models unless a model-lighting replacement is supplied, Ignore custom shaders,
  Shaders Off and postprocessing bypass add-ons, and custom water gets a
  polygon-only refraction variant that, if it fails to translate, compile or
  validate, leaves valid unrefracted water. Cleaning discards everything. Loading
  refuses the default shader slot, slots below it or past the last base shader, null
  code and a source over 1 MB, logs that, and leaves the replacement already loaded
  alone; exactly 1 MB is accepted, trailing NUL padding is dropped and NULs inside the
  source are kept. The
  Direct3D 12 WARP harness checks the same loader through pixels (below). Add-on
  visuals and load cost on Xbox remain untested.
- **Installable shader smoke test:** [download and instructions](addons/shader-smoke/README.md).
  The shipped PK3 marks ordinary floors/walls with magenta/green checkers and
  ripple-enabled water with moving cyan/orange bands. Its packaged entries pass
  through the production shader loader; native checks verify five stage bindings,
  water's default vertex stage, untouched targets, missing-path rejection, nine
  translated target/layout pairs and the water refraction variant. Windows CI
  compiles the pack's 19 SM5.1 stages, bringing the combined translated corpus to 98.
- **Installable renderer test map:** [download and
  instructions](addons/renderer-test/README.md). A generated UDMF race map,
  `D_RenderTest_v1.pk3`, with a room each for fog, overlapping water and heat
  haze, polyobject ripples, wall light slices, translucent ordering and
  brightmaps, a rainy skybox hall, a parity wing for renderer comparisons,
  and a sprite-textured 3D model (the model
  files are installed beside the game, not in the PK3). CI builds ZDBSP,
  rebuilds the map from `build.py`, compares every entry and validates the
  nodes, and uploads it as `renderer-test-map`.
- **Wall light slices:** execute production wall splitting and clipping with
  real slope/FOF height evaluation. Reproduce a Water Palace pixel capture
  (line 1, `WTPTU1`): an 18-unit sloped tier crosses the
  water light plane at -52. The pre-fix splitter draws outside the original
  wall and fails the vertex-bound assertion. Check 152 fixtures, including
  100 seeded sloped walls, reversed slopes, crossing light planes, zero-height
  endpoints, a tier that closes inside its span, a light boundary exactly at the
  wall's bottom with another light below (one piece, no zero-height one), the first
  capture's normal fence, NOSHADE, solid FOF holes and matching/nonmatching
  CUTEXTRA kinds. The solid FOF cases also run as one of the walls Software treats as
  solid (`hwr_splitvoid`): exactly the cut part, the FOF's bottom up to its top, must
  be filled black (`HWR_DrawCutVoid`, through the same clip to the original wall as the
  wall's pieces), and nothing for other walls or kinds; a FOF reaching below the wall
  fills only down to the wall's bottom, and with two stacked solid FOFs the second, whose
  cut lies wholly below the wall, fills nothing. Every textured piece must be drawn with
  the wall's texture bound again after a fill (`HWR_GetTexture`). Dropping the solid-wall condition or
  the rebind fails it. An independent sampled polygon oracle checks exact coverage,
  lighting, preserved UVs and no outside geometry, with the light plane evaluated
  in double precision from the slope's own origin, direction and gradient rather
  than by the engine's `P_GetLightZAt`; every submitted piece must have height; draw stubs check opaque/queued/fog
  dispatch, texture IDs, colormaps, and alpha. These tests verify submitted
  geometry, not Xbox visuals or performance.
- **Lua field name cache.** `lua_key_cache` builds the real Lua core in one
  file, compiled as C++, and runs pairs of states in lockstep. One reads
  through the production `lua_getfield` and the other through upstream's body,
  which interns its key on every call. After each of 200,000 seeded steps the
  pair must agree on the value read and on the collector's and string table's
  state (allocated bytes, threshold, estimate, debt, phase, and table size and
  use). Before each read, every cached entry of a live state must be one of
  its strings and not dead. The steps cover literal keys, one buffer whose
  bytes change in place, freed and reallocated key buffers, deleted and
  recreated keys, garbage, incremental and full collections, two production
  states over the same cache slots, and states closed and opened again. The
  test counts actual cache hits. Five controls remove clearing before
  collection, clearing on close, owner checks, byte comparison, or use of
  the cache. Each must fail.

- **Lua userdata type checks.** `lua_userdata` compares the production
  `luaL_checkudata` with its frozen earlier body on the real Lua core.
  It checks the returned address, stack contents, exact errors, registry
  `__index` calls, and GC and string-table accounting. Cases cover replacing
  and removing registry entries, tables with `__eq`, table and function
  `__index`, light userdata with a metatable, missing and invalid arguments,
  warm and cold names, full collection, and a name buffer rewritten in place.
  It also runs 5,000 seeded checks across main threads and coroutines and
  verifies when the shortcut runs. Four controls accept a different
  metatable, accept a missing raw entry, drop a stack write, or disable the
  shortcut.

- **Lua player extra variables.** `player_extra` and `player_extra_hw` compare
  the original name scan with the extracted read and write cache probes,
  fills, and jumps. They check every field, read-only names, cache collisions,
  31- and 32-byte keys, embedded NULs, and random byte strings. A control
  accepts an unrelated name in the same slot. The comparison ends at the
  choice between a built-in field and the Lua extra-variable table.

- **Lua player reads.** `player_reads` and `player_reads_hw` compare the
  getter selected by each name with the original order, with and without
  hardware renderer fields. They extract the player lookup chain, restore the
  fourteen moved branches from a frozen copy at their old positions, and compare
  the Lua call and its arguments for every field, custom keys, embedded NULs,
  and random byte strings. A control reads the wrong flags. Player state and
  Lua itself are outside this dispatch test.

- **First-person view after the finish:** `first_person_angle` runs the extracted
  steering decision from `P_PlayerAfterThink`, the full `P_RunChaseCameras`
  loop, and the view setup. It compares calls to the movement hook, bot
  update, and chase camera with frozen vanilla code, including repeated
  camera passes while paused. Controls add an extra hook, a button query
  with Kickstart, or a forced input angle. It also compares Look Back with
  the game's button helper on 10,000 random ticcmds and checks that a new
  kart does not inherit its predecessor's steering decision using the reset
  call from `P_SpawnPlayer`. The test also checks yaw and pitch across a
  steering takeover and handback on a slope. First-person
  views must follow a game-steered human kart every tic (finish or Lua), while
  driving, replay, bot (outside a benchmark), and missing-object views stay
  unchanged, and a benchmark bot view follows the kart. Chase views run
  their existing path without calling Lua twice. Split views use their displayed
  players independently, including on a second tic. The same test covers the
  first-person view's pitch on slopes (`P_FirstPersonFollowSlope`,
  `P_FirstPersonSlopePitch`, and `R_SetupAimingFrame`): the slope's full angle
  facing up it, the opposite facing down it, none across it, and its cosine share
  in between; a quarter of the remaining way each tic, never past the target,
  and exactly level again in the air; the kart's angle rather than the local one
  in a replay and for a dead player; the pitch added to the view's own aim in
  both first-person cases and to neither the chase camera's nor a cut-away
  view's; a fresh start, without easing, after tics spent as a chase camera; and
  one pitch per split-screen view. It also covers Look Back in first person
  (`P_FirstPersonFollowLookback`, `P_FirstPersonLookback`, and the turn in
  `R_SetupAimingFrame`): the view faces 180 degrees round while the button is
  held, for a live player and for a replay's kart angle, and not for a dead
  player, one without a kart, the finish, the intro (except in a time attack
  that is played rather than watched), or the time-over camera; the slope is
  read in the direction the view faces, and its pitch snaps when the view turns
  round; the interpolation's old view turns with the new one, once however many
  times the view is set between copies, so the view never sweeps; a view that
  stopped being first person for a tic is not left looking back; and each
  split-screen view follows its own player's button. Each fails with the
  matching production line changed. This checks local view state,
  not a rendered race. Run with `ctest -R '^first_person_angle$'`.
- **First person on the title screen:** `first_person_title` runs the extracted
  `R_ViewNeedsCamera` and the part of `R_SetupFrame` that settles on the camera
  or the player's eyes. With 1st Person set, the title screen (arriving from a
  level or at startup) and a level view of a player with no kart must use the
  camera, since first person reads the player's kart; a player with a kart must
  stay in first person. It doesn't load the title map: that was checked by hand,
  where leaving a level for the title screen in first person crashed before the
  fix in both renderers. Run with `ctest -R '^first_person_title$'`.
- **Camera Position menu:** `camera_position` compiles the extracted
  `options-video-camera.c` and Video Options table. Camera Position must sit
  between Color Profile and the gap before Advanced, with one row per local
  player on that player's menu variable. Opening the menu and its ticker must
  copy `chasecam` into the rows without setting it, changing a row must set only
  that player's `chasecam`, and the definitions in `cvars.cpp` must keep
  `chasecam` On/Off and saved, with the rows' variables menu-only. Variable
  storage and menu drawing are mocks; it doesn't draw the menu or load a config.
  Run with `ctest -R '^camera_position$'`.
- **Translucent wall lighting:** `translucent_wall_light` compares extracted hardware
  middle-texture and 3D-floor side lighting with Software, including light lists,
  fog colormaps, fog lights, NOSHADE, opaque walls, tripwires and the alpha 242/243
  boundary. A translucent window in a dim, colormapped sector darkened with distance
  in hardware but not in Software; found comparing Xbox screenshots of the renderer
  test map's room 1. Draw and renderer dependencies are stubs; no pixels are rendered.
- **Title background light lists:** replay the title map's actual BSP with
  production `HWR_AddLine`, seg processing, wall light slicing, clipping,
  `R_Prep3DFloors`, and all 72 authored slope constructors. All 58 cold first
  wall submissions must equal an explicitly prepared reference and the second
  traversal in order, vertices/UVs, light, colormap, flags, alpha, and queued/fog
  choice. Because that replay is differential, `R_Prep3DFloors` itself is also
  checked against light lists worked out by hand from the title map for two
  sectors (heights, light levels, colormaps, casters and flags of the fog,
  solid and colormap-only FOFs). Focused cases cover NULL back sectors, absent FOFs, a valid list left
  untouched, portal-search exclusion, real-sector preparation before the fake-flat
  copy, preserved target/control moved flags, and the normal subsector refresh.
  Re-preparing every FOF sector with `numlights` zeroed, as the subsector refresh does, must keep the same
  light-list allocation and rebuild identical contents.
  The first traversal must also prepare at least one cold back sector from
  `HWR_AddLine` itself, so the replay cannot stop exercising the fix; without it the
  cold walls differ from the reference. Compact title-map JSON
  and uncompressed ZNODES are expanded at configure time; generated initialization
  headers are never committed. Texture/GPU calls and non-wall subsector work are
  stubs, so this checks wall submissions rather than rendered pixels or the wipe.
  The faithful slope setup retains existing signed-shift UB: the title targets'
  `title-shifts.ignorelist` disables **only `shift-base`** in `MakeViaMapthings`
  and `FixedDiv2`. ASan and all other UBSan checks remain enabled, including in
  traversal and lighting. No authored slope touches the affected FOF sectors;
  retaining the complete map still checks the other submitted sloped geometry.
  The same replay also runs production `HWR_ProcessSeg` on one of the map's one-sided walls with its floor given
  a slope (24 units up at the wall's start, rising along it) and a row offset, in all four pegging modes (top,
  lower unpegged, and both with `NOSKEW`): every corner's texture row must be Software's `rw_midtexturemid` minus
  its height, which for a lower-unpegged wall follows the floor's slope. Removing the fix for lower-unpegged
  walls fails it by the floor's 24 units, the Green Hills Zone pit walls' misalignment.
- **Pixel history diagnostic:** the Direct3D 12 WARP `surface-probe` scene (below)
  checks the driver side: command-ordered copies, logged pixel ownership and the
  inactive path. There is no native test of the `gr_surfaceprobe` console command's
  argument parsing; a mistake there can only give a wrong message or sampling pixel.
  This validates the diagnostic, not the underlying rendering.
- **View interpolation after a reset:** execute the production `R_InterpolateView`,
  `R_UpdateViewInterpolation`, `R_ResetViewInterpolation` and `R_SetViewContext`
  with their real state. After a level load (the title screen after EXIT GAME from a
  race), tics can run before any frame is drawn, because loading skips frames. They
  must not age the reset or copy the previous level's last view into the old view:
  the first drawn frame has to be the new view, not a lerp from the old level (which
  put the title camera outside its map). Check eight undrawn tics, resets on and
  after the last update's tic, plain interpolation, one view's reset leaving the
  others interpolating, and the sky view. The pre-fix implementation fails the
  undrawn-tics case. The clock, BSP lookup, and freelook setup are stubs; this is
  render-only state, and the Xbox title screen after EXIT GAME is untested.
- **Interpolated subsector of a still object:** `interp_static` compiles the production `R_InterpolateMobjState` and
  `R_InterpolatePrecipMobjState` next to frozen copies of upstream's (`fixtures/interp-mobj-baseline.cpp`), which look
  the drawn point up in the BSP on every frame that is not `FRACUNIT`. Its stand-in BSP gives every distinct point a
  subsector of its own and counts the lookups. It compares every field of the result at fracs 0, 1, a quarter, a
  half, one less than a whole, and a whole, for hand-made objects (still, moving in x, y, or both, with and without a
  subsector, at the extremes of the coordinate range) and 20,000 random objects and 20,000 random raindrops each:
  all must match, the production functions must make no lookup for an object with the same x and y as last tic and a
  subsector, and one lookup for every other object and frame, as the copies do. A pinned case shows that an object
  linked to another point's subsector keeps it, as upstream's frame at `FRACUNIT` already does. Ten controls, each
  the production text with one piece of the condition broken (an old coordinate not compared, either instead of both,
  the subsector not checked, the shortcut always on, the wrong subsector, a lookup where there should be none, and
  the same for rain), must each fail a check. That a linked subsector is the one `R_PointInSubsector` finds for the
  object's point is argued from the code, not tested: `P_SetThingPosition` is the only place that sets it, and the
  commit message lists the writers of `x` and `y` that skip it.
  The hardware variants share the production implementation, return a null subsector, and make zero BSP lookups.
  Every non-subsector field is compared against the same frozen baseline in every case above after poisoning the output
  buffer. Six additional controls request a subsector, corrupt a coordinate, or skip writing the interpolated fields;
  generation also rejects hardware calls to the ordinary entry points and reads of an interpolation state's subsector,
  with negative controls for both forms.
- **Sector action availability:** `sector_actions_fast` extracts the production summaries (`P_ClearSectorActions`,
  `P_MarkSectorActionsDirty`, `P_RefreshSectorActions`) and `P_CheckMobjTouchingSectorActions`, uses the engine's
  sector, FOF, and polyobject types, and compares observable action order with a frozen dispatch on 4,000 randomized
  calls. Directed cases check empty action sets before any subsector access, direct actions, FOF control sectors,
  moving polyobjects, non-continuous actions, lazy dirty rebuilds (including ACS `SetSectorProperty` and Lua mutation
  patterns), teleport returns, spectators, and NO CONTEST. An unreadable inactive sector proves the local bit test
  avoids sector reads on POSIX. Refreshes reuse their allocation, clear old bits, and stay conservative during
  `levelloading` without reading a poisoned old-level polyobject pointer. Seven negative controls remove the load
  guard, FOF scan, polyobject scan, non-continuous flag, bit clearing, validity clearing, or lazy dirty rebuild.
  Generation audits all of `src/` for sector `action` and `activation` writers (including ACS `PROP_INT` macros) and
  checks both load-completion paths, teardown, save-load/reset, Lua, and ACS hooks.
- **Wipe math:** translate the production `PSWipeFull` HLSL function to native
  Clang vector arithmetic, with CPU texture sampling stubs. Compare against an
  independent scalar color oracle for crossfade, inversion, Mega Drive black/white
  fades, reverse masks, Encore wiggle, all 32 mask values and 200 base rows, screen
  edges, and five resolutions including an odd size. Check mask coordinates,
  captured-image sampling bounds, and alpha.
- **Fill transparency:** execute production `V_DrawFill`, HUD alpha resolution,
  coordinate snapping and `HWR_DrawFill`. The test compares
  2,968 Software/Legacy GL cases across explicit alpha levels, all three HUD alpha
  flavors, HUD settings/fades, slide overrides, and split-view layouts. The actual
  fully faded Watching underline must submit no quad. Check partial alpha and
  blend flags, opaque geometry/colors, no-scale rectangles, opaque fullscreen
  clears and translucent fullscreen coverage at 320×200, 1280×720, and 853×480;
  six direct hardware calls with fully transparent/unsupported alpha levels must
  return safely. Replacing either fill implementation with the pre-fix version
  fails the parity checks. Recording stubs stop at the Software quad and hardware
  polygon/clear boundaries; Xbox visuals and GPU blending remain untested.
- **Raw picture formats:** production conversion and cache-loading functions. Check all five source modes, palette destination widths, grayscale/RGB alpha, downscaling and upscaling, row padding, malformed headers/modes/dimensions/pixel lengths, and lumps that are exactly header plus pixels or have trailing bytes. The RGB24 case fails with the pre-feature implementation.
- **Polyobject ripples:** run the production `HWR_RenderPolyObjectPlane`,
  `HWR_RippleBlend`, shader availability check, and shared `R_IsRipplePlane`
  against real engine structures. The test checks 1,600
  combinations of independent floor/ceiling flags, control-sector precedence,
  surrounding-sector fallback, absent sectors, Reduce VFX, shader availability,
  opaque/translucent planes, and ordinary-sector/FOF ripple flags. Inspect the
  submitted shader, blend flags, alpha, and translated polygon geometry; invalid
  polygons must submit no draw. Replacing either changed renderer function with
  its pre-feature implementation fails the corresponding behavior assertion.
- **Underwater/heat distortion:** check production postprocess dispatch, D3D
  fullscreen vertices, and pixel-shader sampling. Compare more than 14 million
  UV samples against the unmodified vanilla 2.4 `rhi_glsl_fragment_postimg.glsl`
  fixture. Cover full-frame wave amplitude, tic timing, paused frames, texture
  padding, viewport edges, and all screen layouts at nine resolutions. Sweep
  heat every 7 tics to tic 2100 so both waves are active on some rows. Check
  viewport selection/reset, intermission captures, Reduce VFX suppression, and
  unaffected views. The independent Software reference comes from release
  `data/shaders.pk3` (GPLv2, as the engine). Windows CI covers GPU shader
  compilation.
- **Transparency ordering:** extract the production node builder, object pass,
  model/sprite dispatcher, linkdraw gating, shared sprite geometry, view transform,
  and slope helpers. Each driver checks 239 scenes and cases,
  including 128 seeded scenes with an independent depth-order and pixel-composite
  oracle. Cover front/behind objects, mixed alpha flags, model load fallback and
  player skins, empty/objects-only/faces-only frames, opaque objects, always-on-top,
  linkdraw display offsets (including a yawed view where a corner and the center of the
  parent give different depths), and opaque items with linked backdrops. Check
  that a backdrop draws before its item on either side of a transparent wall,
  even when only the backdrop overlaps the wall. Cover overlays, shadows, nested
  and cyclic links, duplicate projections, and reused sprite storage across views.
  Other cases use actual precipitation-sized storage with the
  precipitation both behind and in front of a wall, disjoint bounds,
  slanted walls, sloped floors, moved polyobject planes, near-plane crossings,
  pitched billboards, viewpoints translated along each axis (the wall and sprite
  footprints overlap on screen only for the correct translation), and an attachment sorted with the faces. Three integration
  cases execute the merged dispatcher with adjacent water pieces and inserted
  sprites/models, checking capture continuation, interruption and end-of-view reset
  with and without an inserted object; desktop builds retain their existing capture behavior. Replacing
  both production dispatchers with their pre-feature implementations fails the
  front-object draw-order assertion in both variants. Dependency stubs record
  draws and blend a shared CPU pixel; they do not render complete game scenes.
  The six buffers of the draw nodes (with their sort keys) and the transparent sprite pass stay allocated between passes, as in
  the engine: every case after the first runs in buffers that earlier cases left dirty, and four cases
  check that a repeated pass allocates nothing, that a larger pass grows the buffers and draws as it
  does in fresh ones, and that a pass after the level's end (the zone frees the buffers and clears
  their pointers, leaving their capacities) allocates afresh. Leaving out the clearing of the draw nodes,
  or the reset of a capacity when its pointer is null, fails the test.
  Another 21 cases check coincident red/blue fog planes at both volume boundaries,
  three eye heights (including equal floor/ceiling distances), seven surrounding
  plane counts. The first-created rover must remap last,
  matching Software's equal-height lightlist winner; non-tied planes retain their
  distance order, and coincident fog walls retain reverse drawcount order and
  separate the plane runs. The pre-fix comparator fails both executables' face-order
  assertion; the draw node sorts' orders are strict (unique drawcounts break every
  tie), so they leave no order of equal nodes for the test to vary.
  Another 168 cases run `HWR_SortDrawNodes` and `HWR_SortDrawNodePlanes` by themselves
  on 14 counts from 0 to 2,049 (around the insertion-sorted run of 16) in seven
  patterns of shuffled, sorted, reversed, nearly sorted, organ-pipe, and sparse
  drawcounts (with planes, polyobject planes, and walls mixed in two of them for the
  first sort, and only planes, at seven heights around the view so that many are
  the same distance away, in the rest for both), against
  `std::sort` with the orders' definitions. A control checks that planes ordered by
  distance alone would differ, so the inputs do exercise the drawcount tie-break. These checks record submissions, not fog pixels: Software gives both
  coincident planes the selected lightlist colormap, whereas hardware retains each
  rover's control colormap. Exposed coincident exit sides also retain their existing
  order (Software's FOF list order, hardware's reverse drawcount order). Complete
  overlapping fog visuals still need an Xbox test.
- **Fog boundaries and captures:** compare 24,960 production shader row
  selections with the actual Software zlight/scalelight tables and 16,384
  palette-remap samples. Extract bounds from `r_viberant/viberant_captures.inc` and
  exercise full/split viewports, eye-plane crossings and behind-camera/offscreen
  faces in `fog_capture_viberant`, including oversized-face clamping. Shader-only
  checks stay in `fog_boundaries`. `fog_capture_viberant` checks capture copies,
  failure, resizing, bindings and constants against literal expected boxes (including fractional vertices, which
  pin the floor/ceil edge rounding) and literal constant bytes for each viewport,
  poly flag, light level, and view width. Wall-slice tests reject directional light
  adjustment on fog. Windows WARP executes the shipped SM5.1 path and rejects
  a reciprocal-depth fog shader with the `fog-palette` oracle. Complete fog
  volumes, overlapping visuals and Xbox performance still need device testing.
- **Surface lighting:** `surface_light` compares the built-in shader's colormap
  row with Software's actual plane and wall/sprite tables for all 256 light levels,
  table edges and midpoints, near and far distances, and full/half-width views.
  It checks the driver's surface classification and viewport light ratio.
  Sprites and walls in dim sectors were darker than Software's, found comparing
  Xbox screenshots of the renderer test map. WARP's `surface-light` scene reads
  distinct row colors for a plane, wall, and sprite at the same known depth.
  Semibright sprites get the same checks. Software keeps the sector's light for them and squeezes the
  distance into the nearer half of its table; Legacy GL had raised the light level instead, which
  is far brighter in a dim sector (light 64: rows 0 to 6 against Software's 22 to 31). With
  `u_light_plane` 2, the shader's row must equal `scalelight` read through the index lines
  extracted from `R_ProjectSprite` and `R_SplitSprite`, including the `SC_SEMIBRIGHT` statement, for all 256
  light levels, the same distances and both view widths, and a few literal rows pin the numbers
  (light 160 at 200.125: plain row 10, semibright row 4). The driver lines that strip
  `HWR_LIGHT_SEMIBRIGHT` from the light level and choose `lightPlane` 2 are extracted too: only a
  wall, sprite, or model with the bit gets 2, and planes, water, and fog keep 1 even with it set.
  `semibright_light_uwp` and `semibright_light_desktop` extract `HWR_SemiBrightLight`, `HWR_UseShader`,
  `R_ThingIsSemiBright` and the end of `HWR_ObjectLightLevelPost`. With the VibeRant driver and shaders the
  level is left alone and only the bit is added (level 0 to 255 kept); without shaders, and in the
  desktop build, the old `192 + level / 2` applies and the bit is never set; other things get neither.
  `semibright_light_both` runs both cases in one executable, switching `hwr_viberant`.
  Where the calls are made is checked as text, because the sprite and model draw functions need a map
  and a renderer to run: `HWR_SplitSprite` (both pieces), `HWR_DrawSprite` and `HWR_DrawModel` call it right after each
  `HWR_Lighting`, and `HWR_DrawPrecipitationSprite` and `HWR_DrawDropShadow` do not. WARP's
  `surface-light-semibright` scene draws a semibright sprite at that depth and expects row 4.
- **Batch sort keys:** run `ctest -R '^batch_sort_keys'` to check Legacy GL
  batch order and `PF_BeforeSky`. The test extracts the production sort-key
  struct, key builder, grouped sort, collection, and `HWR_RenderBatches` draw
  loop from `hw_batching.c`, with a recording driver. Skywalls and horizon lines sort
  first in submission order, then shader, texture, brightmap, polyflags, colors,
  and light fields (including colors above and below `0x80000000`). The test
  checks submission order for identical states and the shaderless order.
  `PF_BeforeSky` marks a masked wall texture between two sky-ceilinged or two
  sky-floored sectors. Software shows it against the sky. Hardware drew the
  invisible sky polygons first, writing depth over the texture above the nearer
  sky ceiling and cutting it off flat on the renderer test map. With and without
  shaders and in every submission order, flagged polygons must sort before the
  untextured group and every ordinary textured polygon. Flagged polygons keep
  their normal relative order by texture, brightmap, polyflags, colors, light,
  and submission index. The shader no longer affects that order. All other
  polygons keep their order, especially the untextured group, which still holds
  any untextured polygon with the flag. The draw loop submits a flagged wall, a
  sky occluder, and an ordinary wall in all six orders, and also checks a larger
  scene. The calls must draw the flagged wall, occluder, and ordinary wall in
  that order. An unflagged wall must still draw after the occluder. The checks
  fail if the key builder drops the flagged group.

- **Planes written into the batch:** `plane_batch_polygon` adds random polygon streams
  (3 to 40 vertices, random surface info, flags, shaders, horizon flags, and selected
  textures and brightmaps) to the production batch three ways: through
  `HWR_ProcessPolygon`, through `HWR_BeginBatchPolygon` with the vertices written at the
  pointer it returns and then `HWR_CommitBatchPolygon` (what `HWR_RenderPlane` does while
  batching), and with both mixed in one batch. A frozen copy of what `HWR_ProcessPolygon`
  did before the two were split out of it takes the same stream, and the collect arrays,
  their counts, and their allocation sizes must match it bit for bit after every stream.
  The streams start from arrays of one polygon and three vertices, from two and 64, and
  from sizes that never grow, so both arrays grow several times, and one polygon
  outgrows a two-vertex array by five doublings. The production text of
  `HWR_RenderPlane` is also checked: between its `HWR_BeginBatchPolygon` and
  `HWR_CommitBatchPolygon` it must not call `HWR_ProcessPolygon`, start or render a
  batch, select a texture, or name a collect array, since any of those could move the
  array or take the room it was given, and the call upstream made must stay for the
  case of no batching. Six negative controls (`plane_batch_polygon_*_control`) break one
  piece each (a commit that forgets the vertices, an early growth, a lost texture, a
  begin that returns the array's start, a polygon added between the calls, and the arrays
  touched between them) and must fail.

- **Batch stage on the driver thread:** `batch_pass` draws random polygon streams
  through three implementations and requires the same driver calls, in the same
  order, with the same arguments, in every pass: the batching code as it was before
  the stage could run on the driver thread (frozen in
  `fixtures/batch-pass-baseline.c`), the production code with a mock driver that
  refuses passes, and the production code with a mock driver that takes them, which
  runs each pass on a second `std::thread` and joins it when the renderer waits for
  it. A call is a shader, a texture bind as (name, unit), or a draw with its surface
  info, flags, index data, and the bytes of the vertices the indices use. The
  `TF_BRIGHTMAP` flag and the name of every mipmap, and the statistics, must also be
  the same after each pass. Streams have empty passes, growing sizes (one past the first
  doubling of the collect arrays), shaders on and off, with and without the VibeRant
  driver, `PF_NoTexture`, `horizonSpecial`, `PF_BeforeSky`, `PF_RollSprite` with roll
  data, brightmaps, and polygons with no texture. Three modes run each stream: wait for
  each pass, hold every texture's name and flags at garbage while the pass runs (so a
  pass that read a `GLMipmap_t` draws something else), and collect the next pass while
  the previous one runs. The fallbacks are covered: passes with a texture or brightmap
  that has no name (the mock upload assigns it, and the streams equal the baseline's), and
  passes with a mipmap used as texture and as brightmap, which must draw on the main
  thread and count by their reasons. Half of the `PF_NoTexture` polygons carry
  pointers to a texture and a brightmap that are poisoned (AddressSanitizer) once the
  pass is collected, as a texture freed since it was selected would be: no
  implementation may read them. The mock fails a pass that is handed off while
  another is outstanding or that calls the main thread's table, and a second test
  stage rejects a swapped pair of texture binds, a flipped `TF_BRIGHTMAP` flag, a wrong
  statistic, and a missing call. A failure exits with a message and a nonzero status.
  The check that no mipmap is both a texture and a brightmap walks the pairs that the
  names pass recorded, not the polygon array, so `batch_pass` leaves the
  `TF_BRIGHTMAP` flags of three of every four passes scrambled before the render and
  requires the same flags and hand-off decisions as the baseline's loop over every polygon.
  Hand-made passes cover an empty pass, only `PF_NoTexture` polygons, a pair
  interrupted by them, runs and returning pairs, textures or brightmaps only, one
  mipmap in both roles of a polygon or in the roles of different polygons, and each of
  those with a name missing (an upload, which must leave the flags as they were). Six
  controls (`batch_pass_*_control`) break one piece each (the pairs never reset, the
  last pair dropped, and the texture or brightmap role left unchecked, uncleared, or
  unset) and must fail.
  WARP's `batch-pass` scene (`viberant-driver.cpp`) draws a small indexed batch with a
  texture and brightmap through `VibeRant_RunBatches` and the `VibeRant_Batch` calls,
  and requires the pixels of the same calls made one by one, with and without the driver
  thread.

- **Hardware batch sorting:** `batch_sort_groups` compares the production grouped
  sort with the previous index sort, frozen in `fixtures/batch-sort-baseline.c`.
  It checks empty, single, and two-polygon batches, all-equal and all-distinct
  keys, and seeded frames with many ties. Frame sizes grow and shrink in the
  same process to exercise scratch space reuse. Separate cases check the order
  of before-sky and skywall polygons, light table IDs, and the high 32 bits of
  polygon flags. A sort that ignores light table IDs produces a different
  permutation in the light table case.

- **Inline sorts:** run `ctest -R '^inline_sorts'` to check `HWR_DEFINE_SORT`,
  the generic merge sort that replaced `qsort` in `hw_main.c` (see the **Sprite sort
  keys** and **Transparency** entries for its three uses). The test extracts the
  macro and sorts keyed items in exactly-sized arrays, so the address sanitizer
  sees any read or write past them, at 27 counts from 0 to 20,000 (around the
  insertion-sorted run of 16 and the powers of two where a merge pass is added) in
  11 patterns: random, few distinct keys, sorted, reversed, all equal, organ pipe,
  sawtooth, nearly sorted, alternating, two values, and rising and falling keys
  woven together. The result must be the stable order (`std::stable_sort`, with the
  items' original positions compared), and the number of comparisons must stay
  within 8n plus n for each merge pass, so no input is quadratic. Five more
  comparisons of the same items, with random answers, with always true, with always
  false, and with two cycles (rock-paper-scissors, and cycles across groups),
  must still give a permutation of the input in that many comparisons. Five negative controls, copies of the
  macro with one mistake each (a merge that takes the later run on ties, no
  insertion sort, no copy back after an odd number of passes, merges that start at runs
  of 32, and a comparison that is not strict) must each give a wrong order on some input.

- **Sprite sort keys:** run `ctest -R '^sprite_sort'` to compare the production
  sprite sort with the one it replaced, frozen in
  `fixtures/sprite-sort-baseline.c` (the comparator that read both sprites'
  objects in every comparison, and the sort that called it). The test extracts
  the production key, key fill, comparator, and `HWR_SortVisSprites` from
  `hw_main.c`. It builds 600 seeded scenes of up to 2,048 sprites: ordinary
  ones, precipitation with arbitrary render flags and frame bits (each on an
  object only as long as a `precipmobj_t`, so reading its tracer is a heap
  overflow that the address sanitizer reports), bbox sprites on dangling
  objects, linkdraw sprites sharing tracers or not, and sprites with a tracer
  but no linkdraw flag, with equal, nearly equal (below and above
  `1.0E-36f`), NaN, and infinite depths and `dispoffset` values at both ends
  of the range, and every fourth scene is one with a weak order by construction
  (ordinary sprites at whole-number depths and small `dispoffset` values, so many
  compare equal). For every ordered pair of sprites in a scene, the key
  comparator must return exactly the int the old comparator returns. The final
  `gl_vsprorder` must be a permutation of the sprites and the same in a second sort.
  Where the old comparison is a weak order (the plain scenes, and the others that a
  brute-force check of up to 48 sprites finds to be one), it must be the stable order, and
  the old `qsort` result must agree with it except among sprites that compare equal,
  whose order `qsort` leaves to its implementation. The picture stays the same
  except for those: sprites that compare equal now keep the order they were
  collected in. With bbox sprites, depths within `1.0E-36f`, and linkdraw
  tracers the comparison is not a weak order, so no sort is defined by it; the
  sort is a stable merge sort, which cannot read outside its arrays whatever the
  comparison says. The test is
  built with `-fwrapv`, since `dispoffset` differences overflow as they do in
  the engine's builds. Two negative controls (the wrong own transparency in the
  linkdraw-versus-other branch, and a precipitation sprite that takes its render
  flags from its object) must each change a result in some scene.

- **Level walk hints.** `prefetch_span` records the addresses from the
  hardware renderer's real `M_PrefetchSpan` and compares them in order
  with the previous loop. It tries every starting alignment, sizes through
  the largest seg group on x64, random spans, null, and address wrap.
  Two mutants omit the last partial line or add a line to aligned spans.
  This checks the hints, not how a processor handles them.
- **Sprite dispatch and hint:** run `ctest -R '^sprite_draw_dispatch'` to compare
  the production `HWR_DrawVisSprite` with upstream's, frozen in
  `fixtures/sprite-draw-baseline.c` (it read `spr->mobj->skin`, and for a
  non-player `spr->mobj->sprite`, before the models-off test). All 992 states of
  box, precipitation, models on or off, no object, a player with a skin, a
  player without one, and another sprite, with every combination of a model's
  `notfound` and negative `scale` in both tables and a model that loads or not,
  must make the same calls in the same order. With models off, the object is a
  page that faults when read: the production function must draw the sprite
  without touching it, and both upstream's code and a copy with the models-off
  test disabled must fault in a child process (negative controls that show the page
  works). A copy that returns without drawing must differ in all 128 models-off
  states. The test also runs `HWR_PrefetchVisSpriteAt` with the real
  `m_prefetch.h`, recording each cache line requested through a stand-in for
  `__builtin_prefetch`, and requires exactly the sprite's lines, the patch's first
  line unless it is a box, and the object's first 640 bytes for an ordinary sprite,
  and nothing for an index past the end or an empty entry. Copies without the bounds
  check, and without the box test, must each ask for other lines.

- **Sprite brightmaps:** run `ctest -R '^sprite_brightmap'` to check brightmap
  admission, rotation, cache lifetime, and binding. The test runs the shared
  Software lookup, real patch converters and pixel reader, production sprite
  rotation and companion cache, patch destruction, hardware sprite and
  precipitation admission, draw texture selection, mipmap loaders, batch replay,
  and Direct3D texture binding. The original 13 admission cases cover
  frame/default names (including Ark Arrow `SYM0` / `SYMBXXB`), skin sprite2,
  unknown-frame fallback, missing names, absent maps, and independent width and
  height mismatches. The 852 transforms cover all 71 nonzero angles, horizontal
  flips, two asymmetric source shapes, explicit/default/implicit noncentral
  pivots, differing source and map header offsets, asymmetric holes, different
  opaque bounds, and fully transparent maps. An independent coordinate oracle
  checks 2,925,912 pixels in both vertical orientations. A pinned v2.4 raster
  snapshot checks that base/Software pixels and headers stay identical. Shared
  brightmaps at distinct base offsets or pivots must never alias, and cached
  lookups must allocate nothing. Rotated-patch purge and rebuild, source-only
  tag purge, and 144 dynamic brightmap reloads exercise real patch cleanup and
  check stable live allocation counts and released GPU cache entries. Ordinary
  and light-split paths bind rotated pairs with Batching on and off (72 cases).
  The test also checks 3,408 production horizontal/vertical UV orientations,
  the existing eight ordinary/precipitation path and mode transitions, and
  resident-data upload. For every rotated case, the oracle must reject a missing
  map, a blank map of the right size, and the right map moved one pixel in each
  direction (the previous dropped-map behavior and a one-pixel transform error).
  Zone allocation and WAD lookup, color translation, and GPU allocation and
  upload are mocked. Rotation, conversion, cache, destruction, and the
  extracted projection and binding blocks are production code. Vertical
  orientation checks run production texture-coordinate assignment and compare
  shared pixel coordinates without full billboard geometry or GPU rasterization.
  Xbox visuals remain untested.
- **Encore brightmap colors:** run production sprite colormap selection, Software
  full-bright selection, mapped-cache lookup/update, column conversion and light-table
  conversion. Check 12,288 combinations covering all 256 indices, 1/2/3/4-byte
  output, both palette settings, ordinary/Encore/exempt sprites, cache reuse and
  in-place remap changes. Omitting or repeating the production column remap
  fails the pixel comparison; for every remapped combination the test also checks
  that the full-bright color of the unremapped or double-remapped index differs
  from the right one, so neither error can hide. Direct3D 12 WARP draws four
  already translated palette indices, dark and bright, with Palette Rendering on and off. The native
  test verifies production pretranslation; WARP supplies pretranslated textures
  to verify shader behavior. These complement each other without running a
  complete game or validating Xbox visuals.
- **Hidden springs:** `spring_hidden` executes the production rule that leaves a spring out of the view
  (`HWR_SpringHidden`, `HWR_SpringBodyInSolid`, and `HWR_SpringSeeThrough`, extracted from `hw_main.c`) against
  stubbed sectors, 3D floors, and a subsector lookup that counts its calls. A spring is hidden when its body, the
  heights from its z to its top, is wholly under the floor, wholly over the ceiling, or wholly inside an opaque 3D
  floor, at its position or at the point where its sprite is drawn (the position plus `sprxoff` and `spryoff`, which
  is where a horizontal spring's sprite stands). Each case is a separate named check with its own failure message: not
  a spring and a spring without a subsector are drawn; an ordinary spring standing on an open floor is drawn (the
  Green Hills Zone case); a body that crosses a floor, a ceiling, or a 3D floor's top or bottom is drawn; touching
  exactly (top at the floor, z at the ceiling, a body filling a 3D floor) is hidden and one fixed-point unit away is
  drawn; wholly inside an opaque 3D floor is hidden, and the same floor without `FOF_EXISTS`, `FOF_RENDERSIDES`, or
  `FOF_RENDERPLANES`, as fog, as water, translucent at alpha 255, or translucent with a blend is drawn, while one
  flagged translucent at full alpha without a blend is solid, as in Software; a 3D floor that doesn't count, listed
  before the one that holds the body, doesn't end the search. The stubs for floors, ceilings, and 3D floors depend on
  both coordinates: a sloped floor, a floor sloped along y, a sloped ceiling, and 3D floors with a sloped top and a
  sloped bottom each give different answers at the position and at the sprite point, and a negative control that reads
  any of the four heights at the position fails. The horizontal-spring cases (Metropolis's bumpers, Mega Collision
  Chaos's barrier blocks) put the position in the open and the sprite point in a sector whose floor is over the body
  (hidden), in a sector with an opaque 3D floor around the body (hidden), and in another open sector (drawn), with the
  sectors laid along x for one spring and along y for another, so the lookup has to use both of the sprite point's
  coordinates; a position inside solid with the sprite point in the open is hidden; with `sprxoff` and `spryoff` both
  zero the second point is never looked up. A spring with `RF_ALWAYSONTOP`, and any spring while
  `cv_debugrender_spriteclip` is on, are drawn even inside solid. Every call is checked to leave the spring, the
  sectors, and the 3D floors byte for byte as they were. The test has 27 negative controls: copies of the production
  text, made by `generate.py`, each with one piece changed (the sprite-point test dropped, the position test dropped,
  the sprite point taken at the position or in the position's sector, the lookup given the position's x or y, each of
  the four heights read at the position, `<=` turned into `<` for the floor, the ceiling, and a 3D floor's top and
  bottom, a skipped 3D floor ending the search, each of `FOF_EXISTS`, `FOF_RENDERSIDES`, and `FOF_RENDERPLANES`
  dropped, water counted as solid, the see-through test dropped or loosened for fog, alpha 255, and a blend, the
  always-on-top and debug exemptions dropped, the `MF_SPRING` test dropped, and a version that writes the spring).
  Each must fail at least one check, or the test fails. A failing check prints its name and the test exits with 1, so
  a failing run doesn't abort or dump core. `generate.py` also checks, with comments stripped, that the one sprite
  projection in `HWR_AddSprites` happens only under `R_ThingVisible(thing) && !HWR_SpringHidden(thing)` (a hidden
  spring's hitbox is still projected, for the hitbox view), that the sprite submissions call no spring clipping, and
  that no name from the earlier silhouette clipping, including the driver's spring stencil mask calls, is left in the
  hardware sources. What the test doesn't cover: the sprite submissions themselves are checked as text only.
- **Colormapped patch cache:** `colormap_cache` executes the production `HWR_GetMappedPatch` (with `HWR_GetMappedPatchImmutable`,
  `HWR_ColormapGeneration`, and `HWR_ColormapUnchanged`), the production translation colormap cache
  (`R_GetTranslationColormap`, `R_FlushTranslationColormapCache`, and the generation they raise), and
  `HWR_FreeTextureColormaps`, against a frozen copy of the earlier `HWR_GetMappedPatch`
  (`tests/fixtures/mapped-patch-baseline.c`, which compared 256 bytes on every draw). The hand-made cases check
  that a cached translation colormap is compared only when its mipmap is made and after its generation rose (a color
  rebuilt in place by Lua, to other bytes or to the same, another color rebuilt, a level ended); that a colormap made
  after a flush at the address of an earlier one is not taken for it; that a scratch buffer, a translation colormap
  made without the cache, the console's 16th map, and the bytes just before the console's block are compared on
  every draw and every change to them is found; that the console's string colormaps and an immutable colormap are
  never compared; and that the list keeps every mipmap once, is freed whole, and moves a mipmap the lookup table
  missed to the front. The table in front of the list (512 slots of a patch, a colormap, and a mipmap) is audited
  after every draw and free: each slot holds a mipmap that is in its patch's list, under the colormap pointer its copy
  has, in the slot its pair hashes to, and a draw whose pair the table has gets that mipmap and no other. Hand-made
  cases draw eight colormaps whose pairs with one patch share a slot, one colormap on patches that share a slot, forty
  colormaps on four patches, and patches freed and made again at the same address, after which the table is clear
  (once for a whole run of frees, which is checked through its flag).
  Translation-colormap generation lookup is also checked directly against an independent linear scan over the
  owning cache: NULL with allocated rows and empty slots, cached and uncached colormaps, scratch buffers, in-place
  rebuilds, flushes, and an address reused for uncached storage before it is cached again. A 15-pointer collision
  chain checks hits and a miss through the chain; 2,065 distinct cached colormaps across skins and colors check
  membership before and after the 2,048-entry limit, NULL and other misses in overflow mode, rebuilds there, and
  recovery to hash lookup after a flush.
  Eight seeds of 4,000 random steps each (draws with every kind of colormap, bytes changed behind pointers, colors
  modified, levels ended with and without freeing the textures) compare every draw with the frozen copy: the same
  texture bytes (always the colormap's bytes at that moment), the same uploads, updates, and mipmaps made, and the
  same set of colormaps in the list. Twenty-four negative controls (`colormap_cache_*_control`, copies of the production
  text with one piece broken: a generation that doesn't rise when a color is rebuilt or the cache flushed, a
  generation for a colormap that has none, a string colormap range that is too wide or starts early, a comparison
  that is always or wrongly skipped, a copy stamped with the current generation after it changed, was made, or was
  found equal, a list that drops or keeps a mipmap, a table that isn't cleared when mipmaps are freed (three ways),
  matches a slot by its patch or its colormap only, skips the comparison on a hit, or stores the wrong mipmap (found or
  made), and a translation-colormap set that omits insertions or clearing, skips the overflow fallback, or matches
  NULL) must each fail a check. The zone, the GPU, and the
  column drawer are stubs, and a patch's pixels stand for the colormap's bytes.
- **Texture cache unlocking:** `cache_unlock` executes the production `HWR_GetTexture`, `HWR_GetLevelFlat`,
  `HWR_GetRawFlat`, `HWR_GetPatch`, `HWR_GetSpriteBrightmap`, `HWR_UpdatePatchMipmap`, `HWR_UnlockCachedPatch`,
  and the model texture lookup `HWR_GetBlendedTexture` against a model of the zone allocator. After every call no
  `PU_HWRCACHE` (or `PU_HWRMODELTEXTURE`) block is left locked, and the pixels a call makes end it as
  `PU_HWRCACHE_UNLOCKED`. For a texture the GPU already has, repeated calls make no pixels, upload nothing, and
  never call `Z_ChangeTag`, including after the zone purged the pixels. After the GPU's textures are flushed, with
  the pixels purged or still there, the call makes them again or tags them again once. Four negative controls
  (`cache_unlock_*_control`, generated from copies of the production text) must fail a check: one that unlocks
  everything again (the earlier behavior), one that never unlocks, and the model texture lookup and
  `HWR_UnlockCachedPatch` each unlocking again by itself. The makers of pixels and the drivers are stubs.
- **Shared brightmap textures:** `shared_brightmap_texture`, `shared_brightmap_flat`
  and `shared_brightmap_patch` execute production texture/texture-flat and patch
  collection after the same mipmap was used as a brightmap. Its flag must be clear
  and the next polygon must record it as its own texture with no brightmap.
  The pre-fix loaders leave the flag set and retain the preceding base texture.
  `shared_brightmap_batches` executes full production polygon collection, sorting
  and rendering for A+M, M alone, A+M and A alone, using distinct shader IDs to
  preserve that order. A fake driver selects the unit from the flag at each bind;
  every draw checks both units. Before the fix, M alone binds on unit 1.
  `shared_brightmap_gl` and `shared_brightmap_gl_update` execute OpenGL's complete
  `SetTexture`, `UpdateTexture` and `SetNoTexture` with mocked GL calls, checking
  resident and updated brightmap-to-base transitions and base-to-brightmap reuse.
  The pre-fix cache skips M's unit-0 bind. Allocation/conversion dependencies in
  the collection harness are stubs; its mipmaps are already resident.
  WARP's `shared-brightmap` scene checks the second surface's M color after A+M
  in the same frame, for both a resident bind and an in-place brightmap update.
  These native paths have no `_UWP`-dependent extracted code, so there is no
  duplicate desktop variant.

- **Palette brightmaps:** Direct3D 12 WARP executes the production SM5.1
  `PSSoftware` palette path. Brightmapped texels must use the base colormap's
  full-bright row at their palette index; other texels keep the surface colormap
  row at the rasterized depth. `brightmap-palette` varies light and depth and
  checks four palette indices, each dark and bright, as the Encore translation hands
  them over. A surface-colormap shader mutant must fail. `brightmap-smooth` covers
  the smooth-light path. This does not validate Xbox visuals.
- **VibeRant bookkeeping:** `viberant_allocators` compiles the production
  `r_viberant/allocators.h` and `pipeline_key.h` headers under ASan and UBSan, with no
  GPU. It checks `RingAllocator` alignment (including non-power-of-two), wraparound,
  fence blocking with the highest overlapping fence, `Collect` and `Touch`
  retirement, same-submission wrap into retired space, zero, exact-capacity and
  SIZE_MAX limits. `PipelineKey` equality and hashing are checked for each field and
  across a deterministic 65,536-key sample. `IndexFreeList` (shader-resource view
  indices) checks exhaustion, a freed index waiting for its fence (inclusive of the
  completed value), out-of-order and shared fences, ignored out-of-range frees,
  `Reset`, and a range ending at the top of the index space. `SizeClassArena` checks fenced reuse
  through `Free` and `Collect`, chunk growth with `AddChunk`, dedicated allocations
  above `MaxClass`, and exhaustion once no chunk can be added. The texture arena's
  opt-in quarter-octave classes are checked on both sides of every threshold,
  rounded to 4 KB or 64 KB alignment, with dense packing, separate alignment
  chunks/free lists, fenced reuse, and a seeded mixed-alignment nonoverlap oracle.
  The 4 KB post-allocation texture guard is included in placement capacity and
  cannot overlap another live allocation; default static-upload behavior remains
  power-of-two and class-aligned. The explicit WARP `texture-guard` fixture uses
  a test-only getter that queries the live resource's allocation size and checks
  the guard and nonoverlap for 256×256 and 64×64 textures, then creates a 1024×1024
  texture, which exceeds the arena's largest class with its guard, and checks that it
  got a heap of its own rather than committed storage and that its last texel draws.
  `atlas-pages` fills three atlas pages, deletes the textures of two, and checks through a test-only page count
  that one empty page is kept and the other released, that the released page is created again once the
  others are full, and that textures in both draw.
  None of this runs during normal rendering or retains diagnostic metadata. The CPU mip generator is checked
  against a scalar oracle for odd sizes and 1×N textures. The 3D texture
repack used for the palette lookup table is checked for row pitch, slice order and
untouched padding.
- **Screen Scaling placement:** `screen_scaling` compiles the production `src/screen_scaling.hpp`, which both renderers
  use to place the frame, under ASan and UBSan with no GPU or engine. Check Fit, Integer at exact fits and k of 1, 2, 3, and 5
  (limited by the width or the height), odd remainders (the extra pixel is at the right and the bottom), wider and taller
  screens, 1:1, and the fallbacks to Fit when the frame is larger than the screen in either dimension, for an unlisted mode
  and for sizes that are not positive. A sweep of 9 frame sizes over about 12,000 screens checks the rectangle,
  centering, maximal k, and the fallbacks. `FitRect`, the rectangle a renderer that draws Fit itself (the desktop
  Direct3D 12 presenter) uses, is checked the same way: wider and taller screens, exact fits, a frame larger than the
  screen, odd remainders, the side that is rounded down, a side held at 1, the sizes that are not positive (which give
  what `Compute` gives), and a sweep of 10 frame sizes over the same screens that checks it spans the screen along one
  side, has the frame's aspect ratio along the other and is centered. The Direct3D 12 WARP scenes below draw the placement.
- **Map preview cache:** `map_preview_cache` compiles the production `src/map_preview_cache.hpp`, which the UWP build uses to
  keep each map WAD's thumbnail and minimap bytes and each staff ghost's parsed brief on disk between launches, under ASan and
  UBSan with no engine. Check a round trip of maps (both lumps, the picture only, neither, an empty lump) and ghosts (valid
  with a name, and one the parser rejected), and that a change to any of the key's name, CRC32, size or compressed size
  misses. A file with the wrong magic, another format or parser version, trailing bytes, a count or a length that runs past
  the end, or any truncation (every length of a valid file) is rejected whole, without a read out of bounds. Pruning with
  `keep`, the stability of the pointers `Find` returns across later `Put`s, and when the cache is dirty are checked too.
- **Lump header cache:** `lump_header_cache` compiles the production `src/lump_header_cache.hpp`, which the UWP build uses to
  keep the bytes of the small lump reads made at startup (`W_ReadLumpHeaderPwad`) on disk between launches, under ASan and
  UBSan with no engine. Check a round trip (including an empty read and the longest entry), that a change to any of the key's
  name, CRC32, size, compressed size, offset or requested size misses, and that an over-long or null entry is not stored. A
  file with the wrong magic or format version, trailing bytes, a count, name or data length that runs past the end, or any
  truncation (every length of a valid file) is rejected whole, without a read out of bounds. Only the entries found or put
  since loading are saved, the pointers `Find` returns stay valid across later `Put`s, and a save is needed exactly when
  something was put or a loaded entry went unused. Hooking it into the engine's reads is untested here.
- **UWP data copy record:** `uwp_data_copy` compiles the production `src/uwp_data_copy.hpp`, which decides whether the
  copy of a game data file in the app's internal storage can be loaded instead of the file on the USB drive, under ASan and
  UBSan with no engine. Check the one-line sidecar's round trip (including an empty file, the largest size and times, and a
  file with no expected MD5), and that other magic or versions, missing fields, signs, overflowing numbers, uppercase or
  short MD5s, extra lines, trailing text, embedded NULs, and every truncation are rejected. Check the usability decision: a
  matching copy is usable, and a missing source or copy, a missing or invalid sidecar, a source whose size or last-write
  time changed, an expected MD5 that changed (or appeared for a file recorded without one), and a copy of the wrong size
  each give their own verdict, in a fixed order. Check which files are never copied (music, alternate music, sounds and
  staff ghosts, by name without regard to case), what the data folder keeps (a copied file's copy and sidecar, a kept file
  with an expected MD5's `.verified` record, nothing else), and when a kept file's verified record spares its check (the
  file's size, last-write time, and expected MD5 unchanged). Copying, renaming, deleting, and loading on Xbox are untested
  here. The worker only copies files with an expected MD5 while checking them; the checksum-free music and sound
  packs stay on USB. Legacy no-MD5 sidecar parsing remains covered for existing records.
- **Save files:** `save_file` compiles the production `src/save_file.hpp`, which writes the game data
  (`ringdata.dat`), the profiles (`ringprofiles.prf`), the config, and the Xbox profiler's output, under ASan and UBSan
  with no engine, in a temporary folder. Check a first save, overwrites that keep the previous save as `.bak`, and that
  no `.tmp` or `.bak.tmp` is left. A failure injected at each step of a save (creating, writing, flushing, closing, or
  renaming the new file or the backup's copy) leaves the old save and backup, or the new save and the old backup, and
  never a file that fails to load; a real failure (a folder in the way of each `.tmp`) does the same. Before every step
  of a save, the files on the disk include a whole save, which is what a power cut at that moment would leave. A save
  that is damaged (a bad header, zero-filled at its full size as NTFS leaves unflushed data, truncated, a bad
  checksum, empty) or missing loads from `.bak`, is written back so the next save keeps a whole backup, and a damaged
  save is never copied over the backup. A failed write-back still loads the backup. An unreadable primary (a symlink loop
  or a directory) stops recovery and leaves both directory entries intact, even with a usable backup. A save
  blocked by the symlink loop also leaves both files alone. A backup for a different time attack folder
  stops recovery without changing either file, even when the primary is missing. A whole primary always wins. Both damaged (or one damaged and
  the other missing) fails, with each file's reason; both missing is a fresh start; a stale `.tmp` is ignored. The
  config's atomic replace (no backup) keeps the old file through a failure at each step, a writer that reports a
  failure, and a missing folder. The Windows desktop CI job runs `save-path-windows.cpp`
  to check that a name containing the bytes C3 A9 (valid UTF-8 and also valid on code page 1252) opens,
  replaces, and removes the same file as narrow `fopen`. The Xbox path conversion is separate.
- **Name indexes:** `name_index` compiles the production `src/name_index.hpp`, the hash indexes that replace the linear
  lump-name, PK3 folder, and texture-name scans at startup, under ASan and UBSan with no engine. Randomized differential tests compare
  `HashPositions::FirstFrom` and `LastBelow` with the original forward (`W_CheckNumForNamePwad`) and backward
  (`R_CheckTextureNumForName`) scans over the same hash and `strncasecmp` predicate: real and forced-colliding hashes,
  entries whose stored hash is not that of their name, case variations, names shorter than, exactly and longer than 8
  characters, high-bit bytes, nonzero start positions, and misses. `FirstFrom` is also compared with
  `W_CheckNumForLongNamePwad`'s forward scan, whose predicate is a full-string `strcasecmp` of names that can be longer
  than the 8 hashed characters (shared 8-char prefixes, forced collisions, case, past-the-end starts). `FolderStarts` is compared with the original
  `W_CheckNumForFolderStartPK3` prefix scan, including its SLADE single-directory-entry rule and the
  past-the-end result on a miss: nested folders, case variations, prefixes that are not directories (`map/` against
  `maps/`) and high-bit bytes. The texture-id memo's key (the first 8 characters, uppercased) is checked to match
  exactly when the old memo scan's `strncasecmp` over 8 characters matched.
- **Object layout:** `mobj_layout` includes the engine's own `p_mobj.h` and `r_defs.h` (no engine code), under ASan and
  UBSan. `precipmobj_t` and `degenmobj_t` are read through an `mobj_t` pointer by shared code, so every field they share
  must be at the same offset: the test checks each one, then fills every `precipmobj_t` field with its own byte pattern
  and reads the bytes back at `mobj_t`'s offsets, which would show an overlap or a shifted field. On a 64-bit build it also
  checks the packing of the hot fields (`src/p_mobj.c` asserts the same at compile time): `x`, `y`, `z`, and `radius`
  fill 16 contiguous bytes inside the first 64 bytes, `flags` through `resetinterp` fit in 72 bytes (nominal cache lines 4 and 5), the
  interpolation fields share one line, `P_CheckPosition`'s fields touch at most four lines, and `mobj_t` is at most the
  784 bytes of the level pool's blocks (776 in Release, 784 with `PARANOIA`). Negative controls run the same checks against layouts that break each rule (a
  shared field moved in one structure only, the master layout, the first change's layout with `radius` alone moved, a hot
  field far from the rest, a structure that grew) and must catch each.
- **Fork version text:** `fork_version` compiles the production `src/fork_version.h`, which formats the version shown on
  the title screen, in `version`, and in the startup log, under ASan and UBSan with no engine. Check a release (`v2.4_z1`,
  `v2.4_z1.1`, `v2.4.1_z1`, whatever the revision), a development build (`v2.4_z1-dev (1a2b3c4d)`, also before any release
  as `_z0`, with a longer hash cut to 8 characters, a shorter one kept as is and either case), a revision that is empty,
  null or not a hash (upstream's `illegal` and `Unknown`), which leaves out the parentheses, and truncation into a small
  buffer, which stays terminated and writes nothing past it.
- **Fork release detection:** `fork_version_release` runs `cmake/Modules/ForkVersion.cmake` (the function that
  `cmake/Comptime.cmake` calls at every build) in CMake script mode against temporary git repositories made with their own
  user name and email, ignoring the developer's git configuration. A build is a release only with a `FORKVERSION` other than
  `0`, a clean tracked tree and a tag `<SRB2VERSION>_z<FORKVERSION>` or `v<SRB2VERSION>_z<FORKVERSION>` on `HEAD`. Check that
  no tag, a tag on the parent commit only, a tag for another fork or Ring Racers version, a tag with a capital `Z`, a dirty tree, a `_z0` tag with
  `FORKVERSION` `"0"`, a directory that is not a repository and a missing git are development builds, and that both tag
  spellings (and an annotated tag) are releases. Also checks that the two versions are read from `src/version.h` and
  `src/fork_version.h`. Runs when git is found.
- **Point-in-subsector cache:** `point_subsector_cache` compiles the production `R_PointOnSideOf` and the UWP
  `R_PointInSubsector` with its 2-way set-associative cache against a randomly generated BSP (axis-aligned and
  diagonal partitions), and compares every answer with an uncached walk of the tree: 400k lookups per BSP over
  repeated and fresh points, from a hot pool smaller than the cache to one far larger than it, with immediate
  repeats. It checks that the cache is empty after `R_ClearPointInSubsectorCache` on a new BSP, that two points
  sharing a set are both kept and that a third evicts the oldest, and that the lookup and hit counters stay
  consistent. Whether the real race hit rate improves is measured on Xbox, not here.
- **BSP walk table:** `node_walk` and `node_walk_uwp` compile the production `R_PointOnSideOf`,
  `R_PointInSubsector` (with the UWP cache in the second, cleared before every lookup), and `P_BuildNodeWalk`, and compare
  each answer with a frozen copy of upstream's walk over `node_t` (`fixtures/node-walk-baseline.inc`). They use random
  DAGs of 1 to 20,000 nodes, shallow and as deep chains, with partition lines that include `dx = 0`, `dy = 0`, zero-length
  directions, and values near `INT32_MIN` and `INT32_MAX`, 720,000 random and extreme points, and hand-made nodes with
  points on each partition line. They also check that every entry of the compact table equals its node. Integer
  overflow wraps (`-fwrapv`, and the overflow sanitizer is off for these two tests) so that extreme coordinates run.
  Three negative controls must fail in-process: a copy that swaps the children, a copy that puts `dy` in `dx`, and a
  copy made before `nodes[]` changes.
- **The game is compiled with `-fwrapv`:** the tests above that overflow compile with the flag themselves, so they
  can't notice it disappear from the Xbox build. `wrapv_flag` runs `tests/check-wrapv.py selftest`: the production
  `if(SRB2_CONFIG_UWP)` block of `src/CMakeLists.txt` is configured, as written there, in a small project with a stand-in
  for the game target, and the compile options CMake gives it must contain `/clang:-fwrapv` (clang-cl's spelling for a
  clang flag). Five negative controls change one piece of that block (the line removed, the flag changed or passed
  without the `/clang:` prefix, the compiler test pointing at GNU, the UWP switch renamed), and each must lose the flag.
  The same script checks what CMake writes for the real build: the Build workflow runs
  `check-wrapv.py compile-commands` over the UWP preset's `compile_commands.json` after it configures and builds, and
  fails if any C or C++ file of the `SRB2SDL2` target is compiled without the flag (or fewer than 100 are found); the
  target's Windows resource script, which the resource compiler builds, has no such flag and is skipped. The self-test
  also feeds that check made-up databases: it must accept one with the resource script, and reject five (no flag, all
  but one file, in the `arguments` form, too few files, no file of the game target). Only the Xbox build gets the flag: MSVC, which builds the official
  game, wraps signed overflow anyway, and other builds are not claimed to.
- **Profile tools:** `uwp_profile_tools` (`tests/test_uwp_profile_tools.py`) runs `uwp/tools/profile-report.py` and
  `annotate-function.py` on made-up profiles, linker maps, and (for the disassembly) a stand-in `objdump`. It checks
  that a profile with VibeRant D3D's 3D view split by whether models were drawn reports "3D view (models on)" and
  "3D view (models off)" as separate in-level phases, with exact sample counts and shares, and their own functions;
  that earlier profiles with one "3D view" (VibeRant D3D or Software) report as before; and that `--phase` counts only
  the samples of phases whose name contains the text (case-insensitive, before or after the other arguments), none
  when nothing matches, and never mistakes a call stack line for a sample. Three mutants (the stack lines counted,
  the phase filter ignored, the split phases left out of the in-level list) each fail it. It doesn't read a real
  profile, run the sampler (Windows only), or check Xbox timing.
- **Benchmark settings:** From the game data directory on Linux, run
  `python3 /path/to/tests/bench-saves.py /path/to/ringracers` with a Vulkan build, a display, and the standard
  game assets. It starts in a temporary home, interrupts a models-off bot race with SIGTERM, and checks that the
  original player limit and model setting survive a clean shutdown. It also completes a 35-tic Death Egg run,
  checks that the track stays unvisited, checks that `addfile` and `runsoc` are refused during the run, and compares
  both save files byte for byte across the interrupted run.
- **Benchmark:** `bench_core` (`tests/bench-core.cpp`) compiles the production `src/m_bench_core.hpp`, which
  includes nothing of the engine: the order replays run in (by name ignoring case, then exact name, only `.lmp` files),
  the steps of a run (replays and bot races, models on, off, or both, map by map, and one step each without a models
  setting), the default replay-only plan with a bot-race fallback, the explicit combined `all` suite,
  the bench command's arguments (the suites `bots`, `replays`, and a bare file, the options in any order and
  case, `tics=` and `seed=` limits and bad values, `-quit`, and each mistake's message) and the plan they give, the
  averages of a step (a 1,000-per-second timer with hand-worked sums, a microsecond timer, frames that didn't draw the
  3D view, no hardware counters, and a step that measured nothing, which must give zeros and never a division by
  zero), the FNV-1a checksum (the known start value, order, length, and every byte mattering), the Extras menu's
  question, and the CSV and table text (the header and rows have the same columns, a name with a comma or quote stays
  in its column, a bot race's seed and checksum). Mutants (a division without the zero check, a sort that ignores
  case, a plan without models-on steps, a checksum that skips the top byte) each fail it. `bench_compare`
  (`tests/test_bench_compare.py`) runs `uwp/tools/bench-compare.py` on made-up result files whose header is read from
  the production source, so a column renamed in one and not the other fails: it checks the match by name, kind, mode,
  and models, the latest row winning, exact base, test, and change values (including a zero base and the bots' time),
  `SAME` and `DIFFER!` checksums and `n/a` for a file without them, steps in one file only, a replay and a bot race
  of one name being two steps, a quoted name, and with `--profiles`, the functions that changed most in each phase
  across two builds whose addresses differ, with models on and off apart, `--top`, and a map of `-`. It doesn't
  play a replay or race: `m_bench.cpp`'s hooks (the commands, the Extras entry, starting each step, the fixed seed and
  the bot-driven local kart, putting settings back) need the game, and were run on Linux with the real game data
  (docs/benchmark.md): the same bot race twice gave the same checksum, and not on Xbox.
- **Sight line lists:** `sight_lines` compiles the production `P_BuildSightLines`, `P_CrossSubsector`, and the line
  function and helpers it calls, and compares them with a frozen copy of the earlier walk over `seg_t`
  (`fixtures/sight-lines-baseline.c`). Each of the 100,000 random levels has 20 to 139 lines (shared by segs on
  either side, some with boxes that don't match their vertices), up to 160 segs (some GL segs with a line, some
  without), subsectors whose ranges overlap, are empty, or have a negative `numlines`, and 0 to 3 polyobjects
  linked into subsectors. A trace visits one to 16 subsectors (or a number past the last) with earlier stamps
  set, and `validate` and `validatePolyobj` record each call and fail at a chosen one. The old and new walks
  must give the same return values, the same calls with the same seg, polyobject, and divline, and the same
  stamps. Levels where a subsector's range runs past `numsegs` must stay unbuilt and still agree, and levels where
  a non-GL seg has no line, or a line outside or not on a boundary of `lines[]`, must stay unbuilt (upstream
  reads outside its arrays there, so there is nothing to compare). Levels with more than 65,536 segs (65,556 to
  65,655, with subsectors that start at or near seg 65,535, the last one `firstline` can name, and run across seg
  65,536, plus some whose range runs past `numsegs`) are compared too: segs past 65,535 are reached only as
  `firstline + j`, and the test asserts that `validate` is called for some. Seven negative controls must fail
  in-process: GL segs included, entries reversed within a subsector, the last entry of each subsector dropped, the
  next seg passed to `validate`, the stamp made before the duplicate test, a list built from `numlines - 1`, and
  a list that keeps `firstline + j` in 16 bits, which agrees on every small level and must fail the large ones. A
  failed check ends the test with a nonzero status and no core dump.
  `generate.py` also checks the text of the lists' lifetime, with comments stripped: `P_FreeLevelState` and the
  start of `P_BuildSightLines` (before its first `return`) must each clear `sightfirst` and `sightlines`, which keeps
  a level whose BSP isn't loaded on upstream's loop instead of the last level's freed lists. It runs eight controls
  on the production text (each of the four statements removed, and commented out) and fails generation if any of
  them is let through.
- **Sight check BSP walk:** `sight_nodewalk` compiles the production `P_CrossBSPNode` (which walks `nodewalk[]` with an
  explicit stack, and `nodes[]` as upstream did when there is no `nodewalk[]`), `P_SightPointOnSide`, `R_PointOnSide`,
  and `P_BuildNodeWalk`, with a stub in place of `P_CrossSubsector` that records each subsector it is called for and
  changes the trace's slopes from them and from what was there, and compares them with a frozen copy of upstream's
  recursive walk (`fixtures/sight-nodewalk-baseline.c`). The trees are random (balanced, as deep as they have leaves, or
  split anywhere; up to 4,000 leaves; partitions axis-aligned, diagonal, or with extreme values, with trace end points on,
  next to, or far from them), empty, a single node, started at a node other than the root or at a subsector, or have no
  `nodewalk[]`, and there are chains of 130 to 629 partitions that every trace crosses, with the chain as the starting
  side at every node, as the ending side at every node, or either, so that the stack fills and the recursion past it
  runs. The stub fails at the first call, a middle one, the last, a random one, or none. The result, the subsectors
  reached and their order, and the trace's slopes afterwards must be the same. `P_SightPointOnSide` is also compared
  with `R_PointOnSide` and upstream's on 2,000,000 random partitions (including zero and extreme values for the line and
  the point) and points on or next to them. Nine negative controls must fail in-process: the ending side crossed first,
  the pending sides taken first in, first out, no special case for a tree with no nodes, a failing subsector that doesn't
  stop the walk, a partition test that puts a point on the line on the other side, a full stack that drops the
  deferred side instead of recursing, a recursion past the full stack that ignores a failure, the last pending side dropped,
  and a `nodewalk[]` built with its children swapped. The test is built with `-fwrapv`, as `node_walk` is, so
  extreme coordinates wrap as they do in the engine.
- **Extraction safeguards:** ensure comments, strings, nested blocks and prototypes
  do not truncate extracted functions; reject missing/ambiguous definitions.
- **VibeRant without `_UWP`:** `python3 tests/check-viberant-desktop.py build/ninja-release/compile_commands.json`
  takes the compile database of a normal (Linux or macOS) game build, re-runs the recorded compile
  command of every `src/hardware/*.c` file with `-DHAVE_VIBERANT -fsyntax-only` added and fails if any
  reports an error. It guards that the engine code under `HAVE_VIBERANT` (portals, wall light slices,
  post-processing, palette rendering) does not depend on `_UWP`, so the driver can be built into
  Windows desktop builds; Xbox-only code inside it has its own `_UWP` guard. That code is only
  compiled in by `#ifdef HAVE_VIBERANT`; whether it runs is decided by `HWR_VibeRant()`. CI no longer runs it: the `linux` job builds the
  driver with its Vulkan backend, which compiles this code without `_UWP`.
  The driver itself is not checked here: the `windows` job builds it into the desktop game, and the
  `warp` job runs the desktop presenter.

Implementations under test are extracted at configure time from `RR_SOURCE_DIR`,
not copied into the tests. `#line` directives point compiler/sanitizer diagnostics
back to those engine files. Only dependency stubs, inputs and expected behavior
live in `templates/`, including hand-worked literal bounds and constant bytes
that independently check VibeRant captures. If a function or section moves incompatibly, generation
fails instead of silently skipping its test.

These are isolated native checks. The network simulation does not run UDP clients
or the whole game; the wipe test does not compile HLSL or exercise GPU sampling.
The ripple harness records submitted polygons without executing a GPU shader.
The transparency tests do not validate GPU depth/stencil, portal clipping, model
triangle rasterization, or the complete sprite/model drawing implementations.
These tests do not validate Xbox rendering, frame presentation, deployment, controller
input, performance, or complete replay/gameplay equivalence. The `warp` job compiles
the real driver and shader code, and the Build workflow builds the UWP app.

## Direct3D 12 WARP harness

The WARP harness checks the production VibeRant D3D driver with pixel scenes,
lifetime counters, the debug layer, and GPU-based validation. Run it from an x64
Visual Studio developer PowerShell on Windows.

```powershell
./tests/run-d3d12.ps1
```

`-Engine` tests another checkout.

The harness compiles production `r_viberant.cpp`, `viberant_core.cpp`,
`viberant_upload.cpp`, `viberant_pipeline.cpp`, and `viberant_prewarm.cpp` against
the real engine headers. It links the production add-on shader translator, built by
`tests/viberant-translator/` with pinned glslang and SPIRV-Cross sources. CI caches that build per runner
image, keyed on its two CMake files, and rebuilds only the translator's source without fetching on a cache hit. The harness stubs SDL, engine-symbol, and headless-present functions and runs
without ANGLE. Shaders compile with `fxc` at SM5.1 against the
production root signature. Scenes run on WARP with the debug layer and GPU-based
validation enabled. Any debug-layer warning, error, or corruption message, or any
`Core_Errors` report, fails the run. Only warning #820 is allowed. A missing or mismatched optimized render-target
clear value affects only clear performance. The runtime guarantees the requested
clear color, and the pixel oracle checks it. Scenes cover clears, blends, depth, indexed
triangles, 2D lines, and a tiny-ring stress test. A quad is two triangles and the screen's center
lies in only one of them, so the blend, depth, indexed, and model scenes also sample a pixel in the
other. The ring stress draws a 32×32 grid of 2×2-pixel tiles per frame for four frames, each tile
a color of its own, through rings of 1,024, 512, and 2,048 bytes, and checks every pixel, so a ring
overwrite, stale constant, or corrupt vertex in any draw shows, not only in the last.
Before the scenes, an in-process self-test gives each comparison (a screen pixel, a pixel of the
palette step, of an image read earlier or of a probed pixel, a line's rows, a plain verdict, and
the capture-count deltas) a wrong expectation, off by two levels in each channel in turn where that
applies, and requires its specific rejection. A correct expectation or one a level off
must pass. A hit registry then requires every listed scene's oracle to run at least once in
the full run and rejects unlisted oracles. Skipped, renamed, or misspelled scenes
fail the run. Six negative controls change the code under test. The correct
oracles must reject the shader mutants of `water-refraction` and `fog-palette`
(reciprocal depth), of `brightmap-palette` (the surface row instead of the full-bright row), of
`surface-light` (the planes' table for every surface) and of `surface-light-semibright` (the semibright
branch made unreachable), which
rebuild only the pipeline object from the edited HLSL, and `custom-shader-nocustom`, which turns
add-on shaders off. Each is its own process that replays the scenes up to the one whose oracle
rejects it, with the debug layer on but GPU-based validation off, since it runs the same GPU work
as the full run; it must exit having rejected the scene it names, and a control still running
after two minutes is killed and fails, so a GPU or WARP hang can't hold the job. The `warp` job
itself is limited to 20 minutes (it takes about three).
Texture, model, and sky scenes cover texture creation, point sampling, reuploads,
delete-and-recreate, mip chains, sky fan-strip rebuilds, and model buffered/lerped
UV fallback (`texture`, `texture-update`, `texture-reuse`, `mips`, `sky`, `model-buffered`,
`model-lerped` and `model-fallback`). The scenes leave tiny models, lit models, and textured sky untested. WARP doesn't measure Xbox performance;
texture creation time, heap behavior, and frame rate need an Xbox run.
Portal scenes require the production PSO preflight to succeed (`portal-supported`).
`portal-aperture` checks color preservation and stencil-1 confinement; `portal-nested`
checks incrementing 1 to 2 and restoring 2 to 1. `portal-restore` checks that the return
pass writes entrance depth, and `portal-depth` checks that the fullscreen far-depth
reset only touches the aperture, allowing farther child geometry while preserving
outside occlusion. `portal-plane` checks world-plane clipping and disabling the plane.
The pixel scenes use production driver entry points under debug/GBV. Recursive
map visuals, transformed camera/model clipping, and fog/water portal interactions
still need testing.
Void scenes cover `VibeRant_FillVoid`, which turns black every pixel of the current viewport and portal stencil level
that still has the depth clear's far value, the way Software draws what the level doesn't cover. Opaque geometry
keeps its color (`void-fill`), a depth-only (Invisible) surface, standing in for a sky plane or wall, keeps what was
drawn under it (`void-claim`), translucent geometry drawn afterwards blends with black over the void and with the sky over
the claim (`void-translucent`), the fill writes no depth, so a farther surface still shows over the void and is still
hidden by the claim (`void-depth`), the fill stays inside a split-screen viewport although the depth clear covers the
whole target (`void-viewport`), and inside a portal only the portal's pixels are filled (`void-portal`). Which surfaces
claim the sky is decided by `hw_main.c` (`HWR_RenderSkyClaim`, `HWR_DrawSkyWall`) and is not exercised here.
Custom-shader scenes load an add-on fragment shader that outputs a fixed color, compile it
through the production loader, and draw a quad textured with (200, 40, 16). `custom-shader`
must show the fixed color (64, 128, 191). `custom-shader-clean` must show the built-in color
again after cleaning the shaders. `custom-shader-invalid` loads invalid GLSL, which must log a
built-in fallback and draw the built-in color. `custom-shader-nocustom` sets Ignore custom
shaders, so the custom-color oracle must fail: it's the negative control. They haven't been run
locally, and Xbox results are untested. See [the VibeRant add-on shader notes](../docs/viberant-custom-shaders.md).
Dispatch scenes run last, after the model and sky scenes, and replace only the fragment stage, so
the built-in vertex stage places the geometry. `custom-none` compiles with nothing loaded and
draws the built-in color. A fragment for
`SHADER_FLOOR` must show (64, 128, 191) on a polygon (`custom-layout-poly`, with the pixel outside
the quad left alone), on the sky dome (`custom-layout-sky`) and on a model (`custom-layout-model`),
the three layouts. `custom-replace-invalid` replaces the working shader with invalid GLSL, which must draw the
built-in color, and `custom-replace-recover` loads a good one again (191, 128, 64).
`custom-sprite-clip` selects the clipping variant of a sprite replacement. `custom-model-kept`
draws a model with Model Lighting on and only a model replacement, which stays in use, and
`custom-model-lighting` adds a model-lighting replacement, which must take over. The native test injects failures such as pipeline creation failing for one layout and checks
the driver's response. It counts translations, compilations, and pipelines to verify that compiling
with nothing loaded or recompiling without a change does none of that work.
`custom-water-refraction` loads a water fragment that outputs a fixed color with the surface's
alpha and draws it over 64 colored bands at two tics. The result must be that color blended
over the scenery shifted by the production ripple (four rows down, then eight up), which the
unrefracted output differs from by several levels.
Screen-effect scenes (SalCRT and SalCRT Sharp, `screen-effect-off`, `screen-effect`, `screen-effect-fallback` and
`screen-effect-palette`) use stand-in shaders from `screen-effect-fixtures.h`, written with the game's RHI macros but not
the game's CRT shaders, which are game data. A stub `W_ReadShader` serves them through a glsllist, as the driver reads
the game's. A 64×64 frame of four quarters of different colors must come out as its red, half its green and 128 (the
dot pattern's red, read at a coordinate that only a repeating sampler wraps back to it, and the frame's height over 64),
in the right quarter (`screen-effect`); with the effect off or on Sharp Bilinear it is as drawn (`screen-effect-off`).
A second frame builds nothing again, and the palette step's texture is read when Palette Rendering is on
(`screen-effect-palette`). SalCRT Sharp's fragment doesn't translate, so it must present the plain frame and log once
(`screen-effect-fallback`). The native translator test checks the same sources' registers, semantics and constant
offsets and the rejected cases. The game's own shaders, the screen effect's look, and Xbox are untested here.
Screen Scaling scenes (`scaling-integer`, `scaling-1to1`, `scaling-fallback`, and `scaling-effect`) place the same frame of four
colored quarters, through the driver's `PlaceFrame` and a test-only entry point, on screen-sized targets filled with magenta
first. At 128×128, 201×151, 200×200, 400×130, 64×64, 70×64, and 64×130 for Integer (k of 2, 2, 3, 2, 1, 1, and 1) and 101×90, 400×300,
and 64×64 for 1:1, every pixel of the rectangle must be the frame's pixel k times smaller and every other pixel black, with
the rectangle's position worked out by hand (including the odd remainders). Integer and 1:1 on screens the frame doesn't fit
(and Fit) must place nothing. With SalCRT on, the placed pixels are the effect's output. The harness stubs `Present_Frame`, so the swap chain
(its size, buffer states, and render target views) is not exercised, nor is the black border of a real swap chain's
buffers on Xbox.
`scaling-fit` draws Fit as the desktop presenter does, in a swap chain the size of the window: `FitRect`'s rectangle,
scaled with the second, linear-filtered sampler (`k` of 0). The frame has 64 columns shading from red to green and a top
half with less blue than its bottom half, so there is a boundary to blend along both axes. At 100×100, 200×100, 101×200,
130×70, 55×55, 40×30, and 64×64 (a factor of 1.5625, bars at the sides, bars above and below with an odd remainder, 70/64, a frame
scaled down by a little and by more than half, and the frame's own size), the oracle compares every pixel of a magenta-filled target: black outside the
rectangle, worked out by hand, and inside it a bilinear sample of the frame read earlier at each pixel's center, clamped at the
frame's edges. Direct3D filters with fixed-point weights, so a pixel between texels of different colors may be two levels
off and the rest one. Pixels that differ from the nearest texel by more than four levels must exist in each case, so that point sampling fails, except
the last two: at a scale of exactly 1 the filters agree, and at 64/30 no pixel's center falls between the texels of the frame's one
sharp edge (the top and bottom halves), leaving only the gradient, which differs from point sampling by a level or two. The self-test places the red quad's frame at the right rectangle, and requires a rectangle a column
off or a size off to be rejected, as well as a flat frame, which can't tell the filters apart. A screen with no size must place nothing.
Desktop presenter checks (`d3d12-present.cpp`, run by `run-d3d12.ps1` after the scenes) are their own
executable, `d3d12-present.exe`, because the presenter, `d3d_present_win32.cpp`, is the one driver file that must not be
compiled with `_UWP`, and the scenes' executable is. It compiles that file and `viberant_core.cpp`, the device and queue it
presents on, without `_UWP`, against the real engine headers, and runs on WARP with the debug layer (not GPU-based
validation: there is no shader work). Stubs supply the engine services, `cv_scr_scaling`, and what stands in for SDL's window
lookup (`d3d12-present-stubs/SDL.h` and `SDL_syswm.h`, with `SDL_GetWindowWMInfo` defined by the test): it hands the presenter
the `HWND` of a real popup window, created hidden and never shown, whose client area is its size. The driver's `PlaceFrame`
is replaced by a stub that records the placement, target size and source state it is called with, checks the target is a
buffer of the swap chain's size and format, and clears it, so what's checked is the presenter, not the pixels, which the
`scaling-fit` scene covers for the real `PlaceFrame`. The checks, each with the debug layer and `Core_Errors` clean:
taking before the game's window exists succeeds and makes nothing (the driver starts first; the first frame takes it); taking succeeds and makes exactly one child window (visible, disabled, `WS_EX_NOACTIVATE`, `HTTRANSPARENT` for
`WM_NCHITTEST`, 1 for `WM_ERASEBKGND`) as large as the parent's client area, with a swap chain of that size
(`Present_SwapChainBytes`); frames are presented with and without vsync at Fit, Integer and 1:1, and the rectangle and `k`
the presenter asks the driver for are those worked out by hand at 320×200, 500×300, and 160×100 (a 64×48 frame), and for a
640×480 frame larger than the window, which Integer and 1:1 fit; the child and the swap chain follow the parent's client
size, resized once each time; a window with no client area (0×0) places and presents nothing and keeps its swap chain; releasing
destroys the child and the swap chain, twice without harm; a second and a third take work, the first at the window's current
size; a frame the driver can't place (the stub returns false) is logged once and from then on frames are copied to a swap chain
of the frame's size while the child keeps the window's size, until the window is taken again, and a missing placement function
is the same failure; no `Present` failed (read from the perf line, `Present_LogPerf`, and the log); and shutting down leaves
nothing for the debug layer to report and no child. It exits 77 if the debug layer isn't installed, and `run-d3d12.ps1` fails.
Presenting is only observed through the API, not on a display: the window is hidden, so whether DWM
shows the frames, and how the child window behaves over a window with an OpenGL pixel format on real hardware,
aren't tested here. Likewise tearing (`DXGI_PRESENT_ALLOW_TEARING`) is used only if the runner's WARP allows it, and the log says whether it did.
Invisible-geometry scenes run all 100 pairs of blend modes through a depth-only draw: after a
translucent sprite silhouette and an untextured sky wall (both Invisible, depth writing), the
target keeps its color (`blend-invisible`), a farther visible surface is hidden by the depth they
wrote (`blend-invisible-depth`), and a nearer visible surface blends in its own mode again
(`blend-invisible-restore`). `blend-remap-mask` draws water and fog composites with Invisible set,
which must leave the target alone, because the composites disable blending but keep the write mask, and
`blend-remap-restore` draws a fog composite and then an ordinary translucent surface three times,
which must blend over the remapped color each time.
Palette scenes turn Palette Rendering on with a known 64³ lookup table (index 7 only
where red is low and green and blue are high, otherwise 19), a light table and a screen
palette. A colormapped textured polygon must read the light table's color from the screen
(`palette`), and the palette step, read back through a test-only entry point, must
turn that into the screen palette's color for its lookup index (`palette-post`).
`light-table-update` and `light-table-update-post` update a light table between two draws
of one frame, with no readback between: the first must keep the old color and the second
get the new one. `light-table-clear` clears and recreates the table for 96 frames while
recorded draws still use it, and requires descriptors to be reused after their fences.
`screen-palette` changes the screen palette between frames, and `palette-off` checks that
the last step doesn't run with Palette Rendering off. The master palette's creation and
removal run under GPU-based validation, and the `palette:` perf line must report no light
table alive; the fade map scenes below are what read the master palette. Fog remapping with
palette rendering is covered below; water with palette rendering and Xbox colors remain
untested here.
The `surface-probe` scene requests the VibeRant driver's pixel history at 50%,50% (pixel 32,32 of
the 64×64 target), draws three flat quads of different colors, labels one with
`SurfaceProbeSource("wall", 7)` and ends the probe. It checks the logged `begin` pixel, each draw's
`raw=` value (RGBA8 as a little-endian DWORD, alpha `0xFF`, each color channel within one like the
other scenes) in order, `kind=wall source=7` on the labeled draw and `kind=polygon source=-1` on the
others, and the `end draws=3 color_changes=3` line. The screen must still show the last color
afterwards, a repeated request while one is pending must be refused, and a second frame without a
request must neither begin a probe nor log `surface probe:`. The harness stubs presentation
and has no ANGLE or window, so nothing here covers the swap chain or its hand-offs
with ANGLE.
The DRED breadcrumbs logged by a timed-out GPU wait are also unexercised here.

Fog and water scenes run the production capture path with the same tiny rings, so command-list
submissions exercise rebinding and constant lifetimes. Fog draws over known scenery, including
palette remapping through a light table. Water checks ordinary surface sampling and captured-scene
refraction against the fixed-point sine and independent blend math; grouped surfaces must keep their
original captured background while later pieces draw. The `fog-palette` and `water-refraction`
shader mutants (above) must fail their oracles, and capture counters check the grouping under GPU-based validation. Native VibeRant
capture tests mock the texture, copy, binding and constant helpers, checking literal expected bounds (including fractional vertices) and
constant bytes, split views, clipping, failures, resizing, and disjoint water growth. A growing water
capture uses one batched transition round trip around up to four strips; an unchanged grouped
rectangle uses none. `capture-mixed` requires fog and water in the same command list;
`capture-recreate` checks capture replacement after flushing resources still referenced by
recorded draws and after a resize; `capture-skipped` skips two-vertex fans after capture
and checks the next capture/draw, including pending opposite-transition merging. Xbox visual results, render-target decompression cost and performance
remain untested. Water sine creation also checks small-resource alignment under GBV:
the 8192×1 R32_SINT table exceeds sixteen 4 KB tiles despite its 32 KB raw size,
so it uses normal 64 KB placement alignment.
Screen scenes draw a screen of four colored quadrants, copy it, clear the screen and
draw the copy back. `screen-copy` does so with the intermission background, which must
reproduce every quadrant; `final-screen` draws the final screen into a viewport twice
as wide as it is tall, which must show the image with black bars; `screen-flush` flushes the
screen textures and then, for 64 frames, copies, draws and flushes them again while recorded work
still reads them, requiring descriptors to come back after their fences.
Wipe scenes set a known 80×50 mask lump (four byte values, one per quadrant) and wipe a
solid start screen to a solid end screen. `wipe-blend` checks a crossfade and `wipe-mode`
the to-black, to-white and invert modes, each normal and reversed, at four sampled pixels
against the shader's formulas computed in double precision, which also pins the mask's
orientation. `wipe-wiggle` sets Encore's wiggle and compares every pixel of a start screen with
a vertical edge to the edge's per-row shift. `wipe-fallback` makes the mask lump missing,
which leaves the two-pass wipe: the end screen drawn over the start screen by a 2×2 alpha
texture on the second texture unit. `wipe-after` checks that a draw after a wipe, and a
mask of another size, still work, since the wipe passes end by resetting every binding.
`postimg-identity` redraws the saved screen with no distortion, which must reproduce it,
and `postimg-shift` with the water's sway, checking the pixels either side of the edge in
every row against the sine. The grid argument of `PostImgRedraw` is ignored,
so a shifted grid doesn't shift anything; the sway is what moves pixels.
Fade map scenes give the master palette known colors and a table of three rows (identity,
index 7 to 40, then 7 to 41 and 19 to 43). `fade-map` and `fade-map-row` check the strength's row,
`fade-map-clamp` a strength past the last row, `fade-map-remake` the same table id with four
rows, `fade-map-off` that nothing is drawn (and false is returned) without Palette
Rendering, `fade-map-after` that a draw after a fade map is unaffected, and `fade-map-reuse`
replaces tables for 64 frames while recorded work reads them. `resize-screen` and
`resize-fade-map` switch the screen to 640×400 and back, which remakes the screen
textures and the fade map's copy of the screen, under GPU-based validation.
The inversion oracle caught the upstream `PF_Invert`/`PF_Occlude` bit collision;
`PF_Invert` now uses its own blend bit, so it survives the blend mask. If Graphics Tools is missing, the script retries installation and fails if the
debug layer is still unavailable.

Reinitialization remains unsupported because `g_shutdown` is terminal. The tests
leave that lifecycle intact and do not cover Xbox rendering or performance.

## Frame comparison between renderers

`tests/frame-compare/` plays the same staff ghosts in two builds or renderers with the game's data,
and compares screenshots pixel by pixel at the same game tics. The sides can use
VibeRant D3D under Wine, a Vulkan build, or Legacy GL. The engine's part is the
`-shottics 70,210,350` capture mode (one frame per tic, no interpolation, a screenshot named
`<MAP>_<tic>.png`, quit after the last one; `-shotghost <staff ghost>` starts the replay), whose tic
list parsing has the native test `frame_capture`; run the Python runner, comparer, and report with
`uv run`. The test needs real game data and a window. The Tests workflow skips it. Map sweep
("Automated map sweeps" below) uses the same capture mode on hosted runners. See
[frame-compare/README.md](frame-compare/README.md) for the commands, the sides it takes (a native binary or
a Windows build under Wine, each with its renderer's arguments), the default replays, and how to read the report.

## Vulkan driver harness (Linux)

Run `viberant-driver.cpp` against the Vulkan backend to check the same driver
scenes as WARP
(`src/hardware/r_viberant/vulkan`, [`docs/vulkan-backend.md`](../docs/vulkan-backend.md)):
the production driver, vk12, and the runtime shader translator are built into a
headless executable (`tests/vulkan-driver/CMakeLists.txt`) that needs no window,
SDL library, game assets, or game process. From the repository root, with CMake, a
C++17 compiler, Git, the Vulkan loader, a Vulkan device, and
`VK_LAYER_KHRONOS_validation` installed:

```sh
tests/run-vulkan.sh
```

The script builds (at most three jobs; `RR_VULKAN_BUILD` overrides the build
directory, `build/vulkan-tests` by default), runs the scenes, and then the negative
controls. The first configuration fetches the production pins of glslang,
SPIRV-Cross, Vulkan-Headers, volk, and DirectX-Headers, and builds glslang, which
takes several minutes.

The device is a CPU implementation, normally lavapipe (Mesa's software Vulkan
driver; `mesa-vulkan-drivers`): the harness asks vk12 for a CPU device, the
counterpart of forcing WARP, and fails if there is none. The `vulkan` CI job installs `mesa-vulkan-drivers`,
`vulkan-validationlayers`, and `libvulkan1` on `ubuntu-24.04` and runs the script.
To use a hardware device instead (for example, the machine's own GPU, with a
Vulkan SDK's validation layers):

```sh
sdk="$HOME/.cache/rr-linux/vulkan-sdk/1.4.363.1/x86_64"
RR_VULKAN_HARDWARE=1 \
VK_ADD_LAYER_PATH="$sdk/share/vulkan/explicit_layer.d" \
LD_LIBRARY_PATH="$sdk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
tests/run-vulkan.sh
```

The production driver entry points run WARP's scene registry, oracle self-test,
pixel comparisons (RGB tolerance 1), and capture, ring, and lifetime counters
against the same expected colors. A scene that is never reached, or reached but missing from the registry,
fails the run, as it does on WARP. Where the two runs differ:

- **Validation** replaces the Direct3D debug layer and GPU-based validation. The
  harness requires `VK_LAYER_KHRONOS_validation` (it fails if the log doesn't say
  "validation on"), every validation error fails the run at the next check, and
  `rr_vk12::ValidationErrors()` counts them for the program's life, so the errors a
  device's teardown reports are counted too, whatever the log's limit of 200
  messages. `Core_Errors` must stay zero, as on WARP. The debug-layer message
  IDs the WARP run ignores or requires have no Vulkan counterpart and aren't used.
- **Waits** are scaled by 20 on a CPU device (`Core_ScaleWaitsForTest`), so that the
  driver's 500 ms wait for a readback is ten seconds. On a GitHub runner (4 vCPUs,
  Mesa 25.2.8, LLVM 20.1.2) lavapipe's first readback of the run outlasted 500 ms in
  two runs (the driver had logged only its first prewarmed pipeline), so the oracle
  self-test read an unwritten pixel; the same Mesa, LLVM, and validation layer
  versions never took longer than 101 ms on a development machine, on one core or
  four, and the slowest of a passing CI run's 853 readbacks took 252 ms. The
  cause of the first stall (compiling or loading LLVM on a cold machine, while the
  prewarm worker does the same) wasn't isolated. A hardware device
  (`RR_VULKAN_HARDWARE`) keeps the waits production gives it, and the Direct3D run
  is unchanged.
- **Negative controls** (`vulkan-controls.py`) are the code-under-test ones of the
  WARP run: add-on shaders turned off, and the five shader defects of
  `run-d3d12.ps1` (`water-refraction`, `fog-palette`, `brightmap-palette`,
  `surface-light`, `surface-light-semibright`) injected into `shaders.hlsl` and
  compiled to SPIR-V with the production flags. Each runs as its own process and
  must fail through its named pixel oracle (`NEGATIVE_ORACLE_REJECTED`) within 120
  seconds. The production shaders are rebuilt afterwards.
- **Presentation** isn't exercised: the headless presenter stub is the one WARP's
  `viberant-driver` uses, and the Vulkan swap chain (`vk_present.cpp`) has no test
  here. The separate Windows presenter executable is specific to `run-d3d12.ps1`.
- **Water, grouped** (`water-group`) starts from a green of 200 on Vulkan, where
  the WARP run uses 120. The scene draws water with an alpha of 1/255 over a uniform
  capture of the screen twice, so each channel is scaled by 254/255 and rounded
  twice. AMD's Vulkan driver (RADV, Mesa 26.2 on a Vega 10) exports 8-bit colors
  through 16-bit floats rounded toward zero, so a result within about an eighth of a
  level above a rounding boundary lands one level lower. A green of 120 gives
  119.53, which should round to 120 but gives 119, and the second pass takes that
  119 (118.53) to 118: two levels from the 120 that the scene expects (and WARP
  gives), past the tolerance of 1. Sweeping a uniform background from 0 to 255
  through one water draw gives, for all 256 values, exactly what rounding the product
  toward zero in half precision and then to the nearest level predicts, and 15 of
  them (113 to 127) differ from exact rounding. The ripple's dependence on the
  reciprocal of `SV_Position.w` plays no part: the background is uniform, so every
  offset samples the same color. WARP and lavapipe round to nearest. Rather than
  accept two answers, the Vulkan run starts from a green whose results can't be taken
  below a boundary: 200 gives 199.22 and then 198.22, and the unchanged red of 80
  gives 79.69, 0.19 of a level above a boundary, which is more than the truncation
  takes away at that size (0.06). Every device then agrees on one expected value,
  computed by the scene's own per-pass formula, which for the Direct3D run's 120 is
  the color it always expected.

## Metal driver harness (macOS)

Run `viberant-driver.cpp` against the Metal backend to check the same driver
scenes as WARP and Vulkan
(`src/hardware/r_viberant/metal`, [`docs/metal-backend.md`](../docs/metal-backend.md)):
the production driver, mtl12, and the runtime shader translator are built into a
headless executable (`tests/metal-driver/CMakeLists.txt`) that needs no window, SDL
library, game assets, or game process. (The game's macOS build has the backend too,
with a presenter: the `macos` job builds it.) On a Mac with Xcode's
command-line tools, CMake, and Git, from the repository root:

```sh
tests/run-metal.sh
```

The script builds (at most three jobs; `RR_METAL_BUILD` overrides the build
directory, `build/metal-tests` by default, and `RR_METAL_CMAKE_ARGS` adds
arguments to the configuration), runs the scenes, and then the negative controls.
The first configuration fetches the production pins of glslang, SPIRV-Cross, and
DirectX-Headers, and builds glslang and SPIRV-Cross with its Metal target.

It passes on an Apple M4 Pro (macOS 27) and on an Intel Iris Plus Graphics 645
(macOS 15) as it does on the runner, whose GPU is a virtual one.

Metal code can't be built or run off macOS, so on other systems the way to run
this is the `metal` CI job, on `macos-15` (arm64). GitHub's runner has a Metal
device, "Apple Paravirtual device": the virtual machine's GPU, which passes
commands to the host's. Metal has no CPU implementation, so there is no
counterpart of WARP or lavapipe, and the test ignores `Core_ForceWarp`. The job
caches the build of the shader tools by runner image and their pins, and takes
a little over a minute with the cache; building the tools first adds about a
minute and a half.

The production driver entry points run the same scene registry, oracle self-test,
pixel comparisons (RGB tolerance 1), and capture, ring, and lifetime counters
against the same expected colors. No scene is skipped or given another expected color for Metal;
`water-group` starts from the green the Vulkan run starts from. Where the runs
differ:

- **Validation** is Metal's own, turned on from outside the program: the script
  sets `MTL_DEBUG_LAYER=1` (API validation) and `MTL_SHADER_VALIDATION=1`, and the
  test fails unless mtl12's device line says both are on, which it reads off the
  classes Metal wrapped the device in (`MTLDebugDevice`, and `MTLGPUDebugDevice`
  or, on the runner's GPU, `MTLLegacySVDevice`). A failure of API validation stops
  the program where it happens (an abort, exit status 134), which fails the script,
  and the script's `MTL_DEBUG_LAYER_WARNING_MODE=assert` makes the debug layer's
  warnings (a state set twice, a buffer bound and never used) do the same. mtl12 logs and counts shader validation errors from the completed command
  buffer. A nonzero `rr_mtl12::ValidationErrors()` count fails the run at the
  next check, as does a command buffer failure for any other reason.
  `Core_Errors` must stay zero, as on WARP. Both kinds were tried once on the
  runner with mtl12 broken on purpose (not kept in the tree): a scissor rectangle
  larger than its target stopped the program in `setScissorRect:`, and textures
  never given to the encoder made the first command buffer come back with "Null
  texture access executing fragment function", which the next check turned into
  "Metal validation error". Without the two variables the test refuses to run.
- **Waits** are scaled by 20, as on lavapipe, because the runner's GPU is shared
  and virtual. They haven't been needed: with `RR_METAL_PRODUCTION_WAITS=1`, which
  keeps the waits production gives the GPU, the run passed on the runner too, and
  the longest of its 2,356 fence waits took 23 ms; the longest wait of five runs
  in a row with the scaled waits was 88 ms, against production's 500.
- **Negative controls** (`metal-controls.py`) are the six of the Vulkan run: add-on
  shaders turned off, and the five shader defects injected into `shaders.hlsl`,
  compiled to SPIR-V with the production flags, and translated by mtl12. Each runs
  as its own process and must fail through its named pixel oracle
  (`NEGATIVE_ORACLE_REJECTED`) within 120 seconds. The production shaders are
  rebuilt afterwards.
- **The presenter's hooks** are checked after the scenes, outside the registry
  (the other backends have no counterpart): a texture like a drawable's is wrapped
  with `rr_mtl12::WrapTexture`, cleared through a render target view, copied to a
  readback buffer, and compared; then a drawable of a `CAMetalLayer` that is on no
  window is wrapped, cleared, and presented with `PresentWithNextSubmit`, and its
  submission must complete without a validation error. `metal-objects.mm` makes
  the texture and the layer, which C++ can't. If the layer gives no drawable, the
  test says so in capitals and goes on. What a window shows is not tested here: the
  presenter (`metal/mtl_present.mm`) is part of the game, not of this executable.
- **A failed command buffer** gets four runs of its own before the negative
  controls (`metal-controls.py`, `metal-driver --metal-command-buffer-error
  <code>`), since nothing goes on after one. Nothing here can make Metal fail a
  command buffer, so after one frame that works, mtl12 is told to treat the next
  submission's as failed with a `MTLCommandBufferError` code
  (`FailNextSubmissionForTest`): a timeout (2), a page fault (3), out of memory
  (8), and the device removed (11). The wait for that submission must fail, the
  fence must read as `UINT64_MAX`, the device must say it was removed with the
  reason that code stands for, the log must have the failure, and the frame that
  follows must stop the game: the driver calls `I_Error` with the reason, which
  exits with 1, and the script requires that exit, the run's
  `METAL_FAILURE_REACHED_DRIVER` line, and the error's text. With mtl12 as it was
  before (only the device removed counted; not kept in the tree) the run for a
  timeout failed with "the wait for its fence succeeded".
- **Null views** are checked after the scenes, outside the registry: mtl12 is
  told that the texture of the next null view of a new kind can't be set up
  (`FailNextNullViewForTest`), and a null view of a kind the driver makes none of
  must then leave no texture behind, the next one of that kind must make it, and a
  third must reuse it. A fifth failed-command-buffer run (`--metal-command-buffer-error
  2 null-view`) fails the command buffer that writes such a texture, which mtl12
  submits by itself, and requires the same as the other four. Both were tried
  against mtl12 as it was (not kept in the tree): keeping the texture failed the
  first, and committing its command buffer outside the submissions failed the
  second with "the null view's command buffer wasn't the device's to fail".
- **The sprite shader's pole** is checked with the add-on shader scenes, outside
  the registry: the clipping hack pulls a sprite vertex's clip z in by `80 / z`,
  which was infinite at a z of exactly zero. 49 quads are drawn at the 49 floats
  around the depth where the driver's projection gives zero (whichever way a GPU
  rounds, some should land on it), nothing may show, and validation must stay
  clean. Only the shader validation of Apple's own GPUs reports an infinity that a
  vertex function puts out: on an M4 Pro the check failed with "INF or NAN
  detected in interpolant" before the shader's fix and passes with it. On the
  runner's virtual GPU and on Intel's it can only check that nothing is drawn.
- **Autorelease pools.** The script runs the test with
  `OBJC_DEBUG_MISSING_POOLS=YES`, which has the Objective-C runtime report every
  object autoreleased with no pool in place, by thread, and fails if a report names
  the test's own thread (the test prints which that is). It found two in the
  test's own helper, which released a texture and a drawable outside a pool. It is
  a weak check of mtl12, though: under validation Metal frees the driver's
  resources on threads of its own, so the place where the driver's thread did
  autorelease without a pool (a resource's destructor) passes here with the pool
  taken out. The game without validation is where that shows:
  `capture.py hardware`'s `autorelease` scene ("On a Mac", below). Metal's own
  threads report tens of thousands under validation, which the script counts and
  leaves alone.
- **The shader cache** is checked after the add-on shader scenes, outside the
  registry. Sixteen add-on shaders are each compiled, drawn with (the
  pixel is checked), and cleaned. Once the frames that used them finish,
  mtl12's cache must hold as many compiled functions as before
  (`rr_mtl12::CountsForTest`). With the pruning taken out of mtl12 (not kept in
  the tree) the count went from 42 to 58 and the run failed.
- **Not exercised**: the paths of mtl12 that the scenes don't reach, among them a
  view of fewer mips than its texture, buffer-to-buffer copies and timestamp
  queries (only the UWP presenter uses them), and a lost device.

## Metal frames (the game on a macOS runner)

`.github/workflows/metal-frames.yml` checks that the macOS game captures frames
and presents them with VibeRant Metal. The fork has no development Mac, so the
workflow uses GitHub's `macos-15` runners (Apple silicon with the virtual GPU
"Apple Paravirtual device"). It takes about three runner-hours and runs only on
request. From Actions, select Metal frames → Run workflow once the workflow is
on the default branch, or push a commit to `frames/<anything>` and delete the
branch afterward.

- The `build` job builds the game as the `macos` job of `tests.yml` does (with
  ccache between runs), uploads the app, and fetches the official assets of Ring
  Racers v2.4 (750 MB, from the release's page) into a cache. The download is
  checked against a SHA-256 the workflow pins (`RR_ASSETS_SHA256`) before it is
  unpacked, and the cache's key carries that hash's first digits, so another file
  under the same name fails the job instead of being kept for every later run.
  The workflow passes form inputs (shards, ghosts, and level times) to the scripts
  through environment variables, not as part of the scripts' text.
- The `sweep` jobs (five side by side by default, about 35 minutes each) play the
  staff ghosts of `tests/metal-frames/ghosts.txt`, the first one of each of the 213
  maps, in the frame capture mode (`-shotghost`, `-shottics 70,350,700,1400,2100`;
  [frame-compare/README.md](frame-compare/README.md) describes the mode), one game
  per ghost, and upload the frames and each run's log as `metal-frames-<n>`.
- The `scenes` job runs what the ghosts don't reach and uploads `metal-scenes`:
  screenshots the game takes itself and pictures of the screen (`screencapture`),
  with screen captures timed to the log. The scenes cover
  startup without naming a renderer; the title screen and a menu, with keys
  sent through the system (CoreGraphics events from `osascript`, which reach whatever
  window has the keyboard); quitting through that menu (`menu-quit`: the same keys
  and then yes to Exit Program's question, with a command line that would only end
  the game after the run's two minutes are up); 3D models on and off; changing the
  renderer while a replay plays, starting in VibeRant Metal and starting in Software,
  in a window and in fullscreen (`fullscreen-switch`, `fullscreen-switch-software`,
  where each of the two windows that trade places is in a Space of its own, and
  `summary.json` has the presenter's lines about them in order); the three
  Screen Scaling modes in fullscreen with a 320x200 frame; `vid_wait`;
  `-mtldebug`; and `blind`, where `-mtlblind` has the presenter take its window for
  out of sight although it is on the runner's screen: at least ten frames must be
  presented for every second of the replay all the same (the log counts them), the
  layer must never be without a drawable, and two pictures of the middle of the
  screen taken two seconds apart must not be the same file.

`tests/metal-frames/capture.py` (Python's standard library only) runs the tests, including locally ("On a Mac", below). Use `capture.py sweep --game <the binary in the .app>
--data <game data> --out results [--only AERIAL,MARBLE] [--shard 0/5]`, or
`capture.py scenes ...`.
Each run gets a fresh home directory, `MTL_DEBUG_LAYER=1`, and
`MTL_SHADER_VALIDATION=1`. A run fails, and with it the job, if the game doesn't exit
with status 0 before the timeout (a game that stops at its error dialog is killed after five seconds),
if the log doesn't say that the backend is Metal with both kinds of validation on, if
a sweep writes no screenshots, omits its capture summary, or writes a different
number of files than the summary reports, if the presenter didn't present
the frames it was given (below), if the game's OpenGL window wasn't
still hidden when the game quit with VibeRant Metal (the presenter's last line says
what SDL says of it), if the log includes a presenter line but lacks confirmation that the Metal layer
has its window's color space, or if the log has a validation
message, a failed command buffer, a "not implemented" line, a driver error,
a GPU wait timeout, or a fallback to Software. `summary.json` in each artifact has every run's result.

A sweep reads frames from the driver before presentation. Window checks use
presenter logs and drawable readback.

- *That frames were presented.* The presenter counts, in its last line of the log,
  the frames it presented, the frames it didn't because the system called the window
  out of sight, and the frames the layer had no drawable for. A run fails if none was
  presented, and, since the window is expected to be on screen, if more than twenty
  frames and more than a twentieth of them weren't. (A new window doesn't count as
  visible for its first frames: runs on the runners skipped at most six.) This holds
  for sweeps too, which used to print the count and pass whatever it was. Behind a
  locked screen, or with several games' windows on top of each other, the game needs
  `-mtlunseen`, and the failure says so. Exceptions are `capture.py hardware`'s
  `speed-metal` on a Mac whose screen is locked, which is the game as it runs there,
  and the `blind` scenes.
- *That a drawable holds the frame* (`-mtlcheck`). The presenter reads a window's
  first three drawables back, and every sixtieth after, with the frame it was given,
  and compares them (`metal/mtl_present_check.h`): the frame must be at the rectangle
  Screen Scaling placed it at, pixel for pixel where it is at its own size and by the
  mean colors of 8 by 8 blocks where it is scaled, and the rest of the drawable must be
  black. A drawable that differs fails the run, as do fewer than three compared. The
  scenes that have it are the three Screen Scaling ones, `default-title`, and
  `switch-renderer` on the runner, and `fullscreen`, `fullscreen-no-space`,
  `video-mode`, and `metal-software-metal` on a Mac; a sweep has it when the game is
  given `-mtlcheck` after `--`. Readback requires turning the layer's `framebufferOnly` off. Normal play keeps
  it on, as do the runner's sweep and the other scenes.
- *Not checked: that the display showed it.* An unattended run verifies only that "the frame is in the drawable that was
  presented". Inspect the runner's `scenes` screen captures by hand. The tests take
  none on a Mac over SSH.

`tests/metal-frames/test_capture.py` (the test `metal_capture_judging`, which runs
with the native tests) feeds `capture.py` logs made from the presenter's own lines. It checks passing
logs and one log for each failure reason, which must fail only for that reason.

To check the images, compare frames from the same game logic with another
renderer, such as VibeRant Vulkan on a PC (the same ghosts and level times with
the Linux build and `-vulkan`).

```sh
gh run download <run id> -R ZebulanStanphill/RingRacers -p 'metal-frames-*' -D metal
mkdir metal-all && mv metal/*/frames/*.png metal-all/
uv run tests/metal-frames/compare.py metal-all <the other frames> comparison
```

`compare.py` counts, per frame, the pixels that differ, those more than one level of a
channel apart, and those that differ beyond texel edges (neither frame has the pixel's
color within a pixel of it), prints the medians and the frames that stand out, and
writes side-by-side sheets of the latter. One level on a blended surface and the other
texel on a texel edge are the differences two GPUs have; `docs/metal-backend.md`
("What was tested, and what wasn't") has the figures of the first such comparison and
what each of its outliers was.

The runners' display is 1024x768, so the game's 1280x720 window doesn't fit it: the
system cuts the window to the display's height, and the frame is fitted into what is
left, which the pictures of the screen show. The capture mode's screenshots are read
back from the driver and are 1280x720 regardless.

## On a Mac

Run the driver test and the game on a Mac to check a real GPU and display. `tests/run-metal.sh` needs CMake and Apple's command line tools. The game needs SDL2, libpng, and
Opus besides (built from source into a prefix of their own they need no Homebrew: `-DCMAKE_PREFIX_PATH=<prefix>` and
`PKG_CONFIG_PATH=<prefix>/lib/pkgconfig`), and the official assets unpacked somewhere. Then:

```sh
game=build/bin/ringracers_*.app/Contents/MacOS/ringracers_*
python3 tests/metal-frames/capture.py sweep --game $game --data <assets> --out sweep --idle 180 -- -mtlunseen -mtlcheck
python3 tests/metal-frames/capture.py hardware --game $game --data <assets> --out hardware --idle 180
```

`--idle 180` starts each game only once nobody has touched the Mac's keyboard or mouse for three minutes: the game
opens a window on the Mac's screen. `--shard K/N` splits the sweep, and several shards can run side by side, each
with its own `--out`, as far as the GPU keeps up: four at once were no load for an M4 Pro, and three at once under
validation put an Intel Iris Plus 645 more than half a second behind, which is where the driver stops waiting for
it (a screenshot it gives up on is noise, and the run fails with "the GPU fell behind"). A Mac nobody sits at usually has its screen locked. To a
window the system calls out of sight, VibeRant Metal presents only while it can expect the layer to have a drawable
free (`docs/metal-backend.md`, "The window"), which behind these two Macs' locked screens was every frame, at the
system's pace. `-mtlunseen` makes it present whatever the system says, as the sweep should, since a sweep requires
its frames to have been presented. `-mtlcheck` has the presenter read drawables back and compare them with the frames
it placed in them ("Metal frames", above, has what the two do and don't show). The frames the sweep collects are read
back from the driver either way.

`capture.py hardware` checks a Mac with a display using game logs. It works on a locked screen and needs no
screen-recording or accessibility permission because it takes no screen captures and sends no keys. Each scene runs
the game once or twice and checks the sweep criteria plus the scene's own.

- `speed-metal`, `speed-software`, `speed-legacy-gl`: a replay in the capture mode, which draws one frame per tic
  of game logic as fast as it can, with `vid_wait` off and without Metal's validation; the time per frame is the
  time between the frames captured at level times 350 and 1400, divided by 1,050. VibeRant Metal runs here as the
  game would on that Mac, without `-mtlunseen`: behind a locked screen its frames are presented at the system's
  pace for a window nobody sees, so the time is that pace and not the renderer's, and the line says how long the
  layer took to give a drawable.
- `vsync-on`, `vsync-off`: the same with `-mtlunseen` and `vid_wait` on and off. On a screen that can be seen, on
  should take a refresh of the display per frame. To a window behind a locked screen the system hands drawables
  back at a pace of its own either way, so there the two only show that presenting works.
- `blind`: the replay with `-mtlblind`, which has the presenter act as if the system had called its window out of
  sight. At least ten frames must be presented for every second all the same (each while a drawable is surely free),
  and the layer must never be without a drawable. Behind a locked screen the system takes the frames
  too, and nobody sees them; the line says that the screen is locked.
- `autorelease`: the replay with `OBJC_DEBUG_MISSING_POOLS=YES`; the driver's thread, which mtl12 names in the log
  when that variable is set, must have no report of an object autoreleased without a pool
  (`docs/metal-backend.md`, "Autorelease pools").
- `fullscreen`: started on the whole screen as a player starts it, then `fullscreen No` and `fullscreen Yes`; the
  presenter's drawables must go from the display's size to the window's and back. The game's fullscreen is a Space
  of its own, which the system doesn't make while the screen is locked: there the game stays in its window, so the
  scenes that are about Spaces aren't run behind a locked screen, and the mode says so ("not run"). `fullscreen-no-space`
  is the same with SDL's hint `SDL_VIDEO_MAC_FULLSCREEN_SPACES=0`, where the window covers the screen as it is,
  locked or not.
- `fullscreen-switch`, `fullscreen-switch-software`: the renderer changed in fullscreen, from VibeRant Metal to
  Software and back, and from Software to VibeRant Metal and back. Without `-mtlunseen`, so that a Metal window that
  ends up on a Space that isn't showing is found out by the frames it doesn't get. Not run behind a locked screen.
- `video-mode`: `vid_mode` to 800x600 and back to 1280x720; frames and drawables must follow.
- `metal-software-metal`, `software-metal-software`, `legacy-gl-software-legacy-gl`: the renderer changed while a
  replay plays, there and back, with a screenshot at each stop.
- `metal-then-legacy-gl`: between the two hardware renderers the setting takes effect at the next start, so the
  first game must go on with VibeRant Metal and the second, started without naming a renderer, must be Legacy GL's.

Results for a Mac mini with an M4 Pro and a MacBook Pro with an Intel Iris Plus 645 are in
`docs/metal-backend.md` ("What was tested, and what wasn't"). To check what appears on screen, inspect it directly or
run `capture.py scenes` on an unlocked Mac with terminal permission to record the screen and send keys.

## CI and adding cases

`.github/workflows/tests.yml` runs this suite with ASan and UBSan (the
`regressions` job) on every pushed commit and manual workflow dispatch. Fork pull
requests run on `pull_request`; same-repository PR events skip the jobs because
push already covers those commits, including `master` and branches without a PR.
The native job caches the pinned glslang/SPIRV-Cross build and ZDBSP executable
by runner image, pins, and build definitions. A hit keeps FetchContent disconnected
and skips the ZDBSP build; a miss fetches and builds them normally.
The Windows `warp` job, which compiles the translated add-on shader fixtures and runs
the Direct3D 12 WARP regressions, depends on it passing. CTest's JUnit report and
detailed run log are uploaded as `regression-results`, including when a test fails.
The `vulkan` and `metal` jobs run the driver test on those backends (see the two
harness sections above); the `metal` job caches its glslang and SPIRV-Cross build by
runner image, pins, and the harness's build file, and a hit keeps FetchContent
disconnected.
The `linux` and `macos` jobs build the game with the `ninja-release` preset and check
`compile_commands.json`: the Linux build must have the driver with only its Vulkan backend
(`HAVE_VIBERANT` and `HAVE_VIBERANT_VULKAN`, no `HAVE_VIBERANT_D3D`), and the macOS build must have the driver
with only its Metal backend (`HAVE_VIBERANT` and `HAVE_VIBERANT_METAL`, without `HAVE_VIBERANT_VULKAN` or
`HAVE_VIBERANT_D3D`). The `macos` job also checks that the Metal backend's
Objective-C++ files and the presenter are compiled with `-fobjc-arc`, which they
rely on to keep Metal's objects alive, and uploads the app as `macos-app` (an
archive of the unsigned `.app` for Apple silicon; it loads Homebrew's SDL2, libpng,
and Opus, and looks for the game's data in the directory it is started from).
Nothing in this workflow runs the macOS game. The `windows` job builds the ordinary (not UWP) Windows desktop game
in its default configuration, which has the driver beside OpenGL (`SRB2_CONFIG_VIBERANT_D3D` is on by
default for MSVC and clang-cl): it checks that `compile_commands.json` has `HAVE_VIBERANT` and compiles
`d3d_present_win32.cpp`, the desktop presenter, and not `d3d_present_uwp.cpp`, UWP's. It builds with
the `ninja-x64_windows_vcpkg-release` preset, `clang-cl`
from Visual Studio, and a full vcpkg clone (`vcpkg.json` pins a `builtin-baseline`), with
vcpkg's binary cache stored by runner image, triplet, and the hash of `vcpkg.json` and
the overlay ports. `fxc`, which compiles the driver's shaders, comes from the developer shell
(it is on `PATH` and in `WindowsSdkVerBinPath`, which CMake searches), whose environment
the job exports to later steps. The first step fails if it cannot find `fxc`.
It uploads the executable and adjacent DLLs as
`windows-desktop`, a game build without assets for testing, which offers Software, VibeRant D3D, VibeRant Vulkan, and Legacy GL. The job compiles and links the game without running it or testing its display output.

When fixing a bug, add the smallest reproducible input and an assertion about its
observable result. Test the relevant platform variants and important boundaries.
Check that the new case fails against the pre-fix implementation, then passes
with the fix. When an oracle needs a proof that it can fail, feed it a deliberately
wrong input in the same executable and assert the specific mismatch; do not add a
second executable or a `WILL_FAIL` test, which passes on any failure (a sanitizer
abort, a stale source anchor, a crash). Avoid tests that only assert a source
spelling or duplicate the implementation. Keep randomized cases seeded and retain failing seeds as cases.
For a new test group, put its stubs and cases in `templates/`, extract its production code
in `generate.py`, and register its executable in `CMakeLists.txt`. Register extracted production and reference source files as configure dependencies too, so editing Software's ripple calculation regenerates its water-refraction oracle.

- **Water refraction:** extract Software's production fixed-point ripple
  calculation and sine table, compare 262,144 offsets (distances both on and off
  multiples of 1/8, so the shader's `floor` calls matter), and exercise 8,640 shader
  composites across blend modes, alpha values, distances, times and split-view
  edges. `water_capture_viberant` extracts projected bounds from
  `r_viberant/viberant_captures.inc` and checks bounded copies, disjoint rectangle
  growth, grouping, allocation failures, resize, and clipped faces. Its expected bounds
  (including fractional vertices), constant bytes, scene and sine texture bindings
  are literal values, and the growth strips must cover exactly the union of the
  pieces' bounds. Engine-side water-plane continuation and transparent-node dispatch
  checks cover slope/layer changes and wall/non-ripple interruptions. Direct3D 12
  WARP checks the shipped blend/capture path and rejects a reciprocal-depth water
  shader with the `water-refraction` oracle. Xbox GPU performance needs device testing.

- **Sky plane claims:** `sky_claim` extracts the VibeRant gate from `HWR_Subsector`.
  Check floors from above and ceilings from below, rejection from the far side
  and at equality, non-sky flats, both planes together, and the validcount guard.
  Cull heights represent the plane at the camera's x,y, independently of the
  submitted local heights (including slopes). The old unconditional claims fail.
  `sky_claim_both` also checks that with OpenGL as the driver nothing is claimed,
  for every combination of flats and camera heights.
  Software creates sky visplanes from either side, but from the far side only
  fills beyond marking seg edges; hardware's sky walls reproduce that area.
  Claiming the plane itself hid the lower skybox buildings on prison map 157
  when the Xbox chase camera dipped below sky floors. This test checks claim
  submission, not rendered pixels or Xbox output.

- **Sky dome reuse:** `sky_offsets` also extracts `HWR_CanReuseSkyDome`, accepts identical dimensions and offsets,
  and rejects missing vertices or loops, a pending rebuild, different rows or columns, different dimensions, invalid
  saved offsets, and changed horizontal or vertical offsets. Ten copies each omit one guard, and each must fail
  the same predicate checks. It also builds the full 1,168-vertex dome buffer across both hemispheres (caps and
  strips) to verify byte-identical vertices for matching dimensions and offsets and distinct buffers when any
  guarded input changes. Texture-only changes retain the already uploaded geometry in both hardware backends.
- **Sky patch offsets:** Software's production `R_SetupSkyDraw` supplies the reference horizon and column offsets. Check the hardware offset helper and dome vertices for both hemispheres, signed offsets and odd/even texture heights; include Water Palace's actual `WPZSKY1` header (512×224, left 0, top 16), whose horizon is row 128. These tests verify alignment. They do not verify background visibility through water.

- **Untextured step flat bleeding:** `flat_bleed` runs the production VibeRant decision,
  UV and draw helpers. Cover the Green Hills Zone linedef 757 slope-rounding sliver,
  textured steps, reversed/equal heights, either sky flat, camera visibility (including
  equality), polyobjects, mirrored ceilings, and steps at only one endpoint. Compare
  288 flat/texture/patch/PNG UV cases with a separate SETUP3DVERT model, including
  negative map coordinates, scrolling, and rotation. Submission stubs check exact
  front-plane edges, degenerate endpoints, back-flat binding, paired UVs, ordinary,
  absolute, transferred and light-list lighting, midpoint plane height, slope-light
  inputs, shader flags, and probe attribution. Visibility and step-direction mutations
  must fail. The title replay stubs these draws because it records walls and does not
  model camera height. These tests check geometry submission, not rendered pixels;
  D3D12 compilation belongs to Windows CI and Xbox visuals remain untested.

- **Slope shading:** `slope_light` runs the production `HWR_CalcSlopeLight` and
  the statement in `HWR_RenderPlane` that calls it (cut out of the source by
  `generate.py`, so the test breaks if its expression changes), and `flat_bleed`
  checks the call in `HWR_DrawFlatBleed`. It checks Software's rule: a slope's
  offset is added for a surface that faces up, subtracted for one that faces down
  under directional lighting (and added for it without), left alone where the
  sector gives no offset or there is no slope or sector, and clamped to 0 and 255
  in both directions. A sector's floor must face up, its ceiling down, a 3D floor's
  top (its control sector's ceiling) up, and its bottom down, and a flat bleeding
  across a step passes whether it is a floor or a ceiling. Prevents the far side of
  Balloon Park's funnel, made of 3D floor tops under a light contrast of 48, being
  navy instead of light blue. These tests check the light level asked for, not
  rendered pixels.

- **Software's light steps:** upstream gives the hardware renderer a fine light
  offset (`hwLightOffset`, in light levels) where Software has a coarse one
  (`lightOffset`, in light numbers, eight levels each). VibeRant's shaders cut light
  into Software's 32 light numbers, so with VibeRant and shaders the offset must go
  in Software's steps, and `HWR_SoftwareLightSteps` says when. `slope_light` (for
  `HWR_CalcSlopeLight`) and `wall_light_steps` (for `HWR_CalcWallLight`) run the
  production functions on both paths. With OpenGL, or VibeRant without shaders (off
  or not available), they keep the fine rule: `P_ApplyLightOffsetFine` is asked
  about the light level, `hwLightOffset` is added, and a disagreeing `lightOffset`
  is ignored. With VibeRant and shaders, `P_ApplyLightOffset` is asked about the
  light number (the level shifted right by three), `lightOffset` is added in eights
  of a level, a slope facing down under directional lighting has it subtracted, the
  result is clamped to 0 and 255, and neither `P_ApplyLightOffsetFine` nor
  `hwLightOffset` is ever used. A missing slope, sector, or seg leaves the light
  alone on both paths. Levels 192 with fine offset -1 and coarse 0 (must stay 192,
  not 191) and 199 with fine +4 and coarse +1 (must be 207, not 203) are fixed
  cases, and levels 0 to 7 and 248 to 255 get no offset on the new path. A loop over
  every level from 0 to 255 and every coarse offset from -6 to 6, with the real
  `P_ApplyLightOffset` range rule (only the sector's lighting model stubbed), checks
  that the result's light number is Software's, `(level >> 3) + offset` cut to 0 to
  31 where the offset applies. These tests check arithmetic, not rendered pixels.

- **Walls Software gives no light offset:** on the same steps path, Software leaves
  some walls without an offset (`R_RenderMaskedSegRange`, `R_RenderThickSideRange`,
  `R_RenderSegLoop`), and the hardware renderer follows it. `wall_light_steps` runs
  the production `HWR_SoftwareSkipsWallOffset` through its whole truth table: a 3D
  floor's side has none when the 3D floor is fog, the light has the fog flag, or the
  colormap is fog; a solid wall has none under any colormap; a middle texture has
  none under a fog colormap; and a missing colormap is never fog. It runs
  `HWR_StepWallLight` and `HWR_SliceWallLight` too: off the steps path the slice's
  light is exactly `HWR_CalcWallLight`'s fine one, whatever sector (or none) it is
  given, and on it none leaves the light as it is while a sector gives the coarse
  offset judged by that sector's lighting model, not the seg's front sector's (the two
  disagree, and both orders are checked). `HWR_FogColormapWallLight` is run with and
  without the steps path, with no colormap, with a fog or plain colormap that is the
  sector's, and with a fog colormap that is another one's. `wall_light_slices` runs
  the production `HWR_SplitWall` and `HWR_DrawWallLightSlice` over every combination
  of a solid wall, a masked or translucent middle texture, a 3D floor's side, and a
  fog 3D floor's side; two lights with no, plain, or fog colormaps, with and without
  the fog flag; and a `FOF_NOSHADE` light between two others. Each piece
  must get the sector `HWR_SplitWall` was given (never the seg's front sector) or
  none, and the light level and eight more where there is one, and a `FOF_NOSHADE`
  light keeps the piece of the light above it. `translucent_wall_light` runs the
  production calls in `HWR_ProcessSeg`: a middle texture without a light list
  (masked, translucent, and tripwire), and a 3D floor's side seen from the front
  sector, take the sector's own light where the colormap is its fog, and the side seen
  from the back sector keeps the light it is given. These check arithmetic and the
  calls made, not rendered pixels.

- **Camera-underground walls:** `void_wall` runs the production `HWR_WallFillsView` (`hw_main.c`) against an independent
  model of Software's columns: the seg sampled, its visible run's ends bisected, and clipped to the screen's columns by angle, and
  `R_StoreWallRange`'s `pixlow`/`pixhigh` at its first and last visible column from `R_SetupFreelook`'s shifted
  `centery` and `R_ExecuteSetViewSize`'s projection, with Software's floor- and ceiling-plane conditions.
  The model includes FOV, the ±80-degree Software aim clamp, the FOV-divided freelook shear, and
  independently computed, quantized roll zoom (including split-screen dimensions and the two-player FOV scale). Fixed cases
  cover an underground step, the same step from above the front floor (never empty), no lower texture, both or only one
  floor sky, a wall top still on screen, the mirrored ceiling case and the Xbox Green Hills regression
  (FOV 100, pitch -28 degrees, roll 19.33 degrees, camera below the front floor with the lower wall top
  still on screen). Sweeps vary distance, wall height, pitch (including beyond ±80 degrees), yaw,
  roll (0, 19.33, 45, and -27 degrees), FOV, split-screen, segs reaching past the screen's edges, and a sloped back floor, and must decide
  like the model in every case, lower and upper walls apart. Flipping the pitch term or dropping the below-the-floor
  condition fails it. The test also runs the rule's own branch of `HWR_AddLine`: an accepted seg gets its black wall
  (none during the portal search, and nothing at all behind a portal exit or for a seg the rule rejects) and is never
  added to the clipper as solid, which would stop everything behind it from being drawn, including what this view can
  see above the wall where Software's can't; adding the clip range back fails it. The black the rule draws and the
  Xbox view are not covered; the decision and the black wall were compared with Software on macOS (Legacy GL on
  OpenGL) at the Green Hills Zone pose of the user's report and four others, and the open clipper with VibeRant D3D
  under Wine at the pose of a later Xbox report (640x480, pitch 31 degrees, roll -10 degrees), where the sky above two
  blocks had been black.
- **Horizon visibility:** use all 23 horizon boundaries from vanilla 2.4 Water Palace's TEXTMAP, with source/archive identity recorded in `fixtures/water-palace-horizons.json`. Compare the actual hardware horizon draw condition and helper to Software's production line acceptance, fake-flat and empty-line functions. Check its 22 empty sky boundaries, the remaining real boundary, lighting/texture/colormap/tag/slope changes, camera side, fake-flat control sectors (a chase camera makes `R_FakeFlat` substitute the back sector's heights and flat, which flips the decision in both directions; a first-person camera leaves it unchanged), minisegs, one-sided horizons and ordinary non-sky horizons. The old unconditional horizon condition fails. This verifies the renderer's geometry decision, not rendered pixels.

- **Internal FOF visibility:** extract Software's actual `R_DrawSinglePlane` rejection block, the hardware helper, and both face-admission conditions. Compare 945 decisions using real engine FOF structures, all CUTEXTRA/EXTRA/water/fog combinations, touching boundaries, moving control heights, and all 29 overlapping-water sectors recorded from vanilla 2.4 Water Palace in `fixtures/water-palace-water.json`. The old hardware height checks admit 15 internal water boundaries that Software suppresses. Removing the new condition from either face fails this test. This verifies the visibility decision; the reported scenery artifacts still require an Xbox retest.

- **Invisible geometry and composite blend state:** only the Direct3D 12 WARP
  scenes check this (`blend-invisible*` and `blend-remap-*`, above), through real
  pipeline states and pixels: all 100 pairs of blend modes with Invisible set, the
  surface after each, and water refraction and fog remap composites followed by an
  ordinary translucent surface.

- **UWP frame schedule:** `frame_schedule` executes the production pure pacing
  helper with fast 60 Hz loops, alternating 30/10 ms loops, a three-second load,
  Unlimited, singletics, skipped catch-up frames, and a wrapping precise clock.
  Only render sleep changes; simulation remains untouched. Xbox pacing and actual
  scheduler wake-up precision require device testing.
  The alternating case stays within the four-frame debt limit: a sustained
  overload eventually resets debt as specified, after which a fast loop can sleep.

- **Horizon scan cache:** `horizon_cache` executes the production VibeRant cache
  and both plane/sky admission gates. Cover minisegs, null linedefs, ordinary and
  horizon lines, cache reuse, runtime changes, zone teardown and replacement
  levels. `horizon_cache_both` also checks that with OpenGL as the driver every
  subsector's lines are scanned, as upstream does, and the cache is never built.
  See [the invalidation notes](../docs/viberant-horizon-cache.md). These checks use
  ASan/UBSan and verify scan admission rather than GPU pixels or Xbox timings.

- **UWP PGO capture lifecycle:** not part of ctest; run `python3 tests/check-pgo.py`
  (needs `clang++` or `CXX`, no CMake or SDL). It compiles the production capture
  helper with real engine headers and small SDL/compiler-rt mocks under ASan/UBSan,
  and checks startup idempotence, USB directories, unique file names, rotation and
  counter reset after a dump, keeping counters after a failed write, synchronous
  suspend capture and unrelated-event filtering. It tests capture sequencing, not
  compiler-rt itself; Windows linking, real profiles and PGO performance need the
  Xbox. `docs/uwp-pgo.md` describes capture and toolchain use.

- **Hidden front BSP children:** `front_bbox_uwp` and `front_bbox_desktop` execute
  production `HWR_RenderBSPNode` on a two-level tree. Check hidden front-subtree
  rejection, visible back siblings, front-to-back order, portal rejection and each
  visited leaf's own `hwbbox`. Desktop retains unconditional front traversal.
  `front_bbox_both` walks the tree with each driver in turn. The
  pre-fix UWP walk fails the hidden-subtree case. The walk's memory hint
  (`HWR_PrefetchChild`) runs as in production, so the same checks show the
  hints leave the visits alone. These checks cover traversal, not rendered
  pixels, Xbox output, or what a hint does to timing.

- **Midtextures between skies:** `midtexture_sky` executes the production cut
  helper for Municipal Meadow's MIDPEG trees, one matching sky plane, ordinary
  openings, polyobjects, and the sloped second endpoint. Generation checks both
  endpoint computations call it. It also executes the production
  `HWR_MidtextureBeforeSky` and the `HWR_ProcessSeg` statement that adds its result
  to the blend mode. Where both sectors have sky ceilings, or both have sky floors,
  Software has no ceiling or floor edge to clip a masked wall texture with, so the
  texture shows against the sky; in hardware the sky occluders' depth cut it off
  flat at the nearer sky ceiling (found on the renderer test map with a tall tree
  line texture). The helper must return `PF_BeforeSky` for a masked texture there,
  and nothing for: only one sky ceiling or floor, a sky ceiling on one side and a
  sky floor on the other, polyobjects, and every blend without `PF_Masked`
  (translucent, additive, subtractive, reverse subtract, multiplicative,
  environment, invert, fog). The caller keeps every other blend bit. Generation
  reads all single-bit flags from `hw_defs.h` and the test checks that
  `PF_BeforeSky` is one bit and shares it with none of them, nor with
  `PF_Blending` or `PF_EnvironmentTrans`. This tests flag decisions, not GPU
  pixels; the draw order is covered by `batch_sort_keys`.

- **Level darkness:** `level_darkness` executes Software's `R_AdjustLightLevel`
  and the hardware adapter for no darkness, bright/dark weighting, all fine
  fractions, separate views, map darkness, and contrast/highlight cheats. Generation
  checks all five wall/plane lighting sinks and excludes all other lighting sinks.
  Plane, polyobject/FOF plane, opaque/split wall, flat-bleed and sorted translucent
  wall paths adjust after their existing slope/seg contrast. Sprites, models,
  shadows and sky remain unchanged. Fog capture consumes the adjusted payload
  without applying darkness again; its native mock checks the constant bytes.
  `R_SetupFrame` and `R_SkyboxFrame` select player/sky contexts before traversal;
  `R_GetViewNumber` maps both context groups to the same four player slots.
  These checks cover light arithmetic/submission, not gameplay or GPU pixels.

- **Fog-style linedefs:** `midtexture_fog` executes the production fog-midtexture
  helper and Software's alpha-table selection for 192 combinations of all blend
  modes, polyobjects, tripwires, and alpha boundaries. Submission mocks require
  one untextured fog wall, the original quad, front-sector fog-alpha inputs and
  preserved wall lighting, or no draw for invisible fog. Other modes, plain
  masked walls, polyobjects and tripwires retain the textured path. Generation
  checks the helper gates the existing midtexture dispatch after geometry is
  computed. Software's upstream fog extent mixes world and screen coordinates;
  this implements the intended tint across the midtexture rectangle, rather
  than matching those inconsistent extents or the texture's opaque columns.
  These checks cover decisions/submission, not GPU pixels or Xbox visuals.

- **Two-player view width:** `split_projection` extracts the VibeRant transform
  and shared frustum helper. Check 20 projections (five FOVs, all view layouts)
  against Software's 1.7x horizontal half-tangent, 100 literal frustum angles
  (five pitches in every layout), and 25 pitched two-player corner bounds.
  Single, three- and four-player projections stay unchanged. The sky dome uses
  the same driver transform; `HWR_WallFillsView` already uses 1.7. Both normal
  rendering and portal searches use the widened frustum. The legacy sky quad's
  height/aim doubling describes the half-height viewport, not a zoom factor.
  These extracted functions compile natively; the full Windows VibeRant D3D driver,
  WARP and Xbox visuals cannot be checked on macOS.

- **Software perspective shear:** `software_shear` compares the production hardware
  aiming setup and VibeRant projection translation against Software's rounded view
  center, within one pixel. Checks 1920x1080, two-player 1920x540 (with the 1.7x
  FOV tangent), three/four-player 960x540 and 1280x800, three FOVs, pitches up
  and down including -17.3 degrees, flip, and Off/On/Third-person selection.
  Also checks zero pitch while shearing, preserved aim and pitch when off, and
  unchanged shear for 320x200-shaped views. Hardware's Software-perspective
  picture sat lower than Software's at 16:9 and much lower in two-player;
  this was found comparing Xbox screenshots. Matrix operations are dependency
  stubs capturing the driver's NDC translation; GPU pixels are not tested.

- **Translucent overlay:** `overlay_blend` executes production surface blending
  for every style at four translucency levels and the raw-alpha helper at seven
  alpha boundaries (88 decisions). Only overlay with partial alpha changes mode;
  opaque overlay stays masked and other styles retain their flags and alpha.
  Linedefs with partial alpha and models already use `HWR_SurfaceBlend`; both
  FOF wall sides and both FOF plane faces now use the same raw-alpha rule.
  This checks blend selection, not GPU pixels or Xbox visuals.

- **RF_SHADOWDRAW:** `shadow_draw` compares production hardware scale, flattening,
  slope adjustment and position with Software's extracted projection block and
  `R_SkewShadowSprite` in 960 cases (flat/sloped, five directions, four camera
  heights, two depths, gravity flips, stretching, and object scaling). Check literal flat numbers,
  paper/floor exclusions, non-positive depth/height, unchanged unflagged inputs and zero-shear vertices,
  and that the flat shape keeps the sprite's own width, as Software does by
  stretching the whole patch over its original columns (27 width/radius/scale cases),
  and the quad's shear with and without camera billboarding. Shadow-draw sprites
  skip light-list splitting as in Software. Models keep their original object
  transforms; only a sprite fallback is flattened. A continuous hardware quad
  cannot copy Software's integer-column rounding or global freelook shear;
  hardware retains true perspective. Native tests check geometry, not pixels,
  model rasterization or Xbox output.

- **Drop shadow color:** `drop_shadow_color` checks cached constant-color maps,
  mapped-patch binding, opaque texel colors and transparent holes through the real
  patch cache and column converter, full light without sector or light-list colormaps,
  and normal/white blend modes. Software's real projection selection and shadow
  column establish the reference: use the shadow color's blend-table row, ignoring
  patch pixels and colormaps. Hardware's drop shadows were less than half as dark
  as Software's; this was found comparing Xbox screenshots. Native checks cover
  color conversion and draw inputs, not GPU blending or Xbox pixels.

- **Split sprites without height:** `sprite_height` runs the part of
  `HWR_SplitSprite` that divides by the sprite's height: a sprite without
  height isn't drawn, and the thinnest one that has a height gets finite
  texture coordinates.
- **Skybox visibility:** `skybox_visibility_desktop` and `skybox_visibility_uwp` run the production `HWR_AddSprites`,
  `HWR_AddPrecipitationSprites`, and `HWR_RenderSkyboxView` (the last sets `gl_skyboxview` around the viewpoint it renders
  and clears it afterwards) over a sector with a plain thing, a thing marked `RF_HIDEINSKYBOX`, and a thing with another
  render flag, and a precipitation blockmap with a raindrop in each cell; projecting only records. The main view draws
  everything, a skybox view draws the plain thing and the other-flag thing and their hitboxes but neither the marked
  thing nor its hitbox nor any raindrop, and the main view after a skybox view (twice in a row) draws everything again.
  A precipitation draw distance of 0 still draws no rain. The negative controls change one piece of the production
  text each and all fail: hiding marked things in every view, never, or in the skybox along with everything else,
  hiding by another flag, hiding the marked thing but still drawing its hitbox, drawing rain in the skybox, never
  drawing it, drawing it only in the skybox, never setting the flag, and never clearing it.
- **Switching to Software:** `software_switch_desktop` and `software_switch_uwp` run the production
  `VID_CheckRenderer` (`src/sdl/i_video.cpp`) with every call it makes stubbed and logged. A game that started in a hardware
  renderer has never run Software's `I_StartDisplayUpdate`, which makes the state Software's frames are shown with, and
  the switch happens in a frame whose call did nothing; `VID_CheckRenderer` therefore starts the display itself when it has
  just switched to Software and the state doesn't exist. The checks: from hardware to Software it is started exactly once,
  after the context was made and before the frame's mode and buffer setup, Software's draw functions are set, the switch
  is no longer queued, and the renderer is reported changed; with the state already there (a second switch to Software, or
  none to a hardware renderer) it isn't started again; switching to hardware doesn't start it; no queued switch and a
  dedicated server do nothing. Five negative controls change one piece of the production text (no call, a call whether or
  not the state exists, a call for any renderer, a call before the context, a call only when the state exists), and each
  fails. This doesn't create the state: that needs SDL, a window, and OpenGL ES, and is covered by the Linux map sweep, which
  starts in Software; no native test can switch a game that began in a hardware renderer.
- **Console slide:** `console_slide` runs the production `CON_MoveConsole`, and the part of `CON_Drawer` that decides
  when the console is still, with a clock the test sets and a loop time (`renderdeltatics`) it sets separately, so
  frames the game loop skipped can be told from time that passed. A frame every tic moves 8 lines at the default speed;
  with every other frame skipped, the same wall-clock time gives the same position (the first frame of a move still uses the
  loop's time); six tics in one frame or six frames agree; irregular frames with unrelated loop times, fifty frames of a
  tenth of a tic (the fractions are kept), the screen's scale and the speed setting, closing (the cursor stops blinking
  on its first frame, and opening leaves it), stalls of 64 tics to 8 million (the move completes and the time can't
  overflow the fixed-point value), a console that was still for 250 tics (its next move starts from the loop's time),
  two frames at one instant, and a speed of 0 (instant) each have a named check. The negative controls change one piece
  of the production text each, and each fails: the loop's time always, the time never remembered, no clamp on a stall,
  a clamp of one tic, a first frame that doesn't move, a still console that keeps its last move, the wrong time unit,
  and no move for a frame at the very instant of the last. (This test builds without the float-conversion sanitizer,
  since the control without the clamp converts a time too long for a `fixed_t`.)
- **Crossed light slices of a sprite:** `sprite_slices` runs the production loop of `HWR_SplitSprite` over a sprite's
  light bands, and the piece after it, as they are, with the calls that light and draw a polygon stubbed, and checks
  every polygon handed to the renderer: at neither end is its bottom over its top, its texture coordinates stay
  inside the patch and run the way the patch does, each polygon starts where the one above ends, and together they run
  from the sprite's top to its bottom. A grid of sloped boundaries (below, at the bottom of, inside, at the top of, and
  above the sprite at each end, alone and in pairs that don't cross) is tried on a level and a tilted sprite, with the
  texture running either way and billboarding on and off, and the case from Metropolis's bumpers (a boundary above the
  top at one end and inside the sprite at the other, in both directions) has exact vertices and texture coordinates.
  The negative controls are copies of the production loop with the clamp removed at the left end, at the right end, and
  at both, with its comparison swapped at either end, applied to the wrong end (each end clamped by the other's top),
  or clamped to the boundary instead of the top; each fails.
- **Split fullbright colormap fading:** `sprite_fade` executes the production
  split-sprite lighting block and fade helper with real engine types and
  brightness predicates. Check fullbright/ordinary sprites, flagged/unflagged
  colormaps, above/below boundaries, RF_NOCOLORMAPS, object light offsets and
  overrides, semibright, paper sprites, missing colormaps, boundary equality and
  NOSHADE. Software only fades newly split lower fullbright pieces; projection
  keeps the original piece fullbright and drawing suppresses its colormap tint.
  Hardware uses the entry's light without object offsets or directional light,
  retaining shader distance diminishing and suppressing tint. Fullbright and
  semibright are mutually exclusive; existing semibright lighting is unchanged.
  The harness stubs boundary heights and ordinary post-lighting dependencies;
  it checks lighting decisions, not shader pixels or Xbox output.

## Automated map sweeps

`.github/workflows/map-sweep.yml` checks game health and compares each renderer's frames with the last sweep of
`master`. On GitHub-hosted runners, each renderer plays the staff ghost on all 213 official maps and captures five
frames per map using the `tests/frame-compare` mode (`-shotghost`, `-shottics`). The report includes before, after,
and difference crops. Start a sweep from Actions > Map sweep > Run workflow or use the commands under Running it.

### What runs where

| Renderer | Runner | How it is made to run |
|---|---|---|
| Software | `ubuntu-24.04` | The Linux build under Xvfb. Mesa's llvmpipe is the OpenGL the game opens for its 2D drawing in every renderer. |
| Legacy GL | `ubuntu-24.04` | The same build and display, `-opengl`, on llvmpipe. |
| VibeRant Vulkan | `ubuntu-24.04` | `-vulkan -vkdebug` on lavapipe, with Vulkan's validation layers. The job finds lavapipe's ICD file (its name depends on the Mesa package) and prints `vulkaninfo`, so it is the only device. |
| VibeRant D3D | `windows-2022` | The Windows desktop build, `-d3d12 -warp -d3ddebug`: Direct3D 12 on WARP with the debug layer (the "Graphics Tools" optional feature, installed as `tests/run-d3d12.ps1` does). |

The desktop game always opens an OpenGL 2.1 context for its 2D drawing, and a Windows runner has only Microsoft's OpenGL
1.1. The job therefore puts Mesa's `opengl32.dll` and `libgallium_wgl.dll` (llvmpipe) beside the executable, from
the [mesa-dist-win](https://github.com/pal1000/mesa-dist-win) build, pinned to release 26.2.5 by SHA-256 in the
workflow. Only those two files are copied: the archive's `d3d10warp.dll` would be loaded in place of the system's WARP,
and the Direct3D 12 device would fail to be made (found on a runner: `D3D12CreateDevice failed: 0x887A0004`). Release 26.2.6
of the same build has no OpenGL driver in it at all. Mesa supplies only that startup context; the log must say
`VibeRant backend: D3D12`, `using WARP for testing`, and `D3D12 debug layer enabled`, or the map fails. The game data
is the official v2.4 asset archive, downloaded once, checked against the SHA-256 the release publishes, and cached.

### Running it

The workflow runs nightly and when dispatched, not on pushes. Dispatch it from Actions > Map sweep > Run workflow, or

```sh
gh workflow run map-sweep.yml --ref master -f ref=my-branch                      # everything, at 640x400
gh workflow run map-sweep.yml --ref master -f ref=my-branch -f size=1280x720     # full size, several times slower
gh workflow run map-sweep.yml --ref master -f ref=my-branch -f renderers=vulkan,d3d -f maps=RR_AERIALHIGHLANDS,RR_RAMPPARK
```

`ref` is the branch, tag, or commit to build; the workflow file is always master's. Do this for a branch that changes
rendering before merging it (`AGENTS.md`). `renderers` is a comma-separated subset of `software`, `gl`, `vulkan`, `d3d`;
`maps` are `RR_` names (a game's internal map names, as in `tests/map-sweep/ghosts.txt`); `baseline_run` compares with a
named run instead of master's and bypasses the automatic baseline filters for health, completeness, eligibility,
and size. A run with a few maps takes a few minutes and compares only those maps.

At 05:37 UTC, the nightly run skips `master` commits that already have a complete sweep. The repository runs one sweep at
a time, with at most six concurrent capture jobs to leave runners for other workflows.

### Frame size

The game accepts only sizes from `windowedModes` in `src/sdl/i_video.cpp`. With `-width 640 -height 360`, it silently
draws 320x200, as it did in the first sweep. The sweep checks each PNG against the requested size. The supported sizes follow.

- `640x400` (the default): twice the game's base size, 16:10.
- `320x200`: the base size, which is also what Software renders natively, so hardware frames sit on the same pixel grid as
  Software's. The cheapest.
- `1280x720`: 16:9, as the earlier hand-made sweeps and `tests/frame-compare` use. The most detail and the widescreen
  layout, at about twice the cost of 640x400 on the hardware renderers.

At 640x400, the sweep can miss one- or two-pixel seams between walls, thin distant textures, the widescreen HUD and
field of view, and filtering of distant geometry. It still captures changes to objects, walls, planes, lighting, or the
HUD. Run `size=1280x720` to review changes to geometry clipping or filtering. Automatic baseline selection uses only
sweeps at the requested size.

### What is played

For each map's first staff ghost in the official `staffghosts.pk3` (`tests/map-sweep/ghosts.txt`), level times 70, 350,
700, 1400, and 2100 yield five frames per map and 1,065 per renderer. Fifty of the ghosts end before tic 2,135; those maps
(`tests/map-sweep/schedules.json`) use 70, 210, 350, 525, and 700 instead. The list was made before any sweep ran, not after a failure. A replay that ends before a
requested tic fails the health check on either schedule.

### Health: what makes a sweep red

Any of the following fails the map and the sweep.

- a crash, a nonzero exit, or the game's error dialog (the game prints the error and waits for a button; the run
  notices and stops it after a few seconds), `I_Error`, or a signal;
- no new frame for five minutes (the whole map has 25 minutes);
- fewer frames than asked for, a file that is not a PNG of the asked-for size, or no `done; N of N screenshots taken` line;
- a "not implemented" line from a backend, a lost or removed device, or a driver error line such as `failed: 0x...`;
- a fallback to Software when another renderer was asked for ("couldn't start (the log says why), so the game is using
  the Software renderer"), or a log that does not show the renderer asked for starting (`tests/map-sweep/renderers.py`);
- a Vulkan validation error (`VUID-`, `Validation Error`; `-vkdebug`), or a Direct3D debug layer error (`D3D12 debug
  ERROR`; `-d3ddebug`);
- a shard that did not report, or a frame inventory that does not match what the maps asked for.

### Comparing with the last sweep

By default, each renderer uses its frames from the newest complete, healthy sweep of `master` at the requested size,
up to 50 runs back and 90 days old. The `baseline-<renderer>` artifact records the commit, runner image, and driver
versions in `manifest.json`. The report gives, per renderer:

- how many frames are identical;
- for each changed frame, two percentages of its pixels: *plain* (any RGB difference) and *structural* (a differing pixel
  counts only if neither image has that pixel's color within 8 levels in the other's 3-by-3 neighborhood, which removes
  most texel-edge flips);
- before, after, and difference crops of the worst 12 frames (gray: any difference; red: structural);
- whether the graphics stack changed: each map records its shard's runner image version and graphics stack (Mesa and
  the LLVM it compiles with, or WARP), since a hosted image rolls out over days and the shards of one run can differ.
  Only the stack counts as the environment, and the image versions are printed beside it: two versions of the Linux
  image were in use together for the whole of the first measurements, with the same Mesa, and every frame of Software,
  VibeRant Vulkan, and VibeRant D3D came out the same on both.

A sweep is red if any health check failed, if a frame is missing, extra, or resized, or if a frame on the same
graphics stack as its baseline has more than 0.1% structural or 2% plain difference. A changed stack
(a new Mesa, a new WARP) makes visual differences information only, so the sweep after such an update is blind to
regressions in the maps it touched: look at its report. The thresholds prompt a look; they do not prove a picture is
right or wrong.

The new frames of a complete, healthy sweep of `master` become the next baseline even if the sweep is red. A
deliberate visual change turns exactly one sweep red. A sweep of a branch, of a subset of maps, or
with an unhealthy renderer never becomes a baseline, and a branch is compared with `master`'s baseline. The first sweep
of `master` finds none and records one.

#### Are the frames reproducible?

Software, VibeRant Vulkan, and VibeRant D3D: yes. Two complete sweeps, built from different commits and run on
different hosted runners, gave identical frames wherever the second commit changed nothing: all 526 frames the deliberate change of the second commit (a box in
a corner of the HUD from level time 700) could not touch, and all 539 that it could, outside the box, with each of the
three renderers. Hosted CPUs vary (a probe of six jobs landed on an AMD EPYC 7763 with AVX2, two EPYC 9V74, an EPYC 9V45,
and two Xeon 6975P-C with AVX-512) and each capture records its CPU model; the frames did not depend on it, as far as these
runs show.

Legacy GL was not reproducible on 23 of the 213 maps (Water Palace, Whirl Waters, Aqua Tunnel, and Hydro Plant among
them): 55 of the 1,065 frames differed between two sweeps in 4 to 52% of their pixels, and `RR_WHIRLWATERS` differed
twice on one machine. Two causes were found. Its underwater and heat waves went by the time the machine took over each
frame, which capture mode now makes one tic (see "Capture mode" in
[tests/frame-compare/README.md](frame-compare/README.md)); and the sky dome's caps were drawn with texture coordinates
nothing had set, in every hardware renderer, which shows where a frame looks steeply up. With both fixed, two complete
Legacy GL sweeps of one commit (runs 44111499586 and 44142962756, on runners with an EPYC 9V45, an EPYC 9V74, and a
Xeon 6975P-C) gave the same 1,065 frames to the pixel, and the 23 maps were taken off the list.

The caps affected one VibeRant frame. Wood at level time 2100 looks up into the sky and had a strip of speckles that differed in 299 to 446 pixels between sweeps of commits from before that fix (and was first taken for
a difference between the runners' CPUs, which it is not). Since the fix the frame is the same to the pixel in every
run: two sweeps, and 21 runs on seven more hosted runners (four with a Xeon 6975P-C, two with an EPYC 9V74, and one with
an EPYC 9V45). Those two sweeps, of code that draws alike, gave the same 1,065 frames with VibeRant Vulkan and with
VibeRant D3D.

One Software frame varies between runs. Blizzard Peaks at level time 350, where three pixels in a row
take one of two colors from run to run (two of four sweeps had each). That is 0.001% of the frame, far under the red
line, and its cause has not been looked for.

`tests/map-sweep/unstable.json` lists the maps known to differ from run to run, per renderer: their differences are
shown in the report, marked `(unstable)`, and never make a sweep red, while their health checks still count. It is
empty now. Add a map to it only with evidence that two runs of one commit on one stack differ, or of commits that
can't differ in that renderer, and take it out when the cause is fixed. Before adding one, check that the two runs
played commits that draw alike: a frame that differs between a branch and `master` is first of all the branch's change.

**Vulkan against D3D**: the report also compares VibeRant Vulkan's frames with VibeRant D3D's of the same commit (two
renderers, two operating systems, always information only, never red).

### Reading a run

The run page shows a table (verdict, maps, frames, failures, identical frames, baseline run, capture minutes,
seconds per map) and each renderer's changed frames. The artifacts are `map-sweep-reports` (`<renderer>/summary.md`,
`report.json` with every frame, the crops, `cross-backend/`, and `negative-control/`, where one real frame is inverted to
show that the comparison reports a changed frame), `frames-<renderer>-<shard>` (frames, one log per map, and the manifest),
and `baseline-<renderer>`.

### What it does not cover

The Xbox, real GPUs (llvmpipe, lavapipe, and WARP are CPU renderers with their own arithmetic: a pass is not a pass on
an AMD, NVIDIA, or Intel GPU, nor on Microsoft's Direct3D 12 driver), other settings and resolutions than the one
chosen, anything the ghosts do not drive past, the title screen and menus, and times other than the five chosen.
The sweep finds regressions and crashes along the ghosts' paths. Visual review still requires looking at the frames.

### Cost

Measured on hosted runners (2026-11-15). A complete sweep at 640x400, all four renderers, 36 capture jobs and at most six
at a time, took **2 hours 52 minutes** and **902 runner minutes** (15.0 hours): Software 44.5 minutes in 2 jobs, Legacy GL
106.5 in 6, VibeRant Vulkan 361.7 in 14, VibeRant D3D 374.3 in 14, the Linux and Windows builds 4.6 and 8.3, planning and
reporting 2.5. One map (five frames, the game's start and exit included) took on average, and at most: Software 12 and 24
seconds, Legacy GL 29 and 65, VibeRant Vulkan 98 and 224 (lavapipe, validation on), VibeRant D3D 102 and 195 (WARP, debug
layer on). A check of five maps with all four renderers takes about 18 minutes and 37 runner minutes; one map of one
renderer a few minutes beyond the build.

At 320x200 a map takes 0.5 to 0.8 of the time it takes at 640x400. At 1280x720 five maps took on average: Software 22
seconds, Legacy GL 60, VibeRant Vulkan 164, VibeRant D3D about 210 or more (two of the five hit the first version's
240-second limit). The planner (`renderers.py`) assumes 25, 68, 184, and 290 and splits the sweep into jobs of about
30 minutes each, so 35 for VibeRant D3D at that size; its 290 is an estimate. A sweep leaves about 430 MB of frames
(14 days) and 365 MB of baselines (90 days) in artifacts. Hosted runners cost nothing for a public repository at the time of writing, but a sweep
fills six of the account's concurrent jobs for three hours, which is why `max-parallel` is 6 and sweeps queue behind one
another. Capture times are in every `manifest.json` (`runs`, per map), for the next measurement.

### Adding a renderer (VibeRant Metal)

Add a row to `tests/map-sweep/renderers.py` (`label`, `os: macos-15`, `build: macos`,
`flags: ['-metal']`, `requires: ['VibeRant backend: Metal']`, plus its validation patterns in `errors`, and measured
`seconds`). The planner, capture assertions, and report use that row. The workflow then needs a `build-macos`
job like the one in `metal-frames.yml` (packed as a tarball, since an artifact loses the executable bit), the capture
job's download and setup steps for macOS, `MTL_DEBUG_LAYER=1` and `MTL_SHADER_VALIDATION=1` in its environment,
and one more `baseline-metal` upload step in the report job. Adding `('vulkan', 'metal')` to `CROSS` compares them.

### The tooling

The ghost list, shard planning, comparer, and report generator are in `tests/map-sweep` and have unit tests there
(`python -m unittest discover -s tests/map-sweep`; NumPy and Pillow from `requirements.txt`), which the workflow runs
before every sweep and CTest registers as `map_sweep` when both are installed. Without them the test is left out of
the configuration, which a run can't tell from a pass (a run without them has one test fewer), so the Tests workflow
installs the pinned packages and configures with `-DRR_REQUIRE_MAP_SWEEP_TESTS=ON`: a Python that can't import them
then stops the configuration with the import error instead. Locally the option is off by default. Regenerate the ghost list and schedules from
a copy of the official `staffghosts.pk3` with `python3 tests/map-sweep/ghosts.py staffghosts.pk3 > ghosts.txt` and
`--schedules > schedules.json`.

### Plane vertices and model colors

`render_plane_verts` extracts the production vertex helper and compares complete
`FOutVector` bytes with the frozen `SETUP3DVERT` macro. It crosses fourteen signed
integer dimensions on each axis with texture/flat, rotated/unrotated, and
sloped/flat cases, signed zeros, tiny values, negative coordinates, and large
unsloped coordinates. Four controls reverse texture t, multiply for non-power
sizes, omit the classic-flat reference, and omit slopes. Dividing by a positive
power of two and multiplying by its exactly represented reciprocal round the
same exact real value; all other dimensions retain division. Rotations retain
the original double intermediates, and all float additions retain their grouping.
`plane_batch_polygon` and its six controls continue checking batch ownership
and the text between the reserve and commit calls. Horizon vertices retain the
original general macro. The test also extracts the dimension declarations,
texture assignments, and reciprocal selection from `HWR_RenderPlane` to
verify that signed texture sizes keep their original divisors.

`render_plane_verts_contract` repeats the byte comparison with floating-point
contraction enabled (and FMA on supported x86 CPUs). The reciprocal scale helper
prevents contraction across its rounded float product, while rotation retains
the original contraction mode. This keeps multiply-plus-scroll from rounding
once where upstream's divide-plus-scroll rounded twice.

The contraction control removes that barrier and must differ from the frozen
vertices on FMA hardware; older x86 CPUs skip these two contraction cases.
Reference-coordinate and scroll scales use the same rounding barrier.

`blended_texture_fast` compares every one of the 65,536 red/green luminance
pairs with the frozen formula, including both blue endpoints (upstream's
formula ignores blue). Red, green, and green-derived blue terms stay separate
so the sum retains its original left association. It then compares complete
model texture bytes and metadata across hitlag, boss, all-white, blink, dash,
rainbow, Metal Sonic, and ordinary translations. Eighty seeded palettes and
ramps include repeated colors, black, white, transparent pixels, opaque pixels,
missing blend pixels, and absent translations. Recreating each texture also
checks replacement of existing storage. The allocator poisons pixels instead
of clearing them, exposing any path that reads an unwritten output channel.
Controls break the hitlag key, gradient index, and rainbow luminance. A valid
white/white hitlag key equals the empty sentinel, so production forces it to
miss before reading the cached value. Direct-map collisions compare full keys.
