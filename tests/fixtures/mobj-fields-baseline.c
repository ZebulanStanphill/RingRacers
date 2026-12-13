// Frozen Lua_optoption from src/lua_script.c at 680adfa0b64e, before mobj
// fields gained their own index. Only the function's name is changed.
int FrozenLuaOptoption(lua_State *L, int narg,
	const char *def, const char *const lst[])
{
	const char *name = (def) ? luaL_optstring(L, narg, def) :  luaL_checkstring(L, narg);
	int i;
	for (i=0; lst[i]; i++)
		if (fastcmp(lst[i], name))
			return i;
	return -1;
}
