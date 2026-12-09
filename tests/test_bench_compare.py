"""uwp/tools/bench-compare.py must match the rows of two bench-results.csv files by name, kind, mode, and models, take the
latest row of each, show the changes and whether the checksums match exactly, and (with profiles) list what changed
most in each phase."""

import csv
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(os.environ.get("RR_SOURCE_DIR", Path(__file__).resolve().parent.parent))
TOOL = ROOT / "uwp" / "tools" / "bench-compare.py"


def production_header():
    """The columns the game writes, from the string its CsvHeader returns (src/m_bench_core.hpp)."""
    text = (ROOT / "src" / "m_bench_core.hpp").read_text()
    body = text.split("inline std::string CsvHeader()")[1].split("}")[0]
    return "".join(re.findall(r'"([^"]*)"', body)).split(",")


def results(rows):
    """A results file with the game's columns; a row is a dict of the columns it sets (the rest are 0)"""
    header = production_header()
    lines = [",".join(header)]
    for row in rows:
        values = {"date": "2026-12-09T10:00:00", "version": "v2.4_z0-dev (abc)", "kind": "replay", "map": "RR_TEST",
                  "resolution": "1920x1080", "renderer": "Software", "seed": "-", "checksum": "00000000"}
        values.update(row)
        lines.append(",".join(str(values.get(column, 0)) for column in header))
    return "\n".join(lines) + "\n"


BASE = results([
    # An older run of the same step: the later row counts
    {"name": "a.lmp", "mode": "timedemo", "models": "on", "wall_sec": 99, "avg_fps": 1, "logic_ms": 9},
    {"name": "a.lmp", "mode": "timedemo", "models": "on", "wall_sec": 10, "avg_fps": 100, "logic_ms": 2, "bots_ms": 0.5,
     "checksum": "cafef00d", "us_per_chk": 4,
     "r3d_ms": 1.5, "us_per_poly": 0, "spritedraw_ms": 0.25, "batchsort_ms": 0.5, "batchdraw_ms": 3},
    {"name": "a.lmp", "mode": "timedemo", "models": "off", "wall_sec": 8, "avg_fps": 125, "logic_ms": 2},
    {"name": "b.lmp", "mode": "realtime", "models": "n/a", "wall_sec": 30, "avg_fps": 60},
    {"name": "gone.lmp", "mode": "timedemo", "models": "on", "wall_sec": 1},
])
TEST = results([
    {"name": "a.lmp", "mode": "timedemo", "models": "on", "wall_sec": 8, "avg_fps": 125, "logic_ms": 1.5, "bots_ms": 0.25,
     "checksum": "cafef00d", "us_per_chk": 4,
     "r3d_ms": 1.5, "us_per_poly": 0.5, "spritedraw_ms": 0.5, "batchsort_ms": 0.25, "batchdraw_ms": 2.5,
     "version": "v2.4_z0-dev (def)"},
    {"name": "a.lmp", "mode": "timedemo", "models": "off", "wall_sec": 8, "avg_fps": 125, "logic_ms": 2},
    {"name": "b.lmp", "mode": "realtime", "models": "n/a", "wall_sec": 30, "avg_fps": 60},
    # The same replay in another mode is another step
    {"name": "b.lmp", "mode": "timedemo", "models": "n/a", "wall_sec": 5},
    {"name": "new.lmp", "mode": "timedemo", "models": "on", "wall_sec": 1},
])

MAP_BASE = """ Preferred load address is 0000000140000000

 Publics by Value

 0001:00000000       funcA                    0000000140001000 f   game.obj
 0001:00002000       funcB                    0000000140002000 f   game.obj
 0001:00003000       funcC                    0000000140003000 f   game.obj
"""
# The test build has the functions elsewhere
MAP_TEST = """ Preferred load address is 0000000140000000

 Publics by Value

 0001:00000000       funcA                    0000000140001800 f   game.obj
 0001:00002000       funcB                    0000000140002800 f   game.obj
 0001:00003000       funcC                    0000000140003800 f   game.obj
"""


def profile(shift, phases):
    """100 samples in levels over 10 s: 0.1 s each. phases: (name, [(offset, samples)])"""
    lines = ["Ring Racers UWP profile: 100 samples while playing levels, 0 during startup and 0 at other times over 10 s "
             "(10 per second), 0 failed", "module 0: C:\\app\\ring-racers-ze.exe"]
    for name, entries in phases:
        lines.append(f"phase {name}: {sum(n for _, n in entries)} samples")
        lines += [f"0 {offset + shift:x} {n}" for offset, n in entries]
    lines += ["frames: 0", "stacks VibeRant D3D: game logic: 1", "0 1004 99"]  # a stack line that isn't a sample
    return "\n".join(lines) + "\n"


class BenchCompareTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)

    def write(self, name, text):
        path = self.dir / name
        path.write_text(text)
        return path

    def run_tool(self, *args, expect=0):
        result = subprocess.run([sys.executable, "-I", str(TOOL), *map(str, args)], capture_output=True, text=True)
        self.assertEqual(result.returncode, expect, result.stderr)
        return result.stdout

    def compare(self, *args):
        return self.run_tool(self.write("base.csv", BASE), self.write("test.csv", TEST), *args)

    def test_production_header_has_the_columns_the_tool_reads(self):
        header = production_header()
        for name in ("kind", "name", "mode", "models", "checksum", "wall_sec", "avg_fps", "logic_ms", "bots_ms", "us_per_chk",
                     "r3d_ms", "us_per_poly", "spritedraw_ms", "batchsort_ms", "batchdraw_ms"):
            self.assertIn(name, header)
        self.assertEqual(len(header), 34)

    def test_matches_by_name_kind_mode_and_models_and_takes_the_latest_row(self):
        out = self.compare()
        block = out.split("== a.lmp, replay, timedemo, models on")[1].split("==")[0]
        # 10 -> 8 s, 100 -> 125 fps (the earlier base row of 99 s and 1 fps is replaced), 2 -> 1.5 ms of logic
        self.assertRegex(block, r"wall_sec\s+10\.000\s+8\.000\s+-20\.0%")
        self.assertRegex(block, r"avg_fps\s+100\.00\s+125\.00\s+\+25\.0%")
        self.assertRegex(block, r"logic_ms\s+2\.0000\s+1\.5000\s+-25\.0%")
        self.assertRegex(block, r"bots_ms\s+0\.5000\s+0\.2500\s+-50\.0%")
        self.assertRegex(block, r"us_per_chk\s+4\.0000\s+4\.0000\s+\+0\.0%")
        self.assertRegex(block, r"spritedraw_ms\s+0\.2500\s+0\.5000\s+\+100\.0%")
        self.assertRegex(block, r"batchsort_ms\s+0\.5000\s+0\.2500\s+-50\.0%")
        self.assertRegex(block, r"batchdraw_ms\s+3\.0000\s+2\.5000\s+-16\.7%")
        # A column that was zero before and isn't now has no percentage, and one that is zero in both says so
        self.assertRegex(block, r"us_per_poly\s+0\.0000\s+0\.5000\s+n/a")
        self.assertRegex(block, r"checksum\s+cafef00d\s+cafef00d\s+SAME")
        self.assertIn("base: 2026-12-09T10:00:00 v2.4_z0-dev (abc) Software 1920x1080", block)
        self.assertIn("test: 2026-12-09T10:00:00 v2.4_z0-dev (def) Software 1920x1080", block)
        self.assertNotIn("99.000", out)

        off = out.split("== a.lmp, replay, timedemo, models off")[1].split("==")[0]
        self.assertRegex(off, r"wall_sec\s+8\.000\s+8\.000\s+\+0\.0%")
        self.assertRegex(off, r"r3d_ms\s+0\.0000\s+0\.0000\s+0\s")

        self.assertIn("== b.lmp, replay, realtime, models n/a", out)
        # b.lmp in timedemo mode is only in the test file: another step
        self.assertNotIn("== b.lmp, replay, timedemo", out)

    def test_a_replay_and_a_bot_race_of_one_name_are_two_steps(self):
        row = {"name": "RR_JOYPOLIS", "mode": "timedemo", "models": "on", "wall_sec": 4}
        out = self.run_tool(self.write("a.csv", results([dict(row, kind="bots", seed="5252424e")])),
                            self.write("b.csv", results([dict(row, kind="replay")])))
        self.assertIn("No step (with the same name, kind, mode, and models) is in both files.", out)
        self.assertIn("Only in base: RR_JOYPOLIS (bots, timedemo, models on)", out)
        self.assertIn("Only in test: RR_JOYPOLIS (replay, timedemo, models on)", out)

    def test_checksums_that_differ_are_called_out(self):
        row = {"name": "RR_JOYPOLIS", "kind": "bots", "mode": "timedemo", "models": "off", "seed": "5252424e",
               "checksum": "11111111", "wall_sec": 4, "bots_ms": 2, "logic_ms": 6}
        out = self.run_tool(self.write("a.csv", results([row])),
                            self.write("b.csv", results([dict(row, checksum="22222222", bots_ms=1)])))
        block = out.split("== RR_JOYPOLIS, bots, timedemo, models off")[1]
        self.assertRegex(block, r"bots_ms\s+2\.0000\s+1\.0000\s+-50\.0%")
        self.assertRegex(block, r"checksum\s+11111111\s+22222222\s+DIFFER!")
        same = self.run_tool(self.write("c.csv", results([row])), self.write("d.csv", results([row])))
        self.assertRegex(same, r"checksum\s+11111111\s+11111111\s+SAME")
        self.assertNotIn("DIFFER!", same)

    def test_a_file_without_checksums_gives_n_a(self):
        # An older build's file has no checksum column; a - is a step with nothing to compare
        old = "date,version,replay,map,mode,models,resolution,renderer,wall_sec\n" \
              "d,v,a.lmp,m,timedemo,on,1x1,Software,3\n"
        new = results([{"name": "a.lmp", "kind": "replay", "mode": "timedemo", "models": "on", "wall_sec": 3}])
        out = self.run_tool(self.write("a.csv", old), self.write("b.csv", new))
        self.assertIn("No step (with the same name, kind, mode, and models) is in both files.", out)
        dash = {"name": "a.lmp", "mode": "timedemo", "models": "on", "checksum": "-"}
        out = self.run_tool(self.write("c.csv", results([dash])), self.write("d.csv", results([dash])))
        self.assertRegex(out, r"checksum\s+-\s+-\s+n/a")

    def test_lists_steps_that_are_in_one_file_only(self):
        out = self.compare()
        self.assertIn("Only in base: gone.lmp (replay, timedemo, models on)", out)
        self.assertIn("Only in test: b.lmp (replay, timedemo, models n/a), new.lmp (replay, timedemo, models on)", out)

    def test_nothing_in_common(self):
        out = self.run_tool(self.write("a.csv", results([{"name": "x.lmp", "mode": "timedemo", "models": "on"}])),
                            self.write("b.csv", results([{"name": "y.lmp", "mode": "timedemo", "models": "on"}])))
        self.assertIn("No step (with the same name, kind, mode, and models) is in both files.", out)
        self.assertIn("Only in base: x.lmp (replay, timedemo, models on)", out)

    def test_rows_with_quoted_names_match(self):
        row = {"name": '"a,b.lmp"', "mode": "timedemo", "models": "on", "wall_sec": 4}
        out = self.run_tool(self.write("a.csv", results([row])), self.write("b.csv", results([dict(row, wall_sec=2)])))
        self.assertIn("== a,b.lmp, replay, timedemo, models on", out)
        self.assertRegex(out, r"wall_sec\s+4\.000\s+2\.000\s+-50\.0%")

    def profiles(self, *extra, base_map="base.map", test_map="test.map"):
        # 0.1 s per sample. Base: logic funcA 40 and funcB 10, models-on 3D funcC 30, models-off 3D funcC 10,
        # 2D funcB 5, driver thread funcA 5. Test: funcA 20 and funcB 10, funcC 35 on, funcC 5 off, 2D funcB 5.
        base = profile(0, [
            ("VibeRant D3D: game logic", [(0x1004, 40), (0x2004, 10)]),
            ("VibeRant D3D: 3D view (models on)", [(0x3004, 30)]),
            ("VibeRant D3D: 3D view (models off)", [(0x3004, 10)]),
            ("VibeRant D3D: 2D", [(0x2004, 5)]),
            ("VibeRant D3D: driver thread", [(0x1004, 5)]),
        ])
        test = profile(0x800, [
            ("VibeRant D3D: game logic", [(0x1004, 20), (0x2004, 10)]),
            ("VibeRant D3D: 3D view (models on)", [(0x3004, 35)]),
            ("VibeRant D3D: 3D view (models off)", [(0x3004, 5)]),
            ("VibeRant D3D: 2D", [(0x2004, 5)]),
        ])
        return self.compare("--profiles", self.write("base-profile.txt", base),
                            self.write("base.map", MAP_BASE) if base_map == "base.map" else base_map,
                            self.write("test-profile.txt", test),
                            self.write("test.map", MAP_TEST) if test_map == "test.map" else test_map, *extra)

    def section(self, out, phase):
        return out.split(f"== {phase}:")[1].split("\n\n")[0]

    def test_profiles_compare_functions_by_name_across_builds(self):
        out = self.profiles()
        logic = self.section(out, "game logic")
        self.assertIn("5.00 s in base, 3.00 s in test", logic.splitlines()[0])
        # funcA moved to another address but is the same function: 4.0 s -> 2.0 s; funcB didn't change
        self.assertRegex(logic, r"4\.000\s+2\.000\s+-2\.000\s+funcA")
        self.assertRegex(logic, r"1\.000\s+1\.000\s+\+0\.000\s+funcB")
        self.assertLess(logic.index("funcA"), logic.index("funcB"))

    def test_profiles_keep_models_on_and_off_apart(self):
        out = self.profiles()
        on = out.split("== 3D view (models on):")[1].split("\n\n")[0]
        off = out.split("== 3D view (models off):")[1].split("\n\n")[0]
        self.assertRegex(on, r"3\.000\s+3\.500\s+\+0\.500\s+funcC")
        self.assertRegex(off, r"1\.000\s+0\.500\s+-0\.500\s+funcC")
        # The driver thread has samples in base only
        driver = out.split("== driver thread:")[1].split("\n\n")[0]
        self.assertIn("0.50 s in base, 0.00 s in test", driver.splitlines()[0])
        self.assertRegex(driver, r"0\.500\s+0\.000\s+-0\.500\s+funcA")
        # A stack line that looks like a sample isn't one
        self.assertNotIn("9.9", out)

    def test_profiles_top_limits_the_functions(self):
        out = self.profiles("--top", "1")
        logic = self.section(out, "game logic")
        self.assertIn("funcA", logic)
        self.assertNotIn("funcB", logic)

    def test_profiles_without_a_map_list_addresses(self):
        out = self.profiles(base_map="-", test_map="-")
        logic = self.section(out, "game logic")
        self.assertRegex(logic, r"4\.000\s+0\.000\s+-4\.000\s+ring-racers-ze\.exe\+1004")
        self.assertRegex(logic, r"0\.000\s+2\.000\s+\+2\.000\s+ring-racers-ze\.exe\+1804")


if __name__ == "__main__":
    unittest.main()
