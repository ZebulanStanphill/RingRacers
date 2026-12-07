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
/// \file hw_cache.c
/// \brief load and convert graphics to the hardware format

#include "../doomdef.h"

#ifdef HWRENDER
#include "hw_main.h"
#include "hw_glob.h"
#include "hw_drv.h"
#include "hw_batching.h"
// [ZE]: The palette rendering helpers and the driver functions are declared here.
#include "hw_driver.h"
#ifdef HAVE_VIBERANT
#include "r_viberant/r_viberant.h"
#endif

#include "../doomstat.h"    //gamemode
#include "../i_video.h"     //rendermode
#include "../r_data.h"
#include "../r_textures.h"
#include "../w_wad.h"
#include "../z_zone.h"
#include "../i_system.h" // [ZE]: I_GetPreciseTime
#include "../v_video.h"
#include "../r_draw.h"
#include "../r_patch.h"
#include "../r_picformats.h"
#include "../p_setup.h"
#include "../console.h" // [ZE]: purplemap, for HWR_ColormapGeneration

INT32 patchformat = GL_TEXFMT_AP_88; // use alpha for holes
INT32 textureformat = GL_TEXFMT_P_8; // use chromakey for hole

static INT32 format2bpp(GLTextureFormat_t format)
{
	if (format == GL_TEXFMT_RGBA)
		return 4;
	else if (format == GL_TEXFMT_ALPHA_INTENSITY_88 || format == GL_TEXFMT_AP_88)
		return 2;
	else
		return 1;
}

// This code was originally placed directly in HWR_DrawPatchInCache.
// It is now split from it for my sanity! (and the sanity of others)
// -- Monster Iestyn (13/02/19)
static void HWR_DrawColumnInCache(const column_t *patchcol, UINT8 *block, GLMipmap_t *mipmap,
								INT32 pblockheight, INT32 blockmodulo,
								fixed_t yfracstep, fixed_t scale_y,
								texpatch_t *originPatch, INT32 patchheight,
								INT32 bpp)
{
	fixed_t yfrac, position, count;
	UINT8 *dest;
	const UINT8 *source;
	INT32 topdelta, prevdelta = -1;
	INT32 originy = 0;

	// for writing a pixel to dest
	RGBA_t colortemp;
	UINT8 alpha;
	UINT8 texel;
	UINT16 texelu16;

	(void)patchheight; // This parameter is unused

	if (originPatch) // originPatch can be NULL here, unlike in the software version
		originy = originPatch->originy;

	while (patchcol->topdelta != 0xff)
	{
		topdelta = patchcol->topdelta;
		if (topdelta <= prevdelta)
			topdelta += prevdelta;
		prevdelta = topdelta;
		source = (const UINT8 *)patchcol + 3;
		count  = ((patchcol->length * scale_y) + (FRACUNIT/2)) >> FRACBITS;
		position = originy + topdelta;

		yfrac = 0;
		//yfracstep = (patchcol->length << FRACBITS) / count;
		if (position < 0)
		{
			yfrac = -position<<FRACBITS;
			count += (((position * scale_y) + (FRACUNIT/2)) >> FRACBITS);
			position = 0;
		}

		position = ((position * scale_y) + (FRACUNIT/2)) >> FRACBITS;

		if (position < 0)
			position = 0;

		if (position + count >= pblockheight)
			count = pblockheight - position;

		dest = block + (position*blockmodulo);
		while (count > 0)
		{
			count--;

			texel = source[yfrac>>FRACBITS];
			alpha = 0xFF;
			// Make pixel transparent if chroma keyed
			if ((mipmap->flags & TF_CHROMAKEYED) && (texel == HWR_PATCHES_CHROMAKEY_COLORINDEX))
				alpha = 0x00;

			//Hurdler: 25/04/2000: now support colormap in hardware mode
			if (mipmap->colormap)
				texel = mipmap->colormap->data[texel];

			// hope compiler will get this switch out of the loops (dreams...)
			// gcc do it ! but vcc not ! (why don't use cygwin gcc for win32 ?)
			// Alam: SRB2 uses Mingw, HUGS
			switch (bpp)
			{
				case 2 : // uhhhhhhhh..........
						 if ((originPatch != NULL) && (originPatch->style != AST_COPY))
							 texel = ASTBlendPaletteIndexes(*(dest+1), texel, originPatch->style, originPatch->alpha);
						 texelu16 = (UINT16)((alpha<<8) | texel);
						 memcpy(dest, &texelu16, sizeof(UINT16));
						 break;
				// [ZE]: Looks up the color through the palette rendering aware HWR_GetColor.
				case 3 : colortemp = HWR_GetColor(texel);
						 if ((originPatch != NULL) && (originPatch->style != AST_COPY))
						 {
							 RGBA_t rgbatexel;
							 rgbatexel.rgba = *(UINT32 *)dest;
							 colortemp.rgba = ASTBlendTexturePixel(rgbatexel, colortemp, originPatch->style, originPatch->alpha);
						 }
						 memcpy(dest, &colortemp, sizeof(RGBA_t)-sizeof(UINT8));
						 break;
				// [ZE]: As above, for the other format.
				case 4 : colortemp = HWR_GetColor(texel);
						 colortemp.s.alpha = alpha;
						 if ((originPatch != NULL) && (originPatch->style != AST_COPY))
						 {
							 RGBA_t rgbatexel;
							 rgbatexel.rgba = *(UINT32 *)dest;
							 colortemp.rgba = ASTBlendTexturePixel(rgbatexel, colortemp, originPatch->style, originPatch->alpha);
						 }
						 memcpy(dest, &colortemp, sizeof(RGBA_t));
						 break;
				// default is 1
				default:
						 if ((originPatch != NULL) && (originPatch->style != AST_COPY))
							 *dest = ASTBlendPaletteIndexes(*dest, texel, originPatch->style, originPatch->alpha);
						 else
							 *dest = texel;
						 break;
			}

			dest += blockmodulo;
			yfrac += yfracstep;
		}
		patchcol = (const column_t *)((const UINT8 *)patchcol + patchcol->length + 4);
	}
}

static void HWR_DrawFlippedColumnInCache(const column_t *patchcol, UINT8 *block, GLMipmap_t *mipmap,
								INT32 pblockheight, INT32 blockmodulo,
								fixed_t yfracstep, fixed_t scale_y,
								texpatch_t *originPatch, INT32 patchheight,
								INT32 bpp)
{
	fixed_t yfrac, position, count;
	UINT8 *dest;
	const UINT8 *source;
	INT32 topdelta, prevdelta = -1;
	INT32 originy = 0;

	// for writing a pixel to dest
	RGBA_t colortemp;
	UINT8 alpha;
	UINT8 texel;
	UINT16 texelu16;

	if (originPatch) // originPatch can be NULL here, unlike in the software version
		originy = originPatch->originy;

	while (patchcol->topdelta != 0xff)
	{
		topdelta = patchcol->topdelta;
		if (topdelta <= prevdelta)
			topdelta += prevdelta;
		prevdelta = topdelta;
		topdelta = patchheight-patchcol->length-topdelta;
		source = (const UINT8 *)patchcol + 3;
		count  = ((patchcol->length * scale_y) + (FRACUNIT/2)) >> FRACBITS;
		position = originy + topdelta;

		yfrac = (patchcol->length-1) << FRACBITS;

		if (position < 0)
		{
			yfrac += position<<FRACBITS;
			count += (((position * scale_y) + (FRACUNIT/2)) >> FRACBITS);
			position = 0;
		}

		position = ((position * scale_y) + (FRACUNIT/2)) >> FRACBITS;

		if (position < 0)
			position = 0;

		if (position + count >= pblockheight)
			count = pblockheight - position;

		dest = block + (position*blockmodulo);
		while (count > 0)
		{
			count--;

			texel = source[yfrac>>FRACBITS];
			alpha = 0xFF;
			// Make pixel transparent if chroma keyed
			if ((mipmap->flags & TF_CHROMAKEYED) && (texel == HWR_PATCHES_CHROMAKEY_COLORINDEX))
				alpha = 0x00;

			//Hurdler: 25/04/2000: now support colormap in hardware mode
			if (mipmap->colormap)
				texel = mipmap->colormap->data[texel];

			// hope compiler will get this switch out of the loops (dreams...)
			// gcc do it ! but vcc not ! (why don't use cygwin gcc for win32 ?)
			// Alam: SRB2 uses Mingw, HUGS
			switch (bpp)
			{
				case 2 : // uhhhhhhhh..........
						 if ((originPatch != NULL) && (originPatch->style != AST_COPY))
							 texel = ASTBlendPaletteIndexes(*(dest+1), texel, originPatch->style, originPatch->alpha);
						 texelu16 = (UINT16)((alpha<<8) | texel);
						 memcpy(dest, &texelu16, sizeof(UINT16));
						 break;
				// [ZE]: As above, for the flipped column.
				case 3 : colortemp = HWR_GetColor(texel);
						 if ((originPatch != NULL) && (originPatch->style != AST_COPY))
						 {
							 RGBA_t rgbatexel;
							 rgbatexel.rgba = *(UINT32 *)dest;
							 colortemp.rgba = ASTBlendTexturePixel(rgbatexel, colortemp, originPatch->style, originPatch->alpha);
						 }
						 memcpy(dest, &colortemp, sizeof(RGBA_t)-sizeof(UINT8));
						 break;
				// [ZE]: As above, for the flipped column's other format.
				case 4 : colortemp = HWR_GetColor(texel);
						 colortemp.s.alpha = alpha;
						 if ((originPatch != NULL) && (originPatch->style != AST_COPY))
						 {
							 RGBA_t rgbatexel;
							 rgbatexel.rgba = *(UINT32 *)dest;
							 colortemp.rgba = ASTBlendTexturePixel(rgbatexel, colortemp, originPatch->style, originPatch->alpha);
						 }
						 memcpy(dest, &colortemp, sizeof(RGBA_t));
						 break;
				// default is 1
				default:
						 if ((originPatch != NULL) && (originPatch->style != AST_COPY))
							 *dest = ASTBlendPaletteIndexes(*dest, texel, originPatch->style, originPatch->alpha);
						 else
							 *dest = texel;
						 break;
			}

			dest += blockmodulo;
			yfrac -= yfracstep;
		}
		patchcol = (const column_t *)((const UINT8 *)patchcol + patchcol->length + 4);
	}
}


// Simplified patch caching function
// for use by sprites and other patches that are not part of a wall texture
// no alpha or flipping should be present since we do not want non-texture graphics to have them
// no offsets are used either
// -- Monster Iestyn (13/02/19)
static void HWR_DrawPatchInCache(GLMipmap_t *mipmap,
	INT32 pblockwidth, INT32 pblockheight,
	INT32 pwidth, INT32 pheight,
	const patch_t *realpatch)
{
	INT32 ncols;
	fixed_t xfrac, xfracstep;
	fixed_t yfracstep, scale_y;
	const column_t *patchcol;
	UINT8 *block = mipmap->data;
	INT32 bpp;
	INT32 blockmodulo;

	if (pwidth <= 0 || pheight <= 0)
		return;

	ncols = pwidth;

	// source advance
	xfrac = 0;
	xfracstep = FRACUNIT;
	yfracstep = FRACUNIT;
	scale_y   = FRACUNIT;

	bpp = format2bpp(mipmap->format);

	if (bpp < 1 || bpp > 4)
		I_Error("HWR_DrawPatchInCache: no drawer defined for this bpp (%d)\n",bpp);

	// NOTE: should this actually be pblockwidth*bpp?
	blockmodulo = pblockwidth*bpp;

	// Draw each column to the block cache
	for (; ncols--; block += bpp, xfrac += xfracstep)
	{
		patchcol = (const column_t *)((const UINT8 *)realpatch->columns + (realpatch->columnofs[xfrac>>FRACBITS]));

		HWR_DrawColumnInCache(patchcol, block, mipmap,
								pblockheight, blockmodulo,
								yfracstep, scale_y,
								NULL, pheight, // not that pheight is going to get used anyway...
								bpp);
	}
}

// This function we use for caching patches that belong to textures
static void HWR_DrawTexturePatchInCache(GLMipmap_t *mipmap,
	INT32 pblockwidth, INT32 pblockheight,
	texture_t *texture, texpatch_t *patch,
	const softwarepatch_t *realpatch)
{
	INT32 x, x1, x2;
	INT32 col, ncols;
	fixed_t xfrac, xfracstep;
	fixed_t yfracstep, scale_y;
	const column_t *patchcol;
	UINT8 *block = mipmap->data;
	INT32 bpp;
	INT32 blockmodulo;
	INT32 width, height;
	// Column drawing function pointer.
	static void (*ColumnDrawerPointer)(const column_t *patchcol, UINT8 *block, GLMipmap_t *mipmap,
								INT32 pblockheight, INT32 blockmodulo,
								fixed_t yfracstep, fixed_t scale_y,
								texpatch_t *originPatch, INT32 patchheight,
								INT32 bpp);

	if (texture->width <= 0 || texture->height <= 0)
		return;

	ColumnDrawerPointer = (patch->flip & 2) ? HWR_DrawFlippedColumnInCache : HWR_DrawColumnInCache;

	x1 = patch->originx;
	width = SHORT(realpatch->width);
	height = SHORT(realpatch->height);
	x2 = x1 + width;

	if (x1 > texture->width || x2 < 0)
		return; // patch not located within texture's x bounds, ignore

	if (patch->originy > texture->height || (patch->originy + height) < 0)
		return; // patch not located within texture's y bounds, ignore

	// patch is actually inside the texture!
	// now check if texture is partly off-screen and adjust accordingly

	// left edge
	if (x1 < 0)
		x = 0;
	else
		x = x1;

	// right edge
	if (x2 > texture->width)
		x2 = texture->width;


	col = x * pblockwidth / texture->width;
	ncols = ((x2 - x) * pblockwidth) / texture->width;

/*
	CONS_Debug(DBG_RENDER, "patch %dx%d texture %dx%d block %dx%d\n",
															width, height,
															texture->width,          texture->height,
															pblockwidth,             pblockheight);
	CONS_Debug(DBG_RENDER, "      col %d ncols %d x %d\n", col, ncols, x);
*/

	// source advance
	xfrac = 0;
	if (x1 < 0)
		xfrac = -x1<<FRACBITS;

	xfracstep = (texture->width << FRACBITS) / pblockwidth;
	yfracstep = (texture->height<< FRACBITS) / pblockheight;
	scale_y   = (pblockheight  << FRACBITS) / texture->height;

	bpp = format2bpp(mipmap->format);

	if (bpp < 1 || bpp > 4)
		I_Error("HWR_DrawTexturePatchInCache: no drawer defined for this bpp (%d)\n",bpp);

	// NOTE: should this actually be pblockwidth*bpp?
	blockmodulo = pblockwidth*bpp;

	// Draw each column to the block cache
	for (block += col*bpp; ncols--; block += bpp, xfrac += xfracstep)
	{
		if (patch->flip & 1)
			patchcol = (const column_t *)((const UINT8 *)realpatch + LONG(realpatch->columnofs[(width-1)-(xfrac>>FRACBITS)]));
		else
			patchcol = (const column_t *)((const UINT8 *)realpatch + LONG(realpatch->columnofs[xfrac>>FRACBITS]));

		ColumnDrawerPointer(patchcol, block, mipmap,
								pblockheight, blockmodulo,
								yfracstep, scale_y,
								patch, height,
								bpp);
	}
}

static UINT8 *MakeBlock(GLMipmap_t *grMipmap)
{
	UINT8 *block;
	INT32 bpp, i;
	UINT16 bu16 = ((0x00 <<8) | HWR_PATCHES_CHROMAKEY_COLORINDEX);
	INT32 blocksize = (grMipmap->width * grMipmap->height);

	bpp =  format2bpp(grMipmap->format);
	block = Z_Malloc(blocksize*bpp, PU_HWRCACHE, &(grMipmap->data));

	switch (bpp)
	{
		case 1: memset(block, HWR_PATCHES_CHROMAKEY_COLORINDEX, blocksize); break;
		case 2:
				// fill background with chromakey, alpha = 0
				for (i = 0; i < blocksize; i++)
					memcpy(block+i*sizeof(UINT16), &bu16, sizeof(UINT16));

				break;
		case 4: memset(block, 0x00, blocksize*sizeof(UINT32)); break;
	}

	return block;
}

//
// Create a composite texture from patches, adapt the texture size to a power of 2
// height and width for the hardware texture cache.
//
static void HWR_GenerateTexture(GLMapTexture_t *grtex, INT32 texnum, boolean noencoremap)
{
	UINT8 *block;
	texture_t *texture;
	texpatch_t *patch;
	softwarepatch_t *realpatch;
	UINT8 *pdata;
	INT32 blockwidth, blockheight, blocksize;

	UINT8 *colormap = colormaps;

	INT32 i;
	boolean skyspecial = false; //poor hack for Legacy large skies..

	texture = textures[texnum];

	// hack the Legacy skies..
	if (texture->name[0] == 'S' &&
	    texture->name[1] == 'K' &&
	    texture->name[2] == 'Y' &&
	    (texture->name[4] == 0 ||
	     texture->name[5] == 0)
	   )
	{
		skyspecial = true;
		grtex->mipmap.flags = TF_WRAPXY; // don't use the chromakey for sky
	}
	else
		grtex->mipmap.flags = TF_CHROMAKEYED | TF_WRAPXY;

	grtex->mipmap.width = (UINT16)texture->width;
	grtex->mipmap.height = (UINT16)texture->height;
	grtex->mipmap.format = textureformat;

	if (!noencoremap && encoremap)
		colormap += COLORMAP_REMAPOFFSET;

	grtex->mipmap.colormap = Z_Calloc(sizeof(*grtex->mipmap.colormap), PU_HWRPATCHCOLMIPMAP, NULL);
	grtex->mipmap.colormap->source = colormap;
	M_Memcpy(grtex->mipmap.colormap->data, colormap, 256 * sizeof(UINT8));

	blockwidth = texture->width;
	blockheight = texture->height;
	blocksize = (blockwidth * blockheight);
	block = MakeBlock(&grtex->mipmap);

	if (skyspecial) //Hurdler: not efficient, but better than holes in the sky (and it's done only at level loading)
	{
		INT32 j;
		RGBA_t col;

		// [ZE]: As above, for the chroma key color.
		col = HWR_GetColor(HWR_PATCHES_CHROMAKEY_COLORINDEX);
		for (j = 0; j < blockheight; j++)
		{
			for (i = 0; i < blockwidth; i++)
			{
				block[4*(j*blockwidth+i)+0] = col.s.red;
				block[4*(j*blockwidth+i)+1] = col.s.green;
				block[4*(j*blockwidth+i)+2] = col.s.blue;
				block[4*(j*blockwidth+i)+3] = 0xff;
			}
		}
	}

	// Composite the columns together.
	for (i = 0, patch = texture->patches; i < texture->patchcount; i++, patch++)
	{
		boolean dealloc = true;
		size_t lumplength = W_LumpLengthPwad(patch->wad, patch->lump);
		pdata = W_CacheLumpNumPwad(patch->wad, patch->lump, PU_CACHE);
		realpatch = (softwarepatch_t *)pdata;

#ifndef NO_PNG_LUMPS
		if (Picture_IsLumpPNG((UINT8 *)realpatch, lumplength))
			realpatch = (softwarepatch_t *)Picture_PNGConvert(pdata, PICFMT_DOOMPATCH, NULL, NULL, NULL, NULL, lumplength, NULL, 0);
		else
#endif
#ifdef WALLFLATS
		if (texture->type == TEXTURETYPE_FLAT)
			realpatch = (softwarepatch_t *)Picture_Convert(PICFMT_FLAT, pdata, PICFMT_DOOMPATCH, 0, NULL, texture->width, texture->height, 0, 0, 0);
		else
#endif
		{
			(void)lumplength;
			dealloc = false;
		}

		HWR_DrawTexturePatchInCache(&grtex->mipmap, blockwidth, blockheight, texture, patch, realpatch);

		if (dealloc)
			Z_Unlock(realpatch);
	}
	//Hurdler: not efficient at all but I don't remember exactly how HWR_DrawPatchInCache works :(
	if (format2bpp(grtex->mipmap.format)==4)
	{
		for (i = 3; i < blocksize*4; i += 4) // blocksize*4 because blocksize doesn't include the bpp
		{
			if (block[i] == 0)
			{
				grtex->mipmap.flags |= TF_TRANSPARENT;
				break;
			}
		}
	}

	grtex->scaleX = 1.0f/(texture->width*FRACUNIT);
	grtex->scaleY = 1.0f/(texture->height*FRACUNIT);
}

// patch may be NULL if grMipmap has been initialised already and makebitmap is false
void HWR_MakePatch (const patch_t *patch, GLPatch_t *grPatch, GLMipmap_t *grMipmap, boolean makebitmap)
{
	if (grMipmap->width == 0)
	{
		grMipmap->width = grMipmap->height = 1;
		while (grMipmap->width < patch->width) grMipmap->width <<= 1;
		while (grMipmap->height < patch->height) grMipmap->height <<= 1;

		// no wrap around, no chroma key
		grMipmap->flags = 0;

		// setup the texture info
		grMipmap->format = patchformat;

		grPatch->max_s = (float)patch->width / (float)grMipmap->width;
		grPatch->max_t = (float)patch->height / (float)grMipmap->height;
	}

	Z_Free(grMipmap->data);
	grMipmap->data = NULL;

	if (makebitmap)
	{
		MakeBlock(grMipmap);
		HWR_DrawPatchInCache(grMipmap,
			grMipmap->width, grMipmap->height,
			patch->width, patch->height,
			patch);
	}
}

// =================================================
//             CACHING HANDLING
// =================================================

static size_t gl_numtextures = 0; // Texture count
static GLMapTexture_t *gl_textures; // For all textures
static GLMapTexture_t *gl_flats; // For all (texture) flats, as normal flats don't need to be cached
boolean gl_maptexturesloaded = false;

// [ZE]: BEGIN mapped patch lookup cache
// [ZE]: A small table in front of the list of colormapped mipmaps that HWR_GetMappedPatchWith walks. It remembers
// the mipmap last found or made for a (patch, colormap) pair, so a draw whose pair is in the table skips the walk,
// which was two dependent loads (the mipmap, then its colormap's source) for each mipmap before the right one. With
// 3D models off, racers of different colors draw the same sprite patch in turn, so the front of the list is nearly
// always another racer's mipmap, and the walk went through up to 16 mipmaps in cold memory for each draw.
// The table only ever holds a mipmap that is in its patch's list, with the colormap pointer its colormap's source
// has, and the list holds one mipmap for a (patch, source) pair, so a hit is the mipmap the walk would have found.
// A slot is cleared before anything it points to is freed (HWR_InvalidateMappedPatchCache, called by
// HWR_FreeTextureColormaps, which frees the mipmaps of every list and runs before a patch's GLPatch_t is freed), and
// the table is not read through any other pointer.
#define HWR_MAPPED_PATCH_CACHE_BITS 9
#define HWR_MAPPED_PATCH_CACHE_SIZE (1u << HWR_MAPPED_PATCH_CACHE_BITS) // 512 slots of 24 bytes: 12 KB
typedef struct
{
	const GLPatch_t *patch;
	const UINT8 *colormap;
	GLMipmap_t *mipmap;
} HWR_MappedPatchCacheSlot;
static HWR_MappedPatchCacheSlot hwr_mapped_patch_cache[HWR_MAPPED_PATCH_CACHE_SIZE];
static boolean hwr_mapped_patch_cache_dirty = false; // whether a slot may be filled, so clearing it can be skipped

// Pointers are aligned, so their low bits say little: mix both, and take the top bits of the product.
static inline UINT32 HWR_MappedPatchCacheIndex(const GLPatch_t *grPatch, const UINT8 *colormap)
{
	UINT64 h = ((UINT64)(uintptr_t)grPatch * 0x9E3779B97F4A7C15ULL)
		^ ((UINT64)(uintptr_t)colormap * 0xBF58476D1CE4E5B9ULL);
	h ^= h >> 30;
	h *= 0x94D049BB133111EBULL;
	return (UINT32)(h >> (64 - HWR_MAPPED_PATCH_CACHE_BITS));
}

// Empties the table. Freeing every patch's mipmaps calls this once for each patch, so it clears only after a slot was
// filled.
static void HWR_InvalidateMappedPatchCache(void)
{
	if (!hwr_mapped_patch_cache_dirty)
		return;
	memset(hwr_mapped_patch_cache, 0, sizeof hwr_mapped_patch_cache);
	hwr_mapped_patch_cache_dirty = false;
}
// [ZE]: END mapped patch lookup cache

void HWR_FreeTextureData(patch_t *patch)
{
	GLPatch_t *grPatch;

	if (!patch || !patch->hardware)
		return;

	grPatch = patch->hardware;

	if (vid.glstate == VID_GL_LIBRARY_LOADED)
		HWD.pfnDeleteTexture(grPatch->mipmap);
	if (grPatch->mipmap->data)
		Z_Free(grPatch->mipmap->data);
}

void HWR_FreeTexture(patch_t *patch)
{
	if (!patch)
		return;

	if (patch->hardware)
	{
		GLPatch_t *grPatch = patch->hardware;

		HWR_FreeTextureColormaps(patch);

		if (grPatch->mipmap)
		{
			HWR_FreeTextureData(patch);
			Z_Free(grPatch->mipmap);
		}

		Z_Free(patch->hardware);
	}

	patch->hardware = NULL;
}

// Called by HWR_FreePatchCache.
void HWR_FreeTextureColormaps(patch_t *patch)
{
	GLPatch_t *pat;

	// The patch must be valid, obviously
	if (!patch)
		return;

	pat = patch->hardware;
	if (!pat)
		return;

	// [ZE]: The mipmaps below are freed, so the lookup table must not point to them (see HWR_InvalidateMappedPatchCache).
	HWR_InvalidateMappedPatchCache();

	// The mipmap must be valid, obviously
	while (pat->mipmap)
	{
		// Confusing at first, but pat->mipmap->nextcolormap
		// at the beginning of the loop is the first colormap
		// from the linked list of colormaps.
		GLMipmap_t *next = NULL;

		// No mipmap in this patch, break out of the loop.
		if (!pat->mipmap)
			break;

		// No colormap mipmaps either.
		if (!pat->mipmap->nextcolormap)
			break;

		// Set the first colormap to the one that comes after it.
		next = pat->mipmap->nextcolormap;
		pat->mipmap->nextcolormap = next->nextcolormap;

		// Free image data from memory.
		if (next->data)
			Z_Free(next->data);
		if (next->colormap)
			Z_Free(next->colormap);
		next->data = NULL;
		next->colormap = NULL;
		HWD.pfnDeleteTexture(next);

		// Free the old colormap mipmap from memory.
		free(next);
	}
}

static boolean FreeTextureCallback(void *mem)
{
	patch_t *patch = (patch_t *)mem;
	HWR_FreeTexture(patch);
	return false;
}

static boolean FreeColormapsCallback(void *mem)
{
	patch_t *patch = (patch_t *)mem;
	HWR_FreeTextureColormaps(patch);
	return false;
}

static void HWR_FreePatchCache(boolean freeall)
{
	boolean (*callback)(void *mem) = FreeTextureCallback;

	if (!freeall)
		callback = FreeColormapsCallback;

	Z_IterateTags(PU_PATCH, PU_PATCH_ROTATED, callback);
	Z_IterateTags(PU_SPRITE, PU_HUDGFX, callback);
}

// free all textures after each level
void HWR_ClearAllTextures(void)
{
	HWD.pfnClearMipMapCache(); // free references to the textures
	HWR_FreePatchCache(true);
	HWR_ClearLightTables(); // [ZE]: their colormaps may be freed next
}

void HWR_FreeColormapCache(void)
{
	HWR_FreePatchCache(false);
}

void HWR_InitMapTextures(void)
{
	gl_textures = NULL;
	gl_flats = NULL;
	gl_maptexturesloaded = false;
}

static void FreeMapTexture(GLMapTexture_t *tex)
{
	HWD.pfnDeleteTexture(&tex->mipmap);
	if (tex->mipmap.data)
		Z_Free(tex->mipmap.data);
	tex->mipmap.data = NULL;
}

void HWR_FreeMapTextures(void)
{
	size_t i;

	for (i = 0; i < gl_numtextures; i++)
	{
		FreeMapTexture(&gl_textures[i]);
		FreeMapTexture(&gl_flats[i]);
	}

	// now the heap don't have any 'user' pointing to our
	// texturecache info, we can free it
	if (gl_textures)
		free(gl_textures);
	if (gl_flats)
		free(gl_flats);
	gl_textures = NULL;
	gl_flats = NULL;
	gl_numtextures = 0;
	gl_maptexturesloaded = false;
}

void HWR_LoadMapTextures(size_t pnumtextures)
{
	// we must free it since numtextures may have changed
	HWR_FreeMapTextures();

	gl_numtextures = pnumtextures;
	gl_textures = calloc(gl_numtextures, sizeof(*gl_textures));
	gl_flats = calloc(gl_numtextures, sizeof(*gl_flats));

	if ((gl_textures == NULL) || (gl_flats == NULL))
		I_Error("HWR_LoadMapTextures: ran out of memory for OpenGL textures");

	gl_maptexturesloaded = true;
}

// =================================================
//             PALETTE HANDLING
// =================================================

// [ZE]: The palette textures are made with in palette rendering: the current palette lump's
static RGBA_t mapPalette[256];

RGBA_t *HWR_GetTexturePalette(void)
{
	return HWR_ShouldUsePaletteRendering() ? mapPalette : pLocalPalette;
}

void HWR_SetPalette(RGBA_t *palette)
{
	if (HWR_ShouldUsePaletteRendering())
	{
		// [ZE]: The palette the frame is turned into, which can change without changing the textures
		HWD.pfnSetScreenPalette(palette);
		HWR_SetMapPalette();
		return;
	}

	HWD.pfnSetPalette(palette);
	// [ZE]: so the next HWR_SetMapPalette updates everything
	memset(mapPalette, 0, sizeof(mapPalette));

	// hardware driver will flush there own cache if cache is non paletized
	// now flush data texture cache so 32 bit texture are recomputed
	if (patchformat == GL_TEXFMT_RGBA || textureformat == GL_TEXFMT_RGBA)
	{
		Z_FreeTag(PU_HWRCACHE);
		Z_FreeTag(PU_HWRCACHE_UNLOCKED);
	}
}

// [ZE]: Makes the RGB -> palette index lookup table palette rendering's shaders use, from SRB2
static void HWR_SetPaletteLookup(RGBA_t *palette)
{
	const precise_t start = I_GetPreciseTime();
	UINT8 *lut = Z_Malloc(HWR_PALETTE_LUT_SIZE*HWR_PALETTE_LUT_SIZE*HWR_PALETTE_LUT_SIZE*sizeof(UINT8), PU_STATIC, NULL);
	int r, g, b;

#define STEP_SIZE (256/HWR_PALETTE_LUT_SIZE)
	for (b = 0; b < HWR_PALETTE_LUT_SIZE; b++)
	{
		for (g = 0; g < HWR_PALETTE_LUT_SIZE; g++)
		{
			for (r = 0; r < HWR_PALETTE_LUT_SIZE; r++)
			{
				lut[b*HWR_PALETTE_LUT_SIZE*HWR_PALETTE_LUT_SIZE+g*HWR_PALETTE_LUT_SIZE+r] =
					NearestPaletteColor(r*STEP_SIZE, g*STEP_SIZE, b*STEP_SIZE, palette);
			}
		}
	}
#undef STEP_SIZE

	HWD.pfnSetPaletteLookup(lut);
	Z_Free(lut);
	I_OutputMsg("VibeRant: made the palette rendering lookup table in %.1f ms\n",
		(I_GetPreciseTime() - start) * 1000.0 / I_GetPrecisePrecision());
}

// [ZE]: Updates the palette textures are made with to the current palette lump's, remaking the textures and
// light tables if it changed. Only for palette rendering.
void HWR_SetMapPalette(void)
{
	if (!pMasterPalette || !memcmp(mapPalette, pMasterPalette, sizeof(mapPalette)))
		return;

	memcpy(mapPalette, pMasterPalette, sizeof(mapPalette));
	HWR_SetPaletteLookup(mapPalette);
	HWD.pfnSetPalette(mapPalette); // flushes the driver's textures if it changed
	HWR_ClearLightTables();

	if (patchformat == GL_TEXFMT_RGBA || textureformat == GL_TEXFMT_RGBA)
	{
		Z_FreeTag(PU_HWRCACHE);
		Z_FreeTag(PU_HWRCACHE_UNLOCKED);
	}
}

// [ZE]: Encore's remap is baked into the cached textures. Outside palette rendering, V_SetPalette frees them at
// every level start, but palette rendering keeps them unless the palette changes, so the same map played again
// with Encore toggled (or another map's Encore remap) would reuse the old colors. Call after R_ReInitColormaps.
void HWR_SetEncoreMap(const UINT8 *map)
{
	static UINT8 lastMap[256];
	static boolean lastEncore = false;
	const boolean encore = (map != NULL);

	if (encore == lastEncore && (!encore || !memcmp(lastMap, map, sizeof(lastMap))))
		return;

	lastEncore = encore;
	if (encore)
		memcpy(lastMap, map, sizeof(lastMap));

	if (!HWR_ShouldUsePaletteRendering() || vid.glstate != VID_GL_LIBRARY_LOADED)
		return;

	HWD.pfnClearMipMapCache();
	Z_FreeTag(PU_HWRCACHE);
	Z_FreeTag(PU_HWRCACHE_UNLOCKED);
}

// [ZE]: Palette rendering's light tables: each colormap's 32 light levels of 256 palette indices, as the colors
// they stand for. Encore's remap is already in the textures, so only the first, unremapped levels are used. A 33rd
// row holds the base colormap's full-bright level, which brightmapped texels use like Software's dc->fullbright.
typedef struct
{
	const extracolormap_t *colormap; // NULL for the default colormap
	const lighttable_t *source;
	INT32 rgba, fadergba;
	UINT8 fadestart, fadeend, flags;
	UINT32 id;
} hwlighttable_t;

static hwlighttable_t *gl_lighttables = NULL;
static size_t gl_numlighttables = 0, gl_maxlighttables = 0;
static size_t gl_lastlighttable = 0;

static boolean HWR_LightTableMatches(const hwlighttable_t *table, const extracolormap_t *colormap, const lighttable_t *source)
{
	if (table->colormap != colormap || table->source != source)
		return false;
	if (colormap == NULL)
		return true;
	// A colormap can be changed in place
	return table->rgba == colormap->rgba && table->fadergba == colormap->fadergba
		&& table->fadestart == colormap->fadestart && table->fadeend == colormap->fadeend && table->flags == colormap->flags;
}

static void HWR_ConvertLightTable(const lighttable_t *source, RGBA_t *hw_lighttable)
{
	size_t i;

	for (i = 0; i < 256 * LIGHTLEVELS; i++)
		hw_lighttable[i] = mapPalette[source[i]];
	for (i = 0; i < 256; i++)
		hw_lighttable[256 * LIGHTLEVELS + i] = mapPalette[colormaps[i]];
}

UINT32 HWR_GetLightTableID(extracolormap_t *colormap)
{
	static RGBA_t hw_lighttable[256 * (LIGHTLEVELS + 1)];
	const lighttable_t *source = (colormap && colormap->colormap) ? colormap->colormap : colormaps;
	hwlighttable_t *table;
	size_t i;

	if (!source || !HWD.pfnCreateLightTable)
		return 0;

	if (gl_lastlighttable < gl_numlighttables
		&& HWR_LightTableMatches(&gl_lighttables[gl_lastlighttable], colormap, source))
		return gl_lighttables[gl_lastlighttable].id;

	for (i = 0; i < gl_numlighttables; i++)
	{
		table = &gl_lighttables[i];

		if (table->colormap == colormap)
		{
			if (!HWR_LightTableMatches(table, colormap, source))
			{
				// Changed: update its texture
				HWR_ConvertLightTable(source, hw_lighttable);
				HWD.pfnUpdateLightTable(table->id, hw_lighttable);
				table->source = source;
				if (colormap)
				{
					table->rgba = colormap->rgba;
					table->fadergba = colormap->fadergba;
					table->fadestart = colormap->fadestart;
					table->fadeend = colormap->fadeend;
					table->flags = colormap->flags;
				}
			}
			gl_lastlighttable = i;
			return table->id;
		}
	}

	if (gl_numlighttables == gl_maxlighttables)
	{
		gl_maxlighttables = gl_maxlighttables ? gl_maxlighttables * 2 : 64;
		gl_lighttables = Z_Realloc(gl_lighttables, gl_maxlighttables * sizeof(*gl_lighttables), PU_STATIC, NULL);
	}

	table = &gl_lighttables[gl_numlighttables];
	memset(table, 0, sizeof(*table));
	table->colormap = colormap;
	table->source = source;
	if (colormap)
	{
		table->rgba = colormap->rgba;
		table->fadergba = colormap->fadergba;
		table->fadestart = colormap->fadestart;
		table->fadeend = colormap->fadeend;
		table->flags = colormap->flags;
	}

	HWR_ConvertLightTable(source, hw_lighttable);
	table->id = HWD.pfnCreateLightTable(hw_lighttable);

	gl_lastlighttable = gl_numlighttables++;
	return table->id;
}

// [ZE]: Forgets the light tables, whose ids become invalid. Call when colormaps are freed or the palette changes.
void HWR_ClearLightTables(void)
{
	gl_numlighttables = 0;
	gl_lastlighttable = 0;

	if (vid.glstate == VID_GL_LIBRARY_LOADED && HWD.pfnClearLightTables)
		HWD.pfnClearLightTables();
}

// --------------------------------------------------------------------------
// Make sure texture is downloaded and set it as the source
// --------------------------------------------------------------------------
GLMapTexture_t *HWR_GetTexture(INT32 tex, INT32 basetex)
{
	GLMapTexture_t *grtex;
#ifdef PARANOIA
	if ((unsigned)tex >= gl_numtextures)
		I_Error("HWR_GetTexture: tex >= numtextures\n");
#endif

	// Every texture in memory, stored in the
	// hardware renderer's bit depth format. Wow!
	grtex = &gl_textures[tex];

	// [ZE]: Whether the GPU had the texture before this call. Pixels are only locked (PU_HWRCACHE) by the call that
	// makes them, and every such call ends by unlocking them, so on a texture the GPU already has, the data is NULL
	// or already PU_HWRCACHE_UNLOCKED, and unlocking it again would only store the tag it has. This and the other
	// functions below skip that store then, which was a call and a write to a cold memory block per texture drawn.
	const boolean resident = grtex->mipmap.downloaded != 0;

	// Generate texture if missing from the cache
	if (!grtex->mipmap.data && !grtex->mipmap.downloaded)
		HWR_GenerateTexture(grtex, tex, !R_TextureCanRemap(basetex));

	// [ZE]: A texture can also be another's brightmap, which left TF_BRIGHTMAP set for good: the fullbright
	// palette textures (~B000 to ~B255) all use ~000. HWR_SetCurrentTexture and the driver go by the flag, so
	// as a surface's own texture it then bound as a brightmap and the surface kept whatever texture came before
	grtex->mipmap.flags &= ~TF_BRIGHTMAP;

	// If hardware does not have the texture, then call pfnSetTexture to upload it
	if (!grtex->mipmap.downloaded)
		HWD.pfnSetTexture(&grtex->mipmap);
	HWR_SetCurrentTexture(&grtex->mipmap);
// [ZE]: Tell the surface probe which texture is being drawn.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
		VibeRant_SurfaceProbeTexture(textures[tex]->name);
#endif

	// The system-memory data can be purged now.
	if (!resident) // [ZE]: see above
		Z_ChangeTag(grtex->mipmap.data, PU_HWRCACHE_UNLOCKED);

	if (R_GetTextureBrightmap(tex))
	{
		GLMapTexture_t *grtexbright;

		// Every texture in memory, stored in the
		// hardware renderer's bit depth format. Wow!
		grtexbright = &gl_textures[R_GetTextureBrightmap(tex)];
		const boolean brightresident = grtexbright->mipmap.downloaded != 0; // [ZE]: see above

		// Generate texture if missing from the cache
		if (!grtexbright->mipmap.data && !grtexbright->mipmap.downloaded)
			HWR_GenerateTexture(grtexbright, R_GetTextureBrightmap(tex), true);

		grtexbright->mipmap.flags |= TF_BRIGHTMAP;

		// If hardware does not have the texture, then call pfnSetTexture to upload it
		if (!grtexbright->mipmap.downloaded)
			HWD.pfnSetTexture(&grtexbright->mipmap);
		HWR_SetCurrentTexture(&grtexbright->mipmap);

		// The system-memory data can be purged now.
		if (!brightresident) // [ZE]: see above
			Z_ChangeTag(grtexbright->mipmap.data, PU_HWRCACHE_UNLOCKED);
	}

	return grtex;
}

static void HWR_CacheFlat(GLMipmap_t *grMipmap, lumpnum_t flatlumpnum)
{
	UINT8 *flat;
	size_t steppy;
	size_t size, pflatsize;


	// setup the texture info
	grMipmap->format = GL_TEXFMT_P_8;
	grMipmap->flags = TF_WRAPXY|TF_CHROMAKEYED;

	size = W_LumpLength(flatlumpnum);

	switch (size)
	{
		case 4194304: // 2048x2048 lump
			pflatsize = 2048;
			break;
		case 1048576: // 1024x1024 lump
			pflatsize = 1024;
			break;
		case 262144:// 512x512 lump
			pflatsize = 512;
			break;
		case 65536: // 256x256 lump
			pflatsize = 256;
			break;
		case 16384: // 128x128 lump
			pflatsize = 128;
			break;
		case 1024: // 32x32 lump
			pflatsize = 32;
			break;
		default: // 64x64 lump
			pflatsize = 64;
			break;
	}

	grMipmap->width  = (UINT16)pflatsize;
	grMipmap->height = (UINT16)pflatsize;

	// the flat raw data needn't be converted with palettized textures
	W_ReadLump(flatlumpnum, Z_Malloc(W_LumpLength(flatlumpnum),
		PU_HWRCACHE, &grMipmap->data));

	flat = grMipmap->data;
	for (steppy = 0; steppy < size; steppy++)
		if (flat[steppy] != HWR_PATCHES_CHROMAKEY_COLORINDEX)
			flat[steppy] = grMipmap->colormap->source[flat[steppy]];
}

static void HWR_CacheTextureAsFlat(GLMipmap_t *grMipmap, INT32 texturenum, boolean noencoremap)
{
	UINT8 *flat;
	UINT8 *converted;
	size_t size;
	size_t i;
	UINT8 *colormap = colormaps;

	if (!noencoremap && encoremap)
	{
		colormap += COLORMAP_REMAPOFFSET;
	}

	// setup the texture info
	grMipmap->format = GL_TEXFMT_P_8;
	grMipmap->flags = TF_WRAPXY|TF_CHROMAKEYED;

	grMipmap->width  = (UINT16)textures[texturenum]->width;
	grMipmap->height = (UINT16)textures[texturenum]->height;
	size = (grMipmap->width * grMipmap->height);

	flat = Z_Malloc(size, PU_HWRCACHE, &grMipmap->data);
	converted = (UINT8 *)Picture_TextureToFlat(texturenum);
	for (i = 0; i < size; i++)
	{
		flat[i] = colormap[converted[i]];
	}
	Z_Free(converted);
}

// Download a Doom 'flat' to the hardware cache and make it ready for use
void HWR_GetRawFlat(lumpnum_t flatlumpnum, boolean noencoremap)
{
	GLMipmap_t *grmip;
	patch_t *patch;

	UINT8 *colormap = colormaps;

	if (flatlumpnum == LUMPERROR)
		return;

	patch = HWR_GetCachedGLPatch(flatlumpnum);
	grmip = ((GLPatch_t *)Patch_AllocateHardwarePatch(patch))->mipmap;

	if (!grmip->colormap)
	{
		if (!noencoremap && encoremap)
			colormap += COLORMAP_REMAPOFFSET;

		grmip->colormap = Z_Calloc(sizeof(*grmip->colormap), PU_HWRPATCHCOLMIPMAP, NULL);
		grmip->colormap->source = colormap;
		M_Memcpy(grmip->colormap->data, colormap, 256 * sizeof(UINT8));
	}

	const boolean resident = grmip->downloaded != 0; // [ZE]: see HWR_GetTexture

	if (!grmip->downloaded && !grmip->data)
	{
		HWR_CacheFlat(grmip, flatlumpnum);
	}

	// If hardware does not have the texture, then call pfnSetTexture to upload it
	if (!grmip->downloaded)
		HWD.pfnSetTexture(grmip);
	HWR_SetCurrentTexture(grmip);

	// The system-memory data can be purged now.
	if (!resident) // [ZE]: see HWR_GetTexture
		Z_ChangeTag(grmip->data, PU_HWRCACHE_UNLOCKED);
}

void HWR_GetLevelFlat(levelflat_t *levelflat, boolean noencoremap)
{
	// Who knows?
	if (levelflat == NULL)
		return;

	if (levelflat->type == LEVELFLAT_FLAT)
		HWR_GetRawFlat(levelflat->u.flat.lumpnum, noencoremap);
	else if (levelflat->type == LEVELFLAT_TEXTURE)
	{
		GLMapTexture_t *grtex;
		INT32 texturenum = levelflat->u.texture.num;
#ifdef PARANOIA
		if ((unsigned)texturenum >= gl_numtextures)
			I_Error("HWR_GetLevelFlat: texturenum >= numtextures");
#endif

		// Who knows?
		if (texturenum == 0 || texturenum == -1)
			return;

		// Every texture in memory, stored as a 8-bit flat. Wow!
		grtex = &gl_flats[texturenum];
		const boolean resident = grtex->mipmap.downloaded != 0; // [ZE]: see HWR_GetTexture

		// Generate flat if missing from the cache
		if (!grtex->mipmap.data && !grtex->mipmap.downloaded)
		{
			HWR_CacheTextureAsFlat(&grtex->mipmap, texturenum, noencoremap);
		}

		grtex->mipmap.flags &= ~TF_BRIGHTMAP; // [ZE]: as in HWR_GetTexture

		// If hardware does not have the texture, then call pfnSetTexture to upload it
		if (!grtex->mipmap.downloaded)
			HWD.pfnSetTexture(&grtex->mipmap);
		HWR_SetCurrentTexture(&grtex->mipmap);

		// The system-memory data can be purged now.
		if (!resident) // [ZE]: see HWR_GetTexture
			Z_ChangeTag(grtex->mipmap.data, PU_HWRCACHE_UNLOCKED);

		if ((texturenum = R_GetTextureBrightmap(texturenum)))
		{
			// Every texture in memory, stored as a 8-bit flat. Wow!
			grtex = &gl_flats[texturenum];
			const boolean brightresident = grtex->mipmap.downloaded != 0; // [ZE]: see HWR_GetTexture

			// Generate flat if missing from the cache
			if (!grtex->mipmap.data && !grtex->mipmap.downloaded)
				HWR_CacheTextureAsFlat(&grtex->mipmap, texturenum, true);

			grtex->mipmap.flags |= TF_BRIGHTMAP;

			// If hardware does not have the texture, then call pfnSetTexture to upload it
			if (!grtex->mipmap.downloaded)
				HWD.pfnSetTexture(&grtex->mipmap);
			HWR_SetCurrentTexture(&grtex->mipmap);

			// The system-memory data can be purged now.
			if (!brightresident) // [ZE]: see HWR_GetTexture
				Z_ChangeTag(grtex->mipmap.data, PU_HWRCACHE_UNLOCKED);
		}
	}
	else if (levelflat->type == LEVELFLAT_PATCH)
	{
		patch_t *patch = W_CachePatchNum(levelflat->u.flat.lumpnum, PU_CACHE);
		levelflat->width = (UINT16)(patch->width);
		levelflat->height = (UINT16)(patch->height);
		HWR_GetPatch(patch);
	}
#ifndef NO_PNG_LUMPS
	else if (levelflat->type == LEVELFLAT_PNG)
	{
		GLMipmap_t *mipmap = levelflat->mipmap;

		// Cache the picture.
		if (!levelflat->mippic)
		{
			INT32 pngwidth = 0, pngheight = 0;
			void *pic = Picture_PNGConvert(W_CacheLumpNum(levelflat->u.flat.lumpnum, PU_CACHE), PICFMT_FLAT, &pngwidth, &pngheight, NULL, NULL, W_LumpLength(levelflat->u.flat.lumpnum), NULL, 0);

			Z_ChangeTag(pic, PU_LEVEL);
			Z_SetUser(pic, &levelflat->mippic);

			levelflat->width = (UINT16)pngwidth;
			levelflat->height = (UINT16)pngheight;
		}

		// Make the mipmap.
		if (mipmap == NULL)
		{
			mipmap = Z_Calloc(sizeof(GLMipmap_t), PU_STATIC, NULL);
			mipmap->format = GL_TEXFMT_P_8;
			mipmap->flags = TF_WRAPXY|TF_CHROMAKEYED;
			levelflat->mipmap = mipmap;
		}

		if (!mipmap->data && !mipmap->downloaded)
		{
			UINT8 *flat;
			size_t size;

			if (levelflat->mippic == NULL)
				I_Error("HWR_GetLevelFlat: levelflat->mippic == NULL");

			mipmap->width = levelflat->width;
			mipmap->height = levelflat->height;

			size = (mipmap->width * mipmap->height);
			flat = Z_Malloc(size, PU_LEVEL, &mipmap->data);
			M_Memcpy(flat, levelflat->mippic, size);
		}

		// Tell the hardware driver to bind the current texture to the flat's mipmap
		HWR_SetCurrentTexture(mipmap);
	}
#endif
	else // set no texture
		HWR_SetCurrentTexture(NULL);
// [ZE]: As above, for a flat.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
		VibeRant_SurfaceProbeTexture(levelflat->type == LEVELFLAT_TEXTURE
			? textures[levelflat->u.texture.num]->name : levelflat->name);
#endif
}

// --------------------+
// HWR_LoadPatchMipmap : Generates a patch into a mipmap, usually the mipmap inside the patch itself
// --------------------+
static void HWR_LoadPatchMipmap(patch_t *patch, GLMipmap_t *grMipmap)
{
	GLPatch_t *grPatch = patch->hardware;
	const boolean resident = grMipmap->downloaded != 0; // [ZE]: see HWR_GetTexture
	if (!grMipmap->downloaded && !grMipmap->data)
		HWR_MakePatch(patch, grPatch, grMipmap, true);

	grMipmap->flags &= ~TF_BRIGHTMAP; // [ZE]: as in HWR_GetTexture, for a patch HWR_GetSpriteBrightmap used

	// If hardware does not have the texture, then call pfnSetTexture to upload it
	if (!grMipmap->downloaded)
		HWD.pfnSetTexture(grMipmap);
	HWR_SetCurrentTexture(grMipmap);

	// The system-memory data can be purged now.
	if (!resident) // [ZE]: see HWR_GetTexture
		Z_ChangeTag(grMipmap->data, PU_HWRCACHE_UNLOCKED);
}

// ----------------------+
// HWR_UpdatePatchMipmap : Updates a mipmap.
// ----------------------+
static void HWR_UpdatePatchMipmap(patch_t *patch, GLMipmap_t *grMipmap)
{
	GLPatch_t *grPatch = patch->hardware;
	HWR_MakePatch(patch, grPatch, grMipmap, true);

	// If hardware does not have the texture, then call pfnSetTexture to upload it
	// If it does have the texture, then call pfnUpdateTexture to update it
	if (!grMipmap->downloaded)
		HWD.pfnSetTexture(grMipmap);
	else
		HWD.pfnUpdateTexture(grMipmap);
	HWR_SetCurrentTexture(grMipmap);

	// The system-memory data can be purged now.
	Z_ChangeTag(grMipmap->data, PU_HWRCACHE_UNLOCKED);
}

// -----------------+
// HWR_GetPatch     : Downloads a patch to the hardware cache and make it ready for use
// -----------------+
void HWR_GetPatch(patch_t *patch)
{
	if (!patch->hardware)
		Patch_CreateGL(patch);
	HWR_LoadPatchMipmap(patch, ((GLPatch_t *)patch->hardware)->mipmap);
}

// [ZE]: Applies a sprite's brightmap in Legacy GL, which uses the base mipmap so the brightmap isn't color translated.
// Sprite brightmaps use the base mipmap, without color translation.
void HWR_GetSpriteBrightmap(patch_t *patch)
{
	GLPatch_t *grPatch;
	GLMipmap_t *grMipmap;

	if (!patch->hardware)
		Patch_CreateGL(patch);
	grPatch = patch->hardware;
	grMipmap = grPatch->mipmap;
	const boolean resident = grMipmap->downloaded != 0; // [ZE]: see HWR_GetTexture
	if (!grMipmap->downloaded && !grMipmap->data)
		HWR_MakePatch(patch, grPatch, grMipmap, true);

	// HWR_MakePatch clears flags on initial allocation. Set this after it,
	// on every path, so both the first upload and later binds select unit 1.
	grMipmap->flags |= TF_BRIGHTMAP;
	if (!grMipmap->downloaded)
		HWD.pfnSetTexture(grMipmap);
	HWR_SetCurrentTexture(grMipmap);
	if (!resident) // [ZE]: see HWR_GetTexture
		Z_ChangeTag(grMipmap->data, PU_HWRCACHE_UNLOCKED);
}

// [ZE]: A mipmap made with a colormap keeps a copy of the colormap's bytes (GLColormap_t.data), and compares the
// colormap's bytes to the copy on every draw (memcmp of 256 bytes), because a colormap's pointer says nothing about
// its bytes: the same address holds other bytes after a colormap is freed and another made, or after its owner
// changes them. For the colormaps below, the bytes provably cannot change while this returns something else than 0,
// so a mipmap whose copy was made then needs no comparison, and the copy is what it would have found:
// - Cached translation colormaps (R_GetTranslationColormap with GTC_CACHE, which most colormaps drawn are): their
//   generation, r_translation_colormap_generation, rises before their bytes are rebuilt in place and before the
//   colormaps are freed. Nothing else writes to them, and the cache doesn't free or replace a colormap otherwise.
// - The string colormaps (V_GetStringColormap, 15 colormaps in the block at purplemap), which console.c fills
//   once at startup and nothing writes or frees afterward.
// - A colormap the caller says never changes and is never freed (HWR_GetMappedPatchImmutable).
// Any other colormap, such as a scratch buffer or a translation colormap made without the cache, has no generation
// (0), and is compared every time. The comparison also stays whenever a generation doesn't match.
UINT32 HWR_ColormapGeneration(const UINT8 *colormap, boolean immutable)
{
	if (immutable)
		return HWR_COLORMAP_IMMUTABLE;

	if (purplemap && (uintptr_t)colormap >= (uintptr_t)purplemap && (uintptr_t)colormap < (uintptr_t)purplemap + 15 * 256)
		return HWR_COLORMAP_IMMUTABLE;

	return R_TranslationColormapGeneration(colormap);
}

// [ZE]: Whether colormap's bytes are still those of its copy, as far as its generation can say. When this is false,
// the copy has to be compared.
boolean HWR_ColormapUnchanged(const GLColormap_t *colormap)
{
	return colormap->generation == HWR_COLORMAP_IMMUTABLE
		|| (colormap->generation != 0 && colormap->generation == r_translation_colormap_generation);
}

// -------------------+
// HWR_GetMappedPatch : Same as HWR_GetPatch for sprite color
// -------------------+
// [ZE]: What upstream's HWR_GetMappedPatch did with the mipmap it found for the colormap: load it, or update it when the
// colormap's bytes differ from its copy. HWR_GetMappedPatchWith runs it for a mipmap from the lookup table and for one
// from the list.
static void HWR_UseMappedMipmap(patch_t *patch, GLMipmap_t *grMipmap, const UINT8 *colormap, boolean immutable)
{
	// [ZE]: A colormap that cannot have changed needs no comparison (see HWR_ColormapGeneration).
	if (HWR_ColormapUnchanged(grMipmap->colormap))
		HWR_LoadPatchMipmap(patch, grMipmap);
	else if (memcmp(grMipmap->colormap->data, colormap, 256 * sizeof(UINT8)))
	{
		M_Memcpy(grMipmap->colormap->data, colormap, 256 * sizeof(UINT8));
		// [ZE]: The copy has the colormap's new bytes, so it gets the generation they have.
		grMipmap->colormap->generation = HWR_ColormapGeneration(colormap, immutable);
		HWR_UpdatePatchMipmap(patch, grMipmap);
	}
	else
	{
		// [ZE]: The copy is still right, so it is right for the new generation too, if it has one
		if (grMipmap->colormap->generation || immutable)
			grMipmap->colormap->generation = HWR_ColormapGeneration(colormap, immutable);
		HWR_LoadPatchMipmap(patch, grMipmap);
		// [ZE]: This is upstream's else branch, which now also moves the copy to the current generation.
	}
}

// [ZE]: HWR_GetMappedPatch, with whether the caller says the colormap never changes (HWR_GetMappedPatchImmutable)
static void HWR_GetMappedPatchWith(patch_t *patch, const UINT8 *colormap, boolean immutable)
{
	GLPatch_t *grPatch;
	GLMipmap_t *grMipmap, *newMipmap;
	GLMipmap_t *previous; // [ZE]: the mipmap before grMipmap in the list
	HWR_MappedPatchCacheSlot *slot; // [ZE]: where the lookup table keeps this patch and colormap

	if (!patch->hardware)
		Patch_CreateGL(patch);
	grPatch = patch->hardware;

	// Blatant hack for encore colormapping aside...
	if (colormap == colormaps || colormap == NULL || colormap == (const UINT8*)(COLORMAP_REMAPOFFSET))
	{
		// Load the default (green) color in hardware cache
		HWR_GetPatch(patch);
		return;
	}

	// [ZE]: The mipmap this patch and colormap had last time (see the lookup table's comment), without the walk below.
	slot = &hwr_mapped_patch_cache[HWR_MappedPatchCacheIndex(grPatch, colormap)];
	if (slot->patch == grPatch && slot->colormap == colormap)
	{
		HWR_UseMappedMipmap(patch, slot->mipmap, colormap, immutable);
		return;
	}

	// search for the mipmap
	// skip the first (no colormap translated)
	// [ZE]: previous is the mipmap before grMipmap, to move grMipmap to the front below
	previous = grPatch->mipmap;
	for (grMipmap = grPatch->mipmap; grMipmap->nextcolormap; )
	{
		previous = grMipmap; // [ZE]: see above
		grMipmap = grMipmap->nextcolormap;
		if (grMipmap->colormap && grMipmap->colormap->source == colormap)
		{
			// [ZE]: Moves the mipmap to the front of the list, so the colormap a patch is drawn with again and again
			// (a player's color, a HUD color) is found at once. The list has one mipmap for each colormap (this
			// function only makes one after finding none), so the order only decides how soon each is found.
			if (previous != grPatch->mipmap)
			{
				previous->nextcolormap = grMipmap->nextcolormap; // [ZE]: see above
				grMipmap->nextcolormap = grPatch->mipmap->nextcolormap;
				grPatch->mipmap->nextcolormap = grMipmap;
			}

			// [ZE]: The table gives the next draw with this patch and colormap this mipmap.
			slot->patch = grPatch;
			slot->colormap = colormap;
			slot->mipmap = grMipmap;
			hwr_mapped_patch_cache_dirty = true;

			HWR_UseMappedMipmap(patch, grMipmap, colormap, immutable);
			return;
		}
	}
	// not found, create it!
	// If we are here, the sprite with the current colormap is not already in hardware memory

	//BP: WARNING: don't free it manually without clearing the cache of harware renderer
	//              (it have a liste of mipmap)
	//    this malloc is cleared in HWR_FreeColormapCache
	//    (...) unfortunately z_malloc fragment alot the memory :(so malloc is better
	newMipmap = calloc(1, sizeof (*newMipmap));
	if (newMipmap == NULL)
		I_Error("%s: Out of memory", "HWR_GetMappedPatch");
	grMipmap->nextcolormap = newMipmap;

	newMipmap->colormap = Z_Calloc(sizeof(*newMipmap->colormap), PU_HWRPATCHCOLMIPMAP, NULL);
	newMipmap->colormap->source = colormap;
	M_Memcpy(newMipmap->colormap->data, colormap, 256 * sizeof(UINT8));
	newMipmap->colormap->generation = HWR_ColormapGeneration(colormap, immutable); // [ZE]: after the copy

	// [ZE]: The new mipmap is now in the list, so the table may point to it.
	slot->patch = grPatch;
	slot->colormap = colormap;
	slot->mipmap = newMipmap;
	hwr_mapped_patch_cache_dirty = true;

	HWR_LoadPatchMipmap(patch, newMipmap);
}

void HWR_GetMappedPatch(patch_t *patch, const UINT8 *colormap)
{
	HWR_GetMappedPatchWith(patch, colormap, false);
}

// [ZE]: As HWR_GetMappedPatch, for a colormap that the caller knows never changes and is never freed.
void HWR_GetMappedPatchImmutable(patch_t *patch, const UINT8 *colormap)
{
	HWR_GetMappedPatchWith(patch, colormap, true);
}

void HWR_UnlockCachedPatch(GLPatch_t *gpatch)
{
	if (!gpatch)
		return;

	// [ZE]: A patch the GPU has is already unlocked, as in HWR_GetTexture. A patch's pixels are only locked while it is made.
	if (gpatch->mipmap->downloaded)
		return;

	Z_ChangeTag(gpatch->mipmap->data, PU_HWRCACHE_UNLOCKED);
}

// [ZE]: Pictures can now be raw grayscale or RGB24 too, so this table gives each mode's source bytes per pixel, apart from the GPU format.
// Source pixels and GPU pixels can have different widths (RGB becomes RGBA).
static const INT32 picmode2bpp[] = {1, 1, 2, 3, 4};
static const GLTextureFormat_t picmode2GR[] =
{
	// [ZE]: Grayscale and RGB24 pictures are expanded to RGBA, since the driver has no formats for them.
	GL_TEXFMT_P_8,
	GL_TEXFMT_RGBA, // opaque grayscale
	GL_TEXFMT_ALPHA_INTENSITY_88,
	GL_TEXFMT_RGBA, // opaque RGB
	GL_TEXFMT_RGBA,
};

static void HWR_DrawPicInCache(UINT8 *block, INT32 pblockwidth, INT32 pblockheight,
	INT32 blockmodulo, pic_t *pic, INT32 bpp)
{
	// [ZE]: Rewritten to sample the picture with exact integer math and to support grayscale and RGB24 pictures.
	INT32 x, y;
	const INT32 width = SHORT(pic->width), height = SHORT(pic->height);
	const INT32 picbpp = picmode2bpp[pic->mode];

	// [ZE]: The row loop now computes its source row from the pixel center, instead of stepping a fixed point position.
	for (y = 0; y < pblockheight; y++)
	{
		// [ZE]: The source row is computed per row instead of stepped.
		const INT32 sy = (INT32)(((INT64)y * 2 + 1) * height / ((INT64)pblockheight * 2));
		UINT8 *dest = block + (size_t)y * blockmodulo;
		for (x = 0; x < pblockwidth; x++, dest += bpp)
		{
			// [ZE]: The source column is computed per pixel instead of stepped.
			const INT32 sx = (INT32)(((INT64)x * 2 + 1) * width / ((INT64)pblockwidth * 2));
			const UINT8 *src = pic->data + ((size_t)sy * width + sx) * picbpp;
			switch (pic->mode)
			// [ZE]: Each source mode now writes straight to the destination format, including the new grayscale and RGB24 modes.
			{
				case PALETTE:
					if (bpp <= 2)
					{
						dest[0] = src[0];
						if (bpp == 2) dest[1] = 255;
					}
					else
					{
						const RGBA_t col = HWR_GetColor(src[0]);
						memcpy(dest, &col, bpp);
					}
					break;
				// [ZE]: Opaque grayscale is expanded to RGBA.
				case INTENSITY:
					dest[0] = dest[1] = dest[2] = src[0];
					dest[3] = 255;
					break;
				// [ZE]: Grayscale with alpha is copied as is.
				case INTENSITY_ALPHA:
					memcpy(dest, src, 2);
					break;
				// [ZE]: Opaque RGB24 is expanded to RGBA.
				case RGB24:
					memcpy(dest, src, 3);
					dest[3] = 255;
					break;
				case RGBA32:
					memcpy(dest, src, 4);
					break;
			// [ZE]: Upstream stepped the source column here, but it is now computed per pixel.
			}
		// [ZE]: Upstream stepped the source row here, but it is now computed per row.
		}
	}
}

// -----------------+
// HWR_GetPic       : Download a Doom pic (raw row encoded with no 'holes')
// Returns          :
// -----------------+
patch_t *HWR_GetPic(lumpnum_t lumpnum)
{
	patch_t *patch = HWR_GetCachedGLPatch(lumpnum);
	GLPatch_t *grPatch = (GLPatch_t *)(patch->hardware);

	if (!grPatch->mipmap->downloaded && !grPatch->mipmap->data)
	{
		pic_t *pic;
		UINT8 *block;
		size_t len;

		// [ZE]: Checks the picture's size before reading it, so a truncated lump is an error and not an overread.
		len = W_LumpLength(lumpnum);
		if (len < sizeof(pic_t))
			I_Error("HWR_GetPic: truncated picture header");
		pic = (pic_t *)W_CacheLumpNum(lumpnum, PU_CACHE);
		patch->width = SHORT(pic->width);
		patch->height = SHORT(pic->height);
		// [ZE]: Rejects unknown picture modes and sizes, and sizes the picture from its source bytes per pixel.
		if (pic->mode > RGBA32 || patch->width <= 0 || patch->height <= 0)
			I_Error("HWR_GetPic: invalid picture mode or dimensions");
		len = (size_t)patch->width * patch->height * picmode2bpp[pic->mode];
		if (len > W_LumpLength(lumpnum) - sizeof(pic_t))
			I_Error("HWR_GetPic: truncated picture pixels");

		grPatch->mipmap->width = (UINT16)patch->width;
		grPatch->mipmap->height = (UINT16)patch->height;

		if (pic->mode == PALETTE)
			// [ZE]: Casts to the enum type, so the build doesn't warn.
			grPatch->mipmap->format = (GLTextureFormat_t)textureformat; // can be set by driver
		else
			grPatch->mipmap->format = picmode2GR[pic->mode];

		Z_Free(grPatch->mipmap->data);

		// allocate block
		block = MakeBlock(grPatch->mipmap);

		if (patch->width  == SHORT(pic->width) &&
			patch->height == SHORT(pic->height) &&
			// [ZE]: Compares against the picture's source bytes per pixel, since the GPU format can be wider.
			format2bpp(grPatch->mipmap->format) == picmode2bpp[pic->mode])
		{
			// no conversion needed
			M_Memcpy(grPatch->mipmap->data, pic->data,len);
		}
		else
			HWR_DrawPicInCache(block, SHORT(pic->width), SHORT(pic->height),
			                   SHORT(pic->width)*format2bpp(grPatch->mipmap->format),
			                   pic,
			                   format2bpp(grPatch->mipmap->format));

		Z_Unlock(pic);
		Z_ChangeTag(block, PU_HWRCACHE_UNLOCKED);

		grPatch->mipmap->flags = 0;
		grPatch->max_s = grPatch->max_t = 1.0f;
	}
	HWD.pfnSetTexture(grPatch->mipmap);
	//CONS_Debug(DBG_RENDER, "picloaded at %x as texture %d\n",grPatch->mipmap->data, grPatch->mipmap->downloaded);

	return patch;
}

patch_t *HWR_GetCachedGLPatchPwad(UINT16 wadnum, UINT16 lumpnum)
{
	lumpcache_t *lumpcache = wadfiles[wadnum]->patchcache;
	if (!lumpcache[lumpnum])
	{
		void *ptr = Z_Calloc(sizeof(patch_t), PU_PATCH, &lumpcache[lumpnum]);
		Patch_Create(NULL, 0, ptr);
		Patch_AllocateHardwarePatch(ptr);
	}
	return (patch_t *)(lumpcache[lumpnum]);
}

patch_t *HWR_GetCachedGLPatch(lumpnum_t lumpnum)
{
	return HWR_GetCachedGLPatchPwad(WADFILENUM(lumpnum),LUMPNUM(lumpnum));
}

// Need to do this because they aren't powers of 2
static void HWR_DrawFadeMaskInCache(GLMipmap_t *mipmap, INT32 pblockwidth, INT32 pblockheight,
	lumpnum_t fademasklumpnum, UINT16 fmwidth, UINT16 fmheight)
{
	INT32 i,j;
	fixed_t posx, posy, stepx, stepy;
	UINT8 *block = mipmap->data; // places the data directly into here
	UINT8 *flat;
	UINT8 *dest, *src, texel;
	RGBA_t col;

	// Place the flats data into flat
	W_ReadLump(fademasklumpnum, Z_Malloc(W_LumpLength(fademasklumpnum),
		PU_HWRCACHE, &flat));

	stepy = ((INT32)fmheight<<FRACBITS)/pblockheight;
	stepx = ((INT32)fmwidth<<FRACBITS)/pblockwidth;
	posy = 0;
	for (j = 0; j < pblockheight; j++)
	{
		posx = 0;
		dest = &block[j*(mipmap->width)]; // 1bpp
		src = &flat[(posy>>FRACBITS)*SHORT(fmwidth)];
		for (i = 0; i < pblockwidth;i++)
		{
			// fademask bpp is always 1, and is used just for alpha
			texel = src[(posx)>>FRACBITS];
			// [ZE]: Looks up the color through the palette rendering aware HWR_GetColor.
			col = HWR_GetColor(texel);
			*dest = col.s.red; // take the red level of the colour and use it for alpha, as fademasks do

			dest++;
			posx += stepx;
		}
		posy += stepy;
	}

	Z_Free(flat);
}

static void HWR_CacheFadeMask(GLMipmap_t *grMipmap, lumpnum_t fademasklumpnum)
{
	size_t size;
	UINT16 fmheight = 0, fmwidth = 0;

	// setup the texture info
	grMipmap->format = GL_TEXFMT_ALPHA_8; // put the correct alpha levels straight in so I don't need to convert it later
	grMipmap->flags = 0;

	size = W_LumpLength(fademasklumpnum);

	switch (size)
	{
		// None of these are powers of 2, so I'll need to do what is done for textures and make them powers of 2 before they can be used
		case 256000: // 640x400
			fmwidth = 640;
			fmheight = 400;
			break;
		case 64000: // 320x200
			fmwidth = 320;
			fmheight = 200;
			break;
		case 16000: // 160x100
			fmwidth = 160;
			fmheight = 100;
			break;
		case 4000: // 80x50 (minimum)
			fmwidth = 80;
			fmheight = 50;
			break;
		default: // Bad lump
			CONS_Alert(CONS_WARNING, "Fade mask lump of incorrect size, ignored\n"); // I should avoid this by checking the lumpnum in HWR_RunWipe
			break;
	}

	// Thankfully, this will still work for this scenario
	grMipmap->width  = fmwidth;
	grMipmap->height = fmheight;

	MakeBlock(grMipmap);

	HWR_DrawFadeMaskInCache(grMipmap, fmwidth, fmheight, fademasklumpnum, fmwidth, fmheight);

	// I DO need to convert this because it isn't power of 2 and we need the alpha
}


void HWR_GetFadeMask(lumpnum_t fademasklumpnum)
{
	patch_t *patch = HWR_GetCachedGLPatch(fademasklumpnum);
	GLMipmap_t *grmip = ((GLPatch_t *)Patch_AllocateHardwarePatch(patch))->mipmap;
	if (!grmip->downloaded && !grmip->data)
		HWR_CacheFadeMask(grmip, fademasklumpnum);

	HWD.pfnSetTexture(grmip);

	// The system-memory data can be purged now.
	Z_ChangeTag(grmip->data, PU_HWRCACHE_UNLOCKED);
}

#endif //HWRENDER
