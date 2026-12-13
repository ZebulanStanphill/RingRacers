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
	else if (fastcmp(field,"spectator"))
		lua_pushboolean(L, plr->spectator);
