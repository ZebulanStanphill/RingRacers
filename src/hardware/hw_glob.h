// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// Copyright (C) 2025 by Kart Krew.
// Copyright (C) 2020 by Sonic Team Junior.
// Copyright (C) 2000 by DooM Legacy Team.
//
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file hw_glob.h
/// \brief globals (shared data & code) for hw_ modules

#ifndef _HWR_GLOB_H_
#define _HWR_GLOB_H_

#include "hw_defs.h"
#include "hw_main.h"
#include "../m_misc.h"
#include "../r_defs.h"
#include "../p_setup.h"

#ifdef __cplusplus
extern "C" {
#endif

// the original aspect ratio of Doom graphics isn't square
#define ORIGINAL_ASPECT (320.0f/200.0f)

// Uncomment this to enable the OpenGL loading screen
#define HWR_LOADING_SCREEN

// SRB2Kart

// -----------
// structures
// -----------

// a vertex of a Doom 'plane' polygon
typedef struct
{
	float x;
	float y;
	float z;
} polyvertex_t;

#ifdef _MSC_VER
#pragma warning(disable :  4200)
#endif

// a convex 'plane' polygon, clockwise order
typedef struct
{
	INT32 numpts;
	polyvertex_t pts[];
} poly_t;

#ifdef _MSC_VER
#pragma warning(default :  4200)
#endif

// holds extra info for 3D render, for each subsector in subsectors[]
typedef struct
{
	poly_t *planepoly;  // the generated convex polygon
	boolean segloop;    // [ZE]: planepoly is the subsector's own GL seg loop, whose corners are exact
} extrasubsector_t;

// needed for sprite rendering
// equivalent of the software renderer's vissprites
typedef struct gl_vissprite_s
{
	float x1, x2;
	float z1, z2;
	float gz, gzt;

	float tz;
	float tracertz; // for MF2_LINKDRAW sprites, this contains tracer's tz for use in sorting

	float scale;
	float shadowheight, shadowscale;
	float shadowskew; // [ZE]: RF_SHADOWDRAW shear; zero for ordinary sprites.

	float spritexscale, spriteyscale;
	float spritexoffset, spriteyoffset;

	UINT32 renderflags;
	UINT8 rotateflags;
	UINT8 needsSorting; // [ZE]: Drawn in the sorted pass with the translucent surfaces; set by HWR_SortVisSprites (fits in padding).

	boolean flip, vflip;
	boolean precip; // Tails 08-25-2002
	boolean bbox;
	boolean rotated;
	UINT8 translucency;       //alpha level 0-255

	angle_t angle; // for splats

	//Hurdler: 25/04/2000: now support colormap in hardware mode
	UINT8 *colormap;
	INT32 dispoffset; // copy of info->dispoffset, affects ordering but not drawing

// [ZE]: Carry rolled sprite geometry so the shader can rotate the original texture.
#ifdef HAVE_VIBERANT
	const void *rollgeometry;
#endif
	patch_t *gpatch;
	// [ZE]: Keep the sprite brightmap with its base patch so Legacy GL can light both together.
	patch_t *gbright; // NULL without a compatible sprite brightmap
	mobj_t *mobj; // NOTE: This is a precipmobj_t if precip is true !!! Watch out.
} gl_vissprite_t;

void HWR_ObjectLightLevelPost(gl_vissprite_t *spr, const sector_t *sector, INT32 *lightlevel, boolean model);
// [ZE]: Expose shared semibright lighting so sprites can use Software's distance rule where supported.
void HWR_SemiBrightLight(FSurfaceInfo *surface, mobj_t *thing);

// --------
// hw_bsp.c
// --------
extern extrasubsector_t *extrasubsectors;
extern size_t addsubsector;

void HWR_InitPolyPool(void);
void HWR_FreePolyPool(void);

void HWR_FreeExtraSubsectors(void);

// --------
// hw_cache.c
// --------
void HWR_InitMapTextures(void);
void HWR_LoadMapTextures(size_t pnumtextures);
void HWR_FreeMapTextures(void);

patch_t *HWR_GetCachedGLPatchPwad(UINT16 wad, UINT16 lump);
patch_t *HWR_GetCachedGLPatch(lumpnum_t lumpnum);

void HWR_GetPatch(patch_t *patch);
// [ZE]: Expose the sprite brightmap upload for Legacy GL drawing.
void HWR_GetSpriteBrightmap(patch_t *patch);
void HWR_GetMappedPatch(patch_t *patch, const UINT8 *colormap);
// [ZE]: See hw_cache.c: HWR_GetMappedPatch for a colormap that never changes and is never freed, and what the cache
// needs to skip comparing the bytes of a colormap it has a copy of.
void HWR_GetMappedPatchImmutable(patch_t *patch, const UINT8 *colormap);
#define HWR_COLORMAP_IMMUTABLE UINT32_MAX
UINT32 HWR_ColormapGeneration(const UINT8 *colormap, boolean immutable);
boolean HWR_ColormapUnchanged(const GLColormap_t *colormap);
void HWR_GetFadeMask(lumpnum_t fademasklumpnum);
patch_t *HWR_GetPic(lumpnum_t lumpnum);

GLMapTexture_t *HWR_GetTexture(INT32 tex, INT32 basetex);
void HWR_GetLevelFlat(levelflat_t *levelflat, boolean noencoremap);
void HWR_GetRawFlat(lumpnum_t flatlumpnum, boolean noencoremap);

void HWR_FreeTexture(patch_t *patch);
void HWR_FreeTextureData(patch_t *patch);
void HWR_FreeTextureColormaps(patch_t *patch);
void HWR_ClearAllTextures(void);
void HWR_SetEncoreMap(const UINT8 *map); // [ZE]: remakes cached textures when Encore's remap changes
void HWR_FreeColormapCache(void);
void HWR_UnlockCachedPatch(GLPatch_t *gpatch);

void HWR_SetPalette(RGBA_t *palette);

// [ZE]: Palette rendering, from SRB2. Textures are made with the current palette lump's colors
// (pMasterPalette), which shaders turn back into palette indices to light through the colormaps, as the
// software renderer does; the frame is then turned into the screen's palette (gamma, flashes).
RGBA_t *HWR_GetTexturePalette(void);
#define HWR_GetColor(color) (HWR_GetTexturePalette()[(color)&0xFF])
void HWR_SetMapPalette(void);
UINT32 HWR_GetLightTableID(extracolormap_t *colormap);
void HWR_ClearLightTables(void);


// --------
// hw_draw.c
// --------
extern INT32 patchformat;
extern INT32 textureformat;

#ifdef __cplusplus
} // extern "C"
#endif

#endif //_HW_GLOB_
