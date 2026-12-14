// DR. ROBOTNIK'S RING RACERS
// Licensed under the GNU General Public License, version 2. See LICENSE.
//
// [ZE]: Invalidate Lua enum indexes when names change in place.
#ifndef __DEH_ENUM_H__
#define __DEH_ENUM_H__

#ifdef __cplusplus
extern "C" {
#endif

void LUA_ResetFreeEnumNames(void);
void LUA_ResetSpriteNames(void);
void LUA_ResetSoundNames(void);
void LUA_ResetPrecipNames(void);

#ifdef __cplusplus
}
#endif

#endif
