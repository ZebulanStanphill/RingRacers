// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// Copyright (C) 2025 by Kart Krew.
// Copyright (C) 2020 by Sonic Team Junior.
// Copyright (C) 2000 by DooM Legacy Team.
// Copyright (C) 1996 by id Software, Inc.
//
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file  r_state.h
/// \brief Refresh/render internal state variables (global)

#ifndef __R_STATE__
#define __R_STATE__

// Need data structure definitions.
#include "d_player.h"
#include "r_data.h"
#include "doomstat.h" // MAXSPLITSCREENPLAYERS

#ifdef __cplusplus
extern "C" {
#endif

//
// Refresh internal data structures, for rendering.
//

// needed for pre rendering (fracs)
struct sprcache_t
{
	fixed_t width;
	fixed_t offset;
	fixed_t topoffset;
	fixed_t height;
};

extern sprcache_t *spritecachedinfo;

extern lighttable_t *colormaps;
extern UINT8 *encoremap;
#ifdef HASINVERT
extern UINT8 invertmap[256];
#endif

#define LIGHTLEVELS 32
#define COLORMAP_SIZE (256*LIGHTLEVELS)
#define COLORMAP_REMAPOFFSET COLORMAP_SIZE

// Boom colormaps.
extern extracolormap_t *extra_colormaps;

// for global animation
extern INT32 *texturetranslation;

// for brightmaps
extern INT32 *texturebrightmaps;

// Sprites
extern size_t numspritelumps, max_spritelumps;

//
// Lookup tables for map data.
//
#define UDMF_CURRENT_VERSION (2)
extern boolean udmf;
extern INT32 udmf_version;

extern size_t numsprites;
extern spritedef_t *sprites;

extern size_t numvertexes;
extern vertex_t *vertexes;

extern size_t numsegs;
extern seg_t *segs;

extern size_t numsectors;
extern sector_t *sectors;
extern sector_t *spawnsectors;

extern size_t numsubsectors;
extern subsector_t *subsectors;

extern size_t numnodes;
extern node_t *nodes;
// [ZE]: Compact copy of nodes[] for R_PointInSubsector's walk, in the same zone tag. See node_walk_t.
extern node_walk_t *nodewalk;

// [ZE]: One entry of a subsector's sight line list (P_BuildSightLines): the line and the seg of one of its non-GL segs.
typedef struct
{
	UINT32 line; // seg->linedef - lines
	UINT32 seg;  // seg - segs
} sightline_t;

// [ZE]: The segs P_CrossSubsector checks, packed so it never reads a seg_t. Entry sightfirst[n] to sightfirst[n + 1] of
// sightlines[] belong to subsector n, in seg order. Both are NULL when the level couldn't be built this way; the loop then
// walks the segs as upstream does.
extern UINT32 *sightfirst;
extern sightline_t *sightlines;

extern size_t numlines;
extern line_t *lines;

// [ZE]: Sole storage for the bounding box and visit stamp for each live linedef.
typedef struct
{
	fixed_t bbox[4];
	size_t validcount;
} linecheck_t;
extern linecheck_t *linechecks;

// [ZE]: The bounds of the lines in each blockmap cell, in the order of the cell's blockmap list and four to a group, so a
// blockmap walk can test four lines against its box at once and read nothing else of a line it rejects. Built once per
// level by P_BuildLineCells, after the polyobjects exist, and only from lines no polyobject owns, whose bounds never change
// (nothing but a polyobject's own movement writes P_LineBox after the level is loaded). A cell that lists a polyobject
// line is marked eager and has no groups. Both pointers are NULL when no table was built.
typedef struct
{
	fixed_t box[4][4]; // box[BOXTOP..BOXRIGHT][lane]; a lane past the end of the cell's list is a box nothing overlaps
} linegroup_t;

typedef struct
{
	fixed_t bbox[4]; // the union of the bounds of every line in the cell; no walk box that misses it overlaps a line there
	UINT32 firstgroup; // linegroups[] index of the cell's first four entries
	UINT32 numlines; // entries in the cell's blockmap list, duplicates included
	UINT8 eager; // the cell lists a polyobject line, so a walk reads its lines' live bounds one by one
} linecell_t;

extern linecell_t *linecells;
extern linegroup_t *linegroups;

// [ZE]: The bounds of the lines in each sector's lines[] list, in the list's order, for P_SectorSlopeLineHeight. Built once
// per level by P_BuildSectorLineBoxes, after the polyobjects exist, and only for a sector whose lines no polyobject owns,
// whose bounds never change (nothing but a polyobject's own movement writes P_LineBox after the level is loaded); any
// other sector has box == NULL and is scanned line by line with live bounds. box holds four arrays of stride entries,
// 16-byte aligned, in the order top, bottom, left, right, with stride the line count rounded up to a multiple of four;
// the entries past the count are a box nothing overlaps. lines and count are what the sector held when the entry was
// built, and the entry is only used while the sector still does. sectorlineboxes is NULL when no table was built.
typedef struct
{
	fixed_t *box;
	line_t **lines;
	size_t count;
} sectorlinebox_t;
extern sectorlinebox_t *sectorlineboxes;

// [ZE]: Blockmap walks and all other linedef users read and write the same box.
FUNCINLINE static ATTRINLINE fixed_t *P_LineBox(const line_t *ld)
{
#ifdef PARANOIA
	// Check the address before subtracting pointers, which requires a shared array.
	const uintptr_t offset = (uintptr_t)ld - (uintptr_t)lines;
	if (!lines || !linechecks || offset % sizeof(*lines) || offset / sizeof(*lines) >= numlines)
		I_Error("P_LineBox: linedef is outside the live lines array");
#endif
	return linechecks[ld - lines].bbox;
}

extern line_t *spawnlines;

extern size_t numsides;
extern side_t *sides;
extern side_t *spawnsides;

//
// POV data.
//
extern fixed_t viewx, viewy, viewz;
extern angle_t viewangle, aimingangle, viewroll;
extern UINT8 viewssnum; // splitscreen view number
extern boolean viewsky, skyVisible;
extern boolean skyVisiblePerPlayer[MAXSPLITSCREENPLAYERS]; // saved values of skyVisible of each splitscreen player
extern sector_t *viewsector;
extern player_t *viewplayer;
extern mobj_t *r_viewmobj;

extern consvar_t cv_allowmlook;
extern consvar_t cv_maxportals;

extern angle_t clipangle[MAXSPLITSCREENPLAYERS];
extern angle_t doubleclipangle[MAXSPLITSCREENPLAYERS];

extern INT32 viewangletox[MAXSPLITSCREENPLAYERS][FINEANGLES/2];
extern angle_t xtoviewangle[MAXSPLITSCREENPLAYERS][MAXVIDWIDTH+1];

extern fixed_t rw_distance;
extern angle_t rw_normalangle;

// angle to line origin
extern angle_t rw_angle1;

#ifdef __cplusplus
} // extern "C"
#endif

#endif
