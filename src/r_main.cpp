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
/// \file  r_main.c
/// \brief Rendering main loop and setup functions,
///        utility functions (BSP, geometry, trigonometry).
///        See tables.c, too.

#include <algorithm>

#include "doomdef.h"
// [UWP]: Trace header for per-frame view diagnostics.
#ifdef _UWP
#include "sdl/i_uwptrace.h"
#endif
#include "g_game.h"
#include "g_input.h"
#include "r_local.h"
#include "r_splats.h" // faB(21jan): testing
#include "r_sky.h"
#include "hu_stuff.h"
#include "st_stuff.h"
#include "p_local.h"
#include "keys.h"
#include "i_video.h"
#include "k_menu.h"
#include "am_map.h"
#include "d_main.h"
#include "v_video.h"
//#include "p_spec.h"
#include "p_setup.h"
#include "z_zone.h"
#include "m_random.h" // quake camera shake
#include "r_portal.h"
#include "r_main.h"
#include "i_system.h" // I_GetPreciseTime
#include "doomstat.h" // MAXSPLITSCREENPLAYERS
#include "r_fps.h" // Frame interpolation/uncapped
#include "core/thread_pool.h"
#include "m_misc.h"

#ifdef HWRENDER
#include "hardware/hw_main.h"
#endif

//profile stuff ---------------------------------------------------------
//#define TIMING
#ifdef TIMING
#include "p5prof.h"
INT64 mycount;
INT64 mytotal = 0;
//unsigned long  nombre = 100000;
#endif
//profile stuff ---------------------------------------------------------

extern "C" consvar_t cv_debugrender_visplanes;

// Fineangles in the SCREENWIDTH wide window.
#define FIELDOFVIEW 2048

// increment every time a check is made
size_t validcount = 1;

INT32 centerx, centery;

fixed_t centerxfrac, centeryfrac;
fixed_t projection[MAXSPLITSCREENPLAYERS];
fixed_t projectiony[MAXSPLITSCREENPLAYERS]; // aspect ratio
fixed_t fovtan[MAXSPLITSCREENPLAYERS]; // field of view
fixed_t g_fovcache[MAXSPLITSCREENPLAYERS];

// just for profiling purposes
size_t framecount;

size_t loopcount;

fixed_t viewx, viewy, viewz;
angle_t viewangle, aimingangle, viewroll;
UINT8 viewssnum;
fixed_t viewcos, viewsin;
sector_t *viewsector;
player_t *viewplayer;
mobj_t *r_viewmobj;

int r_splitscreen;

fixed_t rendertimefrac;
fixed_t rendertimefrac_unpaused;
fixed_t renderdeltatics;
boolean renderisnewtic;

//
// precalculated math tables
//
angle_t clipangle[MAXSPLITSCREENPLAYERS];
angle_t doubleclipangle[MAXSPLITSCREENPLAYERS];

// The viewangletox[viewangle + FINEANGLES/4] lookup
// maps the visible view angles to screen X coordinates,
// flattening the arc to a flat projection plane.
// There will be many angles mapped to the same X.
INT32 viewangletox[MAXSPLITSCREENPLAYERS][FINEANGLES/2];

// The xtoviewangleangle[] table maps a screen pixel
// to the lowest viewangle that maps back to x ranges
// from clipangle to -clipangle.
angle_t xtoviewangle[MAXSPLITSCREENPLAYERS][MAXVIDWIDTH+1];

lighttable_t *scalelight[LIGHTLEVELS][MAXLIGHTSCALE];
lighttable_t *scalelightfixed[MAXLIGHTSCALE];
lighttable_t *zlight[LIGHTLEVELS][MAXLIGHTZ];

// Hack to support extra boom colormaps.
extracolormap_t *extra_colormaps = NULL;

// Render stats
precise_t ps_prevframetime = 0;
precise_t ps_rendercalltime = 0;
precise_t ps_uitime = 0;
precise_t ps_swaptime = 0;

precise_t ps_bsptime = 0;

precise_t ps_sw_spritecliptime = 0;
precise_t ps_sw_portaltime = 0;
precise_t ps_sw_planetime = 0;
precise_t ps_sw_maskedtime = 0;

int ps_numbspcalls = 0;
int ps_numsprites = 0;
int ps_numdrawnodes = 0;
int ps_numpolyobjects = 0;

struct RenderStats g_renderstats;

void SplitScreen_OnChange(void)
{
	UINT8 i;

	/*
	local splitscreen is updated before you're in a game,
	so this is the first value for renderer splitscreen
	*/
	r_splitscreen = splitscreen;

	// recompute screen size
	R_ExecuteSetViewSize();

	if (!demo.playback)
	{
		for (i = 1; i < MAXSPLITSCREENPLAYERS; i++)
		{
			if (i > splitscreen)
				CL_RemoveSplitscreenPlayer(displayplayers[i]);
			else
				CL_AddSplitscreenPlayer();
		}

		if (server && !netgame)
			multiplayer = splitscreen;
	}
	else
	{
		for (i = 1; i < MAXSPLITSCREENPLAYERS; i++)
			displayplayers[i] = consoleplayer;

		for (i = 0; i < MAXPLAYERS; i++)
		{
			if (playeringame[i] && i != consoleplayer)
			{
				UINT8 j;
				for (j = 1; j < MAXSPLITSCREENPLAYERS; j++)
				{
					if (displayplayers[j] == consoleplayer)
					{
						displayplayers[j] = i;
						break;
					}
				}

				if (j == MAXSPLITSCREENPLAYERS)
					break;
			}
		}
	}
}
extern "C" void Fov_OnChange(void);
void Fov_OnChange(void)
{
	R_CheckFOV();
}

extern "C" void ChaseCam_OnChange(void);
void ChaseCam_OnChange(void)
{
	;
}

extern "C" void ChaseCam2_OnChange(void);
void ChaseCam2_OnChange(void)
{
	;
}

extern "C" void ChaseCam3_OnChange(void);
void ChaseCam3_OnChange(void)
{
	;
}

extern "C" void ChaseCam4_OnChange(void);
void ChaseCam4_OnChange(void)
{
	;
}

//
// R_PointOnSide
// Traverse BSP (sub) tree,
// check point against partition plane.
// Returns side 0 (front) or 1 (back).
//
// killough 5/2/98: reformatted
//
// [ZE]: The compact walk table's purpose is its size.
static_assert(sizeof(node_walk_t) == 20, "node_walk_t must stay compact");

// [ZE]: Upstream's R_PointOnSide, word for word, as a template over the node type, so that R_PointOnSide (node_t) and
// R_PointInSubsector's walk over nodewalk[] (node_walk_t) run the same code on the same values, and read them through a
// pointer as upstream did. (Passing the values as arguments let clang without -fwrapv compile the overflowing
// subtraction differently.)
template <typename Node>
static inline INT32 R_PointOnSideOf(fixed_t x, fixed_t y, const Node *node)
{
	if (!node->dx)
		return x <= node->x ? node->dy > 0 : node->dy < 0;

	if (!node->dy)
		return y <= node->y ? node->dx < 0 : node->dx > 0;

	x -= node->x;
	y -= node->y;

	// Try to quickly decide by looking at sign bits.
	// also use a mask to avoid branch prediction
	INT32 mask = (node->dy ^ node->dx ^ x ^ y) >> 31;
	return (mask & ((node->dy ^ x) < 0)) |  // (left is negative)
		(~mask & (FixedMul(y, node->dx>>FRACBITS) >= FixedMul(node->dy>>FRACBITS, x)));
}

INT32 R_PointOnSide(fixed_t x, fixed_t y, node_t *node)
{
	// [ZE]: Upstream's body is R_PointOnSideOf.
	return R_PointOnSideOf(x, y, node);
}

// killough 5/2/98: reformatted
INT32 R_PointOnSegSide(fixed_t x, fixed_t y, seg_t *line)
{
	fixed_t lx = line->v1->x;
	fixed_t ly = line->v1->y;
	fixed_t ldx = line->v2->x - lx;
	fixed_t ldy = line->v2->y - ly;

	if (!ldx)
		return x <= lx ? ldy > 0 : ldy < 0;

	if (!ldy)
		return y <= ly ? ldx < 0 : ldx > 0;

	x -= lx;
	y -= ly;

	// Try to quickly decide by looking at sign bits.
	if ((ldy ^ ldx ^ x ^ y) < 0)
		return (ldy ^ x) < 0;          // (left is negative)
	return FixedMul(y, ldx>>FRACBITS) >= FixedMul(ldy>>FRACBITS, x);
}

//
// R_PointToAngle
// To get a global angle from cartesian coordinates,
//  the coordinates are flipped until they are in
//  the first octant of the coordinate system, then
//  the y (<=x) is scaled and divided by x to get a
//  tangent (slope) value which is looked up in the
//  tantoangle[] table. The +1 size of tantoangle[]
//  is to handle the case when x==y without additional
//  checking.
//
// killough 5/2/98: reformatted, cleaned up

angle_t R_PointToAngle(fixed_t x, fixed_t y)
{
	return R_PointToAngle2(viewx, viewy, x, y);
}

// Similar to R_PointToAngle, but requires an additional player_t argument.
// If this player is a local displayplayer, this will base off the calculations off of their camera instead, otherwise use viewx/viewy as usual.
// Yes this is kinda ghetto.
angle_t R_PointToAnglePlayer(player_t *player, fixed_t x, fixed_t y)
{
	fixed_t refx = viewx, refy = viewy;
	camera_t *cam = NULL;
	UINT8 i;

	for (i = 0; i <= r_splitscreen; i++)
	{
		if (player == &players[displayplayers[i]])
		{
			cam = &camera[i];
			break;
		}
	}

	// use whatever cam we found's coordinates.
	if (cam != NULL)
	{
		refx = cam->x;
		refy = cam->y;

		// Bandaid for two very specific bugs that arise with chasecam off.
		// 1: Camera tilt from slopes wouldn't apply correctly in first person.
		// 2: Trick pies would appear strangely in first person.
		if (player->mo)
		{
			if ((!cam->chase) && player->mo->x == x && player->mo->y == y)
			{
				return player->mo->angle;
			}
		}
	}
	return R_PointToAngle2(refx, refy, x, y);
}

// This version uses 64-bit variables to avoid overflows with large values.
// Currently used only by OpenGL rendering.
angle_t R_PointToAngle64(INT64 x, INT64 y)
{
	return (y -= viewy, (x -= viewx) || y) ?
	x >= 0 ?
	y >= 0 ?
		(x > y) ? tantoangle[SlopeDivEx(y,x)] :                            // octant 0
		ANGLE_90-tantoangle[SlopeDivEx(x,y)] :                               // octant 1
		x > (y = -y) ? 0-tantoangle[SlopeDivEx(y,x)] :                    // octant 8
		ANGLE_270+tantoangle[SlopeDivEx(x,y)] :                              // octant 7
		y >= 0 ? (x = -x) > y ? ANGLE_180-tantoangle[SlopeDivEx(y,x)] :  // octant 3
		ANGLE_90 + tantoangle[SlopeDivEx(x,y)] :                             // octant 2
		(x = -x) > (y = -y) ? ANGLE_180+tantoangle[SlopeDivEx(y,x)] :    // octant 4
		ANGLE_270-tantoangle[SlopeDivEx(x,y)] :                              // octant 5
		0;
}

angle_t R_PointToAngle2(fixed_t pviewx, fixed_t pviewy, fixed_t x, fixed_t y)
{
	return (y -= pviewy, (x -= pviewx) || y) ?
	x >= 0 ?
	y >= 0 ?
		(x > y) ? tantoangle[SlopeDiv(y,x)] :                          // octant 0
		ANGLE_90-tantoangle[SlopeDiv(x,y)] :                           // octant 1
		x > (y = -y) ? 0-tantoangle[SlopeDiv(y,x)] :                   // octant 8
		ANGLE_270+tantoangle[SlopeDiv(x,y)] :                          // octant 7
		y >= 0 ? (x = -x) > y ? ANGLE_180-tantoangle[SlopeDiv(y,x)] :  // octant 3
		ANGLE_90 + tantoangle[SlopeDiv(x,y)] :                         // octant 2
		(x = -x) > (y = -y) ? ANGLE_180+tantoangle[SlopeDiv(y,x)] :    // octant 4
		ANGLE_270-tantoangle[SlopeDiv(x,y)] :                          // octant 5
		0;
}

fixed_t R_PointToDist2(fixed_t px2, fixed_t py2, fixed_t px1, fixed_t py1)
{
	return FixedHypot(px1 - px2, py1 - py2);
}

// Little extra utility. Works in the same way as R_PointToAngle2
fixed_t R_PointToDist(fixed_t x, fixed_t y)
{
	return R_PointToDist2(viewx, viewy, x, y);
}

angle_t R_PointToAngleEx(INT32 x2, INT32 y2, INT32 x1, INT32 y1)
{
	INT64 dx = x1-x2;
	INT64 dy = y1-y2;
	if (dx < INT32_MIN || dx > INT32_MAX || dy < INT32_MIN || dy > INT32_MAX)
	{
		x1 = (int)(dx / 2 + x2);
		y1 = (int)(dy / 2 + y2);
	}
	return (y1 -= y2, (x1 -= x2) || y1) ?
	x1 >= 0 ?
	y1 >= 0 ?
		(x1 > y1) ? tantoangle[SlopeDivEx(y1,x1)] :                            // octant 0
		ANGLE_90-tantoangle[SlopeDivEx(x1,y1)] :                               // octant 1
		x1 > (y1 = -y1) ? 0-tantoangle[SlopeDivEx(y1,x1)] :                    // octant 8
		ANGLE_270+tantoangle[SlopeDivEx(x1,y1)] :                              // octant 7
		y1 >= 0 ? (x1 = -x1) > y1 ? ANGLE_180-tantoangle[SlopeDivEx(y1,x1)] :  // octant 3
		ANGLE_90 + tantoangle[SlopeDivEx(x1,y1)] :                             // octant 2
		(x1 = -x1) > (y1 = -y1) ? ANGLE_180+tantoangle[SlopeDivEx(y1,x1)] :    // octant 4
		ANGLE_270-tantoangle[SlopeDivEx(x1,y1)] :                              // octant 5
		0;
}

//
// R_ScaleFromGlobalAngle
// Returns the texture mapping scale for the current line (horizontal span)
//  at the given angle.
// rw_distance must be calculated first.
//
// killough 5/2/98: reformatted, cleaned up
//
// note: THIS IS USED ONLY FOR WALLS!
fixed_t R_ScaleFromGlobalAngle(angle_t visangle)
{
	angle_t anglea = ANGLE_90 + (visangle-viewangle);
	angle_t angleb = ANGLE_90 + (visangle-rw_normalangle);
	fixed_t den = FixedMul(rw_distance, FINESINE(anglea>>ANGLETOFINESHIFT));
	// proff 11/06/98: Changed for high-res
	fixed_t num = FixedMul(projectiony[viewssnum],
			FINESINE(angleb>>ANGLETOFINESHIFT));

	if (den > num>>16)
	{
		num = FixedDiv(num, den);
		if (num > 64*FRACUNIT)
			return 64*FRACUNIT;
		if (num < 256)
			return 256;
		return num;
	}
	return 64*FRACUNIT;
}

//
// R_DoCulling
// Checks viewz and top/bottom heights of an item against culling planes
// Returns true if the item is to be culled, i.e it shouldn't be drawn!
// if args[1] is set, the camera view is required to be in the same area for culling to occur
boolean R_DoCulling(line_t *cullheight, line_t *viewcullheight, fixed_t vz, fixed_t bottomh, fixed_t toph)
{
	fixed_t cullplane;

	if (!cullheight)
		return false;

	cullplane = cullheight->frontsector->floorheight;
	if (cullheight->args[1]) // Group culling
	{
		if (!viewcullheight)
			return false;

		// Make sure this is part of the same group
		if (viewcullheight->frontsector == cullheight->frontsector)
		{
			// OK, we can cull
			if (vz > cullplane && toph < cullplane) // Cull if below plane
				return true;

			if (bottomh > cullplane && vz <= cullplane) // Cull if above plane
				return true;
		}
	}
	else // Quick culling
	{
		if (vz > cullplane && toph < cullplane) // Cull if below plane
			return true;

		if (bottomh > cullplane && vz <= cullplane) // Cull if above plane
			return true;
	}

	return false;
}

// Returns search dimensions within a blockmap, in the direction of viewangle and out to a certain distance.
void R_GetRenderBlockMapDimensions(fixed_t drawdist, INT32 *xl, INT32 *xh, INT32 *yl, INT32 *yh)
{
	const angle_t left = viewangle - clipangle[viewssnum];
	const angle_t right = viewangle + clipangle[viewssnum];

	const fixed_t vxleft = viewx + FixedMul(drawdist, FCOS(left));
	const fixed_t vyleft = viewy + FixedMul(drawdist, FSIN(left));

	const fixed_t vxright = viewx + FixedMul(drawdist, FCOS(right));
	const fixed_t vyright = viewy + FixedMul(drawdist, FSIN(right));

	// Try to narrow the search to within only the field of view
	*xl = (unsigned)(std::min(viewx, std::min(vxleft, vxright)) - bmaporgx)>>MAPBLOCKSHIFT;
	*xh = (unsigned)(std::max(viewx, std::max(vxleft, vxright)) - bmaporgx)>>MAPBLOCKSHIFT;
	*yl = (unsigned)(std::min(viewy, std::min(vyleft, vyright)) - bmaporgy)>>MAPBLOCKSHIFT;
	*yh = (unsigned)(std::max(viewy, std::max(vyleft, vyright)) - bmaporgy)>>MAPBLOCKSHIFT;

	if (*xh >= bmapwidth)
		*xh = bmapwidth - 1;

	if (*yh >= bmapheight)
		*yh = bmapheight - 1;

	BMBOUNDFIX(*xl, *xh, *yl, *yh);
}

//
// R_InitTextureMapping
//
static void R_InitTextureMapping(int s)
{
	INT32 i;
	INT32 x;
	INT32 t;
	fixed_t focallength;

	// Use tangent table to generate viewangletox:
	//  viewangletox will give the next greatest x
	//  after the view angle.
	//
	// Calc focallength
	//  so FIELDOFVIEW angles covers SCREENWIDTH.
	focallength = FixedDiv(projection[s],
		FINETANGENT(FINEANGLES/4+FIELDOFVIEW/2));

	focallengthf[s] = FIXED_TO_FLOAT(focallength);

	for (i = 0; i < FINEANGLES/2; i++)
	{
		if (FINETANGENT(i) > fovtan[s]*2)
			t = -1;
		else if (FINETANGENT(i) < -fovtan[s]*2)
			t = viewwidth+1;
		else
		{
			t = FixedMul(FINETANGENT(i), focallength);
			t = (centerxfrac - t+FRACUNIT-1)>>FRACBITS;

			if (t < -1)
				t = -1;
			else if (t > viewwidth+1)
				t = viewwidth+1;
		}
		viewangletox[s][i] = t;
	}

	// Scan viewangletox[] to generate xtoviewangle[]:
	//  xtoviewangle will give the smallest view angle
	//  that maps to x.
	for (x = 0; x <= viewwidth;x++)
	{
		i = 0;
		while (viewangletox[s][i] > x)
			i++;
		xtoviewangle[s][x] = (i<<ANGLETOFINESHIFT) - ANGLE_90;
	}

	// Take out the fencepost cases from viewangletox.
	for (i = 0; i < FINEANGLES/2; i++)
	{
		if (viewangletox[s][i] == -1)
			viewangletox[s][i] = 0;
		else if (viewangletox[s][i] == viewwidth+1)
			viewangletox[s][i]  = viewwidth;
	}

	clipangle[s] = xtoviewangle[s][0];
	doubleclipangle[s] = clipangle[s]*2;
}



//
// R_InitLightTables
// Only inits the zlight table,
//  because the scalelight table changes with view size.
//
#define DISTMAP 2

static inline void R_InitLightTables(void)
{
	INT32 i;
	INT32 j;
	INT32 level;
	INT32 startmapl;
	INT32 scale;

	// Calculate the light levels to use
	//  for each level / distance combination.
	for (i = 0; i < LIGHTLEVELS; i++)
	{
		startmapl = ((LIGHTLEVELS-1-i)*2)*NUMCOLORMAPS/LIGHTLEVELS;
		for (j = 0; j < MAXLIGHTZ; j++)
		{
			//added : 02-02-98 : use BASEVIDWIDTH, vid.width is not set already,
			// and it seems it needs to be calculated only once.
			scale = FixedDiv((BASEVIDWIDTH/2*FRACUNIT), (j+1)<<LIGHTZSHIFT);
			scale >>= LIGHTSCALESHIFT;
			level = startmapl - scale/DISTMAP;

			if (level < 0)
				level = 0;

			if (level >= NUMCOLORMAPS)
				level = NUMCOLORMAPS-1;

			zlight[i][j] = colormaps + level*256;
		}
	}
}

//#define WOUGHMP_WOUGHMP // I got a fish-eye lens - I'll make a rap video with a couple of friends
// it's kinda laggy sometimes

#ifdef WOUGHMP_WOUGHMP
#define AHHHH_IM_SO_MAAAAD { 0U, 0, FRACUNIT, NULL, 0, 0, {0}, {0}, false }
#else
#define AHHHH_IM_SO_MAAAAD { 0U,    FRACUNIT, NULL, 0, 0, {0}, {0}, false }
#endif

static struct viewmorph {
	angle_t rollangle; // pre-shifted by fineshift
#ifdef WOUGHMP_WOUGHMP
	fixed_t fisheye;
#endif

	fixed_t zoomneeded;
	INT32 *scrmap;
	INT32 scrmapsize;

	INT32 x1; // clip rendering horizontally for efficiency
	INT16 ceilingclip[MAXVIDWIDTH], floorclip[MAXVIDWIDTH];

	boolean use;

	// [ZE]: Store the start of each source row and step along it when drawing, instead of rebuilding and reading
	// a full-screen pixel map. Row starts use the original float additions so parallel rows sample the same pixels.
	boolean straight;
	float mapx[MAXVIDHEIGHT / 2 + 1], mapy[MAXVIDHEIGHT / 2 + 1];
	float mapcos, mapsin;
	INT32 mapend, maprealend;
	INT32 mapwidth, mapheight, mappitch;
} viewmorph[MAXSPLITSCREENPLAYERS] = {
	AHHHH_IM_SO_MAAAAD,
	AHHHH_IM_SO_MAAAAD,
	AHHHH_IM_SO_MAAAAD,
	AHHHH_IM_SO_MAAAAD,
};

#undef AHHHH_IM_SO_MAAAAD

void R_CheckViewMorph(int s)
{
	struct viewmorph * v = &viewmorph[s];

	float zoomfactor, rollcos, rollsin;
	float x1, y1, x2, y2;
	fixed_t temp;
	// [ZE]: The pixel map index variables are only needed by the fisheye code, which is now under WOUGHMP_WOUGHMP.
	INT32 end, vx, vy;
	INT32 realend;
// [ZE]: Fisheye's full-screen pixel map variables are only kept in builds that have fisheye.
#ifdef WOUGHMP_WOUGHMP
	INT32 pos, usedpos;
	INT32 usedx, usedy;
// [ZE]: End of the fisheye only variables.
#endif

	INT32 width = vid.width;
	INT32 height = vid.height;

	INT32 halfwidth;
	INT32 halfheight;

#ifdef WOUGHMP_WOUGHMP
	float fisheyemap[MAXVIDWIDTH/2 + 1];
#endif

	angle_t rollangle = viewroll;
#ifdef WOUGHMP_WOUGHMP
	fixed_t fisheye = cv_cam2_turnmultiplier.value; // temporary test value
#endif

	rollangle >>= ANGLETOFINESHIFT;
	rollangle = ((rollangle+2) & ~3) & FINEMASK; // Limit the distinct number of angles to reduce recalcs from angles changing a lot.

#ifdef WOUGHMP_WOUGHMP
	fisheye &= ~0x7FF; // Same
#endif

	if (r_splitscreen > 0)
	{
		height /= 2;

		if (r_splitscreen > 1)
		{
			width /= 2;
		}
	}

	halfwidth = width / 2;
	halfheight = height / 2;

	if (rollangle == v->rollangle &&
#ifdef WOUGHMP_WOUGHMP
		fisheye == v->fisheye &&
#endif
		// [ZE]: Detects a change by the stored row start dimensions, because tilted views no longer build the full-screen pixel map.
		v->mapwidth == width && v->mapheight == height && v->mappitch == vid.width)
		return; // No change

	v->rollangle = rollangle;
	// [ZE]: Remember the dimensions the row starts were made for.
	v->mapwidth = width;
	v->mapheight = height;
	v->mappitch = vid.width;
#ifdef WOUGHMP_WOUGHMP
	v->fisheye = fisheye;
#endif

	if (v->rollangle == 0
#ifdef WOUGHMP_WOUGHMP
		 && v->fisheye == 0
#endif
	 )
	{
		v->use = false;
		v->x1 = 0;
		if (v->zoomneeded != FRACUNIT)
			R_SetViewSize();
		v->zoomneeded = FRACUNIT;

		return;
	}

// [ZE]: Only fisheye still needs the full-screen pixel map, so tilted views skip building it.
#ifdef WOUGHMP_WOUGHMP
	if (fisheye && v->scrmapsize != width * height)
	{
		if (v->scrmap)
			free(v->scrmap);
		v->scrmap = static_cast<INT32*>(malloc(width * height * sizeof(INT32)));
		v->scrmapsize = width * height;
	}
// [ZE]: End of the fisheye only pixel map allocation.
#endif

	temp = FINECOSINE(rollangle);
	rollcos = FIXED_TO_FLOAT(temp);
	temp = FINESINE(rollangle);
	rollsin = FIXED_TO_FLOAT(temp);

	// Calculate maximum zoom needed
	x1 = (width  * fabsf(rollcos) + height * fabsf(rollsin)) / width;
	y1 = (height * fabsf(rollcos) + width  * fabsf(rollsin)) / height;

#ifdef WOUGHMP_WOUGHMP
	if (fisheye)
	{
		float f = FIXED_TO_FLOAT(fisheye);
		for (vx = 0; vx <= halfwidth; vx++)
			fisheyemap[vx] = 1.0f / cos(atan(vx * f / halfwidth));

		f = cos(atan(f));
		if (f < 1.0f)
		{
			x1 /= f;
			y1 /= f;
		}
	}
#endif

	temp = std::max(x1, y1)*FRACUNIT;
	if (temp < FRACUNIT)
		temp = FRACUNIT;
	else
		temp |= 0x3FFF; // Limit how many times the viewport needs to be recalculated

	//CONS_Printf("Setting zoom to %f\n", FIXED_TO_FLOAT(temp));

	if (temp != v->zoomneeded)
	{
		v->zoomneeded = temp;
		R_SetViewSize();
	}

	zoomfactor = FIXED_TO_FLOAT(v->zoomneeded);

	realend = end = width * height - 1;

	if (r_splitscreen > 1)
	{
		realend = ( realend << 1 ) - width;
	}

	// [ZE]: Tilted views are drawn by stepping along source rows, unless the fisheye code below says otherwise.
	v->straight = true;
#ifdef WOUGHMP_WOUGHMP
	pos = 0;
// [ZE]: End of the fisheye only position counter.
#endif

	// Pre-multiply rollcos and rollsin to use for positional stuff
	rollcos /= zoomfactor;
	rollsin /= zoomfactor;

	x1 = -(halfwidth * rollcos - halfheight * rollsin);
	y1 = -(halfheight * rollcos + halfwidth * rollsin);

#ifdef WOUGHMP_WOUGHMP
	if (fisheye)
		v->x1 = (INT32)(halfwidth - (halfwidth * fabsf(rollcos) + halfheight * fabsf(rollsin)) * fisheyemap[halfwidth]);
	else
#endif
	v->x1 = (INT32)(halfwidth - (halfwidth * fabsf(rollcos) + halfheight * fabsf(rollsin)));
	//CONS_Printf("saving %d cols\n", v->x1);

	// Set ceilingclip and floorclip
	for (vx = 0; vx < width; vx++)
	{
		v->ceilingclip[vx] = height;
		v->floorclip[vx] = -1;
	}
	x2 = x1;
	y2 = y1;
	for (vx = 0; vx < width; vx++)
	{
		INT16 xa, ya, xb, yb;
		xa = x2+halfwidth;
		ya = y2+halfheight-1;
		xb = width-1-xa;
		yb = height-1-ya;

		v->ceilingclip[xa] = std::min(v->ceilingclip[xa], ya);
		v->floorclip[xa] = std::max(v->floorclip[xa], ya);
		v->ceilingclip[xb] = std::min(v->ceilingclip[xb], yb);
		v->floorclip[xb] = std::max(v->floorclip[xb], yb);
		x2 += rollcos;
		y2 += rollsin;
	}
	x2 = x1;
	y2 = y1;
	for (vy = 0; vy < height; vy++)
	{
		INT16 xa, ya, xb, yb;
		xa = x2+halfwidth;
		ya = y2+halfheight;
		xb = width-1-xa;
		yb = height-1-ya;

		v->ceilingclip[xa] = std::min(v->ceilingclip[xa], ya);
		v->floorclip[xa] = std::max(v->floorclip[xa], ya);
		v->ceilingclip[xb] = std::min(v->ceilingclip[xb], yb);
		v->floorclip[xb] = std::max(v->floorclip[xb], yb);
		x2 -= rollsin;
		y2 += rollcos;
	}

	//CONS_Printf("Top left corner is %f %f\n", x1, y1);

#ifdef WOUGHMP_WOUGHMP
	if (fisheye)
	{
		// [ZE]: Fisheye needs the full-screen pixel map, so it can't use the row stepping.
		v->straight = false;
		for (vy = 0; vy < halfheight; vy++)
		{
			x2 = x1;
			y2 = y1;
			x1 -= rollsin;
			y1 += rollcos;

			for (vx = 0; vx < width; vx++)
			{
				usedx = halfwidth + x2*fisheyemap[(int) floorf(fabsf(y2*zoomfactor))];
				usedy = halfheight + y2*fisheyemap[(int) floorf(fabsf(x2*zoomfactor))];

				usedpos = usedx + usedy*width;

				v->scrmap[pos] = usedpos;
				v->scrmap[end-pos] = end-usedpos;

				x2 += rollcos;
				y2 += rollsin;
				pos++;
			}
		}
	}
	else
	{
#endif
	x1 += halfwidth;
	y1 += halfheight;
	// [ZE]: Stores the start of each source row, and not a pixel map entry for every pixel, so tilted views step along rows when drawn.
	for (vy = 0; vy < (height + 1) / 2; vy++)
	{
		// [ZE]: Store the row start.
		v->mapx[vy] = x1;
		v->mapy[vy] = y1;
		x1 -= rollsin;
		y1 += rollcos;
	// [ZE]: Upstream filled the full-screen pixel map here, but it is now stepped along source rows when drawn.
	}
	// [ZE]: Store the step along a row and the mirrored lower half's offsets, used when drawing.
	v->mapcos = rollcos;
	v->mapsin = rollsin;
	v->mapend = end;
	v->maprealend = realend;
#ifdef WOUGHMP_WOUGHMP
	}
#endif

	v->use = true;
}

void R_ApplyViewMorph(int s)
{
	UINT8 *tmpscr = screens[4];
	UINT8 *srcscr = screens[0];
	INT32 width = vid.width;
	INT32 height = vid.height;
	INT32 p;
// [ZE]: Only fisheye uses the full-screen pixel map's size.
#ifdef WOUGHMP_WOUGHMP
	INT32 end;
// [ZE]: End of the fisheye only variable.
#endif

	if (!viewmorph[s].use)
		return;

	if (r_splitscreen == 1)
	{
		height /= 2;

		if (s == 1)
		{
			srcscr += vid.width * height;
		}
	}
	else if (r_splitscreen > 1)
	{
		width /= 2;
		height /= 2;

		if (s % 2)
		{
			srcscr += width;
		}

		if (s > 1)
		{
			srcscr += vid.width * height;
		}
	}

// [ZE]: Only fisheye uses the full-screen pixel map's size.
#ifdef WOUGHMP_WOUGHMP
	end = width * height;
// [ZE]: End of the fisheye only size.
#endif

	// [ZE]: Draws tilted views by stepping along the stored source rows, in parallel for large views, instead of reading a pixel map.
	const struct viewmorph *v = &viewmorph[s];
	if (v->straight)
	{
		// [ZE]: The row stepping draw, which keeps the original float additions and truncation so the output is identical.
		const INT32 pitch = vid.width;
		auto drawrows = [v, tmpscr, srcscr, width, pitch](INT32 first, INT32 last) {
			for (INT32 y = first; y < last; y++)
			{
				float x2 = v->mapx[y];
				float y2 = v->mapy[y];
				INT32 pos = y * width;
				for (INT32 x = 0; x < width; x++, pos++)
				{
					// Keep the original float additions and truncation, including the mirrored lower half.
					const INT32 usedpos = (INT32)x2 + (INT32)y2 * pitch;
					tmpscr[pos] = srcscr[usedpos];
					tmpscr[v->mapend - pos] = srcscr[v->maprealend - usedpos];
					x2 += v->mapcos;
					y2 += v->mapsin;
				}
			}
		};

		if (cv_parallelsoftware.value && width * height >= 640 * 400)
		{
			srb2::g_main_threadpool->begin_sema();
			for (INT32 first = 0; first < height / 2; first += 64)
			{
				const INT32 last = std::min(first + 64, height / 2);
				srb2::g_main_threadpool->schedule([drawrows, first, last]() { drawrows(first, last); });
			}
			const auto sema = srb2::g_main_threadpool->end_sema();
			srb2::g_main_threadpool->notify_sema(sema);
			srb2::g_main_threadpool->wait_sema(sema);
		}
		else
		{
			drawrows(0, height / 2);
		}

		// An odd-height split view has a center row which the mirrored halves don't cover.
		if (height & 1)
		{
			float rowx = v->mapx[height / 2];
			float rowy = v->mapy[height / 2];
			p = (height / 2) * width;
			for (INT32 x = 0; x < width; x++, p++)
			{
				const INT32 usedpos = (INT32)rowx + (INT32)rowy * vid.width;
				tmpscr[p] = srcscr[usedpos];
				rowx += v->mapcos;
				rowy += v->mapsin;
			}
		}
	}
// [ZE]: Fisheye still reads the full-screen pixel map.
#ifdef WOUGHMP_WOUGHMP
	else
	{
		for (p = 0; p < end; p++)
		{
			tmpscr[p] = srcscr[v->scrmap[p]];
		}
	}
#endif

	VID_BlitLinearScreen(tmpscr, srcscr,
			width*vid.bpp, height, width*vid.bpp, vid.width);
}

angle_t R_ViewRollAngle(const player_t *player, UINT8 viewnum)
{
	angle_t roll = 0;

	if (gamestate != GS_LEVEL)
	{
		// FIXME: The way this is implemented is totally
		// incompatible with cameras that aren't directly
		// tied to the player. (podium, titlemap,
		// MT_ALTVIEWMAN in general)

		// All of these player variables should affect their
		// camera_t in P_MoveChaseCamera, and then this
		// just returns that variable instead.
		return 0;
	}

	roll = player->viewrollangle;

	if (cv_tilting.value)
	{
		if (!player->spectator && !camera[viewnum].freecam)
		{
			roll += player->tilt;
		}
	}

	return roll;
}


//
// R_SetViewSize
// Do not really change anything here,
// because it might be in the middle of a refresh.
// The change will take effect next refresh.
//
boolean setsizeneeded;

void R_SetViewSize(void)
{
	setsizeneeded = true;
}

void R_CheckFOV(void)
{
	for (UINT8 s = 0; s <= r_splitscreen; ++s)
	{
		if (g_fovcache[s] != R_FOV(s))
		{
			R_SetViewSize();
			break;
		}
	}
}

boolean R_ShowHUD(void)
{
	if (g_takemapthumbnail != TMT_NO)
	{
		return false;
	}

	return (boolean)cv_showhud.value;
}

//
// R_ExecuteSetViewSize
//
void R_ExecuteSetViewSize(void)
{
	fixed_t dy;
	INT32 i;
	INT32 j;
	INT32 level;
	INT32 startmapl;
	angle_t fov;
	int s;

	setsizeneeded = false;

	if (rendermode == render_none)
		return;

	// status bar overlay
	st_overlay = R_ShowHUD();

	scaledviewwidth = vid.width;
	viewheight = vid.height;

	if (r_splitscreen)
		viewheight >>= 1;

	viewwidth = scaledviewwidth;

	if (r_splitscreen > 1)
	{
		viewwidth >>= 1;
		scaledviewwidth >>= 1;
	}

	centerx = viewwidth/2;
	centery = viewheight/2;
	centerxfrac = centerx<<FRACBITS;
	centeryfrac = centery<<FRACBITS;

	for (s = 0; s <= r_splitscreen; ++s)
	{
		g_fovcache[s] = R_FOV(s);
		fov = FixedAngle(g_fovcache[s]/2) + ANGLE_90;
		fovtan[s] = FixedMul(FINETANGENT(fov >> ANGLETOFINESHIFT), viewmorph[s].zoomneeded);
		if (r_splitscreen == 1) // Splitscreen FOV should be adjusted to maintain expected vertical view
			fovtan[s] = 17*fovtan[s]/10;

		projection[s] = projectiony[s] = FixedDiv(centerxfrac, fovtan[s]);

		R_InitTextureMapping(s);

		// planes
		if (rendermode == render_soft)
		{
			// this is only used for planes rendering in software mode
			j = viewheight*16;
			for (i = 0; i < j; i++)
			{
				dy = ((i - viewheight*8)<<FRACBITS);
				dy = FixedMul(abs(dy), fovtan[s]);
				yslopetab[s][i] = FixedDiv(centerx*FRACUNIT, dy);
			}
		}
	}

	R_InitViewBuffer(scaledviewwidth, viewheight);

	// thing clipping
	for (i = 0; i < viewwidth; i++)
		screenheightarray[i] = (INT16)viewheight;

	// setup sky scaling
	R_SetSkyScale();

	// planes
	if (rendermode == render_soft)
	{
		if (ds_su)
			Z_Free(ds_su);
		if (ds_sv)
			Z_Free(ds_sv);
		if (ds_sz)
			Z_Free(ds_sz);

		ds_su = ds_sv = ds_sz = NULL;
	}

	memset(scalelight, 0xFF, sizeof(scalelight));

	// Calculate the light levels to use for each level/scale combination.
	for (i = 0; i< LIGHTLEVELS; i++)
	{
		startmapl = ((LIGHTLEVELS - 1 - i)*2)*NUMCOLORMAPS/LIGHTLEVELS;
		for (j = 0; j < MAXLIGHTSCALE; j++)
		{
			level = startmapl - j*vid.width/(viewwidth)/DISTMAP;

			if (level < 0)
				level = 0;

			if (level >= NUMCOLORMAPS)
				level = NUMCOLORMAPS - 1;

			scalelight[i][j] = colormaps + level*256;
		}
	}

	// continue to do the software setviewsize as long as we use the reference software view
#ifdef HWRENDER
	if (rendermode == render_opengl)
		HWR_SetViewSize();
#endif

	am_recalc = true;
}

fixed_t R_FOV(int split)
{
	if (gamestate == GS_TITLESCREEN || gamestate == GS_CEREMONY)
	{
		return 90*FRACUNIT; // standard setting
	}

	return cv_fov[split].value;
}

//
// R_Init
//

void R_Init(void)
{
	// screensize independent
	//I_OutputMsg("\nR_InitData");
	//R_InitData(); -- split to d_main for its own startup steps since it takes AGES
	CONS_Printf("R_InitColormaps()...\n");
	R_InitColormaps();

	//I_OutputMsg("\nR_InitViewBorder");
	R_InitViewBorder();
	R_SetViewSize(); // setsizeneeded is set true

	//I_OutputMsg("\nR_InitPlanes");
	R_InitPlanes();

	// this is now done by SCR_Recalc() at the first mode set
	//I_OutputMsg("\nR_InitLightTables");
	R_InitLightTables();

	//I_OutputMsg("\nR_InitTranslucencyTables\n");
	//R_InitTranslucencyTables();

	R_InitDrawNodes();

	framecount = 0;
}

// [ZE]: The subsectors of points looked up recently. Which subsector a point is in depends only on the point and the
// level's BSP, and moving one mobj looks up the same few points several times (P_CheckPosition, P_SetThingPosition,
// P_GetThingStepUp, P_MobjFloorZ), while walking the BSP from its root every time was 10% of game logic on Xbox.
// Cleared whenever a level's BSP is loaded or freed. Only the main thread looks up points.
//
// Two-way set associative: 2048 sets of 2 entries, 64 KB. A set keeps the two most recently inserted points that
// hash to it, newest first. Hits leave that insertion order unchanged.
struct PointInSubsectorCacheEntry
{
	fixed_t x, y;
	subsector_t *subsector; // null if unused
};

constexpr UINT32 POINTINSUBSECTOR_CACHE_BITS = 11;

static PointInSubsectorCacheEntry g_pointinsubsector_cache[1u << POINTINSUBSECTOR_CACHE_BITS][2];

#ifdef _UWP
// [UWP]: Perf-log hit/lookup counters for the subsector cache.
UINT32 r_uwppointlookups, r_uwppointhits;
#endif

void R_ClearPointInSubsectorCache(void)
{
	memset(g_pointinsubsector_cache, 0, sizeof g_pointinsubsector_cache);
}

//
// R_PointInSubsector
//
subsector_t *R_PointInSubsector(fixed_t x, fixed_t y)
{
	// [ZE]: Look the point up in the cache before walking the BSP.
	PointInSubsectorCacheEntry *set =
		g_pointinsubsector_cache[(((UINT32)x * 0x9E3779B1u) ^ ((UINT32)y * 0x85EBCA77u)) >> (32 - POINTINSUBSECTOR_CACHE_BITS)];

#ifdef _UWP
	r_uwppointlookups++; // [UWP]: Count subsector lookups for the perf log.
#endif
	for (int way = 0; way < 2; way++)
	{
		if (set[way].subsector && set[way].x == x && set[way].y == y)
		{
#ifdef _UWP
			r_uwppointhits++; // [UWP]: Count subsector cache hits for the perf log.
#endif
			return set[way].subsector;
		}
	}

	size_t nodenum = numnodes-1;

	// [ZE]: Walk nodewalk[], the compact copy of nodes[], which holds exactly the values upstream's walk read from nodes[]
	// (upstream: nodes[nodenum].children[R_PointOnSide(x, y, nodes+nodenum)]). With numnodes == 0, nodenum is SIZE_MAX,
	// the loop doesn't run, and neither array is read, as upstream.
	while (!(nodenum & NF_SUBSECTOR))
		nodenum = nodewalk[nodenum].children[R_PointOnSideOf(x, y, nodewalk+nodenum)]; // [ZE]: nodewalk, see above.

	// [ZE]: Store the new lookup in the cache, newest first.
	set[1] = set[0];
	set[0].x = x;
	set[0].y = y;
	set[0].subsector = &subsectors[nodenum & ~NF_SUBSECTOR];
	return set[0].subsector;
}

//
// R_PointInSubsectorOrNull, same as above but returns 0 if not in subsector
//
subsector_t *R_PointInSubsectorOrNull(fixed_t x, fixed_t y)
{
	node_t *node;
	INT32 side, i;
	size_t nodenum;
	subsector_t *ret;
	seg_t *seg;

	// single subsector is a special case
	if (numnodes == 0)
		return subsectors;

	nodenum = numnodes - 1;

	while (!(nodenum & NF_SUBSECTOR))
	{
		node = &nodes[nodenum];
		side = R_PointOnSide(x, y, node);
		nodenum = node->children[side];
	}

	ret = &subsectors[nodenum & ~NF_SUBSECTOR];
	for (i = 0, seg = &segs[ret->firstline]; i < ret->numlines; i++, seg++)
	{
		if (seg->glseg)
			continue;

		//if (R_PointOnSegSide(x, y, seg)) -- breaks in ogl because polyvertex_t cast over vertex pointers
		if (P_PointOnLineSide(x, y, seg->linedef) != seg->side)
			return 0;
	}

	return ret;
}

//
// R_SetupFrame
//

static void
R_SetupCommonFrame
(		player_t * player,
		subsector_t * subsector)
{
	const UINT8 viewnum = R_GetViewNumber();
	mappoint_t viewPos = { newview->x, newview->y, newview->z };
	mappoint_t offset = { 0, 0, 0 };

	newview->player = player;

	P_DoQuakeOffset(viewnum, &viewPos, &offset);
	newview->x += offset.x;
	newview->y += offset.y;
	newview->z += offset.z;

	newview->roll = R_ViewRollAngle(player, viewnum);

	if (subsector)
		newview->sector = subsector->sector;
	else
		newview->sector = R_PointInSubsector(newview->x, newview->y)->sector;

	R_InterpolateView(rendertimefrac_unpaused);
}

// [ZE]: Whether the last angle given to each view context (player views, then skybox views) was turned round to look back.
static boolean r_lookbackapplied[VIEWCONTEXT_SKY4 + 1];

// [ZE]: Turns a first-person view round to look back (see P_FirstPersonLookback), and moves the interpolation's old view
// the same way when that changes. The view jumps to face the other way rather than sweeping through the frames
// between this tic and the last. Done here, where the new angle is set, so it holds for every caller: the old view
// is a copy of the last new view (R_UpdateViewInterpolation), so shifting it by what this changes in the new view
// keeps the two matching however many times the view is set between copies (each rendered frame sets it again).
static void R_SetFirstPersonLookback(boolean lookback)
{
	boolean *applied = &r_lookbackapplied[viewcontext];

	if (lookback)
		newview->angle += ANGLE_180;

	if (lookback != *applied)
		R_TurnOldView(ANGLE_180);

	*applied = lookback;
}

static void R_SetupAimingFrame(int s)
{
	player_t *player = &players[displayplayers[s]];
	camera_t *thiscam = &camera[s];

	if (player->awayview.tics)
	{
		newview->aim = player->awayview.mobj->pitch;
		newview->angle = player->awayview.mobj->angle;
		r_lookbackapplied[viewcontext] = false; // [ZE]: Not a first-person view.
	}
	else if (thiscam && thiscam->chase)
	{
		newview->aim = thiscam->aiming;
		newview->angle = thiscam->angle;
		r_lookbackapplied[viewcontext] = false; // [ZE]: Not a first-person view.
	}
	else if (!demo.playback && player->playerstate != PST_DEAD)
	{
		// [ZE]: Adds the slope pitch of a first-person view, so the view follows the slope under the kart.
		newview->aim = localaiming[s] + P_FirstPersonSlopePitch(s);
		newview->angle = P_FirstPersonAngle(player, s); // [ZE]: Follow game steering without changing input.
		R_SetFirstPersonLookback(P_FirstPersonLookback(s)); // [ZE]: Looks back while Look Back is held.
	}
	else
	{
		// [ZE]: As above, for the view of a player.
		newview->aim = player->aiming + P_FirstPersonSlopePitch(s);
		newview->angle = player->mo->angle;
		R_SetFirstPersonLookback(P_FirstPersonLookback(s)); // [ZE]: As above.
	}
}

// [ZE]: Titles and players without a kart have no kart to look out of, so such views use the camera.
// First person looks out of the player's kart. The title screen's map has no
// karts, so a first-person view of it read a null object and crashed; the
// same goes for any other view whose player has no kart. Use the camera there.
static boolean R_ViewNeedsCamera(const player_t *player)
{
	return gamestate == GS_TITLESCREEN || player->mo == NULL;
}

void R_SetupFrame(int s)
{
	player_t *player = &players[displayplayers[s]];
	camera_t *thiscam = &camera[s];
	boolean chasecam = (cv_chasecam[s].value != 0);

	R_SetViewContext(static_cast<viewcontext_e>(VIEWCONTEXT_PLAYER1 + s));

	if (player->spectator)
	{
		// Free flying spectator uses demo freecam. This
		// requires chasecam to be enabled.
		chasecam = true;
	}

	// [ZE]: Use the camera when a first-person view has no kart to look out of.
	if (R_ViewNeedsCamera(player))
	{
		chasecam = true;
	}

	if (chasecam && (thiscam && !thiscam->chase))
	{
		P_ResetCamera(player, thiscam);
		thiscam->chase = true;
	}
	else if (!chasecam)
		thiscam->chase = false;

	newview->sky = false;

	R_SetupAimingFrame(s);

	if (player->awayview.tics)
	{
		// cut-away view stuff
		r_viewmobj = player->awayview.mobj; // should be a MT_ALTVIEWMAN
		I_Assert(r_viewmobj != NULL);

		newview->x = r_viewmobj->x;
		newview->y = r_viewmobj->y;
		newview->z = r_viewmobj->z;

		R_SetupCommonFrame(player, r_viewmobj->subsector);
	}
	else if (chasecam)
	// use outside cam view
	{
		r_viewmobj = NULL;

		newview->x = thiscam->x;
		newview->y = thiscam->y;
		newview->z = thiscam->z + (thiscam->height>>1);

		R_SetupCommonFrame(player, thiscam->subsector);
	}
	else
	// use the player's eyes view
	{
		r_viewmobj = player->mo;
		I_Assert(r_viewmobj != NULL);

		newview->x = r_viewmobj->x;
		newview->y = r_viewmobj->y;
		newview->z = player->viewz;

		R_SetupCommonFrame(player, r_viewmobj->subsector);
	}
// [UWP]: Trace the view setup.
#ifdef _UWP
	if (s == 0)
		UWPTraceView();
#endif
}

void R_SkyboxFrame(int s)
{
	player_t *player = &players[displayplayers[s]];
	camera_t *thiscam = &camera[s];

	R_SetViewContext(static_cast<viewcontext_e>(VIEWCONTEXT_SKY1 + s));

	// cut-away view stuff
	newview->sky = true;
	r_viewmobj = player->skybox.viewpoint;
#ifdef PARANOIA
	if (!r_viewmobj)
	{
		const size_t playeri = (size_t)(player - players);
		I_Error("R_SkyboxFrame: r_viewmobj null (player %s)", sizeu1(playeri));
	}
#endif

	R_SetupAimingFrame(s);

	newview->angle += r_viewmobj->angle;

	newview->x = r_viewmobj->x;
	newview->y = r_viewmobj->y;
	newview->z = r_viewmobj->z; // 26/04/17: use actual Z position instead of spawnpoint angle!

	if (mapheaderinfo[gamemap-1])
	{
		mapheader_t *mh = mapheaderinfo[gamemap-1];
		mappoint_t campos = { 0, 0, 0 }; // Position of player's actual view point
		mobj_t *center = player->skybox.centerpoint;

		if (player->awayview.tics) {
			campos.x = player->awayview.mobj->x;
			campos.y = player->awayview.mobj->y;
			campos.z = player->awayview.mobj->z;
		} else if (thiscam->chase) {
			campos.x = thiscam->x;
			campos.y = thiscam->y;
			campos.z = thiscam->z + (thiscam->height>>1);
		} else {
			campos.x = player->mo->x;
			campos.y = player->mo->y;
			campos.z = player->viewz;
		}

		// Earthquake effects should be scaled in the skybox
		// (if an axis isn't used, the skybox won't shake in that direction)
		P_DoQuakeOffset(s, &campos, &campos);

		if (center) // Is there a viewpoint?
		{
			fixed_t x = 0, y = 0;
			if (mh->skybox_scalex > 0)
				x = (campos.x - center->x) / mh->skybox_scalex;
			else if (mh->skybox_scalex < 0)
				x = (campos.x - center->x) * -mh->skybox_scalex;

			if (mh->skybox_scaley > 0)
				y = (campos.y - center->y) / mh->skybox_scaley;
			else if (mh->skybox_scaley < 0)
				y = (campos.y - center->y) * -mh->skybox_scaley;

			if (r_viewmobj->angle == 0)
			{
				newview->x += x;
				newview->y += y;
			}
			else if (r_viewmobj->angle == ANGLE_90)
			{
				newview->x -= y;
				newview->y += x;
			}
			else if (r_viewmobj->angle == ANGLE_180)
			{
				newview->x -= x;
				newview->y -= y;
			}
			else if (r_viewmobj->angle == ANGLE_270)
			{
				newview->x += y;
				newview->y -= x;
			}
			else
			{
				angle_t ang = r_viewmobj->angle>>ANGLETOFINESHIFT;
				newview->x += FixedMul(x,FINECOSINE(ang)) - FixedMul(y,  FINESINE(ang));
				newview->y += FixedMul(x,  FINESINE(ang)) + FixedMul(y,FINECOSINE(ang));
			}
		}
		if (mh->skybox_scalez > 0)
			newview->z += campos.z / mh->skybox_scalez;
		else if (mh->skybox_scalez < 0)
			newview->z += campos.z * -mh->skybox_scalez;
	}

	R_SetupCommonFrame(player, r_viewmobj->subsector);
}

boolean R_ViewpointHasChasecam(player_t *player)
{
	boolean chasecam = false;
	UINT8 i;

	for (i = 0; i <= splitscreen; i++)
	{
		if (player == &players[g_localplayers[i]])
		{
			chasecam = (cv_chasecam[i].value != 0);
			break;
		}
	}

	if (player->playerstate == PST_DEAD || gamestate == GS_TITLESCREEN || player->spectator)
		chasecam = true; // force chasecam on

	return chasecam;
}

boolean R_IsViewpointThirdPerson(player_t *player, boolean skybox)
{
	boolean chasecam = false;

	// Prevent game crash if player is ever invalid.
	if (!player)
		return false;
		
	chasecam = R_ViewpointHasChasecam(player);

	// cut-away view stuff
	if (player->awayview.tics || skybox)
		return chasecam;
	// use outside cam view
	else if (chasecam)
		return true;

	// use the player's eyes view
	return false;
}

static void R_PortalFrame(portal_t *portal)
{
	viewx = portal->viewx;
	viewy = portal->viewy;
	viewz = portal->viewz;

	viewangle = portal->viewangle;
	viewsin = FINESINE(viewangle>>ANGLETOFINESHIFT);
	viewcos = FINECOSINE(viewangle>>ANGLETOFINESHIFT);

	portalclipstart = portal->start;
	portalclipend = portal->end;

	if (portal->clipline != -1)
	{
		portalclipline = &lines[portal->clipline];
		portalcullsector = portalclipline->frontsector;
		viewsector = portalclipline->frontsector;
	}
	else
	{
		portalclipline = NULL;
		portalcullsector = NULL;
		viewsector = R_PointInSubsector(viewx, viewy)->sector;
	}
}

static void Mask_Pre (maskcount_t* m)
{
	m->drawsegs[0] = ds_p - drawsegs;
	m->vissprites[0] = visspritecount;
	m->viewx = viewx;
	m->viewy = viewy;
	m->viewz = viewz;
	m->viewsector = viewsector;
}

static void Mask_Post (maskcount_t* m)
{
	m->drawsegs[1] = ds_p - drawsegs;
	m->vissprites[1] = visspritecount;
}

// ================
// R_RenderView
// ================

// viewx, viewy, viewangle, all that good stuff must be set
static void R_RenderViewpoint(maskcount_t* mask, INT32 cachenum)
{
	Mask_Pre(mask);

	curdrawsegs = ds_p;

	R_RenderFirstBSPNode(cachenum);
	R_AddPrecipitationSprites();

	Mask_Post(mask);
}

//                     FAB NOTE FOR WIN32 PORT !! I'm not finished already,
// but I suspect network may have problems with the video buffer being locked
// for all duration of rendering, and being released only once at the end..
// I mean, there is a win16lock() or something that lasts all the rendering,
// so maybe we should release screen lock before each netupdate below..?

void R_RenderPlayerView(void)
{
	player_t * player = &players[displayplayers[viewssnum]];
	INT32			nummasks	= 1;
	maskcount_t*	masks		= static_cast<maskcount_t*>(malloc(sizeof(maskcount_t)));

	R_SetupFrame(viewssnum);
	framecount++;
	validcount++;

	memset(&g_renderstats, 0, sizeof g_renderstats);

	// Clear buffers.
	R_ClearPlanes();
	if (viewmorph[viewssnum].use)
	{
		portalclipstart = viewmorph[viewssnum].x1;
		portalclipend = viewwidth-viewmorph[viewssnum].x1-1;
		R_PortalClearClipSegs(portalclipstart, portalclipend);
		memcpy(ceilingclip, viewmorph[viewssnum].ceilingclip, sizeof(INT16)*vid.width);
		memcpy(floorclip, viewmorph[viewssnum].floorclip, sizeof(INT16)*vid.width);
	}
	else
	{
		portalclipstart = 0;
		portalclipend = viewwidth;
		R_ClearClipSegs();
	}
	R_ClearDrawSegs();
	R_ClearSprites();
	Portal_InitList();

	// The head node is the last node output.

//profile stuff ---------------------------------------------------------
#ifdef TIMING
	mytotal = 0;
	ProfZeroTimer();
#endif
	ps_numbspcalls = ps_numpolyobjects = ps_numdrawnodes = 0;
	ps_bsptime = I_GetPreciseTime();

	srb2::ThreadPool::Sema tp_sema;
	srb2::g_main_threadpool->begin_sema();
	R_RenderViewpoint(&masks[nummasks - 1], nummasks - 1);

	ps_bsptime = I_GetPreciseTime() - ps_bsptime;
#ifdef TIMING
	RDMSR(0x10, &mycount);
	mytotal += mycount; // 64bit add

	CONS_Debug(DBG_RENDER, "RenderBSPNode: 0x%d %d\n", *((INT32 *)&mytotal + 1), (INT32)mytotal);
#endif
//profile stuff ---------------------------------------------------------

	ps_sw_spritecliptime = I_GetPreciseTime();
	R_ClipSprites(drawsegs, NULL);
	ps_sw_spritecliptime = I_GetPreciseTime() - ps_sw_spritecliptime;


	// Add skybox portals caused by sky visplanes.
	if (cv_skybox.value && player->skybox.viewpoint)
		Portal_AddSkyboxPortals(player);

	// Portal rendering. Hijacks the BSP traversal.
	ps_sw_portaltime = I_GetPreciseTime();
	if (portal_base && !cv_debugrender_portal.value)
	{
		// tp_sema = srb2::g_main_threadpool->end_sema();
		// srb2::g_main_threadpool->notify_sema(tp_sema);
		// srb2::g_main_threadpool->wait_sema(tp_sema);
		// srb2::g_main_threadpool->begin_sema();

		portal_t *portal;

		for(portal = portal_base; portal; portal = portal_base)
		{
			portalrender = portal->pass; // Recursiveness depth.

			R_ClearFFloorClips();

			// Apply the viewpoint stored for the portal.
			R_PortalFrame(portal);

			// Hack in the clipsegs to delimit the starting
			// clipping for sprites and possibly other similar
			// future items.
			R_PortalClearClipSegs(portal->start, portal->end);

			// Hack in the top/bottom clip values for the window
			// that were previously stored.
			Portal_ClipApply(portal);

			validcount++;

			masks = static_cast<maskcount_t*>(realloc(masks, (++nummasks)*sizeof(maskcount_t)));

			portalskipprecipmobjs = portal->isskybox;

			// Render the BSP from the new viewpoint, and clip
			// any sprites with the new clipsegs and window.

			R_RenderViewpoint(&masks[nummasks - 1], nummasks - 1);

			portalskipprecipmobjs = false;

			R_ClipSprites(ds_p - (masks[nummasks - 1].drawsegs[1] - masks[nummasks - 1].drawsegs[0]), portal);

			Portal_Remove(portal);
		}

		// tp_sema = srb2::g_main_threadpool->end_sema();
		// srb2::g_main_threadpool->notify_sema(tp_sema);
		// srb2::g_main_threadpool->wait_sema(tp_sema);
		// srb2::g_main_threadpool->begin_sema();
	}
	ps_sw_portaltime = I_GetPreciseTime() - ps_sw_portaltime;

	ps_sw_planetime = I_GetPreciseTime();
	R_DrawPlanes();
	tp_sema = srb2::g_main_threadpool->end_sema();
	srb2::g_main_threadpool->notify_sema(tp_sema);
	srb2::g_main_threadpool->wait_sema(tp_sema);
	ps_sw_planetime = I_GetPreciseTime() - ps_sw_planetime;

	// draw mid texture and sprite
	// And now 3D floors/sides!
	ps_sw_maskedtime = I_GetPreciseTime();
	R_DrawMasked(masks, nummasks);
	ps_sw_maskedtime = I_GetPreciseTime() - ps_sw_maskedtime;

	if (cv_debugrender_visplanes.value)
	{
		for (INT32 i = 0; i < MAXVISPLANES; i++)
		{
			for (visplane_t* pl = visplanes[i]; pl; pl = pl->next)
			{
				if (pl->minx > pl->maxx)
					continue;
				auto col = [](int x, int top, int bot)
				{
					if (top > bot)
						std::swap(top, bot);
					if (top < 0)
						top = 0;
					if (bot > viewheight-1)
						bot = viewheight-1;
					UINT8* p = &topleft[x + top * vid.width];
					while (top <= bot)
					{
						*p = 35;
						p += vid.width;
						top++;
					}
				};
				auto span = [col](int x, int top, int bot)
				{
					if (top <= bot)
						col(x, top, bot);
				};
				INT32 top = pl->top[pl->minx];
				INT32 bottom = pl->bottom[pl->minx];
				span(pl->minx, top, bottom);
				span(pl->maxx, pl->top[pl->maxx], pl->bottom[pl->maxx]);
				for (INT32 x = pl->minx + 1; x < std::min(pl->maxx, viewwidth); ++x)
				{
					INT32 new_top = pl->top[x];
					INT32 new_bottom = pl->bottom[x];
					if (new_top > new_bottom)
						continue;
					if (top > bottom)
					{
						col(x, new_top, new_top);
						col(x, new_bottom, new_bottom);
					}
					else
					{
						col(x, top, new_top);
						col(x, bottom, new_bottom);
					}
					top = new_top;
					bottom = new_bottom;
				}
			}
		}
	}

	// debugrender_portal: fill portals with red, draw over everything
	if (portal_base && cv_debugrender_portal.value)
	{
		const UINT8 pal = 0x23; // red
		portal_t *portal;

		for(portal = portal_base; portal; portal = portal_base)
		{
			INT32 width = (portal->end - portal->start);
			INT32 i;

			for (i = 0; i < std::min(width, viewwidth); ++i)
			{
				INT32 yl = std::max(portal->ceilingclip[i] + 1, 0);
				INT32 yh = std::min(static_cast<INT32>(portal->floorclip[i]), viewheight);

				for (; yl < yh; ++yl)
				{
					topleft[portal->start + i + (yl * vid.width)] = pal;
				}
			}

			Portal_Remove(portal);
		}
	}

	free(masks);
}

// =========================================================================
//                    ENGINE COMMANDS & VARS
// =========================================================================

void R_RegisterEngineStuff(void)
{
	// Enough for dedicated server
	if (dedicated)
		return;

	// debugging

	COM_AddDebugCommand("debugrender_highlight", Command_Debugrender_highlight);
}
