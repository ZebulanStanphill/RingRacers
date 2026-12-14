// DR. ROBOTNIK'S RING RACERS
// Licensed under the GNU General Public License, version 2. See LICENSE.
//
// [ZE]: Per-namespace indexes for lib_getenum. Only store slot numbers,
// never pointers to Lua strings, allocated names, or values of globals.
// Each source slot can occur once in its chain. Zero ends the chain.
typedef enum
{
	ENUM_EXACT,
	ENUM_FOLDED,
	ENUM_SOUND,
	ENUM_SPRITE,
	ENUM_PLAYERSPRITE
} enum_match_t;

typedef struct
{
	UINT16 *heads, *next;
	INT32 capacity, indexed;
	const char *(*name)(INT32);
	enum_match_t match;
	boolean sparse;
} enum_index_t;

#define ENUM_INDEX(id, count, match, sparse, expression) \
	static const char *id##Name(INT32 i) { return (expression); } \
	static UINT16 id##Heads[(count) <= UINT16_MAX ? (count) : -1], id##Next[count]; \
	static enum_index_t id = {id##Heads, id##Next, count, 0, id##Name, match, sparse}

ENUM_INDEX(mobjFlags, 32, ENUM_EXACT, false, MOBJFLAG_LIST[i]);
ENUM_INDEX(mobjFlags2, 32, ENUM_EXACT, false, MOBJFLAG2_LIST[i]);
ENUM_INDEX(mobjEFlags, 32, ENUM_EXACT, false, MOBJEFLAG_LIST[i]);
ENUM_INDEX(mapThingFlags, 4, ENUM_EXACT, true, MAPTHINGFLAG_LIST[i]);
ENUM_INDEX(playerFlags, 32, ENUM_EXACT, false, PLAYERFLAG_LIST[i]);
ENUM_INDEX(playerFlags2, 32, ENUM_EXACT, false, PLAYERFLAG2_LIST[i]);
ENUM_INDEX(gameRules, 32, ENUM_EXACT, false, GAMETYPERULE_LIST[i]);
ENUM_INDEX(lineFlags, 32, ENUM_EXACT, false, ML_LIST[i]);
ENUM_INDEX(sectorFlags, 32, ENUM_EXACT, false, MSF_LIST[i]);
ENUM_INDEX(specialFlags, 32, ENUM_EXACT, false, SSF_LIST[i]);
ENUM_INDEX(damageTypes, SD_STUMBLE + 1, ENUM_EXACT, false, SD_LIST[i]);
ENUM_INDEX(triggerTypes, TO_MOBJ + 1, ENUM_EXACT, false, TO_LIST[i]);
ENUM_INDEX(gameTypes, MAXGAMETYPES, ENUM_EXACT, false, gametypes[i] ? gametypes[i]->constant : NULL);
ENUM_INDEX(levelTypes, NUMTOLNAMES, ENUM_EXACT, false, TYPEOFLEVEL[i].name);
ENUM_INDEX(weatherNames, MAXPRECIP, ENUM_EXACT, false, precipprops[i].name);
ENUM_INDEX(stateNames, S_FIRSTFREESLOT, ENUM_EXACT, false, STATE_LIST[i] + 2);
ENUM_INDEX(mobjNames, MT_FIRSTFREESLOT, ENUM_EXACT, false, MOBJTYPE_LIST[i] + 3);
ENUM_INDEX(colorNames, SKINCOLOR_FIRSTFREESLOT, ENUM_EXACT, false, COLOR_ENUMS[i]);
ENUM_INDEX(freeStates, NUMSTATEFREESLOTS, ENUM_EXACT, false, FREE_STATES[i]);
ENUM_INDEX(freeMobjs, NUMMOBJFREESLOTS, ENUM_EXACT, false, FREE_MOBJS[i]);
ENUM_INDEX(freeColors, NUMCOLORFREESLOTS, ENUM_EXACT, false, FREE_SKINCOLORS[i]);
ENUM_INDEX(spriteNames, NUMSPRITES, ENUM_SPRITE, true, sprnames[i][4] ? NULL : sprnames[i]);
ENUM_INDEX(playerSprites, NUMPLAYERSPRITES, ENUM_PLAYERSPRITE, false, i < (INT32)free_spr2 ? spr2names[i] : NULL);
ENUM_INDEX(soundNames, NUMSFX, ENUM_SOUND, true, S_sfx[i].name);
ENUM_INDEX(hudNames, khud_trickcool + 1, ENUM_FOLDED, false, KARTHUD_LIST[i]);
ENUM_INDEX(actionNames, NUMACTIONS + 1, ENUM_FOLDED, false, actionpointers[i].name);

#undef ENUM_INDEX

static void ResetEnumIndex(enum_index_t *index)
{
	if (index->indexed)
	{
		memset(index->heads, 0, index->capacity * sizeof(*index->heads));
		index->indexed = 0;
	}
}

void LUA_ResetFreeEnumNames(void)
{
	ResetEnumIndex(&freeStates);
	ResetEnumIndex(&freeMobjs);
	ResetEnumIndex(&freeColors);
}

void LUA_ResetSpriteNames(void) { ResetEnumIndex(&spriteNames); }
void LUA_ResetSoundNames(void) { ResetEnumIndex(&soundNames); }
void LUA_ResetPrecipNames(void) { ResetEnumIndex(&weatherNames); }

static UINT32 EnumBucket(const enum_index_t *index, const char *name)
{
	UINT32 hash = 5381;
	// SPR_ ignores trailing bytes. SPR2_RUN and SPR2_RUN_ must share a bucket.
	// Runtime sound placeholders above 9999 fill all seven bytes of
	// their row. Only hash the six bytes S_AddSoundFx can replace.
	size_t remaining = SIZE_MAX;
	if (index->match == ENUM_SPRITE)
		remaining = 4;
	else if (index->match == ENUM_PLAYERSPRITE)
		remaining = 3;
	else if (index->match == ENUM_SOUND)
		remaining = 6;
	while (remaining-- && *name)
	{
		UINT8 c = (UINT8)*name++;
		hash = hash * 33u + (index->match == ENUM_FOLDED || index->match == ENUM_SOUND ? toupper(c) : c);
	}
	return hash % index->capacity;
}

static INT32 FindEnum(enum_index_t *index, const char *name, boolean ignorecase)
{
	INT32 result = -1;
	UINT16 link;

	// Append-only lists grow at the first null. Sparse tables can have
	// holes and are invalidated on replacement, including sprite hiding.
	while (index->indexed < index->capacity)
	{
		INT32 i = index->indexed;
		const char *key = index->name(i);
		if (key)
		{
			UINT32 bucket = EnumBucket(index, key);
			index->next[i] = index->heads[bucket];
			index->heads[bucket] = (UINT16)(i + 1);
		}
		else if (!index->sparse)
			break;
		index->indexed++;
	}

	// Chains run backwards, so the last match is the first in the list.
	for (link = index->heads[EnumBucket(index, name)]; link; link = index->next[link - 1])
	{
		INT32 i = link - 1;
		const char *key = index->name(i);
		boolean matches;
		if (index->match == ENUM_SPRITE)
			matches = fastncmp(name, key, 4);
		else if (index->match == ENUM_PLAYERSPRITE)
			matches = !key[4]
				&& ((key[3] == '_' && fastncmp(name, key, 3) && !name[3])
					|| fastncmp(name, key, 4));
		else
			matches = ignorecase ? fasticmp(name, key) : fastcmp(name, key);
		if (matches)
			result = i;
	}
	return result;
}

// KARTHUD_LIST ends at TRICKCOOL, before NUMKARTHUD. Never read
// beyond that array to build an index. On a miss keep upstream's
// remaining comparisons (including its out-of-bounds access).
static INT32 FindHudEnum(const char *name, boolean ignorecase)
{
	INT32 i = FindEnum(&hudNames, name, ignorecase);
	if (i >= 0)
		return i;
	for (i = hudNames.capacity; i < NUMKARTHUD; ++i)
		if (ignorecase ? fasticmp(name, KARTHUD_LIST[i]) : fastcmp(name, KARTHUD_LIST[i]))
			return i;
	return -1;
}

static int PushEnumFlag(lua_State *L, enum_index_t *index, const char *word,
	size_t prefix, boolean mathlib, const char *error)
{
	INT32 i = FindEnum(index, word + prefix, false);
	if (i >= 0)
	{
		lua_pushinteger(L, (lua_Integer)(1u << i));
		return 1;
	}
	return mathlib ? luaL_error(L, error, word) : 0;
}

// A recognized namespace owns even a miss. Return -1 only when
// lib_getenum should continue with constants and dynamic globals.
static inline int LookupEnumPrefix(lua_State *L, const char *word, boolean mathlib)
{
	const char *p;
	INT32 i;

	// [ZE]: Dispatch disjoint prefixes by their first byte. Replace the
	// linear scans with per-list indexes, keeping each branch's miss path.
	switch (*word)
	{
	case 'M':
		if (fastncmp("MF_", word, 3))
			return PushEnumFlag(L, &mobjFlags, word, 3, mathlib, "mobjflag '%s' could not be found.\n");
		if (fastncmp("MF2_", word, 4))
			return PushEnumFlag(L, &mobjFlags2, word, 4, mathlib, "mobjflag2 '%s' could not be found.\n");
		if (fastncmp("MFE_", word, 4))
			return PushEnumFlag(L, &mobjEFlags, word, 4, mathlib, "mobjeflag '%s' could not be found.\n");
		if (fastncmp("MTF_", word, 4))
			return PushEnumFlag(L, &mapThingFlags, word, 4, mathlib, "mapthingflag '%s' could not be found.\n");
		if (fastncmp("ML_", word, 3)) {
			p = word+3;
			i = FindEnum(&lineFlags, p, false);
			if (i >= 0) {
				lua_pushinteger(L, (lua_Integer)(1u << i));
				return 1;
			}
			// Aliases
			if (fastcmp(p, "EFFECT1"))
			{
				lua_pushinteger(L, (lua_Integer)ML_SKEWTD);
				return 1;
			}
			if (fastcmp(p, "EFFECT2"))
			{
				lua_pushinteger(L, (lua_Integer)ML_NOSKEW);
				return 1;
			}
			if (fastcmp(p, "EFFECT3"))
			{
				lua_pushinteger(L, (lua_Integer)ML_MIDPEG);
				return 1;
			}
			if (fastcmp(p, "EFFECT4"))
			{
				lua_pushinteger(L, (lua_Integer)ML_MIDSOLID);
				return 1;
			}
			if (fastcmp(p, "EFFECT5"))
			{
				lua_pushinteger(L, (lua_Integer)ML_WRAPMIDTEX);
				return 1;
			}
			if (fastcmp(p, "EFFECT6"))
			{
				lua_pushinteger(L, (lua_Integer)ML_MIDTEXINVISWALL);
				return 1;
			}
			if (mathlib) return luaL_error(L, "linedef flag '%s' could not be found.\n", word);
			return 0;
		}
		if (fastncmp("MSF_", word, 4)) {
			p = word + 4;
			i = FindEnum(&sectorFlags, p, false);
			if (i >= 0) {
				lua_pushinteger(L, (lua_Integer)(1u << i));
				return 1;
			}
			if (fastcmp(p, "FLIPSPECIAL_BOTH"))
			{
				lua_pushinteger(L, (lua_Integer)MSF_FLIPSPECIAL_BOTH);
				return 1;
			}
			if (mathlib) return luaL_error(L, "sector flag '%s' could not be found.\n", word);
			return 0;
		}
		if (fastncmp("MT_",word,3)) {
			p = word+3;
			if (fastcmp(p, "FIRSTFREESLOT"))
			{
				lua_pushinteger(L, MT_FIRSTFREESLOT);
				return 1;
			}
			// [ZE]: Freeslots shadow even built-in names.
			i = FindEnum(&freeMobjs, p, false);
			if (i >= 0) {
				lua_pushinteger(L, MT_FIRSTFREESLOT + i);
				return 1;
			}
			i = FindEnum(&mobjNames, p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			return luaL_error(L, "mobjtype '%s' does not exist.\n", word);
		}
		break;
	case 'P':
		if (fastncmp("PF_", word, 3))
			return PushEnumFlag(L, &playerFlags, word, 3, mathlib, "playerflag '%s' could not be found.\n");
		if (fastncmp("PF2_", word, 4))
			return PushEnumFlag(L, &playerFlags2, word, 4, mathlib, "playerflag2 '%s' could not be found.\n");
		if (fastncmp("PRECIP_",word,7)) {
			p = word+7;
			i = FindEnum(&weatherNames, p, false);
			if (i >= 0) {
				lua_pushinteger(L, PRECIP_NONE + i);
				return 1;
			}
			return luaL_error(L, "weather type '%s' does not exist.\n", word);
		}
		break;
	case 'G':
		if (fastncmp("GT_", word, 3)) {
			p = word;
			i = FindEnum(&gameTypes, p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			if (mathlib) return luaL_error(L, "gametype '%s' could not be found.\n", word);
			return 0;
		}
		if (fastncmp("GTR_", word, 4))
			return PushEnumFlag(L, &gameRules, word, 4, mathlib, "game type rule '%s' could not be found.\n");
		break;
	case 'T':
		if (fastncmp("TOL_", word, 4)) {
			p = word+4;
			i = FindEnum(&levelTypes, p, false);
			if (i >= 0) {
				lua_pushinteger(L, TYPEOFLEVEL[i].flag);
				return 1;
			}
			if (mathlib) return luaL_error(L, "typeoflevel '%s' could not be found.\n", word);
			return 0;
		}
		if (fastncmp("TO_", word, 3)) {
			p = word + 3;
			i = FindEnum(&triggerTypes, p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			if (mathlib) return luaL_error(L, "sector triggerer '%s' could not be found.\n", word);
			return 0;
		}
		break;
	case 'S':
		if (fastncmp("SSF_", word, 4))
			return PushEnumFlag(L, &specialFlags, word, 4, mathlib, "sector special flag '%s' could not be found.\n");
		if (fastncmp("SD_", word, 3)) {
			p = word + 3;
			i = FindEnum(&damageTypes, p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			if (mathlib) return luaL_error(L, "sector damagetype '%s' could not be found.\n", word);
			return 0;
		}
		if (fastncmp("S_",word,2)) {
			p = word+2;
			if (fastcmp(p, "FIRSTFREESLOT"))
			{
				lua_pushinteger(L, S_FIRSTFREESLOT);
				return 1;
			}
			// [ZE]: Freeslots shadow even built-in names.
			i = FindEnum(&freeStates, p, false);
			if (i >= 0) {
				lua_pushinteger(L, S_FIRSTFREESLOT + i);
				return 1;
			}
			i = FindEnum(&stateNames, p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			return luaL_error(L, "state '%s' does not exist.\n", word);
		}
		if (fastncmp("SPR_",word,4)) {
			p = word+4;
			if (fastcmp(p, "FIRSTFREESLOT"))
			{
				lua_pushinteger(L, SPR_FIRSTFREESLOT);
				return 1;
			}
			i = FindEnum(&spriteNames, p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			if (mathlib) return luaL_error(L, "sprite '%s' could not be found.\n", word);
			return 0;
		}
		if (fastncmp("SPR2_",word,5)) {
			p = word+5;
			i = FindEnum(&playerSprites, p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			if (mathlib) return luaL_error(L, "player sprite '%s' could not be found.\n", word);
			return 0;
		}
		if (mathlib && fastncmp("SFX_",word,4)) { // SOCs are ALL CAPS!
			p = word+4;
			i = FindEnum(&soundNames, p, true);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			return luaL_error(L, "sfx '%s' could not be found.\n", word);
		}
		if (fastncmp("SKINCOLOR_",word,10)) {
			p = word+10;
			// [ZE]: Freeslots shadow even built-in names.
			i = FindEnum(&freeColors, p, false);
			if (i >= 0) {
				lua_pushinteger(L, SKINCOLOR_FIRSTFREESLOT + i);
				return 1;
			}
			i = FindEnum(&colorNames, p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			return luaL_error(L, "skincolor '%s' could not be found.\n", word);
		}
		break;
	case 's':
		if (fastncmp("sfx_",word,4)) {
			p = word+4;
			i = FindEnum(&soundNames, p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			return 0;
		}
		if (!mathlib && fastcmp("super",word))
		{
			if (!superstack)
			{
				lua_pushcfunction(L, lib_dummysuper);
				return 1;
			}
			// [ZE]: Only the hardcoded name search changes.
			i = FindEnum(&actionNames, superactions[superstack-1], true);
			if (i >= 0) {
				LUA_PushUserdata(L, &actionpointers[i].action, META_ACTION);
				return 1;
			}
			return 0;
		}
		break;
	case 'D':
		if (mathlib && fastncmp("DS",word,2)) {
			p = word+2;
			i = FindEnum(&soundNames, p, true);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			if (mathlib) return luaL_error(L, "sfx '%s' could not be found.\n", word);
			return 0;
		}
		break;
	case 'k':
		if (!mathlib && fastncmp("khud_",word,5)) {
			p = word+5;
			i = FindHudEnum(p, true);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			return luaL_error(L, "karthud '%s' could not be found.\n", word);
		}
		break;
	case 'K':
		if (mathlib && fastncmp("KHUD_",word,5)) { // SOCs are ALL CAPS!
			p = word+5;
			i = FindHudEnum(p, false);
			if (i >= 0) {
				lua_pushinteger(L, i);
				return 1;
			}
			return luaL_error(L, "karthud '%s' could not be found.\n", word);
		}
		break;
	case 'A':
		if (!mathlib && fastncmp("A_",word,2)) {
			char *caps;
			// Try to get a Lua action first.
			/// \todo Push a closure that sets superactions[] and superstack.
			lua_getfield(L, LUA_REGISTRYINDEX, LREG_ACTIONS);
			// actions are stored in all uppercase.
			caps = Z_StrDup(word);
			strupr(caps);
			lua_getfield(L, -1, caps);
			Z_Free(caps);
			if (!lua_isnil(L, -1))
				return 1; // Success! :D That was easy.
			// Welp, that failed.
			lua_pop(L, 2); // pop nil and LREG_ACTIONS

			// Hardcoded actions as callable Lua functions!
			// Retrieving them from this metatable allows them to be case-insensitive!
			// [ZE]: Only the hardcoded name search changes.
			i = FindEnum(&actionNames, word, true);
			if (i >= 0) {
				LUA_PushUserdata(L, &actionpointers[i].action, META_ACTION);
				return 1;
			}
			return 0;
		}
		break;
	}
	return -1;
}
