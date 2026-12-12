"""Exercise benchmark saves with a real Linux game, stock assets, and a private home."""
from pathlib import Path
import os
import signal
import subprocess
import sys
import tempfile
import time


def run(home, *args, interrupt=False):
    command = [str(Path(sys.argv[1]).resolve()), "-home", str(home), "-win", "-width", "640",
               "-height", "400", "-noaudio", "-skipintro", "-vulkan", "+pauseifunfocused", "off",
               "+fpscap", "300", "+vid_wait", "off", *args]
    log = home / "run.log"
    with log.open("wb") as out, subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT,
                                                start_new_session=True) as game:
        try:
            if interrupt:
                deadline = time.monotonic() + 90
                while b"BENCH: 16 bots" not in log.read_bytes():
                    if game.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError("Bot race did not start")
                    time.sleep(0.2)
                os.killpg(game.pid, signal.SIGTERM)
                # The Linux crash monitor may exit before its game child flushes the log.
                deadline = time.monotonic() + 20
                while b"I_ShutdownSystem(): end of logstream" not in log.read_bytes() and time.monotonic() < deadline:
                    time.sleep(0.1)
            status = game.wait(timeout=90)
            text = log.read_bytes()
            if (not interrupt and status) or b"I_ShutdownSystem(): end of logstream" not in text:
                raise RuntimeError("Game did not shut down cleanly")
            return text
        except BaseException:
            if game.poll() is None:
                os.killpg(game.pid, signal.SIGKILL)
            print(log.read_text(errors="replace")[-1600:], file=sys.stderr)
            raise


with tempfile.TemporaryDirectory() as tmp:
    home = Path(tmp)
    save = home / ".ringracers"
    run(home, "+maxplayers", "9", "+gr_models", "on", "+quit")
    config = save / "ringconfig.cfg"
    paths = [save / "ringdata.dat", save / "ringprofiles.prf"]

    def check_settings():
        expected = {'maxplayers "9"', 'gr_models "On"'}
        missing = expected.difference(config.read_text().splitlines())
        if missing:
            raise RuntimeError(f"Unexpected config, missing {missing}")

    def visited():
        # The stock UBJSON record begins with the visited flags.
        entry = paths[0].read_bytes().split(b"RR_DEATHEGG", 1)[1]
        return entry.split(b"visited", 2)[2][:1]

    check_settings()
    if visited() != b"F":
        raise RuntimeError("Expected an unvisited map in the fresh home")
    result = run(home, "+bench", "bots", "RR_DEATHEGG", "off", "tics=35", "quit",
                 "+addfile", "probe.lua", "+runsoc", "probe.soc")
    for command in (b"addfile", b"runsoc"):
        if b"Stop the benchmark before using " + command not in result:
            raise RuntimeError(f"Benchmark allowed a mod change through {command!r}")
    if b"BENCH: finished after 1 of 1 steps" not in result or visited() != b"F":
        raise RuntimeError("Benchmark failed or marked Death Egg visited")
    check_settings()
    before = [path.read_bytes() for path in paths]
    run(home, "+bench", "bots", "RR_DEATHEGG", "off", "tics=100000", interrupt=True)
    check_settings()
    if before != [path.read_bytes() for path in paths]:
        raise RuntimeError("Interrupted benchmark changed progress")
    print("Benchmark progress and settings preserved")
