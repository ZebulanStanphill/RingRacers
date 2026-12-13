// Moved player_get branches from 169a6038b, in their original order.
	else if (fastcmp(field,"spinouttimer"))
		lua_pushinteger(L, plr->spinouttimer);
	else if (fastcmp(field,"justbumped"))
		lua_pushinteger(L, plr->justbumped);
	else if (fastcmp(field,"tumblebounces"))
		lua_pushinteger(L, plr->tumbleBounces);
	else if (fastcmp(field,"markedfordeath"))
		lua_pushboolean(L, plr->markedfordeath);
	else if (fastcmp(field,"hyudorotimer"))
		lua_pushinteger(L, plr->hyudorotimer);
	else if (fastcmp(field,"pflags"))
		lua_pushinteger(L, plr->pflags);
	else if (fastcmp(field,"skincolor"))
		lua_pushinteger(L, plr->skincolor);
	else if (fastcmp(field,"fakeskin"))
		lua_pushinteger(L, plr->fakeskin);
	else if (fastcmp(field,"followerskin"))
		lua_pushinteger(L, plr->followerskin);
	else if (fastcmp(field,"follower"))
		LUA_PushUserdata(L, plr->follower, META_MOBJ);
	else if (fastcmp(field,"speed"))
		lua_pushfixed(L, plr->speed);
	else if (fastcmp(field,"deadtimer"))
		lua_pushinteger(L, plr->deadtimer);
	else if (fastcmp(field,"gradingpointnum"))
		lua_pushinteger(L, plr->gradingpointnum);
	else if (fastcmp(field,"spectator"))
		lua_pushboolean(L, plr->spectator);
