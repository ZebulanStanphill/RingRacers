/*
** $Id: lstring.c,v 2.8.1.1 2007/12/27 13:02:25 roberto Exp $
** String table (keeps all strings handled by Lua)
** See Copyright Notice in lua.h
*/


#include <string.h>

#define lstring_c
#define LUA_CORE

#include "lua.h"

#include "lmem.h"
#include "lobject.h"
#include "lstate.h"
#include "lstring.h"



void luaS_resize (lua_State *L, int newsize) {
  GCObject **newhash;
  stringtable *tb;
  int i;
  if (G(L)->gcstate == GCSsweepstring)
    return;  /* cannot resize during GC traverse */
  newhash = luaM_newvector(L, newsize, GCObject *);
  tb = &G(L)->strt;
  for (i=0; i<newsize; i++) newhash[i] = NULL;
  /* rehash */
  for (i=0; i<tb->size; i++) {
    GCObject *p = tb->hash[i];
    while (p) {  /* for each node in the list */
      GCObject *next = p->gch.next;  /* save next */
      unsigned int h = gco2ts(p)->hash;
      int h1 = lmod(h, newsize);  /* new position */
      lua_assert(cast_int(h%newsize) == lmod(h, newsize));
      p->gch.next = newhash[h1];  /* chain it */
      newhash[h1] = p;
      p = next;
    }
  }
  luaM_freearray(L, tb->hash, tb->size, TString *);
  tb->size = newsize;
  tb->hash = newhash;
}


static TString *newlstr (lua_State *L, const char *str, size_t l,
                                       unsigned int h) {
  TString *ts;
  stringtable *tb;
  if (l+1 > (MAX_SIZET - sizeof(TString))/sizeof(char))
    luaM_toobig(L);
  ts = cast(TString *, luaM_malloc(L, (l+1)*sizeof(char)+sizeof(TString)));
  ts->tsv.len = l;
  ts->tsv.hash = h;
  ts->tsv.marked = luaC_white(G(L));
  ts->tsv.tt = LUA_TSTRING;
  ts->tsv.reserved = 0;
  memcpy(ts+1, str, l*sizeof(char));
  ((char *)(ts+1))[l] = '\0';  /* ending 0 */
  tb = &G(L)->strt;
  h = lmod(h, tb->size);
  ts->tsv.next = tb->hash[h];  /* chain new entry */
  tb->hash[h] = obj2gco(ts);
  tb->nuse++;
  if (tb->nuse > cast(lu_int32, tb->size) && tb->size <= MAX_INT/2)
    luaS_resize(L, tb->size*2);  /* too crowded */
  return ts;
}


TString *luaS_newlstr (lua_State *L, const char *str, size_t l) {
  GCObject *o;
  unsigned int h = cast(unsigned int, l);  /* seed */
  size_t step = (l>>5)+1;  /* if string is too long, don't hash all its chars */
  size_t l1;
  for (l1=l; l1>=step; l1-=step)  /* compute hash */
    h = h ^ ((h<<5)+(h>>2)+cast(unsigned char, str[l1-1]));
  for (o = G(L)->strt.hash[lmod(h, G(L)->strt.size)];
       o != NULL;
       o = o->gch.next) {
    TString *ts = rawgco2ts(o);
    if (ts->tsv.len == l && (memcmp(str, getstr(ts), l) == 0)) {
      /* string may be dead */
      if (isdead(G(L), o)) changewhite(o);
      return ts;
    }
  }
  return newlstr(L, str, l, h);  /* not found */
}


Udata *luaS_newudata (lua_State *L, size_t s, Table *e) {
  Udata *u;
  if (s > MAX_SIZET - sizeof(Udata))
    luaM_toobig(L);
  u = cast(Udata *, luaM_malloc(L, s + sizeof(Udata)));
  u->uv.marked = luaC_white(G(L));  /* is not finalized */
  u->uv.tt = LUA_TUSERDATA;
  u->uv.len = s;
  u->uv.metatable = NULL;
  u->uv.env = e;
  /* chain it on udata list (after main thread) */
  u->uv.next = G(L)->mainthread->next;
  G(L)->mainthread->next = obj2gco(u);
  return u;
}


/*
** [ZE]: A cache of luaS_new results for C strings, for lua_getfield (lapi.c), which
** otherwise measures, hashes, and looks up its key in the string table on every call. Most of the engine's calls pass
** the same few literals (metatable names in luaL_checkudata, LREG_VALID), so they hit here.
** A hit returns exactly what luaS_new would, with no state change, because:
** 1. The caller's key may be temporary. Its address only selects a slot and is never retained. A hit requires
**    the same state, and the interned string's bytes must equal the current key's bytes up to and
**    including the key's terminating NUL. The TString came from luaS_new on a C string, so it holds no NUL of its
**    own; equal bytes then mean the same length too. So luaS_newlstr would look up this content and length.
** 2. Same TString. Strings are interned: the table holds at most one string per content (newlstr only runs after
**    the lookup misses, and a dead string is revived, not duplicated), so luaS_newlstr would find this one, if it
**    still exists.
** 3. It exists, and isn't dead. Lua frees a string only when sweeping it while it has the other (old) white, in
**    luaC_freeall or a sweep after atomic's white flip; and a string becomes dead (that old white) only at that flip,
**    in atomic, the only other code that changes currentwhite. atomic and close_state (which runs luaC_freeall)
**    clear the cache first. So every entry was stored after the state's last flip, from a luaS_new result, which is
**    a live string (luaS_newlstr revives a dead one before returning it, and new strings get the current white): it
**    has stayed alive and not dead, so luaS_newlstr would return it with no change (it revives only dead strings).
** The cache holds no references and allocates nothing from Lua (the table is static, not in global_State), so
** memory accounting and GC pacing are unchanged. A miss calls luaS_new as before. The table is shared by every
** state; the owner check keeps each state to its own entries, and close_state removes a closed state's entries, so
** a new state at the same address finds none. Like the rest of Lua here, only one thread uses it.
*/
#define ZE_CACHESIZE	256  /* power of 2 */

typedef struct ZE_CacheEntry {
  const global_State *g;
  TString *ts;
} ZE_CacheEntry;

static ZE_CacheEntry ze_cache[ZE_CACHESIZE];

static ZE_CacheEntry *ze_cacheslot (const char *str) {
  size_t a = (size_t)str;
  return &ze_cache[(a ^ (a >> 8) ^ (a >> 16)) & (ZE_CACHESIZE - 1)];
}

/* [ZE]: Split the lookup out so a failed type check can take the
** original API path without creating a string or changing the cache. */
TString *luaS_probeonly (lua_State *L, const char *str) {
  global_State *g = G(L);
  ZE_CacheEntry *e = ze_cacheslot(str);
  if (e->g == g) {
    const char *a = getstr(e->ts);
    const char *b = str;
    while (*a != '\0' && *a == *b) { a++; b++; }
    if (*a == *b && (size_t)(a - getstr(e->ts)) == e->ts->tsv.len)
      return e->ts;  /* both ended together: the same bytes (see above) */
  }
  /* [ZE]: Only luaS_newcached fills the slot on a miss. */
  return NULL;
}

TString *luaS_newcached (lua_State *L, const char *str) {
  TString *ts = luaS_probeonly(L, str);
  ZE_CacheEntry *e;
  if (ts) return ts;
  e = ze_cacheslot(str);
  ts = luaS_new(L, str);
  e->g = G(L);
  e->ts = ts;
  return ts;
}

void luaS_clearcache (global_State *g) {
  int i;
  for (i = 0; i < ZE_CACHESIZE; i++) {
    if (ze_cache[i].g == g) {
      ze_cache[i].g = NULL;
      ze_cache[i].ts = NULL;
    }
  }
}
