#!/usr/bin/env python3
"""Generate small native harnesses from the actual patched engine sources."""

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

from source import Source, syntax as blank_syntax
from title_fixture import generate_fixture
from title_replay import generate_title


# The generic sort that replaced qsort in hw_main.c ends where the sprite sort's banner begins
SORT_MACROS_END = "// --------------------------------------------------------------------------\n// Sort vissprites by distance"


def fixed_mul(engine):
    """Out-of-line FixedMul fallback, omitted when m_fixed.h already defines it inline."""
    return (
        "#if !defined(__M_FIXED__) || defined(__USE_C_FIXEDMUL__)\n"
        + Source(engine / "src/m_fixed.c").function("FixedMul")
        + "#endif\n"
    )


def render(template, parts, output):
    original = template.read_text(encoding="utf-8")
    text = original
    tokens = set(re.findall(r"@@(\w+)@@", original))
    if tokens != set(parts):
        raise ValueError(f"{template}: template tokens and supplied code differ")
    for name, implementation in parts.items():
        # Restore harness locations after the production source's #line directive.
        token = f"@@{name}@@"
        next_line = original.count("\n", 0, original.index(token)) + 2
        text = text.replace(
            token, implementation + f"\n#line {next_line} {json.dumps(template.as_posix())}"
        )
    output.write_text(text, encoding="utf-8")


def check_sight_lifetime(free_level_state, build_sight_lines):
    """The sight line lists must be NULL whenever a level didn't build them.

    P_CrossSubsector walks the packed lists when sightlines isn't NULL. A level whose BSP isn't loaded (P_LoadMapBSP
    loads nothing) must run upstream's loop, so a pointer left from the last level, whose PU_LEVEL memory is freed,
    must never survive: P_FreeLevelState clears both after freeing the level, and P_BuildSightLines clears both before
    its first way out. Comments are stripped first, so a commented-out assignment doesn't count."""
    from source import syntax
    clearing = [re.compile(rf"\b{name}\s*=\s*NULL\s*;") for name in ("sightfirst", "sightlines")]
    free = syntax(free_level_state)
    build = syntax(build_sight_lines)
    for pattern in clearing:
        if len(pattern.findall(free)) != 1:
            raise ValueError(f"P_FreeLevelState must clear the sight line lists once: {pattern.pattern}")
        if len(pattern.findall(build)) != 1:
            raise ValueError(f"P_BuildSightLines must clear the sight line lists once: {pattern.pattern}")
        if not (pattern.search(build) and pattern.search(build).start() < build.index("return")):
            raise ValueError(f"P_BuildSightLines must clear the sight line lists before its first return: {pattern.pattern}")


STAMP_NAMES = re.compile(r"\b(?:linechecks|linecheck_t)\b")
STAMP_AUDITED = ["src/lua_blockmaplib.c", "src/p_maputl.c", "src/p_setup.cpp", "src/p_sight.c", "src/r_state.h"]


def stamp_touchers(texts):
    """The files (by path) that name the line stamps' storage, with comments and strings blanked.

    The stamps live in linechecks[], so any file that names it, or its element type, can read or write one, however it
    spells the access (a nested index, a pointer into the array, an inline function in a header)."""
    return sorted(path for path, text in texts.items() if STAMP_NAMES.search(blank_syntax(text)))


def check_stamp_touchers(texts):
    found = stamp_touchers(texts)
    if found != STAMP_AUDITED:
        raise ValueError("A new reader or writer of the lines' validcount stamps needs the audit in p_maputl.c "
                         "(\"Skipping stamps\"): " + ", ".join(found))


def check_blockmap_search_depth(search_blockmap):
    """The Lua blockmap search (lib_searchBlockmap) must count itself in P_BlockLinesDepth around every call of its callback.

    It reads and writes line stamps while script code runs, so a blocklines walk the script starts must walk eagerly
    (see "Skipping stamps" in p_maputl.c). Comments are stripped first, so a commented-out statement doesn't count."""
    code = blank_syntax(search_blockmap)
    if len(re.findall(r"\bsearchFunc\s*\(", code)) != 1:
        raise ValueError("lib_searchBlockmap must call searchFunc exactly once")
    if not re.search(r"\bP_BlockLinesDepth\+\+\s*;\s*funcret\s*=\s*searchFunc\s*\([^;]*\)\s*;\s*P_BlockLinesDepth--\s*;", code):
        raise ValueError("lib_searchBlockmap must raise P_BlockLinesDepth right before its call of searchFunc and lower it "
                         "right after")
    if len(re.findall(r"\bP_BlockLinesDepth\b", code)) != 2:
        raise ValueError("lib_searchBlockmap must raise and lower P_BlockLinesDepth once each")


def mapped_patch_functions(cache):
    """HWR_GetMappedPatch and what it calls in hw_cache.c (with its lookup table), with the casts the C++ harness needs."""
    code = cache.section("// [ZE]: BEGIN mapped patch lookup cache", "// [ZE]: END mapped patch lookup cache") + "\n"
    code += "\n".join(cache.function(name) for name in [
        "HWR_ColormapGeneration", "HWR_ColormapUnchanged", "HWR_GetMappedPatchWith",
        "HWR_GetMappedPatch", "HWR_GetMappedPatchImmutable"])
    return code.replace(
        "grPatch = patch->hardware;", "grPatch = (GLPatch_t *)patch->hardware;").replace(
        "newMipmap = calloc(", "newMipmap = (GLMipmap_t *)calloc(").replace(
        "newMipmap->colormap = Z_Calloc(", "newMipmap->colormap = (GLColormap_t *)Z_Calloc(")


def function_section(source, name, first, after):
    """Extract a bounded part of one function, retaining production line numbers."""
    code = source.function(name).split("\n", 1)[1].rstrip("\n")
    if code.count(first) != 1:
        raise ValueError(f"{source.path}: {name}: ambiguous or missing start {first!r}")
    start = code.index(first)
    end = code.index(after, start + len(first))
    offset = source.text.index(code)
    return source.annotated(offset + start, offset + end)



def generate_lua_enums(engine, templates, output):
    tables = Source(engine / "src/deh_tables.c")
    lua = Source(engine / "src/deh_lua.c")
    info = Source(engine / "src/info.c")
    sounds = Source(engine / "src/sounds.c")
    game = Source(engine / "src/g_game.c")

    def array(source, start):
        return source.section(start, "\n};") + "};\n"

    # Keep the actual action names and addresses of the unions, without linking the action functions.
    actions = re.sub(r"\{\{A_\w+\}", "{{NULL}", array(tables, "actionpointer_t actionpointers[]"))
    parts = {
        "TABLES": tables.section('#include "doomdef.h"', "actionpointer_t actionpointers[]") + actions
                  + tables.section("const char *const STATE_LIST[]", "const char *const HUDITEMS_LIST[]")
                  + array(tables, "struct int_const_s const INT_CONST[]")
                  + array(info, "char sprnames[NUMSPRITES + 1][5]") + array(info, "char spr2names[NUMPLAYERSPRITES][5]")
                  + array(sounds, "sfxinfo_t S_sfx[NUMSFX]")
                  + re.sub(r"(MT_\w+,\s*)([^}]+)\}", r"\1(precipeffect_t)(\2)}",
                           array(game, "precipprops_t precipprops[MAXPRECIP]"))
                  + array(game, "static gametype_t defaultgametypes[]")
                  + array(game, "gametype_t *gametypes[MAXGAMETYPES+1]")
                  + array(game, "tolinfo_t TYPEOFLEVEL[NUMTOLNAMES]"),
        # Give fr10000 and later placeholders room for their terminator. The production
        # seven-byte rows overlap that byte with the following name during initialization.
        "SOUNDS": sounds.section("char freeslotnames[", "void S_RemoveSoundFx").replace(
            "][7];", "][8];").replace("return 0;", "return sfx_None;"),
        "CONSTANTS": lua.section("#define INT_CONST_SLOTS", "static inline int lib_getenum"),
        "ENUM": lua.function("lib_getenum"),
        "BASELINE": (templates.parent / "fixtures/lua-enum-baseline.c").read_text(encoding="utf-8"),
    }
    render(templates / "lua_enums.cpp.in", parts, output / "lua_enums.cpp")


def generate_lua_constants(engine, templates, output):
    tables = Source(engine / "src/deh_tables.c")
    lua = Source(engine / "src/deh_lua.c")
    parts = {
        "HEADERS": tables.section('#include "doomdef.h"', "char *FREE_STATES"),
        "TABLE": tables.section("struct int_const_s const INT_CONST[]", "\n};") + "};\n",
        "INDEX": lua.section("#define INT_CONST_SLOTS", "static inline int lib_getenum"),
        "LOOKUP": function_section(lua, "lib_getenum", "\t// [ZE]: Replace the full INT_CONST scan", "\n}"),
        "INSTALL": lua.function("LUA_EnumLib"),
    }
    template = templates / "lua_constants.cpp.in"
    render(template, parts, output / "lua_constants.cpp")
    mutations = {
        "last_duplicate": ("INDEX", "if (!constant_index[slot])",
                           "if (constant_index[slot]) constant_index[slot] = entry;\n\t\tif (!constant_index[slot])"),
        "first_bucket": ("INDEX", "if (fastcmp(word, constant_index[slot]->n))", "if (true)"),
        "truncates_full": ("INDEX", "\t\tfor (entry = INT_CONST; entry->n; ++entry)",
                           "\t\tfor (entry = INT_CONST; entry->n && entry - INT_CONST < INT_CONST_SLOTS; ++entry)"),
        "keeps_slots": ("INDEX", "memset(constant_index, 0, sizeof constant_index);", ""),
        "drops_globals": ("LOOKUP", "return LUA_PushGlobals(L, word);", "return 0;"),
        "missing_init": ("INSTALL", "IndexConstants();", ""),
    }
    for name, (part, original, replacement) in mutations.items():
        if parts[part].count(original) != 1:
            raise ValueError("Could not mutate the Lua constant lookup: " + name)
        render(template, {**parts, part: parts[part].replace(original, replacement)},
               output / f"lua_constants_{name}.cpp")


def generate_mobj_interpolation(engine, templates, output):
    fps = Source(engine / "src/r_fps.cpp")
    production = fps.section("static std::vector<mobj_t*> interpolated_mobjs;", "//\n// P_ResetPrecipitationMobjInterpolationState")
    check = " && !R_InterpolationUnchanged(mobj)"
    if production.count(check) != 1:
        raise ValueError("Missing interpolation skip")
    render(templates / "mobj_interpolation.cpp.in", {
        "PRODUCTION": production,
        "BASELINE": (templates.parent / "fixtures/mobj-interpolation-baseline.cpp").read_text(encoding="utf-8"),
        "CONTROL": fps.function("R_UpdateMobjInterpolators").replace("R_UpdateMobjInterpolators", "BrokenUpdate").replace(
            check, " && mobj->x != mobj->old_x"),
    }, output / "mobj_interpolation.cpp")


def generate_mobj_fields(engine, templates, output):
    mobj = Source(engine / "src/lua_mobjlib.c")
    for name, default, top in [("mobj_get", r"NULL", 2), ("mobj_set", r"mobj_opt\s*\[\s*0\s*\]", 3)]:
        code = blank_syntax(mobj.function(name))
        call = re.search(rf"\benum\s+mobj_e\s+field\s*=\s*MobjField\s*\(\s*L\s*,\s*{default}\s*\)\s*;", code)
        settop = re.search(rf"\blua_settop\s*\(\s*L\s*,\s*{top}\s*\)\s*;", code)
        if not call or not settop or call.end() > settop.start() \
                or len(re.findall(r"\bMobjField\s*\(", code)) != 1 \
                or re.search(r"\bLua_optoption\s*\(", code):
            raise ValueError(name + " must resolve its original field/default before changing the Lua stack")
    install = mobj.function("LUA_MobjLib")
    code = blank_syntax(install)
    initialize = re.search(r"\bIndexMobjFields\s*\(\s*\)\s*;", code)
    registration = re.search(r"\bluaL_newmetatable\s*\(", code)
    if not initialize or not registration or initialize.end() > registration.start() \
            or len(re.findall(r"\bIndexMobjFields\s*\(", code)) != 1:
        raise ValueError("LUA_MobjLib must initialize the field index before registering metatables")

    parts = {
        "TABLE": mobj.section("static const char *const mobj_opt[]", "#define MOBJ_FIELD_SLOTS"),
        "INDEX": mobj.section("#define MOBJ_FIELD_SLOTS", "#define UNIMPLEMENTED").replace("_Static_assert", "static_assert"),
        "BASELINE": (templates.parent / "fixtures/mobj-fields-baseline.c").read_text(encoding="utf-8"),
        "INSTALL": install,
    }
    template = templates / "mobj_fields.cpp.in"
    render(template, parts, output / "mobj_fields.cpp")
    mutations = {
        "first_bucket": ("INDEX", "if (fastcmp(mobj_opt[index], name))", "if (true)"),
        "wrong_index": ("INDEX", "return index;", "return index + 1;"),
        "wrong_default": ("INDEX", "def ? luaL_optstring(L, 2, def) : luaL_checkstring(L, 2)",
                          "((void)def, luaL_checkstring(L, 2))"),
        "wrong_argument": ("INDEX", "luaL_checkstring(L, 2)", "luaL_checkstring(L, 1)"),
        "missing_init": ("INSTALL", "IndexMobjFields();", ""),
    }
    for name, (part, original, replacement) in mutations.items():
        if parts[part].count(original) != 1:
            raise ValueError("Could not mutate the mobj field lookup: " + name)
        render(template, {**parts, part: parts[part].replace(original, replacement)},
               output / f"mobj_fields_{name}.cpp")


def generate_lua_key_cache(engine, templates, output):
    """lua_getfield's key cache on the real Lua core, with negative controls that must each fail."""
    def text(name):
        path = engine / "src/blua" / name
        return f'#line 1 "{path.as_posix()}"\n' + path.read_text(encoding="utf-8")
    parts = {"LAPI": text("lapi.c"), "LGC": text("lgc.c"), "LSTATE": text("lstate.c"), "LSTRING": text("lstring.c")}
    # Count actual hits in the test only, including same-content buffers that share a slot.
    parts["LSTRING"] = parts["LSTRING"].replace("return e->ts;", "return (++hits_seen, e->ts);")
    template = templates / "lua_key_cache.cpp.in"
    render(template, parts, output / "lua_key_cache.cpp")
    mutations = {
        # Keep entries across the white flip, so a string can die and be freed while cached.
        "no_atomic_clear": ("LGC", "  luaS_clearcache(g);  /* [ZE]: Strings can become dead now", "  /* [ZE]:"),
        # Keep a closed state's entries.
        "no_close_clear": ("LSTATE", "  luaS_clearcache(g);  /* [ZE]: luaC_freeall", "  /* [ZE]:"),
        # Let one state use another's entry.
        "no_owner": ("LSTRING", "if (e->g == g) {", "(void)g; if (e->g != NULL) {"),
        # Trust the address without comparing the bytes.
        "no_content": ("LSTRING", "if (*a == *b && (size_t)(a - getstr(e->ts)) == e->ts->tsv.len)", "if (1)"),
        # Bypass the cache: the test must see it used.
        "unused": ("LAPI", "luaS_newcached(L, k)", "luaS_new(L, k)"),
    }
    for name, (part, original, replacement) in mutations.items():
        if parts[part].count(original) != 1:
            raise ValueError("Could not mutate the Lua key cache: " + name)
        render(template, {**parts, part: parts[part].replace(original, replacement)},
               output / f"lua_key_cache_{name}.cpp")


def generate_lua_userdata(engine, templates, output):
    """Check the full-userdata shortcut through the public Lua auxiliary API."""
    def text(path):
        return f'#line 1 {json.dumps(path.as_posix())}\n' + path.read_text(encoding="utf-8")

    parts = {
        "LAPI": text(engine / "src/blua/lapi.c"),
        "LAUXLIB": text(engine / "src/blua/lauxlib.c"),
        "BASELINE": text(templates.parent / "fixtures/lua-checkudata-baseline.c"),
    }
    hit = "if (p != NULL) return p;"
    if parts["LAUXLIB"].count(hit) != 1:
        raise ValueError("Could not instrument the Lua userdata fast return")
    parts["LAUXLIB"] = parts["LAUXLIB"].replace(hit, "if (p != NULL) return (++fast_hits, p);")
    template = templates / "lua_userdata.cpp.in"
    render(template, parts, output / "lua_userdata.cpp")
    guard = "if (ttistable(v) && hvalue(v) == uvalue(obj)->metatable) {"
    mutations = {
        "different_metatable": ("LAPI", guard, "if (ttistable(v)) {"),
        "skip_index": ("LAPI", guard, "if (ttisnil(v)) return rawuvalue(obj) + 1;\n      " + guard),
        "no_scratch": ("LAPI", "setobj2s(L, L->top + 1, v);", ""),
        "unused": ("LAUXLIB", "void *p = luaA_tryudata(L, ud, tname);", "void *p = NULL;"),
    }
    for name, (part, original, replacement) in mutations.items():
        if parts[part].count(original) != 1:
            raise ValueError("Could not mutate the Lua userdata checker: " + name)
        render(template, {**parts, part: parts[part].replace(original, replacement)},
               output / f"lua_userdata_{name}.cpp")


def generate_player_extras(engine, templates, output):
    source = Source(engine / "src/lua_playerlib.c")
    parts = {"HELPER": source.section("#define PLAYER_EXTRA_LIMIT", "static int player_get(")}
    for action, fields, guard in (("get", "READS", "if (!plr)"), ("set", "WRITES", "if (constplayer)")):
        body = source.function("player_" + action)
        probe = body.index("static player_extra_cache_t extras;")
        chain = body.index("\n\tif (fastcmp(field,", probe)
        fill = body.index("\n\telse {", chain)
        original = body[chain:fill]
        if body.index(guard) >= probe or original.count("fastcmp(") != original.count("fastcmp(field,"):
            raise ValueError("Recheck player extra-variable dispatch")
        keys = re.findall(r'^\t(?:else )?if \(fastcmp\(field,\s*"(\w+)"\)\)', original, re.M)
        if len(keys) != original.count("fastcmp(") or len(keys) != len(set(keys)):
            raise ValueError("Expected unique, exact player field tests")
        parts[fields] = "\n".join('#ifdef HWRENDER\n\t"fovadd",\n#endif' if k == "fovadd"
                                  else f'\t"{k}",' for k in keys)
        parts[action.upper() + "_PROBE"] = body[probe:chain]
        parts[action.upper() + "_FILL"] = body[body.index("if (slot)", fill):
                                                body.index("lua_getfield(L, LUA_REGISTRYINDEX, LREG_EXTVARS)", fill)]
    parts["CONTROL"] = parts["GET_PROBE"].replace("fastcmp(slot, field)", "*slot")
    render(templates / "player_extra.cpp.in", parts, output / "player_extra.cpp")


def generate_pathfind(engine, templates, output):
    def implementation(source, first):
        start = source.text.index(first)
        code = source.annotated(start, len(source.text))
        # Adapt C's allocation casts and zero initializers for the C++ harness.
        for lhs, typ in [
            ("path->array", "pathfindnode_t *"),
            ("nodesarray", "pathfindnode_t *"),
            ("nodesarrayrealloc", "pathfindnode_t *"),
            ("closedset", "pathfindnode_t **"),
            ("pathfindscratch.nodes", "pathfindnode_t *"),
            ("pathfindscratch.closed", "UINT8 *"),
            ("pathfindscratch.closedset", "pathfindnode_t **"),
            ("pathfindscratch.lookup", "size_t *"),
            ("heap->array", "bheapitem_t *"),
        ]:
            code = re.sub(rf"(?<![\w.])({re.escape(lhs)}\s*=\s*)(Z_(?:Malloc|Calloc|Realloc)\()",
                          rf"\1({typ})\2", code)
        return code.replace("= {0};", "= {};")

    first_capacity = "static const size_t DEFAULT_NODEARRAY_CAPACITY"
    astar = implementation(Source(engine / "src/k_pathfind.c"), first_capacity)
    mark_closed = "pathfindscratch.closed[currentnode - nodesarray] = true;"
    clear_lookup = (
        "pathfindscratch.lookupcapacity = capacity;\n"
        "\t}\n"
        "\tmemset(pathfindscratch.lookup, 0, capacity * sizeof(*pathfindscratch.lookup));"
    )
    rebase = "nodesarrayrealloc[j].camefrom = &nodesarrayrealloc[arrayindex];"
    mutations = {
        "NO_CLOSED_FLAG": (mark_closed, mark_closed.replace("true", "false")),
        "STALE_LOOKUP": (clear_lookup, (
            "pathfindscratch.lookupcapacity = capacity;\n"
            "\t\tmemset(pathfindscratch.lookup, 0, capacity * sizeof(*pathfindscratch.lookup));\n"
            "\t}"
        )),
        "WRONG_REBASE": (rebase, rebase.replace("[arrayindex]", "[0]")),
    }
    for name, (original, _) in mutations.items():
        if astar.count(original) != 1:
            raise ValueError(f"Could not inject the A* {name} negative control")

    render(templates / "pathfind.cpp.in", {
        "HEAP": implementation(Source(engine / "src/k_bheap.c"),
                               "static boolean K_BHeapItemValidate(bheap_t *heap, bheapitem_t *item)\n{"),
        "ASTAR": astar,
        "REFERENCE": implementation(Source(templates.parent / "fixtures/pathfind-baseline.c"), first_capacity),
        **{name: astar.replace(original, replacement) for name, (original, replacement) in mutations.items()},
    }, output / "pathfind.cpp")


def check_waypoint_lifetime(free_level_state, update_all_positions):
    """P_FreeLevelState must clear PU_LEVEL waypoint pointers, and K_UpdateAllPlayerPositions must only arm reuse inside the player loop."""
    from source import syntax
    free = syntax(free_level_state)
    purge = re.search(r"\bZ_FreeTags\s*\(\s*PU_LEVEL\b", free)
    clear = re.search(r"\bK_ClearWaypoints\s*\(\s*\)\s*;", free)
    if not purge or not clear or clear.start() < purge.start():
        raise ValueError("P_FreeLevelState must call K_ClearWaypoints() after freeing PU_LEVEL")
    upd = syntax(update_all_positions)
    begin = re.search(r"\bK_BeginFinishDistanceReuse\s*\(\s*\)\s*;", upd)
    podium = re.search(r"\bK_UpdatePodiumWaypoints\s*\(", upd)
    wp_upd = re.search(r"\bK_UpdatePlayerWaypoints\s*\(", upd)
    if not begin or not podium or not wp_upd or not (podium.start() < begin.start() < wp_upd.start()):
        raise ValueError("K_UpdateAllPlayerPositions must arm finish-distance reuse only when a player reaches K_UpdatePlayerWaypoints")


def generate_waypoint_memo(engine, templates, output):
    setup_free = Source(engine / "src/p_setup.cpp").function("P_FreeLevelState")
    kart_upd = Source(engine / "src/k_kart.c").function("K_UpdateAllPlayerPositions")
    check_waypoint_lifetime(setup_free, kart_upd)
    # Negative controls: removing or commenting out K_ClearWaypoints() or hoisting K_BeginFinishDistanceReuse() must fail.
    for mutated_free in (setup_free.replace("K_ClearWaypoints();", ""), setup_free.replace("K_ClearWaypoints();", "// K_ClearWaypoints();")):
        try:
            check_waypoint_lifetime(mutated_free, kart_upd)
        except ValueError:
            continue
        raise ValueError("The waypoint lifetime check let through a missing K_ClearWaypoints() in P_FreeLevelState")
    hoisted = kart_upd.replace("K_BeginFinishDistanceReuse();", "").replace("INT32 i;", "INT32 i;\n\tK_BeginFinishDistanceReuse();", 1)
    try:
        check_waypoint_lifetime(setup_free, hoisted)
    except ValueError:
        pass
    else:
        raise ValueError("The waypoint lifetime check let through a hoisted K_BeginFinishDistanceReuse()")

    memo = Source(engine / "src/k_waypoint.cpp").section(
        "// [ZE]: BEGIN finish distance reuse", "// [ZE]: END finish distance reuse")
    # Each negative control changes one piece of the production code that the argument relies on.
    snapshot = "\t\t\t|| snap.extravalue1 != mobj->extravalue1 || snap.lastlook != mobj->lastlook)\n\t\t{"
    mutations = {
        "IGNORES_LASTLOOK": (snapshot, "\t\t\t|| snap.extravalue1 != mobj->extravalue1)\n\t\t{"),
        "IGNORES_EXTRAVALUE1": (snapshot, "\t\t\t|| snap.lastlook != mobj->lastlook)\n\t\t{"),
        "IGNORES_Z": ("snap.y != mobj->y || snap.z != mobj->z\n\t\t\t||", "snap.y != mobj->y\n\t\t\t||"),
        "KEEPS_ENTRIES": (
            "\tif (changed)\n\t{\n\t\tstd::fill(finishdistvalid.begin(), finishdistvalid.end(), 0U);\n\t}\n", ""),
        "STORES_FAILURES": ("if (reuse && pathfound == true && finishdistarmed)", "if (reuse && finishdistarmed)"),
        "STORES_UNARMED": (
            "\tif (reuse && pathfound == true && finishdistarmed)\n\t{\n"
            "\t\tfinishdistdist[index] = returnpath->totaldist;\n\t\tfinishdistvalid[index] = 1U;\n\t}\n",
            "\tif (pathfound == true && destinationwaypoint == finishline\n"
            "\t\t&& offset < (uintptr_t)numwaypoints * sizeof(waypoint_t) && finishdistvalid.size() == numwaypoints)\n"
            "\t{\n\t\tconst size_t at = (size_t)(sourcewaypoint - waypointheap);\n"
            "\t\tfinishdistdist[at] = returnpath->totaldist;\n\t\tfinishdistvalid[at] = 1U;\n\t}\n"),
        "READS_UNARMED": ("const bool reuse = (finishdistarmed\n", "const bool reuse = (finishdistsnapshot\n"),
        "IGNORES_IDENTITY": (
            "\t\t|| finishdistheap != waypointheap\n\t\t|| finishdistcount != numwaypoints\n"
            "\t\t|| finishdistfinish != finishline\n\t\t|| finishdistsnaps.size() != numwaypoints);",
            "\t\t|| (void(finishdistheap), void(finishdistcount), void(finishdistfinish), false));"),
        "IGNORES_DEBUG": (
            "\n\t\t&& (cht_debug & DBG_GAMELOGIC) != DBG_GAMELOGIC);", ");"),
        "RESET_KEEPS": (
            "\tfinishdistsnapshot = false;\n\tfinishdistheap = NULL;\n\tfinishdistcount = 0U;\n"
            "\tfinishdistfinish = NULL;\n\tfinishdistsnaps.clear();\n\tfinishdistdist.clear();\n"
            "\tfinishdistvalid.clear();\n", ""),
    }
    for name, (original, replacement) in mutations.items():
        if memo.count(original) != 1:
            raise ValueError(f"Could not inject the finish distance {name} negative control")
    render(templates / "waypoint_memo.cpp.in", {
        "PRODUCTION": memo,
        **{name: memo.replace(original, replacement) for name, (original, replacement) in mutations.items()},
    }, output / "waypoint_memo.cpp")


def generate_target_sight(engine, templates, output):
    """The target HUD's cached sight checks and nametag order (src/k_hud_track_sight.hpp), and what k_hud_track.cpp does with them."""
    from source import syntax
    header = Source(engine / "src/k_hud_track_sight.hpp")
    cache = header.section("// BEGIN SIGHT CACHE", "// END SIGHT CACHE")

    # The cpp must reach P_CheckSight only through the cache (one call, inside is_in_sight, whose looker is the view's
    # player), must ask the nametag's candidate test, then its projection, then its sight, through nametag_shown, and
    # must not keep the earlier is_player_nametag_on_screen that asked for sight before the projection.
    track = Source(engine / "src/k_hud_track.cpp")
    code = syntax(track.text)
    if len(re.findall(r"\bP_CheckSight\s*\(", code)) != 1:
        raise ValueError("k_hud_track.cpp must call P_CheckSight exactly once, in is_in_sight")
    is_in_sight = syntax(track.function("is_in_sight"))
    if not re.search(r"g_sightCache\.check\(\s*stplyr->mo\s*,\s*mobj\s*,[^;]*P_CheckSight\(\s*stplyr->mo\s*,", is_in_sight):
        raise ValueError("is_in_sight must ask the cache about (stplyr->mo, mobj) and call P_CheckSight with the same pair")
    if "is_player_nametag_on_screen" in code:
        raise ValueError("k_hud_track.cpp still has is_player_nametag_on_screen, which asked for sight before the projection")
    draw = syntax(track.function("K_drawTargetHUD"))
    if len(re.findall(r"\bhud_sight::nametag_shown\s*\(", draw)) != 1:
        raise ValueError("K_drawTargetHUD must decide a nametag with hud_sight::nametag_shown exactly once")
    call = draw[draw.index("hud_sight::nametag_shown"):]
    order = [call.find(name) for name in ("is_player_nametag_candidate", "K_ObjectTracking", "is_player_nametag_in_sight")]
    if min(order) < 0 or order != sorted(order):
        raise ValueError("nametag_shown's arguments must be the candidate test, the projection, and the sight check, in that order")
    if "P_CheckSight" in draw or "is_in_sight(" in draw:
        raise ValueError("K_drawTargetHUD must ask for sight only through is_player_nametag_in_sight")
    if "tr.result.onScreen == true" not in call[:call.index("is_player_nametag_in_sight")]:
        raise ValueError("The nametag's projection must say whether it landed on the screen before sight is asked")

    # Each negative control changes one piece of the production code that the argument relies on.
    stamp_fields = ["gametic_", "leveltime_", "levelstart_", "gamemap_", "gamestate_", "sectors_", "numsectors_"]
    stamp_globals = ["gametic", "leveltime", "levelstarttic", "gamemap", "gamestate", "sectors", "numsectors"]
    pose_fields = ["x", "y", "z", "height", "subsector"]
    mutations = {}
    for index, field in enumerate(stamp_fields):
        if index == 0:
            mutations[f"stamp_ignores_{field[:-1]}"] = (
                "return gametic_ == other.gametic_\n\t\t\t&& leveltime_", "return leveltime_")
        else:
            mutations[f"stamp_ignores_{field[:-1]}"] = (f"\n\t\t\t&& {field} == other.{field}", "")
    for index, name in enumerate(stamp_globals):
        stamp = "return {gametic, leveltime, levelstarttic, gamemap, gamestate, sectors, numsectors};"
        values = stamp_globals.copy()
        values[index] = {"sectors": "nullptr", "gamestate": "gamestate_t(0)"}.get(name, "0")
        mutations[f"stamp_reads_no_{name}"] = (stamp, "return {" + ", ".join(values) + "};")
    for index, field in enumerate(pose_fields):
        if index == 0:
            mutations[f"pose_ignores_{field}"] = ("return x == other.x\n\t\t\t&& y", "return y")
        else:
            mutations[f"pose_ignores_{field}"] = (f"\n\t\t\t&& {field} == other.{field}", "")
    mutations.update({
        "key_ignores_looker": ("if (slot.looker == looker && slot.target == target)", "if (slot.target == target)"),
        "key_ignores_target": ("if (slot.looker == looker && slot.target == target)", "if (slot.looker == looker)"),
        "hit_ignores_poses": (
            "if (slot.lookerPose == lookerPose && slot.targetPose == targetPose)", "if (true)"),
        "table_kept_on_change": ("\t\t\tslots_.fill(Slot {});\n", ""),
        "stamp_not_updated": ("\t\t\tstamp_ = now;\n", ""),
        "never_stores": ("\t\t\t*open = Slot {true, looker, target, lookerPose, targetPose, result};\n", ""),
        "stores_true": (
            "*open = Slot {true, looker, target, lookerPose, targetPose, result};",
            "*open = Slot {true, looker, target, lookerPose, targetPose, true};"),
        "sight_before_screen": (
            "\tif (!landsOnScreen())\n\t{\n\t\treturn false;\n\t}\n\n\treturn inSight();",
            "\tif (!inSight())\n\t{\n\t\treturn false;\n\t}\n\n\treturn landsOnScreen();"),
        "sight_without_candidate": (
            "\tif (!candidate())\n\t{\n\t\treturn false;\n\t}\n\n\tif (!landsOnScreen())",
            "\t(void)candidate;\n\tif (!landsOnScreen())"),
        "sight_without_screen": (
            "\tif (!landsOnScreen())\n\t{\n\t\treturn false;\n\t}\n\n\treturn inSight();",
            "\t(void)landsOnScreen;\n\treturn inSight();"),
    })
    for name, (original, replacement) in mutations.items():
        if cache.count(original) != 1:
            raise ValueError(f"Could not inject the target sight {name} negative control")
    namespaces = ""
    for name, (original, replacement) in mutations.items():
        namespaces += f"namespace mutant_{name}\n{{\n{cache.replace(original, replacement)}\nOPS(mutant_{name})\n}}\n\n"
    namespaces += "static const Ops* const mutants[] = {\n" + "".join(
        f"\t&mutant_{name}::ops,\n" for name in mutations) + "};\n"
    render(templates / "target_sight.cpp.in", {"PRODUCTION": cache, "MUTANTS": namespaces}, output / "target_sight.cpp")


def generate_waypoint_best(engine, templates, output):
    waypoint = Source(engine / "src/k_waypoint.cpp")
    production = waypoint.function("K_GetBestWaypointForMobj")
    bound = (
        "\t\t\t\tif (!((closestdist <= lowrad && lowdist <= lowrad && finishline != NULL)\n"
        "\t\t\t\t\t|| (lowdist < closestdist && bestfindist == INT32_MAX)))\n")
    # Each negative control makes the early return wrong in one way: a distance test one step too strict, a branch forgotten,
    # a bound that isn't a lower bound, or a radius rounded the other way.
    mutations = {
        "RADIUS_STRICT": (bound, bound.replace("lowdist <= lowrad", "lowdist < lowrad")),
        "CLOSEST_OFF_BY_ONE": (bound, bound.replace("lowdist < closestdist", "lowdist + 1 < closestdist")),
        "FIRST_BRANCH_ONLY": (
            bound, "\t\t\t\tif (!(closestdist <= lowrad && lowdist <= lowrad && finishline != NULL))\n"),
        "SECOND_BRANCH_ONLY": (
            bound, "\t\t\t\t(void)lowrad;\n\t\t\t\tif (!(lowdist < closestdist && bestfindist == INT32_MAX))\n"),
        "SUM_BOUND": ("(adx > ady) ? adx : ady", "adx + ady"),
        "RADIUS_FLOORED": ("checkwaypoint->mobj->radius / FRACUNIT);\n\n\t\t\t\tif (!(", "checkwaypoint->mobj->radius >> FRACBITS);\n\n\t\t\t\tif (!("),
    }
    for name, (original, replacement) in mutations.items():
        if production.count(original) != 1 or original == replacement:
            raise ValueError(f"Could not inject the waypoint bound {name} negative control")
    entry = "K_GetBestWaypointForMobj(mobj_t *const mobj, waypoint_t *const hint)"
    mutants = []
    for name, (original, replacement) in mutations.items():
        text = production.replace(original, replacement).replace(entry, f"Mutant{name}(mobj_t *const mobj, waypoint_t *const hint)", 1)
        mutants.append((name, text.replace("waypoint_t *Mutant", "static waypoint_t *Mutant", 1)))
    render(templates / "waypoint_best.cpp.in", {
        "FIXED_DIV2": Source(engine / "src/m_fixed.c").function("FixedDiv2"),
        "HYPOT": Source(engine / "src/m_fixed.c").function("FixedHypot"),
        "ENABLED": waypoint.function("K_GetWaypointIsEnabled"),
        "REFERENCE": (templates.parent / "fixtures/waypoint-best-baseline.inc").read_text(encoding="utf-8"),
        "PRODUCTION": production,
        "MUTANTS": "\n".join(text for _, text in mutants),
        "MUTANT_LIST": "\n".join(f"\t\tMutant{name}," for name, _ in mutants),
        "MUTANT_NAMES": "\n".join(f'\t\t"{name}",' for name, _ in mutants),
    }, output / "waypoint_best.cpp")


def generate_texture_anim(engine, templates, output):
    spec = Source(engine / "src/p_spec.c")
    production = spec.function("P_AnimateTextures")
    # Each negative control makes the step wrong in one way. The first loop is the fast path, the second upstream's formula.
    fast_loop = "\t\t\tfor (i = 0; i < anim->numpics; i++)\n"
    fast_write = "\t\t\t\tif (anim->istexture)\n"
    mutations = {
        "GUARD_REMOVED": ("if (step <= UINT32_MAX - (numpics - 1))", "if (1)"),
        "GUARD_ONE_STEP_LOOSE": ("if (step <= UINT32_MAX - (numpics - 1))", "if (step <= UINT32_MAX - (numpics - 2))"),
        "NO_STARTING_REMAINDER": ("\t\t\tstep %= numpics;\n", ""),
        "NO_WRAP_TO_ZERO": ("if (++step == numpics)", "if (++step > numpics)"),
        "WRAP_ONE_EARLY": ("if (++step == numpics)", "if (++step == numpics - 1)"),
        "ISTEXTURE_IGNORED": (fast_write, "\t\t\t\tif (1)\n"),
        "LAST_FRAME_SKIPPED": (fast_loop, "\t\t\tfor (i = 0; i < anim->numpics - 1; i++)\n"),
        "STEP_BEFORE_WRITE": ("\t\t\t\tpic = anim->basepic + step;\n", "\t\t\t\tif (++step == numpics) step = 0;\n\t\t\t\tpic = anim->basepic + step;\n"),
        "NOT_DIVIDED_BY_SPEED": ("step = leveltime/anim->speed;", "step = leveltime;"),
    }
    mutants = []
    for name, (original, replacement) in mutations.items():
        if production.count(original) < 1 or original == replacement:
            raise ValueError(f"Could not inject the texture animation {name} negative control")
        text = production.replace(original, replacement, 1)
        text = text.replace("P_AnimateTextures(void)", f"Mutant{name}(void)", 1)
        mutants.append((name, text))
    render(templates / "texture_anim.cpp.in", {
        "ANIM_T": spec.section("/** Animated texture descriptor", "#if defined(_MSC_VER)"),
        "REFERENCE": (templates.parent / "fixtures/texture-anim-baseline.c").read_text(encoding="utf-8"),
        "PRODUCTION": production,
        "MUTANTS": "\n".join(text for _, text in mutants),
        "MUTANT_LIST": "\n".join(f'\t\t{{"{name}", Mutant{name}}},' for name, _ in mutants),
    }, output / "texture_anim.cpp")


HYPOT_GUARD = re.compile(r"if \(x == INT32_MIN \|\| y == INT32_MIN\)\s*return FixedHypotUpstream\(x, y\);")


def hypot_body(text):
    """A function's body with comments, strings, and whitespace removed, for comparing two copies of the same code."""
    from source import syntax
    code = syntax(text)
    return re.sub(r"\s+", "", code[code.index("{"):])


def check_hypot_routing_once(hypot, upstream, baseline):
    from source import syntax
    code = syntax(hypot)
    guard = HYPOT_GUARD.search(code)
    if not guard or "abs(" in code[:guard.start()]:
        raise ValueError("FixedHypot must send INT32_MIN arguments to FixedHypotUpstream before it takes an abs")
    if hypot_body(upstream) != hypot_body(baseline):
        raise ValueError("FixedHypotUpstream must be upstream's FixedHypot (fixtures/fixed-hypot-baseline.c) unchanged")


def check_hypot_routing(hypot, upstream, baseline):
    """Arguments of exactly INT32_MIN, where abs is undefined without -fwrapv, must never reach the multiplication path:
    FixedHypot tests for them before any abs (after it, a compiler may assume they can't occur) and hands them to an
    out-of-line copy of upstream's function. The hypot_multiplier comparison leaves those arguments out, so this text check
    stands in for it, with controls that must each be rejected."""
    check_hypot_routing_once(hypot, upstream, baseline)
    guard = "\tif (x == INT32_MIN || y == INT32_MIN)\n\t\treturn FixedHypotUpstream(x, y);\n"
    first_abs = "\tx = abs(x);\n"
    if hypot.count(guard) != 1 or hypot.count(first_abs) != 1:
        raise ValueError("Could not inject the FixedHypot routing negative controls")
    controls = {
        "guard removed": (hypot.replace(guard, ""), upstream),
        "guard commented out": (hypot.replace(guard, "/*" + guard + "*/"), upstream),
        "guard after the abs": (hypot.replace(guard, "").replace(first_abs, first_abs + guard), upstream),
        "only x tested": (hypot.replace("x == INT32_MIN || y == INT32_MIN", "x == INT32_MIN"), upstream),
        "copy changed": (hypot, upstream.replace("ANGLE_90", "ANGLE_180")),
        "copy without the swap": (hypot, upstream.replace("if (y > x)", "if (0)")),
    }
    for how, (h, u) in controls.items():
        if (h, u) == (hypot, upstream):
            raise ValueError("Could not inject the FixedHypot routing negative control: " + how)
        try:
            check_hypot_routing_once(h, u, baseline)
        except ValueError:
            continue
        raise ValueError("The FixedHypot routing check let through: " + how)


def generate_hypot_multiplier(engine, templates, output):
    fixed = Source(engine / "src/m_fixed.c")
    production = fixed.section("// [ZE]: FixedHypot's second division", "vector2_t *FV2_Load(")
    table = (engine / "src/t_hypotmul.c").read_text(encoding="utf-8")
    include = '#include "t_hypotmul.c" // [ZE]: Generated by tools/hypotmul.py.\n'
    if production.count(include) != 1:
        raise ValueError("Could not find the multiplier table include in FixedHypot's section")
    # Each negative control makes one piece of the multiplication path wrong.
    entries = re.findall(r"0x[0-9a-f]{16}ULL", table)
    if len(entries) != 2049:
        raise ValueError("The multiplier table does not have 2,049 entries")
    floored = table
    for entry in set(entries):
        floored = floored.replace(entry, "0x%016xULL" % (int(entry[:-3], 16) - 1))
    fast = "\tif (y > 0 && x < HYPOTMUL_FASTLIMIT)\n"
    mutations = {
        "SHIFT_ONE_LESS": (production, production.replace(">> (HYPOTMUL_SHIFT - 64)", ">> (HYPOTMUL_SHIFT - 65)")),
        "SHIFT_ONE_MORE": (production, production.replace(">> (HYPOTMUL_SHIFT - 64)", ">> (HYPOTMUL_SHIFT - 63)")),
        "MULTIPLIER_ROUNDED_DOWN": (production, production.replace(include, floored)),
        "LIMIT_TOO_HIGH": (production, production.replace(fast, "\tif (y > 0 && x < INT32_MAX)\n")),
        "LIMIT_OFF_BY_ONE": (production, production.replace(fast, "\tif (y > 0 && x <= HYPOTMUL_FASTLIMIT + 16384)\n")),
        "INDEX_ONE_BIT_COARSER": (production, production.replace("hypotmultiplier[FixedDiv(y, x)>>DBITS]", "hypotmultiplier[(FixedDiv(y, x)>>DBITS) & ~1]")),
        "NEIGHBORING_ENTRY": (production, production.replace("hypotmultiplier[FixedDiv(y, x)>>DBITS]", "hypotmultiplier[(FixedDiv(y, x)>>DBITS) ? (FixedDiv(y, x)>>DBITS) - 1 : 0]")),
        "DIVIDEND_IN_32_BITS": (production, production.replace("((UINT64)x) << FRACBITS", "(UINT64)((UINT32)x << FRACBITS)")),
    }
    for name, (original, replacement) in mutations.items():
        if replacement == original:
            raise ValueError(f"Could not inject the FixedHypot {name} negative control")
    if fast not in production:
        raise ValueError("Could not find the multiplication path's condition")
    check_hypot_routing(fixed.function("FixedHypot"), fixed.function("FixedHypotUpstream"),
                        (templates.parent / "fixtures/fixed-hypot-baseline.c").read_text(encoding="utf-8"))
    renamed = ("FixedHypot", "FixedHypotUpstream", "hypotmultiplier")

    def version(space, text):
        return ("".join(f"#define {name} {space}_{name}\n" for name in renamed) + text + "\n"
                + (f"static const int64_t {space}_fastlimit = HYPOTMUL_FASTLIMIT;\n" if space == "prod" else "")
                + "".join(f"#undef {name}\n" for name in renamed + ("HYPOT_MULHI", "HYPOTMUL_FASTLIMIT", "HYPOTMUL_SHIFT")))

    blocks = [version("prod", production)]
    listing = ['\t\t{"production", prod_FixedHypot},']
    for name, (_, text) in mutations.items():
        space = "mut_" + name.lower()
        blocks.append(version(space, text))
        listing.append(f'\t\t{{"{name}", {space}_FixedHypot}},')
    render(templates / "hypot_multiplier.cpp.in", {
        "FIXED_DIV2": fixed.function("FixedDiv2"),
        "REFERENCE": (templates.parent / "fixtures/fixed-hypot-baseline.c").read_text(encoding="utf-8"),
        "VERSIONS": "\n".join(blocks),
        "VARIANT_LIST": "\n".join(listing),
    }, output / "hypot_multiplier.cpp")


def generate_angle_fixed(engine, templates, output):
    tables = Source(engine / "src/tables.c")
    production = tables.section("// [ZE]: AngleFixed's table.", "static FUNCMATH angle_t AngleAdj(")
    # Each negative control makes one piece of the table or the multiplication wrong.
    mutations = {
        "BIT_12_ROUNDED_UP": ("\t22, 23, 24, 25, 27, 28, 29, 30, 33, 34, 35, 36, 38, 39, 40, 41,",
                              "\t23, 24, 25, 26, 28, 29, 30, 31, 34, 35, 36, 37, 39, 40, 41, 42,"),
        "LAST_ENTRY": ("38, 39, 40, 41,", "38, 39, 40, 42,"),
        "FIRST_ROW_ENTRY": (" 0,  1,  2,  3,  5,  6,  7,  8, 11,", " 0,  1,  2,  3,  5,  6,  7,  9, 11,"),
        "HIGH_SHIFT_12": ("(af >> 13) * 45u", "(af >> 12) * 45u"),
        "HIGH_SHIFT_14": ("(af >> 13) * 45u", "(af >> 14) * 45u"),
        "HIGH_WEIGHT_46": ("(af >> 13) * 45u", "(af >> 13) * 46u"),
        "INDEX_SHIFT_9": ("kAngleFixedLow[(af >> 8) & 31u]", "kAngleFixedLow[(af >> 9) & 31u]"),
        "INDEX_SHIFT_7": ("kAngleFixedLow[(af >> 8) & 31u]", "kAngleFixedLow[(af >> 7) & 31u]"),
        "INDEX_MASK_15": ("kAngleFixedLow[(af >> 8) & 31u]", "kAngleFixedLow[(af >> 8) & 15u]"),
        "LOW_BYTE_ADDED": ("kAngleFixedLow[(af >> 8) & 31u]", "kAngleFixedLow[(af >> 8) & 31u] + ((af >> 7) & 1u)"),
    }
    for name, (original, replacement) in mutations.items():
        if production.count(original) != 1 or original == replacement:
            raise ValueError(f"Could not inject the AngleFixed {name} negative control")
    renamed = ("AngleFixed", "kAngleFixedLow")

    def version(space, text):
        return ("".join(f"#define {name} {space}_{name}\n" for name in renamed) + text + "\n"
                + "".join(f"#undef {name}\n" for name in renamed))

    blocks = [version("prod", production)]
    listing = ['\t\t{"production", prod_AngleFixed},']
    for name, (original, replacement) in mutations.items():
        space = "mut_" + name.lower()
        blocks.append(version(space, production.replace(original, replacement)))
        listing.append(f'\t\t{{"{name}", {space}_AngleFixed}},')
    render(templates / "angle_fixed.cpp.in", {
        "REFERENCE": (templates.parent / "fixtures/angle-fixed-baseline.c").read_text(encoding="utf-8"),
        "VERSIONS": "\n".join(blocks),
        "VARIANT_LIST": "\n".join(listing),
    }, output / "angle_fixed.cpp")


def generate_fixed_angle(engine, templates, output):
    tables = Source(engine / "src/tables.c")
    production = tables.section("static FUNCMATH angle_t AngleAdj(", "angle_t AngleDelta(")
    # Each negative control makes one piece of the quotient, the table, or AngleAdj wrong.
    mutations = {
        "REMAINDER_44_ONCE": ("24, 24, 25, 26, 27, 28, 28, 29, 30, 31, 32, 32, 32,", "24, 24, 25, 26, 27, 28, 28, 29, 30, 31, 32, 32, 31,"),
        "REMAINDER_43": ("24, 24, 25, 26, 27, 28, 28, 29, 30, 31, 32, 32, 32,", "24, 24, 25, 26, 27, 28, 28, 29, 30, 31, 32, 31, 32,"),
        "REMAINDER_10_ONCE": (" 8,  8,  8,  9,", " 8,  8,  7,  9,"),
        "REMAINDER_5_ONCE": (" 4,  4,  5,  6,", " 4,  5,  5,  6,"),
        "REMAINDER_22": ("16, 16, 16, 17,", "16, 16, 17, 17,"),
        "FIRST_ENTRY": ("\t 0,  1,  2,  3,  4,", "\t 1,  1,  2,  3,  4,"),
        "LOW_SHIFT_7": ("<< 8)", "<< 7)"),
        "LOW_SHIFT_9": ("<< 8)", "<< 9)"),
        "HIGH_SHIFT_12": ("q << 13", "q << 12"),
        "HIGH_SHIFT_14": ("q << 13", "q << 14"),
        "DIVISOR_44": ("ufa / 45u;\n\tconst UINT32 r = ufa - q * 45u;", "ufa / 44u;\n\tconst UINT32 r = ufa - q * 44u;"),
        "INT32_MIN_NOT_ZERO": ("\tif (fa == 0 || fa == INT32_MIN)\n\t\treturn 0;\n",
                               "\tif (fa == 0)\n\t\treturn 0;\n\tif (fa == INT32_MIN)\n\t\treturn ANGLE_90;\n"),
        "NEGATIVE_NOT_INVERTED": ("return (fa < 0) ? InvAngle(ra) : ra;", "return ra;"),
        "ABSOLUTE_VALUE_DROPPED": ("(fa < 0) ? (UINT32)(-fa) : (UINT32)fa", "(UINT32)fa"),
        "ADJUSTMENT_DROPPED": ("\tif (ra == 0)\n\t\treturn AngleAdj(fa, 180*FRACUNIT, 0);\n\n", ""),
        "ADJUSTMENT_WEIGHT_90": ("AngleAdj(fa, 180*FRACUNIT, 0)", "AngleAdj(fa, 90*FRACUNIT, 0)"),
        "ADJUSTMENT_DIVISOR": ("FixedDiv(fa, wf*2)", "FixedDiv(fa, wf)"),
        "ADJUSTMENT_REMAINDER": ("fa % (wf*2)", "fa % (wf*2 + 1)"),
        "ADJUSTMENT_NEGATIVE_NOT_INVERTED": ("\tif (fan)\n\t\treturn InvAngle(ra);\n\telse\n\t\treturn ra;", "\t(void)fan;\n\treturn ra;"),
    }
    for name, (original, replacement) in mutations.items():
        if production.count(original) != 1 or original == replacement:
            raise ValueError(f"Could not inject the FixedAngle {name} negative control")
    renamed = ("AngleAdj", "FixedAngleC", "FixedAngle", "kFixedAngleLow")

    def version(space, text):
        # FixedAngleC calls FixedAngle, which tables.h declares under its own name only.
        return ("".join(f"#define {name} {space}_{name}\n" for name in renamed) + "angle_t FixedAngle(fixed_t fa);\n" + text + "\n"
                + "".join(f"#undef {name}\n" for name in renamed))

    blocks = [version("prod", production)]
    listing = ['\t\t{"production", prod_FixedAngle, prod_FixedAngleC},']
    for name, (original, replacement) in mutations.items():
        space = "mut_" + name.lower()
        blocks.append(version(space, production.replace(original, replacement)))
        listing.append(f'\t\t{{"{name}", {space}_FixedAngle, {space}_FixedAngleC}},')
    render(templates / "fixed_angle.cpp.in", {
        "FIXED_MUL": fixed_mul(engine),
        "FIXED_DIV2": Source(engine / "src/m_fixed.c").function("FixedDiv2"),
        "REFERENCE": (templates.parent / "fixtures/fixed-angle-baseline.c").read_text(encoding="utf-8"),
        "VERSIONS": "\n".join(blocks),
        "VARIANT_LIST": "\n".join(listing),
    }, output / "fixed_angle.cpp")

def generate_line_opening(engine, templates, output):
    maputl = Source(engine / "src/p_maputl.c")
    slopes = Source(engine / "src/p_slopes.c")
    helpers = maputl.section("// [ZE]: P_LineOpening's closest point on the line", "void P_LineOpening(")
    production = helpers + maputl.function("P_LineOpening")
    # Each negative control makes one read of the point, or one height, wrong.
    mutations = {
        "NO_POINT_FOR_SECTOR_CEILING_SLOPE": (
            "\tP_LineOpeningCross(linedef, cross, has_cross);\n\treturn P_GetSlopeZAt(sector->c_slope, cross->x, cross->y);",
            "\treturn P_GetSlopeZAt(sector->c_slope, cross->x, cross->y);"),
        "NO_POINT_FOR_SECTOR_FLOOR_SLOPE": (
            "\tP_LineOpeningCross(linedef, cross, has_cross);\n\treturn P_GetSlopeZAt(sector->f_slope, cross->x, cross->y);",
            "\treturn P_GetSlopeZAt(sector->f_slope, cross->x, cross->y);"),
        "NO_POINT_FOR_FFLOOR_BOTTOM_SLOPE": (
            "\tP_LineOpeningCross(linedef, cross, has_cross);\n\treturn P_GetSlopeZAt(*rover->b_slope, cross->x, cross->y);",
            "\treturn P_GetSlopeZAt(*rover->b_slope, cross->x, cross->y);"),
        "NO_POINT_FOR_FFLOOR_TOP_SLOPE": (
            "\tP_LineOpeningCross(linedef, cross, has_cross);\n\treturn P_GetSlopeZAt(*rover->t_slope, cross->x, cross->y);",
            "\treturn P_GetSlopeZAt(*rover->t_slope, cross->x, cross->y);"),
        "NO_POINT_FOR_MIDTEXTURE": (
            "\t\t\tP_LineOpeningCross(linedef, &cross, &has_cross); // [ZE]\n", ""),
        "FLAT_CEILING_READS_FLOOR": ("return sector->ceilingheight;", "return sector->floorheight;"),
        "FLAT_FLOOR_READS_CEILING": ("return sector->floorheight;", "return sector->ceilingheight;"),
        "FLAT_FFLOOR_BOTTOM_READS_TOP": ("return *rover->bottomheight;", "return *rover->topheight;"),
        "FLAT_FFLOOR_TOP_READS_BOTTOM": ("return *rover->topheight;", "return *rover->bottomheight;"),
        "POINT_FOR_FLAT_CEILING": (
            "\tif (!sector->c_slope)\n\t\treturn sector->ceilingheight;\n\n\tP_LineOpeningCross(linedef, cross, has_cross);",
            "\tP_LineOpeningCross(linedef, cross, has_cross);\n\tif (!sector->c_slope)\n\t\treturn sector->ceilingheight;\n"),
        "POINT_FOR_FLAT_FFLOOR_TOP": (
            "\tif (!*rover->t_slope)\n\t\treturn *rover->topheight;\n\n\tP_LineOpeningCross(linedef, cross, has_cross);",
            "\tP_LineOpeningCross(linedef, cross, has_cross);\n\tif (!*rover->t_slope)\n\t\treturn *rover->topheight;\n"),
        "POINT_NOT_REMEMBERED": ("\t\t*has_cross = true;\n", ""),
        "POINT_AT_SWAPPED_COORDINATES": (
            "P_ClosestPointOnLine(g_tm.x, g_tm.y, linedef, cross);", "P_ClosestPointOnLine(g_tm.y, g_tm.x, linedef, cross);"),
        "POINT_FOR_EVERY_TWO_SIDED_LINE": (
            "\t// [ZE]: upstream called P_ClosestPointOnLine(g_tm.x, g_tm.y, linedef, &cross) here; see P_LineOpeningCross.\n"
            "\t// Keep upstream's call when a vertex delta wraps to INT32_MIN, where R_PointToDist2's FixedHypot reads tantoangle out of bounds.\n"
            "\tif ((UINT32)linedef->v1->x - (UINT32)linedef->v2->x == 0x80000000u\n"
            "\t\t|| (UINT32)linedef->v1->y - (UINT32)linedef->v2->y == 0x80000000u)\n"
            "\t{\n"
            "\t\tP_LineOpeningCross(linedef, &cross, &has_cross);\n"
            "\t}\n",
            "\tP_LineOpeningCross(linedef, &cross, &has_cross);\n"),
        # Keep the call count and arguments, but put a height query before the fault.
        "LATE_INT32_MIN_POINT": (
            "\t\tP_LineOpeningCross(linedef, &cross, &has_cross);\n\t}\n\n\t// Treat polyobjects",
            "\t\tif (!mobj || linedef->polyobj || !linedef->frontsector->c_slope)\n"
            "\t\t\tP_LineOpeningCross(linedef, &cross, &has_cross);\n\t}\n\n\t// Treat polyobjects"),
        "NO_INT32_MIN_X_GUARD": (
            "(UINT32)linedef->v1->x - (UINT32)linedef->v2->x == 0x80000000u",
            "0"),
        "NO_INT32_MIN_Y_GUARD": (
            "(UINT32)linedef->v1->y - (UINT32)linedef->v2->y == 0x80000000u",
            "0"),
        "BACK_CEILING_FROM_FRONT": (
            "topedge[BACK]  = P_LineOpeningSectorCeilingZ(back,", "topedge[BACK]  = P_LineOpeningSectorCeilingZ(front,"),
        "BACK_FLOOR_FROM_FRONT": (
            "botedge[BACK]  = P_LineOpeningSectorFloorZ(back,", "botedge[BACK]  = P_LineOpeningSectorFloorZ(front,"),
    }
    for name, (original, replacement) in mutations.items():
        if production.count(original) != 1 or original == replacement:
            raise ValueError(f"Could not inject the P_LineOpening {name} negative control")
    renamed = ("P_LineOpening", "P_LineOpeningCross", "P_LineOpeningSectorCeilingZ", "P_LineOpeningSectorFloorZ",
               "P_LineOpeningFFloorBottomZ", "P_LineOpeningFFloorTopZ")

    def version(space, text):
        return ("".join(f"#define {name} {space}_{name}\n" for name in renamed) + text + "\n"
                + "".join(f"#undef {name}\n" for name in renamed))

    blocks = [version("prod", production)]
    listing = ['\t{"production", prod_P_LineOpening},']
    for name, (original, replacement) in mutations.items():
        space = "mut_" + name.lower()
        blocks.append(version(space, production.replace(original, replacement)))
        listing.append(f'\t{{"{name}", {space}_P_LineOpening}},')
    render(templates / "line_opening.cpp.in", {
        "FIXED_MUL": fixed_mul(engine),
        "SLOPES": "\n".join(slopes.function(name) for name in [
            "P_GetSlopeZAt", "P_GetSectorFloorZAt", "P_GetSectorCeilingZAt", "P_GetFFloorTopZAt", "P_GetFFloorBottomZAt"]),
        "FOFOPENING": maputl.function("P_FoFOpening"),
        "MIDTEXTURE": maputl.function("P_MidtextureIsSolid"),
        "REFERENCE": (templates.parent / "fixtures/line-opening-baseline.c").read_text(encoding="utf-8"),
        "VERSIONS": "\n".join(blocks),
        "VARIANT_LIST": "\n".join(listing),
    }, output / "line_opening.cpp")


def generate_thing_dist_bounds(engine, templates, output):
    fixed = Source(engine / "src/m_fixed.c")
    main = Source(engine / "src/r_main.cpp")
    things = Source(engine / "src/r_things.cpp")
    production = things.section("boolean R_ThingWithinDist (mobj_t *thing, fixed_t limit_dist)", "/* Check if precipitation may be drawn")
    flag = re.findall(r"^\s*MF_DRAWFROMFARAWAY\s*=\s*(1<<\d+),", (engine / "src/p_mobj.h").read_text(encoding="utf-8"), re.MULTILINE)
    if len(flag) != 1:
        raise ValueError("Could not read MF_DRAWFROMFARAWAY from p_mobj.h")
    # Each negative control makes one piece of the argument wrong. The replacements are code that occurs once in the production text
    # (comments aside), and an unsigned negation stands where a mutant would negate INT32_MIN (undefined, so not a check).
    early = "\tif (!limit_dist || (thing->flags & MF_DRAWFROMFARAWAY))\n"
    guard = "\tif (dx != INT32_MIN && dy != INT32_MIN)\n"
    lower = "\t\tif (hi > limit_dist)\n\t\t{\n\t\t\treturn false;\n"
    upper = "\t\tif (hi < (46340 << 14) && (UINT32)hi + (UINT32)lo <= (UINT32)limit_dist)\n"
    final = "\treturn R_PointToDist(thing->x, thing->y) <= limit_dist;\n"
    wrap_x = "\t\tconst fixed_t ax = dx < 0 ? -dx : dx;\n"
    wrap_y = "\t\tconst fixed_t ay = dy < 0 ? -dy : dy;\n"
    unsafe_x = "\t\tconst fixed_t ax = dx < 0 ? (fixed_t)(0u - (UINT32)dx) : dx;\n"
    unsafe_y = "\t\tconst fixed_t ay = dy < 0 ? (fixed_t)(0u - (UINT32)dy) : dy;\n"
    mutations = {
        "FLAG_NOT_TESTED": (early, "\tif (!limit_dist)\n"),
        "ZERO_LIMIT_NOT_TESTED": (early, "\tif (thing->flags & MF_DRAWFROMFARAWAY)\n"),
        "WRONG_FLAG": (early, "\tif (!limit_dist || (thing->flags & (MF_DRAWFROMFARAWAY << 1)))\n"),
        "ALWAYS_WITHIN": (early, "\tif (1)\n"),
        "DELTA_MIN_NOT_EXCLUDED": [(guard, "\tif (1)\n"), (wrap_x, unsafe_x), (wrap_y, unsafe_y)],
        "ONLY_DY_EXCLUDED": [(guard, "\tif (dy != INT32_MIN)\n"), (wrap_x, unsafe_x), (wrap_y, unsafe_y)],
        "ONLY_DX_EXCLUDED": [(guard, "\tif (dx != INT32_MIN)\n"), (wrap_x, unsafe_x), (wrap_y, unsafe_y)],
        "LOWER_BOUND_AT_LIMIT": (lower, lower.replace("hi > limit_dist", "hi >= limit_dist")),
        "LOWER_BOUND_PAST_LIMIT": (lower, lower.replace("hi > limit_dist", "hi - 1 > limit_dist")),
        "LOWER_BOUND_ANSWERS_TRUE": (lower, lower.replace("return false;", "return true;")),
        "LOWER_BOUND_ON_SMALLER": ("const fixed_t hi = ax > ay ? ax : ay;", "const fixed_t hi = ax > ay ? ay : ax;"),
        "UPPER_BOUND_ON_LARGER": ("const fixed_t lo = ax > ay ? ay : ax;", "const fixed_t lo = ax > ay ? ax : ay;"),
        "SATURATION_GUARD_REMOVED": (upper, upper.replace("hi < (46340 << 14) && ", "")),
        "SATURATION_GUARD_INCLUSIVE": (upper, upper.replace("hi < (46340 << 14)", "hi <= (46340 << 14)")),
        "SATURATION_GUARD_LOOSE": (upper, upper.replace("(46340 << 14)", "(46341 << 14)")),
        "UPPER_BOUND_STRICT": (upper, upper.replace("<= (UINT32)limit_dist", "< (UINT32)limit_dist")),
        "UPPER_BOUND_WITHOUT_LO": (upper, upper.replace("(UINT32)hi + (UINT32)lo", "(UINT32)hi + 0 * (UINT32)lo")),
        "UPPER_BOUND_QUARTER_LO": (upper, upper.replace("(UINT32)hi + (UINT32)lo", "(UINT32)hi + ((UINT32)lo >> 2)")),
        "UPPER_BOUND_ANSWERS_FALSE": (upper, upper + "\t\t{\n\t\t\treturn false;\n\t\t}\n\t\tif (0)\n"),
        "FINAL_STRICT": (final, "\treturn R_PointToDist(thing->x, thing->y) < limit_dist;\n"),
        "FINAL_ALWAYS_WITHIN": (final, "\t(void)R_PointToDist(thing->x, thing->y);\n\treturn true;\n"),
        "DISTANCE_FIRST": ("\tif (!limit_dist || (thing->flags & MF_DRAWFROMFARAWAY))\n", "\t(void)R_PointToDist(thing->x, thing->y);\n\tif (!limit_dist || (thing->flags & MF_DRAWFROMFARAWAY))\n"),
    }
    code = blank_syntax(production)
    mutations = {name: edit if isinstance(edit, list) else [edit] for name, edit in mutations.items()}
    for name, edits in mutations.items():
        for original, replacement in edits:
            if production.count(original) != 1 or code.count(original) != 1 or original == replacement:
                raise ValueError(f"Could not inject the R_ThingWithinDist {name} negative control")
    renamed = ("R_ThingWithinDist",)

    def version(space, text):
        return ("".join(f"#define {name} {space}_{name}\n" for name in renamed) + text + "\n"
                + "".join(f"#undef {name}\n" for name in renamed))

    blocks = [version("prod", production)]
    listing = ['\t\t{"production", prod_R_ThingWithinDist},']
    for name, edits in mutations.items():
        space = "mut_" + name.lower()
        text = production
        for original, replacement in edits:
            text = text.replace(original, replacement, 1)
        blocks.append(version(space, text))
        listing.append(f'\t\t{{"{name}", {space}_R_ThingWithinDist}},')
    render(templates / "thing_dist_bounds.cpp.in", {
        "FIXED_DIV2": fixed.function("FixedDiv2"),
        "FIXED_HYPOT": fixed.section("// [ZE]: FixedHypot's second division", "vector2_t *FV2_Load("),
        "POINT_TO_DIST": main.function("R_PointToDist2") + main.function("R_PointToDist"),
        "FLAG": f"static const UINT32 MF_DRAWFROMFARAWAY = {flag[0]};\n",
        "REFERENCE": (templates.parent / "fixtures/thing-dist-baseline.c").read_text(encoding="utf-8"),
        "VERSIONS": "\n".join(blocks),
        "VARIANT_LIST": "\n".join(listing),
    }, output / "thing_dist_bounds.cpp")


def generate_render_plane_verts(engine, templates, output):
    main = Source(engine / "src/hardware/hw_main.c")
    production = main.function("HWR_PlaneScale") + main.function("HWR_FillPlaneVerts")
    parts = {"PRODUCTION": production, "REFERENCE": (templates.parent / "fixtures/render-plane-verts-baseline.c").read_text()}
    # The real assignment chain must preserve signed texture dimensions before the fast-path test.
    parts["DIM_DECL"] = function_section(main, "HWR_RenderPlane", "float fflatwidth =", "INT32 flatflag")
    parts["DIM_LOAD"] = function_section(main, "HWR_RenderPlane", "fflatwidth = flatw = textures", "\n\t\t\t}")
    parts["DIM_SCALE"] = function_section(main, "HWR_RenderPlane", "const boolean pow2_dims =", "if (!texflat)")
    render(templates / "render_plane_verts.cpp.in", parts, output / "render_plane_verts.cpp")
    mutations = {
        "wrong_t": ("-(HWR_PlaneScale(vy, invh))", "(HWR_PlaneScale(vy, invh))", 1),
        "nonpow_multiply": ("if (pow2_dims)", "if (true)", 1),
        "no_flatref": ("- flatxref", "- 0.0f", 2),
        "no_slope": ("if (slope)", "if (false)", 1),
        "contract_unsafe": ("HWR_PlaneScale(vx, invw)", "(vx * invw)", 2),
    }
    for name, (old, new, count) in mutations.items():
        if production.count(old) != count:
            raise ValueError("Could not mutate plane vertices: " + name)
        render(templates / "render_plane_verts.cpp.in", {**parts, "PRODUCTION": production.replace(old,new)}, output / ("render_plane_verts_" + name + ".cpp"))


def generate_blended_texture(engine, templates, output):
    color = Source(engine / "src/k_color.c")
    model = Source(engine / "src/hardware/hw_md2.c")
    production = model.function("HWR_CreateBlendedTexture")
    def cpp(text):
        # Only C-to-C++ pointer conversions; all pixel arithmetic is unmodified.
        return text.replace("= gpatch->hardware;", "= (GLPatch_t *)gpatch->hardware;").replace("= blendgpatch->hardware;", "= (GLPatch_t *)blendgpatch->hardware;").replace("= hwrPatch->mipmap->data;", "= (RGBA_t *)hwrPatch->mipmap->data;").replace("= hwrBlendPatch->mipmap->data;", "= (RGBA_t *)hwrBlendPatch->mipmap->data;")
    reference_color = (templates.parent / "fixtures/color-luminance-baseline.c").read_text().replace("K_ColorRelativeLuminance", "FrozenLuminance").replace("K_HitlagColorValue", "FrozenHitlag")
    reference = (templates.parent / "fixtures/blended-texture-baseline.c").read_text().replace("HWR_CreateBlendedTexture", "FrozenBlend").replace("K_HitlagColorValue", "FrozenHitlag")
    parts = {
        "MACRO": model.section("#define BlendLuminance(r, g, b)", "static void HWR_CreateBlendedTexture"),
        "COLOR": color.section("// [ZE]: Preserve upstream's green-derived blue term", "// [ZE]: End exact luminance terms."),
        "HITLAG": color.function("K_HitlagColorValue"),
        "PRODUCTION": cpp(production), "REFERENCE_COLOR": reference_color,
        "REFERENCE": cpp(reference),
    }
    render(templates / "blended_texture_fast.cpp.in", parts, output / "blended_texture_fast.cpp")
    mutations = {
        "bad_hitlag_key": ("const UINT16 key = (UINT16)((image->s.red << 8) | image->s.green);", "const UINT16 key = 0;"),
        "wrong_gradient": ("blendcolor = gradient_lut[brightness];", "blendcolor = gradient_lut[brightness ^ 1];"),
        "wrong_rainbow": ("colorbright = rainbow_bright[brightness];", "colorbright = 1;"),
    }
    for name, (old,new) in mutations.items():
        if production.count(old) != 1:
            raise ValueError("Could not mutate blended texture: " + name)
        render(templates / "blended_texture_fast.cpp.in", {**parts, "PRODUCTION": cpp(production.replace(old,new))}, output / ("blended_texture_fast_" + name + ".cpp"))


def generate(engine, output):
    output.mkdir(parents=True, exist_ok=True)
    templates = Path(__file__).parent / "templates"
    zone = Source(engine / "src/z_zone.cpp")
    render(templates / "zone-tags.cpp.in", {
        "BLOCKS": zone.section("#define ZONEID ", "static constexpr size_t kLevelLargePoolBlockSize"),
        "ALLOCATOR": "\n".join(zone.function(name) for name in ("Z_Free2", "xm", "Z_Malloc2")),
        "CHECK": zone.function("Z_CheckHeap"),
        "FREE": zone.function("Z_FreeTags"),
        "ITERATE": zone.function("Z_IterateTags"),
    }, output / "zone-tags.cpp")
    wad = Source(engine / "src/w_wad.cpp")
    render(templates / "archive-load.cpp.in", {
        "TYPES": wad.section("typedef struct\n{\n\tconst char *name;\n\tsize_t len;", "// Must be a power"),
        "READERS": wad.section("/** Detect a file type.", "//  Allocate a wadfile"),
        "VERIFY": wad.function("W_VerifyNMUSlumps"),
        "INIT": wad.section("UINT16 W_InitFile(const char *filename", "\n\t//\n\t// set up caching"),
        "SHUTDOWN": wad.function("W_Shutdown"),
        "SHADER": wad.function("W_InitShaderLookup"),
        "MULTIPLE": wad.function("W_InitMultipleFiles"),
        "READ": wad.section("static void W_SeekLumpData(", "size_t W_ReadLumpHeader(lumpnum_t"),
    }, output / "archive-load.cpp")
    walk = Source(engine / "src/filesrch.c").section("static const char *filesearch_exclude", "char exttable")
    render(templates / "filesearch.c.in", {"WALK": walk}, output / "filesearch.c")
    netfil = Source(engine / "src/d_netfil.c")
    render(templates / "netfil-check.c.in", {
        "CHECK": "\n".join(netfil.function(name) for name in (
            "nameonly", "checkfilemd5", "D_ParseFileneeded", "CL_CheckFilesStep", "CL_CheckFiles")),
    }, output / "netfil-check.c")
    generate_fixture(templates.parent / "fixtures", output)
    generate_title(engine, output, templates, render, function_section)
    generate_render_plane_verts(engine, templates, output)
    generate_blended_texture(engine, templates, output)
    render(templates / "debug_hud_screen.cpp.in", {
        "PREFIX": function_section(Source(engine / "src/st_stuff.c"), "ST_drawDebugInfo",
                                   "void ST_drawDebugInfo(void)", "\n\tif (cv_ticrate.value)"),
    }, output / "debug_hud_screen.cpp")
    director = Source(engine / "src/k_director.cpp")
    render(templates / "director_debugger.cpp.in", {
        "TIMING": director.section("#define SWITCHTIME ", "#define TRANSFERTIME "),
        "DIRECTOR_STATE": director.section("struct DirectorInfo\n", "\n\tINT32 viewplayernum() const") + "};\n",
        "DIRECTOR_MANAGER": director.section("struct DirectorInfoManager\n", "\nvoid K_InitDirector"),
        "DEBUGGER": director.function("K_DrawDirectorDebugger"),
    }, output / "director_debugger.cpp")
    generate_lua_constants(engine, templates, output)
    generate_lua_enums(engine, templates, output)
    generate_mobj_interpolation(engine, templates, output)
    generate_mobj_fields(engine, templates, output)
    generate_lua_key_cache(engine, templates, output)
    generate_lua_userdata(engine, templates, output)
    generate_pathfind(engine, templates, output)
    generate_waypoint_memo(engine, templates, output)
    generate_waypoint_best(engine, templates, output)
    generate_target_sight(engine, templates, output)
    generate_hypot_multiplier(engine, templates, output)
    generate_angle_fixed(engine, templates, output)
    generate_fixed_angle(engine, templates, output)
    generate_line_opening(engine, templates, output)
    generate_thing_dist_bounds(engine, templates, output)
    generate_texture_anim(engine, templates, output)
    render(templates / "split_projection.cpp.in", {
        "TRANSFORM": Source(engine / "src/hardware/r_viberant/r_viberant.cpp").function("VibeRant_SetTransform"),
        "FRUSTUM": Source(engine / "src/hardware/hw_clip.c").section("#define RMUL", "// SRB2CB I don't think"),
    }, output / "split_projection.cpp")
    render(templates / "software_shear.cpp.in", {
        "AIMING": Source(engine / "src/hardware/hw_main.c").function("HWR_SetTransformAiming"),
        "TRANSFORM": Source(engine / "src/hardware/r_viberant/r_viberant.cpp").function("VibeRant_SetTransform"),
        "FREELOOK": Source(engine / "src/r_fps.cpp").function("R_SetupFreelook"),
        "FIXED_MUL": fixed_mul(engine),
        "FIXED_DIV": Source(engine / "src/m_fixed.c").function("FixedDiv2"),
    }, output / "software_shear.cpp")
    render(templates / "plane_polygon_loops.cpp.in", {
        "POLYGONS": Source(engine / "src/hardware/hw_bsp.c").section(
            "extrasubsector_t *extrasubsectors = NULL;", "\n#endif //HWRENDER"),
    }, output / "plane_polygon_loops.cpp")
    maputl = Source(engine / "src/p_maputl.c")
    game_map = Source(engine / "src/p_map.c")
    thing_guards = function_section(game_map, "PIT_CheckThing",
                                    "\t// don't clip against self", "\tif (thing->flags & MF_PAPERCOLLISION)")
    prefilter = game_map.function("P_ThingSurelyOutOfReach")
    respawn_guard = "\tif (P_MobjIsReappearing(thing))\n\t\treturn BMIT_CONTINUE;"
    touching_edge = "distance >= blockdist"
    sum_range = " && blockdist >= INT32_MIN"
    axis_range = "distance <= INT32_MAX && "
    if (thing_guards.count(respawn_guard) != 1 or prefilter.count(touching_edge) != 1
            or prefilter.count(sum_range) != 1 or prefilter.count(axis_range) != 1
            or prefilter.count("ax > ay") != 1):
        raise ValueError("Could not inject the thing check order negative controls")
    render(templates / "thing_check_order.cpp.in", {
        "PREFILTER": prefilter,
        "PRODUCTION": thing_guards,
        "REFERENCE": (templates.parent / "fixtures/thing-check-order-baseline.inc").read_text(encoding="utf-8"),
        "NO_RESPAWN": thing_guards.replace(respawn_guard, "\n"),
        "STRICT_PREFILTER": prefilter.replace("P_ThingSurelyOutOfReach", "StrictPrefilter")
            .replace(touching_edge, "distance > blockdist"),
        "UNCHECKED_RADII": prefilter.replace("P_ThingSurelyOutOfReach", "UncheckedRadiiPrefilter")
            .replace(sum_range, ""),
        "UNCHECKED_AXES": prefilter.replace("P_ThingSurelyOutOfReach", "UncheckedAxesPrefilter")
            .replace(axis_range, ""),
        "SMALLER_AXIS": prefilter.replace("P_ThingSurelyOutOfReach", "SmallerAxisPrefilter")
            .replace("ax > ay", "ax < ay"),
    }, output / "thing_check_order.cpp")
    thing_walk = game_map.function("P_BlockThingsIteratorCheck")
    walk_skip = game_map.function("P_ThingWalkCanSkip")
    opening = function_section(game_map, "PIT_CheckThing", "\tif (g_tm.thing == NULL", "\t// Thing is respawning")
    collidable_guard = "\tif ((thing->flags & MF_NOCLIPTHING) || !(thing->flags & (MF_SOLID|MF_SPECIAL|MF_PAIN|MF_SHOOTABLE|MF_SPRING)))\n\t\treturn BMIT_CONTINUE;"
    if opening.count("return BMIT_STOP;") != 1 or opening.count("return BMIT_CONTINUE;") != 6 or opening.count(collidable_guard) != 1:
        raise ValueError("PIT_CheckThing's opening tests are not the ones the thing walk's skip test mirrors")
    skip_mover = "g_tm.thing != NULL && !P_MobjWasRemoved(g_tm.thing)"
    mover_refresh = "\t\tmover_valid = (" + skip_mover + ");\n"
    head_alive = "boolean mobj_alive = false;"
    skip_removed_next = ("\t\t\t\tif (next && P_MobjWasRemoved(next))\n\t\t\t\t{\n\t\t\t\t\tP_SetTarget(&bnext, NULL);\n"
                         "\t\t\t\t\treturn true;\n\t\t\t\t}\n\n")
    release_end = "\tP_SetTarget(&bnext, NULL); // Release what an earlier called thing left held when only skipped things follow it.\n"
    release_skip = "\t\t\t\t\tP_SetTarget(&bnext, NULL);\n\t\t\t\t\treturn true;"
    collidable_mask = "MF_SOLID|MF_SPECIAL|MF_PAIN|MF_SHOOTABLE|MF_SPRING"
    for part, count in ((skip_mover, 2), (skip_removed_next, 1), (release_end, 1), (release_skip, 1),
                        (mover_refresh, 1), (head_alive, 1)):
        if thing_walk.count(part) != count:
            raise ValueError("Could not inject the thing walk negative controls: " + part)
    if walk_skip.count(collidable_mask) != 1 or walk_skip.count("MF_NOCLIPTHING") != 1:
        raise ValueError("Could not inject the thing walk flag-skip negative controls")
    def thing_walk_control(name, old, new):
        return thing_walk.replace("P_BlockThingsIteratorCheck", name).replace(old, new)
    def walk_skip_control(name, fn_name, old, new):
        broken_skip = walk_skip.replace("P_ThingWalkCanSkip", fn_name).replace(old, new)
        broken_walk = thing_walk.replace("P_BlockThingsIteratorCheck", name).replace("P_ThingWalkCanSkip", fn_name)
        return broken_skip + "\n" + broken_walk
    render(templates / "thing_walk.cpp.in", {
        "TYPES": Source(engine / "src/p_maputl.h").enum("BlockItReturn_t"),
        "PREFILTER": prefilter,
        "WALK_SKIP": walk_skip,
        "OPENING": opening,
        "REFERENCE": (templates.parent / "fixtures/thing-walk-baseline.c").read_text(encoding="utf-8"),
        "PRODUCTION": thing_walk,
        "NO_MOVER_TEST": thing_walk_control("NoMoverTestWalk", skip_mover, "true"),
        "NO_REMOVED_NEXT": thing_walk_control("NoRemovedNextWalk", skip_removed_next, ""),
        "NO_RELEASE_AT_END": thing_walk_control("NoReleaseAtEndWalk", release_end, ""),
        "NO_RELEASE_ON_REMOVED_NEXT": thing_walk_control("NoReleaseOnRemovedNextWalk", release_skip, "\t\t\t\t\treturn true;"),
        "NO_MOVER_REFRESH": thing_walk_control("NoMoverRefreshWalk", mover_refresh, ""),
        "ASSUME_HEAD_ALIVE": thing_walk_control("AssumeHeadAliveWalk", head_alive, "boolean mobj_alive = true;"),
        "DROP_SPRING_FLAG": walk_skip_control("DropSpringFlagWalk", "DropSpringFlagSkip", collidable_mask, "MF_SOLID|MF_SPECIAL|MF_PAIN|MF_SHOOTABLE"),
        "IGNORE_NOCLIP_FLAG": walk_skip_control("IgnoreNoclipFlagWalk", "IgnoreNoclipFlagSkip", "(thing->flags & MF_NOCLIPTHING)\n\t\t|| ", ""),
    }, output / "thing_walk.cpp")
    spec_source = Source(engine / "src/p_spec.c")
    sector_summary = spec_source.section("// [ZE]: Conservative summaries of action availability", "static boolean P_AllowSpecialEnter")
    sector_entry = spec_source.function("P_CheckMobjTouchingSectorActions")
    sector_parts = {
        "CAN_ACTIVATE": spec_source.function("P_CanActivateSpecial"),
        "CONTINUOUS": spec_source.function("P_SectorActionIsContinuous"),
        "BASELINE": (templates.parent / "fixtures/sector-actions-baseline.c").read_text(),
    }
    render(templates / "sector_actions_fast.cpp.in", {
        **sector_parts, "PRODUCTION": sector_summary + sector_entry,
    }, output / "sector_actions_fast.cpp")
    sector_controls = {
        "during_load": ("levelloading || !sectors || numsectors == 0", "!sectors || numsectors == 0"),
        "no_fof": ("for (rover = sectors[i].ffloors; !active && rover; rover = rover->next)",
                   "for (rover = NULL; !active && rover; rover = rover->next)"),
        "no_polyobj": ("PolyObjects && i < (size_t)numPolyObjects", "false"),
        "no_noncontinuous": ("continuous ? !p_has_continuous_sector_action : !p_has_noncontinuous_sector_action",
                             "((void)p_has_noncontinuous_sector_action, !p_has_continuous_sector_action)"),
        "stale_bits": ("memset(sector_continuous_bits, 0, (numsectors + 7) / 8);", "(void)0;"),
        "uncleared_valid": ("p_sector_actions_valid = false;\n\tp_sector_actions_dirty = false;",
                            "p_sector_actions_valid = true;\n\tp_sector_actions_dirty = false;"),
        "no_dirty_rebuild": ("if (p_sector_actions_dirty)\n\t\t\tP_RefreshSectorActions();",
                             "(void)p_sector_actions_dirty;"),
    }
    for name, (old, new) in sector_controls.items():
        implementation = sector_summary + sector_entry
        if implementation.count(old) != 1:
            raise ValueError("Missing sector action control: " + old)
        render(templates / "sector_actions_fast.cpp.in", {
            **sector_parts, "PRODUCTION": implementation.replace(old, new),
        }, output / f"sector_actions_fast_{name}.cpp")
    # Enabling writes across the entire engine must invalidate/refresh before another sector action dispatch.
    for filename, name, count in (("p_setup.cpp", "P_RefreshSectorActions();", 2),
                                   ("p_setup.cpp", "P_ClearSectorActions();", 1),
                                   ("p_saveg.cpp", "P_MarkSectorActionsDirty();", 2),
                                   ("lua_maplib.c", "P_MarkSectorActionsDirty();", 2),
                                   ("acs/call-funcs.cpp", "P_MarkSectorActionsDirty();", 1)):
        if blank_syntax(Source(engine / ("src/" + filename)).text).count(name) != count:
            raise ValueError("Sector action lifecycle hook count changed: " + filename + " " + name)
    completion = blank_syntax(Source(engine / "src/p_setup.cpp").text)
    if len(re.findall(r"levelloading\s*=\s*false;\s*P_RefreshSectorActions\(\);", completion)) != 2:
        raise ValueError("Both level-load completion paths must build sector action summaries")
    acs_setter = blank_syntax(Source(engine / "src/acs/call-funcs.cpp").function("CallFunc_SetSectorProperty"))
    if not re.search(r"property\s*==\s*SECTOR_PROP_ACTIVATION\s*\|\|\s*property\s*==\s*SECTOR_PROP_ACTION\)\s*\{\s*P_MarkSectorActionsDirty\(\);", acs_setter):
        raise ValueError("ACS CallFunc_SetSectorProperty must invalidate sector actions for action and activation writes")
    # Audit all engine sources for any unaudited write to a sector's action or activation field (including macros).
    audited_sector_writers = {
        "src/p_setup.cpp", "src/p_saveg.cpp", "src/p_spec.c", "src/lua_maplib.c", "src/acs/call-funcs.cpp",
    }
    sector_write_pat = re.compile(
        r"(?:\b(?:sec\w*|ss|sc|s|sectors\s*\[[^\]]+\])\s*(?:->|\.)\s*(?:action|activation)\s*(?:=|\|=|&=)\s*(?!=)"
        r"|\bPROP_INT\s*\([^,]+,\s*(?:action|activation)\s*\))"
    )
    for src_path in sorted((engine / "src").rglob("*")):
        if src_path.suffix not in (".c", ".cpp"):
            continue
        rel = src_path.relative_to(engine).as_posix()
        if rel in audited_sector_writers:
            continue
        text = blank_syntax(src_path.read_text(encoding="utf-8", errors="ignore"))
        if sector_write_pat.search(text):
            raise ValueError("Unaudited sector action/activation write in " + rel)
    scroll = spec_source.function("T_Scroll")
    skip = "(MF_NOCLIP | MF_NOGRAVITY))\n"
    empty_skip = "if (!psec->touching_thinglist)"
    last_line = "\t\t\t\t\tis3dblock = false;"
    skip_walk = re.compile(re.escape("if (thing->flags & (MF_NOCLIP | MF_NOGRAVITY))") + r"\n(\t+)continue;")
    for part, count in ((skip, 4), (empty_skip, 2), (last_line, 2)):
        if scroll.count(part) != count:
            raise ValueError(f"Could not inject the scroll negative controls: {part!r} appears {scroll.count(part)} times")
    if len(skip_walk.findall(scroll)) != 4:
        raise ValueError("Could not inject the scroll negative controls: the clipless-thing skips")
    def scroll_control(name, text):
        return text.replace("void T_Scroll(scroll_t *s)", f"static void {name}(scroll_t *s)", 1)
    render(templates / "scroll_carry.cpp.in", {
        "REFERENCE": (templates.parent / "fixtures/scroll-baseline.c").read_text(encoding="utf-8"),
        "PRODUCTION": scroll,
        "NO_SOLID": scroll_control("NoSolidScroll", scroll.replace(skip, "(MF_NOCLIP | MF_NOGRAVITY | MF_SOLID))\n")),
        "SINGLE_THING": scroll_control("SingleThingScroll", scroll.replace(
            empty_skip, "if (!psec->touching_thinglist || !psec->touching_thinglist->m_thinglist_next)")),
        "CONTROL_SECTOR": scroll_control("ControlSectorScroll", scroll.replace(empty_skip, "if (!sec->touching_thinglist)")),
        "STICKY_3DBLOCK": scroll_control("Sticky3dBlockScroll", scroll.replace(last_line, "\t\t\t\t\t;")),
        "BREAK_ON_SKIP": scroll_control("BreakOnSkipScroll", skip_walk.sub(
            lambda m: "if (thing->flags & (MF_NOCLIP | MF_NOGRAVITY))\n" + m.group(1) + "break;", scroll)),
    }, output / "scroll_carry.cpp")
    polyobj = Source(engine / "src/p_polyobj.c")
    setup_source = Source(engine / "src/p_setup.cpp")
    line_state = Source(engine / "src/r_state.h")
    walks = maputl.section("// [ZE]: Count the calls of a blocklines walk's func", "\n// [ZE]: Keep the original walk unfiltered") \
        + maputl.function("P_BlockLinesIterator")
    build = setup_source.function("P_BuildLineCells")

    def broken(text, old, new, times=1):
        if text.count(old) != times:
            raise ValueError("Could not inject the blockmap walk negative control: " + old)
        return text.replace(old, new)

    mover_read = "g_tm.thing->z + g_tm.thing->height"
    block_lines = {
        "TYPES": line_state.section(
            "typedef struct\n{\n\tfixed_t bbox[4];\n\tsize_t validcount;", "\nextern linecheck_t *linechecks;")
            + line_state.section("static inline INT16 P_LineGroupCoord(", "\nextern linecell_t *linecells;")
            + Source(engine / "src/p_maputl.h").enum("BlockItReturn_t")
            + Source(engine / "src/p_maputl.h").section("#define BLOCKLINES_BATCHCELLS 16", "\nextern size_t P_BlockLinesDepth;"),
        "REFERENCE": (templates.parent / "fixtures/block-lines-baseline.c").read_text(encoding="utf-8"),
        "ACCESSOR": line_state.function("P_LineBox"),
        "MOVE": polyobj.function("Polyobj_bboxAdd") + polyobj.function("Polyobj_bboxSub"),
        "BUILD": build,
        "WALKS": walks,
        "WALKS_SCALAR": walks,
        # Each negative control changes one piece the argument for the walk relies on.
        "WALKS_STRICT_SIMD": broken(walks, "_mm_cmpgt_epi16(left, box->right)",
            "_mm_or_si128(_mm_cmpgt_epi16(left, box->right), _mm_cmpeq_epi16(left, box->right))"),
        "WALKS_STRICT_SCALAR": broken(walks, "if (box->right < group->box[BOXLEFT][lane]",
            "if (box->right <= group->box[BOXLEFT][lane]"),
        "WALKS_NO_REFINE": broken(walks, " || P_BoxMissesBox(bbox, linechecks[index].bbox)", " || !bbox"),
        "WALKS_LOW_HALF": broken(walks, "unsigned mask = P_LineGroupOverlap(group, &groupbox);",
            "unsigned mask = P_LineGroupOverlap(group, &groupbox) & 0xffu;"),
        "WALKS_STRICT_BOX": broken(walks, "return bbox[BOXRIGHT] <= linebox[BOXLEFT]", "return bbox[BOXRIGHT] < linebox[BOXLEFT]"),
        "WALKS_UNGUARDED_MOVER": broken(walks, "return bbox && (!mover || *mover) && P_BoxMissesBox", "return bbox && ((void)mover, true) && P_BoxMissesBox"),
        "WALKS_NO_BOX_GUARD": broken(broken(broken(broken(walks,
            "batch->bbox[BOXTOP] != batch->box[BOXTOP]", "false"),
            "batch->bbox[BOXBOTTOM] != batch->box[BOXBOTTOM]", "false"),
            "batch->bbox[BOXLEFT] != batch->box[BOXLEFT]", "false"),
            "batch->bbox[BOXRIGHT] != batch->box[BOXRIGHT]", "false"),
        "WALKS_NO_MOVER_GUARD": broken(walks, "(batch->mover && !*batch->mover)", "false"),
        "WALKS_NESTED_LAZY": broken(walks, "!linecells || P_BlockLinesDepth || !bbox", "!linecells || !bbox"),
        "WALKS_RESOLVE_SHORT": broken(walks, "n < batch->counts[i]; n++", "n < batch->counts[i] - 1; n++"),
        "WALKS_CURRENT_UNSTAMPED": broken(walks, "\t\t\tbatch->counts[slot] = (INT32)(pos + 1);\n", ""),
        "BUILD_UNION_TOO_SMALL": broken(build, "cell->bbox[BOXRIGHT] = std::max(cell->bbox[BOXRIGHT], box[BOXRIGHT]);",
            "cell->bbox[BOXRIGHT] = std::max(cell->bbox[BOXRIGHT], box[BOXLEFT]);"),
        "BUILD_SWAPPED_LANES": broken(build, "box = linechecks[list[i + lane]].bbox;",
            "box = linechecks[list[((i + lane) ^ 1) < cell->numlines ? ((i + lane) ^ 1) : (i + lane)]].bbox;"),
    }
    # The test supplies its own query box and mover, so it can't see what the game's three walks pass. Each must
    # pass the box its callback tests, and only PIT_CheckLine, which reads through g_tm.thing first, a mover.
    for call in ("P_BlockLinesBatchStart(&linebatch, g_tm.bbox, &g_tm.thing);",
                 "P_BlockLinesBatchStart(&linebatch, g_tm.bbox, NULL);",
                 "P_BlockLinesBatchStart(&linebatch, g_tm.precipbbox, NULL);"):
        if game_map.text.count(call) != 1:
            raise ValueError("p_map.c no longer has exactly one call: " + call)
    for call in ("P_BlockLinesBatchCell(&linebatch, bx, by, PIT_CheckLine);",
                 "P_BlockLinesBatchCell(&linebatch, bx, by, PIT_GetSectors);",
                 "P_BlockLinesBatchCell(&linebatch, bx, by, PIT_GetPrecipSectors);"):
        if game_map.text.count(call) != 1:
            raise ValueError("p_map.c no longer has exactly one call: " + call)
    if game_map.text.count("P_BlockLinesBatchStart(") != 3 or game_map.text.count("P_BlockLinesBatchCell(") != 3 \
            or "P_BlockLinesIteratorBox" in game_map.text:
        raise ValueError("p_map.c has a block lines walk that block_lines doesn't know")
    # A walk's batch is only right while every code that reads or writes a line's validcount starts its own epoch and
    # cannot run script code while it depends on one, or counts itself in P_BlockLinesDepth: see "Skipping stamps".
    texts = {path.relative_to(engine).as_posix(): path.read_text(encoding="utf-8", errors="replace")
             for path in (engine / "src").rglob("*") if path.suffix in (".c", ".cpp", ".h", ".hpp", ".inl")}
    check_stamp_touchers(texts)
    # Negative controls: made-up files that touch a stamp in each way the old search missed, none on the audited list.
    for how, text in (
            ("a nested index", "int f(int n) { return linechecks[list[n]].validcount; }"),
            ("a subtraction in the index", "void f(void) { linechecks[po->lines[i] - lines].validcount = 1; }"),
            ("a pointer sum", "void f(int i) { (linechecks + i)->validcount = 0; }"),
            ("a local pointer", "void f(void) { linecheck_t *lc = &linechecks[3]; lc->validcount++; }"),
            ("a local pointer to the type", "void f(linecheck_t *lc) { lc->validcount++; }"),
            ("an inline function in a header", "static inline void Stamp(int i) { linechecks[i].validcount = validcount; }")):
        for name in ("src/new_file.c", "src/new_file.cpp", "src/new_file.h", "src/new_file.hpp"):
            try:
                check_stamp_touchers({**texts, name: text})
            except ValueError:
                continue
            raise ValueError(f"The stamp audit let through {how} in {name}")
    search_blockmap = Source(engine / "src/lua_blockmaplib.c").function("lib_searchBlockmap")
    check_blockmap_search_depth(search_blockmap)
    # Negative controls for the depth counter: each statement removed, or commented out, and the increment after the call.
    call = "funcret = searchFunc(L, bx, by, mobj);"
    for statement in ("P_BlockLinesDepth++;", "P_BlockLinesDepth--;"):
        if search_blockmap.count(statement) != 1:
            raise ValueError("Could not inject the blockmap search depth negative controls: " + statement)
        for how, replacement in (("removed", ""), ("commented out", "// " + statement)):
            try:
                check_blockmap_search_depth(search_blockmap.replace(statement, replacement))
            except ValueError:
                continue
            raise ValueError(f"The blockmap search depth check let through {statement} {how}")
    if search_blockmap.count(call) != 1:
        raise ValueError("Could not inject the blockmap search depth negative controls: " + call)
    try:
        check_blockmap_search_depth(search_blockmap.replace("P_BlockLinesDepth++;", "").replace(call, call + "\n\t\t\tP_BlockLinesDepth++;"))
    except ValueError:
        pass
    else:
        raise ValueError("The blockmap search depth check let through an increment after the call")
    for callback in ("CheckLine", "GetSectors", "GetPrecipSectors"):
        prefix = game_map.function("PIT_" + callback).split("\n\tif (P_BoxOnLineSide", 1)[0]
        if callback == "CheckLine":
            # ThinLTO can inline P_BlockLinesIteratorInternal into P_CheckPosition; PIT_CheckLine
            # must stay noinline so LLVM cannot use its g_tm.thing dereference to drop the null-mover guard.
            if "ATTRNOINLINE FUNCNOINLINE" not in prefix.split("{", 1)[0]:
                raise ValueError("PIT_CheckLine must keep ATTRNOINLINE FUNCNOINLINE under ThinLTO")
            # The test stands in for the fault of reading through a cleared g_tm.thing.
            if prefix.count(mover_read) != 1:
                raise ValueError("PIT_CheckLine no longer reads g_tm.thing before its box test as the test expects")
            prefix = prefix.replace(mover_read, "MoverTop(ld)")
            prefix += "\n\t(void)thingtop;\n\t(void)open;"
        block_lines[callback.upper()] = prefix + "\n\treturn Record(ld);\n}\n"
    render(templates / "block_lines.cpp.in", block_lines, output / "block_lines.cpp")
    # Sector line scan: P_MobjFloorZ and P_MobjCeilingZ's "perfect" loop, from a per-sector table of the lines' bounds.
    mobj_source = Source(engine / "src/p_mobj.c")
    sector_scan = mobj_source.section("// [ZE]: P_SectorSlopeLineHeight tests a sector's lines", "\nfixed_t P_MobjFloorZ(")
    sector_build = setup_source.function("P_SectorLinesAreFixed") + setup_source.function("P_BuildSectorLineBoxes")
    # The test supplies its own stand-ins for the two functions a scan calls on a line, so it can't see the call sites: each
    # of the two callers must hand its loop to the helper with its own arguments, and be left with no loop of its own.
    for caller in ("P_MobjFloorZ", "P_MobjCeilingZ"):
        body = mobj_source.function(caller)
        if body.count("return P_SectorSlopeLineHeight(mobj, boundsec, x, y, slope, lowest);") != 1 \
                or "P_BoxOnLineSide" in body or "boundsec->lines" in body or "if (perfect) {" not in body:
            raise ValueError(f"{caller} no longer hands its perfect loop to P_SectorSlopeLineHeight as sector_lines_simd expects")

    def sector_broken(text, old, new, times=1):
        if text.count(old) != times:
            raise ValueError("Could not inject the sector line scan negative control: " + old)
        return text.replace(old, new)

    top_load = "const __m128i top = _mm_load_si128((const __m128i *)(box + BOXTOP * stride + i));"
    bottom_load = "const __m128i bottom = _mm_load_si128((const __m128i *)(box + BOXBOTTOM * stride + i));"
    left_load = "const __m128i left = _mm_load_si128((const __m128i *)(box + BOXLEFT * stride + i));"
    right_load = "const __m128i right = _mm_load_si128((const __m128i *)(box + BOXRIGHT * stride + i));"
    tail_mask = "mask &= (1u << (entry->count - i)) - 1;"
    pad = "fixed_t top = INT32_MIN, bottom = INT32_MAX, left = INT32_MAX, right = INT32_MIN; // overlaps nothing"
    render(templates / "sector_lines_simd.cpp.in", {
        "TYPES": line_state.section(
            "typedef struct\n{\n\tfixed_t bbox[4];\n\tsize_t validcount;", "\nextern linecheck_t *linechecks;")
            + line_state.section("typedef struct\n{\n\tfixed_t *box;\n\tline_t **lines;", "\nextern sectorlinebox_t *sectorlineboxes;"),
        "ACCESSOR": line_state.function("P_LineBox"),
        "REFERENCE": (templates.parent / "fixtures/sector-lines-baseline.c").read_text(encoding="utf-8"),
        "BUILD": sector_build,
        "SCAN": sector_scan,
        "SCAN_SCALAR": sector_scan,
        # Each negative control changes one piece the argument for the scan relies on.
        "SCAN_STRICT_SIMD": sector_broken(sector_scan, "_mm_cmpgt_epi32(_mm_set1_epi32(bbox[BOXRIGHT]), left)",
            "_mm_cmpgt_epi32(_mm_set1_epi32(bbox[BOXRIGHT]), _mm_sub_epi32(left, _mm_set1_epi32(1)))"),
        "SCAN_STRICT_SCALAR": sector_broken(sector_scan, "if (bbox[BOXRIGHT] <= box[BOXLEFT * stride + i + lane]",
            "if (bbox[BOXRIGHT] < box[BOXLEFT * stride + i + lane]"),
        "SCAN_NO_TOP": sector_broken(sector_scan, "_mm_cmpgt_epi32(top, _mm_set1_epi32(bbox[BOXBOTTOM]))", "_mm_cmpeq_epi32(top, top)"),
        "SCAN_SWAP_TOP_BOTTOM": sector_broken(sector_broken(sector_scan, top_load, top_load.replace("BOXTOP", "BOXBOTTOM")),
            bottom_load, bottom_load.replace("BOXBOTTOM", "BOXTOP")),
        "SCAN_SWAP_LEFT_RIGHT": sector_broken(sector_broken(sector_scan, left_load, left_load.replace("BOXLEFT", "BOXRIGHT")),
            right_load, right_load.replace("BOXRIGHT", "BOXLEFT")),
        "SCAN_NO_STALE_CHECK": sector_broken(sector_scan, "entry->lines != boundsec->lines ||", ""),
        "SCAN_NO_TAIL_MASK": sector_broken(sector_scan, tail_mask, ""),
        "BUILD_NO_POLYOBJ": sector_broken(sector_build, " || ld->polyobj)", ")"),
        "BUILD_PAD_OVERLAPS": sector_broken(sector_build, pad,
            "fixed_t top = INT32_MAX, bottom = INT32_MIN, left = INT32_MIN, right = INT32_MAX;"),
        "BUILD_REVERSED": sector_broken(sector_build, "linechecks[sec->lines[i] - lines].bbox",
            "linechecks[sec->lines[sec->linecount - 1 - i] - lines].bbox"),
    }, output / "sector_lines_simd.cpp")
    events = Source(engine / "src/d_main.cpp")
    render(templates / "event_queue.cpp.in", {
        "ADDED": events.function("HandleGamepadDeviceAdded"),
        "REMOVED": events.function("HandleGamepadDeviceRemoved"),
        "DEVICE": events.function("HandleGamepadDeviceEvents"),
        "POST": events.function("D_PostEvent"),
    }, output / "event_queue.cpp")
    upright = Source(engine / "src/hardware/hw_main.c")
    render(templates / "upright_wall.cpp.in", {
        "CLIP": upright.function("HWR_ClipWallToUpright"),
        "CALL": upright.section("memcpy(uprightwall, wallVerts, sizeof uprightwall);",
            "\t\t\t// I don't think that solid walls can use translucent linedef types..."),
        "RESTORE": upright.section("memcpy(wallVerts, uprightwall, sizeof uprightwall);", "\n\t\t}\n"),
    }, output / "upright_wall.cpp")
    render(templates / "quit_signal.cpp.in", {
        "HANDLER": Source(engine / "src/sdl/i_system.cpp").section(
            "static volatile sig_atomic_t g_quit_signal", "\n#ifdef HAVE_TERMIOS"),
    }, output / "quit_signal.cpp")
    video_menu = Source(engine / "src/menus/options-video-1.c")
    render(templates / "video_fullscreen.cpp.in", {
        "QUERY": Source(engine / "src/sdl/i_video.cpp").function("I_VideoAlwaysFullscreen"),
        "HELPER": video_menu.function("M_RemoveVideoCvar"),
        "REFRESH": video_menu.function("M_RefreshVideoOptions"),
        "OPEN": function_section(Source(engine / "src/menus/options-1.c"), "M_InitOptions",
            "\t(void)choice;", "\n\tOPTIONS_MainDef.menuitems"),
        "MENU": video_menu.section("// options menu\nmenuitem_t OPTIONS_Video[] =", "\n};\n\nmenu_t") + "};\n"
            + video_menu.section("menu_t OPTIONS_VideoDef = {", "\n};\n") + "};\n",
    }, output / "video_fullscreen.cpp")
    render(templates / "renderer_setting.cpp.in", {
        "CHANGE": Source(engine / "src/screen.c").function("SCR_ChangeRenderer"),
        "DEFAULT": Source(engine / "src/cvars.cpp").section(
            "#if defined(HAVE_VIBERANT) && defined(_UWP) // [UWP]: Default", "consvar_t cv_parallelsoftware"),
        "VALUES": Source(engine / "src/screen.c").section("CV_PossibleValue_t cv_renderer_t[]", "// ========================================================================="),
        "STARTUP": Source(engine / "src/sdl/i_video.cpp").section("\t// Renderer choices", "\tborderlesswindow ="),
    }, output / "renderer_setting.cpp")
    render(templates / "renderer_description.cpp.in", {
        "ENUM": Source(engine / "src/k_menu.h").enum("vaopt_e"),
        "REFRESH": Source(engine / "src/menus/options-video-advanced.c").function("M_RefreshAdvancedVideoOptions"),
    }, output / "renderer_description.cpp")
    render(templates / "overlay_blend.cpp.in", {
        "BLEND": Source(engine / "src/hardware/hw_main.c").section("FBITFIELD HWR_GetBlendModeFlag(INT32 ast)", "FBITFIELD HWR_TranstableToAlpha"),
    }, output / "overlay_blend.cpp")
    fade = Source(engine / "src/hardware/hw_main.c")
    render(templates / "sprite_fade.cpp.in", {
        "HELPER": fade.function("HWR_FadeSplitSprite"),
        "OVERRIDE": fade.function("HWR_OverrideObjectLightLevel"),
        "FULLBRIGHT": Source(engine / "src/r_things.cpp").function("R_ThingIsFullBright"),
        "SEMIBRIGHT": Source(engine / "src/r_things.cpp").function("R_ThingIsSemiBright"),
        "FULLDARK": Source(engine / "src/r_things.cpp").function("R_ThingIsFullDark"),
        "PAPER": Source(engine / "src/r_things.cpp").function("R_ThingIsPaperSprite"),
        "LOOP": function_section(fade, "HWR_SplitSprite",
            "\t\t// even if we aren't changing colormap", "\n\t\tif (i + 1 < sector->numlights)"),
    }, output / "sprite_fade.cpp")
    render(templates / "sprite_height.cpp.in", {
        "HEIGHT": function_section(fade, "HWR_SplitSprite", "\trealtop = top = baseWallVerts[3].y;",
            "\n\tendrealtop = endtop = baseWallVerts[2].y;").replace("return;", "return false;"),
    }, output / "sprite_height.cpp")
    slices = function_section(fade, "HWR_SplitSprite",
        "\tfor (i = 0; i < sector->numlights; i++)\n\t{\n\t\tif (endtop < endrealbot", "\n}")
    clamp = "\t\tif (bot > top)\n\t\t\tbot = top;\n\t\tif (endbot > endtop)\n\t\t\tendbot = endtop;\n"
    start, end = "\t\tif (bot > top)\n\t\t\tbot = top;\n", "\t\tif (endbot > endtop)\n\t\t\tendbot = endtop;\n"
    # Each negative control changes one piece of the clamp that ends a slice at the sprite's top.
    mutations = {
        "NO_CLAMP_AT_START": (start, ""),
        "NO_CLAMP_AT_END": (end, ""),
        "NO_CLAMP": (clamp, ""),
        "SWAPPED_START": (start, start.replace("bot > top", "bot < top")),
        "SWAPPED_END": (end, end.replace("endbot > endtop", "endbot < endtop")),
        "START_BY_END": (start, start.replace("bot > top", "bot > endtop").replace("bot = top", "bot = endtop")),
        "END_BY_START": (end, end.replace("endbot > endtop", "endbot > top").replace("endbot = endtop", "endbot = top")),
        "CLAMP_TO_BOUNDARY": (clamp, clamp.replace("bot = top", "bot = bheight").replace("endbot = endtop", "endbot = endbheight")),
    }
    for name, (original, _) in mutations.items():
        if slices.count(original) != 1:
            raise ValueError(f"Could not inject the sprite slice {name} negative control")
    render(templates / "sprite_slices.cpp.in", {
        "SLICES": slices,
        **{name: slices.replace(original, replacement) for name, (original, replacement) in mutations.items()},
    }, output / "sprite_slices.cpp")
    skybox = Source(engine / "src/hardware/hw_main.c")
    skybox_text = (skybox.section("static boolean gl_skyboxview = false;", "\n\n")
        + skybox.function("HWR_AddSprites") + skybox.function("HWR_AddPrecipitationSprites")
        + skybox.function("HWR_RenderSkyboxView"))
    hidden = "if ((thing->renderflags & RF_HIDEINSKYBOX) && gl_skyboxview)"
    drop_precipitation = "\tif (gl_skyboxview)\n\t{\n\t\treturn;\n\t}\n"
    # Each negative control changes one piece of what leaves things out of a skybox view.
    mutations = {
        "HIDE_EVERYWHERE": (hidden, "if (thing->renderflags & RF_HIDEINSKYBOX)"),
        "HIDE_NOTHING": (hidden, "if (0)"),
        "HIDE_ALL_IN_SKYBOX": (hidden, "if (gl_skyboxview)"),
        "HIDE_OTHER_FLAG": (hidden, hidden.replace("RF_HIDEINSKYBOX", "RF_ALWAYSONTOP")),
        "HIDE_KEEPS_HITBOX": ("\t\t{\n\t\t\tcontinue;\n\t\t}\n", "\t\t{\n\t\t\tHWR_ProjectBoundingBox(thing);\n\t\t\tcontinue;\n\t\t}\n"),
        "PRECIPITATION_IN_SKYBOX": (drop_precipitation, ""),
        "PRECIPITATION_IN_MAIN": (drop_precipitation, drop_precipitation.replace("(gl_skyboxview)", "(!gl_skyboxview)")),
        "PRECIPITATION_NEVER": (drop_precipitation, drop_precipitation.replace("(gl_skyboxview)", "(1)")),
        "FLAG_NEVER_SET": ("\tgl_skyboxview = true;\n", ""),
        "FLAG_NEVER_CLEARED": ("\tgl_skyboxview = false;\n", ""),
    }
    for name, (original, _) in mutations.items():
        if skybox_text.count(original) != 1:
            raise ValueError(f"Could not inject the skybox visibility {name} negative control")
    render(templates / "skybox_visibility.cpp.in", {
        "PRODUCTION": skybox_text,
        **{name: skybox_text.replace(original, replacement) for name, (original, replacement) in mutations.items()},
    }, output / "skybox_visibility.cpp")
    console = Source(engine / "src/console.c")
    slide = {
        "MOVETIME": console.section("static precise_t con_movetime;", "\n\n"),
        "MOVE": console.function("CON_MoveConsole"),
        "DRAWER": console.section("\t// console movement\n", "\n\n\tif (con_curlines > 0)"),
    }
    # Each negative control changes one piece of how the console is moved by elapsed time.
    mutations = {
        "USE_LOOP_TIME": ("MOVE", "if (con_movetime && now > con_movetime)", "if (0)"),
        "NEVER_REMEMBERS_TIME": ("MOVE", "\tcon_movetime = now;\n", ""),
        "NO_STALL_CLAMP": ("MOVE", "tics < 64.0 ? tics : 64.0", "tics"),
        "SHORT_STALL_CLAMP": ("MOVE", "tics < 64.0 ? tics : 64.0", "tics < 1.0 ? tics : 1.0"),
        "FIRST_FRAME_STANDS_STILL": ("MOVE", "\telse\n\t\tdeltatics = renderdeltatics;", "\telse\n\t\tdeltatics = 0;"),
        "REMEMBERS_WHEN_STILL": ("DRAWER", "con_movetime = 0;", "(void)0;"),
        "WRONG_UNITS": ("MOVE", "* TICRATE / (double)I_GetPrecisePrecision()", "/ (double)I_GetPrecisePrecision()"),
        "SAME_INSTANT_MOVES_NOTHING": ("MOVE", "now > con_movetime", "now >= con_movetime"),
    }
    parts = dict(slide, FIXED_MUL=fixed_mul(engine))
    for name, (part, original, replacement) in mutations.items():
        if slide[part].count(original) != 1:
            raise ValueError(f"Could not inject the console slide {name} negative control")
        for other in slide:
            parts[f"{name}_{other}" if other != "MOVE" else name] = (
                slide[other].replace(original, replacement) if other == part else slide[other])
    render(templates / "console_slide.cpp.in", parts, output / "console_slide.cpp")
    check_renderer = Source(engine / "src/sdl/i_video.cpp").function("VID_CheckRenderer")
    start = "\t\t\tif (rendermode == render_soft && !I_SoftwareDisplayStarted())\n\t\t\t\tI_StartDisplayUpdate();\n"
    # Each negative control changes one piece of how a switch to Software makes the state Software's frames need.
    mutations = {
        "NO_START": (start, ""),
        "ALWAYS_START": ("render_soft && !I_SoftwareDisplayStarted()", "render_soft"),
        "START_FOR_HARDWARE": ("rendermode == render_soft && !I_SoftwareDisplayStarted()", "!I_SoftwareDisplayStarted()"),
        "START_BEFORE_CONTEXT": ("\t\t\tImpl_CreateContext();\n", start + "\t\t\tImpl_CreateContext();\n"),
        "START_ONLY_IF_STARTED": ("render_soft && !I_SoftwareDisplayStarted()", "render_soft && I_SoftwareDisplayStarted()"),
    }
    for name, (original, _) in mutations.items():
        if check_renderer.count(original) != 1:
            raise ValueError(f"Could not inject the switch to Software {name} negative control")
    render(templates / "software_switch.cpp.in", {
        "PRODUCTION": check_renderer,
        **{name: check_renderer.replace(original, replacement) for name, (original, replacement) in mutations.items()},
    }, output / "software_switch.cpp")
    shadow_hardware = Source(engine / "src/hardware/hw_main.c")
    shadow_software = Source(engine / "src/r_things.cpp")
    render(templates / "shadow_draw.cpp.in", {
        "PAPER": shadow_software.function("R_ThingIsPaperSprite"),
        "FLOOR": shadow_software.function("R_ThingIsFloorSprite"),
        "SCALE": shadow_hardware.function("HWR_ShadowDrawScale"),
        "POSITION": shadow_hardware.function("HWR_ShadowDrawPosition"),
        "SHEAR": shadow_hardware.function("HWR_ShadowDrawShear"),
        "FIXED_DIV": Source(engine / "src/m_fixed.c").function("FixedDiv2"),
        "SOFTWARE_SKEW": shadow_software.function("R_SkewShadowSprite"),
        "CALL": shadow_hardware.section("\tshadowdraw = HWR_ShadowDrawScale(thing, &interp, tz,", "\n\n\tthis_xscale"),
        "SOFTWARE_WIDTH": shadow_software.section("\toffset2 = FixedMul(spr_width, FixedMul(spritexscale, this_scale));", "\n\n\tif (papersprite)"),
        "SOFTWARE_STEP": shadow_software.section("\t\tiscale = (patch->width<<FRACBITS)/(x2-x1+1);", "\n\t\tx1 +="),
        "SOFTWARE_SCALE": shadow_software.section(
            "\t// Check if this sprite needs to be rendered like a shadow", "\tif (!shadowskew)"),
        "FIXED_MUL": fixed_mul(engine),
    }, output / "shadow_draw.cpp")
    shadow_cache = Source(engine / "src/hardware/hw_cache.c")
    shadow_parts = {
        "COLOR_MAP": shadow_hardware.function("HWR_ShadowColorMap").replace("= Z_Malloc(", "= (UINT8 *)Z_Malloc("),
        "BIND": function_section(shadow_hardware, "HWR_DrawDropShadow",
            "\tif (!(gpatch &&", "\n\tscalemul ="),
        "LIGHT_BLEND": function_section(shadow_hardware, "HWR_DrawDropShadow",
            "\tshadowVerts[0].t =", "\n\tif (HWR_UseShader())"),
        "SOFTWARE_SELECT": function_section(shadow_software, "R_ProjectDropShadow",
            "\tshadow->transmap =", "\n\tobjectsdrawn++;"),
        "SOFTWARE_COLUMN": Source(engine / "src/r_draw_column.cpp").function("R_DrawDropShadowColumn"),
        "TEXTURE_PALETTE": shadow_cache.function("HWR_GetTexturePalette"),
        "DRAW_COLUMN": shadow_cache.function("HWR_DrawColumnInCache"),
    }
    shadow_parts["GET_MAPPED_PATCH"] = mapped_patch_functions(shadow_cache)
    for token, name in (("GET_PATCH", "HWR_GetPatch"),
                        ("LOAD_PATCH", "HWR_LoadPatchMipmap"), ("UPDATE_PATCH", "HWR_UpdatePatchMipmap")):
        shadow_parts[token] = shadow_cache.function(name).replace(
            "grPatch = patch->hardware;", "grPatch = (GLPatch_t *)patch->hardware;").replace(
            "newMipmap = calloc(", "newMipmap = (GLMipmap_t *)calloc(").replace(
            "newMipmap->colormap = Z_Calloc(", "newMipmap->colormap = (GLColormap_t *)Z_Calloc(")
    render(templates / "drop_shadow_color.cpp.in", shadow_parts, output / "drop_shadow_color.cpp")
    finale = Source(engine / "src/f_finale.c")
    render(templates / "intro.cpp.in", {
        "TIMES": finale.section("#define NUMINTROSCENES", "// custom intros"),
        "DISCLAIMER_STATE": finale.enum("disclaimerstate"),
        "TICKER": finale.function("F_IntroTicker"),
        "RESPONDER": finale.function("F_IntroResponder"),
    }, output / "intro.cpp")
    sdlvideo = Source(engine / "src/sdl/i_video.cpp")
    render(templates / "startup_gamepads.cpp.in", {
        "ADDED": sdlvideo.function("Impl_HandleControllerDeviceAddedEvent"),
        "OPEN": sdlvideo.function("I_OpenStartupGamepads"),
    }, output / "startup_gamepads.cpp")
    render(templates / "frame_schedule.cpp.in", {}, output / "frame_schedule.cpp")
    tcp = Source(engine / "src/i_tcp.c")
    errors = Source(engine / "src/i_tcp_detail.h")
    render(templates / "udp_send.cpp.in", {
        "WINSOCK_ERRORS": errors.section("\t#undef errno", "\t#ifndef IOC_VENDOR"),
        "SEND_TO_ADDR": tcp.function("SOCK_SendToAddr"),
        "SEND": tcp.function("SOCK_Send"),
    }, output / "udp_send.cpp")

    network = Source(engine / "src/d_clisrv.c")
    game = Source(engine / "src/g_game.c")
    render(templates / "online.cpp.in", {
        "CLIENT_MODE": network.enum("cl_mode_t"),
        "KEEPALIVE": network.function("CL_SendClientKeepAlive"),
        "EXPAND_TICS": network.function("ExpandTics"),
        "TITLE_CARD": game.function("G_PreLevelTitleCard"),
        "PING_UPDATE": network.function("PingUpdate"),
    }, output / "online.cpp")

    menu = Source(engine / "src/menus/options-1.c")
    render(templates / "menu.cpp.in", {
        "MENU_STATE": menu.section("struct optionsmenu_s optionsmenu;", "void M_ResetOptions(void)"),
        "RESET_OPTIONS": menu.function("M_ResetOptions"),
        "CHANGE_COLOR": menu.function("M_OptionsChangeBGColour"),
        "QUIT_OPTIONS": menu.function("M_OptionsQuit"),
        "TICK_OPTIONS": menu.function("M_OptionsTick"),
    }, output / "menu.cpp")

    main = Source(engine / "src/d_main.cpp")
    trace = main.section("// Main-thread diagnostics only.", "\n#endif\n\nstatic bool D_Display")
    gating = main.section("\tUWPTraceBeginFrame();", "\n#endif")
    render(templates / "trace.cpp.in", {"TRACE_IMPLEMENTATION": trace, "FRAME_GATING": gating}, output / "trace.cpp")
    # Each negative control breaks one piece of the frame line's present trace handling, and the same test must fail on it.
    full = "const bool full = uwp_backlogCount >= VIBERANT_PRESENT_TRACES;"
    emit = "uwp_frameBacklog[uwp_backlogFirst].head, uwp_frameBacklog[uwp_backlogFirst].present"
    newest = "uwp_frameBacklog[(uwp_backlogFirst + uwp_backlogCount - 1) % VIBERANT_PRESENT_TRACES]"
    direct_read = "UWPTraceDrainFrames(true);\n\t\t\t\tVibeRant_GetPresentTrace(&copied, &shown, &copyframe, &showframe);\n\t\t\t}"
    mutations = {
        # The main thread reads the slot itself, which waits for the driver thread, as it did before
        "READS_ON_MAIN_THREAD": ("if (!full && VibeRant_QueuePresentTrace())", "if (false)"),
        # A traced frame waits for the driver thread whatever the window is doing
        "WAITS_EVERY_FRAME": ("UWPTraceDrainFrames(!uwp_frameWanted);", "UWPTraceDrainFrames(true);"),
        "NO_WAIT_AT_WINDOW_CLOSE": ("UWPTraceDrainFrames(!uwp_frameWanted);", "UWPTraceDrainFrames(false);"),
        "NO_DRAIN_AT_LEVEL_LOAD": (
            "\t// [UWP]: A level load is a place to wait for the frame lines that still lack their slot.\n"
            "\tUWPTraceDrainFrames(true);\n", ""),
        "FLUSH_DOES_NOTHING": (
            "void UWPTraceFlush(void)\n{\n#ifdef HAVE_VIBERANT\n\tUWPTraceDrainFrames(true);\n#endif\n}",
            "void UWPTraceFlush(void)\n{\n}"),
        "NEWEST_LINE_FIRST": (emit, f"{newest}.head, {newest}.present"),
        "READS_SLOT_WHEN_LOGGED": (
            "if (!VibeRant_TakePresentTrace(&copied, &shown, &copyframe, &showframe))",
            "if (VibeRant_GetPresentTrace(&copied, &shown, &copyframe, &showframe), false)"),
        "BACKLOG_ROOM_OFF_BY_ONE": (full, full.replace(">=", ">")),
        "NEWER_LINE_FIRST_WITHOUT_THREAD": (direct_read, direct_read.replace("UWPTraceDrainFrames(true);\n\t\t\t\t", "")),
        "ABANDONED_READS_KEPT": ("\tif (abandoned)\n\t\tVibeRant_ForgetPresentTraces();\n", "\t(void)abandoned;\n"),
        "COUNTS_WHEN_LOGGED": ("uwp_frameLines[uwp_frameWindow]++;", "if (!queued)\n\t\t\tuwp_frameLines[uwp_frameWindow]++;"),
    }
    for name, (original, _) in mutations.items():
        if trace.count(original) != 1:
            raise ValueError(f"Could not inject the frame trace {name} negative control")
    for name, (original, replacement) in mutations.items():
        render(templates / "trace.cpp.in", {
            "TRACE_IMPLEMENTATION": trace.replace(original, replacement), "FRAME_GATING": gating,
        }, output / f"trace_{name.lower()}.cpp")

    video = Source(engine / "src/v_video.cpp")
    draw = Source(engine / "src/hardware/hw_draw.c")
    render(templates / "fills.cpp.in", {
        "HUD_ALPHA_TABLES": video.section("static UINT8 hudplusalpha[11]", "static const UINT8 *v_colormap"),
        "GL_ALPHA_TABLE": draw.section("static UINT8 softwaretranstogl[11]", "static UINT8 softwaretranstogl_hi"),
        "HUD_TRANSLUCENCY": video.function("V_GetHUDTranslucency"),
        "SNAP": video.function("V_AdjustXYWithSnap"),
        "ALPHA_LEVEL": video.function("V_GetAlphaLevel"),
        "HARDWARE_FILL": draw.function("HWR_DrawFill"),
        "FILL": video.function("V_DrawFill"),
    }, output / "fills.cpp")

    cache = Source(engine / "src/hardware/hw_cache.c")
    render(templates / "pictures.cpp.in", {
        "PICTURE_TABLES": cache.section("// Source pixels and GPU pixels", "static void HWR_DrawPicInCache"),
        "CONVERT": cache.function("HWR_DrawPicInCache"),
        "GET_PIC": cache.function("HWR_GetPic"),
    }, output / "pictures.cpp")

    driver12 = Source(engine / "src/hardware/r_viberant/r_viberant.cpp")
    captures = Source(engine / "src/hardware/r_viberant/viberant_captures.inc")
    hardware = Source(engine / "src/hardware/hw_main.c")
    subprocess.run([sys.executable, str(Path(__file__).parent / "addons/shader-smoke/build.py"),
        "--check", "--header", str(output / "smoke_pk3.h")], check=True)
    render(templates / "custom_pk3.cpp.in", {
        "TARGETS": hardware.section("customshaderxlat_t shaderxlat[]", "void HWR_LoadAllCustomShaders"),
        "FIND_DEFS": hardware.function("HWR_FindShaderDefs"),
        "LOAD_SHADERS": hardware.function("HWR_LoadCustomShadersFromFile"),
    }, output / "custom_pk3.cpp")
    pipeline_header = Source(engine / "src/hardware/r_viberant/viberant_pipeline.h")
    render(templates / "custom_dispatch.cpp.in", {
        "PIPELINE_ENUMS": pipeline_header.section("enum VSKind", "D3D12_BLEND_DESC MakeBlendDesc"),
        "CUSTOM_STATE": driver12.section("struct CustomProgram\n{", "void SetBlendMode(FBITFIELD flags)"),
        "PROGRAM_EXISTS": driver12.function("ProgramExists"),
        "RETIRE": driver12.function("RetireCustomPipelines"),
        "ADVANCE": driver12.function("AdvanceCustomGeneration"),
        "VALIDATION_KEY": driver12.function("CustomValidationKey"),
        "COMPILE": driver12.function("VibeRant_CompileShaders"),
        "CLEAN": driver12.function("VibeRant_CleanShaders"),
        "LOAD": driver12.function("VibeRant_LoadCustomShader"),
        "SET_SHADER": driver12.function("VibeRant_SetShader").replace("bool reduceEffects", "bool reduceEffects = cv_reducevfx.value != 0"),
    }, output / "custom_dispatch.cpp")
    fog = Source(engine / "src/hardware/r_viberant/shaders.hlsl")
    renderer = Source(engine / "src/r_main.cpp")
    fog_shader = fog.function("PSFogRemap").replace(" : SV_Target", "")
    fog_shader = fog_shader.replace("int3(", "makeint3(").replace("float4(", "make4(")
    fog_shader = re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", fog_shader)
    render(templates / "fog.cpp.in", {
        "FOG_SHADER": fog_shader,
        "FIXED_DIV": Source(engine / "src/m_fixed.c").function("FixedDiv2"),
        "FOG_ROW": re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", fog.function("FogColormap")),
        "SOFTWARE_Z": renderer.function("R_InitLightTables"),
        "SOFTWARE_SCALE": renderer.section("\tmemset(scalelight,", "\n\t// continue to do the software"),
    }, output / "fog.cpp")

    render(templates / "surface_light.cpp.in", {
        "FIXED_DIV": Source(engine / "src/m_fixed.c").function("FixedDiv2"),
        "FOG_ROW": re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", fog.function("FogColormap")),
        "SURFACE_ROW": re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", fog.function("R_DoomColormap")),
        "SOFTWARE_Z": renderer.function("R_InitLightTables"),
        "SOFTWARE_SCALE": renderer.section("\tmemset(scalelight,", "\n\t// continue to do the software"),
        "LIGHT_CONSTANTS": driver12.section("\tc.lightPlane = !(g_program", "\tconst bool updateView ="),
        "PROGRAM_UNIFORMS": driver12.section("struct ProgramUniforms\n{", "ProgramUniforms g_uniforms"),
        "UNIFORM_LIGHT": driver12.section("\tif (surface != NULL)\n\t{\n\t\tu.lighting =", "\n\tif (directional)"),
        # Software's scale index for a sprite, with its semibright statement
        "PROJECT_INDEX": Source(engine / "src/r_things.cpp").section(
            "\t\tlindex = FixedMul(xscale, LIGHTRESOLUTIONFIX)>>(LIGHTSCALESHIFT);", "\n\n\t\tvis->colormap = lights_array[lindex];"),
        "SPLIT_INDEX": Source(engine / "src/r_things.cpp").section(
            "\t\t\t\tlindex = FixedMul(sprite->xscale, LIGHTRESOLUTIONFIX)>>(LIGHTSCALESHIFT);", "\n\n\t\t\t\tnewsprite->colormap = spritelights[lindex];"),
    }, output / "surface_light.cpp")

    semibright_hw = Source(engine / "src/hardware/hw_main.c")
    render(templates / "semibright_light.cpp.in", {
        "SEMIBRIGHT": Source(engine / "src/r_things.cpp").function("R_ThingIsSemiBright"),
        "USE_SHADER": semibright_hw.function("HWR_UseShader"),
        "SEMIBRIGHT_LIGHT": semibright_hw.function("HWR_SemiBrightLight"),
        "POST_HEAD": function_section(semibright_hw, "HWR_ObjectLightLevelPost", "\tconst boolean semibright =", "\tconst boolean papersprite"),
        "POST_TAIL": function_section(semibright_hw, "HWR_ObjectLightLevelPost", "\t// [ZE]: Only an approximation of Software", "\n}"),
        "SPLIT_SPRITE": semibright_hw.function("HWR_SplitSprite"),
        "DRAW_SPRITE": semibright_hw.function("HWR_DrawSprite"),
        "DRAW_MODEL": Source(engine / "src/hardware/hw_md2.c").function("HWR_DrawModel"),
        "DRAW_PRECIPITATION": semibright_hw.function("HWR_DrawPrecipitationSprite"),
        "DRAW_DROP_SHADOW": semibright_hw.function("HWR_DrawDropShadow"),
    }, output / "semibright_light.cpp")

    for kind, param, srv in (("Fog", 16, 11), ("Water", 18, 12)):
        name = "Capture" + kind + "Scene"
        # Expected constants and boxes are literal (see the tables in capture_viberant.cpp.in), not recomputed.
        expected_constants = ("WaterBytes(p.waterViewport[0],p.waterViewport[1],p.waterViewport[2],"
            "p.waterViewport[3],c.waterMode)" if kind == "Water" else "FogBytes(c.fogPlane,30,.5f)")
        bind_checks = (f"assert(bound[{srv}]==&Scene&&bound[13]==&g_waterSine);" if kind == "Water"
            else f"assert(bound[{srv}]==&Scene);")
        clear_binds = (f"bound[{srv}]=bound[13]=nullptr;" if kind == "Water" else f"bound[{srv}]=nullptr;")
        split = f"""
        for(const FlagCase &c:flagCases){{
            {'SetWaterSurface(1);' if kind == 'Water' else ''}
            size_t before=copies.size();int rounds=begins;
            {clear_binds}constants[{param}].clear();
            assert(Capture(&surface,c.flags,poly,4));
            assert(copies.size()==before+1&&begins==rounds+1&&ends==begins);
            SameBox(copies.back(),p.centered);
            assert(constants[{param}]=={expected_constants});
            {bind_checks}
        }}
"""
        specific = """
    // Each face gets current scenery: captures of an identical target copy again.
    size_t count=copies.size();
    for(int i=0;i<2;++i)assert(Capture(&surface,PF_Fog,poly,4));
    assert(copies.size()==count+2);
    // The surface light already includes darkness; only quantize and clamp it.
    // The view ratio is the viewport width over the 128 pixel screen.
    struct LightCase { int light, lightnum; };
    struct WidthCase { int width; float ratio; };
    for(const LightCase &c:std::vector<LightCase>{{0,0},{8,1},{16,2},{24,3},{240,30},{255,31},{400,31}})
        for(const WidthCase &w:std::vector<WidthCase>{{128,1.f},{64,.5f},{32,.25f}}){
            g_gl.viewport[2]=w.width;surface.LightInfo.light_level=c.light;constants[16].clear();
            assert(Capture(&surface,PF_Fog,poly,4));
            assert(constants[16]==FogBytes(0,c.lightnum,w.ratio));
        }
    g_gl.viewport[2]=128;surface.LightInfo.light_level=240;
"""
        if kind == "Water":
            specific = """
    // The viewport rectangle in the constants is {left, top, right, bottom}, inclusive of the last row and column.
    SetWaterSurface(1);constants[18].clear();
    assert(Capture(&surface,PF_Translucent,poly,4));assert(constants[18]==WaterBytes(0,0,127,95,0));
    g_gl.viewport[0]=32;g_gl.viewport[1]=16;g_gl.viewport[2]=96;g_gl.viewport[3]=64;
    SetWaterSurface(1);constants[18].clear();
    assert(Capture(&surface,PF_Environment,poly,4));assert(constants[18]==WaterBytes(32,16,127,79,5));
    g_gl.viewport[0]=g_gl.viewport[1]=0;g_gl.viewport[2]=128;g_gl.viewport[3]=96;
    // Four-sided growth issues up to four strips in one transition round trip.
    const std::vector<std::vector<int>> rectangles={{52,40,60,48},{48,38,58,46},
        {57,43,66,53},{50,25,62,42},{44,48,64,61},{40,20,70,67}};
    for(int reverse:{0,1}){
        InitTarget();const auto original=g_rt.pixels;std::vector<bool> copied(128*96,false);
        SetWaterSurface(1);UINT64 pixelsBefore=g_stats.waterPixels;bool sawFour=false;
        int ux0=128,uy0=96,ux1=0,uy1=0;
        for(size_t i=0;i<rectangles.size();++i){
            const auto &r=rectangles[reverse?rectangles.size()-1-i:i];
            auto piece=Rectangle(r[0],r[1],r[2],r[3]);if(i)SetWaterSurface(2);
            size_t before=copies.size();int rounds=begins;
            bound[12]=bound[13]=nullptr;
            assert(Capture(&surface,PF_Translucent,piece.data(),4));
            assert(bound[12]==&Scene&&bound[13]==&g_waterSine);
            size_t strips=copies.size()-before;assert(strips<=4);sawFour|=strips==4;
            assert(begins-rounds==int(strips!=0)&&ends==begins);
            for(size_t n=before;n<copies.size();++n){
                auto b=copies[n];for(UINT y=b.top;y<b.bottom;++y)for(UINT x=b.left;x<b.right;++x){
                    assert(!copied[y*128+x]);copied[y*128+x]=true;
                }
            }
            for(size_t n=0;n<copied.size();++n)if(copied[n])assert(Scene.pixels[n]==original[n]);
            // The strips together cover exactly the bounding box of every piece so far: each rectangle
            // plus a 16 row ripple margin above and below (clamped to the 96 row target).
            ux0=std::min(ux0,r[0]);ux1=std::max(ux1,r[2]);
            uy0=std::min(uy0,std::max(r[1]-16,0));uy1=std::max(uy1,std::min(r[3]+16,96));
            for(int y=0;y<96;++y)for(int x=0;x<128;++x)
                assert(copied[y*128+x]==(x>=ux0&&x<ux1&&y>=uy0&&y<uy1));
            before=copies.size();rounds=begins;
            assert(Capture(&surface,PF_Translucent,piece.data(),4));
            assert(copies.size()==before&&begins==rounds);
            for(int y=r[1];y<r[3];++y)for(int x=r[0];x<r[2];++x)g_rt.pixels[y*128+x]=99999;
        }
        assert(g_stats.waterPixels-pixelsBefore==UINT64(std::count(copied.begin(),copied.end(),true)));
        if(!reverse)assert(sawFour);
    }
    // Identical bounds in a new group/view or standalone draw capture again.
    for(int state:{0,1}){
        SetWaterSurface(state);size_t before=copies.size();
        assert(Capture(&surface,PF_Translucent,poly,4));assert(copies.size()==before+1);
    }
    SetWaterSurface(1);size_t fullBefore=copies.size();
    assert(Capture(&surface,PF_Translucent,poly,4,true));
    assert(copies.size()==fullBefore+1);D3D12_BOX full={0,0,0,128,96,1};SameBox(copies.back(),full);
"""
        render(templates / "capture_viberant.cpp.in", {
            "MULTIPLY": driver12.function("Multiply"),
            "GLOBALS": (driver12.section("GpuTexture g_waterScene, g_waterSine, g_fogScene;", "bool BindCaptureState();") if kind == "Water" else
                driver12.section("GpuTexture g_waterScene, g_waterSine, g_fogScene;", "UploadAllocation g_waterConstants") +
                driver12.section("UINT64 g_testWaterCopies", "UINT8 g_waterConstantData")),
            "BOUNDS": captures.function(kind + "CaptureBounds").replace(kind + "CaptureBounds", "CaptureBounds"),
            "CAPTURE": captures.function(name).replace(name, "Capture").replace(kind + "CaptureBounds", "CaptureBounds"),
            "CAPTURE_KIND": "#define RR_TEST_WATER_CAPTURE" if kind == "Water" else "",
            "SPLIT_TEST": split,
            "SPECIFIC_TEST": specific,
            "WATER_GROUPING": (templates / "water_grouping.cpp.in").read_text() if kind == "Water" else "",
            "CONTINUES": hardware.function("HWR_WaterPlaneContinues") if kind == "Water" else "",
            "DISPATCH": hardware.section("\t\t\tconst planeinfo_t *plane = sortnode[sortindex[i]].plane;", "\n\t\t}\n#endif") if kind == "Water" else "",
            "SINE_FAILURE": "failSine=true;assert(!Capture(&surface,PF_Translucent,poly,4));failSine=false;" if kind == "Water" else "",
        }, output / (kind.lower() + "_capture_viberant.cpp"))
        generated = output / (kind.lower() + "_capture_viberant.cpp")
        generated.write_text(re.sub(r"\bScene\b", "g_" + kind.lower() + "Scene", generated.read_text()))

    slopes = Source(engine / "src/p_slopes.c")
    render(templates / "wall_light.cpp.in", {
        "FIXED_MUL": fixed_mul(engine),
        "SLOPE_HEIGHT": slopes.function("P_GetSlopeZAt"),
        "LIGHT_HEIGHT": slopes.function("P_GetLightZAt"),
        "FOF_BOTTOM": slopes.function("P_GetFFloorBottomZAt"),
        "STEP_LIGHT": hardware.function("HWR_StepWallLight"),
        "SKIPS_OFFSET": hardware.function("HWR_SoftwareSkipsWallOffset"),
        "SLICE_LIGHT": hardware.function("HWR_SliceWallLight"),
        "CLIP_SLICE": hardware.function("HWR_DrawWallLightSlice"),
        "SPLIT_WALL": hardware.function("HWR_TranslucentWallLight") + hardware.function("HWR_SplitWall"),
    }, output / "wall_light.cpp")
    segs = Source(engine / "src/r_segs.cpp")
    process = hardware.function("HWR_ProcessSeg").split("\n", 1)[1]
    # The two side branches deliberately share spelling. Bound each by its own
    # position in this function, preserving source locations for diagnostics.
    side_start = "\t\t\t\t\t\tif (blendmode != PF_Masked)"
    # The side seen from the front sector takes the fog colormap's light (HWR_FogColormapWallLight), the side seen
    # from the back sector does not; each section ends with its own masked call's statement
    side_end = "HWR_ProjectWall(wallVerts, &Surf, PF_Masked,"
    side_parts = []
    offset = hardware.text.index(process.rstrip("\n"))
    start = 0
    for _ in range(2):
        start = process.index(side_start, start)
        end = process.index(";\n", process.index(side_end, start)) + 1
        side_parts.append(hardware.annotated(offset + start, offset + end))
        start = end
    render(templates / "translucent_wall_light.cpp.in", {
        "HELPER": hardware.function("HWR_TranslucentWallLight"),
        "FOG_LIGHT": hardware.function("HWR_FogColormapWallLight"),
        "SKIPS_OFFSET": hardware.function("HWR_SoftwareSkipsWallOffset"),
        "SPLIT": function_section(hardware, "HWR_SplitWall",
            "\t\tif (!(list[i].flags & FOF_NOSHADE))", "\n\t\tsolid = false;"),
        "MID": function_section(hardware, "HWR_ProcessSeg",
            "\t\t\telse if (!(blendmode & PF_Masked))", "\n\t\t}\n\n\t\t// Sky culling"),
        "SIDE_FRONT": side_parts[0], "SIDE_BACK": side_parts[1],
        "SW_MID": function_section(segs, "R_RenderMaskedSegLoop",
            "\t\tif (tripwire)", "\n\t\tif (lightnum < 0)"),
        "SW_LIST": function_section(segs, "R_RenderMaskedSegLoop",
            "\t\t\tif ((R_CheckColumnFunc(COLDRAWFUNC_FUZZY) == false)\n\t\t\t\t|| (rlight->flags & FOF_FOG)",
            "\n\t\t\trlight->lightnum = lightnum;"),
        "SW_SIDE": function_section(segs, "R_RenderThickSideRange",
            "\t\t// Get correct light level!", "\n\t\tif (lightnum < 0)"),
    }, output / "translucent_wall_light.cpp")
    user = Source(engine / "src/p_user.c")
    generate_player_extras(engine, templates, output)
    # Reinsert the original tests at their old positions in the shared chain.
    player = Source(engine / "src/lua_playerlib.c").function("player_get")
    dispatch = player[player.index('if (fastcmp(field,"valid"))\n'):player.index("\n\telse {")]
    old = dispatch[:dispatch.index("// [ZE]: Check common collision")] + dispatch[dispatch.index('else if (fastcmp(field,"cmd"))'):]
    frozen = (templates.parent / "fixtures/player-reads.inc").read_text(encoding="utf-8")
    for name, branch in re.findall(r'else if \(fastcmp\(field,"(\w+)"\)\)\n\t\t([^\n]+)', frozen):
        marker = f"// [ZE]: Moved {name} up with the other frequent player reads."
        if old.count(marker) != 1:
            raise ValueError("Missing original player read position for " + name)
        old = old.replace(marker, f'else if (fastcmp(field,"{name}"))\n\t\t{branch}')
    fields = re.findall(r'fastcmp\(field,\s*"(\w+)"\)', old)
    if len(fields) != len(set(fields)) or len(fields) != old.count("fastcmp("):
        raise ValueError("Recheck the player field names for aliases or duplicates")
    # Ensure no moved getter disappears from the reconstructed baseline or the game.
    if sorted(fields) != sorted(re.findall(r'fastcmp\(field,\s*"(\w+)"\)', dispatch)):
        raise ValueError("Player field names differ from the original chain")
    render(templates / "player_reads.cpp.in", {
        "FIELDS": ", ".join(map(json.dumps, fields)),
        "ORIGINAL": old,
        "CURRENT": dispatch,
        "CONTROL": dispatch.replace("lua_pushinteger(L, plr->pflags);", "lua_pushinteger(L, plr->pflags2);"),
    }, output / "player_reads.cpp")

    render(templates / "first_person_angle.cpp.in", {
        "HELPER": user.section("static boolean firstpersonsteered[MAXPLAYERS];", "// First person looks out"),
        "SPAWN": function_section(Source(engine / "src/p_mobj.c"), "P_SpawnPlayer",
            "\tP_ResetFirstPersonSteering(playernum);", "\n"),
        "AFTER": function_section(user, "P_PlayerAfterThink",
            "\tconst boolean steered = K_PlayerUsesBotMovement(player);", "\n\tfor (i = 0; i <= r_splitscreen; i++)"),
        "BASELINE": (templates.parent / "fixtures/first-person-baseline.inc").read_text(),
        "BUTTONS": Source(engine / "src/k_kart.c").section("boolean K_KartKickstart(const player_t *player)\n{",
            "SINT8 K_GetForwardMove(const player_t *player)"),
        "SLOPE": user.section("static angle_t firstpersonpitch[MAXSPLITSCREENPLAYERS];",
            "boolean P_MoveChaseCamera(player_t *player, camera_t *thiscam, boolean resetcalled)"),
        "LOOKBACK": Source(engine / "src/r_main.cpp").section(
            "// [ZE]: Whether the last angle given to each view context", "static void R_SetupAimingFrame(int s)"),
        "AIM": Source(engine / "src/r_main.cpp").function("R_SetupAimingFrame"),
        "FIXED_MUL": fixed_mul(engine),
        "TICK": Source(engine / "src/p_tick.c").function("P_RunChaseCameras"),
    }, output / "first_person_angle.cpp")
    main = Source(engine / "src/r_main.cpp")
    render(templates / "first_person_title.cpp.in", {
        "HELPER": main.function("R_ViewNeedsCamera"),
        "CHOICE": function_section(main, "R_SetupFrame",
            "\tif (player->spectator)", "\n\tnewview->sky = false;"),
    }, output / "first_person_title.cpp")
    render(templates / "camera_position.cpp.in", {
        "CAMERA_MENU": Source(engine / "src/menus/options-video-camera.c").section(
            "// The rows show cv_dummycameraposition", "\tNULL,\n\tNULL,\n};") + "\tNULL,\n\tNULL,\n};\n",
        "VIDEO_MENU": Source(engine / "src/menus/options-video-1.c").section(
            "// options menu\nmenuitem_t OPTIONS_Video[] =", "\n};\n\nmenu_t") + "};\n"
            + Source(engine / "src/menus/options-video-1.c").section("menu_t OPTIONS_VideoDef = {", "\n};\n") + "};\n",
        "CVARS": Source(engine / "src/cvars.cpp").section(
            "consvar_t cv_chasecam[MAXSPLITSCREENPLAYERS] = {", "\nconsvar_t cv_deadzone"),
    }, output / "camera_position.cpp")
    things = Source(engine / "src/r_things.cpp")
    batching = Source(engine / "src/hardware/hw_batching.c")
    batch_helper = batching.function("HWR_SetBatchTextures")
    batch_code = batching.section("// The texture for the next polygon", "\n\n#endif // HWRENDER")
    # C allocation conversions only; all collection, sorting and draw logic stays production code.
    for lhs, typ in [("finalVertexArray", "FOutVector"), ("finalVertexIndexArray", "UINT32"),
                     ("collectPolygonArray", "PolygonArrayEntry"), ("collectVertexArray", "FOutVector"),
                     ("polygonArray", "PolygonArrayEntry"), ("polygonIndexArray", "UINT32"),
                     ("unsortedVertexArray", "FOutVector"), ("polygonSortKeys", "PolygonSortKey"),
                     ("polygonNames", "PolygonTextureNames"), ("batchRolePairs", "BatchRolePair"),
                     ("new_index_array", "unsigned int")]:
        batch_code = batch_code.replace(lhs + " = malloc(", lhs + " = (" + typ + " *)malloc(")
    group_sort = batching.section("// [ZE]: Each group keeps its first polygon",
                                  "// [ZE]: Fills the sort key")
    for lhs, typ in [("polygonGroupSlots", "UINT32"), ("polygonSortGroups", "PolygonSortGroup"),
                     ("polygonGroupOrder", "UINT32"), ("polygonGroupForIndex", "UINT32")]:
        assignment = lhs + " = malloc("
        cast = lhs + " = (" + typ + " *)malloc("
        batch_code = batch_code.replace(assignment, cast)
        group_sort = group_sort.replace(assignment, cast)
    # Remove lightTableId from both hash and equality so these keys always share a group.
    light_table_fields = ["\tMIX_GROUP_FIELD(key->lightTableId);\n",
                          "\n\t\t&& key1->lightTableId == key2->lightTableId"]
    bad_group_sort = group_sort
    for field in light_table_fields:
        if bad_group_sort.count(field) != 1:
            raise ValueError("Could not inject the batch sort light table negative control")
        bad_group_sort = bad_group_sort.replace(field, "")
    render(templates / "batch_sort_groups.cpp.in", {
        "KEY": batching.section("// [ZE]: What the sort compares", "// [ZE]: One compact key"),
        "COMPARE": batching.section("// [ZE]: Compares one field", "// [ZE]: Each group keeps"),
        "SORT": group_sort,
        "BAD_SORT": bad_group_sort,
        "BASELINE": Source(templates.parent / "fixtures/batch-sort-baseline.c").section(
            "// Frozen index sort", "\n// END"),
    }, output / "batch_sort_groups.cpp")
    # The three local new_array declarations have distinct pointer types.
    batch_code = batch_code.replace("new_array = malloc(collectPolygon", "new_array = (PolygonArrayEntry *)malloc(collectPolygon")
    batch_code = batch_code.replace("new_array = malloc(", "new_array = (FOutVector *)malloc(")
    cache_code = "\n".join(cache.function(n) for n in ["HWR_LoadPatchMipmap", "HWR_GetPatch", "HWR_GetSpriteBrightmap", "HWR_GetTexture", "HWR_GetLevelFlat"])
    cache_code = cache_code.replace("grPatch = patch->hardware;", "grPatch = (GLPatch_t *)patch->hardware;")
    cache_code = cache_code.replace("patch_t *patch = W_CachePatchNum", "patch_t *patch = (patch_t *)W_CachePatchNum")
    render(templates / "shared_brightmap.cpp.in", {"BATCHING": batch_code, "CACHE": cache_code}, output / "shared_brightmap.cpp")
    # A plane's vertices written straight into the batch, against the frozen HWR_ProcessPolygon. The production text of
    # HWR_RenderPlane is checked for what it does between the two calls. Each negative control breaks one piece.
    plane_text = Source(engine / "src/hardware/hw_main.c").function("HWR_RenderPlane").split("\n", 1)[1]
    plane_mutations = {
        "commit_forgets_vertices": (batch_code, "\tcollectVertexArraySize += iNumPts;\n}", "}"),
        "reserve_grows_early": (batch_code,
            "while (collectVertexArraySize + (int)iNumPts > collectVertexArrayAllocSize)",
            "while (collectVertexArraySize + (int)iNumPts >= collectVertexArrayAllocSize)"),
        "commit_ignores_texture": (batch_code, "collectPolygonArray[collectPolygonArraySize].texture = current_texture;",
            "collectPolygonArray[collectPolygonArraySize].texture = NULL;"),
        "begin_returns_the_start": (batch_code, "\treturn &collectVertexArray[collectVertexArraySize];",
            "\treturn &collectVertexArray[0];"),
        "plane_adds_a_polygon_between": (plane_text, "\t\tHWR_CommitBatchPolygon(&Surf",
            "\t\tHWR_ProcessPolygon(&Surf, planeVerts, 3, 0, 0, false);\n\t\tHWR_CommitBatchPolygon(&Surf"),
        "plane_touches_the_arrays_between": (plane_text, "\tHWR_Lighting(&Surf",
            "\tcollectVertexArraySize = 0;\n\tHWR_Lighting(&Surf"),
    }
    for name, (text, old, new_text) in plane_mutations.items():
        if text.count(old) != 1:
            raise ValueError(f"Could not inject the plane batch polygon {name} negative control")
    render(templates / "plane_batch_polygon.cpp.in", {"BATCHING": batch_code, "PLANE": plane_text}, output / "plane_batch_polygon.cpp")
    for name, (text, old, new_text) in plane_mutations.items():
        render(templates / "plane_batch_polygon.cpp.in", {
            "BATCHING": batch_code.replace(old, new_text) if text is batch_code else batch_code,
            "PLANE": plane_text.replace(old, new_text) if text is plane_text else plane_text,
        }, output / f"plane_batch_polygon_{name}.cpp")
    # The cache functions that unlock their pixels, with a negative control for each way the unlocking can go wrong:
    # one that unlocks what the GPU already has (the call this change removes), and one that never unlocks.
    unlock_code = "\n".join(cache.function(n) for n in [
        "HWR_LoadPatchMipmap", "HWR_UpdatePatchMipmap", "HWR_GetPatch", "HWR_GetSpriteBrightmap",
        "HWR_GetRawFlat", "HWR_GetTexture", "HWR_GetLevelFlat", "HWR_UnlockCachedPatch"])
    unlock_code = unlock_code.replace("= patch->hardware;", "= (GLPatch_t *)patch->hardware;")
    unlock_code = unlock_code.replace("patch_t *patch = W_CachePatchNum", "patch_t *patch = (patch_t *)W_CachePatchNum")
    blended_code = "\n".join([cache.function("HWR_ColormapGeneration"), cache.function("HWR_ColormapUnchanged"),
        Source(engine / "src/hardware/hw_md2.c").function("HWR_GetBlendedTexture")])
    blended_code = blended_code.replace("newMipmap = calloc(", "newMipmap = (GLMipmap_t *)calloc(")
    blended_code = blended_code.replace("= patch->hardware;", "= (GLPatch_t *)patch->hardware;").replace(
        "grBlendPatch = blendpatch->hardware", "grBlendPatch = (GLPatch_t *)blendpatch->hardware")
    unlock_skips = ("if (!resident) // [ZE]: see HWR_GetTexture\n", "if (!brightresident) // [ZE]: see HWR_GetTexture\n",
                    "if (!brightresident) // [ZE]: see above\n", "if (!resident) // [ZE]: see above\n",
                    "if (gpatch->mipmap->downloaded)\n\t\treturn;")
    for text in unlock_skips:
        if text not in unlock_code:
            raise ValueError("Could not inject the cache unlock negative controls: " + text)
    always = unlock_code
    for text in unlock_skips:
        always = always.replace(text, text.split(")")[0].replace("if (!", "if (") + " || true)\n" if text.startswith("if (!") else "")
    always_blended = blended_code.replace("// found the colormap, set it to the correct texture\n",
        "// found the colormap, set it to the correct texture\n\t\t\t\tZ_ChangeTag(grMipmap->data, PU_HWRMODELTEXTURE_UNLOCKED);\n")
    if always_blended == blended_code or always == unlock_code:
        raise ValueError("Could not inject the cache unlock negative controls")
    for name, change, code, blended in (
        ("", "#define Z_ChangeTag(p,t) zoneChange(p, t)", unlock_code, blended_code),
        ("_always_unlocks", "#define Z_ChangeTag(p,t) zoneChange(p, t)", always, always_blended),
        ("_never_unlocks", "#define Z_ChangeTag(p,t) noChange(p, t)", unlock_code, blended_code),
        # One site at a time, so the checks of each are shown to fail by themselves
        ("_blended_always_unlocks", "#define Z_ChangeTag(p,t) zoneChange(p, t)", unlock_code, always_blended),
        ("_cached_patch_always_unlocks", "#define Z_ChangeTag(p,t) zoneChange(p, t)",
         unlock_code.replace(unlock_skips[-1], ""), blended_code),
    ):
        render(templates / "cache_unlock.cpp.in", {"CHANGE_TAG": change, "CACHE": code, "BLENDED": blended},
               output / f"cache_unlock{name}.cpp")
    # The colormapped patch cache and the translation colormap cache whose generation it reads, against the frozen
    # HWR_GetMappedPatch. Each negative control changes one piece of the argument that a colormap's bytes can only
    # change where the generation rises, and the same test must fail on it.
    draw_source = Source(engine / "src/r_draw.cpp")
    colormap_draw = "\n".join([
        draw_source.section("#define DEFAULT_TT_CACHE_INDEX MAXSKINS", "CV_PossibleValue_t Color_cons_t"),
        draw_source.function("R_GetTranslationColormap"), draw_source.function("R_FlushTranslationColormapCache")])
    # The lookup table comes with mapped_patch_functions, and HWR_FreeTextureColormaps clears it, so it follows them.
    colormap_cache = "\n".join([cache.function(name).replace(
        "= patch->hardware;", "= (GLPatch_t *)patch->hardware;") for name in [
        "HWR_LoadPatchMipmap", "HWR_UpdatePatchMipmap", "HWR_GetPatch"]]
        + [mapped_patch_functions(cache), cache.function("HWR_FreeTextureColormaps").replace(
            "= patch->hardware;", "= (GLPatch_t *)patch->hardware;")])
    mapped_stamp = "grMipmap->colormap->generation = HWR_ColormapGeneration(colormap, immutable);"
    colormap_mutations = {
        "cmap_set_not_inserted": (colormap_draw, "\t\t\tR_TranslationColormapSetInsert(ret);\n", ""),
        "cmap_set_not_cleared": (colormap_draw,
            "\tR_TranslationColormapSetClear(); // [ZE]: Clear membership before freed addresses can name other data.\n", ""),
        "cmap_set_no_overflow_fallback": (colormap_draw,
            "\t// [ZE]: Above the set's entry limit, use the complete original scan until the cache is flushed.\n",
            "\tif (translation_colormap_set_overflow)\n\t\treturn 0;\n"),
        "cmap_set_null_matches": (colormap_draw, "\tif (!colormap)\n\t\treturn 0;\n", ""),
        "no_bump_on_rebuild": (colormap_draw,
            "\t\t\tR_ChangedTranslationColormaps(); // [ZE]: before the bytes change, see r_translation_colormap_generation\n", ""),
        "no_bump_on_flush": (colormap_draw,
            "\tR_ChangedTranslationColormaps(); // [ZE]: before the colormaps' memory is freed, see r_translation_colormap_generation\n", ""),
        "untracked_has_generation": (colormap_cache,
            "\treturn R_TranslationColormapGeneration(colormap);", "\treturn colormap ? r_translation_colormap_generation : 0;"),
        "string_range_too_wide": (colormap_cache, "(uintptr_t)purplemap + 15 * 256", "(uintptr_t)purplemap + 16 * 256"),
        "string_range_starts_early": (colormap_cache, "(uintptr_t)colormap >= (uintptr_t)purplemap &&", "(uintptr_t)colormap + 256 >= (uintptr_t)purplemap &&"),
        "everything_unchanged": (colormap_cache,
            "\treturn colormap->generation == HWR_COLORMAP_IMMUTABLE\n\t\t|| (colormap->generation != 0 && colormap->generation == r_translation_colormap_generation);",
            "\treturn colormap != NULL;"),
        "generation_zero_matches": (colormap_cache,
            "(colormap->generation != 0 && colormap->generation == r_translation_colormap_generation)",
            "(colormap->generation == r_translation_colormap_generation || colormap->generation == 0)"),
        "changed_copy_stamped": (colormap_cache,
            mapped_stamp + "\n\t\t\t\tHWR_UpdatePatchMipmap", "grMipmap->colormap->generation = r_translation_colormap_generation;\n\t\t\t\tHWR_UpdatePatchMipmap"),
        "made_copy_stamped": (colormap_cache,
            "newMipmap->colormap->generation = HWR_ColormapGeneration(colormap, immutable);", "newMipmap->colormap->generation = r_translation_colormap_generation;"),
        "found_copy_stamped": (colormap_cache,
            "\t\t\t\tif (grMipmap->colormap->generation || immutable)\n\t\t\t\t\t" + mapped_stamp,
            "\t\t\t\tgrMipmap->colormap->generation = r_translation_colormap_generation;"),
        "list_drops_the_rest": (colormap_cache,
            "grMipmap->nextcolormap = grPatch->mipmap->nextcolormap;", "grMipmap->nextcolormap = NULL;"),
        "list_keeps_the_gap": (colormap_cache, "previous->nextcolormap = grMipmap->nextcolormap;", ""),
        # The lookup table in front of the list: each control breaks one piece of the argument that a hit is the mipmap
        # the walk would have found, and that no slot outlives what it points to.
        "table_not_cleared_on_free": (colormap_cache, "\tHWR_InvalidateMappedPatchCache();\n", ""),
        "table_never_cleared": (colormap_cache,
            "\tif (!hwr_mapped_patch_cache_dirty)\n\t\treturn;", "\tif (true)\n\t\treturn;"),
        "table_keeps_slots": (colormap_cache,
            "\tmemset(hwr_mapped_patch_cache, 0, sizeof hwr_mapped_patch_cache);", "\t(void)0;"),
        "table_matches_patch_only": (colormap_cache,
            "slot->patch == grPatch && slot->colormap == colormap", "slot->patch == grPatch"),
        "table_matches_colormap_only": (colormap_cache,
            "slot->patch == grPatch && slot->colormap == colormap", "slot->colormap == colormap"),
        "table_hit_skips_comparison": (colormap_cache,
            "grMipmap = slot->mipmap;\n\t\tgoto found;", "HWR_LoadPatchMipmap(patch, slot->mipmap);\n\t\treturn;"),
        "table_found_stores_wrong_mipmap": (colormap_cache, "slot->mipmap = grMipmap;", "slot->mipmap = previous;"),
        "table_made_stores_wrong_mipmap": (colormap_cache, "slot->mipmap = newMipmap;", "slot->mipmap = grPatch->mipmap;"),
    }
    for name, (text, old, new) in colormap_mutations.items():
        if text.count(old) != 1:
            raise ValueError(f"Could not inject the colormap cache {name} negative control")
    colormap_reference = (templates.parent / "fixtures/mapped-patch-baseline.c").read_text(encoding="utf-8")
    render(templates / "colormap_cache.cpp.in", {
        "DRAW": colormap_draw, "CACHE": colormap_cache, "REFERENCE": colormap_reference}, output / "colormap_cache.cpp")
    for name, (text, old, new) in colormap_mutations.items():
        changed_cache = colormap_cache.replace(old, new) if text is colormap_cache else colormap_cache
        if name == "table_hit_skips_comparison":
            # This mutation removes the sole goto, so also remove its unused label: -Werror must test behavior.
            label = "\t\tfound: // [ZE]: shared found-mipmap path for table hits and list matches\n"
            if changed_cache.count(label) != 1:
                raise ValueError("Could not remove the colormap table-hit control's orphaned label")
            changed_cache = changed_cache.replace(label, "")
        render(templates / "colormap_cache.cpp.in", {
            "DRAW": colormap_draw.replace(old, new) if text is colormap_draw else colormap_draw,
            "CACHE": changed_cache,
            "REFERENCE": colormap_reference}, output / f"colormap_cache_{name}.cpp")
    opengl = Source(engine / "src/hardware/r_opengl/r_opengl.c")
    # Normalize only the exported macro signatures so Source.function can parse them.
    opengl.text = re.sub(r"EXPORT void HWRAPI\((\w+)\) ", r"void \1", opengl.text)
    from source import syntax
    opengl.code = syntax(opengl.text)
    gl_code = "\n".join(opengl.function(n) for n in ["SetNoTexture", "UpdateTexture", "SetTexture"])
    gl_code = gl_code.replace("FTextureInfo *newTex = calloc(", "FTextureInfo *newTex = (FTextureInfo *)calloc(")
    constants = sorted(set(re.findall(r"\bGL_[A-Z0-9_]+", gl_code)) - {"GL_TEXTURE0", "GL_TEXTURE1", "GL_MSG_W"})
    constants = [n for n in constants if not n.startswith("GL_TEXFMT_")]
    render(templates / "shared_brightmap_gl.cpp.in", {
        "CONSTANTS": "enum { GL_TEXTURE0=0, GL_TEXTURE1=1, " + ", ".join(constants) + " };",
        "FUNCTIONS": gl_code,
    }, output / "shared_brightmap_gl.cpp")
    encore_parts = {
        "SELECT": function_section(hardware, "HWR_ProjectSprite",
            "\tINT32 skinnum = TC_DEFAULT;", "\n\t// set top/bottom coords"),
        "SOFTWARE_FULLBRIGHT": function_section(things, "R_DrawVisSprite",
            "\tdc.lightmap = colormaps;\n\n\tdc.fullbright = colormaps;", "\n\tdc.texturemid = vis->texturemid;"),
        "DRAW_COLUMN": cache.function("HWR_DrawColumnInCache"),
        "TEXTURE_PALETTE": cache.function("HWR_GetTexturePalette"),
        "CONVERT_LIGHT_TABLE": cache.function("HWR_ConvertLightTable"),
        "GET_PATCH": cache.function("HWR_GetPatch"),
    }
    encore_parts["GET_MAPPED_PATCH"] = mapped_patch_functions(cache)
    for token, function in (("LOAD_PATCH", "HWR_LoadPatchMipmap"), ("UPDATE_PATCH", "HWR_UpdatePatchMipmap")):
        encore_parts[token] = cache.function(function).replace(
            "grPatch = patch->hardware;", "grPatch = (GLPatch_t *)patch->hardware;").replace(
            "newMipmap = calloc(", "newMipmap = (GLMipmap_t *)calloc(").replace(
            "newMipmap->colormap = Z_Calloc(", "newMipmap->colormap = (GLColormap_t *)Z_Calloc(")
    render(templates / "encore_brightmap.cpp.in", encore_parts, output / "encore_brightmap.cpp")

    rotation = Source(engine / "src/r_patchrotation.c")
    patch_source = Source(engine / "src/r_patch.cpp")
    pictures = Source(engine / "src/r_picformats.c")
    # C allocation assignments gain explicit casts only for the C++ harness.
    def cpp_alloc(code):
        for lhs, typ in [("rotsprite", "rotsprite_t"), ("rotsprite->patches", "void *"),
                         ("rawdst", "UINT16"), ("rawconv", "UINT16"), ("pixels", "UINT16"),
                         ("imgbuf", "UINT8"), ("img", "UINT8")]:
            code = code.replace(lhs + " = Z_", lhs + " = (" + typ + " *)Z_")
        code = code.replace("? PICFLAGS_XFLIP : 0", "? PICFLAGS_XFLIP : PICFLAGS_NONE")
        code = code.replace(", 0, 0, 0);", ", 0, 0, PICFLAGS_NONE);")
        code = code.replace("patch = W_CachePatchNum", "patch = (patch_t *)W_CachePatchNum")
        code = code.replace("return rotsprite->patches[idx];", "return (patch_t *)rotsprite->patches[idx];")
        return code
    rotation_parts = "\n".join(cpp_alloc(rotation.function(name)) for name in [
        "RotatedPatch_Create", "RotatedPatch_CalculateDimensions", "RotatedPatch_Sample",
        "Patch_FreeInvalidatedBrightmaps", "Patch_InvalidateRotatedBrightmaps",
        "Patch_GetRotatedBrightmap", "RotatedPatch_DoRotation", "Patch_GetRotatedSprite",
        "RotatedPatch_Geometry", "Patch_GetRollGeometry"])
    picture_parts = "\n".join(cpp_alloc(pictures.function(name)) for name in [
        "Picture_FormatBPP", "Picture_IsInternalPatchFormat", "Picture_IsDoomPatchFormat",
        "Picture_IsPatchFormat", "Picture_IsFlatFormat", "Picture_GetPatchPixel",
        "Picture_PatchConvert", "Picture_FlatConvert", "Picture_Convert"])
    free_parts = "\n".join(patch_source.function(name) for name in [
        "Patch_Create", "Patch_FreeData", "Patch_Free", "Patch_FreeTagsCallback", "Patch_FreeTags"])
    sprite_parts = {
        "ROTATION": rotation_parts,
        "ROLL_SURFACE": hardware.function("HWR_RollSurface") + hardware.function("HWR_SpriteUV"),
        "ROLL_SHADER": Source(engine / "src/hardware/r_viberant/shaders.hlsl").function("RollSource").replace("return int2(", "return makeInt2("),
        "BASELINE": cpp_alloc(Source(Path(__file__).parent / "fixtures/sprite-rotation-baseline.c").section(
            "static void Baseline_CalculateDimensions", "\n// END")),
        "PICTURES": picture_parts,
        "PATCHES": free_parts,
        "TEXTURE_COORDS": function_section(hardware, "HWR_DrawSprite",
            "\tif (spr->flip)", "\n\n\t// This needs to be AFTER"),
        "CACHE_BRIGHT": things.function("R_CacheSpriteBrightMap"),
        # C permits these void-pointer assignments; add only the C++ harness cast.
        "LOAD_BRIGHT": cache.function("HWR_GetSpriteBrightmap").replace(
            "grPatch = patch->hardware;", "grPatch = (GLPatch_t *)patch->hardware;"),
        "LOAD_PATCH": cache.function("HWR_LoadPatchMipmap").replace(
            "grPatch = patch->hardware;", "grPatch = (GLPatch_t *)patch->hardware;"),
        "GET_PATCH": cache.function("HWR_GetPatch"),
        "SELECT": function_section(hardware, "HWR_ProjectSprite",
            "\n\trot = thing->frame&FF_FRAMEMASK;", "\n\tsprframe ="),
        "PROJECT": function_section(hardware, "HWR_ProjectSprite",
            "\tvis->rotated = false;", "\n\tvis->mobj = thing;"),
        "PROJECT_PRECIP": function_section(hardware, "HWR_ProjectPrecipitationSprite",
            "\tvis->gpatch =", "\n\tvis->flip ="),
        "CURRENT_TEXTURE": batching.function("HWR_SetCurrentTexture") + batch_helper,
        # The draw loop's calls, which the replays below make through the main thread's table
        "BATCH_CALLS": batching.section("typedef struct\n{\n\tvoid (*SetShader)(int shader);",
            "#ifdef HAVE_VIBERANT\nstatic void HWR_DriverSetShader"),
        "BATCH_FIRST": function_section(batching, "HWR_DrawSortedBatches",
            "\tif (currentPolyFlags & PF_NoTexture)", "\n\twhile (1)"),
        "BATCH_ROLL": function_section(batching, "HWR_DrawSortedBatches",
            "#ifdef HAVE_VIBERANT\n\t\t\tif (batchVibeRant && (((currentPolyFlags", "\n\t\t\tif (currentPolyFlags != nextPolyFlags)"),
        "BATCH_CHANGE": function_section(batching, "HWR_DrawSortedBatches",
            "\t\t\tif (currentTexture != nextTexture || currentBrightmap != nextBrightmap)",
            "\n\t\t\tif (currentPolyFlags != nextPolyFlags)"),
        "BATCH_NEXT": function_section(batching, "HWR_DrawSortedBatches",
            "\t\tif (changeTexture)", "\n\t\tif (changePolyFlags)"),
        "FIND_TEXTURE": driver12.function("FindTexture"),
        "BIND_TEXTURE": driver12.function("BindTexture"),
        "NO_TEXTURE": driver12.function("SetNoTexture"),
        "SET_TEXTURE": driver12.function("BindDownloadedTexture") + "\n" + driver12.function("SetTextureInternal"),
        "UPLOAD_BIND": function_section(driver12, "UpdateTextureInternal",
            "\tif (!(pTexInfo->flags & TF_BRIGHTMAP))", "\n\tTexture *texture = FindTexture(num);"),
    }
    for token, function, after in [
        ("DRAW", "HWR_DrawSprite", "\n\tif (spr->flip)"),
        ("SPLIT", "HWR_SplitSprite", "\n\tbaseWallVerts[0].x"),
        ("PRECIP", "HWR_DrawPrecipitationSprite", "\n\t// colormap test"),
    ]:
        sprite_parts[token] = function_section(hardware, function,
            "\tHWR_GetMappedPatch(gpatch, spr->colormap);", after)
    render(templates / "sprite_brightmap.cpp.in", sprite_parts, output / "sprite_brightmap.cpp")

    # A spring wholly inside solid is not drawn (HWR_SpringHidden), decided from the level alone. The test runs the
    # rule's production text. The sprite submissions and the level walk keep none of the silhouette clipping that
    # Software's draw order for springs needed.
    # Comments are stripped first, so a commented-out test doesn't count, and the test has to be the condition under
    # which the one sprite projection of the loop happens.
    add_sprites = re.sub(r"//[^\n]*", "", hardware.function("HWR_AddSprites"))
    if add_sprites.count("HWR_ProjectSprite(thing);") != 1 or len(re.findall(
            r"if \(R_ThingVisible\(thing\) && !HWR_SpringHidden\(thing\)\)\s*\{\s*HWR_ProjectSprite\(thing\);\s*\}",
            add_sprites)) != 1:
        raise ValueError("HWR_AddSprites must project a thing's sprite only when HWR_SpringHidden says it isn't hidden")
    for source_file in sorted((engine / "src/hardware").rglob("*")):
        if source_file.suffix not in (".c", ".cpp", ".h", ".inc", ".hlsl"):
            continue
        text = source_file.read_text(encoding="utf-8")
        for retired in ("HWR_AddSpringWall", "HWR_AddSpringFOFPlane", "HWR_SpringSubtract", "HWR_DrawSpringPolygon",
                "HWR_SpringModelBegin", "HWR_DrawSpringModel", "HWR_SpringProbe", "hwr_springwalls",
                "UseSpringMask", "DrawSpringMask"):
            if retired in text:
                raise ValueError(f"{source_file}: {retired} is spring silhouette clipping, which no longer exists")
    for name in ("HWR_SplitSprite", "HWR_DrawSprite"):
        if "HWR_ProcessSpritePolygon(" not in hardware.function(name):
            raise ValueError(f"{name} must submit its sprite polygons without any spring clipping")
    rule = (hardware.function("HWR_SpringSeeThrough") + hardware.function("HWR_SpringBodyInSolid")
        + hardware.function("HWR_SpringHidden"))
    # Each negative control changes one piece of the rule that the cases are meant to pin down.
    mutations = {
        "NO_SPRITE_POINT": ("if (thing->sprxoff || thing->spryoff)", "if (false)"),
        "NO_POSITION_POINT": (
            "\tif (HWR_SpringBodyInSolid(thing, thing->subsector->sector, thing->x, thing->y))\n\t\treturn true;\n", ""),
        "SPRITE_POINT_NOT_OFFSET": (
            "const fixed_t x = thing->x + thing->sprxoff, y = thing->y + thing->spryoff;",
            "const fixed_t x = thing->x, y = thing->y;"),
        "SPRITE_POINT_IN_POSITION_SECTOR": ("R_PointInSubsector(x, y)->sector", "thing->subsector->sector"),
        "FLOOR_STRICT": ("top <= P_GetSectorFloorZAt(sector, x, y)", "top < P_GetSectorFloorZAt(sector, x, y)"),
        "CEILING_STRICT": ("thing->z >= P_GetSectorCeilingZAt(sector, x, y)", "thing->z > P_GetSectorCeilingZAt(sector, x, y)"),
        "FOF_TOP_STRICT": ("top <= P_GetFFloorTopZAt(rover, x, y)", "top < P_GetFFloorTopZAt(rover, x, y)"),
        "FOF_BOTTOM_STRICT": ("thing->z >= P_GetFFloorBottomZAt(rover, x, y)", "thing->z > P_GetFFloorBottomZAt(rover, x, y)"),
        "FLOOR_AT_POSITION": ("top <= P_GetSectorFloorZAt(sector, x, y)", "top <= P_GetSectorFloorZAt(sector, thing->x, thing->y)"),
        "CEILING_AT_POSITION": ("thing->z >= P_GetSectorCeilingZAt(sector, x, y)",
            "thing->z >= P_GetSectorCeilingZAt(sector, thing->x, thing->y)"),
        "FOF_TOP_AT_POSITION": ("top <= P_GetFFloorTopZAt(rover, x, y)", "top <= P_GetFFloorTopZAt(rover, thing->x, thing->y)"),
        "FOF_BOTTOM_AT_POSITION": ("thing->z >= P_GetFFloorBottomZAt(rover, x, y)",
            "thing->z >= P_GetFFloorBottomZAt(rover, thing->x, thing->y)"),
        "LOOKUP_AT_POSITION_X": ("R_PointInSubsector(x, y)->sector", "R_PointInSubsector(thing->x, y)->sector"),
        "LOOKUP_AT_POSITION_Y": ("R_PointInSubsector(x, y)->sector", "R_PointInSubsector(x, thing->y)->sector"),
        "SKIPPED_FLOOR_STOPS": ("\t\t\tcontinue;\n", "\t\t\tbreak;\n"),
        "NO_RENDERPLANES": ("|| !(rover->fofflags & FOF_RENDERPLANES) ", ""),
        "WATER_SOLID": ("|| (rover->fofflags & FOF_SWIMMABLE) ", ""),
        "NO_RENDERSIDES": ("|| !(rover->fofflags & FOF_RENDERSIDES)\n\t\t\t", ""),
        "NO_EXISTS": ("!(rover->fofflags & FOF_EXISTS) || ", ""),
        "NO_SEE_THROUGH": (" || HWR_SpringSeeThrough(rover))", ")"),
        "ALPHA_255_SOLID": ("fof->alpha < 256", "fof->alpha < 255"),
        "BLEND_SOLID": ("(fof->alpha < 256 || fof->blend)", "(fof->alpha < 256)"),
        "FOG_SOLID": ("(fof->fofflags & FOF_FOG)\n\t\t|| ", ""),
        "NO_ALWAYS_ON_TOP": ("\n\t\t|| (thing->renderflags & RF_ALWAYSONTOP)", ""),
        "NO_DEBUG_SPRITECLIP": (" || cv_debugrender_spriteclip.value", ""),
        "NO_SPRING_FLAG": ("!(thing->flags & MF_SPRING) || ", ""),
        "WRITES_MOBJ": ("const fixed_t top = thing->z + thing->height;",
            "const fixed_t top = thing->z + thing->height;\n\t((mobj_t *)thing)->momz++;"),
    }
    for name, (original, _) in mutations.items():
        if rule.count(original) != 1:
            raise ValueError(f"Could not inject the spring hiding {name} negative control")
    spring_parts = {"RULE": rule}
    for name, (original, replacement) in mutations.items():
        spring_parts[name] = rule.replace(original, replacement)
    render(templates / "spring_hidden.cpp.in", spring_parts, output / "spring_hidden.cpp")

    render(templates / "splat_clear.cpp.in", {
        "SPLAT": hardware.section("// [ZE]: How far the floor under a floor sprite rises over the sprite",
            "static void HWR_DrawSprite(gl_vissprite_t *spr)"),
        "CALL": function_section(hardware, "HWR_DrawSprite", "\tHWR_SpriteVertices(spr, wallVerts);",
            "\n\n\t// cache the patch in the graphics card memory"),
    }, output / "splat_clear.cpp")

    render(templates / "distortion.cpp.in", {
        "VERTEX": Source(engine / "src/hardware/r_viberant/viberant_screens.inc").function("PostImageVertex"),
        "POSTPROCESS": hardware.function("HWR_DoPostProcessor"),
    }, output / "distortion.cpp")

    water = Source(engine / "src/hardware/r_viberant/shaders.hlsl")
    def native_water(name):
        code = water.function(name).replace(" : SV_Target", "")
        code = code.replace("int3(", "makeint3(").replace("float4(", "make4(")
        return re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", code)
    render(templates / "water.cpp.in", {
        "OFFSET": native_water("WaterBackgroundOffset"),
        "BLEND": native_water("BlendWaterScene"),
        "WATER_SHADER": native_water("PSWaterRefraction"),
        "SOFTWARE_OFFSET": Source(engine / "src/r_plane.cpp").function("R_CalculateRippleOffset"),
        "FIXED_DIV": Source(engine / "src/m_fixed.c").function("FixedDiv2"),
        "FIXED_MUL": fixed_mul(engine),
    }, output / "water.cpp")


    fixture = json.loads((templates.parent / "fixtures/water-palace-water.json").read_text())
    fixed = lambda value: str(int(value * 65536))
    fixture_code = ["const std::vector<Water> mapWater={"]
    for w in fixture["waters"]:
        fixture_code.append(f"    {{{w['line']},{fixed(w['bottom'])},{fixed(w['top'])}}},")
    fixture_code.append("};\nconst std::vector<SectorCase> mapSectors={")
    for case in fixture["sectors"]:
        lines = ",".join(map(str, case["water_lines"]))
        fixture_code.append(f"    {{{case['sector']},{fixed(case['floor'])},{fixed(case['ceiling'])},{{{lines}}}}},")
    fixture_code.append("};")
    software = Source(engine / "src/r_plane.cpp")
    render(templates / "water_visibility.cpp.in", {
        "HIDDEN": hardware.function("HWR_FOFPlaneIsHidden"),
        "SOFTWARE": software.section("\t\t\t// Don't draw planes that shouldn't be drawn.",
            "\n\t\t\tif (pl->ffloor->fofflags & FOF_TRANSLUCENT)").replace("return;", "return true;"),
        "TOP": hardware.section("\t\t\tif (!HWR_FOFPlaneIsHidden(rover, *rover->topheight)", "\n\t\t\t{"),
        "BOTTOM": hardware.section("\t\t\tif (!HWR_FOFPlaneIsHidden(rover, *rover->bottomheight)", "\n\t\t\t{"),
        "FIXTURE": "\n".join(fixture_code),
    }, output / "water_visibility.cpp")


    reuse = hardware.function("HWR_CanReuseSkyDome")
    reuse_checks = ["sky->data != NULL", "sky->loops != NULL", "!sky->rebuild", "sky->rows == 4",
                    "sky->columns == 64", "sky->width == texture->width", "sky->height == texture->height",
                    "offsets_valid &&", "built_offset == cur_offset", "built_mid == cur_mid"]
    reuse_controls = []
    for index, check in enumerate(reuse_checks):
        if reuse.count(check) != 1:
            raise ValueError("Could not inject a sky reuse negative control")
        reuse_controls.append(reuse.replace("HWR_CanReuseSkyDome(", f"SkyReuseControl{index}(")
                              .replace(check, "true &&" if check.endswith("&&") else "true")
                              .replace("{\n", "{\n    (void)texture; (void)offsets_valid; (void)built_offset; (void)built_mid; (void)cur_offset; (void)cur_mid;\n", 1))
    render(templates / "sky.cpp.in", {
        "SETUP": Source(engine / "src/r_sky.c").function("R_SetupSkyDraw"),
        "OFFSETS": hardware.function("HWR_ApplySkyTextureOffsets"),
        "VERTEX": hardware.function("HWR_SkyDomeVertex"),
        "REUSE": reuse,
        "REUSE_CONTROLS": "\n".join(reuse_controls) + "\nstatic const ReuseCheck reuseControls[]={"
            + ",".join(f"SkyReuseControl{i}" for i in range(len(reuse_controls))) + "};",
    }, output / "sky.cpp")

    bsp = Source(engine / "src/r_bsp.cpp")
    fixture = json.loads((templates.parent / "fixtures/water-palace-horizons.json").read_text())
    names = {"F_SKY1": 1, "~015": 2, "WCZFLA01": 3}
    fixture_code = []
    for case in fixture["horizons"]:
        fixture_code.append(f"    {{ // Water Palace line {case['line']}, sectors {case['front_sector']}/{case['back_sector']}")
        fixture_code.append("        sector_t a=BlankSector(),b=BlankSector();")
        for variable, fields in (("a", case["front"]), ("b", case["back"])):
            for key, member in (("heightfloor", "floorheight"), ("heightceiling", "ceilingheight")):
                fixture_code.append(f"        {variable}.{member}={int(float(fields[key])*65536)};")
            for key, member in (("texturefloor", "floorpic"), ("textureceiling", "ceilingpic")):
                fixture_code.append(f"        {variable}.{member}={names[fields[key]]};")
            fixture_code.append(f"        {variable}.lightlevel={fields['lightlevel']};")
            if "damagetype" in fields:
                if fields["damagetype"] != "DeathPit":
                    raise ValueError("Unexpected fixture damage type")
                fixture_code.append(f"        {variable}.damagetype=SD_DEATHPIT;")
            # The actual horizon sectors have default offsets, slope pointers,
            # lighting overrides and no tags. Fail if the fixture changes.
            allowed = {"heightfloor", "heightceiling", "texturefloor", "textureceiling", "lightlevel", "damagetype"}
            defaults = {"yscalefloor": "1.0", "yscaleceiling": "1.0", "xscalefloor": "1.0", "xscaleceiling": "1.0",
                        "xpanningfloor": "0.0", "ypanningfloor": "0.0", "xpanningceiling": "0.0", "ypanningceiling": "0.0",
                        "rotationfloor": "0.0", "rotationceiling": "0.0"}
            if any(k not in allowed and fields[k] != defaults.get(k) for k in fields):
                raise ValueError("Unexpected fixture surface properties")
        if case["side"].get("texturemiddle", "-") != "-":
            raise ValueError("Unexpected fixture middle texture")
        fixture_code.extend(["        seg.backsector=&b;",
            "        bool extend=RenderHorizonCondition(&seg,&a);",
            "        assert(extend==SoftwareDrawsLine(&seg,&a));",
            "        ++cases;if(!extend)++skipped;", "    }"])
    thread = Source(engine / "src/hardware/r_viberant/viberant_thread.cpp")
    offset = thread.function("QueueOffset")
    render(templates / "viberant_queue_offset.cpp.in", {
        "SIZES": thread.section("constexpr size_t kAlignment =", "#ifdef _UWP"),
        "RECORD": thread.section("enum class RecordKind", "class Wakeup"),
        "OFFSET": offset,
        "WRONG_SIZE": offset.replace("QueueOffset(", "WrongSize(").replace("% kQueueBytes", "% (kQueueBytes / 2)"),
        "MASK_ALL": offset.replace("QueueOffset(", "MaskAll(").replace("% capacity", "& (capacity - 1)"),
        "AT": thread.section("std::byte *At(", "bool Done("),
        "ENQUEUE": thread.section("template<class Command, class Copy>", "template<class Command>"),
    }, output / "viberant_queue_offset.cpp")
    hints = Source(engine / "src/m_prefetch.h")
    span = hints.function("M_PrefetchSpan")
    render(templates / "prefetch_span.cpp.in", {
        "HINTS": hints.function("M_PrefetchIfLast") + span,
        "NO_TAIL": span.replace("M_PrefetchSpan(", "NoTail(").replace("M_PrefetchIfLast(line, last);", "(void)last;"),
        "EXTRA_LINE": span.replace("M_PrefetchSpan(", "ExtraLine(").replace("(bytes - 1) /", "bytes /"),
    }, output / "prefetch_span.cpp")
    render(templates / "front_bbox.cpp.in", {
        "BSP_PREFETCH": hardware.function("HWR_PrefetchChild"),
        "BSP_WALK": hardware.function("HWR_RenderBSPNode"),
    }, output / "front_bbox.cpp")
    for name in ("HWR_RenderPlane", "HWR_ProjectWall", "HWR_DrawFlatBleed",
                 "HWR_RenderPolyObjectPlane", "HWR_RenderWall"):
        assert hardware.function(name).count("HWR_AdjustLevelLight(") == 1
    assert hardware.text.count("HWR_AdjustLevelLight(") == 6
    render(templates / "level_darkness.cpp.in", {
        "SOFTWARE": Source(engine / "src/r_debug.cpp").function("R_AdjustLightLevel"),
        "ADJUST": hardware.function("HWR_AdjustLevelLight"),
    }, output / "level_darkness.cpp")
    assert hardware.function("HWR_ProcessSeg").count("HWR_MidtextureSkyCuts(") == 2
    process = hardware.function("HWR_ProcessSeg")
    assert process.count("HWR_MidtextureFog(") == 1
    assert "if (HWR_MidtextureFog(gl_curline->polyseg != NULL, tripwire,\n\t\t\t\tgl_linedef, gl_frontsector, wallVerts, &Surf, lightnum, colormap))" in process
    fog_call = process.index("if (HWR_MidtextureFog(")
    assert process.rindex("wallVerts[1].y = FIXED_TO_FLOAT(l);", 0, fog_call) < fog_call
    assert "; // Fog (including invisible fog) replaces the textured draw.\n\t\t\telse if (tripwire == false && gl_frontsector->numlights)" in process
    render(templates / "midtexture_fog.cpp.in", {
        "FOG": hardware.function("HWR_MidtextureFog"),
        "TRANS": Source(engine / "src/r_segs.cpp").function("R_GetLinedefTransTable"),
    }, output / "midtexture_fog.cpp")
    assert process.count("HWR_MidtextureBeforeSky(") == 1
    # Every single-bit flag of EPolyFlags, so a flag added later is checked against PF_BeforeSky too.
    poly_flags = re.findall(r"^\t(PF_\w+)\s*=\s*0x[0-9A-Fa-f]+,", Source(engine / "src/hardware/hw_defs.h").text, re.MULTILINE)
    assert len(poly_flags) >= 24 and "PF_BeforeSky" in poly_flags
    render(templates / "midtexture_sky.cpp.in", {
        "CUTS": hardware.function("HWR_MidtextureSkyCuts"),
        "BEFORE_SKY": hardware.function("HWR_MidtextureBeforeSky"),
        "CALLER": function_section(hardware, "HWR_ProcessSeg",
            "\t\t\tblendmode |= HWR_MidtextureBeforeSky(", "\n"),
        "FLAGS": ", ".join(poly_flags),
    }, output / "midtexture_sky.cpp")
    render(templates / "sky_claim.cpp.in", {
        "SKY_GATE": function_section(hardware, "HWR_Subsector",
            "\tif (HWR_VibeRant() && sub->validcount != validcount)\n\t{\n\t\tif (gl_frontsector->floorpic == skyflatnum",
            "\n#endif"),
    }, output / "sky_claim.cpp")
    render(templates / "horizon_cache.cpp.in", {
        "CACHE": hardware.section("static UINT8 *hwr_horizonflags;", "#endif\n\n#ifdef DOPLANES"),
        "PLANE_GATE": function_section(hardware, "HWR_RenderPlane", "\tif (subsector\n#ifdef HAVE_VIBERANT", "\n\t{\n\t\t// Horizon lines"),
        "SKY_GATE": function_section(hardware, "HWR_RenderSkyClaim", "\tif (HWR_SubsectorHasHorizon(subsector))", "\n\t{\n\t\tconst float renderdist"),
    }, output / "horizon_cache.cpp")
    decision = bsp.section("\tbacksector = R_FakeFlat(backsector, &tempsec, NULL, NULL, true);", "\nclippass:")
    render(templates / "horizon.cpp.in", {
        "FIXED_MUL": fixed_mul(engine),
        "SLOPE_HEIGHT": Source(engine / "src/p_slopes.c").function("P_GetSlopeZAt"),
        "HEIGHT": Source(engine / "src/p_slopes.c").function("P_GetZAt"),
        "TAGS": Source(engine / "src/taglist.c").section("boolean Tag_Compare (", "/// Search for an element"),
        "FAKE_FLAT": bsp.function("R_FakeFlat"),
        "DEBUG_LINE": bsp.function("R_IsDebugLine"),
        "EMPTY_LINE": bsp.function("R_IsEmptyLine"),
        "EXTEND": hardware.function("HWR_ShouldExtendHorizon"),
        "DRAW_CONDITION": hardware.section("\t\t\tif (HWR_ShouldExtendHorizon", "\n\t\t\t{"),
        "SOFTWARE_DECISION": decision.replace("return;", "return false;"),
        "FIXTURE": "\n".join(fixture_code),
    }, output / "horizon.cpp")

    slopes = Source(engine / "src/p_slopes.c")
    render(templates / "flat_bleed.cpp.in", {
        "FIXED_MUL": fixed_mul(engine),
        "SLOPE_HEIGHT": slopes.function("P_GetSlopeZAt"),
        "SECTOR_FLOOR": slopes.function("P_GetSectorFloorZAt"),
        "SECTOR_CEILING": slopes.function("P_GetSectorCeilingZAt"),
        "FLAT_BLEEDS": hardware.function("HWR_FlatBleeds"),
        "FLAT_UV": hardware.function("HWR_FlatBleedUV"),
        "FLAT_DRAW": hardware.function("HWR_AdjustLevelLight") + hardware.function("HWR_DrawFlatBleed"),
        "FLAT_DIMENSIONS": Source(engine / "src/r_textures.cpp").function("R_FlatDimensionsFromLumpSize"),
    }, output / "flat_bleed.cpp")

    render(templates / "slope_light.cpp.in", {
        "USE_SHADER": hardware.function("HWR_UseShader"),
        "STEPS": hardware.function("HWR_SoftwareLightSteps"),
        # Software's range rule for an offset, with the sector's lighting model stubbed
        "REAL_RULE": Source(engine / "src/p_setup.cpp").function("P_ApplyLightOffset"),
        "CALC": hardware.function("HWR_CalcSlopeLight"),
        # The statement itself, so that the test breaks if the expression in it changes
        "PLANE_CALL": hardware.section("lightlevel = HWR_CalcSlopeLight(", "\n"),
    }, output / "slope_light.cpp")

    render(templates / "wall_light_steps.cpp.in", {
        "USE_SHADER": hardware.function("HWR_UseShader"),
        "STEPS": hardware.function("HWR_SoftwareLightSteps"),
        "REAL_RULE": Source(engine / "src/p_setup.cpp").function("P_ApplyLightOffset"),
        "CALC": hardware.function("HWR_StepWallLight") + hardware.function("HWR_CalcWallLight"),
        "SKIPS_OFFSET": hardware.function("HWR_SoftwareSkipsWallOffset"),
        "SLICE_LIGHT": hardware.function("HWR_SliceWallLight"),
        "FOG_LIGHT": hardware.function("HWR_FogColormapWallLight"),
    }, output / "wall_light_steps.cpp")

    render(templates / "void_wall.cpp.in", {
        "FIXED_MUL": fixed_mul(engine),
        "SLOPE_HEIGHT": slopes.function("P_GetSlopeZAt"),
        "SECTOR_FLOOR": slopes.function("P_GetSectorFloorZAt"),
        "SECTOR_CEILING": slopes.function("P_GetSectorCeilingZAt"),
        "ROLL_ZOOM": hardware.function("HWR_SoftwareRollZoom"),
        "CLIP_AIM": Source(engine / "src/g_game.c").function("G_SoftwareClipAimingPitch"),
        "WALL_FILLS": hardware.function("HWR_WallFillsView"),
        "ADD_LINE_RULE": function_section(hardware, "HWR_AddLine",
            "\t\telse if (HWR_VibeRant() && portaloccludes && (voidwalls", "\n#endif\n\t\t// Reject empty lines"),
    }, output / "void_wall.cpp")

    render(templates / "batch_sort.cpp.in", {
        "BATCHING": batch_code,
    }, output / "batch_sort.cpp")

    # The same draws through the code from before the batch stage moved to the driver thread, kept as a fixture
    baseline_code = Source(templates.parent / "fixtures/batch-pass-baseline.c").section(
        "// The texture for the next polygon", "\n// END")
    for lhs, typ in [("finalVertexArray", "FOutVector"), ("finalVertexIndexArray", "UINT32"),
                     ("polygonArray", "PolygonArrayEntry"), ("polygonIndexArray", "UINT32"),
                     ("unsortedVertexArray", "FOutVector"), ("polygonSortKeys", "PolygonSortKey"),
                     ("new_index_array", "unsigned int"), ("polygonGroupSlots", "UINT32"),
                     ("polygonSortGroups", "PolygonSortGroup"), ("polygonGroupOrder", "UINT32"),
                     ("polygonGroupForIndex", "UINT32")]:
        baseline_code = baseline_code.replace(lhs + " = malloc(", lhs + " = (" + typ + " *)malloc(")
    baseline_code = baseline_code.replace("new_array = malloc(polygon", "new_array = (PolygonArrayEntry *)malloc(polygon")
    baseline_code = baseline_code.replace("new_array = malloc(", "new_array = (FOutVector *)malloc(")
    render(templates / "batch_pass.cpp.in", {
        "BATCHING": batch_code,
        "BASELINE": baseline_code,
    }, output / "batch_pass.cpp")
    # The pairs that HWR_BatchRolesConflict walks, each control breaking one piece of them. batch_pass must fail on every
    # one, since each leaves a flag or a hand-off decision different from the baseline's walk of the whole polygon array.
    # pairs_never_reset caps writes at batchRolePairsAllocSize so the control triggers a logic mismatch instead of UB.
    role_record = (
        "\t\t\tbatchRolePairs[batchRolePairsSize].texture = lastTexture;\n"
        "\t\t\tbatchRolePairs[batchRolePairsSize].brightmap = lastBrightmap;\n"
        "\t\t\tbatchRolePairsSize++;\n"
    )
    role_grow = (
        "\t\tfree(batchRolePairs);\n"
        "\t\tbatchRolePairs = (BatchRolePair *)malloc(polygonArrayAllocSize * sizeof(BatchRolePair));\n"
    )
    role_mutations = {
        "pairs_never_reset": [
            ("\tbatchRolePairsSize = 0;\n", ""),
            (role_grow, "\t\tbatchRolePairs = (BatchRolePair *)realloc(batchRolePairs, polygonArrayAllocSize * sizeof(BatchRolePair));\n"),
            (role_record, "\t\t\tif (batchRolePairsSize < batchRolePairsAllocSize)\n\t\t\t{\n" + role_record + "\t\t\t}\n"),
        ],
        "last_pair_dropped": [("\treturn needsUpload;\n}", "\tif (batchRolePairsSize)\n\t\tbatchRolePairsSize--;\n\treturn needsUpload;\n}")],
        "texture_role_unchecked": [("if ((pair->texture && (pair->texture->flags & TF_BRIGHTMAP))\n", "if ((false)\n")],
        "brightmap_role_unchecked": [("\t\t\t|| (pair->brightmap && !(pair->brightmap->flags & TF_BRIGHTMAP)))", "\t\t\t|| false)")],
        "texture_role_not_cleared": [("\t\t\tpair->texture->flags &= ~TF_BRIGHTMAP;\n", "\t\t\t(void)pair;\n")],
        "brightmap_role_not_set": [("\t\t\tpair->brightmap->flags |= TF_BRIGHTMAP;\n", "\t\t\t(void)pair;\n")],
    }
    for name, repls in role_mutations.items():
        mutated = batch_code
        for old, new_text in repls:
            if mutated.count(old) != 1:
                raise ValueError(f"Could not inject the batch role pair {name} negative control")
            mutated = mutated.replace(old, new_text)
        render(templates / "batch_pass.cpp.in", {
            "BATCHING": mutated,
            "BASELINE": baseline_code,
        }, output / f"batch_pass_{name}.cpp")

    postimg_mobj = Source(engine / "src/p_mobj.c")
    render(templates / "postimg_selection.cpp.in", {
        "CAMERA_HEAT": postimg_mobj.function("P_CameraCheckHeat"),
        "CAMERA_WATER": postimg_mobj.function("P_CameraCheckWater"),
        "CHASE": postimg_mobj.function("P_CalcChasePostImg"),
        "FIRST_PERSON": Source(engine / "src/p_user.c").function("P_CalcPostImg"),
    }, output / "postimg_selection.cpp")

    postimg = Source(engine / "src/hardware/r_viberant/shaders.hlsl").function("PostImageUV")
    postimg = re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", postimg)
    reference = Source(Path(__file__).parent / "fixtures/rhi_glsl_fragment_postimg.glsl").section(
        "\tvec2 texcoord0 = v_texcoord0;", "\n#ifdef ENABLE_S_SAMPLER1")
    reference = reference.replace("vec2(", "make2(").replace("vec2 ", "float2 ")
    reference = re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", reference)
    render(templates / "postimg.cpp.in", {"SHADER": postimg, "REFERENCE": reference}, output / "postimg.cpp")

    fps = Source(engine / "src/r_fps.cpp")
    render(templates / "view_interp.cpp.in", {
        "FIXED_MUL": fixed_mul(engine),
        "STATE": fps.section("static viewvars_t pview_old[", "static std::vector<levelinterpolator_t>"),
        "LERP_FIXED": fps.function("R_LerpFixed"),
        "LERP_ANGLE": fps.function("R_LerpAngle"),
        "INTERPOLATE": fps.function("R_InterpolateView"),
        "UPDATE": fps.function("R_UpdateViewInterpolation"),
        "RESET": fps.function("R_ResetViewInterpolation"),
        "CONTEXT": fps.function("R_SetViewContext"),
    }, output / "view_interp.cpp")

    # R_InterpolateMobjState and R_InterpolatePrecipMobjState reuse the subsector of an object that did not move
    # horizontally this tic. Each negative control changes one piece of that condition, and the same test must fail on it.
    interp_mobj = (fps.function("R_InterpolateMobjStateImpl") + fps.function("R_InterpolateMobjState")
                   + fps.function("R_InterpolateMobjStateNoSubsector"))
    interp_precip = (fps.function("R_InterpolatePrecipMobjStateImpl") + fps.function("R_InterpolatePrecipMobjState")
                     + fps.function("R_InterpolatePrecipMobjStateNoSubsector"))
    # Reject a hardware caller that asks for or consumes the discarded subsector.
    def hardware_interp_safe(text):
        code = blank_syntax(text)
        if re.search(r"\bR_Interpolate(?:PrecipMobj|Mobj)State\s*\(", code):
            return False
        names = set(re.findall(r"\binterpmobjstate_t\s*\**\s*(\w+)", code))
        return not any(re.search(rf"\b{re.escape(name)}\s*(?:\.|->)\s*subsector\b", code) for name in names)

    hardware_md2 = Source(engine / "src/hardware/hw_md2.c")
    for hw_text in (hardware.text, hardware_md2.text):
        if not hardware_interp_safe(hw_text):
            raise ValueError("hardware interpolation consumes or requests a subsector")
    for regression in ("R_InterpolateMobjState(m, f, &s);", "R_InterpolatePrecipMobjState(m, f, &s);",
                       "interpmobjstate_t s; use(s.subsector);", "interpmobjstate_t *s; use(s->subsector);"):
        if hardware_interp_safe(hardware.text + "\n" + regression) or hardware_interp_safe(hardware_md2.text + "\n" + regression):
            raise ValueError("hardware interpolation static check missed its negative control")
    interp_still = "(mobj->old_x == mobj->x && mobj->old_y == mobj->y && mobj->subsector)"
    interp_mutations = {
        "ignores_old_x": (interp_mobj, "mobj->old_x == mobj->x && mobj->old_y", "mobj->old_y"),
        "ignores_old_y": (interp_mobj, "mobj->old_y == mobj->y && mobj->subsector", "mobj->subsector"),
        "either_coordinate": (interp_mobj, interp_still, "((mobj->old_x == mobj->x || mobj->old_y == mobj->y) && mobj->subsector)"),
        "ignores_null_subsector": (interp_mobj, "mobj->old_y == mobj->y && mobj->subsector)", "mobj->old_y == mobj->y)"),
        "always_linked": (interp_mobj, interp_still, "(true)"),
        "wrong_subsector": (interp_mobj, "\n\t\t? mobj->subsector :", "\n\t\t? R_PointInSubsector(0, 0) :"),
        "lookup_at_frac_zero": (interp_mobj, "mobj->old_x == mobj->x && mobj->old_y == mobj->y && mobj->subsector",
                                 "mobj->old_x == mobj->x && mobj->old_y == mobj->y && mobj->subsector && frac != 0"),
        "precip_ignores_old_y": (interp_precip, "mobj->old_y == mobj->y && mobj->subsector", "mobj->subsector"),
        "precip_ignores_null_subsector": (interp_precip, "mobj->old_y == mobj->y && mobj->subsector)", "mobj->old_y == mobj->y)"),
        "precip_always_linked": (interp_precip, interp_still, "(true)"),
    }
    interp_mutations.update({
        "hardware_requests_subsector": (interp_mobj, "R_InterpolateMobjStateImpl<false>", "R_InterpolateMobjStateImpl<true>"),
        "hardware_precip_requests_subsector": (interp_precip, "R_InterpolatePrecipMobjStateImpl<false>", "R_InterpolatePrecipMobjStateImpl<true>"),
        "hardware_wrong_x": (interp_mobj, "R_InterpolateMobjStateImpl<false>(mobj, frac, out);",
                             "R_InterpolateMobjStateImpl<false>(mobj, frac, out); ++out->x;"),
        "hardware_precip_wrong_x": (interp_precip, "R_InterpolatePrecipMobjStateImpl<false>(mobj, frac, out);",
                                    "R_InterpolatePrecipMobjStateImpl<false>(mobj, frac, out); ++out->x;"),
        "hardware_skips_writes": (interp_mobj, "R_InterpolateMobjStateImpl<false>(mobj, frac, out);",
                                  "(void)mobj; (void)frac; out->subsector = NULL;"),
        "hardware_precip_skips_writes": (interp_precip, "R_InterpolatePrecipMobjStateImpl<false>(mobj, frac, out);",
                                         "(void)mobj; (void)frac; out->subsector = NULL;"),
    })
    for name, (text, old, new) in interp_mutations.items():
        if text.count(old) != 1:
            raise ValueError(f"Could not inject the interpolated subsector {name} negative control")
    interp_parts = {
        "FIXED_MUL": fixed_mul(engine),
        "LERP_FIXED": fps.function("R_LerpFixed"),
        "LERP_ANGLE": fps.function("R_LerpAngle"),
        "BASELINE": (templates.parent / "fixtures/interp-mobj-baseline.cpp").read_text(encoding="utf-8"),
    }
    render(templates / "interp_static.cpp.in", {**interp_parts, "MOBJ": interp_mobj, "PRECIP": interp_precip},
           output / "interp_static.cpp")
    for name, (text, old, new) in interp_mutations.items():
        render(templates / "interp_static.cpp.in", {
            **interp_parts,
            "MOBJ": interp_mobj.replace(old, new) if text is interp_mobj else interp_mobj,
            "PRECIP": interp_precip.replace(old, new) if text is interp_precip else interp_precip,
        }, output / f"interp_static_{name}.cpp")

    render(templates / "point_subsector.cpp.in", {
        "POINT_ON_SIDE": renderer.function("R_PointOnSideOf") + renderer.function("R_PointOnSide"),
        "BUILD": Source(engine / "src/p_setup.cpp").function("P_BuildNodeWalk"),
        "CACHE": renderer.section("// [ZE]: The subsectors of points looked up recently",
            "//\n// R_PointInSubsectorOrNull"),
    }, output / "point_subsector.cpp")

    setup = Source(engine / "src/p_setup.cpp")
    build = setup.function("P_BuildNodeWalk")
    copy_children = "nodewalk[i].children[0] = nodes[i].children[0];"
    copy_dx = "nodewalk[i].dx = nodes[i].dx;"
    if build.count(copy_children) != 1 or build.count(copy_dx) != 1:
        raise ValueError("Could not inject the node walk negative controls")
    render(templates / "node_walk.cpp.in", {
        "FIXED_MUL": fixed_mul(engine),
        "POINT_ON_SIDE": renderer.function("R_PointOnSideOf"),
        "WALK": renderer.section("// [ZE]: The subsectors of points looked up recently",
            "//\n// R_PointInSubsectorOrNull"),
        "BUILD": build,
        "BUILD_SWAPPED_CHILDREN": build.replace("P_BuildNodeWalk", "P_BuildNodeWalkSwappedChildren")
            .replace(copy_children, "nodewalk[i].children[0] = nodes[i].children[1];"),
        "BUILD_DY_AS_DX": build.replace("P_BuildNodeWalk", "P_BuildNodeWalkDyAsDx")
            .replace(copy_dx, "nodewalk[i].dx = nodes[i].dy;"),
        "REFERENCE": (templates.parent / "fixtures/node-walk-baseline.inc").read_text(encoding="utf-8"),
    }, output / "node_walk.cpp")

    sight = Source(engine / "src/p_sight.c")
    sight_build = setup.function("P_BuildSightLines")
    sight_cross = sight.function("P_CrossSubsector")
    sight_line = sight.function("P_CrossSubsectorLine")
    # The lists must be NULL for any level that didn't build them. Each negative control removes, or comments out, one of the
    # four clearing statements (two in P_FreeLevelState, two at the start of P_BuildSightLines), and the check must refuse it.
    free_level_state = setup.function("P_FreeLevelState")
    check_sight_lifetime(free_level_state, sight_build)
    for site, text in (("P_FreeLevelState", free_level_state), ("P_BuildSightLines", sight_build)):
        for name in ("sightfirst", "sightlines"):
            statement = f"{name} = NULL;"
            if text.count(statement) != 1:
                raise ValueError(f"Could not inject the sight line lifetime negative controls: {site} {statement}")
            for how, replacement in (("removed", ""), ("commented out", f"// {statement}")):
                mutated = text.replace(statement, replacement)
                try:
                    check_sight_lifetime(*((mutated, sight_build) if text is free_level_state else (free_level_state, mutated)))
                except ValueError:
                    continue
                raise ValueError(f"The sight line lifetime check let through {site} with {statement} {how}")
    count_text = "const INT32 count = subsectors[i].numlines;"
    glseg_test = "if (seg->glseg)"
    entry_seg = "const size_t k = static_cast<size_t>(subsectors[i].firstline) + j;"
    first_pass_seg = "const seg_t *seg = &segs[subsectors[i].firstline + j];"
    store_seg = "entries[n].seg = static_cast<UINT32>(k);"
    second_pass = "first[i] = static_cast<UINT32>(n);\n\n\t\tfor (INT32 j = 0; j < count; j++)"
    check_and_stamp = (
        "\t// [ZE]: Already checked the other side?\n"
        "\tif (linechecks[line - lines].validcount == validcount)\n\t\treturn true;\n\n"
        "\t// [ZE]: Record the subsector line visit in the shared table so later sight checks can skip duplicates.\n"
        "\tlinechecks[line - lines].validcount = validcount;\n")
    for text, part, times in ((sight_build, count_text, 2), (sight_build, glseg_test, 2), (sight_build, entry_seg, 1), (sight_build, first_pass_seg, 1),
                              (sight_build, store_seg, 1), (sight_build, second_pass, 1), (sight_line, check_and_stamp, 1)):
        if text.count(part) != times:
            raise ValueError("Could not inject the sight line negative controls: " + part)
    def sight_build_control(name, old, new):
        return sight_build.replace("P_BuildSightLines", name).replace(old, new)
    swapped_line = sight_line.replace("P_CrossSubsectorLine", "SwappedLine").replace(
        check_and_stamp, "\tlinechecks[line - lines].validcount = validcount;\n"
        "\tif (linechecks[line - lines].validcount == validcount)\n\t\treturn true;\n")
    # The walk's call into the line function is the one place its name occurs besides its definition.
    swapped_cross = sight_cross.replace("P_CrossSubsectorLine", "SwappedLine").replace(
        "P_CrossSubsector", "SwappedCrossSubsector")
    render(templates / "sight_lines.cpp.in", {
        "TYPES": sight.section("typedef struct\n{\n\tfixed_t sightzstart", "\nstatic INT32 sightcounts[2];"),
        "DIVLINE": sight.function("P_DivlineSide") + sight.function("P_DivlineCrossed"),
        "POLY": sight.function("P_CrossSubsecPolyObj"),
        "LINE": sight_line,
        "CROSS": sight_cross,
        "BUILD": sight_build,
        "REFERENCE": (templates.parent / "fixtures/sight-lines-baseline.c").read_text(encoding="utf-8"),
        "BUILD_WITH_GLSEGS": sight_build_control("BuildWithGlsegs", glseg_test, "if (false)"),
        "BUILD_REVERSED": sight_build_control("BuildReversed", entry_seg,
            "const size_t k = static_cast<size_t>(subsectors[i].firstline) + (count - 1 - j);"),
        "BUILD_DROPS_LAST": sight_build_control("BuildDropsLast", second_pass,
            "first[i] = static_cast<UINT32>(n);\n\n\t\tfor (INT32 j = 0; j < count - 1; j++)"),
        "BUILD_WRONG_SEG": sight_build_control("BuildWrongSeg", store_seg, "entries[n].seg = static_cast<UINT32>(k + 1);"),
        "BUILD_SHORT": sight_build_control("BuildShort", count_text, "const INT32 count = subsectors[i].numlines - 1;"),
        # A builder that keeps firstline + j in 16 bits, in both of its passes (so what it counts is what it stores).
        "BUILD_TRUNCATED": sight_build_control("BuildTruncated", entry_seg,
            "const size_t k = static_cast<UINT16>(subsectors[i].firstline + j);").replace(
            first_pass_seg, "const seg_t *seg = &segs[static_cast<UINT16>(subsectors[i].firstline + j)];"),
        "LINE_SWAPPED": swapped_line,
        "CROSS_SWAPPED": swapped_cross,
    }, output / "sight_lines.cpp")

    # The sight check's walk over nodewalk[] against upstream's walk over nodes[]. Each negative control is the production text
    # with one mistake, which the same comparison must notice.
    cross = sight.function("P_CrossBSPNode")
    side = sight.function("P_SightPointOnSide")
    nodewalk_build = setup.function("P_BuildNodeWalk")
    def cross_control(name, *changes):
        text = cross.replace("P_CrossBSPNode", name)
        for old, new in changes:
            if cross.count(old) != 1:
                raise ValueError(f"Could not inject the sight node walk negative control {name}: {old!r}")
            text = text.replace(old, new)
        return text
    push = "stack[sp++] = bsp->children[side ^ 1];"
    descend = "bspnum = bsp->children[side];  // cross the starting side"
    pop = "bspnum = stack[--sp];"
    leaf = "if (!P_CrossSubsector((bspnum == -1 ? 0 : bspnum & ~NF_SUBSECTOR), los, funcs))\n\t\t\t\treturn false;"
    full = "else if (sp < stacksize)"
    fallback_fails = "\n\t\t\t\t\t\treturn false;  // cross the starting side"
    drained = "if (sp == 0)"
    if side.count("x <= node->x ? node->dy > 0") != 1:
        raise ValueError("Could not inject the sight node walk partition test negative control")
    strict_side = side.replace("P_SightPointOnSide", "SightPointOnSideStrict").replace(
        "x <= node->x ? node->dy > 0", "x < node->x ? node->dy > 0")
    swapped_build = nodewalk_build.replace("P_BuildNodeWalk", "P_BuildNodeWalkSwappedChildren")
    copy_children = "nodewalk[i].children[0] = nodes[i].children[0];"
    if swapped_build.count(copy_children) != 1:
        raise ValueError("Could not inject the sight node walk children negative control")
    render(templates / "sight_nodewalk.cpp.in", {
        "TYPES": sight.section("typedef struct\n{\n\tfixed_t sightzstart", "\nstatic INT32 sightcounts[2];"),
        "FIXED_MUL": fixed_mul(engine),
        "POINT_ON_SIDE": renderer.function("R_PointOnSideOf") + renderer.function("R_PointOnSide"),
        "SIGHT_POINT_ON_SIDE": side,
        "CROSS": cross,
        "BUILD": nodewalk_build,
        "BUILD_SWAPPED_CHILDREN": swapped_build.replace(copy_children, "nodewalk[i].children[0] = nodes[i].children[1];"),
        "REFERENCE": (templates.parent / "fixtures/sight-nodewalk-baseline.c").read_text(encoding="utf-8"),
        "CROSS_ENDING_FIRST": cross_control("CrossEndingFirst",
            (push, "stack[sp++] = bsp->children[side];"),
            (descend, "bspnum = bsp->children[side ^ 1];")),
        "CROSS_FIFO": cross_control("CrossFifo",
            (pop, "bspnum = stack[0]; memmove(stack, stack + 1, --sp * sizeof(*stack));")),
        "CROSS_NO_MINUS_ONE": cross_control("CrossNoMinusOne",
            (leaf, "if (!P_CrossSubsector((bspnum & ~NF_SUBSECTOR), los, funcs))\n\t\t\t\treturn false;")),
        "CROSS_NO_EARLY_RETURN": cross_control("CrossNoEarlyReturn",
            (leaf, "P_CrossSubsector((bspnum == -1 ? 0 : bspnum & ~NF_SUBSECTOR), los, funcs);")),
        "SIGHT_POINT_ON_SIDE_STRICT": strict_side,
        "CROSS_STRICT_SIDE": cross.replace("P_CrossBSPNode", "CrossStrictSide").replace(
            "P_SightPointOnSide", "SightPointOnSideStrict"),
        "CROSS_NO_FALLBACK": cross_control("CrossNoFallback",
            (push, "if (sp < stacksize) stack[sp++] = bsp->children[side ^ 1];"), (full, "else if (true)")),
        "CROSS_FALLBACK_IGNORES_FALSE": cross_control("CrossFallbackIgnoresFalse", (fallback_fails, "\n\t\t\t\t\t\t(void)0;")),
        "CROSS_DROPS_LAST": cross_control("CrossDropsLast", (drained, "if (sp <= 1)")),
    }, output / "sight_nodewalk.cpp")

    shader = Source(engine / "src/hardware/r_viberant/shaders.hlsl").function("PSWipeFull")
    shader = shader.replace(" : SV_Target", "")
    for size in (2, 3, 4):
        shader = shader.replace(f"float{size}(", f"make{size}(")
    # Clang vector/scalar arithmetic requires a matching float scalar type.
    shader = re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", shader)
    render(templates / "wipe.cpp.in", {"WIPE_SHADER": shader}, output / "wipe.cpp")

    bsp = Source(engine / "src/r_bsp.cpp")
    render(templates / "ripples.cpp.in", {
        "RIPPLE_PLANE": bsp.function("R_IsRipplePlane"),
        "USE_SHADER": hardware.function("HWR_UseShader"),
        "POLYOBJECT_PLANE": hardware.function("HWR_AdjustLevelLight") + hardware.function("HWR_RenderPolyObjectPlane"),
        "RIPPLE_BLEND": hardware.function("HWR_RippleBlend"),
    }, output / "ripples.cpp")
    hardware = Source(engine / "src/hardware/hw_main.c")
    render(templates / "transparency.cpp.in", {
        "FIXED_MUL": fixed_mul(engine),
        "SLOPE_Z": Source(engine / "src/p_slopes.c").function("P_GetSlopeZAt"),
        "PAPER_SPRITE": Source(engine / "src/r_things.cpp").function("R_ThingIsPaperSprite"),
        "FLOOR_SPRITE": Source(engine / "src/r_things.cpp").function("R_ThingIsFloorSprite"),
        "MOBJ_FLIP": Source(engine / "src/p_mobj.c").function("P_MobjFlip"),
        "TRANSFORM": hardware.function("transform"),
        "BILLBOARD": hardware.function("HWR_RotateSpritePolyToAim"),
        "SHADOW_SHEAR": hardware.function("HWR_ShadowDrawShear"),
        "SPRITE_VERTICES": hardware.function("HWR_SpriteVertices"),
        "SORT_MACROS": hardware.section("// [ZE]: Upstream sorted with the C library's qsort", SORT_MACROS_END),
        "DRAW_NODES": hardware.section("// A drawnode is something", "//\n// HWR_CreateDrawNodes\n"),
        "ADD_WALL": hardware.function("HWR_AddTransparentWall"),
        "CREATE_NODES": hardware.function("HWR_CreateDrawNodes"),
        "BEGIN_SPRITES": hardware.function("HWR_BeginSpriteDraw"),
        "END_SPRITES": hardware.function("HWR_EndSpriteDraw"),
        "SPRITE_SHADOW": hardware.function("HWR_DrawSpriteShadow"),
        "PREFETCH_THING": hardware.section("#define HWR_PREFETCH_SEGS 16", "// A BSP node's child"),
        "DRAW_SPRITE": hardware.function("HWR_DrawVisSprite"),
        "PREFETCH_SPRITE": hardware.function("HWR_PrefetchVisSpriteAt"),
        "DRAW_SPRITES": hardware.function("HWR_DrawSprites"),
    }, output / "transparency.cpp")

    # The generic sort, and copies of it with one mistake each that the test must notice
    sort_macros = hardware.section("// [ZE]: Upstream sorted with the C library's qsort", SORT_MACROS_END)
    define = sort_macros[sort_macros.index("#define HWR_DEFINE_SORT"):]
    mistakes = {
        "UNSTABLE": ("if (before(from[j], from[i]))", "if (!before(from[i], from[j]))"),
        "NO_INSERTION": ("while (j > start && before(item, items[j - 1]))", "while (0 && before(item, items[j - 1]))"),
        "NO_COPYBACK": ("\tif (from != items) \\\n\t\tmemcpy(items, from, count * sizeof(*items)); \\\n", ""),
        "EARLY_MERGE": ("for (width = HWR_SORT_RUN;", "for (width = 2 * HWR_SORT_RUN;"),
    }
    bad_sorts = []
    for name, (good, bad) in mistakes.items():
        if define.count(good) != 1:
            raise ValueError(f"Could not inject the generic sort negative control {name}")
        bad_sorts.append(define.replace("HWR_DEFINE_SORT", f"BAD_{name}_DEFINE_SORT").replace(good, bad))
    render(templates / "inline_sorts.cpp.in", {
        "SORT_MACROS": sort_macros,
        "BAD_MACROS": "\n".join(bad_sorts),
    }, output / "inline_sorts.cpp")

    # The sort's comparator and key fill, each with one mistake the test must notice
    sprite_compare = hardware.function("CompareVisSpriteKeys")
    sprite_fill = hardware.function("HWR_FillSpriteSortKey")
    wrong_mixed = "\t\t\ttransparency1 = key1->mixedtransparency;"
    wrong_precip = "HWR_SpriteSortTransparency((spr->precip ? 0 : spr->mobj->renderflags), spr->mobj->frame)"
    if sprite_compare.count(wrong_mixed) != 1 or sprite_fill.count(wrong_precip) != 1:
        raise ValueError("Could not inject the sprite sort negative controls")
    render(templates / "sprite_sort.cpp.in", {
        "BASELINE": Source(templates.parent / "fixtures/sprite-sort-baseline.c").section(
            "// Frozen sprite sort", "\n// END"),
        "SORT_MACROS": hardware.section("// [ZE]: Upstream sorted with the C library's qsort", SORT_MACROS_END),
        "KEY": hardware.section("// [ZE]: Upstream sorted gl_vsprorder directly", "// [ZE]: The comparator's transparency expression"),
        "TRANSPARENCY": hardware.function("HWR_SpriteSortTransparency"),
        "FILL": sprite_fill,
        "COMPARE": sprite_compare,
        "SORT": hardware.section("// [ZE]: The sort of the pointers to the keys", "// [ZE]: Fills the keys, sorts pointers")
            + hardware.function("HWR_SortVisSprites"),
        "BAD_COMPARE": sprite_compare.replace("CompareVisSpriteKeys(", "BadCompareVisSpriteKeys(")
            .replace(wrong_mixed, "\t\t\ttransparency1 = key1->transparency;"),
        "BAD_FILL": sprite_fill.replace("HWR_FillSpriteSortKey(", "BadFillSpriteSortKey(")
            .replace(wrong_precip, "HWR_SpriteSortTransparency(spr->mobj->renderflags, spr->mobj->frame)"),
    }, output / "sprite_sort.cpp")

    # The sprite dispatch against upstream's, and the draw loop's hint, each with copies carrying one mistake the test must notice
    draw = hardware.function("HWR_DrawVisSprite")
    fast_path = "\t\tif (!cv_glmodels.value)\n\t\t{\n\t\t\tHWR_DrawSprite(spr);\n\t\t\treturn;\n\t\t}"
    prefetch = hardware.function("HWR_PrefetchVisSpriteAt")
    bounds_check = "\tif (index >= gl_visspritecount)\n\t\treturn;\n"
    bbox_check = "\tif (!spr->bbox)\n\t\tM_PrefetchSpan(spr->gpatch"
    if draw.count(fast_path) != 1 or prefetch.count(bounds_check) != 1 or prefetch.count(bbox_check) != 1:
        raise ValueError("Could not inject the sprite dispatch negative controls")
    render(templates / "sprite_draw_dispatch.cpp.in", {
        "PREFETCH_THING": hardware.section("#define HWR_PREFETCH_SEGS 16", "// A BSP node's child"),
        "BASELINE": Source(templates.parent / "fixtures/sprite-draw-baseline.c").section(
            "// Frozen sprite dispatch", "\n// END"),
        "DRAW": draw,
        "BAD_DRAW": draw.replace("HWR_DrawVisSprite(", "BadDrawVisSprite(")
            .replace(fast_path, "\t\tif (!cv_glmodels.value)\n\t\t\treturn;"),
        "UNGUARDED_DRAW": draw.replace("HWR_DrawVisSprite(", "UnguardedDrawVisSprite(")
            .replace(fast_path, "\t\tif (0)\n\t\t{\n\t\t\tHWR_DrawSprite(spr);\n\t\t\treturn;\n\t\t}"),
        "PREFETCH": prefetch,
        "BAD_PREFETCH_BOUNDS": prefetch.replace("HWR_PrefetchVisSpriteAt(", "HWR_BadPrefetchBounds(")
            .replace(bounds_check, ""),
        "BAD_PREFETCH_BBOX": prefetch.replace("HWR_PrefetchVisSpriteAt(", "HWR_BadPrefetchBbox(")
            .replace(bbox_check, "\tM_PrefetchSpan(spr->gpatch"),
    }, output / "sprite_draw_dispatch.cpp")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    generate(args.engine.resolve(), args.output.resolve())
