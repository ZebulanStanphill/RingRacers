"""uwp/tools/profile-report.py and annotate-function.py must read both the older "3D view" profiles and the ones
split by whether 3D models were drawn, and annotate-function.py's --phase must count only the phases it names."""

import os
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(os.environ.get("RR_SOURCE_DIR", Path(__file__).resolve().parent.parent))
TOOLS = ROOT / "uwp" / "tools"
BASE = 0x140000000
GAME = "C:\\Program Files\\WindowsApps\\ring-racers-ze.exe"

MAP = """ Preferred load address is 0000000140000000

 Publics by Value

 0001:00001000       funcA                    0000000140001000 f   game.obj
 0001:00002000       funcB                    0000000140002000 f   game.obj
 0001:00003000       funcC                    0000000140003000 f   game.obj
"""


def profile(phases, stacks=""):
    """A profile file; phases is a list of (name, [(module offset, samples)])"""
    lines = ["Ring Racers UWP profile: synthetic", f"module 0: {GAME}"]
    for name, entries in phases:
        lines.append(f"phase {name}: {sum(n for _, n in entries)} samples")
        lines += [f"0 {offset:x} {n}" for offset, n in entries]
    lines.append("frames: 2")
    lines += ["frame 0 0 1000", "frame 1 0 2000"]
    return "\n".join(lines) + "\n" + stacks


# 100 samples in the level: 50 logic, 30 with models on, 20 with models off. 7 more on the title screen.
SPLIT = profile([
    ("VibeRant D3D: game logic", [(0x2004, 50)]),
    ("VibeRant D3D: 3D view (models on)", [(0x1004, 6), (0x1008, 4), (0x2004, 20)]),
    ("VibeRant D3D: 3D view (models off)", [(0x1004, 5), (0x3004, 15)]),
    ("VibeRant D3D: driver thread", [(0x3004, 9)]),
    ("VibeRant D3D: title and menus", [(0x2004, 7)]),
])
# Earlier builds: one "3D view" for both
LEGACY = profile([
    ("VibeRant D3D: game logic", [(0x2004, 60)]),
    ("VibeRant D3D: 3D view", [(0x1004, 40)]),
])
SOFTWARE = profile([
    ("Software: game logic", [(0x2004, 25)]),
    ("Software: 3D view", [(0x1004, 75)]),
])
# Three tokens on a call stack line look like "module offset samples": annotate-function.py must not count them
STACKS = "stacks VibeRant D3D: 3D view (models off): 1\n0 1004 99\n"


class ToolTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)
        (self.dir / "game.map").write_text(MAP)

        # An objdump that lists a 4-byte instruction at each address of the range it's asked about
        stub = self.dir / "bin" / "objdump"
        stub.parent.mkdir()
        stub.write_text(f"""#!{sys.executable}
import sys
start = stop = 0
for a in sys.argv[1:]:
    if a.startswith("--start-address="):
        start = int(a.split("=")[1], 16)
    elif a.startswith("--stop-address="):
        stop = int(a.split("=")[1], 16)
for address in range(start, stop, 4):
    print(f"   {{address:x}}:\\tnop")
""")
        stub.chmod(stub.stat().st_mode | stat.S_IEXEC)
        self.env = dict(os.environ, PATH=f"{stub.parent}{os.pathsep}{os.environ['PATH']}")

    def write(self, text, name="uwp-profile.txt"):
        path = self.dir / name
        path.write_text(text)
        return path

    def run_tool(self, tool, *args):
        result = subprocess.run([sys.executable, "-I", str(TOOLS / tool), *map(str, args)],
                                capture_output=True, text=True, env=self.env)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def report(self, text, *args):
        return self.run_tool("profile-report.py", self.write(text), self.dir / "game.map", *args)

    def test_report_split_phases_are_separate_level_phases(self):
        out = self.report(SPLIT)
        self.assertIn("== VibeRant D3D: 3D view (models on): 30 samples, 30.0% of all in levels", out)
        self.assertIn("== VibeRant D3D: 3D view (models off): 20 samples, 20.0% of all in levels", out)
        self.assertIn("== VibeRant D3D: game logic: 50 samples, 50.0% of all in levels", out)
        # Not in-level shares: the driver thread and the title screen
        self.assertIn("== VibeRant D3D: driver thread: 9 samples, driver thread in levels", out)
        self.assertIn("== VibeRant D3D: title and menus: 7 samples, outside levels", out)
        self.assertIn("== all phases in levels: 100 samples", out)
        self.assertIn("VibeRant D3D: 100 samples in levels", out)
        # Functions come from the map: funcA at 0x1004 counts 6 + 4 + 5 = 15 of the 100
        self.assertRegex(out, r"15\.0%\s+funcA")

    def test_report_models_on_and_off_do_not_merge(self):
        out = self.report(SPLIT)
        on = out.split("== VibeRant D3D: 3D view (models on)")[1].split("==")[0]
        off = out.split("== VibeRant D3D: 3D view (models off)")[1].split("==")[0]
        # funcB is 20 of the 30 samples with models on (and 20% of the 100 in levels), funcA 6 + 4
        self.assertRegex(on, r"66\.7%\s+20\.0% all\s+funcB")
        self.assertRegex(on, r"33\.3%\s+10\.0% all\s+funcA")
        self.assertNotIn("funcC", on)
        # funcC is 15 of the 20 without them, funcA 5
        self.assertRegex(off, r"75\.0%\s+15\.0% all\s+funcC")
        self.assertRegex(off, r"25\.0%\s+5\.0% all\s+funcA")
        self.assertNotIn("funcB", off)

    def test_report_legacy_and_software_3d_view_still_work(self):
        out = self.report(LEGACY)
        self.assertIn("== VibeRant D3D: 3D view: 40 samples, 40.0% of all in levels", out)
        self.assertIn("== VibeRant D3D: game logic: 60 samples, 60.0% of all in levels", out)
        out = self.report(SOFTWARE)
        self.assertIn("== Software: 3D view: 75 samples, 75.0% of all in levels", out)

    def annotate(self, text, *args):
        return self.run_tool("annotate-function.py", self.write(text), self.dir / "game.map", self.dir / "game.exe",
                             "funcA", *args)

    def test_annotate_counts_all_phases_by_default(self):
        out = self.annotate(SPLIT + STACKS)
        self.assertEqual(out.splitlines()[0], "funcA: rva 1000-2000 (4096 bytes), 15 samples; by phase: "
                         "VibeRant D3D: 3D view (models on) 10, VibeRant D3D: 3D view (models off) 5")
        self.assertRegex(out, r"\n\s+11\s+1004\s+nop")  # 6 + 5
        self.assertRegex(out, r"\n\s+4\s+1008\s+nop")

    def test_annotate_phase_filter(self):
        out = self.annotate(SPLIT + STACKS, 1, "--phase", "MODELS OFF")
        self.assertEqual(out.splitlines()[0],
                         'funcA: rva 1000-2000 (4096 bytes), 5 samples in phases containing "models off"; '
                         "by phase: VibeRant D3D: 3D view (models off) 5")
        self.assertRegex(out, r"\n\s+5\s+1004\s+nop")
        self.assertNotRegex(out, r"\n\s+[1-9]\d*\s+1008\s+nop")

        out = self.annotate(SPLIT, 1, "--phase", "models on")
        self.assertIn(', 10 samples in phases containing "models on";', out.splitlines()[0])
        self.assertRegex(out, r"\n\s+6\s+1004\s+nop")
        self.assertRegex(out, r"\n\s+4\s+1008\s+nop")

    def test_annotate_phase_filter_matches_nothing(self):
        out = self.annotate(SPLIT, 1, "--phase", "no such phase")
        self.assertIn(", 0 samples in phases containing \"no such phase\"", out.splitlines()[0])

    def test_annotate_phase_may_come_before_the_function(self):
        out = self.run_tool("annotate-function.py", "--phase", "models off", self.write(SPLIT),
                            self.dir / "game.map", self.dir / "game.exe", "funcA")
        self.assertIn(", 5 samples in phases containing", out.splitlines()[0])


if __name__ == "__main__":
    unittest.main()
