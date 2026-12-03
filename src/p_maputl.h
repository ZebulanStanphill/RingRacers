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
/// \file  p_maputl.h
/// \brief map utility functions

#ifndef __P_MAPUTL__
#define __P_MAPUTL__

#include "doomtype.h"
#include "r_defs.h"
#include "m_fixed.h"

#ifdef __cplusplus
extern "C" {
#endif

//
// P_MAPUTL
//
struct divline_t
{
	fixed_t x, y, dx, dy;
};

struct intercept_t
{
	fixed_t frac; // along trace line
	boolean isaline;
	union
	{
		mobj_t *thing;
		line_t *line;
	} d;
};

typedef boolean (*traverser_t)(intercept_t *in);

boolean P_PathTraverse(fixed_t px1, fixed_t py1, fixed_t px2, fixed_t py2,
	INT32 pflags, traverser_t ptrav);

#define P_AproxDistance(dx, dy) FixedHypot(dx, dy)
void P_ClosestPointOnLine(fixed_t x, fixed_t y, const line_t *line, vertex_t *result);
void P_ClosestPointOnLineWithinLine(fixed_t x, fixed_t y, line_t *line, vertex_t *result);
void P_ClosestPointOnLine3D(const vector3_t *p, const vector3_t *line, vector3_t *result);
INT32 P_PointOnLineSide(fixed_t x, fixed_t y, const line_t *line);
void P_MakeDivline(const line_t *li, divline_t *dl);
void P_CameraLineOpening(line_t *plinedef, opening_t *open);
fixed_t P_InterceptVector(const divline_t *v2, const divline_t *v1);
INT32 P_BoxOnLineSide(const fixed_t *tmbox, const line_t *ld);
line_t * P_FindNearestLine(const fixed_t x, const fixed_t y, const sector_t *, const INT32 special);
void P_UnsetPrecipThingPosition(precipmobj_t *thing);
void P_SetPrecipitationThingPosition(precipmobj_t *thing);
void P_CreatePrecipSecNodeList(precipmobj_t *thing, fixed_t x,fixed_t y);
void P_HitSpecialLines(mobj_t *thing, fixed_t x, fixed_t y, fixed_t momx, fixed_t momy);

boolean P_GetMidtextureTopBottom(line_t *linedef, fixed_t x, fixed_t y, fixed_t *return_top, fixed_t *return_bottom);

struct opening_t
{
	fixed_t ceiling, floor, range;
	fixed_t lowfloor, highceiling;
	pslope_t *floorslope, *ceilingslope;
	ffloor_t *floorrover, *ceilingrover;
	fixed_t ceilingstep, ceilingdrop;
	fixed_t floorstep, floordrop;
	INT32 ceilingpic, floorpic;
	UINT8 fofType; // LO_FOF_ types for forcing FOF collide
};

struct fofopening_t
{
	fixed_t ceiling;
	fixed_t floor;
	ffloor_t * ceilingrover;
	ffloor_t *   floorrover;
};

#define LO_FOF_ANY		(0)
#define LO_FOF_FLOORS	(1)
#define LO_FOF_CEILINGS	(2)

boolean P_FoFOpening(sector_t *sector, line_t *linedef, mobj_t *mobj, opening_t *open, fofopening_t *fofopen);
void P_LineOpening(line_t *plinedef, mobj_t *mobj, opening_t *open);

typedef enum
{
	BMIT_CONTINUE, // Continue blockmap search
	BMIT_STOP, // End blockmap search with success
	BMIT_ABORT // End blockmap search with failure
} BlockItReturn_t;

boolean P_BlockLinesIterator(INT32 x, INT32 y, BlockItReturn_t(*func)(line_t *));

// [ZE]: Walks that call a func on each line of several cells with one box, as repeated calls to P_BlockLinesIterator do,
// for a func that returns BMIT_CONTINUE without side effects when the line's box does not overlap bbox. The walk skips
// those calls without even stamping the line's validcount, and reads bbox again for each call because func may change it.
// mover is NULL, or the address of an object pointer that func reads through before its box test (g_tm.thing for
// PIT_CheckLine). While that pointer is NULL no call is skipped, so func runs, and faults, at the same line as it would in
// P_BlockLinesIterator: a script hook can clear g_tm.thing in the middle of a walk.
//
// Call P_BlockLinesBatchStart right after the validcount++ that starts the walk, and P_BlockLinesBatchCell for each cell,
// in the order P_BlockLinesIterator would be called for them, with no other walk between. The rejected lines' stamps are
// only left unset while nothing could tell: if func changes validcount, bbox, or the mover during the walk, or another
// block lines walk starts inside func, the stamps upstream would have set are made good before anything can read them
// (p_maputl.c, "Skipping stamps"). P_BlockLinesDepth counts the calls of func that are running; code that runs foreign
// code while it depends on validcount stamps (the Lua blockmap search) must count itself in it too.
#define BLOCKLINES_BATCHCELLS 16

typedef struct
{
	const fixed_t *bbox; // the box func tests, which func may change
	mobj_t *const *mover;
	fixed_t box[4]; // what *bbox was when the walk started
	size_t epoch; // what validcount was when the walk started
	UINT8 eager; // walk cell by cell as P_BlockLinesIterator does, stamping every line it reaches
	INT32 visited; // cells[] used
	INT32 cells[BLOCKLINES_BATCHCELLS]; // the cells walked, as y*bmapwidth + x
	INT32 counts[BLOCKLINES_BATCHCELLS]; // how many entries of each cell's list upstream's walk has reached
} blocklinesbatch_t;

extern size_t P_BlockLinesDepth;

void P_BlockLinesBatchStart(blocklinesbatch_t *batch, const fixed_t *bbox, mobj_t *const *mover);
boolean P_BlockLinesBatchCell(blocklinesbatch_t *batch, INT32 x, INT32 y, BlockItReturn_t (*func)(line_t *));

boolean P_BlockThingsIterator(INT32 x, INT32 y, BlockItReturn_t(*func)(mobj_t *));

#define PT_ADDLINES		(1)
#define PT_ADDTHINGS	(2)

extern divline_t g_trace;

// call your user function for each line of the blockmap in the
// bbox defined by the radius
//boolean P_RadiusLinesCheck(fixed_t radius, fixed_t x, fixed_t y,
//	boolean (*func)(line_t *));

#ifdef __cplusplus
} // extern "C"
#endif

#endif // __P_MAPUTL__
