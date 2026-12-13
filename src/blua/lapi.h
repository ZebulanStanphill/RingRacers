/*
** $Id: lapi.h,v 2.2.1.1 2007/12/27 13:02:25 roberto Exp $
** Auxiliary functions from Lua API
** See Copyright Notice in lua.h
*/

#ifndef lapi_h
#define lapi_h


#include "lobject.h"


/* [ZE]: Try the side-effect-free success case of luaL_checkudata. */
LUAI_FUNC void *luaA_tryudata (lua_State *L, int idx, const char *name);
LUAI_FUNC void luaA_pushobject (lua_State *L, const TValue *o);

#endif
