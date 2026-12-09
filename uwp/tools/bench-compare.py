#!/usr/bin/env python3
"""Compares two bench-results.csv files from the game's replay benchmark (the bench console command).

usage: bench-compare.py base.csv test.csv [--profiles base-profile.txt base.map test-profile.txt test.map] [--top N]

Rows are matched by name (a replay's file or a bot race's map), kind (replay or bots), playback mode (timedemo or
realtime), and 3D models (on, off, or n/a). When a file has several rows for one of those (the CSV is appended to by
every run), the last one counts. For each match, it prints the base and test values of the wall time, frames per
second, game logic time per tic, the bots' share of it, game logic time per P_CheckPosition call, 3D time per frame,
3D time per polygon, and the hardware renderer's sprite drawing and batch sorting and drawing times, with the change in
percent, and whether the checksums of where the step ended match (SAME), which they must for two builds that play
a step the same way (DIFFER! means the builds played it differently, so the timings aren't of the same work). Steps
that are in only one file are listed after.

--profiles also compares the main thread's profiles (bench-profile.txt beside the results, written by Xbox builds)
with the linker maps of their builds: for each phase (game logic, the 3D view with models on and off, 2D, and the
driver thread) it lists the functions whose time changed most, in seconds of that phase (samples spread over the
profile's seconds). A map file of "-" lists addresses instead of names. --top sets how many functions per phase
(default 8).
"""
import argparse
import collections
import csv
import importlib.util
import re
import sys
from pathlib import Path

# What is compared, with the digits shown. Time and count columns are lower-is-better, except frames per second.
METRICS = [
    ("wall_sec", 3), ("avg_fps", 2), ("logic_ms", 4), ("bots_ms", 4), ("us_per_chk", 4), ("r3d_ms", 4), ("us_per_poly", 4),
    ("spritedraw_ms", 4), ("batchsort_ms", 4), ("batchdraw_ms", 4),
]
PROFILE_PHASES = ("game logic", "3D view (models on)", "3D view (models off)", "3D view", "2D", "driver thread")


def read_rows(path):
    """The last row of each (name, kind, mode, models) in a results file."""
    rows = collections.OrderedDict()
    with open(path, newline="", errors="replace") as f:
        for row in csv.DictReader(f):
            key = (row.get("name", ""), row.get("kind", ""), row.get("mode", ""), row.get("models", ""))
            if key[0]:
                rows.pop(key, None)  # so the order is of the latest rows
                rows[key] = row
    return rows


def number(row, name):
    try:
        return float(row[name])
    except (KeyError, TypeError, ValueError):
        return None


def change(base, test):
    if base is None or test is None:
        return "n/a"
    if base == 0:
        return "0" if test == 0 else "n/a"
    return f"{100.0 * (test - base) / base:+.1f}%"


def describe(row):
    return " ".join(part for part in (row.get("date", ""), row.get("version", ""), row.get("renderer", ""),
                                      row.get("resolution", "")) if part)


def checksums(base, test):
    """SAME or DIFFER! for the checksums of where two steps ended; n/a when a file has none (an older build)."""
    b, t = base.get("checksum", "").strip(), test.get("checksum", "").strip()
    if not b or not t or "-" in (b, t):
        return "n/a"
    return "SAME" if b == t else "DIFFER!"


def key_text(key):
    name, kind, mode, models = key
    return f"{name} ({kind}, {mode}, models {models})"


def compare_results(base_path, test_path):
    base, test = read_rows(base_path), read_rows(test_path)
    lines = []
    matched = 0

    for key in base:
        if key not in test:
            continue
        matched += 1
        name, kind, mode, models = key
        lines.append(f"== {name}, {kind}, {mode}, models {models}")
        lines.append(f"   base: {describe(base[key])}")
        lines.append(f"   test: {describe(test[key])}")
        lines.append(f"   {'metric':<14}{'base':>12}{'test':>12}{'change':>10}")
        for metric, digits in METRICS:
            b, t = number(base[key], metric), number(test[key], metric)
            shown = [f"{v:.{digits}f}" if v is not None else "n/a" for v in (b, t)]
            lines.append(f"   {metric:<14}{shown[0]:>12}{shown[1]:>12}{change(b, t):>10}")
        lines.append(f"   {'checksum':<14}{base[key].get('checksum', '') or 'n/a':>12}{test[key].get('checksum', '') or 'n/a':>12}"
                     f"{checksums(base[key], test[key]):>10}")
        lines.append("")

    for label, only, other in (("base", base, test), ("test", test, base)):
        missing = [key for key in only if key not in other]
        if missing:
            lines.append(f"Only in {label}: " + ", ".join(key_text(key) for key in missing))

    if not matched:
        lines.insert(0, "No step (with the same name, kind, mode, and models) is in both files.")
    return "\n".join(lines).rstrip("\n")


def load_report_module(here):
    """profile-report.py's map reader, which can't be imported by name (the dash) and so is loaded by path."""
    spec = importlib.util.spec_from_file_location("profile_report", here / "profile-report.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def read_profile(path):
    """(seconds per sample, {phase: {(module path, offset): samples}}) from a profile, phases without their renderer."""
    modules = {}
    phases = collections.defaultdict(collections.Counter)
    seconds, total = 0.0, 0
    phase = None
    for line in open(path, errors="replace"):
        line = line.rstrip("\n")
        m = re.match(r"Ring Racers UWP profile: (\d+) samples while playing levels, (\d+) during startup and (\d+) at other "
                     r"times over (\d+) s", line)
        if m:
            total = int(m[1]) + int(m[2]) + int(m[3])
            seconds = float(m[4])
            continue
        m = re.match(r"module (\d+): (.*)$", line)
        if m:
            modules[int(m[1])] = m[2]
            continue
        m = re.match(r"phase (.+): (\d+) samples$", line)
        if m:
            phase = m[1].partition(": ")[2] or m[1]
            continue
        if line.startswith("frames:"):
            break
        m = re.match(r"(\d+) ([0-9a-f]+) (\d+)$", line)
        if m and phase:
            phases[phase][(modules.get(int(m[1]), "?"), int(m[2], 16))] += int(m[3])
    return (seconds / total if total else 0.0), phases


def compare_profiles(args, here):
    report = load_report_module(here)
    base_profile, base_map, test_profile, test_map = args.profiles
    maps = (base_map, test_map)
    names = [report.Symbols(mapfile, {}) for mapfile in maps]
    reads = [read_profile(base_profile), read_profile(test_profile)]
    lines = []

    def function_name(symbols, mapfile, module, offset):
        if mapfile == "-":
            return f"{module.replace(chr(92), '/').split('/')[-1]}+{offset:x}"
        return symbols.name(module, offset, withobj=False)

    for phase in PROFILE_PHASES:
        times = []
        for (per_sample, phases), symbols, mapfile in zip(reads, names, maps):
            counts = collections.Counter()
            for (module, offset), samples in phases.get(phase, {}).items():
                counts[function_name(symbols, mapfile, module, offset)] += samples * per_sample
            times.append(counts)
        base, test = times
        if not base and not test:
            continue
        lines.append(f"== {phase}: {sum(base.values()):.2f} s in base, {sum(test.values()):.2f} s in test")
        lines.append(f"   {'base s':>9}{'test s':>9}{'change s':>10}  function")
        changed = sorted(set(base) | set(test), key=lambda f: -abs(test[f] - base[f]))
        for function in changed[:args.top]:
            lines.append(f"   {base[function]:9.3f}{test[function]:9.3f}{test[function] - base[function]:+10.3f}  {function}")
        lines.append("")
    return "\n".join(lines).rstrip("\n") if lines else "No phases to compare in the profiles."


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("base")
    parser.add_argument("test")
    parser.add_argument("--profiles", nargs=4, metavar=("BASE_PROFILE", "BASE_MAP", "TEST_PROFILE", "TEST_MAP"))
    parser.add_argument("--top", type=int, default=8)
    args = parser.parse_args()

    print(compare_results(args.base, args.test))
    if args.profiles:
        print()
        print(compare_profiles(args, Path(__file__).resolve().parent))


if __name__ == "__main__":
    main()
