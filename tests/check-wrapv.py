#!/usr/bin/env python3
"""Checks that the Xbox (UWP) build compiles the game with -fwrapv.

usage: check-wrapv.py compile-commands COMPILE_COMMANDS.json
       check-wrapv.py block CMAKE_CXX_COMPILER [--source src/CMakeLists.txt]
       check-wrapv.py selftest CMAKE_CXX_COMPILER [--source src/CMakeLists.txt]

The Xbox build is made by clang-cl, which has no -fwrapv of its own: src/CMakeLists.txt passes it through as
`/clang:-fwrapv`, only for clang and only with SRB2_CONFIG_UWP, because MSVC, which builds the official Windows
game, wraps signed overflow anyway (CHANGES.md, "Overflowing math matches the PC game"). Without the flag clang
may widen overflowing arithmetic, and the tests' own harnesses (which compile with -fwrapv themselves) can't notice
it disappear from the game's build.

  compile-commands   reads the compile_commands.json CMake wrote for the real build (the Build workflow runs this
                     after configuring the UWP preset) and fails if any file compiled for the game target (SRB2SDL2)
                     lacks the flag, or fewer than MIN_FILES were found.
  block              configures a small project around the production `if(SRB2_CONFIG_UWP)` block of
                     src/CMakeLists.txt, as it is written there, once with the UWP build switch on and reads
                     the compile options CMake gives the game target. Run with a clang the way the tests are.
  selftest           `block`, then the same with one piece of the production block changed at a time (the line
                     removed, the flag changed, the compiler test pointing at another compiler, the UWP switch
                     renamed); each must lose the flag, or the check isn't tight enough. Also runs
                     `compile-commands` over made-up files, one that is right and several that aren't.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

FLAG = "-fwrapv"
PASSED_TO_CLANG_CL = "/clang:" + FLAG
GAME_TARGET = "SRB2SDL2"
MIN_FILES = 100  # the game compiles several hundred files; fewer means the wrong database
# Only C and C++ files take compiler flags: the target also compiles a Windows resource script (src/win32/Srb2win.rc)
# with the resource compiler, which has no -fwrapv.
SOURCE_SUFFIXES = (".c", ".cc", ".cpp", ".cxx")


def tokens(entry):
    if "arguments" in entry:
        return list(entry["arguments"])
    return entry.get("command", "").split()


def check_compile_commands(path):
    """Returns a list of problems with the compile database at path."""
    entries = json.loads(Path(path).read_text(encoding="utf-8"))
    problems = []
    game = 0
    for entry in entries:
        words = tokens(entry)
        # Which target compiles a file shows in the object file's directory (CMakeFiles/SRB2SDL2.dir/...)
        where = " ".join(words) + " " + entry.get("output", "")
        if GAME_TARGET + ".dir" not in where.replace("\\", "/"):
            continue
        if not entry.get("file", "").lower().endswith(SOURCE_SUFFIXES):
            continue
        game += 1
        if PASSED_TO_CLANG_CL not in words and FLAG not in words:
            problems.append(f"{entry.get('file', '?')} is compiled without {FLAG}")
    if game < MIN_FILES:
        problems.append(f"only {game} files of the {GAME_TARGET} target in {path}; expected at least {MIN_FILES}")
    return problems


def uwp_block(text):
    """The production `if(SRB2_CONFIG_UWP) ... endif()` that holds the UWP build's compile options."""
    marker = "# [UWP]: Settings for the UWP build"
    start = text.index(marker)
    first = text.index("if(SRB2_CONFIG_UWP)", start)
    depth, end = 0, None
    pos = first
    for line in text[first:].splitlines(keepends=True):
        code = line.split("#", 1)[0].strip()
        if re.match(r"if\s*\(", code):
            depth += 1
        elif re.match(r"endif\s*\(", code):
            depth -= 1
            if depth == 0:
                end = pos + len(line)
                break
        pos += len(line)
    if end is None:
        raise ValueError("the UWP block isn't closed")
    return text[first:end]


def configure(block, compiler, uwp=True):
    """Configures a project with the block around a stand-in for the game target; returns its compile options."""
    with tempfile.TemporaryDirectory(prefix="wrapv-") as tmp:
        tmp = Path(tmp)
        (tmp / "stub.cpp").write_text("int main() { return 0; }\n")
        (tmp / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.24)\n"
            "project(wrapv_check LANGUAGES CXX)\n"
            "add_library(LIBUWP INTERFACE)\n"
            f"add_library({GAME_TARGET} STATIC stub.cpp)\n"
            + block + "\n"
            f"get_target_property(options {GAME_TARGET} COMPILE_OPTIONS)\n"
            'file(WRITE "${CMAKE_BINARY_DIR}/options.txt" "${options}")\n')
        run = subprocess.run(
            ["cmake", "-S", str(tmp), "-B", str(tmp / "build"), f"-DCMAKE_CXX_COMPILER={compiler}",
             f"-DSRB2_CONFIG_UWP={'ON' if uwp else 'OFF'}"],
            capture_output=True, text=True)
        if run.returncode:
            raise RuntimeError("configuring the stand-in project failed:\n" + run.stdout + run.stderr)
        return (tmp / "build" / "options.txt").read_text().split(";")


def check_block(source, compiler):
    block = uwp_block(Path(source).read_text(encoding="utf-8"))
    options = configure(block, compiler)
    if PASSED_TO_CLANG_CL not in options:
        return [f"the UWP block of {source} gives the game target {options}, without {PASSED_TO_CLANG_CL}"]
    return []


def selftest(source, compiler):
    text = Path(source).read_text(encoding="utf-8")
    block = uwp_block(text)
    status = 0

    def fail(message):
        nonlocal status
        print("FAIL " + message, file=sys.stderr)
        status = 1

    for problem in check_block(source, compiler):
        fail(problem)

    # Negative controls: the production block with one piece changed. Each must lose the flag.
    line = re.search(r"^[ \t]*target_compile_options\(SRB2SDL2 PRIVATE \"/clang:-fwrapv\"\)\n", block, re.MULTILINE)
    mutations = {
        "the line removed": lambda b: b.replace(line.group(0), "") if line else b,
        "the flag changed": lambda b: b.replace('"/clang:-fwrapv"', '"/clang:-ftrapv"'),
        "passed to clang-cl without its prefix": lambda b: b.replace('"/clang:-fwrapv"', '"-fwrapv"'),
        "for another compiler": lambda b: b.replace('CMAKE_CXX_COMPILER_ID STREQUAL "Clang"', 'CMAKE_CXX_COMPILER_ID STREQUAL "GNU"', 1),
        "under another switch": lambda b: b.replace("if(SRB2_CONFIG_UWP)", "if(SRB2_CONFIG_UWP_NOT)", 1),
    }
    for name, mutate in mutations.items():
        mutated = mutate(block)
        if mutated == block or not line:
            fail(f"negative control ({name}) found nothing to change in the production block")
            continue
        options = configure(mutated, compiler)
        if PASSED_TO_CLANG_CL in options:
            fail(f"negative control ({name}) still gives the game target {PASSED_TO_CLANG_CL}")
        else:
            print(f"negative control ({name}) lost the flag")

    # compile-commands: a database with the flag everywhere passes; each way to lose it fails
    def database(count=150, flagged=lambda i: True, target=GAME_TARGET, style="command"):
        entries = []
        for i in range(count):
            args = ["clang-cl.exe", "/nologo", "/clang:-march=btver2"] + (["/clang:-fwrapv"] if flagged(i) else []) + [
                "/c", f"src/f{i}.cpp", f"/Fosrc\\CMakeFiles\\{target}.dir\\f{i}.cpp.obj"]
            entry = {"directory": "build", "file": f"src/f{i}.cpp", "output": f"src/CMakeFiles/{target}.dir/f{i}.cpp.obj"}
            if style == "command":
                entry["command"] = " ".join(args)
            else:
                entry["arguments"] = args
            entries.append(entry)
        return entries

    with tempfile.TemporaryDirectory(prefix="wrapv-db-") as tmp:
        def problems(entries):
            path = Path(tmp) / "compile_commands.json"
            path.write_text(json.dumps(entries))
            return check_compile_commands(path)

        if problems(database()) or problems(database(style="arguments")):
            fail("a compile database with the flag everywhere was rejected")
        for name, entries in {
            "the flag on no file": database(flagged=lambda i: False),
            "the flag on all but one file": database(flagged=lambda i: i != 77),
            "the flag on arguments of no file": database(flagged=lambda i: False, style="arguments"),
            "too few files": database(count=3),
            "no file of the game target": database(target="other"),
        }.items():
            if problems(entries):
                print(f"negative control ({name}) was rejected")
            else:
                fail(f"negative control ({name}) was accepted")
        # A resource script of the game target doesn't take compiler flags
        resource = {
            "directory": "build", "file": "src/win32/Srb2win.rc",
            "output": f"src/CMakeFiles/{GAME_TARGET}.dir/win32/Srb2win.rc.res",
            "command": f"rc.exe /fosrc\\CMakeFiles\\{GAME_TARGET}.dir\\win32\\Srb2win.rc.res src/win32/Srb2win.rc",
        }
        if problems(database() + [resource]):
            fail("the game target's resource script without the flag was rejected")
        # Other targets' files don't have to have it
        if problems(database() + database(count=5, flagged=lambda i: False, target="monocypher")):
            fail("a file of another target without the flag was rejected")
    return status


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="mode", required=True)
    sub.add_parser("compile-commands").add_argument("path")
    for name in ("block", "selftest"):
        p = sub.add_parser(name)
        p.add_argument("compiler")
        p.add_argument("--source", default=str(Path(__file__).resolve().parent.parent / "src" / "CMakeLists.txt"))
    args = parser.parse_args()
    if args.mode == "compile-commands":
        found = check_compile_commands(args.path)
    elif args.mode == "block":
        found = check_block(args.source, args.compiler)
    else:
        return selftest(args.source, args.compiler)
    for problem in found:
        print("FAIL " + problem, file=sys.stderr)
    if not found:
        print(f"the game is compiled with {FLAG}")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
