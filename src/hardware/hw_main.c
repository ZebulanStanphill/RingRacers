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
/// \file hw_main.c
/// \brief hardware renderer, using the standard HardWareRender driver DLL for SRB2

#include <math.h>
// [ZE]: Include floating-point limits for the transparent depth comparisons.
#include <float.h>

#include "../doomstat.h"
// [UWP]: Include frame and fade tracing on Xbox.
#ifdef _UWP
#include "../sdl/i_uwptrace.h"
#endif
#ifdef HAVE_VIBERANT
#include "../console.h"
#endif

#ifdef HWRENDER
#include "hw_glob.h"
// [ZE]: Share the cached horizon test so ordinary subsectors can skip the scan.
#include "hw_horizon.h"
#include "hw_light.h"
#include "hw_drv.h"
#include "hw_batching.h"
// [ZE]: Select renderer behavior by the active driver in builds that support multiple drivers.
#include "hw_driver.h"

#include "../i_video.h" // for rendermode == render_glide
#include "../v_video.h"
#include "../p_local.h"
#include "../p_setup.h"
#include "../r_fps.h"
#include "../r_local.h"
#include "../r_patch.h"
// [ZE]: Include sprite roll geometry for drivers that can rotate sprites in the shader.
#ifdef HAVE_VIBERANT
#include "../r_patchrotation.h"
#endif
#include "../r_picformats.h"
#include "../r_bsp.h"
#include "../d_clisrv.h"
#include "../w_wad.h"
#include "../z_zone.h"
#include "../r_splats.h"
#include "../g_game.h"
#include "../st_stuff.h"
#include "../i_system.h"
#include "../m_cheat.h"
#include "../m_prefetch.h" // [ZE]
#include "../f_finale.h"
#include "../r_things.h" // R_GetShadowZ
#include "../d_main.h"
#include "../p_slopes.h"
#include "hw_md2.h"

// SRB2Kart
#include "../k_hitlag.h" // HITLAGJITTERS
#include "../r_fps.h"
#include "../r_plane.h" // R_FlatDimensionsFromLumpSize

/// FINALLY some real clipping that doesn't make walls dissappear AND speeds the game up
/// (that was the original comment from SRB2CB, sadly it is a lie and actually slows game down)
/// on the bright side it fixes some weird issues with translucent walls
/// \note	SRB2CB port.
///      	SRB2CB itself ported this from PrBoom+
#include "hw_clip.h"
// [ZE]: Include the optional driver interface and the timer for Xbox loading keepalives.
#ifdef HAVE_VIBERANT
#include "r_viberant/r_viberant.h"
#endif
#ifdef _UWP
#include "../i_time.h" // HWR_UWPLoadKeepAlive
#endif

#define R_FAKEFLOORS
#define HWPRECIP
//#define POLYSKY

// ==========================================================================
// the hardware driver object
// ==========================================================================
struct hwdriver_s hwdriver;

// [UWP]: Warm level resources before drawing and keep the network connection alive during Xbox loads.
#ifdef _UWP
// Level loading takes seconds on Xbox. A netgame server sends a client at most 32
// tics past the last one it acknowledged, and times out a client it doesn't hear
// from. Keep answering during Legacy GL's part of the load, at most once per
// tic, as the wipe and title-card loops already do.
void HWR_UWPLoadKeepAlive(void)
{
	static tic_t last = 0;
	tic_t now;
	if (!netgame)
		return;
	I_UpdateTime();
	now = I_GetTime();
	if (now == last)
		return;
	last = now;
	NetKeepAlive();
}

// Use renderer cache entry points: they include brightmaps, texture translation,
// terrain/sector no-Encore flags, and the active level's Encore colormap. For
// textures whose existing cache has only one remap variant, first sidedef/sector
// use is the common case; view-dependent FOF variants and animation remain lazy.
void HWR_UWPPrecacheLevel(boolean players_only)
{
	precise_t start;
	INT32 walls = 0, flats = 0, models = 0, modeltextures = 0;
	size_t i;
	if (dedicated || rendermode != render_opengl)
		return;
	start = I_GetPreciseTime();
	// Match the first view's palette mode before generating textures, otherwise
	// its mode transition would immediately flush this warm-up.
	HWR_UpdatePaletteRendering();
	if (!players_only)
	{
		UINT8 *wallseen = Z_Calloc(numtextures, PU_STATIC, NULL);
		UINT8 *flatseen = Z_Calloc(numlevelflats, PU_STATIC, NULL);
		for (i = 0; i < numsides; i++)
		{
			const INT32 base[3] = {sides[i].toptexture, sides[i].midtexture, sides[i].bottomtexture};
			INT32 j;
			for (j = 0; j < 3; j++)
			{
				INT32 tex;
				if (base[j] <= 0 || base[j] >= numtextures)
					continue;
				tex = texturetranslation[base[j]];
				if (tex <= 0 || tex >= numtextures || wallseen[tex])
					continue;
				wallseen[tex] = 1;
				HWR_GetTexture(tex, base[j]);
				HWR_UWPLoadKeepAlive();
				walls++;
			}
		}
		// Control sectors are part of sectors[], so FOF floor/ceiling assets are
		// included. The owning view sector can choose another remap at draw time.
		for (i = 0; i < numsectors; i++)
		{
			const INT32 pic[2] = {sectors[i].floorpic, sectors[i].ceilingpic};
			INT32 ceiling;
			for (ceiling = 0; ceiling < 2; ceiling++)
			{
				boolean noencore;
				UINT8 key;
				if (pic[ceiling] == skyflatnum || pic[ceiling] < 0 || pic[ceiling] >= numlevelflats)
					continue;
				noencore = R_NoEncore(&sectors[i], &levelflats[pic[ceiling]], ceiling);
				key = noencore ? 2 : 1;
				if (flatseen[pic[ceiling]] & key)
					continue;
				flatseen[pic[ceiling]] |= key;
				HWR_GetLevelFlat(&levelflats[pic[ceiling]], noencore);
				HWR_UWPLoadKeepAlive();
				flats++;
			}
		}
		Z_Free(flatseen);
		Z_Free(wallseen);
	}
	HWR_UWPPrecacheModels(players_only, &models, &modeltextures);
	// No batch is in progress during loading. Don't leave a warm-up texture
	// selected for title-card drawing; subsequent draws select their own textures.
	HWR_SetCurrentTexture(NULL);
	HWD.pfnSetTexture(NULL);
	I_OutputMsg("VibeRant: precache (%s): %d wall textures, %d flats, %d models (%d model textures) in %.2f ms\n",
		players_only ? "players" : "level", walls, flats, models, modeltextures,
		(I_GetPreciseTime() - start) * 1000.0 / I_GetPrecisePrecision());
}
#endif

// ==========================================================================
//                                                                     PROTOS
// ==========================================================================


static void HWR_AddSprites(sector_t *sec);
static void HWR_ProjectSprite(mobj_t *thing);
#ifdef HWPRECIP
static void HWR_AddPrecipitationSprites(void);
static void HWR_ProjectPrecipitationSprite(precipmobj_t *thing);
#endif
static void HWR_ProjectBoundingBox(mobj_t *thing);
static void HWR_RollTransform(FTransform *tr, angle_t roll);

void HWR_AddTransparentFloor(levelflat_t *levelflat, extrasubsector_t *xsub, boolean isceiling, fixed_t fixedheight, INT32 lightlevel, INT32 alpha, sector_t *FOFSector, FBITFIELD blend, boolean fogplane, extracolormap_t *planecolormap);
void HWR_AddTransparentPolyobjectFloor(levelflat_t *levelflat, polyobj_t *polysector, boolean isceiling, fixed_t fixedheight,
                             INT32 lightlevel, INT32 alpha, sector_t *FOFSector, FBITFIELD blend, extracolormap_t *planecolormap);

boolean drawsky = true;

// ==========================================================================
//                                                               VIEW GLOBALS
// ==========================================================================
// Fineangles in the SCREENWIDTH wide window.
#define FIELDOFVIEW ANGLE_90
#define ABS(x) ((x) < 0 ? -(x) : (x))

static angle_t gl_clipangle;

// The viewangletox[viewangle + FINEANGLES/4] lookup
// maps the visible view angles to screen X coordinates,
// flattening the arc to a flat projection plane.
// There will be many angles mapped to the same X.
static INT32 gl_viewangletox[FINEANGLES/2];

// The xtoviewangleangle[] table maps a screen pixel
// to the lowest viewangle that maps back to x ranges
// from clipangle to -clipangle.
static angle_t gl_xtoviewangle[MAXVIDWIDTH+1];

// ==========================================================================
//                                                                    GLOBALS
// ==========================================================================

// uncomment to remove the plane rendering
#define DOPLANES
//#define DOWALLS

// test of drawing sky by polygons like in software with visplane, unfortunately
// this doesn't work since we must have z for pixel and z for texture (not like now with z = oow)
//#define POLYSKY

// test change fov when looking up/down but bsp projection messup :(
//#define NOCRAPPYMLOOK

// base values set at SetViewSize
static float gl_basecentery;
static float gl_basecenterx;

float gl_baseviewwindowy, gl_basewindowcentery;
float gl_baseviewwindowx, gl_basewindowcenterx;
float gl_viewwidth, gl_viewheight; // viewport clipping boundaries (screen coords)
float gl_viewwindowx;

static float gl_centerx, gl_centery;
static float gl_viewwindowy; // top left corner of view window
static float gl_windowcenterx; // center of view window, for projection
static float gl_windowcentery;

static float gl_pspritexscale, gl_pspriteyscale;

static seg_t *gl_curline;
static side_t *gl_sidedef;
static line_t *gl_linedef;
static sector_t *gl_frontsector;
static sector_t *gl_backsector;
// [ZE]: Track skybox passes so they can omit precipitation, hidden objects, and main-view diagnostics.
// Skybox views omit precipitation, RF_HIDEINSKYBOX things and primary-world diagnostics.
static boolean gl_skyboxview = false;

// --------------------------------------------------------------------------
//                                              STUFF FOR THE PROJECTION CODE
// --------------------------------------------------------------------------

FTransform atransform;
// duplicates of the main code, set after R_SetupFrame() passed them into sharedstruct,
// copied here for local use
static fixed_t dup_viewx, dup_viewy, dup_viewz;
static angle_t dup_viewangle;

static float gl_viewx, gl_viewy, gl_viewz;
float gl_viewsin, gl_viewcos;

// Maybe not necessary with the new T&L code (needs to be checked!)
static float gl_viewludsin, gl_viewludcos; // look up down kik test
static float gl_fovlud;

static angle_t gl_aimingangle;
static void HWR_SetTransformAiming(FTransform *trans, player_t *player, boolean skybox);

// Software draws a column of a wall only where the wall's top is above its bottom. A sector whose ceiling is below its
// floor (the sky barrier around Ice Paradise) therefore has no walls at all, and a wall whose top and bottom cross
// along a slope ends at the crossing. Legacy GL draws the quad whichever way up it is, so such a wall showed, upside
// down, where Software shows the sky. This cuts a wall (0 bottom left, 1 bottom right, 2 top right, 3 top left) down
// to the part whose top is above its bottom, and returns false when there is none.
static boolean HWR_ClipWallToUpright(FOutVector *v)
{
	const float left = v[3].y - v[0].y;
	const float right = v[2].y - v[1].y;
	float along;
	FOutVector bottom, top;

	if (left <= 0.0f && right <= 0.0f)
		return false;
	if (left >= 0.0f && right >= 0.0f)
		return true;

	// The top and the bottom cross part of the way along: the upright side is a triangle that ends there
	along = left / (left - right);
	bottom = v[0];
	bottom.x += (v[1].x - v[0].x) * along;
	bottom.y += (v[1].y - v[0].y) * along;
	bottom.z += (v[1].z - v[0].z) * along;
	bottom.s += (v[1].s - v[0].s) * along;
	bottom.t += (v[1].t - v[0].t) * along;
	top = v[3];
	top.x = bottom.x;
	top.y = bottom.y;
	top.z = bottom.z;
	top.s += (v[2].s - v[3].s) * along;
	top.t += (v[2].t - v[3].t) * along;

	if (left > 0.0f)
	{
		v[1] = bottom;
		v[2] = top;
	}
	else
	{
		v[0] = bottom;
		v[3] = top;
	}
	return true;
}

#ifdef HAVE_VIBERANT
static void HWR_RollSurface(FSurfaceInfo *surf, gl_vissprite_t *spr)
{
	const rollgeometry_t *g = (const rollgeometry_t *)spr->rollgeometry;
	const patchrotation_t *t = &g->transform;
	GLPatch_t *patch = (GLPatch_t *)spr->gpatch->hardware;
	float scale[2] = {patch->max_s / t->width, patch->max_t / t->height};
	INT32 data[16] = {t->ca, t->sa, t->xcenter, t->ycenter,
		t->canvaswidth, t->canvasheight, t->cropx, t->cropy,
		t->width, t->height, t->flip, 1, 0, 0, 0, 0};
	memcpy(surf->roll, data, sizeof(data));
	memcpy(surf->roll + 12, scale, sizeof(scale));
}
#endif

// [ZE]: Draws a sprite's quad. A rolled sprite carries its rotation to the VibeRant shader in the surface (see
// HWR_RollSurface), which upstream's plain HWR_ProcessPolygon call has no room for.
static void HWR_ProcessSpritePolygon(FSurfaceInfo *surf, FOutVector *quad, FBITFIELD flags, INT32 shader, gl_vissprite_t *spr)
{
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant() && spr->rollgeometry)
	{
		HWR_RollSurface(surf, spr);
		flags |= PF_RollSprite;
	}
#else
	(void)spr;
#endif
	HWR_ProcessPolygon(surf, quad, 4, flags, shader, false);
}

// Render stats
precise_t ps_hw_skyboxtime = 0;
precise_t ps_hw_nodesorttime = 0;
precise_t ps_hw_nodedrawtime = 0;
precise_t ps_hw_spritesorttime = 0;
precise_t ps_hw_spritedrawtime = 0;

// Render stats for batching
int ps_hw_numpolys = 0;
int ps_hw_numverts = 0;
int ps_hw_numcalls = 0;
int ps_hw_numshaders = 0;
int ps_hw_numtextures = 0;
int ps_hw_numpolyflags = 0;
int ps_hw_numcolors = 0;
precise_t ps_hw_batchsorttime = 0;
precise_t ps_hw_batchdrawtime = 0;

// [ZE]: Keep portal state and clipping helpers with the driver that draws stencil-masked destination views.
#ifdef HAVE_VIBERANT
#ifdef _UWP
precise_t ps_hw_portaltime = 0;
INT32 ps_hw_portals = 0;
#endif

typedef struct hwr_portal_s
{
	struct hwr_portal_s *next;
	line_t *entrance, *exit;
	FOutVector aperture[4];
	fixed_t x, y, z;
	angle_t yaw, angle1, angle2;
	boolean rendered;
} hwr_portal_t;

static INT32 *hwr_portalpartners; // PU_LEVEL; nulled by the zone allocator
static boolean hwr_maphasportals, hwr_portalsearch;
static INT32 hwr_portallevel;
#ifdef HAVE_VIBERANT
// Whether any sky (a skybox's view or a sky texture) has been drawn into the color buffer this frame for this player's
// view: only then does the void need filling black.
static boolean hwr_skydrawn;
#endif
static line_t *hwr_portalexit;
static float hwr_portalplane[4]; // world (x, height, map y)
static angle_t hwr_portalangle1, hwr_portalangle2;
static hwr_portal_t *hwr_portallist;

static double HWR_PortalSide(fixed_t x, fixed_t y)
{
	// side 0 (front) is the RIGHT of the directed exit: dy*x - dx*y.
	return (double)hwr_portalexit->dy * ((double)x - hwr_portalexit->v1->x)
		- (double)hwr_portalexit->dx * ((double)y - hwr_portalexit->v1->y);
}

static boolean HWR_PortalBBox(const fixed_t *box)
{
	return !hwr_portalexit || HWR_PortalSide(box[BOXLEFT], box[BOXTOP]) >= 0
		|| HWR_PortalSide(box[BOXLEFT], box[BOXBOTTOM]) >= 0
		|| HWR_PortalSide(box[BOXRIGHT], box[BOXTOP]) >= 0
		|| HWR_PortalSide(box[BOXRIGHT], box[BOXBOTTOM]) >= 0;
}

// One portal per entrance line, however many segs the nodebuilder split it into: each portal renders the whole
// destination view, so per-seg portals would render it once per seg. The aperture is the whole line.
static void HWR_CollectPortal(seg_t *seg)
{
	line_t *start = seg->linedef;
	line_t *dest = &lines[hwr_portalpartners[start-lines]];
	sector_t *front = start->frontsector;
	hwr_portal_t *portal;
	for (portal = hwr_portallist; portal; portal = portal->next)
		if (portal->entrance == start)
			return;
	portal = Z_Calloc(sizeof(*portal), PU_STATIC, NULL);
	// Keep Software's centers and fixed-point polar transform exactly.
	fixed_t sx = (start->v1->x + start->v2->x)/2;
	fixed_t sy = (start->v1->y + start->v2->y)/2;
	fixed_t dx = (dest->v1->x + dest->v2->x)/2;
	fixed_t dy = (dest->v1->y + dest->v2->y)/2;
	angle_t rotation = R_PointToAngle2(0,0,dest->dx,dest->dy)
		- R_PointToAngle2(start->dx,start->dy,0,0);
	fixed_t distance = R_PointToDist2(sx,sy,viewx,viewy);
	angle_t angle = R_PointToAngle2(sx,sy,viewx,viewy) + rotation;
	const fixed_t x1 = start->v1->x, y1 = start->v1->y;
	const fixed_t x2 = start->v2->x, y2 = start->v2->y;
	// The line's ends as seen from this view, in the destination's frame; as in HWR_AddLine, v1 is the left end
	// of a front side
	const angle_t a1 = R_PointToAngle64(x1, y1), a2 = R_PointToAngle64(x2, y2);
	portal->entrance = start;
	portal->exit = dest;
	portal->x = dx + FixedMul(FINECOSINE(angle>>ANGLETOFINESHIFT),distance);
	portal->y = dy + FixedMul(FINESINE(angle>>ANGLETOFINESHIFT),distance);
	portal->z = viewz + dest->frontsector->floorheight - front->floorheight;
	portal->yaw = viewangle + rotation;
	portal->angle1 = a1 + rotation;
	portal->angle2 = a2 + rotation;
	portal->aperture[0].x = portal->aperture[3].x = FIXED_TO_FLOAT(x1);
	portal->aperture[1].x = portal->aperture[2].x = FIXED_TO_FLOAT(x2);
	portal->aperture[0].z = portal->aperture[3].z = FIXED_TO_FLOAT(y1);
	portal->aperture[1].z = portal->aperture[2].z = FIXED_TO_FLOAT(y2);
	portal->aperture[0].y = FIXED_TO_FLOAT(P_GetZAt(front->f_slope,x1,y1,front->floorheight));
	portal->aperture[1].y = FIXED_TO_FLOAT(P_GetZAt(front->f_slope,x2,y2,front->floorheight));
	// r_segs captures topfrac from the front ceiling, even when it is SKY.
	// SKY changes plane/wall-tier marking, not worldtop: no infinite extension.
	portal->aperture[3].y = FIXED_TO_FLOAT(P_GetZAt(front->c_slope,x1,y1,front->ceilingheight));
	portal->aperture[2].y = FIXED_TO_FLOAT(P_GetZAt(front->c_slope,x2,y2,front->ceilingheight));
	// Append in BSP front-to-back order. Nearer aperture depth then rejects
	// masks for farther siblings where their screen projections overlap.
	if (!hwr_portallist)
		hwr_portallist = portal;
	else
	{
		hwr_portal_t *tail = hwr_portallist;
		while (tail->next) tail = tail->next;
		tail->next = portal;
	}
}
#endif

boolean gl_init = false;
boolean gl_maploaded = false;
boolean gl_sessioncommandsadded = false;
boolean gl_shadersavailable = true;

// ==========================================================================
// Lighting
// ==========================================================================

static boolean HWR_UseShader(void)
{
	return (cv_glshaders.value && gl_shadersavailable);
}

// [ZE]: Palette rendering, from SRB2: whether it's on
static boolean gl_palette_rendering_state = false;

boolean HWR_ShouldUsePaletteRendering(void)
{
	return gl_palette_rendering_state;
}

// [ZE]: Turns palette rendering on or off to follow its setting, which needs shaders and a driver that has it.
// Textures are made again in the palette for the new state.
void HWR_UpdatePaletteRendering(void)
{
	const boolean wanted = (pMasterPalette != NULL && cv_glpaletterendering.value && HWR_UseShader()
		&& HWD.pfnSetScreenPalette && HWD.pfnSetPaletteLookup && HWD.pfnCreateLightTable);

	if (wanted == gl_palette_rendering_state)
		return;

	I_OutputMsg("VibeRant: palette rendering %s\n", wanted ? "on" : "off");
	gl_palette_rendering_state = wanted;
	HWD.pfnSetSpecialState(HWD_SET_PALETTE_RENDERING, wanted);

	// Every texture was made in the other palette
	HWR_ClearAllTextures();
	Z_FreeTag(PU_HWRCACHE);
	Z_FreeTag(PU_HWRCACHE_UNLOCKED);

	// Sets the palettes for the new state, without a flash, which ST_doPaletteStuff sets again if needed
	st_palette = 0;
	V_SetPalette(0);
}

boolean HWR_OverrideObjectLightLevel(mobj_t *thing, INT32 *lightlevel)
{
	if (R_ThingIsFullBright(thing))
		*lightlevel = 255;
	else if (R_ThingIsFullDark(thing))
		*lightlevel = 0;
	else if (thing->renderflags & RF_ABSOLUTELIGHTLEVEL)
		*lightlevel = R_ThingLightLevel(thing);
	else
		return false;

	return true;
}

void HWR_ObjectLightLevelPost(gl_vissprite_t *spr, const sector_t *sector, INT32 *lightlevel, boolean model)
{
	const boolean semibright = R_ThingIsSemiBright(spr->mobj);
	const boolean papersprite = R_ThingIsPaperSprite(spr->mobj);

	*lightlevel += R_ThingLightLevel(spr->mobj);

	if (maplighting.directional == true && P_SectorUsesDirectionalLighting(sector))
	{
		if (model == false) // this is implemented by shader
		{
			fixed_t extralight = R_GetSpriteDirectionalLighting(
				papersprite
				? spr->angle + (spr->flip ? -ANGLE_90 : ANGLE_90)
				: R_PointToAngle(spr->mobj->x, spr->mobj->y) // fixme
			);

			// Less change in contrast in dark sectors
			extralight = FixedMul(extralight, min(max(0, *lightlevel), 255) * FRACUNIT / 255);

			if (papersprite)
			{
				// Papersprite contrast should match walls
				*lightlevel += FixedFloor(extralight + (FRACUNIT / 2)) / FRACUNIT;
			}
			else
			{
				// simple OGL approximation
				fixed_t tr = R_PointToDist(spr->mobj->x, spr->mobj->y);
				fixed_t xscale = FixedDiv((vid.width / 2) << FRACBITS, tr);

				// Less change in contrast at further distances, to counteract DOOM diminished light
				fixed_t n = FixedDiv(FixedMul(xscale, LIGHTRESOLUTIONFIX), ((MAXLIGHTSCALE-1) << LIGHTSCALESHIFT));
				extralight = FixedMul(extralight, min(n, FRACUNIT));

				// Contrast is stronger for normal sprites, stronger than wall lighting is at the same distance
				*lightlevel += FixedFloor((extralight * 2) + (FRACUNIT / 2)) / FRACUNIT;
			}
		}

		// Semibright objects will be made slightly brighter to compensate contrast
		if (semibright)
		{
			*lightlevel += 16;
		}
	}

	// [ZE]: Only an approximation of Software, which keeps the sector's light and moves a semibright sprite's distance
	// into the nearer half of the table: in a dim sector this is far brighter. VibeRant's shaders follow Software
	// (HWR_SemiBrightLight); without shaders nothing is lit by distance, and the approximation stays.
	if (semibright && (!HWR_VibeRant() || !HWR_UseShader()))
	{
		*lightlevel = 192 + (*lightlevel >> 1);
	}
}

// [ZE]: Marks a surface that HWR_Lighting has just lit as a semibright sprite's, for the driver
void HWR_SemiBrightLight(FSurfaceInfo *surface, mobj_t *thing)
{
	if (HWR_VibeRant() && HWR_UseShader() && R_ThingIsSemiBright(thing))
		surface->LightInfo.light_level |= HWR_LIGHT_SEMIBRIGHT;
}

// A bounded approximation of Software's inward fog boundary remapping. Cache
// only the camera sector's enclosing, neutral fog once per viewpoint; ordinary
// per-surface FOF lighting still uses the existing lightlists. Colored fog,
// water, outward fog and ambiguous overlapping volumes retain their old paths.
static sector_t *hwr_viewfog;

static boolean HWR_IsNeutralColormap(const extracolormap_t *colormap)
{
	return !colormap || (!(colormap->rgba & 0x00ffffff)
		&& !(colormap->fadergba & 0x00ffffff));
}

static sector_t *HWR_FindViewFog(void)
{
	ffloor_t *rover;
	sector_t *control = NULL;
	// Shader fog remaps at its actual boundaries, including camera exit faces.
	if (HWR_VibeRant() && HWR_UseShader())
		return NULL;
	const UINT32 required = FOF_EXISTS|FOF_RENDERALL|FOF_FOG|FOF_INVERTPLANES
		|FOF_INVERTSIDES|FOF_DOUBLESHADOW;

	if (!viewsector)
		return NULL;

	for (rover = viewsector->ffloors; rover; rover = rover->next)
	{
		sector_t *candidate;
		if (!(rover->fofflags & FOF_EXISTS) || !(rover->fofflags & FOF_FOG)
			|| viewz <= P_GetFFloorBottomZAt(rover, viewx, viewy)
			|| viewz >= P_GetFFloorTopZAt(rover, viewx, viewy))
			continue;

		candidate = rover->master->frontsector;
		if ((rover->fofflags & required) != required
			|| (rover->fofflags & (FOF_NOSHADE|FOF_COLORMAPONLY|FOF_ALLSIDES|FOF_BOTHPLANES|FOF_SWIMMABLE|FOF_TRANSLUCENT))
			|| !HWR_IsNeutralColormap(candidate->extra_colormap)
			|| (control && control != candidate))
			return NULL;
		control = candidate;
	}
	return control;
}

static float HWR_ViewFogGain(void)
{
	// For a black tint Software uses 1 - alpha/24 (R_CreateLightTable).
	// Fold it into modulation so brightmaps cannot bypass the initial black.
	const extracolormap_t *colormap = hwr_viewfog->extra_colormap;
	return colormap ? max(0.0f, 1.0f - R_GetRgbaA(colormap->rgba) / 24.0f) : 1.0f;
}

// [ZE]: Match Software's level darkness after contrast, retaining fine light steps.
static INT32 HWR_AdjustLevelLight(INT32 level)
{
	const INT32 coarse = min(max(level, 0), 255) >> LIGHTSEGSHIFT;
	return level - (coarse - R_AdjustLightLevel(coarse)) * (1 << LIGHTSEGSHIFT);
}

// [ZE]: Software leaves masked midtextures unclipped between matching skies.
static void HWR_MidtextureSkyCuts(boolean polyobject, const sector_t *front,
	const sector_t *back, fixed_t polytop, fixed_t polybottom,
	fixed_t *highcut, fixed_t *lowcut)
{
	if (polyobject)
		return;
	if (front->ceilingpic == skyflatnum && back->ceilingpic == skyflatnum)
		*highcut = polytop;
	if (front->floorpic == skyflatnum && back->floorpic == skyflatnum)
		*lowcut = polybottom;
}

// [ZE]: Software has no ceiling or floor edge to clip a masked middle texture between two skies, so the texture
// shows over the sky wherever it rises past them. Here the sky planes' depth hid that part. Drawn ahead of them
// it stays: they write depth but no color, and nearer walls still cover it. This needs Batching on, which is what
// orders the draws; translucent middle textures are sorted with the other translucent walls and stay cut.
static FBITFIELD HWR_MidtextureBeforeSky(boolean polyobject, const sector_t *front,
	const sector_t *back, FBITFIELD blendmode)
{
	if (polyobject || !(blendmode & PF_Masked))
		return 0;
	if ((front->ceilingpic == skyflatnum && back->ceilingpic == skyflatnum)
		|| (front->floorpic == skyflatnum && back->floorpic == skyflatnum))
		return PF_BeforeSky;
	return 0;
}

void HWR_Lighting(FSurfaceInfo *Surface, INT32 light_level, extracolormap_t *colormap, boolean directional)
{
	RGBA_t poly_color, tint_color, fade_color;
	// [ZE]: Cap light and use the enclosing neutral fog colormap to dim the view from inside the volume.
	const boolean viewfog = hwr_viewfog && HWR_IsNeutralColormap(colormap);
	const boolean palette = HWR_ShouldUsePaletteRendering();

	if (viewfog)
	{
		light_level = min(light_level, hwr_viewfog->lightlevel);
		colormap = hwr_viewfog->extra_colormap;
		directional = false;
	}

	poly_color.rgba = 0xFFFFFFFF;
	tint_color.rgba = (colormap != NULL) ? (UINT32)colormap->rgba : GL_DEFAULTMIX;
	fade_color.rgba = (colormap != NULL) ? (UINT32)colormap->fadergba : GL_DEFAULTFOG;
	if (viewfog && !palette)
		tint_color.rgba = 0; // the neutral tint is applied once through modulation below

	// [ZE]: Clamp adjusted light before the shaderless square root too.
	light_level = min(max(light_level, 0), 255);

	// Crappy backup coloring if you can't do shaders
	if (!HWR_UseShader())
	{
		// be careful, this may get negative for high lightlevel values.
		float tint_alpha, fade_alpha;
		float red, green, blue;

		red = (float)poly_color.s.red;
		green = (float)poly_color.s.green;
		blue = (float)poly_color.s.blue;

		// 48 is just an arbritrary value that looked relatively okay.
		tint_alpha = (float)(sqrt(tint_color.s.alpha) * 48) / 255.0f;

		// 8 is roughly the brightness of the "close" color in Software, and 16 the brightness of the "far" color.
		// 8 is too bright for dark levels, and 16 is too dark for bright levels.
		// 12 is the compromise value. It doesn't look especially good anywhere, but it's the most balanced.
		// (Also, as far as I can tell, fade_color's alpha is actually not used in Software, so we only use light level.)
		fade_alpha = (float)(sqrt(255-light_level) * 12) / 255.0f;

		// Clamp the alpha values
		tint_alpha = min(max(tint_alpha, 0.0f), 1.0f);
		fade_alpha = min(max(fade_alpha, 0.0f), 1.0f);

		red = (tint_color.s.red * tint_alpha) + (red * (1.0f - tint_alpha));
		green = (tint_color.s.green * tint_alpha) + (green * (1.0f - tint_alpha));
		blue = (tint_color.s.blue * tint_alpha) + (blue * (1.0f - tint_alpha));

		red = (fade_color.s.red * fade_alpha) + (red * (1.0f - fade_alpha));
		green = (fade_color.s.green * fade_alpha) + (green * (1.0f - fade_alpha));
		blue = (fade_color.s.blue * fade_alpha) + (blue * (1.0f - fade_alpha));

		poly_color.s.red = (UINT8)red;
		poly_color.s.green = (UINT8)green;
		poly_color.s.blue = (UINT8)blue;
	}

	// [ZE]: Fold neutral fog attenuation into surface modulation so brightmaps dim in smooth lighting.
	if (viewfog && !palette)
	{
		const float gain = HWR_ViewFogGain();
		poly_color.s.red = (UINT8)(poly_color.s.red * gain);
		poly_color.s.green = (UINT8)(poly_color.s.green * gain);
		poly_color.s.blue = (UINT8)(poly_color.s.blue * gain);
	}

	Surface->PolyColor.rgba = poly_color.rgba;
	Surface->TintColor.rgba = tint_color.rgba;
	Surface->FadeColor.rgba = fade_color.rgba;

	Surface->LightInfo.light_level = light_level;
	Surface->LightInfo.fade_start = (colormap != NULL) ? colormap->fadestart : 0;
	Surface->LightInfo.fade_end = (colormap != NULL) ? colormap->fadeend : 31;

	Surface->LightInfo.directional = (maplighting.directional == true && directional == true);

	// [ZE]: palette rendering
	Surface->LightTableId = palette ? HWR_GetLightTableID(colormap) : 0;
}

UINT8 HWR_FogBlockAlpha(INT32 light, extracolormap_t *colormap) // Let's see if this can work
{
	RGBA_t realcolor, surfcolor;
	INT32 alpha;

	realcolor.rgba = (colormap != NULL) ? colormap->rgba : GL_DEFAULTMIX;

	if (cv_glshaders.value && gl_shadersavailable)
	{
		surfcolor.s.alpha = (255 - light);
	}
	else
	{
		light = light - (255 - light);

		// Don't go out of bounds
		if (light < 0)
			light = 0;
		else if (light > 255)
			light = 255;

		alpha = (realcolor.s.alpha*255)/25;

		// at 255 brightness, alpha is between 0 and 127, at 0 brightness alpha will always be 255
		surfcolor.s.alpha = (alpha*light) / (2*256) + 255-light;
	}

	return surfcolor.s.alpha;
}

// [ZE]: Whether a wall's or a slope's light offset goes in Software's steps. Upstream gives hardware a fine offset
// (hwLightOffset, in light levels) where Software has a coarse one (lightOffset, in light numbers: eight levels), for
// smoothness. VibeRant's shaders light a surface by Software's 32 light numbers (R_DoomColormap in shaders.hlsl), so
// there the fine offset was no smoother, only rounded another way: the light number was (level + fine) / 8 where
// Software has level / 8 + coarse, and about half of all offsets came out one light number, two colormap rows, off
// Software. Light 192 with an offset of -1 fell a whole step; with +7 it stayed. Software also leaves light under
// 8 and over 247 alone, where the fine rule's limits are 1 and 254. Without shaders light isn't cut into steps, and
// OpenGL's shaders have a smooth curve: both keep the fine offset.
static boolean HWR_SoftwareLightSteps(void)
{
	return HWR_VibeRant() && HWR_UseShader();
}

// [ZE]: A wall's light with Software's offset. The sector is the one whose lighting model says whether there is one:
// the seg's front sector, except for the side of a 3D floor (see HWR_SliceWallLight).
static FUINT HWR_StepWallLight(FUINT lightnum, const seg_t *seg, const sector_t *sector)
{
	INT16 finallight = lightnum;

	if (P_ApplyLightOffset(lightnum >> LIGHTSEGSHIFT, sector))
	{
		finallight += seg->lightOffset * (1 << LIGHTSEGSHIFT);

		if (finallight > 255) finallight = 255;
		if (finallight < 0) finallight = 0;
	}

	return (FUINT)finallight;
}

static FUINT HWR_CalcWallLight(FUINT lightnum, seg_t *seg)
{
	INT16 finallight = lightnum;

	if (seg != NULL && HWR_SoftwareLightSteps()) // [ZE]
		return HWR_StepWallLight(lightnum, seg, seg->frontsector);

	if (seg != NULL && P_ApplyLightOffsetFine(lightnum, seg->frontsector))
	{
		finallight += seg->hwLightOffset;

		if (finallight > 255) finallight = 255;
		if (finallight < 0) finallight = 0;
	}

	return (FUINT)finallight;
}

#ifdef HAVE_VIBERANT
// [ZE]: Software gives some walls no light offset at all, and with its steps (HWR_SoftwareLightSteps) those must have
// none here either: an offset of half a step or more is now always a whole step, where the fine one was often lost
// in the rounding. Under a light of a sector's light list, a solid wall (an upper, lower, or one-sided wall:
// R_RenderSegLoop) has no offset if the light has any colormap; a two-sided line's middle texture
// (R_RenderMaskedSegRange) has none if the colormap is fog; and a 3D floor's side (R_RenderThickSideRange) has none
// if the 3D floor is fog, the light is a fog block's, or the colormap is fog.
static boolean HWR_SoftwareSkipsWallOffset(const ffloor_t *pfloor, boolean solidwall, INT32 lightflags, const extracolormap_t *colormap)
{
	const boolean fogmap = (colormap != NULL && (colormap->flags & CMF_FOG));

	if (pfloor != NULL)
		return (pfloor->fofflags & FOF_FOG) || (lightflags & FOF_FOG) || fogmap;

	return solidwall ? (colormap != NULL) : fogmap;
}

// [ZE]: The light of a piece of a wall under a light list (HWR_SplitWall). With Software's steps, offsetsector is
// the sector whose lighting model gives the offset, or NULL where Software gives none (HWR_SoftwareSkipsWallOffset).
// It is the sector the light list is of: for the side of a 3D floor that is the sector the side is seen from, which
// isn't the seg's front sector where the 3D floor is in it (R_RenderThickSideRange's frontsector).
static FUINT HWR_SliceWallLight(FUINT lightnum, const sector_t *offsetsector)
{
	if (!HWR_SoftwareLightSteps())
		return HWR_CalcWallLight(lightnum, gl_curline);

	return offsetsector ? HWR_StepWallLight(lightnum, gl_curline, offsetsector) : lightnum;
}
#endif

// [ZE]: Without a light list, Software gives a two-sided line's middle texture, and a 3D floor's side, no offset
// where the sector's colormap is fog (a solid wall keeps its offset there). lightnum is the sector's light with the
// seg's offset, unless a fog 3D floor's has taken its place along with the colormap.
static FUINT HWR_FogColormapWallLight(FUINT lightnum, const extracolormap_t *colormap, const sector_t *sector)
{
	if (HWR_SoftwareLightSteps() && colormap != NULL && colormap == sector->extra_colormap && (colormap->flags & CMF_FOG))
		return sector->lightlevel;

	return lightnum;
}

// [ZE]: facesdown is Software's reverseLight (R_FindPlane): a slope's offset is worked out for a surface that faces
// up, and a ceiling or a 3D floor's underside on the same slope faces the other way from the light. This took
// "is a 3D floor plane" instead, which shaded a 3D floor's top the wrong way round and never turned a ceiling: the
// far side of Balloon Park's funnel, all 3D floor tops under a contrast of 48, was navy where Software has it light.
static FUINT HWR_CalcSlopeLight(FUINT lightnum, pslope_t *slope, const sector_t *sector, const boolean facesdown)
{
	INT16 finallight = lightnum;

	if (slope != NULL && sector != NULL && HWR_SoftwareLightSteps()) // [ZE]
	{
		if (P_ApplyLightOffset(lightnum >> LIGHTSEGSHIFT, sector))
		{
			const INT16 offset = slope->lightOffset * (1 << LIGHTSEGSHIFT);

			finallight += (facesdown && maplighting.directional ? -offset : offset);

			if (finallight > 255) finallight = 255;
			if (finallight < 0) finallight = 0;
		}
	}
	else if (slope != NULL && sector != NULL && P_ApplyLightOffsetFine(lightnum, sector))
	{
		finallight += (facesdown && maplighting.directional ? -slope->hwLightOffset : slope->hwLightOffset);

		if (finallight > 255) finallight = 255;
		if (finallight < 0) finallight = 0;
	}

	return (FUINT)finallight;
}

// ==========================================================================
//                                   FLOOR/CEILING GENERATION FROM SUBSECTORS
// ==========================================================================

#ifdef HAVE_VIBERANT
// [ZE]: Almost all subsectors have no horizons; avoid scanning their linedefs
// for every floor, ceiling and sky claim. PU_LEVEL clears the owner on teardown.
static UINT8 *hwr_horizonflags;
static boolean hwr_horizondirty = true;

void HWR_InvalidateHorizonCache(void)
{
	hwr_horizondirty = true;
}

static boolean HWR_SubsectorHasHorizon(const subsector_t *subsector)
{
	size_t i;
	INT32 j;
	if (!hwr_horizonflags || hwr_horizondirty)
	{
		Z_Free(hwr_horizonflags);
		Z_Calloc(numsubsectors * sizeof(*hwr_horizonflags), PU_LEVEL, &hwr_horizonflags);
		for (i = 0; i < numsubsectors; ++i)
		{
			const subsector_t *sub = &subsectors[i];
			const seg_t *seg = &segs[sub->firstline];
			for (j = 0; j < sub->numlines; ++j, ++seg)
				if (!seg->glseg && seg->linedef && seg->linedef->special == HORIZONSPECIAL)
				{
					hwr_horizonflags[i] = 1;
					break;
				}
		}
		hwr_horizondirty = false;
	}
	return hwr_horizonflags[subsector - subsectors] != 0;
}
#endif

#ifdef DOPLANES

// A two-sided line can be empty even when its sky ceiling heights differ.
// Software rejects such lines before drawing horizon spans; extending an
// opaque hardware floor anyway covers the sky behind translucent water.
static boolean HWR_ShouldExtendHorizon(seg_t *line, sector_t *front)
{
	sector_t temp, *back;
	boolean ceilingsky, floorsky;
	if (line->glseg || line->linedef->special != HORIZONSPECIAL)
		return false;
	if (!line->backsector)
		return true;
	back = R_FakeFlat(line->backsector, &temp, NULL, NULL, true);
	ceilingsky = front->ceilingpic == skyflatnum && back->ceilingpic == skyflatnum;
	floorsky = front->floorpic == skyflatnum && back->floorpic == skyflatnum;
	if (!ceilingsky && !floorsky)
		return true; // retain ordinary horizon behavior
	if (ceilingsky && floorsky && !R_IsDebugLine(line) && !line->polyseg
		&& !line->sidedef->midtexture && ((!front->ffloors && !back->ffloors)
			|| Tag_Compare(&front->tags, &back->tags)))
		return false; // Software's all-sky fast path

	// R_IsEmptyLine checks slope identity and all surface/lighting properties.
	// Shared slopes define the plane height independently of the base height.
	if ((ceilingsky || front->c_slope || front->ceilingheight == back->ceilingheight)
		&& (floorsky || front->f_slope || front->floorheight == back->floorheight)
		&& R_IsEmptyLine(line, front, back))
		return false;
	return true;
}


#ifdef HAVE_VIBERANT
// [ZE]: Software shows the sky only through sky surfaces and draws everything the level doesn't cover black, while
// Legacy GL draws the sky over the whole view first. A sky plane therefore writes depth without color (like
// HWR_DrawSkyWall) at its real position, claiming its pixels for the sky; VibeRant_FillVoid then blackens the pixels
// that no surface claimed. The height is per vertex for a slope.
static void HWR_SkyClaimVert(FOutVector *vert, float vx, float vy, float height, pslope_t *slope)
{
	vert->s = vert->t = 0.0f;
	vert->x = vx;
	vert->y = slope ? FIXED_TO_FLOAT(P_GetSlopeZAt(slope, FLOAT_TO_FIXED(vx), FLOAT_TO_FIXED(vy))) : height;
	vert->z = vy;
}

static void HWR_RenderSkyClaim(subsector_t *subsector, extrasubsector_t *xsub, fixed_t fixedheight, pslope_t *slope)
{
	static FOutVector *skyVerts = NULL;
	static UINT16 numAllocedSkyVerts = 0;
	polyvertex_t *pv;
	FSurfaceInfo Surf = {0};
	INT32 nrPlaneVerts, i;
	const float height = FIXED_TO_FLOAT(fixedheight);

	if (!xsub->planepoly)
		return;
	pv = xsub->planepoly->pts;
	nrPlaneVerts = xsub->planepoly->numpts;
	if (nrPlaneVerts < 3)
		return;
	if (!skyVerts || nrPlaneVerts > numAllocedSkyVerts)
	{
		numAllocedSkyVerts = (UINT16)nrPlaneVerts;
		Z_Free(skyVerts);
		Z_Malloc(numAllocedSkyVerts * sizeof (FOutVector), PU_LEVEL, &skyVerts);
	}
	for (i = 0; i < nrPlaneVerts; i++, pv++)
		HWR_SkyClaimVert(&skyVerts[i], pv->x, pv->y, height, slope);
	Surf.PolyColor.s.alpha = 255;
	HWR_SetCurrentTexture(NULL);
	VibeRant_SurfaceProbeSource("sky plane", -1);
	// The same state as HWR_DrawSkyWall, so the batcher keeps both together
	const FBITFIELD flags = PF_Invisible|PF_NoTexture|PF_Modulated|PF_Occlude|(HWR_UseShader() ? PF_ColorMapped : 0);
	const INT32 shader = HWR_UseShader() ? SHADER_WALL : SHADER_DEFAULT;
	HWR_ProcessPolygon(&Surf, skyVerts, nrPlaneVerts, flags, shader, false);
	drawsky = true;

	// Software extends a plane past a horizon line (special 41) to the horizon, and a sky plane's extension is sky:
	// Green Hills Zone's skies above its horizons. Claim the same extension that HWR_RenderPlane draws for other
	// planes: out to 27000 units, then a strip raised to eye level at 32768.
	if (HWR_SubsectorHasHorizon(subsector))
	{
		const float renderdist = 27000.0f, farrenderdist = 32768.0f;
		seg_t *line = &segs[subsector->firstline];
		for (i = 0; i < (INT32)subsector->numlines; i++, line++)
		{
			FOutVector horizonpts[6];
			vertex_t v;
			float dist, vx, vy, x1, y1, xd, yd;
			UINT8 numplanes, j;

			if (!HWR_ShouldExtendHorizon(line, gl_frontsector) || R_PointOnSegSide(dup_viewx, dup_viewy, line) != 0)
				continue;
			P_ClosestPointOnLine(viewx, viewy, line->linedef, &v);
			dist = FIXED_TO_FLOAT(R_PointToDist(v.x, v.y));
			x1 = ((polyvertex_t *)line->pv1)->x;
			y1 = ((polyvertex_t *)line->pv1)->y;
			xd = ((polyvertex_t *)line->pv2)->x - x1;
			yd = ((polyvertex_t *)line->pv2)->y - y1;
			// Split as HWR_RenderPlane does, so a sloped claim follows the slope as closely as the plane would
			dist = sqrtf((xd*xd) + (yd*yd)) / dist / 16.0f;
			numplanes = dist > 100.0f ? 100 : (UINT8)dist + 1;
			for (j = 0; j < numplanes; j++)
			{
				vx = x1 + xd * j / numplanes;
				vy = y1 + yd * j / numplanes;
				HWR_SkyClaimVert(&horizonpts[1], vx, vy, height, slope);
				dist = sqrtf(powf(vx - gl_viewx, 2) + powf(vy - gl_viewy, 2));
				HWR_SkyClaimVert(&horizonpts[0], (vx - gl_viewx) * renderdist / dist + gl_viewx,
					(vy - gl_viewy) * renderdist / dist + gl_viewy, height, slope);

				vx = x1 + xd * (j+1) / numplanes;
				vy = y1 + yd * (j+1) / numplanes;
				HWR_SkyClaimVert(&horizonpts[2], vx, vy, height, slope);
				dist = sqrtf(powf(vx - gl_viewx, 2) + powf(vy - gl_viewy, 2));
				HWR_SkyClaimVert(&horizonpts[3], (vx - gl_viewx) * renderdist / dist + gl_viewx,
					(vy - gl_viewy) * renderdist / dist + gl_viewy, height, slope);

				HWR_SkyClaimVert(&horizonpts[5], (horizonpts[0].x - gl_viewx) * farrenderdist / renderdist + gl_viewx,
					(horizonpts[0].z - gl_viewy) * farrenderdist / renderdist + gl_viewy, height, slope);
				horizonpts[5].y = gl_viewz;
				HWR_SkyClaimVert(&horizonpts[4], (horizonpts[3].x - gl_viewx) * farrenderdist / renderdist + gl_viewx,
					(horizonpts[3].z - gl_viewy) * farrenderdist / renderdist + gl_viewy, height, slope);
				horizonpts[4].y = gl_viewz;

				VibeRant_SurfaceProbeSource("sky horizon", (INT32)(line->linedef-lines));
				HWR_ProcessPolygon(&Surf, horizonpts, 6, flags, shader, false);
			}
		}
	}
}
#endif

// -----------------+
// HWR_RenderPlane  : Render a floor or ceiling convex polygon
// -----------------+
// [ZE]: Round the reciprocal product before adding offsets, as division did.
// Prevent a compiler from contracting it with an outer addition into an FMA.
static inline float HWR_PlaneScale(float value, float reciprocal)
{
#if defined(__clang__)
#pragma clang fp contract(off)
	return value * reciprocal;
#elif defined(__GNUC__) && __GNUC__ >= 12
	return __builtin_assoc_barrier(value * reciprocal);
#else
	volatile float rounded = value * reciprocal;
	return rounded;
#endif
}

// [ZE]: Dispatch plane invariants once; each emitted loop retains upstream's float
// grouping and double rotation, and only exact power-of-two divisors use reciprocals.
static void HWR_FillPlaneVerts(FOutVector *v3d, const polyvertex_t *pv, INT32 nrPlaneVerts,
	float height, boolean texflat, angle_t angle, pslope_t *slope, boolean pow2_dims,
	float fflatwidth, float fflatheight, float invw, float invh,
	float flatxref, float flatyref, float scrollx, float scrolly, double anglecos, double anglesin)
{
	INT32 i;
#define PLANE_LOOP(S, T, ROTATE, HEIGHT) do { \
	for (i = 0; i < nrPlaneVerts; i++, v3d++, pv++) \
	{ \
		const float vx = pv->x, vy = pv->y; \
		v3d->s = (S); \
		v3d->t = (T); \
		ROTATE; \
		v3d->x = vx; \
		v3d->y = (HEIGHT); \
		v3d->z = vy; \
	} \
} while (0)
#define PLANE_HEIGHT(S, T, ROTATE) do { \
	if (slope) \
		PLANE_LOOP(S, T, ROTATE, FIXED_TO_FLOAT(P_GetSlopeZAt(slope, FLOAT_TO_FIXED(vx), FLOAT_TO_FIXED(vy)))); \
	else \
		PLANE_LOOP(S, T, ROTATE, height); \
} while (0)
#define PLANE_ROTATION(S, T) do { \
	if (angle) \
		PLANE_HEIGHT(S, T, { \
			const float tempxsow = v3d->s; \
			const float tempytow = v3d->t; \
			v3d->s = (tempxsow * anglecos) - (tempytow * anglesin); \
			v3d->t = (tempxsow * anglesin) + (tempytow * anglecos); \
		}); \
	else \
		PLANE_HEIGHT(S, T, (void)0); \
} while (0)
	if (pow2_dims)
	{
		if (texflat)
			PLANE_ROTATION(HWR_PlaneScale(vx, invw) + scrollx, -(HWR_PlaneScale(vy, invh)) + scrolly);
		else
			PLANE_ROTATION((HWR_PlaneScale(vx, invw)) - flatxref + scrollx, flatyref - (HWR_PlaneScale(vy, invh)) + scrolly);
	}
	else
	{
		if (texflat)
			PLANE_ROTATION(vx / fflatwidth + scrollx, -(vy / fflatheight) + scrolly);
		else
			PLANE_ROTATION((vx / fflatwidth) - flatxref + scrollx, flatyref - (vy / fflatheight) + scrolly);
	}
#undef PLANE_ROTATION
#undef PLANE_HEIGHT
#undef PLANE_LOOP
}

static void HWR_RenderPlane(subsector_t *subsector, extrasubsector_t *xsub, boolean isceiling, fixed_t fixedheight, FBITFIELD PolyFlags, INT32 lightlevel, levelflat_t *levelflat, sector_t *FOFsector, UINT8 alpha, extracolormap_t *planecolormap)
{
	polyvertex_t *  pv;
	float           height; //constant y for all points on the convex flat polygon
	// [ZE]: Plane-loop write pointers now live in HWR_FillPlaneVerts.
	INT32             nrPlaneVerts;   //verts original define of convex flat polygon
	INT32             i;
	float           flatxref = 0.0f, flatyref = 0.0f; // [ZE]: Unused for texture flats.
	float fflatwidth = 64.0f, fflatheight = 64.0f;
	INT32 flatw = 64, flath = 64; // [ZE]: Exact dimensions decide whether reciprocals are exact.
	INT32 flatflag = 63;
	boolean texflat = false;
	float scrollx = 0.0f, scrolly = 0.0f, anglef = 0.0f;
	// [ZE]: Keep one pair of rotation factors for the entire plane.
	double anglecos = 1.0, anglesin = 0.0;
	angle_t angle = 0;
	FSurfaceInfo    Surf;
	float tempxsow, tempytow;
	pslope_t *slope = NULL;

	static FOutVector *planeVerts = NULL;
	static UINT16 numAllocedPlaneVerts = 0;

	INT32 shader = SHADER_DEFAULT;
	FOutVector *batchverts = NULL; // [ZE]: where the vertices are written while batching

	// no convex poly were generated for this subsector
	if (!xsub->planepoly)
		return;

	// Get the slope pointer to simplify future code
	if (FOFsector)
	{
		if (FOFsector->f_slope && !isceiling)
			slope = FOFsector->f_slope;
		else if (FOFsector->c_slope && isceiling)
			slope = FOFsector->c_slope;
	}
	else
	{
		if (gl_frontsector->f_slope && !isceiling)
			slope = gl_frontsector->f_slope;
		else if (gl_frontsector->c_slope && isceiling)
			slope = gl_frontsector->c_slope;
	}

	// Set fixedheight to the slope's height from our viewpoint, if we have a slope
	if (slope)
		fixedheight = P_GetSlopeZAt(slope, viewx, viewy);

	height = FIXED_TO_FLOAT(fixedheight);

	pv  = xsub->planepoly->pts;
	nrPlaneVerts = xsub->planepoly->numpts;

	if (nrPlaneVerts < 3)   //not even a triangle ?
		return;

#ifdef HAVE_VIBERANT
	// [ZE]: A 3D floor plane with the sky flat is sky in Software. Only the opaque draws made while walking the BSP
	// get here with a subsector; queued translucent ones draw after the void is filled.
	if (HWR_VibeRant() && subsector && levelflat == &levelflats[skyflatnum])
	{
		HWR_RenderSkyClaim(subsector, xsub, fixedheight, slope);
		return;
	}
#endif

	// [ZE]: Batched planes use their own storage. Keep the buffer for the optional lighting pass.
#ifndef ALAM_LIGHTING
	if (!currently_batching)
#endif
	if (!planeVerts || nrPlaneVerts > numAllocedPlaneVerts)
	{
		numAllocedPlaneVerts = (UINT16)nrPlaneVerts;
		Z_Free(planeVerts);
		Z_Malloc(numAllocedPlaneVerts * sizeof (FOutVector), PU_LEVEL, &planeVerts);
	}

	// set texture for polygon
	if (levelflat != NULL)
	{
		if (levelflat->type == LEVELFLAT_FLAT)
		{
			size_t len = W_LumpLength(levelflat->u.flat.lumpnum);
			size_t sflatsize = R_FlatDimensionsFromLumpSize(len);
			flatw = flath = (INT32)sflatsize; // [ZE]: Keep the integer dimensions too.
			fflatwidth = fflatheight = (double)sflatsize;
			flatflag = sflatsize-1;
		}
		else
		{
			if (levelflat->type == LEVELFLAT_TEXTURE)
			{
				fflatwidth = flatw = textures[levelflat->u.texture.num]->width; // [ZE]: Exact dimension.
				fflatheight = flath = textures[levelflat->u.texture.num]->height; // [ZE]: Exact dimension.
			}
			else if (levelflat->type == LEVELFLAT_PATCH || levelflat->type == LEVELFLAT_PNG)
			{
				fflatwidth = flatw = levelflat->width; // [ZE]: Exact dimension.
				fflatheight = flath = levelflat->height; // [ZE]: Exact dimension.
			}
			texflat = true;
		}
	}
	else // set no texture
		HWR_SetCurrentTexture(NULL);

	// [ZE]: Multiplying by these reciprocals is exact only for positive power-of-two dimensions.
	const boolean pow2_dims = flatw > 0 && (flatw & (flatw - 1)) == 0
		&& flath > 0 && (flath & (flath - 1)) == 0;
	const float invw = pow2_dims ? 1.0f / fflatwidth : 0.0f;
	const float invh = pow2_dims ? 1.0f / fflatheight : 0.0f;
	if (!texflat)
	{
		flatxref = pow2_dims ? HWR_PlaneScale((float)((fixed_t)pv->x & (~flatflag)), invw)
			: ((fixed_t)pv->x & (~flatflag)) / fflatwidth;
		flatyref = pow2_dims ? HWR_PlaneScale((float)((fixed_t)pv->y & (~flatflag)), invh)
			: ((fixed_t)pv->y & (~flatflag)) / fflatheight;
	}

	// transform
	if (FOFsector != NULL)
	{
		if (!isceiling) // it's a floor
		{
			scrollx = pow2_dims ? HWR_PlaneScale(FIXED_TO_FLOAT(FOFsector->floor_xoffs), invw)
				: FIXED_TO_FLOAT(FOFsector->floor_xoffs) / fflatwidth; // [ZE]: Exact reciprocal only.
			scrolly = pow2_dims ? HWR_PlaneScale(FIXED_TO_FLOAT(FOFsector->floor_yoffs), invh)
				: FIXED_TO_FLOAT(FOFsector->floor_yoffs) / fflatheight; // [ZE]: Exact reciprocal only.
			angle = FOFsector->floorpic_angle;
		}
		else // it's a ceiling
		{
			scrollx = pow2_dims ? HWR_PlaneScale(FIXED_TO_FLOAT(FOFsector->ceiling_xoffs), invw)
				: FIXED_TO_FLOAT(FOFsector->ceiling_xoffs) / fflatwidth; // [ZE]: Exact reciprocal only.
			scrolly = pow2_dims ? HWR_PlaneScale(FIXED_TO_FLOAT(FOFsector->ceiling_yoffs), invh)
				: FIXED_TO_FLOAT(FOFsector->ceiling_yoffs) / fflatheight; // [ZE]: Exact reciprocal only.
			angle = FOFsector->ceilingpic_angle;
		}
	}
	else if (gl_frontsector)
	{
		if (!isceiling) // it's a floor
		{
			scrollx = pow2_dims ? HWR_PlaneScale(FIXED_TO_FLOAT(gl_frontsector->floor_xoffs), invw)
				: FIXED_TO_FLOAT(gl_frontsector->floor_xoffs) / fflatwidth; // [ZE]: Exact reciprocal only.
			scrolly = pow2_dims ? HWR_PlaneScale(FIXED_TO_FLOAT(gl_frontsector->floor_yoffs), invh)
				: FIXED_TO_FLOAT(gl_frontsector->floor_yoffs) / fflatheight; // [ZE]: Exact reciprocal only.
			angle = gl_frontsector->floorpic_angle;
		}
		else // it's a ceiling
		{
			scrollx = pow2_dims ? HWR_PlaneScale(FIXED_TO_FLOAT(gl_frontsector->ceiling_xoffs), invw)
				: FIXED_TO_FLOAT(gl_frontsector->ceiling_xoffs) / fflatwidth; // [ZE]: Exact reciprocal only.
			scrolly = pow2_dims ? HWR_PlaneScale(FIXED_TO_FLOAT(gl_frontsector->ceiling_yoffs), invh)
				: FIXED_TO_FLOAT(gl_frontsector->ceiling_yoffs) / fflatheight; // [ZE]: Exact reciprocal only.
			angle = gl_frontsector->ceilingpic_angle;
		}
	}


	if (angle) // Only needs to be done if there's an altered angle
	{
		// [ZE]: Texture flats never read the reference coordinates.
		if (!texflat)
		{
			tempxsow = flatxref;
			tempytow = flatyref;
		}

		anglef = ANG2RAD(InvAngle(angle));
		// [ZE]: Compute the two rotation factors once after converting the angle to radians.
		anglecos = cos(anglef);
		anglesin = sin(anglef);

		// [ZE]: Only classic flats consume these reference coordinates.
		if (!texflat)
		{
			flatxref = (tempxsow * anglecos) - (tempytow * anglesin);
			flatyref = (tempxsow * anglesin) + (tempytow * anglecos);
		}
	}

	// [ZE]: Upstream's SETUP3DVERT loop now dispatches its invariant branches once.
	if (currently_batching)
		batchverts = HWR_BeginBatchPolygon(nrPlaneVerts);
	HWR_FillPlaneVerts(currently_batching ? batchverts : planeVerts, pv, nrPlaneVerts,
		height, texflat, angle, slope, pow2_dims, fflatwidth, fflatheight, invw, invh,
		flatxref, flatyref, scrollx, scrolly, anglecos, anglesin);

	if (!(PolyFlags & PF_Fog))
		lightlevel = HWR_CalcSlopeLight(lightlevel, slope, gl_frontsector, (FOFsector != NULL) != isceiling); // [ZE]: a 3D floor's top is its control sector's ceiling
	HWR_Lighting(&Surf, HWR_AdjustLevelLight(lightlevel), planecolormap, P_SectorUsesDirectionalLighting(gl_frontsector));

	if (PolyFlags & PF_EnvironmentTrans)
	{
		Surf.PolyColor.s.alpha = (UINT8)alpha;
		PolyFlags |= PF_Modulated;
	}
	else
		PolyFlags |= PF_Masked|PF_Modulated;

	if (HWR_UseShader())
	{
		if (PolyFlags & PF_Fog)
		// [ZE]: Allow fog planes to select the distance-lighting flag along with the fog shader.
		{
			shader = SHADER_FOG;
// [ZE]: Flag fog planes on the active driver so they use plane-distance lighting.
#ifdef HAVE_VIBERANT
			if (HWR_VibeRant())
				PolyFlags |= PF_FogPlane;
#endif
		}
		else if (PolyFlags & PF_Ripple)
			shader = SHADER_WATER;
		else
			shader = SHADER_FLOOR;

		PolyFlags |= PF_ColorMapped;
	}

// [ZE]: Identify the sector or subsector that supplied a plane for surface diagnostics.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
		VibeRant_SurfaceProbeSource(FOFsector ? "FOF plane" : isceiling ? "ceiling" : "floor",
			FOFsector ? (INT32)(FOFsector-sectors) : subsector ? (INT32)(subsector-subsectors) : -1);
#endif
	// [ZE]: The vertices are in the batch already when batching; upstream's call is for the other case.
	if (batchverts)
		HWR_CommitBatchPolygon(&Surf, nrPlaneVerts, PolyFlags, shader, false);
	else
		HWR_ProcessPolygon(&Surf, planeVerts, nrPlaneVerts, PolyFlags, shader, false);

// [ZE]: Horizon quads retain upstream's general setup macro.
#define SETUP3DVERT(vert, vx, vy) {\
		/* Hurdler: add scrolling texture on floor/ceiling */\
		if (texflat)\
		{\
			vert->s = (float)((vx) / fflatwidth) + scrollx;\
			vert->t = -(float)((vy) / fflatheight) + scrolly;\
		}\
		else\
		{\
			vert->s = (float)(((vx) / fflatwidth) - flatxref + scrollx);\
			vert->t = (float)(flatyref - ((vy) / fflatheight) + scrolly);\
		}\
\
		/* Need to rotate before translate */\
		if (angle) /* Only needs to be done if there's an altered angle */\
		{\
			tempxsow = vert->s;\
			tempytow = vert->t;\
			/* [ZE]: Reuse the rotation factors for each vertex to avoid repeated trigonometry. */ vert->s = (tempxsow * anglecos) - (tempytow * anglesin);\
			vert->t = (tempxsow * anglesin) + (tempytow * anglecos);\
		}\
\
		vert->x = (vx);\
		vert->y = height;\
		vert->z = (vy);\
\
		if (slope)\
		{\
			fixedheight = P_GetSlopeZAt(slope, FLOAT_TO_FIXED((vx)), FLOAT_TO_FIXED((vy)));\
			vert->y = FIXED_TO_FLOAT(fixedheight);\
		}\
}

	// [ZE]: Skip the per-edge scan on the active driver when the subsector has no horizon lines.
	if (subsector
#ifdef HAVE_VIBERANT
		&& (!HWR_VibeRant() || HWR_SubsectorHasHorizon(subsector))
#endif
	)
	{
		// Horizon lines
		FOutVector horizonpts[6];
		float dist, vx, vy;
		float x1, y1, xd, yd;
		UINT8 numplanes, j;
		vertex_t v; // For determining the closest distance from the line to the camera, to split render planes for minimum distortion;

		const float renderdist = 27000.0f; // How far out to properly render the plane
		const float farrenderdist = 32768.0f; // From here, raise plane to horizon level to fill in the line with some texture distortion

		seg_t *line = &segs[subsector->firstline];

		for (i = 0; i < subsector->numlines; i++, line++)
		{
			// [ZE]: Reject empty sky boundaries so opaque horizon extensions leave the sky visible behind translucent water.
			if (HWR_ShouldExtendHorizon(line, gl_frontsector) && R_PointOnSegSide(dup_viewx, dup_viewy, line) == 0)
			{
				P_ClosestPointOnLine(viewx, viewy, line->linedef, &v);
				dist = FIXED_TO_FLOAT(R_PointToDist(v.x, v.y));

				x1 = ((polyvertex_t *)line->pv1)->x;
				y1 = ((polyvertex_t *)line->pv1)->y;
				xd = ((polyvertex_t *)line->pv2)->x - x1;
				yd = ((polyvertex_t *)line->pv2)->y - y1;

				// Based on the seg length and the distance from the line, split horizon into multiple poly sets to reduce distortion
				dist = sqrtf((xd*xd) + (yd*yd)) / dist / 16.0f;
				if (dist > 100.0f)
					numplanes = 100;
				else
					numplanes = (UINT8)dist + 1;

				for (j = 0; j < numplanes; j++)
				{
					// Left side
					vx = x1 + xd * j / numplanes;
					vy = y1 + yd * j / numplanes;
					SETUP3DVERT((&horizonpts[1]), vx, vy);

					dist = sqrtf(powf(vx - gl_viewx, 2) + powf(vy - gl_viewy, 2));
					vx = (vx - gl_viewx) * renderdist / dist + gl_viewx;
					vy = (vy - gl_viewy) * renderdist / dist + gl_viewy;
					SETUP3DVERT((&horizonpts[0]), vx, vy);

					// Right side
					vx = x1 + xd * (j+1) / numplanes;
					vy = y1 + yd * (j+1) / numplanes;
					SETUP3DVERT((&horizonpts[2]), vx, vy);

					dist = sqrtf(powf(vx - gl_viewx, 2) + powf(vy - gl_viewy, 2));
					vx = (vx - gl_viewx) * renderdist / dist + gl_viewx;
					vy = (vy - gl_viewy) * renderdist / dist + gl_viewy;
					SETUP3DVERT((&horizonpts[3]), vx, vy);

					// Horizon fills
					vx = (horizonpts[0].x - gl_viewx) * farrenderdist / renderdist + gl_viewx;
					vy = (horizonpts[0].z - gl_viewy) * farrenderdist / renderdist + gl_viewy;
					SETUP3DVERT((&horizonpts[5]), vx, vy);
					horizonpts[5].y = gl_viewz;

					vx = (horizonpts[3].x - gl_viewx) * farrenderdist / renderdist + gl_viewx;
					vy = (horizonpts[3].z - gl_viewy) * farrenderdist / renderdist + gl_viewy;
					SETUP3DVERT((&horizonpts[4]), vx, vy);
					horizonpts[4].y = gl_viewz;

					// Draw
// [ZE]: Identify the linedef that supplied the horizon surface for diagnostics.
#ifdef HAVE_VIBERANT
					if (HWR_VibeRant())
						VibeRant_SurfaceProbeSource("horizon", (INT32)(line->linedef-lines));
#endif
					HWR_ProcessPolygon(&Surf, horizonpts, 6, PolyFlags, shader, true);
				}
			}
		}
	}

#ifdef ALAM_LIGHTING
	// add here code for dynamic lighting on planes
	HWR_PlaneLighting(planeVerts, nrPlaneVerts);
#endif
}

#ifdef POLYSKY
// this don't draw anything it only update the z-buffer so there isn't problem with
// wall/things upper that sky (map12)
static void HWR_RenderSkyPlane(extrasubsector_t *xsub, fixed_t fixedheight)
{
	polyvertex_t *pv;
	float height; //constant y for all points on the convex flat polygon
	FOutVector *v3d;
	INT32 nrPlaneVerts;   //verts original define of convex flat polygon
	INT32 i;

	// no convex poly were generated for this subsector
	if (!xsub->planepoly)
		return;

	height = FIXED_TO_FLOAT(fixedheight);

	pv  = xsub->planepoly->pts;
	nrPlaneVerts = xsub->planepoly->numpts;

	if (nrPlaneVerts < 3) // not even a triangle?
		return;

	if (nrPlaneVerts > MAXPLANEVERTICES) // FIXME: exceeds plVerts size
	{
		CONS_Debug(DBG_RENDER, "polygon size of %d exceeds max value of %d vertices\n", nrPlaneVerts, MAXPLANEVERTICES);
		return;
	}

	// transform
	v3d = planeVerts;
	for (i = 0; i < nrPlaneVerts; i++,v3d++,pv++)
	{
		v3d->s = 0.0f;
		v3d->t = 0.0f;
		v3d->x = pv->x;
		v3d->y = height;
		v3d->z = pv->y;
	}

	HWD.pfnDrawPolygon(NULL, planeVerts, nrPlaneVerts, PF_Invisible|PF_NoTexture|PF_Occlude);
}
#endif //polysky

#endif //doplanes

FBITFIELD HWR_GetBlendModeFlag(INT32 ast)
{
	switch (ast)
	{
		//case AST_COPY: -- intentionally defaults to translucent
		case AST_OVERLAY:
			return PF_Masked;
		case AST_ADD:
			return PF_Additive;
		case AST_SUBTRACT:
			return PF_ReverseSubtract;
		case AST_REVERSESUBTRACT:
			return PF_Subtractive;
		case AST_MODULATE:
			return PF_Multiplicative;
		default:
			return PF_Translucent;
	}

	return 0;
}

// [ZE]: Software falls back to normal translucency for overlay with alpha.
FBITFIELD HWR_GetBlendModeFlagWithAlpha(INT32 style, INT32 alpha)
{
	if (style == AST_OVERLAY && alpha < 255)
		return PF_Translucent;
	return HWR_GetBlendModeFlag(style);
}

UINT8 HWR_GetTranstableAlpha(INT32 transtablenum)
{
	transtablenum = max(min(transtablenum, tr_trans90), 0);

	switch (transtablenum)
	{
		case 0          : return 0xff;
		case tr_trans10 : return 0xe6;
		case tr_trans20 : return 0xcc;
		case tr_trans30 : return 0xb3;
		case tr_trans40 : return 0x99;
		case tr_trans50 : return 0x80;
		case tr_trans60 : return 0x66;
		case tr_trans70 : return 0x4c;
		case tr_trans80 : return 0x33;
		case tr_trans90 : return 0x19;
	}

	return 0xff;
}

FBITFIELD HWR_SurfaceBlend(INT32 style, INT32 transtablenum, FSurfaceInfo *pSurf)
{
	pSurf->PolyColor.s.alpha = 0xff;

	if (style == AST_MODULATE)
		return PF_Multiplicative;

	if (!transtablenum && !style)
		return PF_Masked;

	pSurf->PolyColor.s.alpha = HWR_GetTranstableAlpha(transtablenum);
	// [ZE]: Use the sampled alpha to let a partly transparent overlay blend with the background.
	return HWR_GetBlendModeFlagWithAlpha(style, pSurf->PolyColor.s.alpha);
}

FBITFIELD HWR_TranstableToAlpha(INT32 transtablenum, FSurfaceInfo *pSurf)
{
	if (!transtablenum)
	{
		pSurf->PolyColor.s.alpha = 0x00;
		return PF_Masked;
	}

	pSurf->PolyColor.s.alpha = HWR_GetTranstableAlpha(transtablenum);
	return PF_Translucent;
}

static void HWR_AddTransparentWall(FOutVector *wallVerts, FSurfaceInfo *pSurf, INT32 texnum, INT32 basetexnum, FBITFIELD blend, boolean fogwall, INT32 lightlevel, extracolormap_t *wallcolormap);

// [ZE]: Fog lines tint scenery instead of drawing their midtexture.
// Software follows opaque texture columns; this fills the whole rectangle.
static boolean HWR_MidtextureFog(boolean polyobject, boolean tripwire,
	const line_t *line, const sector_t *front, FOutVector *verts,
	FSurfaceInfo *surf, INT32 light, extracolormap_t *colormap)
{
	if (polyobject || tripwire || line->blendmode != AST_FOG)
		return false;
	if (R_GetLinedefTransTable(line->alpha) != NUMTRANSMAPS)
	{
		surf->PolyColor.s.alpha = HWR_FogBlockAlpha(front->lightlevel, front->extra_colormap);
		HWR_AddTransparentWall(verts, surf, 0, 0, PF_Fog|PF_NoTexture, true, light, colormap);
	}
	return true;
}

// ==========================================================================
// Wall generation from subsector segs
// ==========================================================================

/*
   wallVerts order is :
		3--2
		| /|
		|/ |
		0--1
*/

//
// HWR_ProjectWall
//
static void HWR_ProjectWall(FOutVector *wallVerts, FSurfaceInfo *pSurf, FBITFIELD blendmode, INT32 lightlevel, extracolormap_t *wallcolormap)
{
	INT32 shader = SHADER_DEFAULT;

	// [ZE]: Apply gameplay darkness when lighting the wall.
	HWR_Lighting(pSurf, HWR_AdjustLevelLight(lightlevel), wallcolormap, P_SectorUsesDirectionalLighting(gl_frontsector));

	if (HWR_UseShader())
	{
		shader = SHADER_WALL;
		blendmode |= PF_ColorMapped;
	}

// [ZE]: Identify the source linedef and distinguish visible walls from sky occluders in diagnostics.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
		VibeRant_SurfaceProbeSource(blendmode & PF_Invisible ? "sky occluder" : "wall",
			gl_curline && gl_curline->linedef ? (INT32)(gl_curline->linedef-lines) : -1);
#endif
	HWR_ProcessPolygon(pSurf, wallVerts, 4, blendmode|PF_Modulated|PF_Occlude, shader, false);
}

// ==========================================================================
//                                                          BSP, CULL, ETC..
// ==========================================================================

//
// HWR_SplitWall
//
#ifdef HAVE_VIBERANT
// [ZE]: Set by HWR_ProcessSeg around the light splits of the walls Software treats as solid: upper and lower walls
// and one-sided walls. Software's column drawer leaves the part of such a wall inside a solid 3D floor's thickness
// (FOF_CUTSOLIDS) undrawn, expecting the 3D floor to cover it, but the column is closed all the same: nothing
// farther is drawn there. Where the 3D floor has holes, as Green Hills Zone's see-through grates do, that leaves
// Software's empty pixels (black, or HOM's flash). Legacy GL cuts the wall the same way, then showed the level
// behind through the holes. HWR_SplitWall fills each cut opaque black instead, in the wall's plane, so the 3D floor
// and anything else nearer still draw in front of it. The cut goes through HWR_DrawWallLightSlice like the wall's
// own pieces (hwr_voidslice), clipped to the original wall: a cut reaching below the wall, or below an earlier
// cut that already took the rest of it, as with stacked 3D floors, must not draw outside the wall.
static boolean hwr_splitvoid, hwr_voidslice;

static void HWR_DrawCutVoid(const FOutVector *piece)
{
	FOutVector v[4];
	FSurfaceInfo surf = {0};
	INT32 i;
	memset(v, 0, sizeof v);
	for (i = 0; i < 4; ++i)
	{
		v[i].x = piece[i].x;
		v[i].y = piece[i].y;
		v[i].z = piece[i].z;
	}
	surf.PolyColor.s.alpha = 255; // black
	HWR_SetCurrentTexture(NULL);
	VibeRant_SurfaceProbeSource("cut void", (INT32)(gl_curline->linedef-lines));
	HWR_ProcessPolygon(&surf, v, 4, PF_NoTexture|PF_Modulated|PF_Occlude, SHADER_DEFAULT, false);
}
#endif

#ifdef HAVE_VIBERANT
// Intersect each light band with the ORIGINAL wall. A band can miss one end
// of a sloped wall entirely; drawing an inverted quad there fills a huge false
// triangle. Split at every crossing of the four linear height boundaries so
// min(top)/max(bottom) are linear on each resulting span. No heap allocation.
static void HWR_DrawWallLightSlice(const FOutVector *original, float top, float endtop,
	float bot, float endbot, FSurfaceInfo *surf, INT32 texnum, INT32 basetexnum,
	FBITFIELD flags, FUINT lightnum, extracolormap_t *colormap, const sector_t *offsetsector)
{
	const UINT8 alpha = surf->PolyColor.s.alpha;
	const float heights[4][2] = {{original[3].y, original[2].y},
		{original[0].y, original[1].y}, {top, endtop}, {bot, endbot}};
	float cuts[8] = {0.0f, 1.0f};
	INT32 count = 2, i, j, span, end;
	const float gap0 = heights[0][0]-heights[1][0];
	const float gap1 = heights[0][1]-heights[1][1];
	const float peg0 = gap0 ? (original[0].t-original[3].t)/gap0
		: gap1 ? (original[1].t-original[2].t)/gap1 : 0.0f;
	const float peg1 = gap1 ? (original[1].t-original[2].t)/gap1 : peg0;

	for (i = 0; i < 4; ++i)
		for (j = i+1; j < 4; ++j)
		{
			const float d0 = heights[i][0]-heights[j][0];
			const float d1 = heights[i][1]-heights[j][1];
			if ((d0 < 0 && d1 > 0) || (d0 > 0 && d1 < 0))
			{
				const float cut = d0/(d0-d1);
				INT32 k = count;
				while (k > 0 && cuts[k-1] > cut) { cuts[k] = cuts[k-1]; --k; }
				cuts[k] = cut; ++count; // six pairs plus the two endpoints fit cuts[8]
			}
		}
	for (span = 1; span < count; ++span)
	{
		FOutVector piece[4];
		const float a = cuts[span-1], b = cuts[span], mid = (a+b)*0.5f;
		float h[4];
		if (!(b > a)) continue;
		for (i = 0; i < 4; ++i) h[i] = heights[i][0]+(heights[i][1]-heights[i][0])*mid;
		if (min(h[0], h[2]) <= max(h[1], h[3])) continue;
		for (end = 0; end < 2; ++end)
		{
			const float f = end ? b : a;
			const INT32 lower = end, upper = 3-end;
			const float peg = peg0+(peg1-peg0)*f;
			const float uvtop = original[3].t+(original[2].t-original[3].t)*f;
			for (i = 0; i < 4; ++i) h[i] = heights[i][0]+(heights[i][1]-heights[i][0])*f;
			piece[lower].x = piece[upper].x = original[0].x+(original[1].x-original[0].x)*f;
			piece[lower].z = piece[upper].z = original[0].z+(original[1].z-original[0].z)*f;
			piece[lower].s = original[0].s+(original[1].s-original[0].s)*f;
			piece[upper].s = original[3].s+(original[2].s-original[3].s)*f;
			piece[upper].y = min(h[0], h[2]);
			piece[lower].y = max(h[1], h[3]);
			// Coincident crossing endpoints may differ by float roundoff.
			if (piece[lower].y > piece[upper].y)
				piece[lower].y = piece[upper].y = (piece[lower].y+piece[upper].y)*0.5f;
			piece[upper].t = uvtop+(h[0]-piece[upper].y)*peg;
			piece[lower].t = uvtop+(h[0]-piece[lower].y)*peg;
		}
		surf->PolyColor.s.alpha = alpha;
#ifdef HAVE_VIBERANT
		if (hwr_voidslice)
			HWR_DrawCutVoid(piece);
		else
#endif
		if (flags & PF_Fog)
			HWR_AddTransparentWall(piece, surf, texnum, basetexnum, flags, true, lightnum, colormap);
		else if (flags & PF_EnvironmentTrans)
			HWR_AddTransparentWall(piece, surf, texnum, basetexnum, flags, false, HWR_SliceWallLight(lightnum, offsetsector), colormap);
		else
			HWR_ProjectWall(piece, surf, flags, HWR_SliceWallLight(lightnum, offsetsector), colormap);
	}
}
#endif


// [ZE]: Software draws a translucent middle texture, and a translucent 3D floor's side seen from a sector with no
// light list, at full brightness wherever the colormap isn't fog (R_RenderMaskedSegLoop, R_RenderThickSideRange).
// Legacy GL lit them like any wall, so glass and water sides in dim sectors darkened with distance.
static FUINT HWR_TranslucentWallLight(FUINT lightnum, const extracolormap_t *colormap)
{
	return (colormap && (colormap->flags & CMF_FOG)) ? lightnum : 255;
}

static void HWR_SplitWall(sector_t *sector, FOutVector *wallVerts, INT32 texnum, INT32 basetexnum, FSurfaceInfo* Surf, INT32 cutflag, ffloor_t *pfloor, FBITFIELD polyflags)
{
	/* SoM: split up and light walls according to the
	 lightlist. This may also include leaving out parts
	 of the wall that can't be seen */

	// [ZE]: Keep the first end's original heights for clipping and texture mapping.
	float realbot, top, bot;
	float realtop;
	float pegt, pegb, pegmul;
	float height = 0.0f, bheight = 0.0f;

	// [ZE]: Keep the second end's original heights for clipping and texture mapping.
	float endrealbot, endtop, endbot;
	float endrealtop;
	float endpegt, endpegb, endpegmul;
	float endheight = 0.0f, endbheight = 0.0f;

	// compiler complains when P_GetSlopeZAt is used in FLOAT_TO_FIXED directly
	// use this as a temp var to store P_GetSlopeZAt's return value each time
	fixed_t temp;

	fixed_t v1x = FLOAT_TO_FIXED(wallVerts[0].x);
	fixed_t v1y = FLOAT_TO_FIXED(wallVerts[0].z); // not a typo
	fixed_t v2x = FLOAT_TO_FIXED(wallVerts[1].x);
	fixed_t v2y = FLOAT_TO_FIXED(wallVerts[1].z); // not a typo

	INT32 solid, i;
	lightlist_t *  list = sector->lightlist;
	const UINT8 alpha = Surf->PolyColor.s.alpha;
#ifdef HAVE_VIBERANT
	FOutVector original[4];
	const sector_t *offsetsector = sector; // [ZE]: see HWR_SliceWallLight
	if (HWR_VibeRant())
		M_Memcpy(original, wallVerts, sizeof original);
#endif
	FUINT lightnum = sector->lightlevel;
	extracolormap_t *colormap = NULL;

	// [ZE]: Save the original top at the first end before stepping through the light bands.
	top = wallVerts[3].y;
	realtop = top;
	realbot = bot = wallVerts[0].y;
	pegt = wallVerts[3].t;
	pegb = wallVerts[0].t;
	pegmul = (pegb - pegt) / (top - bot);

	// [ZE]: Save the original top at the second end before stepping through the light bands.
	endtop = wallVerts[2].y;
	endrealtop = endtop;
	endrealbot = endbot = wallVerts[1].y;
	endpegt = wallVerts[2].t;
	endpegb = wallVerts[1].t;
	endpegmul = (endpegb - endpegt) / (endtop - endbot);

	for (i = 0; i < sector->numlights; i++)
	{
		if (endtop < endrealbot && top < realbot)
			return;

		if (!(list[i].flags & FOF_NOSHADE))
		{
			if (pfloor && (pfloor->fofflags & FOF_FOG))
			{
				lightnum = pfloor->master->frontsector->lightlevel;
				colormap = pfloor->master->frontsector->extra_colormap;
			}
			else
			{
				lightnum = *list[i].lightlevel;
				colormap = *list[i].extra_colormap;
				// [ZE]: The translucent middle texture, whose pieces Software lights the same way
				if (!pfloor && cutflag == FOF_TRANSLUCENT && !(list[i].flags & FOF_FOG))
					lightnum = HWR_TranslucentWallLight(lightnum, colormap);
			}
#ifdef HAVE_VIBERANT
			// [ZE]: hwr_splitvoid is set around the walls Software treats as solid
			offsetsector = HWR_SoftwareSkipsWallOffset(pfloor, hwr_splitvoid, list[i].flags, colormap) ? NULL : sector;
#endif
		}

		solid = false;

		if ((sector->lightlist[i].flags & FOF_CUTSOLIDS) && !(cutflag & FOF_EXTRA))
			solid = true;
		else if ((sector->lightlist[i].flags & FOF_CUTEXTRA) && (cutflag & FOF_EXTRA))
		{
			if (sector->lightlist[i].flags & FOF_EXTRA)
			{
				if ((sector->lightlist[i].flags & (FOF_FOG|FOF_SWIMMABLE)) == (cutflag & (FOF_FOG|FOF_SWIMMABLE))) // Only merge with your own types
					solid = true;
			}
			else
				solid = true;
		}
		else
			solid = false;

		temp = P_GetLightZAt(&list[i], v1x, v1y);
		height = FIXED_TO_FLOAT(temp);
		temp = P_GetLightZAt(&list[i], v2x, v2y);
		endheight = FIXED_TO_FLOAT(temp);
		if (solid)
		{
			temp = P_GetFFloorBottomZAt(list[i].caster, v1x, v1y);
			bheight = FIXED_TO_FLOAT(temp);
			temp = P_GetFFloorBottomZAt(list[i].caster, v2x, v2y);
			endbheight = FIXED_TO_FLOAT(temp);
		}

		if (endheight >= endtop && height >= top)
		{
#ifdef HAVE_VIBERANT
			// [ZE]: Fill the cut black, from the 3D floor's bottom up to the wall that remains, within the wall
			if (HWR_VibeRant() && hwr_splitvoid && solid && (top > bheight || endtop > endbheight))
			{
				hwr_voidslice = true;
				HWR_DrawWallLightSlice(original, top, endtop, min(bheight, top), min(endbheight, endtop),
					Surf, texnum, basetexnum, polyflags, lightnum, colormap, offsetsector);
				hwr_voidslice = false;
				// The black unbound the wall's texture, which the rest of the wall's pieces draw with
				HWR_GetTexture(texnum, basetexnum);
			}
#endif
			if (solid && top > bheight)
				top = bheight;
			if (solid && endtop > endbheight)
				endtop = endbheight;
		}

		if (i + 1 < sector->numlights)
		{
			temp = P_GetLightZAt(&list[i+1], v1x, v1y);
			bheight = FIXED_TO_FLOAT(temp);
			temp = P_GetLightZAt(&list[i+1], v2x, v2y);
			endbheight = FIXED_TO_FLOAT(temp);
		}
		else
		{
			bheight = realbot;
			endbheight = endrealbot;
		}

		if (endbheight >= endtop && bheight >= top)
			continue;

		//Found a break;
		bot = bheight;

		// [ZE]: Clamp the first bottom in the polygon path and leave intersection clipping to the other path.
		if (!HWR_VibeRant() && bot < realbot)
			bot = realbot;

		endbot = endbheight;

		// [ZE]: Apply the same lower bound at the second end of the polygon.
		if (!HWR_VibeRant() && endbot < endrealbot)
			endbot = endrealbot;

		Surf->PolyColor.s.alpha = alpha;

// [ZE]: Clip the light band against the original wall when the active driver uses the slice path.
#ifdef HAVE_VIBERANT
		if (HWR_VibeRant())
			HWR_DrawWallLightSlice(original, top, endtop, bot, endbot, Surf, texnum, basetexnum, polyflags, lightnum, colormap, offsetsector);
		else
// [ZE]: Rebuild texture coordinates in the polygon path so wall texture alignment survives a light cut.
#endif
		{
			wallVerts[3].t = pegt + ((realtop - top) * pegmul);
			wallVerts[2].t = endpegt + ((endrealtop - endtop) * endpegmul);
			wallVerts[0].t = pegt + ((realtop - bot) * pegmul);
			wallVerts[1].t = endpegt + ((endrealtop - endbot) * endpegmul);

			// set top/bottom coords
			wallVerts[3].y = top;
			wallVerts[2].y = endtop;
			wallVerts[0].y = bot;
			wallVerts[1].y = endbot;

			if (polyflags & PF_Fog)
				HWR_AddTransparentWall(wallVerts, Surf, texnum, basetexnum, polyflags, true, lightnum, colormap);
			else if (polyflags & PF_EnvironmentTrans)
				HWR_AddTransparentWall(wallVerts, Surf, texnum, basetexnum, polyflags, false, HWR_CalcWallLight(lightnum, gl_curline), colormap);
			else
				HWR_ProjectWall(wallVerts, Surf, polyflags, HWR_CalcWallLight(lightnum, gl_curline), colormap);
		}

		top = bot;
		endtop = endbot;
	}

	bot = realbot;
	endbot = endrealbot;
	if (endtop <= endrealbot && top <= realbot)
		return;

	Surf->PolyColor.s.alpha = alpha;

// [ZE]: Clip the final light band against the original wall in the slice path as well.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
		HWR_DrawWallLightSlice(original, top, endtop, bot, endbot, Surf, texnum, basetexnum, polyflags, lightnum, colormap, offsetsector);
	else
// [ZE]: Rebuild the last band's texture coordinates from the original wall heights in the polygon path.
#endif
	{
		wallVerts[3].t = pegt + ((realtop - top) * pegmul);
		wallVerts[2].t = endpegt + ((endrealtop - endtop) * endpegmul);
		wallVerts[0].t = pegt + ((realtop - bot) * pegmul);
		wallVerts[1].t = endpegt + ((endrealtop - endbot) * endpegmul);

		// set top/bottom coords
		wallVerts[3].y = top;
		wallVerts[2].y = endtop;
		wallVerts[0].y = bot;
		wallVerts[1].y = endbot;

		if (polyflags & PF_Fog)
			HWR_AddTransparentWall(wallVerts, Surf, texnum, basetexnum, polyflags, true, lightnum, colormap);
		else if (polyflags & PF_EnvironmentTrans)
			HWR_AddTransparentWall(wallVerts, Surf, texnum, basetexnum, polyflags, false, HWR_CalcWallLight(lightnum, gl_curline), colormap);
		else
			HWR_ProjectWall(wallVerts, Surf, polyflags, HWR_CalcWallLight(lightnum, gl_curline), colormap);
	}
}

// HWR_DrawSkyWall
// Draw walls into the depth buffer so that anything behind is culled properly
static void HWR_DrawSkyWall(FOutVector *wallVerts, FSurfaceInfo *Surf)
{
	HWR_SetCurrentTexture(NULL);
	// no texture
	wallVerts[3].t = wallVerts[2].t = 0;
	wallVerts[0].t = wallVerts[1].t = 0;
	wallVerts[0].s = wallVerts[3].s = 0;
	wallVerts[2].s = wallVerts[1].s = 0;
	// this no longer sets top/bottom coords, this should be done before caling the function
	HWR_ProjectWall(wallVerts, Surf, PF_Invisible|PF_NoTexture, 255, NULL);
	// PF_Invisible so it's not drawn into the colour buffer
	// PF_NoTexture for no texture
	// PF_Occlude is set in HWR_ProjectWall to draw into the depth buffer
}

#ifdef HAVE_VIBERANT
// [ZE]: R_StoreWallRange leaves floorclip/ceilingclip at the front plane when a step has no
// wall texture. Software's visible back visplane bleeds across it, including slope-rounding slivers.
static UINT8 HWR_FlatBleeds(const sector_t *front, const sector_t *back,
	fixed_t x1, fixed_t y1, fixed_t x2, fixed_t y2, boolean lowertexture, boolean uppertexture,
	boolean polyseg, INT32 sky, fixed_t vx, fixed_t vy, fixed_t vz)
{
	UINT8 result = 0;
	if (polyseg || !back)
		return 0;
	if (!lowertexture && front->floorpic != sky && back->floorpic != sky
		&& P_GetSectorFloorZAt(back, vx, vy) < vz
		&& (P_GetSectorFloorZAt(back, x1, y1) > P_GetSectorFloorZAt(front, x1, y1)
			|| P_GetSectorFloorZAt(back, x2, y2) > P_GetSectorFloorZAt(front, x2, y2)))
		result |= 1; // Lower; literals keep this independently extractable by the regression harness.
	if (!uppertexture && front->ceilingpic != sky && back->ceilingpic != sky
		&& P_GetSectorCeilingZAt(back, vx, vy) > vz
		&& (P_GetSectorCeilingZAt(back, x1, y1) < P_GetSectorCeilingZAt(front, x1, y1)
			|| P_GetSectorCeilingZAt(back, x2, y2) < P_GetSectorCeilingZAt(front, x2, y2)))
		result |= 2; // Upper.
	return result;
}

// [ZE]: Duplicate HWR_RenderPlane's reference/scroll/rotation and SETUP3DVERT UV math.
// The first seg vertex substitutes for the polygon's first vertex (whole flat repeats only).
static void HWR_FlatBleedUV(FOutVector *vert, float refx, float refy,
	const levelflat_t *flat, const sector_t *sector, boolean ceiling)
{
	float width = 64.0f, height = 64.0f;
	INT32 flatflag = 63;
	boolean texflat = false;
	float xr, yr, sx, sy, tmp, anglef;
	double c = 1.0, s = 0.0;
	angle_t angle = ceiling ? sector->ceilingpic_angle : sector->floorpic_angle;
	if (flat->type == LEVELFLAT_FLAT)
	{
		size_t size = R_FlatDimensionsFromLumpSize(W_LumpLength(flat->u.flat.lumpnum));
		width = height = (double)size;
		flatflag = size - 1;
	}
	else
	{
		if (flat->type == LEVELFLAT_TEXTURE)
		{
			width = textures[flat->u.texture.num]->width;
			height = textures[flat->u.texture.num]->height;
		}
		else if (flat->type == LEVELFLAT_PATCH || flat->type == LEVELFLAT_PNG)
		{
			width = flat->width;
			height = flat->height;
		}
		texflat = true;
	}
	xr = (float)(((fixed_t)refx & ~flatflag) / width);
	yr = (float)(((fixed_t)refy & ~flatflag) / height);
	sx = FIXED_TO_FLOAT(ceiling ? sector->ceiling_xoffs : sector->floor_xoffs) / width;
	sy = FIXED_TO_FLOAT(ceiling ? sector->ceiling_yoffs : sector->floor_yoffs) / height;
	if (angle)
	{
		anglef = ANG2RAD(InvAngle(angle));
		c = cos(anglef);
		s = sin(anglef);
		tmp = xr;
		xr = tmp * c - yr * s;
		yr = tmp * s + yr * c;
	}
	if (texflat)
	{
		vert->s = (float)(vert->x / width) + sx;
		vert->t = -(float)(vert->z / height) + sy;
	}
	else
	{
		vert->s = (float)(vert->x / width - xr + sx);
		vert->t = (float)(yr - vert->z / height + sy);
	}
	if (angle)
	{
		tmp = vert->s;
		vert->s = tmp * c - vert->t * s;
		vert->t = tmp * s + vert->t * c;
	}
}

// [ZE]: A wall-plane continuation of the back flat, with its plane lighting and texel at each end.
static void HWR_DrawFlatBleed(boolean ceiling, fixed_t front1, fixed_t front2,
	fixed_t back1, fixed_t back2, const FOutVector *wall)
{
	sector_t *sector = gl_backsector;
	levelflat_t *flat = &levelflats[ceiling ? sector->ceilingpic : sector->floorpic];
	pslope_t *slope = ceiling ? sector->c_slope : sector->f_slope;
	INT32 offset = ceiling ? sector->ceilinglightlevel : sector->floorlightlevel;
	INT32 lightsec = ceiling ? sector->ceilinglightsec : sector->floorlightsec;
	boolean absolute = ceiling ? sector->ceilinglightabsolute : sector->floorlightabsolute;
	INT32 level = lightsec == -1 ? (absolute ? offset : max(0, min(255, sector->lightlevel + offset)))
		: sectors[lightsec].lightlevel;
	extracolormap_t *colormap = sector->extra_colormap;
	FSurfaceInfo Surf;
	FOutVector verts[4];
	FBITFIELD flags = PF_Occlude|PF_Masked|PF_Modulated;
	INT32 shader = SHADER_DEFAULT, i;
	if (sector->numlights)
	{
		fixed_t mx = FLOAT_TO_FIXED((wall[0].x + wall[1].x) * 0.5f);
		fixed_t my = FLOAT_TO_FIXED((wall[0].z + wall[1].z) * 0.5f);
		fixed_t height = ceiling ? P_GetSectorCeilingZAt(sector, mx, my) : P_GetSectorFloorZAt(sector, mx, my);
		INT32 light = R_GetPlaneLight(sector, height, false);
		if (lightsec == -1 && !absolute)
			level = max(0, min(255, *sector->lightlist[light].lightlevel + offset));
		colormap = *sector->lightlist[light].extra_colormap;
	}
	level = HWR_CalcSlopeLight(level, slope, sector, ceiling);
	HWR_Lighting(&Surf, HWR_AdjustLevelLight(level), colormap, P_SectorUsesDirectionalLighting(sector));
	HWR_GetLevelFlat(flat, R_NoEncore(sector, flat, ceiling));
	memcpy(verts, wall, sizeof verts);
	verts[0].y = FIXED_TO_FLOAT(ceiling ? min(back1, front1) : front1);
	verts[1].y = FIXED_TO_FLOAT(ceiling ? min(back2, front2) : front2);
	verts[2].y = FIXED_TO_FLOAT(ceiling ? front2 : max(back2, front2));
	verts[3].y = FIXED_TO_FLOAT(ceiling ? front1 : max(back1, front1));
	for (i = 0; i < 2; ++i)
	{
		HWR_FlatBleedUV(&verts[i], wall[0].x, wall[0].z, flat, sector, ceiling);
		verts[3-i].s = verts[i].s;
		verts[3-i].t = verts[i].t;
	}
	if (HWR_UseShader())
	{
		shader = SHADER_FLOOR;
		flags |= PF_ColorMapped;
	}
	VibeRant_SurfaceProbeSource("flat bleed", (INT32)(gl_linedef-lines));
	HWR_ProcessPolygon(&Surf, verts, 4, flags, shader, false);
}
#endif

//
// HWR_ProcessSeg
// A portion or all of a wall segment will be drawn, from startfrac to endfrac,
//  where 0 is the start of the segment, 1 the end of the segment
// Anything between means the wall segment has been clipped with solidsegs,
//  reducing wall overdraw to a minimum
//
static void HWR_ProcessSeg(void) // Sort of like GLWall::Process in GZDoom
{
	FOutVector wallVerts[4];
	v2d_t vs, ve; // start, end vertices of 2d line (view from above)

	fixed_t worldtop, worldbottom;
	fixed_t worldhigh = 0, worldlow = 0;
	fixed_t worldtopslope, worldbottomslope;
	fixed_t worldhighslope = 0, worldlowslope = 0;
	fixed_t v1x, v1y, v2x, v2y;

	GLMapTexture_t *grTex = NULL;
	float cliplow = 0.0f, cliphigh = 0.0f;
	INT32 gl_midtexture;
	fixed_t h, l; // 3D sides and 2s middle textures
	fixed_t hS, lS;

	FUINT lightnum = 255;
	extracolormap_t *colormap;
	FSurfaceInfo Surf;

	boolean tripwire;

	gl_sidedef = gl_curline->sidedef;
	gl_linedef = gl_curline->linedef;

	vs.x = ((polyvertex_t *)gl_curline->pv1)->x;
	vs.y = ((polyvertex_t *)gl_curline->pv1)->y;
	ve.x = ((polyvertex_t *)gl_curline->pv2)->x;
	ve.y = ((polyvertex_t *)gl_curline->pv2)->y;

	v1x = FLOAT_TO_FIXED(vs.x);
	v1y = FLOAT_TO_FIXED(vs.y);
	v2x = FLOAT_TO_FIXED(ve.x);
	v2y = FLOAT_TO_FIXED(ve.y);

#define SLOPEPARAMS(slope, end1, end2, normalheight) \
	end1 = P_GetZAt(slope, v1x, v1y, normalheight); \
	end2 = P_GetZAt(slope, v2x, v2y, normalheight);

	SLOPEPARAMS(gl_frontsector->c_slope, worldtop,    worldtopslope,    gl_frontsector->ceilingheight)
	SLOPEPARAMS(gl_frontsector->f_slope, worldbottom, worldbottomslope, gl_frontsector->floorheight)

	// remember vertices ordering
	//  3--2
	//  | /|
	//  |/ |
	//  0--1
	// make a wall polygon (with 2 triangles), using the floor/ceiling heights,
	// and the 2d map coords of start/end vertices
	wallVerts[0].x = wallVerts[3].x = vs.x;
	wallVerts[0].z = wallVerts[3].z = vs.y;
	wallVerts[2].x = wallVerts[1].x = ve.x;
	wallVerts[2].z = wallVerts[1].z = ve.y;

	// x offset the texture
	{
		fixed_t texturehpeg = gl_sidedef->textureoffset + gl_curline->offset;
		cliplow = (float)texturehpeg;
		cliphigh = (float)(texturehpeg + (gl_curline->flength*FRACUNIT));
	}

	tripwire = P_IsLineTripWire(gl_linedef);

	if (tripwire == false)
	{
		lightnum = HWR_CalcWallLight(gl_frontsector->lightlevel, gl_curline);
	}

	colormap = gl_frontsector->extra_colormap;

	if (gl_frontsector)
		Surf.PolyColor.s.alpha = 255;

	if (gl_backsector)
	{
		INT32 gl_toptexture = 0, gl_bottomtexture = 0;
		INT32 gl_basetoptexture = 0, gl_basebottomtexture = 0;
		// two sided line
		boolean bothceilingssky = false; // turned on if both back and front ceilings are sky
		boolean bothfloorssky = false; // likewise, but for floors

		SLOPEPARAMS(gl_backsector->c_slope, worldhigh, worldhighslope, gl_backsector->ceilingheight)
		SLOPEPARAMS(gl_backsector->f_slope, worldlow,  worldlowslope,  gl_backsector->floorheight)

		// hack to allow height changes in outdoor areas
		// This is what gets rid of the upper textures if there should be sky
		if (gl_frontsector->ceilingpic == skyflatnum
			&& gl_backsector->ceilingpic  == skyflatnum)
		{
			bothceilingssky = true;
		}

		// likewise, but for floors and upper textures
		if (gl_frontsector->floorpic == skyflatnum
			&& gl_backsector->floorpic == skyflatnum)
		{
			bothfloorssky = true;
		}

		if (!bothceilingssky)
		{
			gl_basetoptexture = gl_sidedef->toptexture;
			gl_toptexture = R_GetTextureNum(gl_basetoptexture);
		}
		if (!bothfloorssky)
		{
			gl_basebottomtexture = gl_sidedef->bottomtexture;
			gl_bottomtexture = R_GetTextureNum(gl_basebottomtexture);
		}

#ifdef HAVE_VIBERANT
		// [ZE]: Continue visible back flats across untextured steps, as Software does.
		if (HWR_VibeRant())
		{
			UINT8 bleed = HWR_FlatBleeds(gl_frontsector, gl_backsector, v1x, v1y, v2x, v2y,
				gl_bottomtexture != 0, gl_toptexture != 0, gl_curline->polyseg != NULL,
				skyflatnum, viewx, viewy, viewz);
			if (bleed & 1)
				HWR_DrawFlatBleed(false, worldbottom, worldbottomslope, worldlow, worldlowslope, wallVerts);
			if (bleed & 2)
				HWR_DrawFlatBleed(true, worldtop, worldtopslope, worldhigh, worldhighslope, wallVerts);
		}
#endif

		// check TOP TEXTURE
		if ((worldhighslope < worldtopslope || worldhigh < worldtop) && gl_toptexture)
		{
			{
				fixed_t texturevpegtop; // top

				grTex = HWR_GetTexture(gl_toptexture, gl_basetoptexture);

				// PEGGING
				if (gl_linedef->flags & ML_DONTPEGTOP)
					texturevpegtop = 0;
				else if (gl_linedef->flags & ML_SKEWTD)
					texturevpegtop = worldhigh + textureheight[gl_sidedef->toptexture] - worldtop;
				else
					texturevpegtop = gl_backsector->ceilingheight + textureheight[gl_sidedef->toptexture] - gl_frontsector->ceilingheight;

				texturevpegtop += gl_sidedef->rowoffset;

				// This is so that it doesn't overflow and screw up the wall, it doesn't need to go higher than the texture's height anyway
				texturevpegtop %= (textures[gl_toptexture]->height)<<FRACBITS;

				wallVerts[3].t = wallVerts[2].t = texturevpegtop * grTex->scaleY;
				wallVerts[0].t = wallVerts[1].t = (texturevpegtop + gl_frontsector->ceilingheight - gl_backsector->ceilingheight) * grTex->scaleY;
				wallVerts[0].s = wallVerts[3].s = cliplow * grTex->scaleX;
				wallVerts[2].s = wallVerts[1].s = cliphigh * grTex->scaleX;

				// Adjust t value for sloped walls
				if (!(gl_linedef->flags & ML_SKEWTD))
				{
					// Unskewed
					wallVerts[3].t -= (worldtop - gl_frontsector->ceilingheight) * grTex->scaleY;
					wallVerts[2].t -= (worldtopslope - gl_frontsector->ceilingheight) * grTex->scaleY;
					wallVerts[0].t -= (worldhigh - gl_backsector->ceilingheight) * grTex->scaleY;
					wallVerts[1].t -= (worldhighslope - gl_backsector->ceilingheight) * grTex->scaleY;
				}
				else if (gl_linedef->flags & ML_DONTPEGTOP)
				{
					// Skewed by top
					wallVerts[0].t = (texturevpegtop + worldtop - worldhigh) * grTex->scaleY;
					wallVerts[1].t = (texturevpegtop + worldtopslope - worldhighslope) * grTex->scaleY;
				}
				else
				{
					// Skewed by bottom
					wallVerts[0].t = wallVerts[1].t = (texturevpegtop + worldtop - worldhigh) * grTex->scaleY;
					wallVerts[3].t = wallVerts[0].t - (worldtop - worldhigh) * grTex->scaleY;
					wallVerts[2].t = wallVerts[1].t - (worldtopslope - worldhighslope) * grTex->scaleY;
				}
			}

			// set top/bottom coords
			wallVerts[3].y = FIXED_TO_FLOAT(worldtop);
			wallVerts[0].y = FIXED_TO_FLOAT(worldhigh);
			wallVerts[2].y = FIXED_TO_FLOAT(worldtopslope);
			wallVerts[1].y = FIXED_TO_FLOAT(worldhighslope);

			{
				FBITFIELD polyflags = PF_Masked;

				if (grTex->mipmap.flags & TF_TRANSPARENT)
					polyflags = PF_Environment;

				if (gl_frontsector->numlights)
				// [ZE]: Allow black fills where a solid 3D floor cuts the upper wall.
				{
#ifdef HAVE_VIBERANT
					hwr_splitvoid = true;
#endif
					HWR_SplitWall(gl_frontsector, wallVerts, gl_toptexture, gl_basetoptexture, &Surf, FOF_CUTLEVEL, NULL, polyflags);
// [ZE]: Clear the fill flag after splitting the upper wall so later surfaces keep their own rules.
#ifdef HAVE_VIBERANT
					hwr_splitvoid = false;
#endif
				}
				else if (grTex->mipmap.flags & TF_TRANSPARENT)
					HWR_AddTransparentWall(wallVerts, &Surf, gl_toptexture, gl_basetoptexture, polyflags, false, lightnum, colormap);
				else
					HWR_ProjectWall(wallVerts, &Surf, polyflags, lightnum, colormap);
			}
		}

		// check BOTTOM TEXTURE
		if ((
			worldlowslope > worldbottomslope ||
            worldlow > worldbottom) && gl_bottomtexture) //only if VISIBLE!!!
		{
			{
				fixed_t texturevpegbottom = 0; // bottom

				grTex = HWR_GetTexture(gl_bottomtexture, gl_basebottomtexture);

				// PEGGING
				if (!(gl_linedef->flags & ML_DONTPEGBOTTOM))
					texturevpegbottom = 0;
				else if (gl_linedef->flags & ML_SKEWTD)
					texturevpegbottom = worldbottom - worldlow;
				else
					texturevpegbottom = gl_frontsector->floorheight - gl_backsector->floorheight;

				texturevpegbottom += gl_sidedef->rowoffset;

				// This is so that it doesn't overflow and screw up the wall, it doesn't need to go higher than the texture's height anyway
				texturevpegbottom %= (textures[gl_bottomtexture]->height)<<FRACBITS;

				wallVerts[3].t = wallVerts[2].t = texturevpegbottom * grTex->scaleY;
				wallVerts[0].t = wallVerts[1].t = (texturevpegbottom + gl_backsector->floorheight - gl_frontsector->floorheight) * grTex->scaleY;
				wallVerts[0].s = wallVerts[3].s = cliplow * grTex->scaleX;
				wallVerts[2].s = wallVerts[1].s = cliphigh * grTex->scaleX;

				// Adjust t value for sloped walls
				if (!(gl_linedef->flags & ML_SKEWTD))
				{
					// Unskewed
					wallVerts[0].t -= (worldbottom - gl_frontsector->floorheight) * grTex->scaleY;
					wallVerts[1].t -= (worldbottomslope - gl_frontsector->floorheight) * grTex->scaleY;
					wallVerts[3].t -= (worldlow - gl_backsector->floorheight) * grTex->scaleY;
					wallVerts[2].t -= (worldlowslope - gl_backsector->floorheight) * grTex->scaleY;
				}
				else if (gl_linedef->flags & ML_DONTPEGBOTTOM)
				{
					// Skewed by bottom
					wallVerts[0].t = wallVerts[1].t = (texturevpegbottom + worldlow - worldbottom) * grTex->scaleY;
					//wallVerts[3].t = wallVerts[0].t - (worldlow - worldbottom) * grTex->scaleY; // no need, [3] is already this
					wallVerts[2].t = wallVerts[1].t - (worldlowslope - worldbottomslope) * grTex->scaleY;
				}
				else
				{
					// Skewed by top
					wallVerts[0].t = (texturevpegbottom + worldlow - worldbottom) * grTex->scaleY;
					wallVerts[1].t = (texturevpegbottom + worldlowslope - worldbottomslope) * grTex->scaleY;
				}
			}

			// set top/bottom coords
			wallVerts[3].y = FIXED_TO_FLOAT(worldlow);
			wallVerts[0].y = FIXED_TO_FLOAT(worldbottom);
			wallVerts[2].y = FIXED_TO_FLOAT(worldlowslope);
			wallVerts[1].y = FIXED_TO_FLOAT(worldbottomslope);

			{
				FBITFIELD polyflags = PF_Masked;

				if (grTex->mipmap.flags & TF_TRANSPARENT)
					polyflags = PF_Environment;

				if (gl_frontsector->numlights)
				// [ZE]: Allow black fills where a solid 3D floor cuts the lower wall.
				{
#ifdef HAVE_VIBERANT
					hwr_splitvoid = true;
#endif
					HWR_SplitWall(gl_frontsector, wallVerts, gl_bottomtexture, gl_basebottomtexture, &Surf, FOF_CUTLEVEL, NULL, polyflags);
// [ZE]: Clear the fill flag after splitting the lower wall.
#ifdef HAVE_VIBERANT
					hwr_splitvoid = false;
#endif
				}
				else if (grTex->mipmap.flags & TF_TRANSPARENT)
					HWR_AddTransparentWall(wallVerts, &Surf, gl_bottomtexture, gl_basebottomtexture, polyflags, false, lightnum, colormap);
				else
					HWR_ProjectWall(wallVerts, &Surf, polyflags, lightnum, colormap);
			}
		}
		gl_midtexture = R_GetTextureNum(gl_sidedef->midtexture);
		if (gl_midtexture)
		{
			FBITFIELD blendmode;
			sector_t *front, *back;
			fixed_t  popentop, popenbottom, polytop, polybottom, lowcut, highcut;
			fixed_t     texturevpeg = 0;
			INT32 repeats;

			if (gl_linedef->frontsector->heightsec != -1)
				front = &sectors[gl_linedef->frontsector->heightsec];
			else
				front = gl_linedef->frontsector;

			if (gl_linedef->backsector->heightsec != -1)
				back = &sectors[gl_linedef->backsector->heightsec];
			else
				back = gl_linedef->backsector;

			if (gl_sidedef->repeatcnt)
				repeats = 1 + gl_sidedef->repeatcnt;
			else if (gl_linedef->flags & ML_WRAPMIDTEX)
			{
				fixed_t high, low;

				if (front->ceilingheight > back->ceilingheight)
					high = back->ceilingheight;
				else
					high = front->ceilingheight;

				if (front->floorheight > back->floorheight)
					low = front->floorheight;
				else
					low = back->floorheight;

				repeats = (high - low)/textureheight[gl_sidedef->midtexture];
				if ((high-low)%textureheight[gl_sidedef->midtexture])
					repeats++; // tile an extra time to fill the gap -- Monster Iestyn
			}
			else
				repeats = 1;

			// SoM: a little note: This code re-arranging will
			// fix the bug in Nimrod map02. popentop and popenbottom
			// record the limits the texture can be displayed in.
			// polytop and polybottom, are the ideal (i.e. unclipped)
			// heights of the polygon, and h & l, are the final (clipped)
			// poly coords.

			// NOTE: With polyobjects, whenever you need to check the properties of the polyobject sector it belongs to,
			// you must use the linedef's backsector to be correct
			// From CB
			if (gl_curline->polyseg)
			{
				popentop = back->ceilingheight;
				popenbottom = back->floorheight;
			}
			else
            {
				popentop = min(worldtop, worldhigh);
				popenbottom = max(worldbottom, worldlow);
			}

			if (gl_linedef->flags & ML_NOSKEW)
			{
				if (gl_linedef->flags & ML_MIDPEG)
				{
					polybottom = max(front->floorheight, back->floorheight) + gl_sidedef->rowoffset;
					polytop = polybottom + textureheight[gl_midtexture]*repeats;
				}
				else
				{
					polytop = min(front->ceilingheight, back->ceilingheight) + gl_sidedef->rowoffset;
					polybottom = polytop - textureheight[gl_midtexture]*repeats;
				}
			}
			else if (gl_linedef->flags & ML_MIDPEG)
			{
				polybottom = popenbottom + gl_sidedef->rowoffset;
				polytop = polybottom + textureheight[gl_midtexture]*repeats;
			}
			else
			{
				polytop = popentop + gl_sidedef->rowoffset;
				polybottom = polytop - textureheight[gl_midtexture]*repeats;
			}
			// CB
			// NOTE: With polyobjects, whenever you need to check the properties of the polyobject sector it belongs to,
			// you must use the linedef's backsector to be correct
			if (gl_curline->polyseg)
			{
				lowcut = polybottom;
				highcut = polytop;
			}
			else
			{
				// The cut-off values of a linedef can always be constant, since every line has an absoulute front and or back sector
				lowcut = popenbottom;
				highcut = popentop;
			}

			// [ZE]: Keep the texture's own extent at shared sky edges so the middle texture remains visible.
			HWR_MidtextureSkyCuts(gl_curline->polyseg != NULL, gl_frontsector,
				gl_backsector, polytop, polybottom, &highcut, &lowcut);

			h = min(highcut, polytop);
			l = max(polybottom, lowcut);

			{
				// PEGGING
				if (gl_linedef->flags & ML_MIDPEG)
					texturevpeg = textureheight[gl_sidedef->midtexture]*repeats - h + polybottom;
				else
					texturevpeg = polytop - h;

				grTex = HWR_GetTexture(gl_midtexture, gl_sidedef->midtexture);

				// Check if we should flip tripwire texture vertically for unpegged tripwires
				if (R_ShouldFlipTripWire(gl_linedef))
				{
					// Flip texture coordinates vertically
					wallVerts[0].t = wallVerts[1].t = texturevpeg * grTex->scaleY;
					wallVerts[3].t = wallVerts[2].t = (h - l + texturevpeg) * grTex->scaleY;
				}
				else
				{
					wallVerts[3].t = wallVerts[2].t = texturevpeg * grTex->scaleY;
					wallVerts[0].t = wallVerts[1].t = (h - l + texturevpeg) * grTex->scaleY;
				}
				wallVerts[0].s = wallVerts[3].s = cliplow * grTex->scaleX;
				wallVerts[2].s = wallVerts[1].s = cliphigh * grTex->scaleX;
			}

			// set top/bottom coords
			// Take the texture peg into account, rather than changing the offsets past
			// where the polygon might not be.
			wallVerts[2].y = wallVerts[3].y = FIXED_TO_FLOAT(h);
			wallVerts[0].y = wallVerts[1].y = FIXED_TO_FLOAT(l);

			// Correct to account for slopes
			{
				fixed_t midtextureslant;

				if (gl_linedef->flags & ML_NOSKEW)
					midtextureslant = 0;
				else if (gl_linedef->flags & ML_MIDPEG)
					midtextureslant = worldlow < worldbottom
							  ? worldbottomslope-worldbottom
							  : worldlowslope-worldlow;
				else
					midtextureslant = worldtop < worldhigh
							  ? worldtopslope-worldtop
							  : worldhighslope-worldhigh;

				polytop += midtextureslant;
				polybottom += midtextureslant;

				highcut += worldtop < worldhigh
						 ? worldtopslope-worldtop
						 : worldhighslope-worldhigh;
				lowcut += worldlow < worldbottom
						? worldbottomslope-worldbottom
						: worldlowslope-worldlow;

				// Texture stuff
				// [ZE]: Restore the shared-sky extents after slope correction so sloped openings keep the same rule.
				HWR_MidtextureSkyCuts(gl_curline->polyseg != NULL, gl_frontsector,
					gl_backsector, polytop, polybottom, &highcut, &lowcut);

				h = min(highcut, polytop);
				l = max(polybottom, lowcut);

				{
					// PEGGING
					if (gl_linedef->flags & ML_MIDPEG)
						texturevpeg = textureheight[gl_sidedef->midtexture]*repeats - h + polybottom;
					else
						texturevpeg = polytop - h;
					
					// Apply tripwire flipping for slope correction as well
					if (R_ShouldFlipTripWire(gl_linedef))
					{
						// Flip texture coordinates vertically
						wallVerts[1].t = texturevpeg * grTex->scaleY;
						wallVerts[2].t = (h - l + texturevpeg) * grTex->scaleY;
					}
					else
					{
						wallVerts[2].t = texturevpeg * grTex->scaleY;
						wallVerts[1].t = (h - l + texturevpeg) * grTex->scaleY;
					}
				}

				wallVerts[2].y = FIXED_TO_FLOAT(h);
				wallVerts[1].y = FIXED_TO_FLOAT(l);
			}

			// set alpha for transparent walls
			// ooops ! this do not work at all because render order we should render it in backtofront order
			if (gl_linedef->blendmode && gl_linedef->blendmode != AST_FOG)
			{
				if (gl_linedef->alpha >= 0 && gl_linedef->alpha < FRACUNIT)
					blendmode = HWR_SurfaceBlend(gl_linedef->blendmode, R_GetLinedefTransTable(gl_linedef->alpha), &Surf);
				else
					blendmode = HWR_GetBlendModeFlag(gl_linedef->blendmode);
			}
			else if (gl_linedef->alpha >= 0 && gl_linedef->alpha < FRACUNIT)
				blendmode = HWR_TranstableToAlpha(R_GetLinedefTransTable(gl_linedef->alpha), &Surf);
			else
				blendmode = PF_Masked;

			if (gl_curline->polyseg && gl_curline->polyseg->translucency > 0)
			{
				if (gl_curline->polyseg->translucency >= NUMTRANSMAPS) // wall not drawn
				{
					Surf.PolyColor.s.alpha = 0x00; // This shouldn't draw anything regardless of blendmode
					blendmode = PF_Masked;
				}
				else
					blendmode = HWR_TranstableToAlpha(gl_curline->polyseg->translucency, &Surf);
			}

			// Render midtextures on two-sided lines with a z-buffer offset.
			// This will cause the midtexture appear on top, if a FOF overlaps with it.
			blendmode |= PF_Decal;
			// [ZE]: Draw eligible masked middle textures before sky depth can hide their overhang.
			blendmode |= HWR_MidtextureBeforeSky(gl_curline->polyseg != NULL, gl_frontsector, gl_backsector, blendmode);

			// [ZE]: Queue fog-style lines as fog over the middle texture's span so they tint the scene behind them.
			if (HWR_MidtextureFog(gl_curline->polyseg != NULL, tripwire,
				gl_linedef, gl_frontsector, wallVerts, &Surf, lightnum, colormap))
				; // Fog (including invisible fog) replaces the textured draw.
			else if (tripwire == false && gl_frontsector->numlights)
			{
				if (!(blendmode & PF_Masked))
					HWR_SplitWall(gl_frontsector, wallVerts, gl_midtexture, gl_sidedef->midtexture, &Surf, FOF_TRANSLUCENT, NULL, blendmode); // vanilla just uses PF_Masked here - if we run into any issues, maybe change to that
				else
				{
					HWR_SplitWall(gl_frontsector, wallVerts, gl_midtexture, gl_sidedef->midtexture, &Surf, FOF_CUTLEVEL, NULL, blendmode); // vanilla just uses PF_Masked here - if we run into any issues, maybe change to that
				}
			}
			else if (!(blendmode & PF_Masked))
				// [ZE]: Draw translucent middle walls at full brightness outside fog colormaps and preserve tripwire lighting.
				HWR_AddTransparentWall(wallVerts, &Surf, gl_midtexture, gl_sidedef->midtexture, blendmode, false,
					tripwire ? lightnum : HWR_TranslucentWallLight(HWR_FogColormapWallLight(lightnum, colormap, gl_frontsector), colormap), colormap);
			else
				// [ZE]: Preserve wall contrast in the driver's light steps when projecting this middle texture.
				HWR_ProjectWall(wallVerts, &Surf, blendmode, tripwire ? lightnum : HWR_FogColormapWallLight(lightnum, colormap, gl_frontsector), colormap);
		}

		// Sky culling
		// No longer so much a mess as before!
		if (!gl_curline->polyseg) // Don't do it for polyobjects
		{
			if (gl_frontsector->ceilingpic == skyflatnum)
			{
				if (gl_backsector->ceilingpic != skyflatnum) // don't cull if back sector is also sky
				{
					wallVerts[2].y = wallVerts[3].y = FIXED_TO_FLOAT(INT32_MAX); // draw to top of map space
					wallVerts[0].y = FIXED_TO_FLOAT(worldtop);
					wallVerts[1].y = FIXED_TO_FLOAT(worldtopslope);
					HWR_DrawSkyWall(wallVerts, &Surf);
				}
			}

			if (gl_frontsector->floorpic == skyflatnum)
			{
				if (gl_backsector->floorpic != skyflatnum) // don't cull if back sector is also sky
				{
					wallVerts[3].y = FIXED_TO_FLOAT(worldbottom);
					wallVerts[2].y = FIXED_TO_FLOAT(worldbottomslope);
					wallVerts[0].y = wallVerts[1].y = FIXED_TO_FLOAT(INT32_MIN); // draw to bottom of map space
					HWR_DrawSkyWall(wallVerts, &Surf);
				}
			}
		}
	}
	else
	{
		// Single sided line... Deal only with the middletexture (if one exists)
		gl_midtexture = R_GetTextureNum(gl_sidedef->midtexture);
		if (gl_midtexture && gl_linedef->special != 41) // (Ignore horizon line for OGL)
		{
			FOutVector uprightwall[4]; // [ZE]: the wall before HWR_ClipWallToUpright
			{
				fixed_t     texturevpeg;
				// PEGGING
				if ((gl_linedef->flags & (ML_DONTPEGBOTTOM|ML_NOSKEW)) == (ML_DONTPEGBOTTOM|ML_NOSKEW))
					texturevpeg = gl_frontsector->floorheight + textureheight[gl_sidedef->midtexture] - gl_frontsector->ceilingheight + gl_sidedef->rowoffset;
				else if (gl_linedef->flags & ML_DONTPEGBOTTOM)
					texturevpeg = worldbottom + textureheight[gl_sidedef->midtexture] - worldtop + gl_sidedef->rowoffset;
				else
					// top of texture at top
					texturevpeg = gl_sidedef->rowoffset;

				grTex = HWR_GetTexture(gl_midtexture, gl_sidedef->midtexture);

				// Check if we should flip tripwire texture vertically for single-sided lines too
				if (R_ShouldFlipTripWire(gl_linedef))
				{
					// Flip texture coordinates vertically
					wallVerts[0].t = wallVerts[1].t = texturevpeg * grTex->scaleY;
					wallVerts[3].t = wallVerts[2].t = (texturevpeg + gl_frontsector->ceilingheight - gl_frontsector->floorheight) * grTex->scaleY;
				}
				else
				{
					wallVerts[3].t = wallVerts[2].t = texturevpeg * grTex->scaleY;
					wallVerts[0].t = wallVerts[1].t = (texturevpeg + gl_frontsector->ceilingheight - gl_frontsector->floorheight) * grTex->scaleY;
				}
				wallVerts[0].s = wallVerts[3].s = cliplow * grTex->scaleX;
				wallVerts[2].s = wallVerts[1].s = cliphigh * grTex->scaleX;

				// Texture correction for slopes
				if (gl_linedef->flags & ML_NOSKEW) {
					wallVerts[3].t += (gl_frontsector->ceilingheight - worldtop) * grTex->scaleY;
					wallVerts[2].t += (gl_frontsector->ceilingheight - worldtopslope) * grTex->scaleY;
					wallVerts[0].t += (gl_frontsector->floorheight - worldbottom) * grTex->scaleY;
					wallVerts[1].t += (gl_frontsector->floorheight - worldbottomslope) * grTex->scaleY;
				} else if (gl_linedef->flags & ML_DONTPEGBOTTOM) {
					// [ZE]: Anchor the texture's bottom to the actual sloped floor so the wall's height controls the offset.
					// The texture's bottom row is on the floor along its slope, as Software's
					// rw_midtexturemid = worldbottom + texheight: texturevpeg is the row at the top of
					// the wall's first end, whose height is worldtop - worldbottom, not the sector's
					// ceilingheight - floorheight used above. On sloped sectors that shifted the texture.
					if (!R_ShouldFlipTripWire(gl_linedef))
						wallVerts[0].t = wallVerts[1].t = (texturevpeg + worldtop - worldbottom) * grTex->scaleY;
					wallVerts[3].t = wallVerts[0].t + (worldbottom-worldtop) * grTex->scaleY;
					wallVerts[2].t = wallVerts[1].t + (worldbottomslope-worldtopslope) * grTex->scaleY;
				} else {
					wallVerts[0].t = wallVerts[3].t - (worldbottom-worldtop) * grTex->scaleY;
					wallVerts[1].t = wallVerts[2].t - (worldbottomslope-worldtopslope) * grTex->scaleY;
				}
			}

			//Set textures properly on single sided walls that are sloped
			wallVerts[3].y = FIXED_TO_FLOAT(worldtop);
			wallVerts[0].y = FIXED_TO_FLOAT(worldbottom);
			wallVerts[2].y = FIXED_TO_FLOAT(worldtopslope);
			wallVerts[1].y = FIXED_TO_FLOAT(worldbottomslope);

			// [ZE]: Only the part of the wall whose top is above its bottom, as Software draws it. The sky walls
			// below go by the whole line, so the cut is undone after the wall is drawn.
			memcpy(uprightwall, wallVerts, sizeof uprightwall);
			if (HWR_VibeRant() && !HWR_ClipWallToUpright(wallVerts))
			{
				// Nothing of it is the right way up
			}
			else
			// I don't think that solid walls can use translucent linedef types...
			if (gl_frontsector->numlights)
			// [ZE]: Allow black fills where solid 3D floors cut one-sided walls.
			{
#ifdef HAVE_VIBERANT
				hwr_splitvoid = true;
#endif
				HWR_SplitWall(gl_frontsector, wallVerts, gl_midtexture, gl_sidedef->midtexture, &Surf, FOF_CUTLEVEL, NULL, 0);
// [ZE]: Clear the fill flag after splitting the one-sided wall.
#ifdef HAVE_VIBERANT
				hwr_splitvoid = false;
#endif
			}
			else
			{
				FBITFIELD blendmode = PF_Masked;
				if (grTex->mipmap.flags & TF_TRANSPARENT)
					blendmode = PF_Environment;

				// I don't think that solid walls can use translucent linedef types...
				if (gl_frontsector->numlights)
					HWR_SplitWall(gl_frontsector, wallVerts, gl_midtexture, gl_sidedef->midtexture, &Surf, FOF_CUTLEVEL, NULL, blendmode);
				else
				{
					if (grTex->mipmap.flags & TF_TRANSPARENT)
						HWR_AddTransparentWall(wallVerts, &Surf, gl_midtexture, gl_sidedef->midtexture, blendmode, false, lightnum, colormap);
					else
						HWR_ProjectWall(wallVerts, &Surf, blendmode, lightnum, colormap);
				}
			}
			// [ZE]: Use the clipped upright quad so inverted sections leave the sky visible.
			memcpy(wallVerts, uprightwall, sizeof uprightwall);
		}

		if (!gl_curline->polyseg)
		{
			if (gl_frontsector->ceilingpic == skyflatnum) // It's a single-sided line with sky for its sector
			{
				wallVerts[2].y = wallVerts[3].y = FIXED_TO_FLOAT(INT32_MAX); // draw to top of map space
				wallVerts[0].y = FIXED_TO_FLOAT(worldtop);
				wallVerts[1].y = FIXED_TO_FLOAT(worldtopslope);
				HWR_DrawSkyWall(wallVerts, &Surf);
			}
			if (gl_frontsector->floorpic == skyflatnum)
			{
				wallVerts[3].y = FIXED_TO_FLOAT(worldbottom);
				wallVerts[2].y = FIXED_TO_FLOAT(worldbottomslope);
				wallVerts[0].y = wallVerts[1].y = FIXED_TO_FLOAT(INT32_MIN); // draw to bottom of map space
				HWR_DrawSkyWall(wallVerts, &Surf);
			}
		}
	}


	//Hurdler: 3d-floors test
	// [ZE]: The tag comparison is pure; avoid scanning tags when neither sector has FOFs.
	if (gl_frontsector && gl_backsector && (gl_backsector->ffloors || gl_frontsector->ffloors) && !Tag_Compare(&gl_frontsector->tags, &gl_backsector->tags))
	{
		ffloor_t * rover;
		fixed_t    highcut = 0, lowcut = 0;
		fixed_t lowcutslope, highcutslope;

		// Used for height comparisons and etc across FOFs and slopes
		fixed_t high1, highslope1, low1, lowslope1;

		INT32 texnum, basetexnum;
		line_t * newline = NULL; // Multi-Property FOF

		lowcut = max(worldbottom, worldlow);
		highcut = min(worldtop, worldhigh);
		lowcutslope = max(worldbottomslope, worldlowslope);
		highcutslope = min(worldtopslope, worldhighslope);

		if (gl_backsector->ffloors)
		{
			for (rover = gl_backsector->ffloors; rover; rover = rover->next)
			{
				boolean bothsides = false;
				// Skip if it exists on both sectors.
				ffloor_t * r2;
				for (r2 = gl_frontsector->ffloors; r2; r2 = r2->next)
					if (rover->master == r2->master)
					{
						bothsides = true;
						break;
					}

				if (bothsides) continue;

				if (!(rover->fofflags & FOF_EXISTS) || !(rover->fofflags & FOF_RENDERSIDES))
					continue;
				// [ZE]: Skip the enclosing neutral fog wall because its attenuation is already applied to the view.
				if ((rover->fofflags & FOF_FOG) && rover->master->frontsector == hwr_viewfog)
					continue; // applied once to the view, not again as a brightening boundary
				if (!(rover->fofflags & FOF_ALLSIDES) && rover->fofflags & FOF_INVERTSIDES)
					continue;

				SLOPEPARAMS(*rover->t_slope, high1, highslope1, *rover->topheight)
				SLOPEPARAMS(*rover->b_slope, low1,  lowslope1,  *rover->bottomheight)

				if ((high1 < lowcut && highslope1 < lowcutslope) || (low1 > highcut && lowslope1 > highcutslope))
					continue;

				basetexnum = sides[rover->master->sidenum[0]].midtexture;

				if (rover->master->flags & ML_TFERLINE)
				{
					size_t linenum = gl_curline->linedef-gl_backsector->lines[0];
					newline = rover->master->frontsector->lines[0] + linenum;
					basetexnum = sides[newline->sidenum[0]].midtexture;
				}

				texnum = R_GetTextureNum(basetexnum);

				// [ZE]: SLOPEPARAMS above evaluates the identical slope-or-flat height expressions at these endpoints.
				h  = high1;
				hS = highslope1;
				l  = low1;
				lS = lowslope1;
				// Adjust the heights so the FOF does not overlap with top and bottom textures.
				if (h >= highcut && hS >= highcutslope)
				{
					h = highcut;
					hS = highcutslope;
				}
				if (l <= lowcut && lS <= lowcutslope)
				{
					l = lowcut;
					lS = lowcutslope;
				}
				//Hurdler: HW code starts here
				//FIXME: check if peging is correct
				// set top/bottom coords

				wallVerts[3].y = FIXED_TO_FLOAT(h);
				wallVerts[2].y = FIXED_TO_FLOAT(hS);
				wallVerts[0].y = FIXED_TO_FLOAT(l);
				wallVerts[1].y = FIXED_TO_FLOAT(lS);
				if (rover->fofflags & FOF_FOG)
				{
					wallVerts[3].t = wallVerts[2].t = 0;
					wallVerts[0].t = wallVerts[1].t = 0;
					wallVerts[0].s = wallVerts[3].s = 0;
					wallVerts[2].s = wallVerts[1].s = 0;
				}
				else
				{
					fixed_t texturevpeg;
					boolean attachtobottom = false;
					boolean slopeskew = false; // skew FOF walls with slopes?

					// Wow, how was this missing from OpenGL for so long?
					// ...Oh well, anyway, Lower Unpegged now changes pegging of FOFs like in software
					// -- Monster Iestyn 26/06/18
					if (newline)
					{
						texturevpeg = sides[newline->sidenum[0]].rowoffset;
						attachtobottom = !!(newline->flags & ML_DONTPEGBOTTOM);
						slopeskew = !!(newline->flags & ML_SKEWTD);
					}
					else
					{
						texturevpeg = sides[rover->master->sidenum[0]].rowoffset;
						attachtobottom = !!(gl_linedef->flags & ML_DONTPEGBOTTOM);
						slopeskew = !!(rover->master->flags & ML_SKEWTD);
					}

					grTex = HWR_GetTexture(texnum, basetexnum);

					if (!slopeskew) // no skewing
					{
						if (attachtobottom)
							texturevpeg -= *rover->topheight - *rover->bottomheight;
						wallVerts[3].t = (*rover->topheight - h + texturevpeg) * grTex->scaleY;
						wallVerts[2].t = (*rover->topheight - hS + texturevpeg) * grTex->scaleY;
						wallVerts[0].t = (*rover->topheight - l + texturevpeg) * grTex->scaleY;
						wallVerts[1].t = (*rover->topheight - lS + texturevpeg) * grTex->scaleY;
					}
					else
					{
						if (!attachtobottom) // skew by top
						{
							wallVerts[3].t = wallVerts[2].t = texturevpeg * grTex->scaleY;
							wallVerts[0].t = (h - l + texturevpeg) * grTex->scaleY;
							wallVerts[1].t = (hS - lS + texturevpeg) * grTex->scaleY;
						}
						else // skew by bottom
						{
							wallVerts[0].t = wallVerts[1].t = texturevpeg * grTex->scaleY;
							wallVerts[3].t = wallVerts[0].t - (h - l) * grTex->scaleY;
							wallVerts[2].t = wallVerts[1].t - (hS - lS) * grTex->scaleY;
						}
					}

					wallVerts[0].s = wallVerts[3].s = cliplow * grTex->scaleX;
					wallVerts[2].s = wallVerts[1].s = cliphigh * grTex->scaleX;
				}
				if (rover->fofflags & FOF_FOG)
				{
					FBITFIELD blendmode;

					blendmode = PF_Fog|PF_NoTexture;

					// [ZE]: Use the fog control sector's raw light so the boundary remap selects the right light row.
					lightnum = rover->master->frontsector->lightlevel;
					colormap = rover->master->frontsector->extra_colormap;

					Surf.PolyColor.s.alpha = HWR_FogBlockAlpha(rover->master->frontsector->lightlevel, rover->master->frontsector->extra_colormap);

					if (gl_frontsector->numlights)
						HWR_SplitWall(gl_frontsector, wallVerts, 0, 0, &Surf, rover->fofflags, rover, blendmode);
					else
						HWR_AddTransparentWall(wallVerts, &Surf, 0, 0, blendmode, true, lightnum, colormap);
				}
				else
				{
					FBITFIELD blendmode = PF_Masked;

					if (rover->fofflags & FOF_TRANSLUCENT)
					{
						if (rover->alpha < 256 || rover->blend)
						{
							// [ZE]: Let the 3D floor side's raw alpha make partial overlays blend with the background.
							blendmode = HWR_GetBlendModeFlagWithAlpha(rover->blend, rover->alpha);
							Surf.PolyColor.s.alpha = max(0, min(rover->alpha, 255));
						}
					}

					if (gl_frontsector->numlights)
						HWR_SplitWall(gl_frontsector, wallVerts, texnum, basetexnum, &Surf, rover->fofflags, rover, blendmode);
					else
					{
						if (blendmode != PF_Masked)
							HWR_AddTransparentWall(wallVerts, &Surf, texnum, basetexnum, blendmode, false,
								// [ZE]: Translucent where Software's blend table is, from alpha 242 down
								(rover->blend || (10*((256+12) - rover->alpha))/255 > 0)
									? HWR_TranslucentWallLight(HWR_FogColormapWallLight(lightnum, colormap, gl_frontsector), colormap)
									: HWR_FogColormapWallLight(lightnum, colormap, gl_frontsector), colormap);
						else
							// [ZE]: Apply the wall contrast in the active driver's light steps when drawing the masked 3D floor side.
							HWR_ProjectWall(wallVerts, &Surf, PF_Masked, HWR_FogColormapWallLight(lightnum, colormap, gl_frontsector), colormap);
					}
				}
			}
		}

		if (gl_frontsector->ffloors) // Putting this seperate should allow 2 FOF sectors to be connected without too many errors? I think?
		{
			for (rover = gl_frontsector->ffloors; rover; rover = rover->next)
			{
				boolean bothsides = false;
				// Skip if it exists on both sectors.
				ffloor_t * r2;
				for (r2 = gl_backsector->ffloors; r2; r2 = r2->next)
					if (rover->master == r2->master)
					{
						bothsides = true;
						break;
					}

				if (bothsides) continue;

				if (!(rover->fofflags & FOF_EXISTS) || !(rover->fofflags & FOF_RENDERSIDES))
					continue;
				// [ZE]: Skip the enclosing neutral fog wall on this side for the same view-wide attenuation.
				if ((rover->fofflags & FOF_FOG) && rover->master->frontsector == hwr_viewfog)
					continue; // applied once to the view, not again as a brightening boundary
				if (!(rover->fofflags & FOF_ALLSIDES || rover->fofflags & FOF_INVERTSIDES))
					continue;

				SLOPEPARAMS(*rover->t_slope, high1, highslope1, *rover->topheight)
				SLOPEPARAMS(*rover->b_slope, low1,  lowslope1,  *rover->bottomheight)

				if ((high1 < lowcut && highslope1 < lowcutslope) || (low1 > highcut && lowslope1 > highcutslope))
					continue;

				basetexnum = sides[rover->master->sidenum[0]].midtexture;

				if (rover->master->flags & ML_TFERLINE)
				{
					size_t linenum = gl_curline->linedef-gl_backsector->lines[0];
					newline = rover->master->frontsector->lines[0] + linenum;
					basetexnum = sides[newline->sidenum[0]].midtexture;
				}

				texnum = R_GetTextureNum(basetexnum);

				// [ZE]: SLOPEPARAMS above evaluates the identical slope-or-flat height expressions at these endpoints.
				h  = high1;
				hS = highslope1;
				l  = low1;
				lS = lowslope1;
				// Adjust the heights so the FOF does not overlap with top and bottom textures.
				if (h >= highcut && hS >= highcutslope)
				{
					h = highcut;
					hS = highcutslope;
				}
				if (l <= lowcut && lS <= lowcutslope)
				{
					l = lowcut;
					lS = lowcutslope;
				}
				//Hurdler: HW code starts here
				//FIXME: check if peging is correct
				// set top/bottom coords

				wallVerts[3].y = FIXED_TO_FLOAT(h);
				wallVerts[2].y = FIXED_TO_FLOAT(hS);
				wallVerts[0].y = FIXED_TO_FLOAT(l);
				wallVerts[1].y = FIXED_TO_FLOAT(lS);
				if (rover->fofflags & FOF_FOG)
				{
					wallVerts[3].t = wallVerts[2].t = 0;
					wallVerts[0].t = wallVerts[1].t = 0;
					wallVerts[0].s = wallVerts[3].s = 0;
					wallVerts[2].s = wallVerts[1].s = 0;
				}
				else
				{
					grTex = HWR_GetTexture(texnum, basetexnum);

					if (newline)
					{
						wallVerts[3].t = wallVerts[2].t = (*rover->topheight - h + sides[newline->sidenum[0]].rowoffset) * grTex->scaleY;
						wallVerts[0].t = wallVerts[1].t = (h - l + (*rover->topheight - h + sides[newline->sidenum[0]].rowoffset)) * grTex->scaleY;
					}
					else
					{
						wallVerts[3].t = wallVerts[2].t = (*rover->topheight - h + sides[rover->master->sidenum[0]].rowoffset) * grTex->scaleY;
						wallVerts[0].t = wallVerts[1].t = (h - l + (*rover->topheight - h + sides[rover->master->sidenum[0]].rowoffset)) * grTex->scaleY;
					}

					wallVerts[0].s = wallVerts[3].s = cliplow * grTex->scaleX;
					wallVerts[2].s = wallVerts[1].s = cliphigh * grTex->scaleX;
				}

				if (rover->fofflags & FOF_FOG)
				{
					FBITFIELD blendmode;

					blendmode = PF_Fog|PF_NoTexture;

					// [ZE]: Use raw control-sector light for the fog boundary on this side as well.
					lightnum = rover->master->frontsector->lightlevel;
					colormap = rover->master->frontsector->extra_colormap;

					Surf.PolyColor.s.alpha = HWR_FogBlockAlpha(rover->master->frontsector->lightlevel, rover->master->frontsector->extra_colormap);

					if (gl_backsector->numlights)
						HWR_SplitWall(gl_backsector, wallVerts, 0, 0, &Surf, rover->fofflags, rover, blendmode);
					else
						HWR_AddTransparentWall(wallVerts, &Surf, 0, 0, blendmode, true, lightnum, colormap);
				}
				else
				{
					FBITFIELD blendmode = PF_Masked;

					if (rover->fofflags & FOF_TRANSLUCENT)
					{
						if (rover->alpha < 256 || rover->blend)
						{
							// [ZE]: Use the opposite 3D floor side's alpha to select overlay blending as well.
							blendmode = HWR_GetBlendModeFlagWithAlpha(rover->blend, rover->alpha);
							Surf.PolyColor.s.alpha = max(0, min(rover->alpha, 255));
						}
					}

					if (gl_backsector->numlights)
						HWR_SplitWall(gl_backsector, wallVerts, texnum, basetexnum, &Surf, rover->fofflags, rover, blendmode);
					else
					{
						if (blendmode != PF_Masked)
							HWR_AddTransparentWall(wallVerts, &Surf, texnum, basetexnum, blendmode, false,
								// [ZE]: Translucent where Software's blend table is, from alpha 242 down
								(rover->blend || (10*((256+12) - rover->alpha))/255 > 0)
									? HWR_TranslucentWallLight(lightnum, gl_backsector->extra_colormap) : lightnum, colormap);
						else
							HWR_ProjectWall(wallVerts, &Surf, PF_Masked, lightnum, colormap);
					}
				}
			}
		}
	}
#undef SLOPEPARAMS
//Hurdler: end of 3d-floors test
}

// From PrBoom:
//
// e6y: Check whether the player can look beyond this line
//
boolean checkforemptylines = true;
// Don't modify anything here, just check
// Kalaron: Modified for sloped linedefs
static boolean CheckClip(seg_t * seg, sector_t * afrontsector, sector_t * abacksector)
{
	fixed_t frontf1,frontf2, frontc1, frontc2; // front floor/ceiling ends
	fixed_t backf1, backf2, backc1, backc2; // back floor ceiling ends
	boolean bothceilingssky = false, bothfloorssky = false;

	if (abacksector->ceilingpic == skyflatnum && afrontsector->ceilingpic == skyflatnum)
		bothceilingssky = true;
	if (abacksector->floorpic == skyflatnum && afrontsector->floorpic == skyflatnum)
		bothfloorssky = true;

	// GZDoom method of sloped line clipping

	if (afrontsector->f_slope || afrontsector->c_slope || abacksector->f_slope || abacksector->c_slope)
	{
		fixed_t v1x, v1y, v2x, v2y; // the seg's vertexes as fixed_t
		v1x = FLOAT_TO_FIXED(((polyvertex_t *)gl_curline->pv1)->x);
		v1y = FLOAT_TO_FIXED(((polyvertex_t *)gl_curline->pv1)->y);
		v2x = FLOAT_TO_FIXED(((polyvertex_t *)gl_curline->pv2)->x);
		v2y = FLOAT_TO_FIXED(((polyvertex_t *)gl_curline->pv2)->y);
#define SLOPEPARAMS(slope, end1, end2, normalheight) \
		end1 = P_GetZAt(slope, v1x, v1y, normalheight); \
		end2 = P_GetZAt(slope, v2x, v2y, normalheight);

		SLOPEPARAMS(afrontsector->f_slope, frontf1, frontf2, afrontsector->  floorheight)
		SLOPEPARAMS(afrontsector->c_slope, frontc1, frontc2, afrontsector->ceilingheight)
		SLOPEPARAMS( abacksector->f_slope,  backf1,  backf2,  abacksector->  floorheight)
		SLOPEPARAMS( abacksector->c_slope,  backc1,  backc2,  abacksector->ceilingheight)
#undef SLOPEPARAMS
	}
	else
	{
		frontf1 = frontf2 = afrontsector->  floorheight;
		frontc1 = frontc2 = afrontsector->ceilingheight;
		backf1  =  backf2 =  abacksector->  floorheight;
		backc1  =  backc2 =  abacksector->ceilingheight;
	}
	// properly render skies (consider door "open" if both ceilings are sky)
	// same for floors
	if (!bothceilingssky && !bothfloorssky)
	{
		// now check for closed sectors!
		if ((backc1 <= frontf1 && backc2 <= frontf2)
			|| (backf1 >= frontc1 && backf2 >= frontc2))
		{
			checkforemptylines = false;
			return true;
		}

		if (backc1 <= backf1 && backc2 <= backf2)
		{
			// preserve a kind of transparent door/lift special effect:
			if (((backc1 >= frontc1 && backc2 >= frontc2) || seg->sidedef->toptexture)
			&& ((backf1 <= frontf1 && backf2 <= frontf2) || seg->sidedef->bottomtexture))
			{
				checkforemptylines = false;
				return true;
			}
		}
	}

	if (!bothceilingssky) {
		if (backc1 != frontc1 || backc2 != frontc2)
		{
			checkforemptylines = false;
			return false;
		}
	}

	if (!bothfloorssky) {
		if (backf1 != frontf1 || backf2 != frontf2)
		{
			checkforemptylines = false;
			return false;
		}
	}

	return false;
}

#ifdef HAVE_VIBERANT
// Mirror R_CheckViewMorph's roll zoom: viewmorph[].zoomneeded is stale in hardware mode.
static fixed_t HWR_SoftwareRollZoom(void)
{
	INT32 width = vid.width, height = vid.height;
	angle_t rollangle = viewroll >> ANGLETOFINESHIFT;
	float rollcos, rollsin, x, y;
	fixed_t temp;

	rollangle = ((rollangle + 2) & ~3) & FINEMASK;
	if (!rollangle)
		return FRACUNIT;
	if (r_splitscreen > 0)
	{
		height /= 2;
		if (r_splitscreen > 1)
			width /= 2;
	}
	rollcos = FIXED_TO_FLOAT(FINECOSINE(rollangle));
	rollsin = FIXED_TO_FLOAT(FINESINE(rollangle));
	x = (width * fabsf(rollcos) + height * fabsf(rollsin)) / width;
	y = (height * fabsf(rollcos) + width * fabsf(rollsin)) / height;
	temp = (x > y ? x : y) * FRACUNIT;
	return temp < FRACUNIT ? FRACUNIT : temp | 0x3FFF;
}

// [ZE]: Software's R_StoreWallRange marks a two-sided seg solid (R_AddLine's kSolidDontRender) when its lower wall's
// top is above the top of the view at both ends of the seg's columns, or its upper wall's bottom is below the bottom,
// assuming the wall and the floor (or ceiling) in front of it fill those columns. From above the front floor they
// do. From below it, as when the chase camera is pushed underground in Green Hills Zone, the floor isn't drawn, and
// those columns stay empty below the wall: black (or Software's HOM flash) instead of the level behind, the sky
// included. Decided as Software does, with its projection and freelook shear (R_SetupFreelook), and only in that
// case: from above the front floor the rule changes nothing visible. Returns which walls do it: 1 for the lower wall,
// 2 for the upper, 3 for both, or 0.
static UINT8 HWR_WallFillsView(seg_t *line, sector_t *front, sector_t *back)
{
	const float x1 = ((polyvertex_t *)line->pv1)->x, y1 = ((polyvertex_t *)line->pv1)->y;
	const float x2 = ((polyvertex_t *)line->pv2)->x, y2 = ((polyvertex_t *)line->pv2)->y;
	boolean lower = false, upper = false;
	double fovtan, aim, toplimit, bottomlimit, t0 = 0, t1 = 1;
	INT32 end, i, clippedaim = (INT32)gl_aimingangle;

	if (line->polyseg || !gl_viewwidth || !gl_viewheight)
		return false;

	// Which walls Software draws on this side (its "check TOP/BOTTOM TEXTURE"), from the heights at the seg's ends.
	// Only from below the front floor (which Software then doesn't draw: R_Subsector's floorplane), or above the front
	// ceiling, do they leave the columns empty; otherwise the rule changes nothing visible.
	if (front->floorpic != skyflatnum && P_GetSectorFloorZAt(front, viewx, viewy) >= viewz
		&& !(back->floorpic == skyflatnum && front->floorpic == skyflatnum)
		&& (P_GetSectorFloorZAt(back, FLOAT_TO_FIXED(x1), FLOAT_TO_FIXED(y1)) > P_GetSectorFloorZAt(front, FLOAT_TO_FIXED(x1), FLOAT_TO_FIXED(y1))
			|| P_GetSectorFloorZAt(back, FLOAT_TO_FIXED(x2), FLOAT_TO_FIXED(y2)) > P_GetSectorFloorZAt(front, FLOAT_TO_FIXED(x2), FLOAT_TO_FIXED(y2))))
		lower = R_GetTextureNum(line->sidedef->bottomtexture) != 0;
	if (front->ceilingpic != skyflatnum && P_GetSectorCeilingZAt(front, viewx, viewy) <= viewz
		&& !(back->ceilingpic == skyflatnum && front->ceilingpic == skyflatnum)
		&& (P_GetSectorCeilingZAt(back, FLOAT_TO_FIXED(x1), FLOAT_TO_FIXED(y1)) < P_GetSectorCeilingZAt(front, FLOAT_TO_FIXED(x1), FLOAT_TO_FIXED(y1))
			|| P_GetSectorCeilingZAt(back, FLOAT_TO_FIXED(x2), FLOAT_TO_FIXED(y2)) < P_GetSectorCeilingZAt(front, FLOAT_TO_FIXED(x2), FLOAT_TO_FIXED(y2))))
		upper = R_GetTextureNum(line->sidedef->toptexture) != 0;
	if (!lower && !upper)
		return false;

	// Software's projection (R_ExecuteSetViewSize) and freelook shear (R_SetupFreelook): a height h above the eye at
	// depth d (along the view direction) is above the top of the view when h/d >= fovtan * height/width + tan(clampedaim),
	// and below the bottom when -h/d >= fovtan * height/width - tan(clampedaim).
	fovtan = tan(FIXED_TO_FLOAT(R_FOV(viewssnum)) * M_PI / 360.0) * FIXED_TO_FLOAT(HWR_SoftwareRollZoom());
	if (r_splitscreen == 1)
		fovtan *= 1.7;
	G_SoftwareClipAimingPitch(&clippedaim);
	aim = tan((double)clippedaim * (M_PI / 2147483648.0));
	toplimit = fovtan * gl_viewheight / gl_viewwidth + aim;
	bottomlimit = fovtan * gl_viewheight / gl_viewwidth - aim;

	// The part of the seg within the view's columns: lateral offset within fovtan times depth on both sides
	for (i = 0; i < 2; i++)
	{
		const double sign = i ? -1.0 : 1.0;
		const double dx1 = x1 - gl_viewx, dy1 = y1 - gl_viewy, dx2 = x2 - gl_viewx, dy2 = y2 - gl_viewy;
		const double a = (dx1 * gl_viewcos + dy1 * gl_viewsin) * fovtan + sign * (dx1 * gl_viewsin - dy1 * gl_viewcos);
		const double b = (dx2 * gl_viewcos + dy2 * gl_viewsin) * fovtan + sign * (dx2 * gl_viewsin - dy2 * gl_viewcos);
		if (a < 0 && b < 0)
			return false;
		if (a < 0)
			t0 = fmax(t0, a / (a - b));
		else if (b < 0)
			t1 = fmin(t1, a / (a - b));
	}
	if (t0 >= t1)
		return false;

	for (end = 0; end < 2; end++)
	{
		const double t = end ? t1 : t0;
		const double px = x1 + (x2 - x1) * t, py = y1 + (y2 - y1) * t;
		const fixed_t fx = FLOAT_TO_FIXED(px), fy = FLOAT_TO_FIXED(py);
		const double depth = fmax((px - gl_viewx) * gl_viewcos + (py - gl_viewy) * gl_viewsin, 1e-6);
		if (lower && (FIXED_TO_FLOAT(P_GetSectorFloorZAt(back, fx, fy)) - gl_viewz) / depth < toplimit)
			lower = false;
		if (upper && (gl_viewz - FIXED_TO_FLOAT(P_GetSectorCeilingZAt(back, fx, fy))) / depth < bottomlimit)
			upper = false;
	}
	return (lower ? 1 : 0) | (upper ? 2 : 0);
}

// One black quad along the seg, from bottom1 and bottom2 at its ends up to top1 and top2
static void HWR_DrawVoidQuad(seg_t *line, float bottom1, float bottom2, float top1, float top2)
{
	FOutVector v[4];
	FSurfaceInfo surf = {0};
	memset(v, 0, sizeof v);
	v[0].x = v[3].x = ((polyvertex_t *)line->pv1)->x;
	v[0].z = v[3].z = ((polyvertex_t *)line->pv1)->y;
	v[1].x = v[2].x = ((polyvertex_t *)line->pv2)->x;
	v[1].z = v[2].z = ((polyvertex_t *)line->pv2)->y;
	v[0].y = bottom1;
	v[1].y = bottom2;
	v[3].y = top1;
	v[2].y = top2;
	surf.PolyColor.s.alpha = 255; // black
	HWR_SetCurrentTexture(NULL);
	VibeRant_SurfaceProbeSource("void wall", (INT32)(line->linedef-lines));
	HWR_ProcessPolygon(&surf, v, 4, PF_NoTexture|PF_Modulated|PF_Occlude, SHADER_DEFAULT, false);
}

// The columns HWR_WallFillsView found empty in Software: opaque black along the seg below the front floor (where
// the lower wall stops) or above the front ceiling (where the upper wall does), to the bottom or top of the map.
// The seg's own walls and anything nearer are in front of it; whatever is behind is hidden, as Software never
// draws it there. The black meets the wall at the wall's own corners (HWR_ProcessSeg's worldbottom and worldtop)
// instead of overlapping it: in the same plane they'd z-fight, flickering the wall black.
static void HWR_DrawVoidWall(seg_t *line, sector_t *front, UINT8 walls)
{
	const fixed_t v1x = FLOAT_TO_FIXED(((polyvertex_t *)line->pv1)->x), v1y = FLOAT_TO_FIXED(((polyvertex_t *)line->pv1)->y);
	const fixed_t v2x = FLOAT_TO_FIXED(((polyvertex_t *)line->pv2)->x), v2y = FLOAT_TO_FIXED(((polyvertex_t *)line->pv2)->y);
	const float bottom = FIXED_TO_FLOAT(INT32_MIN), top = FIXED_TO_FLOAT(INT32_MAX);
	if (walls & 1)
		HWR_DrawVoidQuad(line, bottom, bottom, FIXED_TO_FLOAT(P_GetZAt(front->f_slope, v1x, v1y, front->floorheight)),
			FIXED_TO_FLOAT(P_GetZAt(front->f_slope, v2x, v2y, front->floorheight)));
	if (walls & 2)
		HWR_DrawVoidQuad(line, FIXED_TO_FLOAT(P_GetZAt(front->c_slope, v1x, v1y, front->ceilingheight)),
			FIXED_TO_FLOAT(P_GetZAt(front->c_slope, v2x, v2y, front->ceilingheight)), top, top);
}
#endif

// -----------------+
// HWR_AddLine      : Clips the given segment and adds any visible pieces to the line list.
// Notes            : gl_cursectorlight is set to the current subsector -> sector -> light value
//                  : (it may be mixed with the wall's own flat colour in the future ...)
// -----------------+
static void HWR_AddLine(seg_t * line)
{
	angle_t angle1, angle2;
// [ZE]: Track whether a line occludes the portal view and which wall spans should leave black void.
#ifdef HAVE_VIBERANT
	boolean portaloccludes = true;
#endif
#ifdef HAVE_VIBERANT
	UINT8 voidwalls;
#endif

	// SoM: Backsector needs to be run through R_FakeFlat
	static sector_t tempsec;

	fixed_t v1x, v1y, v2x, v2y; // the seg's vertexes as fixed_t
	if (line->polyseg && !(line->polyseg->flags & POF_RENDERSIDES))
		return;

	gl_curline = line;

	v1x = FLOAT_TO_FIXED(((polyvertex_t *)gl_curline->pv1)->x);
	v1y = FLOAT_TO_FIXED(((polyvertex_t *)gl_curline->pv1)->y);
	v2x = FLOAT_TO_FIXED(((polyvertex_t *)gl_curline->pv2)->x);
	v2y = FLOAT_TO_FIXED(((polyvertex_t *)gl_curline->pv2)->y);

// [ZE]: Reject geometry behind the portal exit and track lines that may occlude its view.
#ifdef HAVE_VIBERANT
	// Behind the exit, or the exit line itself, which lies on the clip plane: Software's traversal starts in the exit's
	// front sector, so it doesn't draw it either
	if (HWR_VibeRant() && hwr_portalexit && (line->linedef == hwr_portalexit
		|| (HWR_PortalSide(v1x,v1y) < 0 && HWR_PortalSide(v2x,v2y) < 0)))
		return;
	if (HWR_VibeRant() && hwr_portalexit)
		portaloccludes = HWR_PortalSide(v1x,v1y) >= 0 && HWR_PortalSide(v2x,v2y) >= 0;
#endif
	// OPTIMIZE: quickly reject orthogonal back sides.
	angle1 = R_PointToAngle64(v1x, v1y);
	angle2 = R_PointToAngle64(v2x, v2y);

	 // PrBoom: Back side, i.e. backface culling - read: endAngle >= startAngle!
	if (angle2 - angle1 < ANGLE_180)
		return;

	// PrBoom: use REAL clipping math YAYYYYYYY!!!

	if (!gld_clipper_SafeCheckRange(angle2, angle1))
	{
		return;
	}

// [ZE]: Collect visible front-facing portal entrances so their destination views can draw first.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant() && line->side == 0 && line->linedef->special == 40 && hwr_portalpartners
		&& hwr_portalpartners[line->linedef-lines] >= 0)
	{
		boolean active = hwr_portalsearch;
		hwr_portal_t *portal;
		if (hwr_portalsearch)
			HWR_CollectPortal(line);
		else
			for (portal = hwr_portallist; portal; portal = portal->next)
				if (portal->entrance == line->linedef && portal->rendered) { active = true; break; }
		if (active)
		{
			if (portaloccludes)
				gld_clipper_SafeAddClipRange(angle2,angle1);
			return; // suppress every wall tier covering the active front-sector aperture
		}
	}
#endif
	checkforemptylines = true;

	gl_backsector = line->backsector;
// [ZE]: Prepare adjacent 3D floors before a wall samples a sector that the traversal has yet to visit.
#ifdef HAVE_VIBERANT
	// FOF sides may sample the adjacent sector before its first BSP visit.
	// Prepare the real sector; keep moved flags for the usual fake-flat refresh.
	if (HWR_VibeRant() && !hwr_portalsearch && gl_backsector && gl_backsector->ffloors
		&& !gl_backsector->numlights)
		R_Prep3DFloors(gl_backsector);
#endif

	if (!line->backsector)
	{
// [ZE]: Let a solid line close the angular range only if it also occludes the portal view.
#ifdef HAVE_VIBERANT
		if (portaloccludes)
#endif
			gld_clipper_SafeAddClipRange(angle2, angle1);
	}
	else
	{
		boolean bothceilingssky = false, bothfloorssky = false;

		gl_backsector = R_FakeFlat(gl_backsector, &tempsec, NULL, NULL, true);

		if (gl_backsector->ceilingpic == skyflatnum && gl_frontsector->ceilingpic == skyflatnum)
			bothceilingssky = true;
		if (gl_backsector->floorpic == skyflatnum && gl_frontsector->floorpic == skyflatnum)
			bothfloorssky = true;

		if (bothceilingssky && bothfloorssky) // everything's sky? let's save us a bit of time then
		{
			if (!line->polyseg &&
				!line->sidedef->midtexture
				&& ((!gl_frontsector->ffloors && !gl_backsector->ffloors)
					|| Tag_Compare(&gl_frontsector->tags, &gl_backsector->tags)))
				return; // line is empty, don't even bother
			// treat like wide open window instead
// [ZE]: Skip wall drawing in the portal search while treating the opening as a window.
#ifdef HAVE_VIBERANT
			if (!HWR_VibeRant() || !hwr_portalsearch)
#endif
				HWR_ProcessSeg(); // Doesn't need arguments because they're defined globally :D
			return;
		}

		if (CheckClip(line, gl_frontsector, gl_backsector))
		{
// [ZE]: Respect portal visibility before closing the angular range at a closed opening.
#ifdef HAVE_VIBERANT
			if (portaloccludes)
#endif
				gld_clipper_SafeAddClipRange(angle2, angle1);
			checkforemptylines = false;
		}
// [ZE]: Fill the void around view-blocking walls with black to match the column renderer.
#ifdef HAVE_VIBERANT
		else if (HWR_VibeRant() && portaloccludes && (voidwalls = HWR_WallFillsView(line, gl_frontsector, gl_backsector)) != 0)
		{
			// Software draws this seg, then treats it as solid and leaves the rest of its columns empty: black along
			// it. The seg stays open in the clipper here, though. The black and the wall hide what is behind them, and
			// what is behind past the wall's far edge (above a lower wall's top, below an upper wall's bottom) is
			// outside Software's view by this very rule but can be inside this one, which pitches in true perspective
			// where Software shears and is the taller of the two looking up or down. Clipped as solid, nothing behind
			// was drawn there either: black above Green Hills Zone's blocks instead of their sky.
			checkforemptylines = false;
			if (!hwr_portalsearch)
				HWR_DrawVoidWall(line, gl_frontsector, voidwalls);
		}
#endif
		// Reject empty lines used for triggers and special events.
		// Identical floor and ceiling on both sides,
		//  identical light levels on both sides,
		//  and no middle texture.
		if (checkforemptylines && R_IsEmptyLine(line, gl_frontsector, gl_backsector))
			return;
	}

// [ZE]: Skip the wall draw during portal discovery.
#ifdef HAVE_VIBERANT
	if (!HWR_VibeRant() || !hwr_portalsearch)
#endif
		HWR_ProcessSeg(); // Doesn't need arguments because they're defined globally :D
	return;
}

// HWR_CheckBBox
// Checks BSP node/subtree bounding box.
// Returns true
//  if some part of the bbox might be visible.
//
// modified to use local variables

static boolean HWR_CheckBBox(fixed_t *bspcoord)
{
	INT32 boxpos;
	fixed_t px1, py1, px2, py2;
	angle_t angle1, angle2;

	// Find the corners of the box
	// that define the edges from current viewpoint.
	if (dup_viewx <= bspcoord[BOXLEFT])
		boxpos = 0;
	else if (dup_viewx < bspcoord[BOXRIGHT])
		boxpos = 1;
	else
		boxpos = 2;

	if (dup_viewy >= bspcoord[BOXTOP])
		boxpos |= 0;
	else if (dup_viewy > bspcoord[BOXBOTTOM])
		boxpos |= 1<<2;
	else
		boxpos |= 2<<2;

	if (boxpos == 5)
		return true;

	px1 = bspcoord[checkcoord[boxpos][0]];
	py1 = bspcoord[checkcoord[boxpos][1]];
	px2 = bspcoord[checkcoord[boxpos][2]];
	py2 = bspcoord[checkcoord[boxpos][3]];

	angle1 = R_PointToAngle64(px1, py1);
	angle2 = R_PointToAngle64(px2, py2);
	return gld_clipper_SafeCheckRange(angle2, angle1);
}

//
// HWR_AddPolyObjectSegs
//
// haleyjd 02/19/06
// Adds all segs in all polyobjects in the given subsector.
// Modified for hardware rendering.
//
static inline void HWR_AddPolyObjectSegs(void)
{
	size_t i, j;
	seg_t *gl_fakeline = Z_Calloc(sizeof(seg_t), PU_STATIC, NULL);
	polyvertex_t *pv1 = Z_Calloc(sizeof(polyvertex_t), PU_STATIC, NULL);
	polyvertex_t *pv2 = Z_Calloc(sizeof(polyvertex_t), PU_STATIC, NULL);

	// Sort through all the polyobjects
	for (i = 0; i < numpolys; ++i)
	{
		// Render the polyobject's lines
		for (j = 0; j < po_ptrs[i]->segCount; ++j)
		{
			// Copy the info of a polyobject's seg, then convert it to OpenGL floating point
			M_Memcpy(gl_fakeline, po_ptrs[i]->segs[j], sizeof(seg_t));

			// Now convert the line to float and add it to be rendered
			pv1->x = FIXED_TO_FLOAT(gl_fakeline->v1->x);
			pv1->y = FIXED_TO_FLOAT(gl_fakeline->v1->y);
			pv2->x = FIXED_TO_FLOAT(gl_fakeline->v2->x);
			pv2->y = FIXED_TO_FLOAT(gl_fakeline->v2->y);

			gl_fakeline->pv1 = pv1;
			gl_fakeline->pv2 = pv2;

			HWR_AddLine(gl_fakeline);
		}
	}

	// Free temporary data no longer needed
	Z_Free(pv2);
	Z_Free(pv1);
	Z_Free(gl_fakeline);
}

static void HWR_RenderPolyObjectPlane(polyobj_t *polysector, boolean isceiling, fixed_t fixedheight,
									FBITFIELD blendmode, UINT8 lightlevel, levelflat_t *levelflat, sector_t *FOFsector,
									UINT8 alpha, extracolormap_t *planecolormap)
{
	FSurfaceInfo Surf;
	FOutVector *v3d;
	INT32 shader = SHADER_DEFAULT;

	size_t nrPlaneVerts = polysector->numVertices;
	INT32 i;

	float height = FIXED_TO_FLOAT(fixedheight); // constant y for all points on the convex flat polygon
	float flatxref, flatyref;
	float fflatwidth = 64.0f, fflatheight = 64.0f;
	INT32 flatflag = 63;

	boolean texflat = false;

	float scrollx = 0.0f, scrolly = 0.0f;
	angle_t angle = 0;
	fixed_t tempxs, tempyt;

	static FOutVector *planeVerts = NULL;
	static UINT16 numAllocedPlaneVerts = 0;

	if (nrPlaneVerts < 3)   // Not even a triangle?
		return;
	else if (nrPlaneVerts > (size_t)UINT16_MAX) // FIXME: exceeds plVerts size
	{
		CONS_Debug(DBG_RENDER, "polygon size of %s exceeds max value of %d vertices\n", sizeu1(nrPlaneVerts), UINT16_MAX);
		return;
	}

	// Allocate plane-vertex buffer if we need to
	if (!planeVerts || nrPlaneVerts > numAllocedPlaneVerts)
	{
		numAllocedPlaneVerts = (UINT16)nrPlaneVerts;
		Z_Free(planeVerts);
		Z_Malloc(numAllocedPlaneVerts * sizeof (FOutVector), PU_LEVEL, &planeVerts);
	}

	// set texture for polygon
	if (levelflat != NULL)
	{
		if (levelflat->type == LEVELFLAT_FLAT)
		{
			size_t len = W_LumpLength(levelflat->u.flat.lumpnum);
			size_t sflatsize = R_FlatDimensionsFromLumpSize(len);
			fflatwidth = fflatheight = (double)sflatsize;
			flatflag = sflatsize-1;
		}
		else
		{
			if (levelflat->type == LEVELFLAT_TEXTURE)
			{
				fflatwidth = textures[levelflat->u.texture.num]->width;
				fflatheight = textures[levelflat->u.texture.num]->height;
			}
			else if (levelflat->type == LEVELFLAT_PATCH || levelflat->type == LEVELFLAT_PNG)
			{
				fflatwidth = levelflat->width;
				fflatheight = levelflat->height;
			}
			texflat = true;
		}
	}
	else // set no texture
		HWR_SetCurrentTexture(NULL);

	// reference point for flat texture coord for each vertex around the polygon
	flatxref = FIXED_TO_FLOAT(polysector->origVerts[0].x);
	flatyref = FIXED_TO_FLOAT(polysector->origVerts[0].y);

	flatxref = (float)(((fixed_t)flatxref & (~flatflag)) / fflatwidth);
	flatyref = (float)(((fixed_t)flatyref & (~flatflag)) / fflatheight);

	// transform
	v3d = planeVerts;

	if (FOFsector != NULL)
	{
		if (!isceiling) // it's a floor
		{
			scrollx = FIXED_TO_FLOAT(FOFsector->floor_xoffs)/fflatwidth;
			scrolly = FIXED_TO_FLOAT(FOFsector->floor_yoffs)/fflatheight;
			angle = FOFsector->floorpic_angle;
		}
		else // it's a ceiling
		{
			scrollx = FIXED_TO_FLOAT(FOFsector->ceiling_xoffs)/fflatwidth;
			scrolly = FIXED_TO_FLOAT(FOFsector->ceiling_yoffs)/fflatheight;
			angle = FOFsector->ceilingpic_angle;
		}
	}
	else if (gl_frontsector)
	{
		if (!isceiling) // it's a floor
		{
			scrollx = FIXED_TO_FLOAT(gl_frontsector->floor_xoffs)/fflatwidth;
			scrolly = FIXED_TO_FLOAT(gl_frontsector->floor_yoffs)/fflatheight;
			angle = gl_frontsector->floorpic_angle;
		}
		else // it's a ceiling
		{
			scrollx = FIXED_TO_FLOAT(gl_frontsector->ceiling_xoffs)/fflatwidth;
			scrolly = FIXED_TO_FLOAT(gl_frontsector->ceiling_yoffs)/fflatheight;
			angle = gl_frontsector->ceilingpic_angle;
		}
	}

	if (angle) // Only needs to be done if there's an altered angle
	{
		angle = (InvAngle(angle))>>ANGLETOFINESHIFT;

		// This needs to be done so that it scrolls in a different direction after rotation like software
		/*tempxs = FLOAT_TO_FIXED(scrollx);
		tempyt = FLOAT_TO_FIXED(scrolly);
		scrollx = (FIXED_TO_FLOAT(FixedMul(tempxs, FINECOSINE(angle)) - FixedMul(tempyt, FINESINE(angle))));
		scrolly = (FIXED_TO_FLOAT(FixedMul(tempxs, FINESINE(angle)) + FixedMul(tempyt, FINECOSINE(angle))));*/

		// This needs to be done so everything aligns after rotation
		// It would be done so that rotation is done, THEN the translation, but I couldn't get it to rotate AND scroll like software does
		tempxs = FLOAT_TO_FIXED(flatxref);
		tempyt = FLOAT_TO_FIXED(flatyref);
		flatxref = (FIXED_TO_FLOAT(FixedMul(tempxs, FINECOSINE(angle)) - FixedMul(tempyt, FINESINE(angle))));
		flatyref = (FIXED_TO_FLOAT(FixedMul(tempxs, FINESINE(angle)) + FixedMul(tempyt, FINECOSINE(angle))));
	}

	for (i = 0; i < (INT32)nrPlaneVerts; i++,v3d++)
	{
		// Go from the polysector's original vertex locations
		// Means the flat is offset based on the original vertex locations
		if (texflat)
		{
			v3d->s = (float)(FIXED_TO_FLOAT(polysector->origVerts[i].x) / fflatwidth) + scrollx;
			v3d->t = -(float)(FIXED_TO_FLOAT(polysector->origVerts[i].y) / fflatheight) + scrolly;
		}
		else
		{
			v3d->s = (float)((FIXED_TO_FLOAT(polysector->origVerts[i].x) / fflatwidth) - flatxref + scrollx);
			v3d->t = (float)(flatyref - (FIXED_TO_FLOAT(polysector->origVerts[i].y) / fflatheight) + scrolly);
		}

		// Need to rotate before translate
		if (angle) // Only needs to be done if there's an altered angle
		{
			tempxs = FLOAT_TO_FIXED(v3d->s);
			tempyt = FLOAT_TO_FIXED(v3d->t);
			v3d->s = (FIXED_TO_FLOAT(FixedMul(tempxs, FINECOSINE(angle)) - FixedMul(tempyt, FINESINE(angle))));
			v3d->t = (FIXED_TO_FLOAT(FixedMul(tempxs, FINESINE(angle)) + FixedMul(tempyt, FINECOSINE(angle))));
		}

		v3d->x = FIXED_TO_FLOAT(polysector->vertices[i]->x);
		v3d->y = height;
		v3d->z = FIXED_TO_FLOAT(polysector->vertices[i]->y);
	}

	// [ZE]: Apply gameplay darkness when lighting the polyobject plane.
	HWR_Lighting(&Surf, HWR_AdjustLevelLight(lightlevel), planecolormap, P_SectorUsesDirectionalLighting((FOFsector != NULL) ? FOFsector : gl_frontsector));

	if (blendmode & PF_Translucent)
	{
		Surf.PolyColor.s.alpha = (UINT8)alpha;
		blendmode |= PF_Modulated|PF_Occlude;
	}
	else
		blendmode |= PF_Masked|PF_Modulated;

	if (HWR_UseShader())
	{
		// [ZE]: Use the moving plane's sector and face to select ripples, honoring the reduced-effects setting.
		const sector_t *rippleSector = FOFsector ? FOFsector : gl_frontsector;
		if (!cv_reducevfx.value && rippleSector && R_IsRipplePlane((sector_t *)rippleSector, NULL, isceiling))
			blendmode |= PF_Ripple;
		shader = (blendmode & PF_Ripple) ? SHADER_WATER : SHADER_FLOOR;
		blendmode |= PF_ColorMapped;
	}

	HWR_ProcessPolygon(&Surf, planeVerts, nrPlaneVerts, blendmode, shader, false);
}

static void HWR_AddPolyObjectPlanes(void)
{
	size_t i;
	sector_t *polyobjsector;
	INT32 light = 0;

	// Polyobject Planes need their own function for drawing because they don't have extrasubsectors by themselves
	// It should be okay because polyobjects should always be convex anyway

	for (i  = 0; i < numpolys; i++)
	{
		polyobjsector = po_ptrs[i]->lines[0]->backsector; // the in-level polyobject sector

		if (!(po_ptrs[i]->flags & POF_RENDERPLANES)) // Only render planes when you should
			continue;

		if (po_ptrs[i]->translucency >= NUMTRANSMAPS)
			continue;

		if (polyobjsector->floorheight <= gl_frontsector->ceilingheight
			&& polyobjsector->floorheight >= gl_frontsector->floorheight
			&& (viewz < polyobjsector->floorheight))
		{
			light = R_GetPlaneLight(gl_frontsector, polyobjsector->floorheight, true);
			if (po_ptrs[i]->translucency > 0)
			{
				FSurfaceInfo Surf;
				FBITFIELD blendmode;
				memset(&Surf, 0x00, sizeof(Surf));
				blendmode = HWR_TranstableToAlpha(po_ptrs[i]->translucency, &Surf);
				HWR_AddTransparentPolyobjectFloor(&levelflats[polyobjsector->floorpic], po_ptrs[i], false, polyobjsector->floorheight,
													(light == -1 ? gl_frontsector->lightlevel : *gl_frontsector->lightlist[light].lightlevel), Surf.PolyColor.s.alpha, polyobjsector, blendmode, (light == -1 ? gl_frontsector->extra_colormap : *gl_frontsector->lightlist[light].extra_colormap));
			}
			else
			{
				HWR_GetLevelFlat(&levelflats[polyobjsector->floorpic], R_NoEncore(polyobjsector, &levelflats[polyobjsector->floorpic], false));
				HWR_RenderPolyObjectPlane(po_ptrs[i], false, polyobjsector->floorheight, PF_Occlude,
										(light == -1 ? gl_frontsector->lightlevel : *gl_frontsector->lightlist[light].lightlevel), &levelflats[polyobjsector->floorpic],
										polyobjsector, 255, (light == -1 ? gl_frontsector->extra_colormap : *gl_frontsector->lightlist[light].extra_colormap));
			}
		}

		if (polyobjsector->ceilingheight >= gl_frontsector->floorheight
			&& polyobjsector->ceilingheight <= gl_frontsector->ceilingheight
			&& (viewz > polyobjsector->ceilingheight))
		{
			light = R_GetPlaneLight(gl_frontsector, polyobjsector->ceilingheight, true);
			if (po_ptrs[i]->translucency > 0)
			{
				FSurfaceInfo Surf;
				FBITFIELD blendmode;
				memset(&Surf, 0x00, sizeof(Surf));
				blendmode = HWR_TranstableToAlpha(po_ptrs[i]->translucency, &Surf);
				HWR_AddTransparentPolyobjectFloor(&levelflats[polyobjsector->ceilingpic], po_ptrs[i], true, polyobjsector->ceilingheight,
				                                  (light == -1 ? gl_frontsector->lightlevel : *gl_frontsector->lightlist[light].lightlevel), Surf.PolyColor.s.alpha, polyobjsector, blendmode, (light == -1 ? gl_frontsector->extra_colormap : *gl_frontsector->lightlist[light].extra_colormap));
			}
			else
			{
				HWR_GetLevelFlat(&levelflats[polyobjsector->ceilingpic], R_NoEncore(polyobjsector, &levelflats[polyobjsector->ceilingpic], true));
				HWR_RenderPolyObjectPlane(po_ptrs[i], true, polyobjsector->ceilingheight, PF_Occlude,
				                          (light == -1 ? gl_frontsector->lightlevel : *gl_frontsector->lightlist[light].lightlevel), &levelflats[polyobjsector->ceilingpic],
				                          polyobjsector, 255, (light == -1 ? gl_frontsector->extra_colormap : *gl_frontsector->lightlist[light].extra_colormap));
			}
		}
	}
}

static FBITFIELD HWR_RippleBlend(sector_t *sector, ffloor_t *rover, boolean ceiling)
{
	// [ZE]: Gate plane ripples on the reduced-effects setting and keep internal 3D floor faces out of the draw queue.
	return !cv_reducevfx.value && R_IsRipplePlane(sector, rover, ceiling) ? PF_Ripple : 0;
}

// Match R_DrawSinglePlane's CUTEXTRA visibility rule before queuing either
// face. A boundary inside matching water/fog is not an exposed surface; drawing
// it would refract the already-composited outer volume again.
static boolean HWR_FOFPlaneIsHidden(const ffloor_t *plane, fixed_t height)
{
	const ffloor_t *other;
	if (!(plane->fofflags & FOF_CUTEXTRA) || !(plane->fofflags & FOF_EXTRA))
		return false;

	for (other = plane->target->ffloors; other; other = other->next)
		if ((other->fofflags & FOF_EXTRA)
			&& (plane->fofflags & (FOF_FOG|FOF_SWIMMABLE)) == (other->fofflags & (FOF_FOG|FOF_SWIMMABLE))
			&& height < *other->topheight && height > *other->bottomheight)
			return true;
	return false;
}

// -----------------+
// HWR_Subsector    : Determine floor/ceiling planes.
//                  : Add sprites of things in sector.
//                  : Draw one or more line segments.
// Notes            : Sets gl_cursectorlight to the light of the parent sector, to modulate wall textures
// -----------------+
// [ZE]: Hints for the BSP walk (m_prefetch.h). They read only fields of objects the walk has in hand at that
// point (the node, the subsector, its sector, its segs, the sprite object), write nothing, and decide nothing: each
// only asks for memory the walk is likely to read soon, most of it for the first time in the view. In a profile of
// 16-racer races on Xbox One X, about 60% of HWR_Subsector's own time, the largest single cost of the 3D view, sat
// on such first reads: each seg's flags, each sprite object, the floor polygon, each seg's linedef and corners,
// and the subsector itself. The tests and loops are in these functions, not at the call sites, so that the walk's
// functions keep their control-flow shape and with it their profile-guided optimization data.
#define HWR_PREFETCH_SEGS 16 // the most segs of one subsector to ask for
#define HWR_PREFETCH_THING_BYTES 640 // what culling, interpolating, and projecting a sprite read of its object
#define HWR_PREFETCH_PLANEPOLY_BYTES 128 // a floor polygon's point count and its first ten points

static void HWR_PrefetchThing(const mobj_t *thing)
{
	M_PrefetchSpan(thing, HWR_PREFETCH_THING_BYTES);
}

// A BSP node's child, before the bounding box tests that decide whether to walk into it.
static void HWR_PrefetchChild(UINT16 child)
{
	size_t num;

	if (!(child & NF_SUBSECTOR))
	{
		if (child < numnodes)
			M_PrefetchSpan(&nodes[child], sizeof(node_t));
		return;
	}

	num = child & ~NF_SUBSECTOR;
	if (num < numsubsectors)
		M_PrefetchSpan(&subsectors[num], sizeof(subsector_t));
	if (extrasubsectors && num < addsubsector)
		M_PrefetchSpan(&extrasubsectors[num], sizeof(extrasubsector_t));
}

// A subsector's segs, floor polygon, and first sprite object, before its planes are drawn. num is below
// numsubsectors, and line and count are the subsector's own.
static void HWR_PrefetchSubsector(size_t num, const subsector_t *sub, const seg_t *line, INT16 count)
{
	const sector_t *sector = sub->sector;

	if (count > HWR_PREFETCH_SEGS)
		count = HWR_PREFETCH_SEGS;
	if (count > 0)
		M_PrefetchSpan(line, count * sizeof(seg_t));

	if (extrasubsectors)
		M_PrefetchSpan(extrasubsectors[num].planepoly, HWR_PREFETCH_PLANEPOLY_BYTES);

	// HWR_AddSprites walks a sector's objects once per view.
	if (sector->validcount != validcount)
		HWR_PrefetchThing(sector->thinglist);
}

// What drawing a seg reads first through it: its linedef up to the last field read (the corners, flags, side numbers,
// sectors, and tripwire flag), its sidedef up to the end of the fields before the UDMF properties, and its two corners.
// The seg loop reads these for every seg that is not a miniseg or a polyobject seg (it skips those two kinds), so the
// reads here are of segs it reads too. A NULL is passed on and ignored.
// [ZE]: Upstream had no prefetch here. The profile of a ThinLTO build on Xbox showed one stall in HWR_ProcessSeg
// that was the first read of seg->sidedef and the third cache line of seg->linedef, so those are now asked for too,
// and minisegs and polyobject segs, which the loop skips, are no longer.
static void HWR_PrefetchSegTargets(const seg_t *line, INT16 count)
{
	INT16 i;

	if (count > HWR_PREFETCH_SEGS)
		count = HWR_PREFETCH_SEGS;

	for (i = 0; i < count; i++)
	{
		if (line[i].glseg || line[i].polyseg)
			continue;

		M_PrefetchSpan(line[i].linedef, offsetof(line_t, tripwire) + sizeof(boolean));
		M_PrefetchSpan(line[i].sidedef, offsetof(side_t, user));
		M_PrefetchSpan(line[i].pv1, sizeof(polyvertex_t));
		M_PrefetchSpan(line[i].pv2, sizeof(polyvertex_t));
	}
}

static void HWR_Subsector(size_t num)
{
	INT16 count;
	seg_t *line;
	subsector_t *sub;
	static sector_t tempsec; //SoM: 4/7/2000
	INT32 floorlightlevel;
	INT32 ceilinglightlevel;
	INT32 locFloorHeight, locCeilingHeight;
	INT32 cullFloorHeight, cullCeilingHeight;
	INT32 light = 0;
	extracolormap_t *floorcolormap;
	extracolormap_t *ceilingcolormap;
	ffloor_t *rover;

#ifdef PARANOIA //no risk while developing, enough debugging nights!
	if (num >= addsubsector)
		I_Error("HWR_Subsector: ss %s with numss = %s, addss = %s\n",
			sizeu1(num), sizeu2(numsubsectors), sizeu3(addsubsector));

	/*if (num >= numsubsectors)
		I_Error("HWR_Subsector: ss %i with numss = %i",
		        num,
		        numsubsectors);*/
#endif

	if (num < numsubsectors)
	{
		// subsector
		sub = &subsectors[num];
		// sector
		gl_frontsector = sub->sector;
		// how many linedefs
		count = sub->numlines;
		// first line seg
		line = &segs[sub->firstline];
		HWR_PrefetchSubsector(num, sub, line, count); // [ZE]
	}
	else
	{
		// there are no segs but only planes
		sub = &subsectors[0];
		gl_frontsector = sub->sector;
		count = 0;
		line = NULL;
	}

// [ZE]: Visit subsector lines without drawing surfaces during portal discovery.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant() && hwr_portalsearch)
	{
		while (count--)
		{
			if (!line->glseg && !line->polyseg)
				HWR_AddLine(line);
			line++;
		}
		return;
	}
#endif
	//SoM: 4/7/2000: Test to make Boom water work in Hardware mode.
	gl_frontsector = R_FakeFlat(gl_frontsector, &tempsec, &floorlightlevel,
								&ceilinglightlevel, false);
	//FIXME: Use floorlightlevel and ceilinglightlevel insted of lightlevel.

	floorcolormap = ceilingcolormap = gl_frontsector->extra_colormap;

	// ------------------------------------------------------------------------
	// sector lighting, DISABLED because it's done in HWR_StoreWallRange
	// ------------------------------------------------------------------------
	/// \todo store a RGBA instead of just intensity, allow coloured sector lighting
	//light = (FUBYTE)(sub->sector->lightlevel & 0xFF) / 255.0f;
	//gl_cursectorlight.red   = light;
	//gl_cursectorlight.green = light;
	//gl_cursectorlight.blue  = light;
	//gl_cursectorlight.alpha = light;

// ----- end special tricks -----
	cullFloorHeight   = P_GetSectorFloorZAt  (gl_frontsector, viewx, viewy);
	cullCeilingHeight = P_GetSectorCeilingZAt(gl_frontsector, viewx, viewy);
	locFloorHeight    = P_GetSectorFloorZAt  (gl_frontsector, gl_frontsector->soundorg.x, gl_frontsector->soundorg.y);
	locCeilingHeight  = P_GetSectorCeilingZAt(gl_frontsector, gl_frontsector->soundorg.x, gl_frontsector->soundorg.y);

	if (gl_frontsector->ffloors)
	{
		boolean anyMoved = gl_frontsector->moved;

		if (anyMoved == false)
		{
			for (rover = gl_frontsector->ffloors; rover; rover = rover->next)
			{
				sector_t *controlSec = &sectors[rover->secnum];
				if (controlSec->moved == true)
				{
					anyMoved = true;
					break;
				}
			}
		}

		if (anyMoved == true)
		{
			gl_frontsector->numlights = sub->sector->numlights = 0;
			R_Prep3DFloors(gl_frontsector);
			sub->sector->lightlist = gl_frontsector->lightlist;
			sub->sector->numlights = gl_frontsector->numlights;
			sub->sector->moved = gl_frontsector->moved = false;
		}

		light = R_GetPlaneLight(gl_frontsector, locFloorHeight, false);
		if (gl_frontsector->floorlightsec == -1 && !gl_frontsector->floorlightabsolute)
			floorlightlevel = max(0, min(255, *gl_frontsector->lightlist[light].lightlevel + gl_frontsector->floorlightlevel));
		floorcolormap = *gl_frontsector->lightlist[light].extra_colormap;

		light = R_GetPlaneLight(gl_frontsector, locCeilingHeight, false);
		if (gl_frontsector->ceilinglightsec == -1 && !gl_frontsector->ceilinglightabsolute)
			ceilinglightlevel = max(0, min(255, *gl_frontsector->lightlist[light].lightlevel + gl_frontsector->ceilinglightlevel));
		ceilingcolormap = *gl_frontsector->lightlist[light].extra_colormap;
	}

	sub->sector->extra_colormap = gl_frontsector->extra_colormap;

	// render floor ?
#ifdef DOPLANES
	// yeah, easy backface cull! :)
	if (cullFloorHeight < dup_viewz)
	{
		if (gl_frontsector->floorpic != skyflatnum)
		{
			if (sub->validcount != validcount)
			{
				HWR_GetLevelFlat(&levelflats[gl_frontsector->floorpic], R_NoEncore(gl_frontsector, &levelflats[gl_frontsector->floorpic], false));
				HWR_RenderPlane(sub, &extrasubsectors[num], false,
					// Hack to make things continue to work around slopes.
					locFloorHeight == cullFloorHeight ? locFloorHeight : gl_frontsector->floorheight,
					// We now return you to your regularly scheduled rendering.
					PF_Occlude | HWR_RippleBlend(gl_frontsector, NULL, false),
					floorlightlevel, &levelflats[gl_frontsector->floorpic], NULL, 255, floorcolormap);
			}
		}
		else
		{
#ifdef POLYSKY
			HWR_RenderSkyPlane(&extrasubsectors[num], locFloorHeight);
#endif
		}
	}

	if (cullCeilingHeight > dup_viewz)
	{
		if (gl_frontsector->ceilingpic != skyflatnum)
		{
			if (sub->validcount != validcount)
			{
				HWR_GetLevelFlat(&levelflats[gl_frontsector->ceilingpic], R_NoEncore(gl_frontsector, &levelflats[gl_frontsector->ceilingpic], true));
				HWR_RenderPlane(sub, &extrasubsectors[num], true,
					// Hack to make things continue to work around slopes.
					locCeilingHeight == cullCeilingHeight ? locCeilingHeight : gl_frontsector->ceilingheight,
					// We now return you to your regularly scheduled rendering.
					PF_Occlude | HWR_RippleBlend(gl_frontsector, NULL, true),
					ceilinglightlevel, &levelflats[gl_frontsector->ceilingpic], NULL, 255, ceilingcolormap);
			}
		}
		else
		{
#ifdef POLYSKY
			HWR_RenderSkyPlane(&extrasubsectors[num], locCeilingHeight);
#endif
		}
	}

#ifdef HAVE_VIBERANT
	// [ZE]: Claim sky planes only from the side they face. From the far side, Software fills only beyond
	// the marking segs' edges, which our sky walls reproduce; a claimed plane would occlude what is behind it.
	if (HWR_VibeRant() && sub->validcount != validcount)
	{
		if (gl_frontsector->floorpic == skyflatnum && cullFloorHeight < dup_viewz)
			HWR_RenderSkyClaim(sub, &extrasubsectors[num], locFloorHeight, gl_frontsector->f_slope);
		if (gl_frontsector->ceilingpic == skyflatnum && cullCeilingHeight > dup_viewz)
			HWR_RenderSkyClaim(sub, &extrasubsectors[num], locCeilingHeight, gl_frontsector->c_slope);
	}
#endif

#ifndef POLYSKY
	// Moved here because before, when above the ceiling and the floor does not have the sky flat, it doesn't draw the sky
	if (gl_frontsector->ceilingpic == skyflatnum || gl_frontsector->floorpic == skyflatnum)
		drawsky = true;
#endif

#ifdef R_FAKEFLOORS
	if (gl_frontsector->ffloors)
	{
		/// \todo fix light, xoffs, yoffs, extracolormap ?
		for (rover = gl_frontsector->ffloors;
			rover; rover = rover->next)
		{
			fixed_t cullHeight, centerHeight;

            // bottom plane
			cullHeight   = P_GetFFloorBottomZAt(rover, viewx, viewy);
			centerHeight = P_GetFFloorBottomZAt(rover, gl_frontsector->soundorg.x, gl_frontsector->soundorg.y);

			if (!(rover->fofflags & FOF_EXISTS) || !(rover->fofflags & FOF_RENDERPLANES))
				continue;
			// [ZE]: Skip planes of the fog volume already applied to the entire view.
			if ((rover->fofflags & FOF_FOG) && rover->master->frontsector == hwr_viewfog)
				continue;
			if (sub->validcount == validcount)
				continue;

			// [ZE]: Hide the lower face strictly inside matching 3D floor volumes to avoid a second refraction.
			if (!HWR_FOFPlaneIsHidden(rover, *rover->bottomheight) &&
			    centerHeight <= locCeilingHeight &&
			    centerHeight >= locFloorHeight &&
			    ((dup_viewz < cullHeight && (rover->fofflags & FOF_BOTHPLANES || !(rover->fofflags & FOF_INVERTPLANES))) ||
			     (dup_viewz > cullHeight && (rover->fofflags & FOF_BOTHPLANES || rover->fofflags & FOF_INVERTPLANES))))
			{
				if (rover->fofflags & FOF_FOG)
				{
					UINT8 alpha;

					light = R_GetPlaneLight(gl_frontsector, centerHeight, dup_viewz < cullHeight ? true : false);
					alpha = HWR_FogBlockAlpha(*gl_frontsector->lightlist[light].lightlevel, rover->master->frontsector->extra_colormap);

					HWR_AddTransparentFloor(0,
					                       &extrasubsectors[num],
										   false,
					                       *rover->bottomheight,
					                       *gl_frontsector->lightlist[light].lightlevel,
					                       alpha, rover->master->frontsector, PF_Fog|PF_NoTexture,
										   true, rover->master->frontsector->extra_colormap);
				}
				else if (rover->fofflags & FOF_TRANSLUCENT
					&& (rover->alpha < 256 || rover->blend)) // SoM: Flags are more efficient
				{
					// [ZE]: Choose lower-face overlay blending from the 3D floor's alpha and preserve ripple flags.
					FBITFIELD blendmode = HWR_GetBlendModeFlagWithAlpha(rover->blend, rover->alpha) | HWR_RippleBlend(gl_frontsector, rover, false);

					light = R_GetPlaneLight(gl_frontsector, centerHeight, dup_viewz < cullHeight ? true : false);

					HWR_AddTransparentFloor(&levelflats[*rover->bottompic],
					                       &extrasubsectors[num],
										   false,
					                       *rover->bottomheight,
					                       *gl_frontsector->lightlist[light].lightlevel,
										   max(0, min(rover->alpha, 255)), rover->master->frontsector, blendmode,
					                       false, *gl_frontsector->lightlist[light].extra_colormap);
				}
				else
				{
					HWR_GetLevelFlat(&levelflats[*rover->bottompic], R_NoEncore(gl_frontsector, &levelflats[*rover->bottompic], false));
					light = R_GetPlaneLight(gl_frontsector, centerHeight, dup_viewz < cullHeight ? true : false);
					HWR_RenderPlane(sub, &extrasubsectors[num], false, *rover->bottomheight, HWR_RippleBlend(gl_frontsector, rover, false) | PF_Occlude, *gl_frontsector->lightlist[light].lightlevel, &levelflats[*rover->bottompic],
					                rover->master->frontsector, 255, *gl_frontsector->lightlist[light].extra_colormap);
				}
			}

			// top plane
			cullHeight   = P_GetFFloorTopZAt(rover, viewx, viewy);
			centerHeight = P_GetFFloorTopZAt(rover, gl_frontsector->soundorg.x, gl_frontsector->soundorg.y);

			// [ZE]: Apply the same interior-face test to the upper face.
			if (!HWR_FOFPlaneIsHidden(rover, *rover->topheight) &&
			    centerHeight >= locFloorHeight &&
			    centerHeight <= locCeilingHeight &&
			    ((dup_viewz > cullHeight && (rover->fofflags & FOF_BOTHPLANES || !(rover->fofflags & FOF_INVERTPLANES))) ||
			     (dup_viewz < cullHeight && (rover->fofflags & FOF_BOTHPLANES || rover->fofflags & FOF_INVERTPLANES))))
			{
				if (rover->fofflags & FOF_FOG)
				{
					UINT8 alpha;

					light = R_GetPlaneLight(gl_frontsector, centerHeight, dup_viewz < cullHeight ? true : false);
					alpha = HWR_FogBlockAlpha(*gl_frontsector->lightlist[light].lightlevel, rover->master->frontsector->extra_colormap);

					HWR_AddTransparentFloor(0,
					                       &extrasubsectors[num],
										   true,
					                       *rover->topheight,
					                       *gl_frontsector->lightlist[light].lightlevel,
					                       alpha, rover->master->frontsector, PF_Fog|PF_NoTexture,
										   true, rover->master->frontsector->extra_colormap);
				}
				else if (rover->fofflags & FOF_TRANSLUCENT
					&& (rover->alpha < 256 || rover->blend)) // SoM: Flags are more efficient
				{
					// [ZE]: Choose upper-face overlay blending from the 3D floor's alpha and preserve ripple flags.
					FBITFIELD blendmode = HWR_GetBlendModeFlagWithAlpha(rover->blend, rover->alpha) | HWR_RippleBlend(gl_frontsector, rover, false);

					light = R_GetPlaneLight(gl_frontsector, centerHeight, dup_viewz < cullHeight ? true : false);

					HWR_AddTransparentFloor(&levelflats[*rover->toppic],
					                        &extrasubsectors[num],
											true,
					                        *rover->topheight,
					                        *gl_frontsector->lightlist[light].lightlevel,
											max(0, min(rover->alpha, 255)), rover->master->frontsector, blendmode,
					                        false, *gl_frontsector->lightlist[light].extra_colormap);
				}
				else
				{
					HWR_GetLevelFlat(&levelflats[*rover->toppic], R_NoEncore(gl_frontsector, &levelflats[*rover->toppic], true));
					light = R_GetPlaneLight(gl_frontsector, centerHeight, dup_viewz < cullHeight ? true : false);
					HWR_RenderPlane(sub, &extrasubsectors[num], true, *rover->topheight, HWR_RippleBlend(gl_frontsector, rover, true) | PF_Occlude, *gl_frontsector->lightlist[light].lightlevel, &levelflats[*rover->toppic],
					                  rover->master->frontsector, 255, *gl_frontsector->lightlist[light].extra_colormap);
				}
			}
		}
	}
#endif
#endif //doplanes

	// Draw all the polyobjects in this subsector
	if (sub->polyList)
	{
		polyobj_t *po = sub->polyList;

		numpolys = 0;

		// Count all the polyobjects, reset the list, and recount them
		while (po)
		{
			++numpolys;
			po = (polyobj_t *)(po->link.next);
		}

		// for render stats
		ps_numpolyobjects += numpolys;

		// Sort polyobjects
		R_SortPolyObjects(sub);

		// Draw polyobject lines.
		HWR_AddPolyObjectSegs();

		if (sub->validcount != validcount) // This validcount situation seems to let us know that the floors have already been drawn.
		{
			// Draw polyobject planes
			HWR_AddPolyObjectPlanes();
		}
	}

// Hurder ici se passe les choses INT32�essantes!
// on vient de tracer le sol et le plafond
// on trace �pr�ent d'abord les sprites et ensuite les murs
// hurdler: faux: on ajoute seulement les sprites, le murs sont trac� d'abord
	if (line)
	{
		HWR_PrefetchSegTargets(line, count); // [ZE]: The segs have had the planes' time to arrive.

		// draw sprites first, coz they are clipped to the solidsegs of
		// subsectors more 'in front'
		HWR_AddSprites(gl_frontsector);

		//Hurdler: at this point validcount must be the same, but is not because
		//         gl_frontsector doesn't point anymore to sub->sector due to
		//         the call gl_frontsector = R_FakeFlat(...)
		//         if it's not done, the sprite is drawn more than once,
		//         what looks really bad with translucency or dynamic light,
		//         without talking about the overdraw of course.
		sub->sector->validcount = validcount;/// \todo fix that in a better way

		while (count--)
		{

			if (!line->glseg && !line->polyseg) // ignore segs that belong to polyobjects
				HWR_AddLine(line);
			line++;
		}
	}

	sub->validcount = validcount;
}

//
// Renders all subsectors below a given node,
//  traversing subtree recursively.
// Just call with BSP root.

#ifdef coolhack
//t;b;l;r
static fixed_t hackbbox[4];
//BOXTOP,
//BOXBOTTOM,
//BOXLEFT,
//BOXRIGHT
static boolean HWR_CheckHackBBox(fixed_t *bb)
{
	if (bb[BOXTOP] < hackbbox[BOXBOTTOM]) //y up
		return false;
	if (bb[BOXBOTTOM] > hackbbox[BOXTOP])
		return false;
	if (bb[BOXLEFT] > hackbbox[BOXRIGHT])
		return false;
	if (bb[BOXRIGHT] < hackbbox[BOXLEFT])
		return false;
	return true;
}
#endif

// BP: big hack for a test in lighning ref : 1249753487AB
fixed_t *hwbbox;

static void HWR_RenderBSPNode(INT32 bspnum)
{
	/*//GZDoom code
	if(bspnum == -1)
	{
		HWR_Subsector(subsectors);
		return;
	}
	while(!((size_t)bspnum&(~NF_SUBSECTOR))) // Keep going until found a subsector
	{
		node_t *bsp = &nodes[bspnum];

		// Decide which side the view point is on
		INT32 side = R_PointOnSide(dup_viewx, dup_viewy, bsp);

		// Recursively divide front space (toward the viewer)
		HWR_RenderBSPNode(bsp->children[side]);

		// Possibly divide back space (away from viewer)
		side ^= 1;

		if (!HWR_CheckBBox(bsp->bbox[side]))
			return;

		bspnum = bsp->children[side];
	}

	HWR_Subsector(bspnum-1);
*/
	node_t *bsp = &nodes[bspnum];

	// Decide which side the view point is on
	INT32 side;

	ps_numbspcalls++;

	// Found a subsector?
	if (bspnum & NF_SUBSECTOR)
	{
		if (bspnum == -1)
		{
			//*(gl_drawsubsector_p++) = 0;
			HWR_Subsector(0);
		}
		else
		{
			//*(gl_drawsubsector_p++) = bspnum&(~NF_SUBSECTOR);
			HWR_Subsector(bspnum&(~NF_SUBSECTOR));
		}
		return;
	}

	// Decide which side the view point is on.
	side = R_PointOnSide(dup_viewx, dup_viewy, bsp);
	HWR_PrefetchChild(bsp->children[side]); // [ZE]

	// BP: big hack for a test in lighning ref : 1249753487AB
	hwbbox = bsp->bbox[side];

	// Recursively divide front space.
#ifdef HAVE_VIBERANT
	// [ZE]: Software clips all segs of a hidden front subsector and draws nothing.
	// Hardware draws its planes whole; a horizon line has no wall to cover them.
	if (!HWR_VibeRant() || (HWR_CheckBBox(bsp->bbox[side]) && HWR_PortalBBox(bsp->bbox[side])))
#endif
		HWR_RenderBSPNode(bsp->children[side]);

	// Possibly divide back space.
	// [ZE]: Skip a back BSP branch if its bounds lie outside the portal view.
	HWR_PrefetchChild(bsp->children[side^1]); // [ZE]
	if (HWR_CheckBBox(bsp->bbox[side^1])
#ifdef HAVE_VIBERANT
		&& (!HWR_VibeRant() || HWR_PortalBBox(bsp->bbox[side^1]))
#endif
	)
	{
		// BP: big hack for a test in lighning ref : 1249753487AB
		hwbbox = bsp->bbox[side^1];
		HWR_RenderBSPNode(bsp->children[side^1]);
	}
}

/*
//
// Clear 'stack' of subsectors to draw
//
static void HWR_ClearDrawSubsectors(void)
{
	gl_drawsubsector_p = gl_drawsubsectors;
}

//
// Draw subsectors pushed on the drawsubsectors 'stack', back to front
//
static void HWR_RenderSubsectors(void)
{
	while (gl_drawsubsector_p > gl_drawsubsectors)
	{
		HWR_RenderBSPNode(
		lastsubsec->nextsubsec = bspnum & (~NF_SUBSECTOR);
	}
}
*/

// ==========================================================================
//                                                              FROM R_MAIN.C
// ==========================================================================

//BP : exactely the same as R_InitTextureMapping
void HWR_InitTextureMapping(void)
{
	angle_t i;
	INT32 x;
	INT32 t;
	fixed_t focallength;
	fixed_t grcenterx;
	fixed_t grcenterxfrac;
	INT32 grviewwidth;

#define clipanglefov (FIELDOFVIEW>>ANGLETOFINESHIFT)

	grviewwidth = vid.width;
	grcenterx = grviewwidth/2;
	grcenterxfrac = grcenterx<<FRACBITS;

	// Use tangent table to generate viewangletox:
	//  viewangletox will give the next greatest x
	//  after the view angle.
	//
	// Calc focallength
	//  so FIELDOFVIEW angles covers SCREENWIDTH.
	focallength = FixedDiv(grcenterxfrac,
		FINETANGENT(FINEANGLES/4+clipanglefov/2));

	for (i = 0; i < FINEANGLES/2; i++)
	{
		if (FINETANGENT(i) > FRACUNIT*2)
			t = -1;
		else if (FINETANGENT(i) < -FRACUNIT*2)
			t = grviewwidth+1;
		else
		{
			t = FixedMul(FINETANGENT(i), focallength);
			t = (grcenterxfrac - t+FRACUNIT-1)>>FRACBITS;

			if (t < -1)
				t = -1;
			else if (t > grviewwidth+1)
				t = grviewwidth+1;
		}
		gl_viewangletox[i] = t;
	}

	// Scan viewangletox[] to generate xtoviewangle[]:
	//  xtoviewangle will give the smallest view angle
	//  that maps to x.
	for (x = 0; x <= grviewwidth; x++)
	{
		i = 0;
		while (gl_viewangletox[i]>x)
			i++;
		gl_xtoviewangle[x] = (i<<ANGLETOFINESHIFT) - ANGLE_90;
	}

	// Take out the fencepost cases from viewangletox.
	for (i = 0; i < FINEANGLES/2; i++)
	{
		if (gl_viewangletox[i] == -1)
			gl_viewangletox[i] = 0;
		else if (gl_viewangletox[i] == grviewwidth+1)
			gl_viewangletox[i]  = grviewwidth;
	}

	gl_clipangle = gl_xtoviewangle[0];
}

// ==========================================================================
// gl_things.c
// ==========================================================================

// sprites are drawn after all wall and planes are rendered, so that
// sprite translucency effects apply on the rendered view (instead of the background sky!!)

static UINT32 gl_visspritecount;
static gl_vissprite_t *gl_visspritechunks[MAXVISSPRITES >> VISSPRITECHUNKBITS] = {NULL};

// --------------------------------------------------------------------------
// HWR_ClearSprites
// Called at frame start.
// --------------------------------------------------------------------------
static void HWR_ClearSprites(void)
{
	gl_visspritecount = 0;
}

// --------------------------------------------------------------------------
// HWR_NewVisSprite
// --------------------------------------------------------------------------
static gl_vissprite_t gl_overflowsprite;

static gl_vissprite_t *HWR_GetVisSprite(UINT32 num)
{
		UINT32 chunk = num >> VISSPRITECHUNKBITS;

		// Allocate chunk if necessary
		if (!gl_visspritechunks[chunk])
			Z_Malloc(sizeof(gl_vissprite_t) * VISSPRITESPERCHUNK, PU_LEVEL, &gl_visspritechunks[chunk]);

		return gl_visspritechunks[chunk] + (num & VISSPRITEINDEXMASK);
}

static gl_vissprite_t *HWR_NewVisSprite(void)
{
	if (gl_visspritecount == MAXVISSPRITES)
		return &gl_overflowsprite;

	return HWR_GetVisSprite(gl_visspritecount++);
}

// [ZE]: Remove the delayed attachment depth pass because transparent ordering can interleave attachments with level surfaces.
//
// HWR_DoCulling
// Hardware version of R_DoCulling
// (see r_main.c)
static boolean HWR_DoCulling(line_t *cullheight, line_t *viewcullheight, float vz, float bottomh, float toph)
{
	float cullplane;

	if (!cullheight)
		return false;

	cullplane = FIXED_TO_FLOAT(cullheight->frontsector->floorheight);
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

// [ZE]: A translation that turns every pixel of the shadow patch into one palette color. Software subtracts (or, for a
// white shadow, adds) the object's shadow color, index 15 by default, wherever the patch has a pixel, and takes no
// color from the patch itself or from the sector's colormap (R_DrawDropShadowColumn). The patch's own pixels are a
// much darker gray, so Legacy GL's shadows were less than half as strong.
static const UINT8 *HWR_ShadowColorMap(UINT8 color)
{
	static UINT8 *maps[256];

	if (!maps[color])
	{
		maps[color] = Z_Malloc(256, PU_STATIC, NULL);
		memset(maps[color], color, 256);
	}
	return maps[color];
}

static void HWR_DrawDropShadow(mobj_t *thing, fixed_t scale)
{
	patch_t *gpatch;
	FOutVector shadowVerts[4];
	FSurfaceInfo sSurf;
	float fscale; float fx; float fy; float offset;
	float ph;
	// [ZE]: Drop the sector colormap from drop shadows so the object supplies the subtraction color.
	FBITFIELD blendmode = PF_ReverseSubtract;
	INT32 shader = SHADER_DEFAULT;
	UINT8 i;
	SINT8 flip = P_MobjFlip(thing);

	// [ZE]: Omit the sector light variable because drop shadows use full-bright modulation.
	fixed_t scalemul;
	fixed_t groundz;
	fixed_t slopez;
	pslope_t *groundslope;

	// uncapped/interpolation
	interpmobjstate_t interp = {0};

	if (R_UsingFrameInterpolation() && !paused)
	{
		// [ZE]: Hardware drawing never consumes the interpolated subsector.
		R_InterpolateMobjStateNoSubsector(thing, rendertimefrac, &interp);
	}
	else
	{
		// [ZE]: Hardware drawing never consumes the interpolated subsector.
		R_InterpolateMobjStateNoSubsector(thing, FRACUNIT, &interp);
	}

	// hitlag vibrating
	if (thing->hitlag > 0 && (thing->eflags & MFE_DAMAGEHITLAG))
	{
		fixed_t jitters = HITLAGJITTERS;
		if (R_UsingFrameInterpolation() && !paused)
			jitters += (rendertimefrac / HITLAGDIV);
		fixed_t mul = thing->hitlag * jitters;

		// perhaps there could be a way to interp this too?
		if (leveltime & 1)
		{
			mul = -mul;
		}

		interp.x += FixedMul(thing->momx, mul);
		interp.y += FixedMul(thing->momy, mul);
		interp.z += FixedMul(thing->momz, mul);
	}

	// sprite offset
	interp.x += thing->sprxoff;
	interp.y += thing->spryoff;
	interp.z += thing->sprzoff;

	groundz = R_GetShadowZ(thing, &groundslope);

	// [ZE]: Cache the shadow patch lookup and refresh it when a newly loaded file can replace the patch.
	{
		// Look the lump up again only when a file has been added since (it could replace DSHADOW)
		static lumpnum_t shadowlump = LUMPERROR;
		static UINT16 shadowwads = 0;
		if (!shadowwads || shadowwads != numwadfiles)
		{
			shadowlump = W_CheckNumForName("DSHADOW");
			shadowwads = numwadfiles;
		}
		if (shadowlump == LUMPERROR)
			gpatch = (patch_t *)W_CachePatchName("DSHADOW", PU_SPRITE);// the missing patch
		else
			gpatch = (patch_t *)W_CachePatchNum(shadowlump, PU_SPRITE);
	}
	if (!(gpatch && ((GLPatch_t *)gpatch->hardware)->mipmap->format)) return;
	// [ZE]: Map the shadow patch to the object's color so its shape subtracts the intended palette value.
	// [ZE]: The shadow colormaps are made once, filled once, and never freed.
	HWR_GetMappedPatchImmutable(gpatch, HWR_ShadowColorMap(thing->shadowcolor));

	scalemul = FixedMul(scale, (thing->radius * 2) / gpatch->height);

	ph = (float)gpatch->height;

	fscale = FIXED_TO_FLOAT(scalemul);
	fx = FIXED_TO_FLOAT(interp.x);
	fy = FIXED_TO_FLOAT(interp.y);

	if (fscale > 0.0)
	{
		offset = (ph / 2) * fscale;
	}
	else
	{
		return;
	}

	//  3--2
	//  | /|
	//  |/ |
	//  0--1

	shadowVerts[2].x = shadowVerts[3].x = fx + offset;
	shadowVerts[1].x = shadowVerts[0].x = fx - offset;
	shadowVerts[1].z = shadowVerts[2].z = fy - offset;
	shadowVerts[0].z = shadowVerts[3].z = fy + offset;

	for (i = 0; i < 4; i++)
	{
		float oldx = shadowVerts[i].x;
		float oldy = shadowVerts[i].z;
		shadowVerts[i].x = fx + ((oldx - fx) * gl_viewcos) - ((oldy - fy) * gl_viewsin);
		shadowVerts[i].z = fy + ((oldx - fx) * gl_viewsin) + ((oldy - fy) * gl_viewcos);
	}

	if (groundslope)
	{
		for (i = 0; i < 4; i++)
		{
			slopez = P_GetSlopeZAt(groundslope, FLOAT_TO_FIXED(shadowVerts[i].x), FLOAT_TO_FIXED(shadowVerts[i].z));
			shadowVerts[i].y = FIXED_TO_FLOAT(slopez) + flip * 0.05f;
		}
	}
	else
	{
		for (i = 0; i < 4; i++)
			shadowVerts[i].y = FIXED_TO_FLOAT(groundz) + flip * 0.05f;
	}

	shadowVerts[0].s = shadowVerts[3].s = 0;
	shadowVerts[2].s = shadowVerts[1].s = ((GLPatch_t *)gpatch->hardware)->max_s;

	shadowVerts[3].t = shadowVerts[2].t = 0;
	shadowVerts[0].t = shadowVerts[1].t = ((GLPatch_t *)gpatch->hardware)->max_t;

	// [ZE]: Light the shadow at full brightness without a colormap so sector lighting leaves the subtraction color intact.
	HWR_Lighting(&sSurf, 255, NULL, P_SectorUsesDirectionalLighting(thing->subsector->sector));
	sSurf.PolyColor.s.alpha = 255;

	if (thing->whiteshadow == true)
	{
		blendmode = PF_Additive;
	}

	if (HWR_UseShader())
	{
		shader = SHADER_SPRITE;
		blendmode |= PF_ColorMapped;
	}

	HWR_ProcessPolygon(&sSurf, shadowVerts, 4, blendmode|PF_Modulated, shader, false);
}

// This is expecting a pointer to an array containing 4 wallVerts for a sprite
static void HWR_RotateSpritePolyToAim(gl_vissprite_t *spr, FOutVector *wallVerts, const boolean precip)
{
	if (cv_glspritebillboarding.value
		&& spr && spr->mobj && !R_ThingIsPaperSprite(spr->mobj)
		&& wallVerts)
	{
		// uncapped/interpolation
		interpmobjstate_t interp = {0};

		// do interpolation
		if (R_UsingFrameInterpolation() && !paused)
		{
			if (spr->precip)
			{
				// [ZE]: Hardware drawing never consumes the interpolated subsector.
				R_InterpolatePrecipMobjStateNoSubsector((precipmobj_t *)spr->mobj, rendertimefrac, &interp);
			}
			else
			{
				// [ZE]: Hardware drawing never consumes the interpolated subsector.
				R_InterpolateMobjStateNoSubsector(spr->mobj, rendertimefrac, &interp);
			}
		}
		else
		{
			if (spr->precip)
			{
				// [ZE]: Hardware drawing never consumes the interpolated subsector.
				R_InterpolatePrecipMobjStateNoSubsector((precipmobj_t *)spr->mobj, FRACUNIT, &interp);
			}
			else
			{
				// [ZE]: Hardware drawing never consumes the interpolated subsector.
				R_InterpolateMobjStateNoSubsector(spr->mobj, FRACUNIT, &interp);
			}
		}

		float basey = FIXED_TO_FLOAT(interp.z);
		float lowy = wallVerts[0].y;
		if (!precip && P_MobjFlip(spr->mobj) == -1) // precip doesn't have eflags so they can't flip
		{
			basey = FIXED_TO_FLOAT(interp.z + spr->mobj->height);
		}
		// Rotate sprites to fully billboard with the camera
		// X, Y, AND Z need to be manipulated for the polys to rotate around the
		// origin, because of how the origin setting works I believe that should
		// be mobj->z or mobj->z + mobj->height
		wallVerts[2].y = wallVerts[3].y = (spr->gzt - basey) * gl_viewludsin + basey;
		wallVerts[0].y = wallVerts[1].y = (lowy - basey) * gl_viewludsin + basey;
		// translate back to be around 0 before translating back
		wallVerts[3].x += ((spr->gzt - basey) * gl_viewludcos) * gl_viewcos;
		wallVerts[2].x += ((spr->gzt - basey) * gl_viewludcos) * gl_viewcos;

		wallVerts[0].x += ((lowy - basey) * gl_viewludcos) * gl_viewcos;
		wallVerts[1].x += ((lowy - basey) * gl_viewludcos) * gl_viewcos;

		wallVerts[3].z += ((spr->gzt - basey) * gl_viewludcos) * gl_viewsin;
		wallVerts[2].z += ((spr->gzt - basey) * gl_viewludcos) * gl_viewsin;

		wallVerts[0].z += ((lowy - basey) * gl_viewludcos) * gl_viewsin;
		wallVerts[1].z += ((lowy - basey) * gl_viewludcos) * gl_viewsin;
	}
}

static float HWR_SpriteUV(gl_vissprite_t *spr, boolean vertical)
{
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant() && spr->rollgeometry)
	{
		const rollgeometry_t *g = (const rollgeometry_t *)spr->rollgeometry;
		return vertical ? g->height : g->width;
	}
#endif
	return vertical ? ((GLPatch_t *)spr->gpatch->hardware)->max_t
		: ((GLPatch_t *)spr->gpatch->hardware)->max_s;
}

// [ZE]: Software only fades newly split fullbright pieces, without tint or object lighting.
static void HWR_FadeSplitSprite(gl_vissprite_t *spr, const lightlist_t *light,
	boolean belowboundary, INT32 *lightlevel)
{
	if (belowboundary && R_ThingIsFullBright(spr->mobj)
		&& !R_ThingIsPaperSprite(spr->mobj)
		&& *light->extra_colormap
		&& ((*light->extra_colormap)->flags & CMF_FADEFULLBRIGHTSPRITES))
		*lightlevel = min(max(*light->lightlevel, 0), 255);
}

static void HWR_SplitSprite(gl_vissprite_t *spr)
{
	FOutVector wallVerts[4];
	FOutVector baseWallVerts[4]; // This is what the verts should end up as
	patch_t *gpatch;
	FSurfaceInfo Surf;
	extracolormap_t *colormap = NULL;
	INT32 lightlevel;
	boolean lightset = true;
	FBITFIELD blend = 0;
	FBITFIELD occlusion;
	INT32 shader = SHADER_DEFAULT;
	// [ZE]: Remove the split sprite's delayed-depth flag because transparent sorting handles attachment ordering.
	UINT8 alpha;

	INT32 i;
	float realtop, realbot, top, bot;
	float ttop, tbot, tmult;
	float bheight;
	float realheight, heightmult;
	const sector_t *sector = spr->mobj->subsector->sector;
	const lightlist_t *list = sector->lightlist;
	float endrealtop, endrealbot, endtop, endbot;
	float endbheight;
	float endrealheight;
	fixed_t temp;
	fixed_t v1x, v1y, v2x, v2y;

	gpatch = spr->gpatch;

	// cache the patch in the graphics card memory
	//12/12/99: Hurdler: same comment as above (for md2)
	//Hurdler: 25/04/2000: now support colormap in hardware mode
	HWR_GetMappedPatch(gpatch, spr->colormap);
	// [ZE]: Bind the split sprite's brightmap so its emissive texels stay bright across light bands.
	if (spr->gbright)
		HWR_GetSpriteBrightmap(spr->gbright);

	baseWallVerts[0].x = baseWallVerts[3].x = spr->x1;
	baseWallVerts[2].x = baseWallVerts[1].x = spr->x2;
	baseWallVerts[0].z = baseWallVerts[3].z = spr->z1;
	baseWallVerts[1].z = baseWallVerts[2].z = spr->z2;

	baseWallVerts[2].y = baseWallVerts[3].y = spr->gzt;
	baseWallVerts[0].y = baseWallVerts[1].y = spr->gz;

	v1x = FLOAT_TO_FIXED(spr->x1);
	v1y = FLOAT_TO_FIXED(spr->z1);
	v2x = FLOAT_TO_FIXED(spr->x2);
	v2y = FLOAT_TO_FIXED(spr->z2);

	if (spr->flip)
	{
		// [ZE]: Use the shader-aware horizontal extent on the left edge of a flipped sprite.
		baseWallVerts[0].s = baseWallVerts[3].s = HWR_SpriteUV(spr, 0);
		baseWallVerts[2].s = baseWallVerts[1].s = 0;
	}
	else
	{
		baseWallVerts[0].s = baseWallVerts[3].s = 0;
		// [ZE]: Use the same horizontal extent on the right edge when the sprite is unflipped.
		baseWallVerts[2].s = baseWallVerts[1].s = HWR_SpriteUV(spr, 0);
	}

	// flip the texture coords (look familiar?)
	if (spr->vflip)
	{
		// [ZE]: Use the shader-aware vertical extent on the flipped edge.
		baseWallVerts[3].t = baseWallVerts[2].t = HWR_SpriteUV(spr, 1);
		baseWallVerts[0].t = baseWallVerts[1].t = 0;
	}
	else
	{
		baseWallVerts[3].t = baseWallVerts[2].t = 0;
		// [ZE]: Use the same vertical extent on the opposite edge for an unflipped sprite.
		baseWallVerts[0].t = baseWallVerts[1].t = HWR_SpriteUV(spr, 1);
	}

	// if it has a dispoffset, push it a little towards the camera
	if (spr->dispoffset) {
		float co = -gl_viewcos*(0.05f*spr->dispoffset);
		float si = -gl_viewsin*(0.05f*spr->dispoffset);
		baseWallVerts[0].z = baseWallVerts[3].z = baseWallVerts[0].z+si;
		baseWallVerts[1].z = baseWallVerts[2].z = baseWallVerts[1].z+si;
		baseWallVerts[0].x = baseWallVerts[3].x = baseWallVerts[0].x+co;
		baseWallVerts[1].x = baseWallVerts[2].x = baseWallVerts[1].x+co;
	}

	// Let dispoffset work first since this adjust each vertex
	HWR_RotateSpritePolyToAim(spr, baseWallVerts, false);

	realtop = top = baseWallVerts[3].y;
	realbot = bot = baseWallVerts[0].y;
	ttop = baseWallVerts[3].t;
	tbot = baseWallVerts[0].t;
	// [ZE]: Skip zero-height sprites before slicing can produce invalid texture coordinates and positions.
	// A sprite without height (one squashed flat) has no pixel to draw, and each piece's texture coordinates, and for a
	// billboard its position, come from dividing by that height: infinities and values that aren't numbers, which a
	// GPU doesn't have to do anything sensible with. Software draws no row of it either.
	if (top == bot)
		return;
	tmult = (tbot - ttop) / (top - bot);

	endrealtop = endtop = baseWallVerts[2].y;
	endrealbot = endbot = baseWallVerts[1].y;

	// copy the contents of baseWallVerts into the drawn wallVerts array
	// baseWallVerts is used to know the final shape to easily get the vertex
	// co-ordinates
	memcpy(wallVerts, baseWallVerts, sizeof(baseWallVerts));

	// if sprite has linkdraw, then dont write to z-buffer (by not using PF_Occlude)
	// this will result in sprites drawn afterwards to be drawn on top like intended when using linkdraw.
	if ((spr->mobj->flags2 & MF2_LINKDRAW) && spr->mobj->tracer)
		occlusion = 0;
	else
		occlusion = PF_Occlude;

	// Determine the blendmode and translucency value
	{
		UINT32 blendmode, trans;
		if (spr->mobj->renderflags & RF_BLENDMASK)
			blendmode = (spr->mobj->renderflags & RF_BLENDMASK) >> RF_BLENDSHIFT;
		else
			blendmode = (spr->mobj->frame & FF_BLENDMASK) >> FF_BLENDSHIFT;
		if (blendmode)
			blendmode++; // realign to constants

		if (spr->mobj->renderflags & RF_TRANSMASK)
			trans = (spr->mobj->renderflags & RF_TRANSMASK) >> RF_TRANSSHIFT;
		else
			trans = (spr->mobj->frame & FF_TRANSMASK) >> FF_TRANSSHIFT;
		if (trans >= NUMTRANSMAPS)
			return; // cap

		blend = HWR_SurfaceBlend(blendmode, trans, &Surf);

		// if sprite has PF_ALWAYSONTOP, draw on top of everything.
		if (cv_debugrender_spriteclip.value || spr->mobj->renderflags & RF_ALWAYSONTOP)
			blend |= PF_NoDepthTest;

		if (!trans && !blendmode)
		{
			// BP: i agree that is little better in environement but it don't
			//     work properly under glide nor with fogcolor to ffffff :(
			// Hurdler: PF_Environement would be cool, but we need to fix
			//          the issue with the fog before
			blend |= occlusion;
		// [ZE]: Drop the delayed depth request for a split attachment now that it can be sorted with level surfaces.
		}
	}

	if (HWR_UseShader())
	{
		shader = (R_ThingIsPaperSprite(spr->mobj) || R_ThingIsFloorSprite(spr->mobj)) ? SHADER_SPRITE : SHADER_SPRITECLIPHACK;
		blend |= PF_ColorMapped;
	}

	alpha = Surf.PolyColor.s.alpha;

	// Start with the lightlevel and colormap from the top of the sprite
	lightlevel = *list[sector->numlights - 1].lightlevel;
	if (!R_ThingIsFullBright(spr->mobj) && !(spr->mobj->renderflags & RF_NOCOLORMAPS))
		colormap = *list[sector->numlights - 1].extra_colormap;

	i = 0;
	temp = FLOAT_TO_FIXED(realtop);

	lightset = HWR_OverrideObjectLightLevel(spr->mobj, &lightlevel);

	for (i = 1; i < sector->numlights; i++)
	{
		fixed_t h = P_GetLightZAt(&sector->lightlist[i], spr->mobj->x, spr->mobj->y);
		if (h <= temp)
		{
			if (!lightset)
				lightlevel = *list[i-1].lightlevel > 255 ? 255 : *list[i-1].lightlevel;
			if (!R_ThingIsFullBright(spr->mobj) && !(spr->mobj->renderflags & RF_NOCOLORMAPS))
				colormap = *list[i-1].extra_colormap;
			break;
		}
	}

	if (!lightset)
		HWR_ObjectLightLevelPost(spr, sector, &lightlevel, false);

	for (i = 0; i < sector->numlights; i++)
	{
		if (endtop < endrealbot && top < realbot)
			return;

		// even if we aren't changing colormap or lightlevel, we still need to continue drawing down the sprite
		if (!(list[i].flags & FOF_NOSHADE) && (list[i].flags & FOF_CUTSPRITES))
		{
			if (!lightset)
			{
				lightlevel = *list[i].lightlevel > 255 ? 255 : *list[i].lightlevel;
				HWR_ObjectLightLevelPost(spr, sector, &lightlevel, false);
			}

			if (!R_ThingIsFullBright(spr->mobj) && !(spr->mobj->renderflags & RF_NOCOLORMAPS))
				colormap = *list[i].extra_colormap;
// [ZE]: Use the light-list entry for lower fullbright slices when it requests sprite fading.

			temp = P_GetLightZAt(&list[i], spr->mobj->x, spr->mobj->y);
			HWR_FadeSplitSprite(spr, &list[i], i > 0
				&& temp < FLOAT_TO_FIXED(realtop) && temp > FLOAT_TO_FIXED(realbot), &lightlevel);
		}

		if (i + 1 < sector->numlights)
		{
			temp = P_GetLightZAt(&list[i+1], v1x, v1y);
			bheight = FIXED_TO_FLOAT(temp);
			temp = P_GetLightZAt(&list[i+1], v2x, v2y);
			endbheight = FIXED_TO_FLOAT(temp);
		}
		else
		{
			bheight = realbot;
			endbheight = endrealbot;
		}

		if (endbheight >= endtop && bheight >= top)
			continue;

		bot = bheight;

		if (bot < realbot)
			bot = realbot;

		endbot = endbheight;

		if (endbot < endrealbot)
			endbot = endrealbot;

		// [ZE]: A sloped light boundary can cross the sprite diagonally: above its top at one end, inside it at
		// the other. That end's slice would otherwise have its bottom over its top, a bow-tie whose inverted
		// half pokes out, with texture coordinates past the patch (one-pixel dashes of its edge color on
		// Metropolis's bumpers). The slice ends there instead.
		if (bot > top)
			bot = top;
		if (endbot > endtop)
			endbot = endtop;

		wallVerts[3].t = ttop + ((realtop - top) * tmult);
		wallVerts[2].t = ttop + ((endrealtop - endtop) * tmult);
		wallVerts[0].t = ttop + ((realtop - bot) * tmult);
		wallVerts[1].t = ttop + ((endrealtop - endbot) * tmult);

		wallVerts[3].y = top;
		wallVerts[2].y = endtop;
		wallVerts[0].y = bot;
		wallVerts[1].y = endbot;

		// The x and y only need to be adjusted in the case that it's not a papersprite
		if (cv_glspritebillboarding.value
			&& spr->mobj && !R_ThingIsPaperSprite(spr->mobj))
		{
			// Get the x and z of the vertices so billboarding draws correctly
			realheight = realbot - realtop;
			endrealheight = endrealbot - endrealtop;
			heightmult = (realtop - top) / realheight;
			wallVerts[3].x = baseWallVerts[3].x + (baseWallVerts[3].x - baseWallVerts[0].x) * heightmult;
			wallVerts[3].z = baseWallVerts[3].z + (baseWallVerts[3].z - baseWallVerts[0].z) * heightmult;

			heightmult = (endrealtop - endtop) / endrealheight;
			wallVerts[2].x = baseWallVerts[2].x + (baseWallVerts[2].x - baseWallVerts[1].x) * heightmult;
			wallVerts[2].z = baseWallVerts[2].z + (baseWallVerts[2].z - baseWallVerts[1].z) * heightmult;

			heightmult = (realtop - bot) / realheight;
			wallVerts[0].x = baseWallVerts[3].x + (baseWallVerts[3].x - baseWallVerts[0].x) * heightmult;
			wallVerts[0].z = baseWallVerts[3].z + (baseWallVerts[3].z - baseWallVerts[0].z) * heightmult;

			heightmult = (endrealtop - endbot) / endrealheight;
			wallVerts[1].x = baseWallVerts[2].x + (baseWallVerts[2].x - baseWallVerts[1].x) * heightmult;
			wallVerts[1].z = baseWallVerts[2].z + (baseWallVerts[2].z - baseWallVerts[1].z) * heightmult;
		}

		HWR_Lighting(&Surf, lightlevel, colormap, P_SectorUsesDirectionalLighting(sector) && !R_ThingIsFullBright(spr->mobj));
		HWR_SemiBrightLight(&Surf, spr->mobj); // [ZE]: Apply semibright distance-table lighting to the split piece.

		Surf.PolyColor.s.alpha = alpha;

		HWR_ProcessSpritePolygon(&Surf, wallVerts, blend|PF_Modulated, shader, spr); // [ZE]: Rolled sprites

		top = bot;
		endtop = endbot;
	}

	bot = realbot;
	endbot = endrealbot;
	if (endtop <= endrealbot && top <= realbot)
		return;

	// If we're ever down here, somehow the above loop hasn't draw all the light levels of sprite
	wallVerts[3].t = ttop + ((realtop - top) * tmult);
	wallVerts[2].t = ttop + ((endrealtop - endtop) * tmult);
	wallVerts[0].t = ttop + ((realtop - bot) * tmult);
	wallVerts[1].t = ttop + ((endrealtop - endbot) * tmult);

	wallVerts[3].y = top;
	wallVerts[2].y = endtop;
	wallVerts[0].y = bot;
	wallVerts[1].y = endbot;

	HWR_Lighting(&Surf, lightlevel, colormap, P_SectorUsesDirectionalLighting(sector));
	HWR_SemiBrightLight(&Surf, spr->mobj); // [ZE]: Apply semibright distance-table lighting to the last piece as well.

	Surf.PolyColor.s.alpha = alpha;

	HWR_ProcessSpritePolygon(&Surf, wallVerts, blend|PF_Modulated, shader, spr); // [ZE]: Rolled sprites
}

static void HWR_DrawBoundingBox(gl_vissprite_t *vis)
{
	FOutVector v[24];
	FSurfaceInfo Surf = {0};

	//
	// create a cube (side view)
	//
	//  5--4  3
	//        |
	//        |
	//  0--1  2
	//
	// repeat this 4 times (overhead)
	//
	//
	// 17    20  21    11
	//    16 15  14 10
	// 27 22  *--*  07 12
	//        |  |
	// 26 23  *--*  06 13
	//    24 00  01 02
	// 25    05  04    03
	//

	v[000].x = v[005].x = v[015].x = v[016].x = v[017].x = v[020].x =
		v[022].x = v[023].x = v[024].x = v[025].x = v[026].x = v[027].x = vis->x1; // west

	v[001].x = v[002].x = v[003].x = v[004].x = v[006].x = v[007].x =
		v[010].x = v[011].x = v[012].x = v[013].x = v[014].x = v[021].x = vis->x2; // east

	v[000].z = v[001].z = v[002].z = v[003].z = v[004].z = v[005].z =
		v[006].z = v[013].z = v[023].z = v[024].z = v[025].z = v[026].z = vis->z1; // south

	v[007].z = v[010].z = v[011].z = v[012].z = v[014].z = v[015].z =
		v[016].z = v[017].z = v[020].z = v[021].z = v[022].z = v[027].z = vis->z2; // north

	v[000].y = v[001].y = v[002].y = v[006].y = v[007].y = v[010].y =
		v[014].y = v[015].y = v[016].y = v[022].y = v[023].y = v[024].y = vis->gz; // bottom

	v[003].y = v[004].y = v[005].y = v[011].y = v[012].y = v[013].y =
		v[017].y = v[020].y = v[021].y = v[025].y = v[026].y = v[027].y = vis->gzt; // top

	// [ZE]: Convert the bounding box color to palette-aware hardware color.
	Surf.PolyColor = HWR_GetColor(R_GetBoundingBoxColor(vis->mobj));

	HWR_ProcessPolygon(&Surf, v, 24, PF_Modulated|PF_NoTexture|PF_WireFrame, SHADER_NONE, false);
}

// -----------------+
// HWR_DrawSprite   : Draw flat sprites
//                  : (monsters, bonuses, weapons, lights, ...)
// Returns          :
// -----------------+
// [ZE]: Carry Software's per-screen-column shadow shear onto the quad.
static void HWR_ShadowDrawShear(FOutVector *vertices, float skew, boolean billboard)
{
	float width, offset;
	INT32 i;
	if (!skew)
		return;
	// [ZE]: Scale shadow shear by the projected quad's width so it matches the sprite's screen-column skew.
	width = hypotf(vertices[1].x - vertices[0].x, vertices[1].z - vertices[0].z);
	offset = width * skew / 2;
	for (i = 0; i < 4; i++)
	{
		// [ZE]: Move opposite edges in opposite directions along camera-up so a pitched billboard keeps the same shear.
		float delta = (i == 0 || i == 3) ? offset : -offset;
		vertices[i].y += delta * (billboard ? gl_viewludsin : 1);
		if (billboard)
		{
			vertices[i].x += delta * gl_viewludcos * gl_viewcos;
			vertices[i].z += delta * gl_viewludcos * gl_viewsin;
		}
	}
// [ZE]: Finish the shared vertex shear before building the sprite quad.
}

// [ZE]: Share sprite geometry between drawing and transparent overlap tests so both use the same footprint.
// Geometry shared by drawing and transparent-node overlap checks.
static void HWR_SpriteVertices(gl_vissprite_t *spr, FOutVector *wallVerts)
{
	patch_t *gpatch = spr->gpatch;
	const boolean splat = !spr->precip && R_ThingIsFloorSprite(spr->mobj);
	if (splat)
	{
		F2DCoord verts[4];
		F2DCoord rotated[4];

		angle_t angle;
		float ca, sa;
		float w, h;
		float xscale, yscale;
		float xoffset, yoffset;
		float leftoffset, topoffset;
		// [ZE]: Read scale directly from the visible sprite when building floor-sprite geometry.
		float zoffset = (P_MobjFlip(spr->mobj) * 0.05f);
		pslope_t *splatslope = NULL;
		INT32 i;

		// [ZE]: Read render flags from the visible sprite so shared geometry uses the projected sprite state.
		renderflags_t renderflags = (renderflags_t)spr->renderflags;
		if (spr->rotateflags & SRF_3D || renderflags & RF_NOSPLATBILLBOARD)
			angle = spr->angle;
		else
			angle = viewangle;

		if (!spr->rotated)
			angle += spr->mobj->rollangle;

		angle = -angle;
		angle += ANGLE_90;

		topoffset = spr->spriteyoffset;
		leftoffset = spr->spritexoffset;
		if (spr->flip)
			leftoffset = ((float)gpatch->width - leftoffset);

		xscale = spr->scale * spr->spritexscale;
		yscale = spr->scale * spr->spriteyscale;

		xoffset = leftoffset * xscale;
		yoffset = topoffset * yscale;

		w = (float)gpatch->width * xscale;
		h = (float)gpatch->height * yscale;

		// Set positions

		// 3--2
		// |  |
		// 0--1

		verts[3].x = -xoffset;
		verts[3].y = yoffset;

		verts[2].x = w - xoffset;
		verts[2].y = yoffset;

		verts[1].x = w - xoffset;
		verts[1].y = -h + yoffset;

		verts[0].x = -xoffset;
		verts[0].y = -h + yoffset;

		ca = FIXED_TO_FLOAT(FINECOSINE((-angle)>>ANGLETOFINESHIFT));
		sa = FIXED_TO_FLOAT(FINESINE((-angle)>>ANGLETOFINESHIFT));

		// Rotate
		for (i = 0; i < 4; i++)
		{
			rotated[i].x = (verts[i].x * ca) - (verts[i].y * sa);
			rotated[i].y = (verts[i].x * sa) + (verts[i].y * ca);
		}

		// Translate
		for (i = 0; i < 4; i++)
		{
			wallVerts[i].x = rotated[i].x + spr->x1;
			wallVerts[i].z = rotated[i].y + spr->z1;
		}

		if (renderflags & (RF_SLOPESPLAT | RF_OBJECTSLOPESPLAT))
		{
			pslope_t *standingslope = spr->mobj->standingslope; // The slope that the object is standing on.

			// The slope that was defined for the sprite.
			if (renderflags & RF_SLOPESPLAT)
				splatslope = spr->mobj->floorspriteslope;

			if (standingslope && (renderflags & RF_OBJECTSLOPESPLAT))
				splatslope = standingslope;
		}

		// Set vertical position
		if (splatslope)
		{
			for (i = 0; i < 4; i++)
			{
				fixed_t slopez = P_GetSlopeZAt(splatslope, FLOAT_TO_FIXED(wallVerts[i].x), FLOAT_TO_FIXED(wallVerts[i].z));
				wallVerts[i].y = FIXED_TO_FLOAT(slopez) + zoffset;
			}
		}
		else
		{
			for (i = 0; i < 4; i++)
				wallVerts[i].y = FIXED_TO_FLOAT(spr->gz) + zoffset;
		}
	}
	else
	{
		// these were already scaled in HWR_ProjectSprite
		wallVerts[0].x = wallVerts[3].x = spr->x1;
		wallVerts[2].x = wallVerts[1].x = spr->x2;
		wallVerts[2].y = wallVerts[3].y = spr->gzt;
		wallVerts[0].y = wallVerts[1].y = spr->gz;

		// make a wall polygon (with 2 triangles), using the floor/ceiling heights,
		// and the 2d map coords of start/end vertices
		wallVerts[0].z = wallVerts[3].z = spr->z1;
		wallVerts[1].z = wallVerts[2].z = spr->z2;
	}

	// [ZE]: Move patch binding out of geometry construction and let the shared path handle texture coordinates.
	if (!splat)
	{
		// if it has a dispoffset, push it a little towards the camera
		if (spr->dispoffset) {
			float co = -gl_viewcos*(0.05f*spr->dispoffset);
			float si = -gl_viewsin*(0.05f*spr->dispoffset);
			wallVerts[0].z = wallVerts[3].z = wallVerts[0].z+si;
			wallVerts[1].z = wallVerts[2].z = wallVerts[1].z+si;
			wallVerts[0].x = wallVerts[3].x = wallVerts[0].x+co;
			wallVerts[1].x = wallVerts[2].x = wallVerts[1].x+co;
		}

		// Let dispoffset work first since this adjust each vertex
		HWR_RotateSpritePolyToAim(spr, wallVerts, spr->precip);
		if (!spr->precip)
			HWR_ShadowDrawShear(wallVerts, spr->shadowskew, cv_glspritebillboarding.value
				&& !R_ThingIsPaperSprite(spr->mobj));
	}

}

// [ZE]: How far the floor under a floor sprite rises over the sprite, whose corners are v. A floor sprite lies on one
// plane, its own height or the slope its object stands on, and the floor under it can be made of several.
#define HWR_SPLATSAMPLES 5 // along each side
static float HWR_FloorOverFloorSprite(const mobj_t *mobj, const FOutVector *v)
{
	const float flip = (float)P_MobjFlip(mobj);
	const float limit = FIXED_TO_FLOAT(P_BaseStepUp()); // farther than a step: another floor, not the one it lies on
	float over = -1.0f;
	INT32 i, j;

	for (i = 0; i < HWR_SPLATSAMPLES; i++)
	{
		const float a = (float)i / (HWR_SPLATSAMPLES - 1);

		for (j = 0; j < HWR_SPLATSAMPLES; j++)
		{
			// the corners go around the sprite: 0 and 1 share a side, 3 and 2 the opposite one
			const float b = (float)j / (HWR_SPLATSAMPLES - 1);
			const float x = (1 - a) * ((1 - b) * v[0].x + b * v[1].x) + a * ((1 - b) * v[3].x + b * v[2].x);
			const float y = (1 - a) * ((1 - b) * v[0].z + b * v[1].z) + a * ((1 - b) * v[3].z + b * v[2].z);
			const float z = (1 - a) * ((1 - b) * v[0].y + b * v[1].y) + a * ((1 - b) * v[3].y + b * v[2].y);
			const fixed_t fx = FLOAT_TO_FIXED(x), fy = FLOAT_TO_FIXED(y);
			const float surface = FIXED_TO_FLOAT(flip > 0 ? P_FloorzAtPos(fx, fy, mobj->z, mobj->height)
				: P_CeilingzAtPos(fx, fy, mobj->z, mobj->height));
			const float d = flip * (surface - z);

			if (d > over && d <= limit)
				over = d;
		}
	}
	return over;
}

// [ZE]: Software never hides a floor sprite behind a floor. It draws the sprite after every floor, cut only by the
// walls it sorts behind. Here each of the sprite's pixels is tested against the depth of the level, so wherever the
// floor rises over the sprite's plane the sprite was hidden: all of a sneaker panel on Robotnik Coaster's track,
// whose floor is a different slope every few units. This gives the sprite the depth it would have on its plane
// raised to clear that floor, by moving its corners toward the camera along their lines of sight, all by the same
// share of the way: the sprite stays flat, and its picture stays where Software draws it.
static void HWR_ClearFloorUnderSprite(const gl_vissprite_t *spr, FOutVector *v)
{
	const float flip = (float)P_MobjFlip(spr->mobj);
	const float clearance = 0.05f; // what HWR_SpriteVertices puts between a floor sprite and its plane
	const float over = HWR_FloorOverFloorSprite(spr->mobj, v) + clearance;
	// the sprite's plane, from three of its corners, and how far the camera is over it
	const double ax = v[1].x - v[0].x, ay = v[1].y - v[0].y, az = v[1].z - v[0].z;
	const double bx = v[3].x - v[0].x, by = v[3].y - v[0].y, bz = v[3].z - v[0].z;
	const double nx = ay*bz - az*by, ny = az*bx - ax*bz, nz = ax*by - ay*bx;
	double camera, share;
	INT32 i;

	if (over <= 0.001f || fabs(ny) < 1e-6)
		return;

	camera = flip * ((gl_viewz - v[0].y) + (nx * (gl_viewx - v[0].x) + nz * (gl_viewy - v[0].z)) / ny);
	if (camera <= over) // seen from behind, or from inside the gap: nothing in front of it to clear
		return;
	share = (camera - over * 1.25) / camera; // a quarter more, for a rise between two samples
	if (share < 0.25)
		share = 0.25;

	for (i = 0; i < 4; i++)
	{
		v[i].x = (float)(gl_viewx + share * (v[i].x - gl_viewx));
		v[i].y = (float)(gl_viewz + share * (v[i].y - gl_viewz));
		v[i].z = (float)(gl_viewy + share * (v[i].z - gl_viewy));
	}
}

static void HWR_DrawSprite(gl_vissprite_t *spr)
{
	FOutVector wallVerts[4];
	patch_t *gpatch;
	FSurfaceInfo Surf;
	const boolean splat = R_ThingIsFloorSprite(spr->mobj);

	if (!spr->mobj)
		return;

	if (!spr->mobj->subsector)
		return;

#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
	{
		if (spr->rollgeometry) ++hwr_roll_shader;
		else if (spr->rotated) ++hwr_roll_cpu;
	}
#endif

	if (spr->mobj->subsector->sector->numlights
		&& (spr->mobj->renderflags & RF_ABSOLUTELIGHTLEVEL) == 0
		&& !splat
		&& (!(spr->renderflags & RF_SHADOWDRAW) || R_ThingIsPaperSprite(spr->mobj)))
	{
		HWR_SplitSprite(spr);
		return;
	}

	// cache sprite graphics
	//12/12/99: Hurdler:
	//          OK, I don't change anything for MD2 support because I want to be
	//          sure to do it the right way. So actually, we keep normal sprite
	//          in memory and we add the md2 model if it exists for that sprite

	gpatch = spr->gpatch;

#ifdef ALAM_LIGHTING
	if (!(spr->mobj->flags2 & MF2_DEBRIS) && (spr->mobj->sprite != SPR_PLAY))
		HWR_DL_AddLight(spr, gpatch);
#endif

	// create the sprite billboard
	//
	//  3--2
	//  | /|
	//  |/ |
	//  0--1

	HWR_SpriteVertices(spr, wallVerts);
	if (splat)
		HWR_ClearFloorUnderSprite(spr, wallVerts); // [ZE]

	// cache the patch in the graphics card memory
	//12/12/99: Hurdler: same comment as above (for md2)
	//Hurdler: 25/04/2000: now support colormap in hardware mode
	HWR_GetMappedPatch(gpatch, spr->colormap);
	if (spr->gbright)
		HWR_GetSpriteBrightmap(spr->gbright);

	if (spr->flip)
	{
		wallVerts[0].s = wallVerts[3].s = HWR_SpriteUV(spr, 0);
		wallVerts[2].s = wallVerts[1].s = 0;
	}else{
		wallVerts[0].s = wallVerts[3].s = 0;
		wallVerts[2].s = wallVerts[1].s = HWR_SpriteUV(spr, 0);
	}

	// flip the texture coords (look familiar?)
	if (spr->vflip)
	{
		wallVerts[3].t = wallVerts[2].t = HWR_SpriteUV(spr, 1);
		wallVerts[0].t = wallVerts[1].t = 0;
	}else{
		wallVerts[3].t = wallVerts[2].t = 0;
		wallVerts[0].t = wallVerts[1].t = HWR_SpriteUV(spr, 1);
	}

	// This needs to be AFTER the shadows so that the regular sprites aren't drawn completely black.
	// sprite lighting by modulating the RGB components
	/// \todo coloured

	// colormap test
	{
		sector_t *sector = spr->mobj->subsector->sector;
		INT32 lightlevel = 0;
		boolean lightset = HWR_OverrideObjectLightLevel(spr->mobj, &lightlevel);
		extracolormap_t *colormap = NULL;

		if (!R_ThingIsFullBright(spr->mobj) && !(spr->mobj->renderflags & RF_NOCOLORMAPS))
			colormap = sector->extra_colormap;

		if (splat && sector->numlights)
		{
			INT32 light = R_GetPlaneLight(sector, spr->mobj->z, false);

			if (!lightset)
				lightlevel = *sector->lightlist[light].lightlevel > 255 ? 255 : *sector->lightlist[light].lightlevel;

			if (!R_ThingIsFullBright(spr->mobj) && *sector->lightlist[light].extra_colormap && !(spr->mobj->renderflags & RF_NOCOLORMAPS))
				colormap = *sector->lightlist[light].extra_colormap;
		}
		else if (!lightset)
			lightlevel = sector->lightlevel > 255 ? 255 : sector->lightlevel;

		if (!lightset)
			HWR_ObjectLightLevelPost(spr, sector, &lightlevel, false);

		HWR_Lighting(&Surf, lightlevel, colormap, P_SectorUsesDirectionalLighting(sector) && !R_ThingIsFullBright(spr->mobj));
		HWR_SemiBrightLight(&Surf, spr->mobj); // [ZE]: Apply semibright distance-table lighting to unsplit sprites as well.
	}

	{
		INT32 shader = SHADER_DEFAULT;
		FBITFIELD blend = 0;
		FBITFIELD occlusion;
// [ZE]: Drop the delayed-depth flag from unsplit sprites because attachments can enter the transparent queue.

		// if sprite has linkdraw, then dont write to z-buffer (by not using PF_Occlude)
		// this will result in sprites drawn afterwards to be drawn on top like intended when using linkdraw.
		if ((spr->mobj->flags2 & MF2_LINKDRAW) && spr->mobj->tracer)
			occlusion = 0;
		else
			occlusion = PF_Occlude;

		// Determine the blendmode and translucency value
		{
			UINT32 blendmode, trans;
			if (spr->mobj->renderflags & RF_BLENDMASK)
				blendmode = (spr->mobj->renderflags & RF_BLENDMASK) >> RF_BLENDSHIFT;
			else
				blendmode = (spr->mobj->frame & FF_BLENDMASK) >> FF_BLENDSHIFT;
			if (blendmode)
				blendmode++; // realign to constants

			if (spr->mobj->renderflags & RF_TRANSMASK)
				trans = (spr->mobj->renderflags & RF_TRANSMASK) >> RF_TRANSSHIFT;
			else
				trans = (spr->mobj->frame & FF_TRANSMASK) >> FF_TRANSSHIFT;
			if (trans >= NUMTRANSMAPS)
				return; // cap

			blend = HWR_SurfaceBlend(blendmode, trans, &Surf);

			// if sprite has PF_ALWAYSONTOP, draw on top of everything.
			if (cv_debugrender_spriteclip.value || spr->mobj->renderflags & RF_ALWAYSONTOP)
				blend |= PF_NoDepthTest;

			if (!trans && !blendmode)
			{
				// BP: i agree that is little better in environement but it don't
				//     work properly under glide nor with fogcolor to ffffff :(
				// Hurdler: PF_Environement would be cool, but we need to fix
				//          the issue with the fog before
				blend |= occlusion;
			// [ZE]: Remove the delayed depth request from this attachment blend path.
			}
		}

		if (spr->renderflags & RF_SHADOWEFFECTS)
		{
			INT32 alpha = Surf.PolyColor.s.alpha;
			alpha -= ((INT32)(spr->shadowheight / 4.0f)) + 75;
			if (alpha < 1)
				return;

			Surf.PolyColor.s.alpha = (UINT8)(alpha);
			blend = PF_Translucent|occlusion;
		// [ZE]: Leave translucent attachments to the shared order instead of requesting a later depth draw.
		}

		if (HWR_UseShader())
		{
			shader = (R_ThingIsPaperSprite(spr->mobj)
				|| R_ThingIsFloorSprite(spr->mobj)
				|| (spr->mobj->terrain && spr->mobj->terrain->floorClip)
				) ? SHADER_SPRITE : SHADER_SPRITECLIPHACK;
			blend |= PF_ColorMapped;
		}

		HWR_ProcessSpritePolygon(&Surf, wallVerts, blend|PF_Modulated, shader, spr); // [ZE]: Rolled sprites
	}
}

#ifdef HWPRECIP
// Sprite drawer for precipitation
static inline void HWR_DrawPrecipitationSprite(gl_vissprite_t *spr)
{
	INT32 shader = SHADER_DEFAULT;
	FBITFIELD blend = 0;
	FOutVector wallVerts[4];
	patch_t *gpatch;
	FSurfaceInfo Surf;

	if (!spr->mobj)
		return;

	if (!spr->mobj->subsector)
		return;

	// cache sprite graphics
	gpatch = spr->gpatch;

	// create the sprite billboard
	//
	//  3--2
	//  | /|
	//  |/ |
	//  0--1
	wallVerts[0].x = wallVerts[3].x = spr->x1;
	wallVerts[2].x = wallVerts[1].x = spr->x2;
	wallVerts[2].y = wallVerts[3].y = spr->gzt;
	wallVerts[0].y = wallVerts[1].y = spr->gz;

	// make a wall polygon (with 2 triangles), using the floor/ceiling heights,
	// and the 2d map coords of start/end vertices
	wallVerts[0].z = wallVerts[3].z = spr->z1;
	wallVerts[1].z = wallVerts[2].z = spr->z2;

	// Let dispoffset work first since this adjust each vertex
	HWR_RotateSpritePolyToAim(spr, wallVerts, true);

	wallVerts[0].s = wallVerts[3].s = 0;
	wallVerts[2].s = wallVerts[1].s = ((GLPatch_t *)gpatch->hardware)->max_s;

	wallVerts[3].t = wallVerts[2].t = 0;
	wallVerts[0].t = wallVerts[1].t = ((GLPatch_t *)gpatch->hardware)->max_t;

	// cache the patch in the graphics card memory
	//12/12/99: Hurdler: same comment as above (for md2)
	//Hurdler: 25/04/2000: now support colormap in hardware mode
	HWR_GetMappedPatch(gpatch, spr->colormap);
	// [ZE]: Bind the sprite's brightmap with its mapped patch so emissive texels keep their lighting.
	if (spr->gbright)
		HWR_GetSpriteBrightmap(spr->gbright);

	// colormap test
	{
		sector_t *sector = spr->mobj->subsector->sector;
		UINT8 lightlevel = 255;
		extracolormap_t *colormap = sector->extra_colormap;

		if (sector->numlights)
		{
			// Always use the light at the top instead of whatever I was doing before
			INT32 light = R_GetPlaneLight(sector, spr->mobj->z + spr->mobj->height, false);

			if (!R_ThingIsFullBright(spr->mobj))
				lightlevel = *sector->lightlist[light].lightlevel > 255 ? 255 : *sector->lightlist[light].lightlevel;

			if (*sector->lightlist[light].extra_colormap)
				colormap = *sector->lightlist[light].extra_colormap;
		}
		else
		{
			if (!R_ThingIsFullBright(spr->mobj))
				lightlevel = sector->lightlevel > 255 ? 255 : sector->lightlevel;

			if (sector->extra_colormap)
				colormap = sector->extra_colormap;
		}

		//lightlevel = 128 + (lightlevel>>1);

		HWR_Lighting(&Surf, lightlevel, colormap, P_SectorUsesDirectionalLighting(sector));
	}

	// Determine the blendmode and translucency value
	{
		UINT32 blendmode, trans;
		if (spr->mobj->renderflags & RF_BLENDMASK)
			blendmode = (spr->mobj->renderflags & RF_BLENDMASK) >> RF_BLENDSHIFT;
		else
			blendmode = (spr->mobj->frame & FF_BLENDMASK) >> FF_BLENDSHIFT;
		if (blendmode)
			blendmode++; // realign to constants

		if (spr->mobj->renderflags & RF_TRANSMASK)
			trans = (spr->mobj->renderflags & RF_TRANSMASK) >> RF_TRANSSHIFT;
		else
			trans = (spr->mobj->frame & FF_TRANSMASK) >> FF_TRANSSHIFT;
		if (trans >= NUMTRANSMAPS)
			return; // cap

		blend = HWR_SurfaceBlend(blendmode, trans, &Surf);
		if (!trans && !blendmode)
		{
			// BP: i agree that is little better in environement but it don't
			//     work properly under glide nor with fogcolor to ffffff :(
			// Hurdler: PF_Environement would be cool, but we need to fix
			//          the issue with the fog before
			blend |= PF_Occlude;
		}
	}

	if (HWR_UseShader())
	{
		shader = SHADER_SPRITE;
		blend |= PF_ColorMapped;
	}

	HWR_ProcessPolygon(&Surf, wallVerts, 4, blend|PF_Modulated, shader, false);
}
#endif

// [ZE]: Upstream sorted with the C library's qsort, which calls its comparison through a pointer for every pair it compares
// (from ucrtbase.dll on Windows, which the Xbox profile counted at about 4% of the 3D view). HWR_DEFINE_SORT defines a sort for
// one element type with the comparison written into it, so the compiler inlines the comparison. before(a, b) is true only
// when a must come before b (strictly). The sort is a stable merge sort: insertion-sorted runs of HWR_SORT_RUN elements, then
// merges of runs twice as long each pass. It makes O(n log n) comparisons for any input, uses no recursion, and takes an
// element from the later run only when it comes strictly before the earlier run's, so elements that neither comes before
// the other keep their order. Every index it reads or writes is bounded by count, even if before is not transitive. It sorts
// items, with scratch holding room for count elements.
#define HWR_SORT_RUN 16

#define HWR_DEFINE_SORT(name, type, before) \
static void name(type *items, type *scratch, size_t count) \
{ \
	size_t start, width; \
	type *from; \
	type *to; \
	for (start = 0; start < count; start += HWR_SORT_RUN) \
	{ \
		size_t end = (count - start < HWR_SORT_RUN) ? count : start + HWR_SORT_RUN; \
		size_t i; \
		for (i = start + 1; i < end; i++) \
		{ \
			type item = items[i]; \
			size_t j = i; \
			while (j > start && before(item, items[j - 1])) \
			{ \
				items[j] = items[j - 1]; \
				j--; \
			} \
			items[j] = item; \
		} \
	} \
	from = items; \
	to = scratch; \
	for (width = HWR_SORT_RUN; width < count; width *= 2) \
	{ \
		size_t lo; \
		for (lo = 0; lo < count; lo += 2 * width) \
		{ \
			size_t mid = (count - lo < width) ? count : lo + width; \
			size_t hi = (count - lo < 2 * width) ? count : lo + 2 * width; \
			size_t i = lo, j = mid, k = lo; \
			while (i < mid && j < hi) \
			{ \
				if (before(from[j], from[i])) \
					to[k++] = from[j++]; \
				else \
					to[k++] = from[i++]; \
			} \
			while (i < mid) \
				to[k++] = from[i++]; \
			while (j < hi) \
				to[k++] = from[j++]; \
		} \
		{ \
			type *swap = from; \
			from = to; \
			to = swap; \
		} \
	} \
	if (from != items) \
		memcpy(items, from, count * sizeof(*items)); \
}

// --------------------------------------------------------------------------
// Sort vissprites by distance
// --------------------------------------------------------------------------
gl_vissprite_t* gl_vsprorder[MAXVISSPRITES];

// Note: For more correct transparency the transparent sprites would need to be
// sorted and drawn together with transparent surfaces.

// [ZE]: Upstream sorted gl_vsprorder directly with CompareVisSprites, which read both sprites' objects (flags2, tracer,
// renderflags, frame, and the tracer's own) in every comparison. The sort now orders pointers to one key per sprite, filled
// once with everything the comparator reads, so a comparison touches only keys. The comparator gives the same result for the
// same pair of sprites, so the sort makes the same comparisons and swaps and ends in the same order.
typedef struct
{
	gl_vissprite_t *spr;
	const void *tracer; // spr->mobj->tracer if the sprite is "linkdraw" (see below), else NULL; only compared
	float tz, tracertz;
	INT32 dispoffset;
	INT32 transparency; // from the sprite's own object, as an ordinary or same-tracer comparison takes it
	INT32 mixedtransparency; // from the sprite's own object, as a linkdraw-versus-other comparison takes it
	INT32 tracertransparency; // from the tracer (linkdraw sprites only)
	boolean bbox;
} hwr_spritesortkey_t;

static hwr_spritesortkey_t hwr_spritesortkeys[MAXVISSPRITES];
static hwr_spritesortkey_t *hwr_spritesortorder[MAXVISSPRITES];

// [ZE]: The comparator's transparency expression, from CompareVisSprites.
static INT32 HWR_SpriteSortTransparency(int renderflags, int frame)
{
	return (renderflags & RF_TRANSMASK) ?
		((renderflags & RF_TRANSMASK)>>RF_TRANSSHIFT) :
		((frame & FF_TRANSMASK)>>FF_TRANSSHIFT);
}

// [ZE]: Fills a key with what CompareVisSprites read from the sprite and its objects.
static void HWR_FillSpriteSortKey(hwr_spritesortkey_t *key, gl_vissprite_t *spr)
{
	memset(key, 0, sizeof(*key));
	key->spr = spr;
	key->bbox = spr->bbox;

	// bbox doesn't need to be sorted: the comparison returns before reading anything else
	if (spr->bbox)
		return;

	key->tz = spr->tz;
	key->tracertz = spr->tracertz;
	key->dispoffset = spr->dispoffset;

	// check for precip first, because then spr->mobj is actually a precipmobj_t and does not have flags2 or tracer
	if (!spr->precip && (spr->mobj->flags2 & MF2_LINKDRAW) && spr->mobj->tracer)
	{
		key->tracer = spr->mobj->tracer;
		key->tracertransparency = HWR_SpriteSortTransparency(spr->mobj->tracer->renderflags, spr->mobj->tracer->frame);
	}

	// The comparison of a linkdraw sprite with another kind takes a non-linkdraw sprite's renderflags from its object even
	// for precipitation, while the other takes 0 for precipitation; both take its frame from the object.
	key->mixedtransparency = HWR_SpriteSortTransparency(spr->mobj->renderflags, spr->mobj->frame);
	key->transparency = HWR_SpriteSortTransparency((spr->precip ? 0 : spr->mobj->renderflags), spr->mobj->frame);
}

// [ZE]: Takes the keys themselves (upstream's CompareVisSprites took qsort's pointers to the array's elements), so the sort
// can inline it.
static int CompareVisSpriteKeys(const hwr_spritesortkey_t *key1, const hwr_spritesortkey_t *key2)
{
	// [ZE]: key1 and key2 are parameters now, instead of being cast from qsort's void* pointers.
	int idiff;
	float fdiff;
	float tz1, tz2;

	// Make transparent sprites last. Comment from the previous sort implementation:
	// Sryder:	Oh boy, while it's nice having ALL the sprites sorted properly, it fails when we bring MD2's into the
	//			mix and they want to be translucent. So let's place all the translucent sprites and MD2's AFTER
	//			everything else, but still ordered of course, the depth buffer can handle the opaque ones plenty fine.
	//			We just need to move all translucent ones to the end in order
	// TODO:	Fully sort all sprites and MD2s with walls and floors, this part will be unnecessary after that
	int transparency1;
	int transparency2;

	// [ZE]: Upstream also held each sprite's renderflags and frame here; the keys hold the transparencies instead.
	int linkdraw1;
	int linkdraw2;

	// bbox doesn't need to be sorted
	// [ZE]: From the keys, as everything below.
	if (key1->bbox || key2->bbox)
		return 0;

	// [ZE]: The key has a tracer only for a linkdraw sprite (upstream's test of the sprite and its object).
	linkdraw1 = key1->tracer != NULL;
	linkdraw2 = key2->tracer != NULL;

	// ^ is the XOR operation
	// if comparing a linkdraw and non-linkdraw sprite or 2 linkdraw sprites with different tracers, then use
	// the tracer's properties instead of the main sprite's.
	// [ZE]: The tracers are compared through the keys.
	if ((linkdraw1 && linkdraw2 && key1->tracer != key2->tracer) || (linkdraw1 ^ linkdraw2))
	{
		if (linkdraw1)
		{
			// [ZE]: The tracer's transparency, which upstream worked out from its renderflags and frame here.
			tz1 = key1->tracertz;
			transparency1 = key1->tracertransparency;
		}
		else
		{
			// [ZE]: The sprite's own, taking its renderflags from the object even for precipitation.
			tz1 = key1->tz;
			transparency1 = key1->mixedtransparency;
		}
		if (linkdraw2)
		{
			// [ZE]: As for the first sprite.
			tz2 = key2->tracertz;
			transparency2 = key2->tracertransparency;
		}
		else
		{
			// [ZE]: As for the first sprite.
			tz2 = key2->tz;
			transparency2 = key2->mixedtransparency;
		}
	}
	else
	{
		// [ZE]: The sprite's own transparency, with no renderflags for precipitation.
		tz1 = key1->tz;
		transparency1 = key1->transparency;
		tz2 = key2->tz;
		transparency2 = key2->transparency;
	}

	// first compare transparency flags, then compare tz, then compare dispoffset
	// [ZE]: Upstream worked out transparency1 and transparency2 from the renderflags and frames here (HWR_SpriteSortTransparency).

	idiff = transparency1 - transparency2;
	if (idiff != 0) return idiff;

	fdiff = tz2 - tz1; // this order seems correct when checking with apitrace. Back to front.
	if (fabsf(fdiff) < 1.0E-36f)
		return key1->dispoffset - key2->dispoffset; // [ZE]: From the keys. Smallest dispoffset first if sprites are at (almost) same location.
	else if (fdiff > 0)
		return 1;
	else
		return -1;
}

// [ZE]: The sort of the pointers to the keys, with the comparison inlined (upstream called qsort with CompareVisSprites). The
// comparison is not a strict weak order: bbox sprites compare equal to everything, and tz differences under 1.0E-36f count as
// equal, so a sprite can be equal to two that differ. The sort is stable, which makes the order of such sprites the same
// every frame; qsort left it to its implementation.
static hwr_spritesortkey_t *hwr_spritesortscratch[MAXVISSPRITES];
#define HWR_SPRITE_KEY_BEFORE(a, b) (CompareVisSpriteKeys((a), (b)) < 0)
HWR_DEFINE_SORT(HWR_SortSpriteKeys, hwr_spritesortkey_t *, HWR_SPRITE_KEY_BEFORE)

// [ZE]: Fills the keys, sorts pointers to them, and puts the sprites in gl_vsprorder in that order (upstream sorted gl_vsprorder
// itself with CompareVisSprites).
static void HWR_SortVisSprites(void)
{
	UINT32 i;
	for (i = 0; i < gl_visspritecount; i++)
	{
		// [ZE]: Upstream stored the sprite in gl_vsprorder here.
		HWR_FillSpriteSortKey(&hwr_spritesortkeys[i], HWR_GetVisSprite(i));
		hwr_spritesortorder[i] = &hwr_spritesortkeys[i];
	}
	// [ZE]: Upstream called qsort here.
	HWR_SortSpriteKeys(hwr_spritesortorder, hwr_spritesortscratch, gl_visspritecount);
	// [ZE]: The sorted sprites go to gl_vsprorder.
	for (i = 0; i < gl_visspritecount; i++)
		gl_vsprorder[i] = hwr_spritesortorder[i]->spr;
}

// A drawnode is something that points to a 3D floor, 3D side, or masked
// middle texture. This is used for sorting with sprites.
typedef struct
{
	FOutVector    wallVerts[4];
	FSurfaceInfo  Surf;
	INT32         texnum, basetexnum;
	FBITFIELD     blend;
	INT32         drawcount;
	boolean fogwall;
	INT32 lightlevel;
	extracolormap_t *wallcolormap; // Doing the lighting in HWR_RenderWall now for correct fog after sorting
} wallinfo_t;

static wallinfo_t *wallinfo = NULL;
static size_t numwalls = 0; // a list of transparent walls to be drawn

void HWR_RenderWall(FOutVector *wallVerts, FSurfaceInfo *pSurf, FBITFIELD blend, boolean fogwall, INT32 lightlevel, extracolormap_t *wallcolormap);

#define MAX_TRANSPARENTWALL 256

typedef struct
{
	extrasubsector_t *xsub;
	boolean isceiling;
	fixed_t fixedheight;
	INT32 lightlevel;
	levelflat_t *levelflat;
	INT32 alpha;
	sector_t *FOFSector;
	FBITFIELD blend;
	boolean fogplane;
	extracolormap_t *planecolormap;
	INT32 drawcount;
} planeinfo_t;

static size_t numplanes = 0; // a list of transparent floors to be drawn
static planeinfo_t *planeinfo = NULL;

typedef struct
{
	polyobj_t *polysector;
	boolean isceiling;
	fixed_t fixedheight;
	INT32 lightlevel;
	levelflat_t *levelflat;
	INT32 alpha;
	sector_t *FOFSector;
	FBITFIELD blend;
	extracolormap_t *planecolormap;
	INT32 drawcount;
} polyplaneinfo_t;

static size_t numpolyplanes = 0; // a list of transparent poyobject floors to be drawn
static polyplaneinfo_t *polyplaneinfo = NULL;

//Hurdler: 3D water sutffs
typedef struct gl_drawnode_s
{
	planeinfo_t *plane;
	polyplaneinfo_t *polyplane;
	wallinfo_t *wall;
	gl_vissprite_t *sprite;

//	struct gl_drawnode_s *next;
//	struct gl_drawnode_s *prev;
} gl_drawnode_t;

static INT32 drawcount = 0;

#define MAX_TRANSPARENTFLOOR 512

// This will likely turn into a copy of HWR_Add3DWater and replace it.
void HWR_AddTransparentFloor(levelflat_t *levelflat, extrasubsector_t *xsub, boolean isceiling, fixed_t fixedheight, INT32 lightlevel, INT32 alpha, sector_t *FOFSector, FBITFIELD blend, boolean fogplane, extracolormap_t *planecolormap)
{
	static size_t allocedplanes = 0;

	// Force realloc if buffer has been freed
	if (!planeinfo)
		allocedplanes = 0;

	if (allocedplanes < numplanes + 1)
	{
		allocedplanes += MAX_TRANSPARENTFLOOR;
		Z_Realloc(planeinfo, allocedplanes * sizeof (*planeinfo), PU_LEVEL, &planeinfo);
	}

	planeinfo[numplanes].isceiling = isceiling;
	planeinfo[numplanes].fixedheight = fixedheight;
	planeinfo[numplanes].lightlevel = (planecolormap && (planecolormap->flags & CMF_FOG)) ? lightlevel : 255;
	planeinfo[numplanes].levelflat = levelflat;
	planeinfo[numplanes].xsub = xsub;
	planeinfo[numplanes].alpha = alpha;
	planeinfo[numplanes].FOFSector = FOFSector;
	planeinfo[numplanes].blend = blend;
	planeinfo[numplanes].fogplane = fogplane;
	planeinfo[numplanes].planecolormap = planecolormap;
	planeinfo[numplanes].drawcount = drawcount++;

	numplanes++;
}

// Adding this for now until I can create extrasubsector info for polyobjects
// When that happens it'll just be done through HWR_AddTransparentFloor and HWR_RenderPlane
void HWR_AddTransparentPolyobjectFloor(levelflat_t *levelflat, polyobj_t *polysector, boolean isceiling, fixed_t fixedheight, INT32 lightlevel, INT32 alpha, sector_t *FOFSector, FBITFIELD blend, extracolormap_t *planecolormap)
{
	static size_t allocedpolyplanes = 0;

	// Force realloc if buffer has been freed
	if (!polyplaneinfo)
		allocedpolyplanes = 0;

	if (allocedpolyplanes < numpolyplanes + 1)
	{
		allocedpolyplanes += MAX_TRANSPARENTFLOOR;
		Z_Realloc(polyplaneinfo, allocedpolyplanes * sizeof (*polyplaneinfo), PU_LEVEL, &polyplaneinfo);
	}

	polyplaneinfo[numpolyplanes].isceiling = isceiling;
	polyplaneinfo[numpolyplanes].fixedheight = fixedheight;
	polyplaneinfo[numpolyplanes].lightlevel = (planecolormap && (planecolormap->flags & CMF_FOG)) ? lightlevel : 255;
	polyplaneinfo[numpolyplanes].levelflat = levelflat;
	polyplaneinfo[numpolyplanes].polysector = polysector;
	polyplaneinfo[numpolyplanes].alpha = alpha;
	polyplaneinfo[numpolyplanes].FOFSector = FOFSector;
	polyplaneinfo[numpolyplanes].blend = blend;
	polyplaneinfo[numpolyplanes].planecolormap = planecolormap;
	polyplaneinfo[numpolyplanes].drawcount = drawcount++;
	numpolyplanes++;
}

// putting sortindex and sortnode here so the comparator function can see them
gl_drawnode_t *sortnode;
size_t *sortindex;

// [ZE]: Upstream allocated the draw nodes, their index, and the transparent sprite pass's three arrays at the start of every
// view pass and freed them at its end. They are kept between passes now, each with the capacity of its allocation, and
// grown when a pass needs more. The zone frees them with the level, which clears the pointer, so a null pointer means the
// capacity is stale. A pass clears the part it uses where upstream's Z_Calloc cleared it.
static size_t hwr_sortnodecapacity, hwr_sortindexcapacity;
static size_t hwr_transboundscapacity, hwr_transobjectscapacity, hwr_transmergedcapacity;

// [ZE]: Leaves *buffer pointing at room for count elements of the given size, with contents that are not defined.
static void HWR_PassBuffer(void **buffer, size_t *capacity, size_t count, size_t size)
{
	if (!*buffer)
		*capacity = 0; // PU_LEVEL was released.
	if (*capacity < count)
	{
		size_t grown = *capacity + *capacity / 2;
		if (*buffer)
			Z_Free(*buffer);
		*buffer = NULL;
		*capacity = grown > count ? grown : count;
		Z_Malloc(*capacity * size, PU_LEVEL, buffer);
	}
}

// [ZE]: Upstream sorted sortindex with qsort and CompareDrawNodes, which found both nodes' drawcounts through sortnode in every
// comparison, and sorted each run of planes with CompareDrawNodePlanes, which did the same for their heights and drawcounts.
// The sorts below read each node once into a key, sort the keys with HWR_DEFINE_SORT, and write the indices back. Both
// orders are strict: the drawcounts are unique (a repeat is an error, as it was in CompareDrawNodes), so any correct sort
// gives qsort's result.
typedef struct
{
	INT32 primary;
	INT32 secondary;
	size_t node;
} hwr_drawnodekey_t;

// Keys and the scratch room the sort needs, kept between passes (see HWR_PassBuffer).
static hwr_drawnodekey_t *hwr_drawnodekeys;
static size_t hwr_drawnodekeyscapacity;

// Later drawcounts first.
#define HWR_DRAWNODE_BEFORE(a, b) ((a).primary > (b).primary)
// Farther from the view first, and later drawcounts first among planes at the same distance. The ties are what upstream's
// CompareDrawNodePlanes broke by reverse BSP draw order, so that coincident fog planes remap in the intended order.
#define HWR_DRAWNODE_PLANE_BEFORE(a, b) ((a).primary > (b).primary || ((a).primary == (b).primary && (a).secondary > (b).secondary))
HWR_DEFINE_SORT(HWR_SortDrawNodeKeys, hwr_drawnodekey_t, HWR_DRAWNODE_BEFORE)
HWR_DEFINE_SORT(HWR_SortDrawNodePlaneKeys, hwr_drawnodekey_t, HWR_DRAWNODE_PLANE_BEFORE)

static void HWR_WriteDrawNodeKeys(size_t *index, const hwr_drawnodekey_t *keys, size_t count)
{
	size_t i;
	for (i = 0; i < count; i++)
		index[i] = keys[i].node;
}

// Sorts the count nodes in index by drawcount, latest first (CompareDrawNodes).
static void HWR_SortDrawNodes(size_t *index, size_t count)
{
	size_t i;
	hwr_drawnodekey_t *keys;
	// A single node was never compared
	if (count < 2)
		return;
	HWR_PassBuffer((void **)&hwr_drawnodekeys, &hwr_drawnodekeyscapacity, count * 2, sizeof(*hwr_drawnodekeys));
	keys = hwr_drawnodekeys;
	for (i = 0; i < count; i++)
	{
		size_t n = index[i];
		if (sortnode[n].plane)
			keys[i].primary = sortnode[n].plane->drawcount;
		else if (sortnode[n].polyplane)
			keys[i].primary = sortnode[n].polyplane->drawcount;
		else if (sortnode[n].wall)
			keys[i].primary = sortnode[n].wall->drawcount;
		else I_Error("CompareDrawNodes: n1 unknown");
		keys[i].secondary = 0;
		keys[i].node = n;
	}
	HWR_SortDrawNodeKeys(keys, keys + count, count);
	// Equal drawcounts end up next to each other
	for (i = 1; i < count; i++)
		if (keys[i].primary == keys[i - 1].primary) I_Error("CompareDrawNodes: diff is zero");
	HWR_WriteDrawNodeKeys(index, keys, count);
}

// Sorts the count planes in index by distance from the view, farthest first, and then by drawcount, latest first
// (CompareDrawNodePlanes).
static void HWR_SortDrawNodePlanes(size_t *index, size_t count)
{
	size_t i;
	hwr_drawnodekey_t *keys;
	if (count < 2)
		return;
	HWR_PassBuffer((void **)&hwr_drawnodekeys, &hwr_drawnodekeyscapacity, count * 2, sizeof(*hwr_drawnodekeys));
	keys = hwr_drawnodekeys;
	for (i = 0; i < count; i++)
	{
		size_t n = index[i];
		if (!sortnode[n].plane) I_Error("CompareDrawNodePlanes: Uh.. This isn't a plane! (n1)");
		keys[i].primary = ABS(sortnode[n].plane->fixedheight - viewz);
		keys[i].secondary = sortnode[n].plane->drawcount;
		keys[i].node = n;
	}
	HWR_SortDrawNodePlaneKeys(keys, keys + count, count);
	HWR_WriteDrawNodeKeys(index, keys, count);
}

#ifdef HAVE_VIBERANT
// Coplanar ripple polygons are pieces of one surface, not stacked water layers.
// Keep their background immutable even when subsector polygons overlap. A wall,
// polyobject, non-ripple plane or a different slope/height starts a new capture.
static boolean HWR_WaterPlaneContinues(const planeinfo_t *previous, const planeinfo_t *current)
{
	pslope_t *a, *b;
	if (!previous || !current || !(previous->blend & current->blend & PF_Ripple)
		|| previous->fixedheight != current->fixedheight)
		return false;
	a = previous->isceiling ? previous->FOFSector->c_slope : previous->FOFSector->f_slope;
	b = current->isceiling ? current->FOFSector->c_slope : current->FOFSector->f_slope;
	return a == b;
}
#endif
// Shared transparent ordering is optional: overlap checks cost O(sprites * faces).
// Keep BSP face order, and insert blended objects before the first overlapping
// face between them and the camera. Do not use a pairwise geometry comparator in
// qsort: intersecting polygons can make that comparison non-transitive.
typedef struct
{
	float left, right, bottom, top, nearDepth, farDepth;
	float center[3], origin[3], previous[3], plane[4];
	size_t vertices;
	boolean nearClip, hasPlane;
} hwr_transbounds_t;

typedef struct
{
	size_t node, slot, sequence;
	float depth;
	INT32 dispoffset;
} hwr_transsprite_t;

// [ZE]: The transparent sprite pass's arrays, kept between passes (see HWR_PassBuffer).
static hwr_transbounds_t *hwr_transbounds;
static hwr_transsprite_t *hwr_transobjects;
static size_t *hwr_transmerged;

static void HWR_BeginSpriteDraw(void);
static void HWR_EndSpriteDraw(void);
static void HWR_DrawVisSprite(gl_vissprite_t *spr);

// [ZE]: An opaque sprite normally draws before the sorted pass. If a linked
// piece belongs behind it, sort both together so the piece cannot cover it.
static void HWR_PrepareLinkdraw(void)
{
	UINT32 i, j;
	for (i = 0; i < gl_visspritecount; ++i)
	{
		gl_vissprite_t *spr = HWR_GetVisSprite(i);
		spr->hasunderlay = false;
		spr->sortparent = NULL;
	}
	for (i = 0; i < gl_visspritecount; ++i)
	{
		gl_vissprite_t *spr = HWR_GetVisSprite(i);
		gl_vissprite_t *parent = NULL;
		if (spr->bbox || spr->precip || !spr->mobj || !(spr->mobj->flags2 & MF2_LINKDRAW) || !spr->mobj->tracer)
			continue;

		// As in the old depth lookup, use the first visible projection.
		// Defer every matching projection that has an underlay.
		for (j = 0; j < gl_visspritecount; ++j)
		{
			gl_vissprite_t *candidate = HWR_GetVisSprite(j);
			if (candidate->bbox || candidate->precip || candidate->mobj != spr->mobj->tracer)
				continue;
			if (!parent)
				parent = candidate;
			if (spr->dispoffset < candidate->dispoffset)
				candidate->hasunderlay = true;
		}
		if (parent)
		{
			// Keep nested attachments together without closing a tracer cycle.
			gl_vissprite_t *root = parent;
			while (root->sortparent)
				root = root->sortparent;
			if (root != spr)
				spr->sortparent = parent;
		}
	}
}

static boolean HWR_SpriteNeedsSorting(const gl_vissprite_t *spr)
{
	UINT32 flags, frame;
	if (spr->bbox || !spr->mobj)
		return false;
	if (spr->precip)
		return (((const precipmobj_t *)spr->mobj)->frame & (FF_TRANSMASK|FF_BLENDMASK)) != 0;
	flags = spr->mobj->renderflags;
	frame = spr->mobj->frame;
	return (flags & (RF_TRANSMASK|RF_BLENDMASK|RF_ALWAYSONTOP))
		|| (frame & (FF_TRANSMASK|FF_BLENDMASK))
		|| ((spr->mobj->flags2 & MF2_LINKDRAW) && spr->mobj->tracer)
		|| spr->hasunderlay // [ZE]: Draw the parent after its underlay.
		|| cv_debugrender_spriteclip.value;
}

static void HWR_TransparencyBoundsInit(hwr_transbounds_t *bounds)
{
	memset(bounds, 0, sizeof(*bounds));
	bounds->left = bounds->bottom = bounds->nearDepth = FLT_MAX;
	bounds->right = bounds->top = bounds->farDepth = -FLT_MAX;
}

static void HWR_TransparencyBoundsVertex(hwr_transbounds_t *bounds, const FOutVector *v)
{
	float x = v->x, y = v->y, z = v->z;
	const float point[3] = {x, y, z};
	size_t axis;
	if (!bounds->vertices)
		memcpy(bounds->origin, point, sizeof(point));
	else if (bounds->vertices >= 2 && !bounds->hasPlane)
	{
		const float a[3] = {bounds->previous[0]-bounds->origin[0],
			bounds->previous[1]-bounds->origin[1], bounds->previous[2]-bounds->origin[2]};
		const float b[3] = {x-bounds->origin[0], y-bounds->origin[1], z-bounds->origin[2]};
		float n[3] = {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
		const float length = max(fabsf(n[0]), max(fabsf(n[1]), fabsf(n[2])));
		if (length > 0.00001f && isfinite(length))
		{
			for (axis = 0; axis < 3; ++axis)
				bounds->plane[axis] = n[axis]/length;
			bounds->plane[3] = -(bounds->plane[0]*bounds->origin[0]
				+ bounds->plane[1]*bounds->origin[1] + bounds->plane[2]*bounds->origin[2]);
			bounds->hasPlane = true;
		}
	}
	for (axis = 0; axis < 3; ++axis)
		bounds->center[axis] += point[axis];
	memcpy(bounds->previous, point, sizeof(point));
	++bounds->vertices;
	transform(&x, &y, &z);
	bounds->nearDepth = min(bounds->nearDepth, z);
	bounds->farDepth = max(bounds->farDepth, z);
	if (z <= ZCLIP_PLANE || !isfinite(x) || !isfinite(y) || !isfinite(z))
	{
		bounds->nearClip = true; // Conservative overlap for a near-plane crossing.
		return;
	}
	x /= z;
	y /= z;
	bounds->left = min(bounds->left, x);
	bounds->right = max(bounds->right, x);
	bounds->bottom = min(bounds->bottom, y);
	bounds->top = max(bounds->top, y);
}

static void HWR_TransparencyBoundsFinish(hwr_transbounds_t *bounds)
{
	size_t axis;
	if (!bounds->vertices)
		return;
	for (axis = 0; axis < 3; ++axis)
		bounds->center[axis] /= bounds->vertices;
	if (bounds->nearClip)
	{
		bounds->left = bounds->bottom = -FLT_MAX;
		bounds->right = bounds->top = FLT_MAX;
	}
}

static void HWR_TransparencySurfaceBounds(const gl_drawnode_t *node, hwr_transbounds_t *bounds)
{
	size_t i;
	HWR_TransparencyBoundsInit(bounds);
	if (node->wall)
	{
		for (i = 0; i < 4; ++i)
			HWR_TransparencyBoundsVertex(bounds, &node->wall->wallVerts[i]);
	}
	else if (node->polyplane)
	{
		const polyplaneinfo_t *plane = node->polyplane;
		const polyobj_t *poly = plane->polysector;
		for (i = 0; i < poly->numVertices; ++i)
		{
			FOutVector v = {0};
			v.x = FIXED_TO_FLOAT(poly->vertices[i]->x);
			v.y = FIXED_TO_FLOAT(plane->fixedheight);
			v.z = FIXED_TO_FLOAT(poly->vertices[i]->y);
			HWR_TransparencyBoundsVertex(bounds, &v);
		}
	}
	else if (node->plane && node->plane->xsub && node->plane->xsub->planepoly)
	{
		const planeinfo_t *plane = node->plane;
		const poly_t *poly = plane->xsub->planepoly;
		const pslope_t *slope = plane->FOFSector
			? (plane->isceiling ? plane->FOFSector->c_slope : plane->FOFSector->f_slope) : NULL;
		if (poly->numpts < 3) return;
		for (i = 0; i < (size_t)poly->numpts; ++i)
		{
			FOutVector v = {0};
			v.x = poly->pts[i].x;
			v.z = poly->pts[i].y;
			v.y = FIXED_TO_FLOAT(slope ? P_GetSlopeZAt(slope, FLOAT_TO_FIXED(v.x), FLOAT_TO_FIXED(v.z)) : plane->fixedheight);
			HWR_TransparencyBoundsVertex(bounds, &v);
		}
	}
	HWR_TransparencyBoundsFinish(bounds);
}

static boolean HWR_TransparencyBehindSurface(const hwr_transbounds_t *sprite, const hwr_transbounds_t *face)
{
	float cameraSide, spriteSide;
	if (!sprite->vertices || face->vertices < 3
		|| sprite->right < face->left || sprite->left > face->right
		|| sprite->top < face->bottom || sprite->bottom > face->top)
		return false;
	if (sprite->nearDepth > face->farDepth + 0.01f)
		return true;
	if (sprite->farDepth < face->nearDepth - 0.01f)
		return false;
	if (!face->hasPlane)
		return false;
	cameraSide = face->plane[0]*gl_viewx + face->plane[1]*gl_viewz
		+ face->plane[2]*gl_viewy + face->plane[3];
	spriteSide = face->plane[0]*sprite->center[0] + face->plane[1]*sprite->center[1]
		+ face->plane[2]*sprite->center[2] + face->plane[3];
	return (cameraSide > 0.01f && spriteSide < -0.01f)
		|| (cameraSide < -0.01f && spriteSide > 0.01f);
}

static int HWR_CompareTransparentSprites(const void *a, const void *b)
{
	const hwr_transsprite_t *first = (const hwr_transsprite_t *)a;
	const hwr_transsprite_t *second = (const hwr_transsprite_t *)b;
	if (first->slot != second->slot)
		return first->slot < second->slot ? -1 : 1;
	if (first->depth != second->depth)
		return first->depth > second->depth ? -1 : 1;
	if (first->dispoffset != second->dispoffset)
		return first->dispoffset < second->dispoffset ? -1 : 1;
	return first->sequence < second->sequence ? -1 : first->sequence != second->sequence;
}

static size_t HWR_TransparentSpriteCount(void)
{
	size_t count = 0;
	UINT32 i;
	for (i = 0; i < gl_visspritecount; ++i)
		count += HWR_SpriteNeedsSorting(HWR_GetVisSprite(i));
	return count;
}

static float HWR_TransparencySpriteDepth(gl_vissprite_t *spr, const hwr_transbounds_t *bounds)
{
	float x = bounds->center[0], y = bounds->center[1], z = bounds->center[2];
	if (!spr->precip && (spr->mobj->flags2 & MF2_LINKDRAW) && spr->mobj->tracer)
	{
		// [ZE]: The caller already projected the visible parent for the
		// surface tests. Only an unresolved link needs the tracer depth.
		return spr->tracertz*gl_viewludsin
			- (FIXED_TO_FLOAT(spr->mobj->tracer->z)-gl_viewz)*gl_viewludcos;
	}
	transform(&x, &y, &z);
	return z;
}

static size_t HWR_InsertTransparentSprites(size_t faces, size_t sprites)
{
	hwr_transbounds_t *bounds;
	hwr_transsprite_t *objects;
	size_t *merged;
	size_t i, j, count = 0, out = 0;
	if (!sprites)
		return faces;
	// [ZE]: Upstream's Z_Calloc and Z_Malloc of these arrays; the cleared ones clear what the pass uses.
	bounds = NULL;
	if (faces)
	{
		HWR_PassBuffer((void **)&hwr_transbounds, &hwr_transboundscapacity, faces, sizeof(*bounds));
		bounds = hwr_transbounds;
		memset(bounds, 0, faces*sizeof(*bounds));
	}
	HWR_PassBuffer((void **)&hwr_transobjects, &hwr_transobjectscapacity, sprites, sizeof(*objects));
	objects = hwr_transobjects;
	memset(objects, 0, sprites*sizeof(*objects));
	HWR_PassBuffer((void **)&hwr_transmerged, &hwr_transmergedcapacity, faces+sprites, sizeof(*merged));
	merged = hwr_transmerged;
	for (i = 0; i < faces; ++i)
		HWR_TransparencySurfaceBounds(&sortnode[sortindex[i]], &bounds[i]);
	for (i = 0; i < gl_visspritecount; ++i)
	{
		gl_vissprite_t *spr = HWR_GetVisSprite((UINT32)i);
		gl_vissprite_t *anchor = spr; // [ZE]: Sort by the visible parent's geometry.
		hwr_transbounds_t projected;
		FOutVector v[4] = {{0}};
		boolean onTop;
		if (!HWR_SpriteNeedsSorting(spr))
			continue;
		// [ZE]: Use one footprint for the whole linkdraw chain. A wide
		// backdrop can overlap a wall that misses its narrow paper sprite.
		onTop = !spr->precip && ((spr->mobj->renderflags & RF_ALWAYSONTOP) || cv_debugrender_spriteclip.value);
		while (anchor->sortparent)
		{
			anchor = anchor->sortparent;
			onTop = onTop || (anchor->mobj->renderflags & RF_ALWAYSONTOP);
		}
		HWR_SpriteVertices(anchor, v);
		HWR_TransparencyBoundsInit(&projected);
		for (j = 0; j < 4; ++j)
			HWR_TransparencyBoundsVertex(&projected, &v[j]);
		HWR_TransparencyBoundsFinish(&projected);
		// [ZE]: The on-top slot now also follows a visible parent.
		objects[count].slot = faces + (onTop ? 1 : 0);
		if (!onTop)
			for (j = 0; j < faces; ++j)
				if (HWR_TransparencyBehindSurface(&projected, &bounds[j]))
				{
					objects[count].slot = j;
					break;
				}
		objects[count].depth = HWR_TransparencySpriteDepth(anchor, &projected); // [ZE]: Same anchor as the slot.
		if (!isfinite(objects[count].depth)) objects[count].depth = 0;
		objects[count].dispoffset = spr->dispoffset;
		objects[count].sequence = i;
		objects[count].node = faces+count;
		sortnode[faces+count].sprite = spr;
		++count;
	}
	qsort(objects, count, sizeof(*objects), HWR_CompareTransparentSprites);
	for (i = 0, j = 0; i <= faces; ++i)
	{
		while (j < count && objects[j].slot <= i)
			merged[out++] = objects[j++].node;
		if (i < faces)
			merged[out++] = sortindex[i];
	}
	while (j < count) // RF_ALWAYSONTOP follows all surfaces and ordinary sprites.
		merged[out++] = objects[j++].node;
	memcpy(sortindex, merged, out*sizeof(*merged));
	// [ZE]: Upstream freed merged, objects, and bounds here; they stay for the next pass.
	return out;
}

//
// HWR_CreateDrawNodes
// Creates and sorts a list of drawnodes for the scene being rendered.
static void HWR_CreateDrawNodes(void)
{
	// [ZE]: Include transparent sprites in the capacity for the shared draw order.
	size_t i = 0, p = 0;
	const size_t sprites = HWR_TransparentSpriteCount();
	const size_t capacity = numplanes + numpolyplanes + numwalls + sprites;
	size_t run_start = 0;

	// [ZE]: Skip the allocation and traversal when there are no transparent nodes.
	if (!capacity)
		return;
	// Dump EVERYTHING into a huge drawnode list. Then we'll sort it!
	// Could this be optimized into _AddTransparentWall/_AddTransparentPlane?
	// Hell yes! But sort algorithm must be modified to use a linked list.
	// [ZE]: Allocate draw nodes for all eligible surface and sprite entries.
	// [ZE]: The arrays are kept between passes (see HWR_PassBuffer); the nodes are cleared as Z_Calloc cleared them.
	HWR_PassBuffer((void **)&sortnode, &hwr_sortnodecapacity, capacity, sizeof(*sortnode));
	memset(sortnode, 0, capacity*sizeof(*sortnode));
	// todo:
	// However, in reality we shouldn't be re-copying and shifting all this information
	// that is already lying around. This should all be in some sort of linked list or lists.
	// [ZE]: Size the index array for that same combined node count.
	HWR_PassBuffer((void **)&sortindex, &hwr_sortindexcapacity, capacity, sizeof(*sortindex));

	ps_hw_nodesorttime = I_GetPreciseTime();

	for (i = 0; i < numplanes; i++, p++)
	{
		sortnode[p].plane = &planeinfo[i];
		sortindex[p] = p;
	}

	for (i = 0; i < numpolyplanes; i++, p++)
	{
		sortnode[p].polyplane = &polyplaneinfo[i];
		sortindex[p] = p;
	}

	for (i = 0; i < numwalls; i++, p++)
	{
		sortnode[p].wall = &wallinfo[i];
		sortindex[p] = p;
	}

	ps_numdrawnodes = p;

	// p is the number of stuff to sort

	// sort the list based on the value of the 'drawcount' member of the drawnodes.
	// [ZE]: Upstream called qsort with CompareDrawNodes here.
	HWR_SortDrawNodes(sortindex, p);

	// an additional pass is needed to correct the order of consecutive planes in the list.
	// for each consecutive run of planes in the list, sort that run based on plane height and view height.
	// [ZE]: Limit the consecutive plane sort to the surface entries collected before sprite insertion.
	while (run_start + 1 < p)// p-1 because a 1 plane run at the end of the list does not count
	{
		// locate run start
		if (sortnode[sortindex[run_start]].plane)
		{
			// found it, now look for run end
			size_t run_end;// (inclusive)
			for (i = run_start+1; i < p; i++)// size_t and UINT32 being used mixed here... shouldnt break anything though..
			{
				if (!sortnode[sortindex[i]].plane) break;
			}
			run_end = i-1;
			if (run_end > run_start)// if there are multiple consecutive planes, not just one
			{
				// consecutive run of planes found, now sort it
				// [ZE]: Upstream called qsort with CompareDrawNodePlanes here.
				HWR_SortDrawNodePlanes(sortindex + run_start, run_end - run_start + 1);
			}
			run_start = run_end + 1;// continue looking for runs coming right after this one
		}
		else
		{
			// this wasnt the run start, try next one
			run_start++;
		}
	}

	// [ZE]: Insert blended sprites among surfaces and record the resulting node count.
	p = HWR_InsertTransparentSprites(p, sprites);
	ps_numdrawnodes = (INT32)p;
	ps_hw_nodesorttime = I_GetPreciseTime() - ps_hw_nodesorttime;

	ps_hw_nodedrawtime = I_GetPreciseTime();

	// Okay! Let's draw it all! Woo!
	HWD.pfnSetTransform(&atransform);
	HWD.pfnSetShader(SHADER_DEFAULT);
	// [ZE]: Set up sprite drawing only when the shared transparent pass contains sprites.
	if (sprites) HWR_BeginSpriteDraw();

	for (i = 0; i < p; i++)
	{
// [ZE]: Keep the captured background across pieces of one water surface so overlaps do not refract it twice.
#ifdef HAVE_VIBERANT
		if (HWR_VibeRant())
		{
			const planeinfo_t *plane = sortnode[sortindex[i]].plane;
			const planeinfo_t *previous = i ? sortnode[sortindex[i-1]].plane : NULL;
			HWD.pfnSetSpecialState(HWD_SET_WATER_SURFACE,
				plane && (plane->blend & PF_Ripple) ? (HWR_WaterPlaneContinues(previous, plane) ? 2 : 1) : 0);
		}
#endif
		if (sortnode[sortindex[i]].plane)
		{
			// We aren't traversing the BSP tree, so make gl_frontsector null to avoid crashes.
			gl_frontsector = NULL;

			if (!(sortnode[sortindex[i]].plane->blend & PF_NoTexture))
				HWR_GetLevelFlat(sortnode[sortindex[i]].plane->levelflat, R_NoEncore(sortnode[sortindex[i]].plane->FOFSector, sortnode[sortindex[i]].plane->levelflat, sortnode[sortindex[i]].plane->isceiling));
			HWR_RenderPlane(NULL, sortnode[sortindex[i]].plane->xsub, sortnode[sortindex[i]].plane->isceiling, sortnode[sortindex[i]].plane->fixedheight, sortnode[sortindex[i]].plane->blend, sortnode[sortindex[i]].plane->lightlevel,
				sortnode[sortindex[i]].plane->levelflat, sortnode[sortindex[i]].plane->FOFSector, sortnode[sortindex[i]].plane->alpha, sortnode[sortindex[i]].plane->planecolormap);
		}
		else if (sortnode[sortindex[i]].polyplane)
		{
			// We aren't traversing the BSP tree, so make gl_frontsector null to avoid crashes.
			gl_frontsector = NULL;

			if (!(sortnode[sortindex[i]].polyplane->blend & PF_NoTexture))
				HWR_GetLevelFlat(sortnode[sortindex[i]].polyplane->levelflat, R_NoEncore(sortnode[sortindex[i]].polyplane->FOFSector, sortnode[sortindex[i]].polyplane->levelflat, sortnode[sortindex[i]].polyplane->isceiling));
			HWR_RenderPolyObjectPlane(sortnode[sortindex[i]].polyplane->polysector, sortnode[sortindex[i]].polyplane->isceiling, sortnode[sortindex[i]].polyplane->fixedheight, sortnode[sortindex[i]].polyplane->blend, sortnode[sortindex[i]].polyplane->lightlevel,
				sortnode[sortindex[i]].polyplane->levelflat, sortnode[sortindex[i]].polyplane->FOFSector, sortnode[sortindex[i]].polyplane->alpha, sortnode[sortindex[i]].polyplane->planecolormap);
		}
		else if (sortnode[sortindex[i]].wall)
		{
			if (!(sortnode[sortindex[i]].wall->blend & PF_NoTexture))
				HWR_GetTexture(sortnode[sortindex[i]].wall->texnum, sortnode[sortindex[i]].wall->basetexnum);
			HWR_RenderWall(sortnode[sortindex[i]].wall->wallVerts, &sortnode[sortindex[i]].wall->Surf, sortnode[sortindex[i]].wall->blend, sortnode[sortindex[i]].wall->fogwall,
				sortnode[sortindex[i]].wall->lightlevel, sortnode[sortindex[i]].wall->wallcolormap);
		}
		// [ZE]: Draw a queued sprite at its place among the transparent surfaces without inheriting a surface sector.
		else if (sortnode[sortindex[i]].sprite)
		{
			gl_frontsector = NULL;
			HWR_DrawVisSprite(sortnode[sortindex[i]].sprite);
		}
	}
	// [ZE]: Finish sprite drawing and clear the water state before the next pass.
	if (sprites) HWR_EndSpriteDraw();

	if (HWR_VibeRant())
		HWD.pfnSetSpecialState(HWD_SET_WATER_SURFACE, 0);

	ps_hw_nodedrawtime = I_GetPreciseTime() - ps_hw_nodedrawtime;

	numwalls = 0;
	numplanes = 0;
	numpolyplanes = 0;

	// [ZE]: Upstream freed sortnode and sortindex here (and cleared the pointers, which a later pass starts from).
	// They are kept for the next pass: nothing reads them between passes, and the level's end frees them.
}

// --------------------------------------------------------------------------
//  Draw all vissprites
// --------------------------------------------------------------------------

// added the stransform so they can be switched as drawing happenes so MD2s and sprites are sorted correctly with each other
// [ZE]: Extract sprite setup so the ordinary and transparent passes can both use it.
static void HWR_BeginSpriteDraw(void)
{
// [ZE]: Move loop and shadow state out of setup so each sprite pass owns its own traversal.
#ifdef BAD_MODEL_OPTIONS
	HWD.pfnSetSpecialState(HWD_SET_MODEL_LIGHTING, cv_glmodellighting.value);
#else
	HWD.pfnSetSpecialState(HWD_SET_MODEL_LIGHTING, 1);
#endif

// [ZE]: End shared sprite setup before any pass-specific drawing.
}

// [ZE]: Extract common sprite cleanup for both draw passes.
static void HWR_EndSpriteDraw(void)
{
	HWD.pfnSetSpecialState(HWD_SET_MODEL_LIGHTING, 0);

	// [ZE]: Remove the attachment depth replay because the shared queue can order attachments with level surfaces.
	// Work around a r_opengl.c bug with PF_Invisible by making this SetBlend call
	// where PF_Invisible is off and PF_Masked is on.
	// [ZE]: Drop the obsolete description of the old attachment depth state.
	// Without this workaround the rest of the draw calls in this frame (including UI, screen texture)
	// can get drawn using an incorrect glBlendFunc, resulting in a occasional black screen.
	HWD.pfnSetBlend(PF_Translucent|PF_Occlude|PF_Masked);
}

// [ZE]: Share per-sprite shadow handling so an attachment and its tracer do not draw the same shadow twice.
static void HWR_DrawSpriteShadow(gl_vissprite_t *spr, boolean *skipshadow)
{
	if (spr->bbox || spr->precip || !spr->mobj)
		return;
	if (spr->mobj && spr->mobj->shadowscale && cv_shadow.value && !*skipshadow)
	{
		HWR_DrawDropShadow(spr->mobj, spr->mobj->shadowscale);
	}

	if ((spr->mobj->flags2 & MF2_LINKDRAW) && spr->mobj->tracer)
	{
		// If this linkdraw sprite is behind a sprite that has a shadow,
		// then that shadow has to be drawn first, otherwise the shadow ends up on top of
		// the linkdraw sprite because the linkdraw sprite does not modify the z-buffer.
		// The !*skipshadow check is there in case there are multiple linkdraw sprites connected
		// to the same tracer, so the tracer's shadow only gets drawn once.
		if (cv_shadow.value && !*skipshadow && spr->dispoffset < 0 && spr->mobj->tracer->shadowscale)
		{
			HWR_DrawDropShadow(spr->mobj->tracer, spr->mobj->tracer->shadowscale);
			*skipshadow = true;
			// The next sprite in this loop should be either another linkdraw sprite or the tracer.
			// When the tracer is inevitably encountered, skipshadow will cause it's shadow
			// to get skipped and skipshadow will get set to false by the 'else' clause below.
		}
	}
	else
	{
		*skipshadow = false;
	}
}

static void HWR_DrawVisSprite(gl_vissprite_t *spr)
{
	if (spr->bbox)
		HWR_DrawBoundingBox(spr);
	else
#ifdef HWPRECIP
	if (spr->precip)
		HWR_DrawPrecipitationSprite(spr);
	else
#endif
	{
		// [ZE]: With models off, upstream's test below ends in HWR_DrawSprite(spr) in both branches: the
		// player branch's first condition is !cv_glmodels.value, and so is the other branch's, and neither
		// reads anything else before it (|| stops there). The test's own reads, spr->mobj->skin (a cold cache
		// line of the object) and spr->mobj->sprite, decide nothing, so they are skipped, with spr->mobj
		// null or not.
		if (!cv_glmodels.value)
		{
			HWR_DrawSprite(spr);
			return;
		}

		if (spr->mobj && spr->mobj->skin && spr->mobj->sprite == SPR_PLAY)
		{
			if (!cv_glmodels.value || md2_playermodels[((skin_t*)(spr->mobj->skin))->skinnum].notfound || md2_playermodels[((skin_t*)(spr->mobj->skin))->skinnum].scale < 0.0f)
				HWR_DrawSprite(spr);
			else
			{
				if (!HWR_DrawModel(spr))
					HWR_DrawSprite(spr);
			}
		}
		else
		{
			if (!cv_glmodels.value || md2_models[spr->mobj->sprite].notfound || md2_models[spr->mobj->sprite].scale < 0.0f)
				HWR_DrawSprite(spr);
			else
			{
				if (!HWR_DrawModel(spr))
					HWR_DrawSprite(spr);
			}
		}
	}
}

// [ZE]: A hint for the sprite draw loop (m_prefetch.h). Sprites are drawn in depth order, not in the order the
// level walk found them, so each one's visible sprite, patch header, and object are cold reads: in a profile of
// 16-racer races on Xbox One X, HWR_DrawVisSprite spent 75% of its time on the first read of the object, and
// HWR_DrawSprite and HWR_SpriteVertices on the patch and the object after it. The sprite asked for is a few
// entries ahead, so none of these reads depends on one that is still loading. Reads only the visible sprite
// (already requested two draws ago) and the sort order, writes nothing, and decides nothing. The tests are in
// the function so that HWR_DrawSprites keeps its control-flow shape for profile-guided optimization.
static void HWR_PrefetchVisSpriteAt(UINT32 index)
{
	const gl_vissprite_t *spr;

	if (index >= gl_visspritecount)
		return;

	spr = gl_vsprorder[index];
	if (!spr)
		return;

	M_PrefetchSpan(spr, sizeof(*spr));
	if (!spr->bbox)
		M_PrefetchSpan(spr->gpatch, offsetof(patch_t, hardware) + sizeof(void *));
	if (!spr->bbox && !spr->precip)
		HWR_PrefetchThing(spr->mobj);
}

static void HWR_DrawSprites(void)
{
	UINT32 i;
	boolean skipshadow = false;
	HWR_PrepareLinkdraw(); // [ZE]: Resolve this view before either pass selects sprites.
	HWR_BeginSpriteDraw();
	HWR_PrefetchVisSpriteAt(0); // [ZE]
	HWR_PrefetchVisSpriteAt(1); // [ZE]
	for (i = 0; i < gl_visspritecount; ++i)
	{
		gl_vissprite_t *spr = gl_vsprorder[i];
		HWR_PrefetchVisSpriteAt(i + 2); // [ZE]
		// Shadows stay on the ground pass so water/fog in front can affect them.
		HWR_DrawSpriteShadow(spr, &skipshadow);
		if (!HWR_SpriteNeedsSorting(spr))
			HWR_DrawVisSprite(spr);
	}
	HWR_EndSpriteDraw();
}

// [ZE]: Software hides some springs completely, and maps rely on it: Metropolis's yellow bumper strips and Mega
// Collision Chaos's barrier blocks are built from springs set inside solid. Software gets there by clipping a sprite
// against the silhouette of the walls and 3D floors it is drawn behind, which depends on where the camera is. This is
// the same decision made without the camera: a spring whose body is wholly inside solid, at its position or at the
// point where its sprite is drawn, is not drawn at all (no sprite, no model, no drop shadow). Every other spring is
// drawn like any other sprite or model, with the ordinary depth test and nothing else. A horizontal spring's sprite
// is drawn one radius behind its position (the end of P_SetupSpawnedMapThing), which is why the second point is
// tested: a bumper's springs can stand in the open while their sprites are inside it. Only game state is read.
// The spring's heights are the last tic's and a moving floor's are the frame's (interpolated), so a spring that exactly
// fills a moving 3D floor can be judged against heights a fraction of a tic apart.

// Software draws neither a fog 3D floor nor a see-through one over a sprite as a solid.
static boolean HWR_SpringSeeThrough(const ffloor_t *fof)
{
	return fof && ((fof->fofflags & FOF_FOG)
		|| ((fof->fofflags & FOF_TRANSLUCENT) && (fof->alpha < 256 || fof->blend)));
}

// Whether the thing's body, the heights from its z to its top, is wholly under the floor, wholly over the ceiling, or
// wholly inside one opaque 3D floor of the sector that isn't water, at (x, y).
static boolean HWR_SpringBodyInSolid(const mobj_t *thing, const sector_t *sector, fixed_t x, fixed_t y)
{
	const fixed_t top = thing->z + thing->height;
	const ffloor_t *rover;

	if (top <= P_GetSectorFloorZAt(sector, x, y) || thing->z >= P_GetSectorCeilingZAt(sector, x, y))
		return true;

	for (rover = sector->ffloors; rover; rover = rover->next)
	{
		// Water is no solid even when it is opaque: a camera in it sees what stands in it.
		if (!(rover->fofflags & FOF_EXISTS) || !(rover->fofflags & FOF_RENDERSIDES)
			|| !(rover->fofflags & FOF_RENDERPLANES) || (rover->fofflags & FOF_SWIMMABLE) || HWR_SpringSeeThrough(rover))
			continue;
		if (thing->z >= P_GetFFloorBottomZAt(rover, x, y) && top <= P_GetFFloorTopZAt(rover, x, y))
			return true;
	}
	return false;
}

// Whether a thing is a spring that is not to be drawn. RF_ALWAYSONTOP things, and every spring while
// cv_debugrender_spriteclip is on, are drawn without the depth test, so they stay.
static boolean HWR_SpringHidden(const mobj_t *thing)
{
	if (!(thing->flags & MF_SPRING) || !thing->subsector
		|| (thing->renderflags & RF_ALWAYSONTOP) || cv_debugrender_spriteclip.value)
		return false;
	if (HWR_SpringBodyInSolid(thing, thing->subsector->sector, thing->x, thing->y))
		return true;
	if (thing->sprxoff || thing->spryoff)
	{
		const fixed_t x = thing->x + thing->sprxoff, y = thing->y + thing->spryoff;
		return HWR_SpringBodyInSolid(thing, R_PointInSubsector(x, y)->sector, x, y);
	}
	return false;
}
// End [ZE] spring hiding.

// --------------------------------------------------------------------------
// HWR_AddSprites
// During BSP traversal, this adds sprites by sector.
// --------------------------------------------------------------------------
static UINT8 sectorlight;
static void HWR_AddSprites(sector_t *sec)
{
	mobj_t *thing;
	fixed_t limit_dist;

	// BSP is traversed by subsector.
	// A sector might have been split into several
	//  subsectors during BSP building.
	// Thus we check whether its already added.
	if (sec->validcount == validcount)
		return;

	// Well, now it will be done.
	sec->validcount = validcount;

	// sprite lighting
	sectorlight = sec->lightlevel & 0xff;

	// Handle all things in sector.
	// If a limit exists, handle things a tiny bit different.
	limit_dist = (fixed_t)(cv_drawdist.value) * mapobjectscale;
	for (thing = sec->thinglist; thing; thing = thing->snext)
	{
		HWR_PrefetchThing(thing->snext); // [ZE]: A hint only; the loop still reads thing->snext afterwards.

		// [ZE]: Omit objects flagged to stay out of the skybox when traversing its view.
		// do not render in skybox
		if ((thing->renderflags & RF_HIDEINSKYBOX) && gl_skyboxview)
		{
			continue;
		}

		if (R_ThingWithinDist(thing, limit_dist))
		{
			// [ZE]: A spring inside solid is not drawn (see above). Its hitbox still is, for the hitbox view.
			if (R_ThingVisible(thing) && !HWR_SpringHidden(thing))
			{
				HWR_ProjectSprite(thing);
			}

			HWR_ProjectBoundingBox(thing);
		}
	}
}

#ifdef HWPRECIP
// --------------------------------------------------------------------------
// HWR_AddPrecipitationSprites
// This renders through the blockmap instead of BSP to avoid
// iterating a huge amount of precipitation sprites in sectors
// that are beyond drawdist.
// --------------------------------------------------------------------------
static void HWR_AddPrecipitationSprites(void)
{
	const fixed_t drawdist = cv_drawdist_precip.value * mapobjectscale;

	INT32 xl, xh, yl, yh, bx, by;
	precipmobj_t *th;

	// no, no infinite draw distance for precipitation. this option at zero is supposed to turn it off
	if (drawdist == 0)
	{
		return;
	}

	// [ZE]: Omit precipitation from the skybox so weather appears only in the main scene.
	// do not render in skybox
	if (gl_skyboxview)
	{
		return;
	}

	R_GetRenderBlockMapDimensions(drawdist, &xl, &xh, &yl, &yh);

	for (bx = xl; bx <= xh; bx++)
	{
		for (by = yl; by <= yh; by++)
		{
			for (th = precipblocklinks[(by * bmapwidth) + bx]; th; th = th->bnext)
			{
				if (R_PrecipThingVisible(th))
				{
					HWR_ProjectPrecipitationSprite(th);
				}
			}
		}
	}
}
#endif

// --------------------------------------------------------------------------
// HWR_ProjectSprite
//  Generates a vissprite for a thing if it might be visible.
// --------------------------------------------------------------------------
// BP why not use xtoviexangle/viewangletox like in bsp ?....
// [ZE]: Use Software's radius, view-height flattening and slope components. The width stays the sprite's own:
// Software works out a radius-based width too, but then stretches the patch over the columns the sprite had.
static boolean HWR_ShadowDrawScale(mobj_t *thing, const interpmobjstate_t *interp,
	float depth, INT32 height, float *yscale, float *skew)
{
	fixed_t x, y, groundz;
	if (!(thing->renderflags & RF_SHADOWDRAW) || R_ThingIsPaperSprite(thing)
		|| R_ThingIsFloorSprite(thing) || depth <= 0 || height <= 0)
		return false;

	groundz = R_GetShadowZ(thing, NULL);
	x = FixedMul(thing->radius * 2, interp->spritexscale);
	y = FixedMul(thing->radius * 2, interp->spriteyscale);
	y = FixedMul(y, FixedDiv(abs(groundz - viewz), FLOAT_TO_FIXED(depth)));
	y = min(y, x) / height;
	*skew = 0;
	if (thing->standingslope)
	{
		interpmobjstate_t slopeinterp = {0};
		angle_t relative;
		// [ZE]: Hardware drawing never consumes the interpolated subsector.
		R_InterpolateMobjStateNoSubsector(thing, R_UsingFrameInterpolation() && !paused
			? rendertimefrac : FRACUNIT, &slopeinterp);
		relative = (R_PointToAngle(slopeinterp.x, slopeinterp.y)
			- thing->standingslope->xydirection) >> ANGLETOFINESHIFT;
		fixed_t xslope = FixedMul(FINESINE(relative), thing->standingslope->zdelta);
		fixed_t zslope = FixedMul(FINECOSINE(relative), thing->standingslope->zdelta);
		fixed_t adjustment = FixedMul(thing->radius * 2 / height, zslope);
		y += viewz < groundz ? adjustment : -adjustment;
		y = abs(y);
		*skew = FIXED_TO_FLOAT(xslope);
	}
	*yscale = FIXED_TO_FLOAT(y);
	return true;
}

// [ZE]: Software centres a sloped shadow on the object's gravity-side origin.
static void HWR_ShadowDrawPosition(mobj_t *thing, const interpmobjstate_t *interp,
	INT32 height, float yscale, float scale, float *bottom, float *top)
{
	if (!thing->standingslope)
		return;
	*top = FIXED_TO_FLOAT(interp->z + ((thing->eflags & MFE_VERTICALFLIP) ? thing->height : 0))
		+ height * yscale / 2;
	// Software applies thingscale to the drawn height after setting texturemid.
	*bottom = *top - height * yscale * scale;
}

static void HWR_ProjectSprite(mobj_t *thing)
{
// [ZE]: Keep shader roll geometry with the sprite projection on builds that support it.
#ifdef HAVE_VIBERANT
	const rollgeometry_t *rollgeometry = NULL;
#endif
	gl_vissprite_t *vis;
	float tr_x, tr_y;
	float tz;
	float tracertz = 0.0f;
	float x1, x2;
	float rightsin, rightcos;
	float this_scale, this_xscale, this_yscale;
	float spritexscale, spriteyscale;
	// [ZE]: Track the extra scale, height, and skew needed to project a flattened shadow.
	float shadowheight = 1.0f, shadowscale = 1.0f, shadowskew = 0;
	boolean shadowdraw;
	float gz, gzt;
	spritedef_t *sprdef;
	spriteframe_t *sprframe;
#ifdef ROTSPRITE
	spriteinfo_t *sprinfo;
#endif
	md2_t *md2;
	size_t lumpoff;
	unsigned rot;
	UINT16 flip;
	boolean vflip = (!(thing->eflags & MFE_VERTICALFLIP) != !R_ThingVerticallyFlipped(thing));
	boolean mirrored = thing->mirrored;
	boolean hflip = (!R_ThingHorizontallyFlipped(thing) != !mirrored);
	INT32 dispoffset;

	angle_t ang;
	INT32 heightsec, phs;
	const boolean splat = R_ThingIsFloorSprite(thing);
	const boolean papersprite = (R_ThingIsPaperSprite(thing) && !splat);
	float z1, z2;

	fixed_t spr_width, spr_height;
	fixed_t spr_offset, spr_topoffset;
#ifdef ROTSPRITE
	patch_t *rotsprite = NULL;
	INT32 rollangle = 0;
	angle_t spriterotangle = 0;
	vector2_t visoffs;
#endif

	// uncapped/interpolation
	interpmobjstate_t interp = {0};

	if (!thing)
		return;

	if (R_UsingFrameInterpolation() && !paused)
	{
		// [ZE]: Hardware drawing never consumes the interpolated subsector.
		R_InterpolateMobjStateNoSubsector(thing, rendertimefrac, &interp);
	}
	else
	{
		// [ZE]: Hardware drawing never consumes the interpolated subsector.
		R_InterpolateMobjStateNoSubsector(thing, FRACUNIT, &interp);
	}

// [ZE]: Cull sprites behind the portal exit from their interpolated origins before applying visual offsets.
#ifdef HAVE_VIBERANT
	// Software tests the interpolated origin before hitlag/sprite offsets.
	if (HWR_VibeRant() && hwr_portalexit && P_PointOnLineSide(interp.x,interp.y,hwr_portalexit) != 0)
		return;
#endif
	dispoffset = thing->dispoffset;

	// hitlag vibrating
	if (thing->hitlag > 0 && (thing->eflags & MFE_DAMAGEHITLAG))
	{
		fixed_t jitters = HITLAGJITTERS;
		if (R_UsingFrameInterpolation() && !paused)
			jitters += (rendertimefrac / HITLAGDIV);
			
		fixed_t mul = thing->hitlag * jitters;

		if (leveltime & 1)
		{
			mul = -mul;
		}

		interp.x += FixedMul(thing->momx, mul);
		interp.y += FixedMul(thing->momy, mul);
		interp.z += FixedMul(thing->momz, mul);
	}

	// sprite offset
	interp.x += thing->sprxoff;
	interp.y += thing->spryoff;
	interp.z += thing->sprzoff;

	if (interp.spritexscale < 1 || interp.spriteyscale < 1)
		return;

	this_scale = FIXED_TO_FLOAT(interp.scale);
	spritexscale = FIXED_TO_FLOAT(interp.spritexscale);
	spriteyscale = FIXED_TO_FLOAT(interp.spriteyscale);

	// transform the origin point
	tr_x = FIXED_TO_FLOAT(interp.x) - gl_viewx;
	tr_y = FIXED_TO_FLOAT(interp.y) - gl_viewy;

	// rotation around vertical axis
	tz = (tr_x * gl_viewcos) + (tr_y * gl_viewsin);

	// thing is behind view plane?
	if (tz < ZCLIP_PLANE && !(papersprite || splat))
	{
		if (cv_glmodels.value) //Yellow: Only MD2's dont disappear
		{
			if (thing->skin && thing->sprite == SPR_PLAY)
				md2 = &md2_playermodels[((skin_t *)thing->skin)->skinnum];
			else
				md2 = &md2_models[thing->sprite];

			if (md2->notfound || md2->scale < 0.0f)
				return;
		}
		else
			return;
	}

	// The above can stay as it works for cutting sprites that are too close
	tr_x = FIXED_TO_FLOAT(interp.x);
	tr_y = FIXED_TO_FLOAT(interp.y);

	// decide which patch to use for sprite relative to player
	if ((unsigned)thing->sprite >= numsprites)
	{
		CONS_Debug(DBG_RENDER, "HWR_ProjectSprite: invalid sprite number %i\n", thing->sprite);
		return;
	}

	rot = thing->frame&FF_FRAMEMASK;

	//Fab : 02-08-98: 'skin' override spritedef currently used for skin
	if (thing->skin && thing->sprite == SPR_PLAY)
	{
		sprdef = &((skin_t *)thing->skin)->sprites[thing->sprite2];
#ifdef ROTSPRITE
		sprinfo = &((skin_t *)thing->skin)->sprinfo[thing->sprite2];
#endif
	}
	else
	{
		sprdef = &sprites[thing->sprite];
#ifdef ROTSPRITE
		sprinfo = &spriteinfo[thing->sprite];
#endif
	}

	if (rot >= sprdef->numframes)
	{
		CONS_Alert(CONS_ERROR, M_GetText("HWR_ProjectSprite: invalid sprite frame %s/%s for %s\n"),
			sizeu1(rot), sizeu2(sprdef->numframes), sprnames[thing->sprite]);
		thing->sprite = states[S_UNKNOWN].sprite;
		thing->frame = states[S_UNKNOWN].frame;
		sprdef = &sprites[thing->sprite];
#ifdef ROTSPRITE
		sprinfo = &spriteinfo[thing->sprite];
#endif
		rot = thing->frame&FF_FRAMEMASK;
		thing->state->sprite = thing->sprite;
		thing->state->frame = thing->frame;
	}

	sprframe = &sprdef->spriteframes[rot];

#ifdef PARANOIA
	if (!sprframe)
		I_Error("sprframes NULL for sprite %d\n", thing->sprite);
#endif

	if (splat)
	{
		ang = R_PointToAngle2(0, viewz, 0, interp.z);
	}
	else
	{
		ang = R_PointToAngle (interp.x, interp.y) - interp.angle;
		if (mirrored)
			ang = InvAngle(ang);
	}

	if (sprframe->rotate == SRF_SINGLE)
	{
		// use single rotation for all views
		rot = 0;                        //Fab: for vis->patch below
		lumpoff = sprframe->lumpid[0];     //Fab: see note above
		flip = sprframe->flip; // Will only be 0x00 or 0xFF

		if (papersprite && ang < ANGLE_180)
			flip ^= 0xFFFF;
	}
	else
	{
		// choose a different rotation based on player view
		if ((sprframe->rotate & SRF_RIGHT) && (ang < ANGLE_180)) // See from right
			rot = 6; // F7 slot
		else if ((sprframe->rotate & SRF_LEFT) && (ang >= ANGLE_180)) // See from left
			rot = 2; // F3 slot
		else if (sprframe->rotate & SRF_3DGE) // 16-angle mode
		{
			rot = (ang+ANGLE_180+ANGLE_11hh)>>28;
			rot = ((rot & 1)<<3)|(rot>>1);
		}
		else // Normal behaviour
			rot = (ang+ANGLE_202h)>>29;

		//Fab: lumpid is the index for spritewidth,spriteoffset... tables
		lumpoff = sprframe->lumpid[rot];
		flip = sprframe->flip & (1<<rot);

		if (papersprite && ang < ANGLE_180)
			flip ^= (1<<rot);
	}

	if (thing->skin && ((skin_t *)thing->skin)->highresscale != FRACUNIT)
		this_scale *= FIXED_TO_FLOAT(((skin_t *)thing->skin)->highresscale);

	spr_width = spritecachedinfo[lumpoff].width;
	spr_height = spritecachedinfo[lumpoff].height;
	spr_offset = spritecachedinfo[lumpoff].offset;
	spr_topoffset = spritecachedinfo[lumpoff].topoffset;

#ifdef ROTSPRITE
	spriterotangle = R_SpriteRotationAngle(thing, NULL);

	if (spriterotangle != 0
	&& !(splat && !(thing->renderflags & RF_NOSPLATROLLANGLE)))
	{
		rollangle = R_GetRollAngle(papersprite == vflip
				? spriterotangle : InvAngle(spriterotangle));
// [ZE]: Keep eligible rolled sprites on their original texture and use shader geometry to avoid generating rotated patches.
#ifdef HAVE_VIBERANT
		if (HWR_VibeRant() && !papersprite && !splat && !(thing->flags2 & MF2_LINKDRAW) && VibeRant_CanRollSprite())
			rollgeometry = Patch_GetRollGeometry(sprframe, thing->frame & FF_FRAMEMASK,
				rot, flip, sprinfo, rollangle);
		if (rollgeometry)
		{
			spr_width = rollgeometry->width * FRACUNIT;
			spr_height = rollgeometry->height * FRACUNIT;
			spr_offset = rollgeometry->leftoffset * FRACUNIT;
			spr_topoffset = rollgeometry->topoffset * FRACUNIT + FEETADJUST;
			flip = 0;
		}
		else
#endif
		rotsprite = Patch_GetRotatedSprite(sprframe, (thing->frame & FF_FRAMEMASK), rot, flip, false, sprinfo, rollangle);

		if (rotsprite != NULL)
		{
			spr_width = rotsprite->width << FRACBITS;
			spr_height = rotsprite->height << FRACBITS;
			spr_offset = rotsprite->leftoffset << FRACBITS;
			spr_topoffset = rotsprite->topoffset << FRACBITS;
			spr_topoffset += FEETADJUST;

			// flip -> rotate, not rotate -> flip
			flip = 0;
		}
	}

	// initialize and rotate pitch/roll vector
	visoffs.x = 0;
	visoffs.y = 0;

	const fixed_t visoffymul = (vflip ? -FRACUNIT : FRACUNIT);

	if (R_ThingIsUsingBakedOffsets(thing))
	{
		R_RotateSpriteOffsetsByPitchRoll(thing,
										 vflip,
										 hflip,
										 &visoffs);
	}
#endif

	if (thing->renderflags & RF_ABSOLUTEOFFSETS)
	{
		spr_offset = interp.spritexoffset;
#ifdef ROTSPRITE
		spr_topoffset = (interp.spriteyoffset + FixedDiv((visoffs.y * visoffymul),
																mapobjectscale));
#else
		spr_topoffset = interp.spriteyoffset;
#endif
	}
	else
	{
		SINT8 flipoffset = 1;

		if ((thing->renderflags & RF_FLIPOFFSETS) && flip)
			flipoffset = -1;

		spr_offset += interp.spritexoffset * flipoffset;
#ifdef ROTSPRITE
		spr_topoffset += (interp.spriteyoffset + FixedDiv((visoffs.y * visoffymul),
															mapobjectscale))
																* flipoffset;
#else
		spr_topoffset += interp.spriteyoffset * flipoffset;
#endif
	}

	if (papersprite)
	{
		rightsin = FIXED_TO_FLOAT(FINESINE(interp.angle >> ANGLETOFINESHIFT));
		rightcos = FIXED_TO_FLOAT(FINECOSINE(interp.angle >> ANGLETOFINESHIFT));
	}
	else
	{
		rightsin = FIXED_TO_FLOAT(FINESINE((viewangle + ANGLE_90)>>ANGLETOFINESHIFT));
		rightcos = FIXED_TO_FLOAT(FINECOSINE((viewangle + ANGLE_90)>>ANGLETOFINESHIFT));
	}

	flip = !flip != !hflip;

	if (thing->renderflags & RF_SHADOWEFFECTS)
	{
		mobj_t *caster = thing->target;

		if (caster && !P_MobjWasRemoved(caster))
		{
			interpmobjstate_t casterinterp = {0};
			fixed_t groundz;
			fixed_t floordiff;

			if (R_UsingFrameInterpolation() && !paused)
			{
				// [ZE]: Hardware drawing never consumes the interpolated subsector.
				R_InterpolateMobjStateNoSubsector(caster, rendertimefrac, &casterinterp);
			}
			else
			{
				// [ZE]: Hardware drawing never consumes the interpolated subsector.
				R_InterpolateMobjStateNoSubsector(caster, FRACUNIT, &casterinterp);
			}

			groundz = R_GetShadowZ(thing, NULL);
			floordiff = abs(((thing->eflags & MFE_VERTICALFLIP) ? caster->height : 0) + casterinterp.z - groundz);

			shadowheight = FIXED_TO_FLOAT(floordiff);
			shadowscale = FIXED_TO_FLOAT(FixedMul(FRACUNIT - floordiff/640, casterinterp.scale));

			if (splat)
				spritexscale *= shadowscale;
			spriteyscale *= shadowscale;
		}
	}

	// [ZE]: Compute the flattened height and skew while keeping the upright sprite's width.
	shadowdraw = HWR_ShadowDrawScale(thing, &interp, tz, spr_height / FRACUNIT, &spriteyscale, &shadowskew);

	this_xscale = spritexscale * this_scale;
	this_yscale = spriteyscale * this_scale;

	if (splat)
	{
		z1 = z2 = tr_y;
		x1 = x2 = tr_x;
		gz = gzt = interp.z;
	}
	else
	{
#ifdef ROTSPRITE
		if (visoffs.x)
		{
			visoffs.x = (FixedDiv((visoffs.x * FRACUNIT), mapobjectscale));
		}
#endif
		if (flip)
		{
#ifdef ROTSPRITE
			spr_offset -= visoffs.x;
#endif
			x1 = (FIXED_TO_FLOAT((spr_width - spr_offset)) * this_xscale);
			x2 = (FIXED_TO_FLOAT(spr_offset) * this_xscale);
		}
		else
		{
#ifdef ROTSPRITE
			spr_offset += visoffs.x;
#endif
			x1 = (FIXED_TO_FLOAT(spr_offset) * this_xscale);
			x2 = (FIXED_TO_FLOAT(spr_width - spr_offset) * this_xscale);
		}
		// test if too close
	/*
		if (papersprite)
		{
			z1 = tz - x1 * angle_scalez;
			z2 = tz + x2 * angle_scalez;

			if (max(z1, z2) < ZCLIP_PLANE)
				return;
		}
	*/

		z1 = tr_y + x1 * rightsin;
		z2 = tr_y - x2 * rightsin;
		x1 = tr_x + x1 * rightcos;
		x2 = tr_x - x2 * rightcos;

		if (thing->terrain && thing->terrain->floorClip)
			spr_topoffset -=  thing->terrain->floorClip;

		if (vflip)
		{
			gz = FIXED_TO_FLOAT(interp.z + thing->height) - (FIXED_TO_FLOAT(spr_topoffset) * this_yscale);
			gzt = gz + (FIXED_TO_FLOAT(spr_height) * this_yscale);
		}
		else
		{
			gzt = FIXED_TO_FLOAT(interp.z) + (FIXED_TO_FLOAT(spr_topoffset) * this_yscale);
			gz = gzt - (FIXED_TO_FLOAT(spr_height) * this_yscale);
		}
	}

	// [ZE]: Position the flattened quad on the object's gravity side so the shadow sits at the expected height.
	if (shadowdraw)
		HWR_ShadowDrawPosition(thing, &interp, spr_height / FRACUNIT, spriteyscale, this_scale, &gz, &gzt);

	if (thing->subsector->sector->cullheight)
	{
		if (HWR_DoCulling(thing->subsector->sector->cullheight, viewsector->cullheight, gl_viewz, gz, gzt))
			return;
	}

	heightsec = thing->subsector->sector->heightsec;
	if (viewplayer && viewplayer->mo && viewplayer->mo->subsector)
		phs = viewplayer->mo->subsector->sector->heightsec;
	else
		phs = -1;

	if (heightsec != -1 && phs != -1) // only clip things which are in special sectors
	{
		if (gl_viewz < FIXED_TO_FLOAT(sectors[phs].floorheight) ?
		FIXED_TO_FLOAT(interp.z) >= FIXED_TO_FLOAT(sectors[heightsec].floorheight) :
		gzt < FIXED_TO_FLOAT(sectors[heightsec].floorheight))
			return;
		if (gl_viewz > FIXED_TO_FLOAT(sectors[phs].ceilingheight) ?
		gzt < FIXED_TO_FLOAT(sectors[heightsec].ceilingheight) && gl_viewz >= FIXED_TO_FLOAT(sectors[heightsec].ceilingheight) :
		FIXED_TO_FLOAT(interp.z) >= FIXED_TO_FLOAT(sectors[heightsec].ceilingheight))
			return;
	}

	if ((thing->flags2 & MF2_LINKDRAW) && thing->tracer)
	{
		interpmobjstate_t tracer_interp = {0};

		if (! R_ThingVisible(thing->tracer))
			return;

		if (R_UsingFrameInterpolation() && !paused)
		{
			// [ZE]: Hardware drawing never consumes the interpolated subsector.
			R_InterpolateMobjStateNoSubsector(thing->tracer, rendertimefrac, &tracer_interp);
		}
		else
		{
			// [ZE]: Hardware drawing never consumes the interpolated subsector.
			R_InterpolateMobjStateNoSubsector(thing->tracer, FRACUNIT, &tracer_interp);
		}

		// calculate tz for tracer, same way it is calculated for this sprite
		// transform the origin point
		tr_x = FIXED_TO_FLOAT(tracer_interp.x) - gl_viewx;
		tr_y = FIXED_TO_FLOAT(tracer_interp.y) - gl_viewy;

		// rotation around vertical axis
		tracertz = (tr_x * gl_viewcos) + (tr_y * gl_viewsin);

		// Software does not render the linkdraw sprite if the tracer is behind the view plane,
		// so do the same check here.
		// NOTE: This check has the same flaw as the view plane check at the beginning of HWR_ProjectSprite:
		// the view aiming angle is not taken into account, leading to sprites disappearing too early when they
		// can still be seen when looking down/up at steep angles.
		if (tracertz < ZCLIP_PLANE)
			return;

		// if the sprite is behind the tracer, invert dispoffset, putting the sprite behind the tracer
		if (tz > tracertz)
			dispoffset *= -1;
	}

	// store information in a vissprite
	vis = HWR_NewVisSprite();
	vis->x1 = x1;
	vis->x2 = x2;
	vis->z1 = z1;
	vis->z2 = z2;

	vis->tz = tz; // Keep tz for the simple sprite sorting that happens
	vis->tracertz = tracertz;

	vis->renderflags = thing->renderflags;
	vis->rotateflags = sprframe->rotate;

	// [ZE]: Carry the calculated shadow shear to vertex generation.
	vis->shadowskew = shadowskew;
	vis->shadowheight = shadowheight;
	vis->shadowscale = shadowscale;
	vis->dispoffset = dispoffset; // Monster Iestyn: 23/11/15: HARDWARE SUPPORT AT LAST
	vis->flip = flip;

	vis->scale = this_scale;
	vis->spritexscale = spritexscale;
	vis->spriteyscale = spriteyscale;
	vis->spritexoffset = FIXED_TO_FLOAT(spr_offset);
	vis->spriteyoffset = FIXED_TO_FLOAT(spr_topoffset);

	vis->rotated = false;
// [ZE]: Save shader roll geometry for drawing the projected sprite.
#ifdef HAVE_VIBERANT
	vis->rollgeometry = rollgeometry;
#endif

#ifdef ROTSPRITE
	if (rotsprite)
	{
		vis->gpatch = (patch_t *)rotsprite;
		// [ZE]: Rotate the brightmap with the base patch so both hit the same texels.
		vis->gbright = Patch_GetRotatedBrightmap(rotsprite,
			R_CacheSpriteBrightMap(sprinfo, thing->frame & FF_FRAMEMASK));
		vis->rotated = true;
	}
	else
#endif
	// [ZE]: Group the ordinary patch and brightmap lookups in the unrotated path.
	{
		vis->gpatch = (patch_t *)W_CachePatchNum(sprframe->lumppat[rot], PU_SPRITE);
		// [ZE]: Cache the matching brightmap and use ordinary lighting if its dimensions differ.
		vis->gbright = R_CacheSpriteBrightMap(sprinfo, thing->frame & FF_FRAMEMASK);
		// Software skips the entire sprite on a size mismatch. Legacy GL
		// keeps the sprite visible, falling back to ordinary lighting.
		if (vis->gbright && (vis->gbright->width != vis->gpatch->width
			|| vis->gbright->height != vis->gpatch->height))
			vis->gbright = NULL;
	}

	vis->mobj = thing;

	INT32 skinnum = TC_DEFAULT;

	if (vis->mobj->skin && vis->mobj->sprite == SPR_PLAY) // This thing is a player!
	{
		skinnum = ((skin_t*)vis->mobj->skin)->skinnum;
	}

	// Hide not-yet-unlocked characters in replays from other people
	if (skinnum >= 0 && !R_CanShowSkinInDemo(skinnum))
	{
		vis->colormap = R_GetTranslationColormap(TC_BLINK, thing->color, GTC_CACHE);
	}
	//Hurdler: 25/04/2000: now support colormap in hardware mode
	else if (R_ThingIsFlashing(vis->mobj))
	{
		vis->colormap = R_GetTranslationColormap(TC_HITLAG, 0, GTC_CACHE);
	}
	else if (thing->color)
	{
		vis->colormap = R_GetTranslationColormap(thing->colorized ? TC_RAINBOW : skinnum, thing->color, GTC_CACHE);
	}
	else
	{
		vis->colormap = colormaps;

		if (encoremap && !(thing->flags & MF_DONTENCOREMAP))
			vis->colormap += COLORMAP_REMAPOFFSET;
	}

	// set top/bottom coords
	vis->gzt = gzt;
	vis->gz = gz;

	//CONS_Debug(DBG_RENDER, "------------------\nH: sprite  : %d\nH: frame   : %x\nH: type    : %d\nH: sname   : %s\n\n",
	//            thing->sprite, thing->frame, thing->type, sprnames[thing->sprite]);

	vis->vflip = vflip;

	vis->precip = false;
	vis->bbox = false;

	vis->angle = interp.angle;
}

#ifdef HWPRECIP
// Precipitation projector for hardware mode
static void HWR_ProjectPrecipitationSprite(precipmobj_t *thing)
{
	gl_vissprite_t *vis;
	float tr_x, tr_y;
	float tz;
	float x1, x2;
	float z1, z2;
	float rightsin, rightcos;
	float this_scale;
	spritedef_t *sprdef;
	spriteframe_t *sprframe;
	size_t lumpoff;
	unsigned rot = 0;
	UINT8 flip;

	if (!thing)
		return;

	// uncapped/interpolation
	interpmobjstate_t interp = {0};

	// okay... this is a hack, but weather isn't networked, so it should be ok
// [ZE]: Advance precipitation thinking only in the main view so portal views do not run it again.
#ifdef HAVE_VIBERANT
	if ((!HWR_VibeRant() || hwr_portallevel == 0) && !P_PrecipThinker(thing))
#else
	if (!P_PrecipThinker(thing))
// [ZE]: Close the driver guard while preserving precipitation thinking in other builds.
#endif
	{
		return;
	}

	// do interpolation
	if (R_UsingFrameInterpolation() && !paused)
	{
		// [ZE]: Hardware drawing never consumes the interpolated subsector.
		R_InterpolatePrecipMobjStateNoSubsector(thing, rendertimefrac, &interp);
	}
	else
	{
		// [ZE]: Hardware drawing never consumes the interpolated subsector.
		R_InterpolatePrecipMobjStateNoSubsector(thing, FRACUNIT, &interp);
	}

	this_scale = FIXED_TO_FLOAT(interp.scale);

	// transform the origin point
	tr_x = FIXED_TO_FLOAT(interp.x) - gl_viewx;
	tr_y = FIXED_TO_FLOAT(interp.y) - gl_viewy;

	// rotation around vertical axis
	tz = (tr_x * gl_viewcos) + (tr_y * gl_viewsin);

	// thing is behind view plane?
	if (tz < ZCLIP_PLANE)
		return;

	tr_x = FIXED_TO_FLOAT(interp.x);
	tr_y = FIXED_TO_FLOAT(interp.y);

	// decide which patch to use for sprite relative to player
	if ((unsigned)thing->sprite >= numsprites)
	{
		CONS_Debug(DBG_RENDER, "HWR_ProjectPrecipitationSprite: invalid sprite number %i\n",
		        thing->sprite);
		return;
	}

	sprdef = &sprites[thing->sprite];

	if ((size_t)(thing->frame&FF_FRAMEMASK) >= sprdef->numframes)
	{
		CONS_Debug(DBG_RENDER, "HWR_ProjectPrecipitationSprite: invalid sprite frame %i : %i for %s\n",
		        thing->sprite, thing->frame, sprnames[thing->sprite]);
		return;
	}

	sprframe = &sprdef->spriteframes[ thing->frame & FF_FRAMEMASK];

	// use single rotation for all views
	lumpoff = sprframe->lumpid[0];
	flip = sprframe->flip; // Will only be 0x00 or 0xFF

	rightsin = FIXED_TO_FLOAT(FINESINE((viewangle + ANGLE_90)>>ANGLETOFINESHIFT));
	rightcos = FIXED_TO_FLOAT(FINECOSINE((viewangle + ANGLE_90)>>ANGLETOFINESHIFT));
	if (flip)
	{
		x1 = FIXED_TO_FLOAT(spritecachedinfo[lumpoff].width - spritecachedinfo[lumpoff].offset);
		x2 = FIXED_TO_FLOAT(spritecachedinfo[lumpoff].offset);
	}
	else
	{
		x1 = FIXED_TO_FLOAT(spritecachedinfo[lumpoff].offset);
		x2 = FIXED_TO_FLOAT(spritecachedinfo[lumpoff].width - spritecachedinfo[lumpoff].offset);
	}

	x1 *= this_scale;
	x2 *= this_scale;

	z1 = tr_y + x1 * rightsin;
	z2 = tr_y - x2 * rightsin;
	x1 = tr_x + x1 * rightcos;
	x2 = tr_x - x2 * rightcos;

	//
	// store information in a vissprite
	//
	vis = HWR_NewVisSprite();
// [ZE]: Initialize precipitation without shader roll geometry.
#ifdef HAVE_VIBERANT
	vis->rollgeometry = NULL;
#endif
	vis->x1 = x1;
	vis->x2 = x2;
	vis->z1 = z1;
	vis->z2 = z2;
	vis->tz = tz;
	vis->dispoffset = 0; // Monster Iestyn: 23/11/15: HARDWARE SUPPORT AT LAST
	vis->gpatch = (patch_t *)W_CachePatchNum(sprframe->lumppat[rot], PU_SPRITE);
	// [ZE]: Load a matching precipitation brightmap and keep the sprite visible if it is unusable.
	vis->gbright = R_CacheSpriteBrightMap(&spriteinfo[thing->sprite], thing->frame & FF_FRAMEMASK);
	// As above, keep mismatched sprites visible without their brightmap.
	if (vis->gbright && (vis->gbright->width != vis->gpatch->width
		|| vis->gbright->height != vis->gpatch->height))
		vis->gbright = NULL;
	vis->flip = flip;
	vis->mobj = (mobj_t *)thing;

	vis->colormap = NULL;

	if (encoremap && !(thing->flags & MF_DONTENCOREMAP))
		vis->colormap += COLORMAP_REMAPOFFSET;

	// set top/bottom coords
	vis->gzt = FIXED_TO_FLOAT(interp.z) + (FIXED_TO_FLOAT(spritecachedinfo[lumpoff].topoffset) * this_scale);
	vis->gz = vis->gzt - (FIXED_TO_FLOAT(spritecachedinfo[lumpoff].height) * this_scale);

	vis->precip = true;
	vis->bbox = false;
}
#endif

static void HWR_ProjectBoundingBox(mobj_t *thing)
{
	gl_vissprite_t *vis;
	float tr_x, tr_y;
	float tz;
	float rad;

	// uncapped/interpolation
	interpmobjstate_t interp = {0};

	if (!thing)
		return;

	if (!R_ThingBoundingBoxVisible(thing))
		return;

	if (R_UsingFrameInterpolation() && !paused)
	{
		// [ZE]: Hardware drawing never consumes the interpolated subsector.
		R_InterpolateMobjStateNoSubsector(thing, rendertimefrac, &interp);
	}
	else
	{
		// [ZE]: Hardware drawing never consumes the interpolated subsector.
		R_InterpolateMobjStateNoSubsector(thing, FRACUNIT, &interp);
	}

	// transform the origin point
	tr_x = FIXED_TO_FLOAT(interp.x) - gl_viewx;
	tr_y = FIXED_TO_FLOAT(interp.y) - gl_viewy;

	// rotation around vertical axis
	tz = (tr_x * gl_viewcos) + (tr_y * gl_viewsin);

	// thing is behind view plane?
	if (tz < ZCLIP_PLANE)
		return;

	tr_x += gl_viewx;
	tr_y += gl_viewy;

	rad = FIXED_TO_FLOAT(thing->radius);

	vis = HWR_NewVisSprite();
	vis->x1 = tr_x - rad;
	vis->x2 = tr_x + rad;
	vis->z1 = tr_y - rad;
	vis->z2 = tr_y + rad;
	vis->gz = FIXED_TO_FLOAT(interp.z);
	vis->gzt = vis->gz + FIXED_TO_FLOAT(thing->height);
	vis->mobj = thing;

	vis->precip = false;
	vis->bbox = true;
}

// ==========================================================================
// Sky dome rendering, ported from PrBoom+
// ==========================================================================

static gl_sky_t gl_sky;
// [ZE]: Inputs baked into the current dome's texture coordinates.
static fixed_t gl_sky_offset = 0, gl_sky_mid = 0;
static boolean gl_sky_offsets_valid = false;

// [ZE]: A texture-only animation frame can reuse every vertex and the uploaded geometry.
static boolean HWR_CanReuseSkyDome(const gl_sky_t *sky, const texture_t *texture,
	boolean offsets_valid, fixed_t built_offset, fixed_t built_mid, fixed_t cur_offset, fixed_t cur_mid)
{
	return sky->data != NULL && sky->loops != NULL && !sky->rebuild
		&& sky->rows == 4 && sky->columns == 64
		&& sky->width == texture->width && sky->height == texture->height
		&& offsets_valid && built_offset == cur_offset && built_mid == cur_mid;
}

// [ZE]: Convert sky patch header offsets to normalized texture coordinates so hardware follows the original alignment.
// Software's R_SetupSkyDraw includes a single patch's header offsets.
static void HWR_ApplySkyTextureOffsets(float *s, float *t, INT32 width, INT32 height)
{
	*s += FIXED_TO_FLOAT(skytextureoffset) / width;
	*t += (FIXED_TO_FLOAT(skytexturemid) - height * 0.5f) / height;
}

static void HWR_SkyDomeVertex(gl_sky_t *sky, gl_skyvertex_t *vbo, int r, int c, signed char yflip, float delta, boolean foglayer)
{
	const float radians = (float)(M_PIl / 180.0f);
	const float scale = 10000.0f;
	const float maxSideAngle = 60.0f;

	float topAngle = (c / (float)sky->columns * 360.0f);
	float sideAngle = (maxSideAngle * (sky->rows - r) / sky->rows);
	float height = (float)(sin(sideAngle * radians));
	float realRadius = (float)(scale * cos(sideAngle * radians));
	float x = (float)(realRadius * cos(topAngle * radians));
	float y = (!yflip) ? scale * height : -scale * height;
	float z = (float)(realRadius * sin(topAngle * radians));
	float timesRepeat = (4 * (256.0f / sky->width));
	if (fpclassify(timesRepeat) == FP_ZERO)
		timesRepeat = 1.0f;

	if (!foglayer)
	{
		vbo->r = 255;
		vbo->g = 255;
		vbo->b = 255;
		vbo->a = (r == 0 ? 0 : 255);

		// And the texture coordinates.
		vbo->u = (-timesRepeat * c / (float)sky->columns);
		if (!yflip)	// Flipped Y is for the lower hemisphere.
			vbo->v = (r / (float)sky->rows) + 0.5f;
		else
			vbo->v = 1.0f + ((sky->rows - r) / (float)sky->rows) + 0.5f;
		// [ZE]: Offset the dome texture and initialize cap coordinates so the whole sky samples predictably.
		HWR_ApplySkyTextureOffsets(&vbo->u, &vbo->v, sky->width, sky->height);
	}
	else
	{
		// The caps: the two fans that close the dome above and below, which HWR_BuildSkyDome colors itself. They are
		// drawn with the sky texture like the rest of the dome, and their texture coordinates were never written.
		// The vertex array comes from malloc, so a cap showed the texture at whatever the memory held: a color that
		// could change from one run of the game to the next, and nothing defined where that was infinite or not a
		// number. The middle of the texture's first texel is what memory fresh from the system (zero) gave.
		vbo->u = 0.5f / sky->width;
		vbo->v = 0.5f / sky->height;
	}

	if (r != 4)
		y += 300.0f;

	// And finally the vertex.
	vbo->x = x;
	vbo->y = y + delta;
	vbo->z = z;
}

// Clears the sky dome.
void HWR_ClearSkyDome(void)
{
	gl_sky_t *sky = &gl_sky;
	// [ZE]: Clearing invalidates the texture-coordinate inputs with the geometry.
	gl_sky_offsets_valid = false;

	if (sky->loops)
		free(sky->loops);
	if (sky->data)
		free(sky->data);

	sky->loops = NULL;
	sky->data = NULL;

	sky->vbo = 0;
	sky->rows = sky->columns = 0;
	sky->loopcount = 0;

	sky->detail = 0;
	sky->texture = -1;
	sky->width = sky->height = 0;

	sky->rebuild = true;
}

void HWR_BuildSkyDome(void)
{
	int c, r;
	signed char yflip;
	int row_count = 4;
	int col_count = 4;
	float delta;

	gl_sky_t *sky = &gl_sky;
	gl_skyvertex_t *vertex_p;
	texture_t *texture = textures[texturetranslation[skytexture]];

	sky->detail = 16;
	col_count *= sky->detail;

	if ((sky->columns != col_count) || (sky->rows != row_count))
		HWR_ClearSkyDome();

	sky->columns = col_count;
	sky->rows = row_count;
	sky->vertex_count = 2 * sky->rows * (sky->columns * 2 + 2) + sky->columns * 2;

	if (!sky->loops)
		sky->loops = malloc((sky->rows * 2 + 2) * sizeof(sky->loops[0]));

	// create vertex array
	if (!sky->data)
		sky->data = malloc(sky->vertex_count * sizeof(sky->data[0]));

	sky->texture = texturetranslation[skytexture];
	sky->width = texture->width;
	sky->height = texture->height;

	vertex_p = &sky->data[0];
	sky->loopcount = 0;

	for (yflip = 0; yflip < 2; yflip++)
	{
		sky->loops[sky->loopcount].mode = HWD_SKYLOOP_FAN;
		sky->loops[sky->loopcount].vertexindex = vertex_p - &sky->data[0];
		sky->loops[sky->loopcount].vertexcount = col_count;
		sky->loops[sky->loopcount].use_texture = false;
		sky->loopcount++;

		delta = 0.0f;

		for (c = 0; c < col_count; c++)
		{
			HWR_SkyDomeVertex(sky, vertex_p, 1, c, yflip, 0.0f, true);
			vertex_p->r = 255;
			vertex_p->g = 255;
			vertex_p->b = 255;
			vertex_p->a = 255;
			vertex_p++;
		}

		delta = (yflip ? 5.0f : -5.0f) / 128.0f;

		for (r = 0; r < row_count; r++)
		{
			sky->loops[sky->loopcount].mode = HWD_SKYLOOP_STRIP;
			sky->loops[sky->loopcount].vertexindex = vertex_p - &sky->data[0];
			sky->loops[sky->loopcount].vertexcount = 2 * col_count + 2;
			sky->loops[sky->loopcount].use_texture = true;
			sky->loopcount++;

			for (c = 0; c <= col_count; c++)
			{
				HWR_SkyDomeVertex(sky, vertex_p++, r + (yflip ? 1 : 0), (c ? c : 0), yflip, delta, false);
				HWR_SkyDomeVertex(sky, vertex_p++, r + (yflip ? 0 : 1), (c ? c : 0), yflip, delta, false);
			}
		}
	}

	// [ZE]: Record offsets only after all vertices have been built.
	gl_sky_offset = skytextureoffset;
	gl_sky_mid = skytexturemid;
	gl_sky_offsets_valid = true;
}

static void HWR_DrawSkyBackground(player_t *player)
{
	HWD.pfnSetBlend(PF_Translucent|PF_NoDepthTest|PF_Modulated);

	if (cv_glskydome.value)
	{
		FTransform dometransform;
		const float fpov = FIXED_TO_FLOAT(R_FOV(viewssnum)+player->fovadd);
		postimg_t *type = &postimgtype[R_GetViewNumber()];

		memset(&dometransform, 0x00, sizeof(FTransform));

		//04/01/2000: Hurdler: added for T&L
		//                     It should replace all other gl_viewxxx when finished
		HWR_SetTransformAiming(&dometransform, player, false);
		dometransform.angley = (float)((viewangle-ANGLE_270)>>ANGLETOFINESHIFT)*(360.0f/(float)FINEANGLES);

		if (*type == postimg_flip)
			dometransform.flip = true;
		else
			dometransform.flip = false;

		if (postimgmirror[R_GetViewNumber()]) // [ZE]: Mirror independently of distortion/flip.
			dometransform.mirror = true;
		else
			dometransform.mirror = false;

		dometransform.scalex = 1;
		dometransform.scaley = (float)vid.width/vid.height;
		dometransform.scalez = 1;
		dometransform.fovxangle = fpov; // Tails
		dometransform.fovyangle = fpov; // Tails
		HWR_RollTransform(&dometransform, viewroll);
		dometransform.splitscreen = r_splitscreen;

		HWR_GetTexture(texturetranslation[skytexture], skytexture);

		if (gl_sky.texture != texturetranslation[skytexture])
		{
			// [ZE]: The new texture is already bound; identical geometry needs no allocation or driver upload.
			if (HWR_CanReuseSkyDome(&gl_sky, textures[texturetranslation[skytexture]],
				gl_sky_offsets_valid, gl_sky_offset, gl_sky_mid, skytextureoffset, skytexturemid))
				gl_sky.texture = texturetranslation[skytexture];
			else
			{
				HWR_ClearSkyDome();
				HWR_BuildSkyDome();
			}
		}

		HWD.pfnSetShader(SHADER_SKY); // sky shader
		HWD.pfnSetTransform(&dometransform);
		HWD.pfnRenderSkyDome(&gl_sky);
	}
	else
	{
		FOutVector v[4];
		angle_t angle;
		float dimensionmultiply;
		float aspectratio;
		float angleturn;

		HWR_GetTexture(texturetranslation[skytexture], skytexture);
		aspectratio = (float)vid.width/(float)vid.height;

		//Hurdler: the sky is the only texture who need 4.0f instead of 1.0
		//         because it's called just after clearing the screen
		//         and thus, the near clipping plane is set to 3.99
		// Sryder: Just use the near clipping plane value then

		//  3--2
		//  | /|
		//  |/ |
		//  0--1
		v[0].x = v[3].x = -ZCLIP_PLANE-1;
		v[1].x = v[2].x =  ZCLIP_PLANE+1;
		v[0].y = v[1].y = -ZCLIP_PLANE-1;
		v[2].y = v[3].y =  ZCLIP_PLANE+1;

		v[0].z = v[1].z = v[2].z = v[3].z = ZCLIP_PLANE+1;

		// X

		// NOTE: This doesn't work right with texture widths greater than 1024
		// software doesn't draw any further than 1024 for skies anyway, but this doesn't overlap properly
		// The only time this will probably be an issue is when a sky wider than 1024 is used as a sky AND a regular wall texture

		angle = (dup_viewangle + gl_xtoviewangle[0]);

		dimensionmultiply = ((float)textures[texturetranslation[skytexture]]->width/256.0f);

		v[0].s = v[3].s = (-1.0f * angle) / ((ANGLE_90-1)*dimensionmultiply); // left
		v[2].s = v[1].s = v[0].s + (1.0f/dimensionmultiply); // right (or left + 1.0f)
		// use +angle and -1.0f above instead if you wanted old backwards behavior

		// Y
		angle = aimingangle;
		dimensionmultiply = ((float)textures[texturetranslation[skytexture]]->height/(128.0f*aspectratio));

		if (r_splitscreen == 1)
		{
			dimensionmultiply *= 2;
			angle *= 2;
		}

		// Middle of the sky should always be at angle 0
		// need to keep correct aspect ratio with X
		if (atransform.flip)
		{
			// During vertical flip the sky should be flipped and it's y movement should also be flipped obviously
			v[3].t = v[2].t = -(0.5f-(0.5f/dimensionmultiply)); // top
			v[0].t = v[1].t = v[3].t - (1.0f/dimensionmultiply); // bottom (or top - 1.0f)
		}
		else
		{
			v[0].t = v[1].t = -(0.5f-(0.5f/dimensionmultiply)); // bottom
			v[3].t = v[2].t = v[0].t - (1.0f/dimensionmultiply); // top (or bottom - 1.0f)
		}

		angleturn = (((float)ANGLE_45-1.0f)*aspectratio)*dimensionmultiply;

		if (angle > ANGLE_180) // Do this because we don't want the sky to suddenly teleport when crossing over 0 to 360 and vice versa
		{
			angle = InvAngle(angle);
			v[3].t = v[2].t += ((float) angle / angleturn);
			v[0].t = v[1].t += ((float) angle / angleturn);
		}
		else
		{
			v[3].t = v[2].t -= ((float) angle / angleturn);
			v[0].t = v[1].t -= ((float) angle / angleturn);
		}

		// [ZE]: Apply the sky patch offsets to the flat fallback as well so both sky paths align.
		// Match the dome and Software for skies with patch header offsets.
		for (INT32 i = 0; i < 4; i++)
			HWR_ApplySkyTextureOffsets(&v[i].s, &v[i].t,
				textures[texturetranslation[skytexture]]->width,
				textures[texturetranslation[skytexture]]->height);
		HWD.pfnUnSetShader();
		HWD.pfnDrawPolygon(NULL, v, 4, 0);
	}

	HWD.pfnSetShader(SHADER_DEFAULT);
}


// -----------------+
// HWR_ClearView : clear the viewwindow, with maximum z value
// -----------------+
static inline void HWR_ClearView(void)
{
	//  3--2
	//  | /|
	//  |/ |
	//  0--1

	/// \bug faB - enable depth mask, disable color mask

	HWD.pfnGClipRect((INT32)gl_viewwindowx,
	                 (INT32)gl_viewwindowy,
	                 (INT32)(gl_viewwindowx + gl_viewwidth),
	                 (INT32)(gl_viewwindowy + gl_viewheight),
	                 ZCLIP_PLANE);
	HWD.pfnClearBuffer(false, true, 0);

	//disable clip window - set to full size
	// rem by Hurdler
	// HWD.pfnGClipRect(0, 0, vid.width, vid.height);
}


// -----------------+
// HWR_SetViewSize  : set projection and scaling values
// -----------------+
void HWR_SetViewSize(void)
{
	// setup view size
	gl_viewwidth = (float)vid.width;
	gl_viewheight = (float)vid.height;

	if (r_splitscreen > 0)
	{
		gl_viewheight /= 2;

		if (r_splitscreen > 1)
		{
			gl_viewwidth /= 2;
		}
	}

	gl_basecenterx = gl_viewwidth / 2;
	gl_basecentery = gl_viewheight / 2;

	gl_baseviewwindowx = 0;
	gl_basewindowcenterx = gl_viewwidth / 2;

	gl_baseviewwindowy = 0;
	gl_basewindowcentery = gl_viewheight / 2;

	gl_pspritexscale = gl_viewwidth / BASEVIDWIDTH;
	gl_pspriteyscale = ((vid.height*gl_pspritexscale*BASEVIDWIDTH)/BASEVIDHEIGHT)/vid.width;

	HWD.pfnFlushScreenTextures();
}

// -------------------+
// HWR_ShiftViewPort  : offset viewport according to current split
// -------------------+
static void HWR_ShiftViewPort(void)
{
	gl_centerx = gl_basecenterx;
	gl_viewwindowx = gl_baseviewwindowx;
	gl_windowcenterx = gl_basewindowcenterx;

	gl_centery = gl_basecentery;
	gl_viewwindowy = gl_baseviewwindowy;
	gl_windowcentery = gl_basewindowcentery;

	if (viewssnum > ( r_splitscreen > 1 ))
	{
		gl_viewwindowy += gl_viewheight;
		gl_windowcentery += gl_viewheight;
	}

	if (r_splitscreen > 1 && viewssnum & 1)
	{
		gl_viewwindowx += gl_viewwidth;
		gl_windowcenterx += gl_viewwidth;
	}
}

// Set view aiming, for the sky dome, the skybox,
// and the normal view, all with a single function.
static void HWR_SetTransformAiming(FTransform *trans, player_t *player, boolean skybox)
{
	// 1 = always on
	// 2 = chasecam only
	if (cv_glshearing.value == 1 || (cv_glshearing.value == 2 && R_IsViewpointThirdPerson(player, skybox)))
	{
		fixed_t fixedaiming = AIMINGTODY(aimingangle);
		trans->viewaiming = FIXED_TO_FLOAT(fixedaiming);
		// [ZE]: The drivers move the picture by viewaiming 100ths of the view's height, which is Software's shear
		// only in a view shaped like 320x200. Software moves it by AIMINGTODY 320ths of the view's width
		// (R_SetupFreelook), so at 16:9 the picture sat a tenth of the shear too low, and over half in two-player.
		if (gl_viewwidth > 0 && gl_viewheight > 0)
			trans->viewaiming *= (gl_viewwidth / gl_viewheight) / ((float)BASEVIDWIDTH / BASEVIDHEIGHT);
		trans->shearing = true;
		gl_aimingangle = 0;
	}
	else
	{
		trans->shearing = false;
		gl_aimingangle = aimingangle;
	}

	trans->anglex = (float)(gl_aimingangle>>ANGLETOFINESHIFT)*(360.0f/(float)FINEANGLES);
}

//
// Sets the shader state.
//
static void HWR_SetShaderState(void)
{
	hwdshaderoption_t state = cv_glshaders.value;

	if (!cv_glallowshaders.value)
		state = (cv_glshaders.value == HWD_SHADEROPTION_ON ? HWD_SHADEROPTION_NOCUSTOM : cv_glshaders.value);

	HWD.pfnSetSpecialState(HWD_SET_SHADERS, (INT32)state);
	HWD.pfnSetShader(SHADER_DEFAULT);
}

// [ZE]: Dim the sky separately because sky draws bypass surface lighting.
// Sky textures/skyboxes bypass HWR_Lighting. Attenuate their background before
// drawing the world, keeping the viewport and depth buffer intact. This is a
// neutral approximation, not Software's distance-dependent boundary colormap.
static void HWR_DrawViewFogSky(void)
{
	FOutVector v[4] = {{0}};
	FSurfaceInfo surf = {0};
	const float gain = HWR_ViewFogGain() * max(0, min(255, hwr_viewfog->lightlevel)) / 255.0f;
	const UINT8 color = (UINT8)(255.0f * gain);

	v[0].x = v[3].x = v[0].y = v[1].y = -4.0f;
	v[1].x = v[2].x = v[2].y = v[3].y = 4.0f;
	v[0].z = v[1].z = v[2].z = v[3].z = 4.0f;
	surf.PolyColor.s.red = surf.PolyColor.s.green = surf.PolyColor.s.blue = color;
	surf.PolyColor.s.alpha = 255;
	HWD.pfnSetTransform(NULL);
	HWD.pfnUnSetShader();
	HWD.pfnDrawPolygon(&surf, v, 4, PF_Modulated|PF_Multiplicative|PF_NoTexture|PF_NoDepthTest);
}

#ifdef HAVE_VIBERANT
#ifdef HAVE_VIBERANT
static void HWR_RenderPortalViews(player_t *player);
#endif
static void HWR_FreePortalViews(void);

static void HWR_SetPortalViewLight(void)
{
	const angle_t angle = maplighting.angle - viewangle + ANGLE_90;
	HWD.pfnSetShaderInfo(HWD_SHADERINFO_LIGHT_X,FINECOSINE(angle>>ANGLETOFINESHIFT));
	HWD.pfnSetShaderInfo(HWD_SHADERINFO_LIGHT_Y,0);
	HWD.pfnSetShaderInfo(HWD_SHADERINFO_LIGHT_Z,-FINESINE(angle>>ANGLETOFINESHIFT));
}
#endif

static void HWR_RenderViewPass(player_t *player, boolean drawSkyTexture, boolean timing)
{
	const float fpov = FIXED_TO_FLOAT(R_FOV(viewssnum)+player->fovadd);
	postimg_t *type = &postimgtype[viewssnum];

	// [ZE]: Find the neutral fog around the camera once so the view can share its attenuation.
	hwr_viewfog = HWR_FindViewFog();

	// copy view cam position for local use
	dup_viewx = viewx;
	dup_viewy = viewy;
	dup_viewz = viewz;
	dup_viewangle = viewangle;

	// set window position
	HWR_ShiftViewPort();

	gl_viewx = FIXED_TO_FLOAT(dup_viewx);
	gl_viewy = FIXED_TO_FLOAT(dup_viewy);
	gl_viewz = FIXED_TO_FLOAT(dup_viewz);
	gl_viewsin = FIXED_TO_FLOAT(viewsin);
	gl_viewcos = FIXED_TO_FLOAT(viewcos);

	//04/01/2000: Hurdler: added for T&L
	//                     It should replace all other gl_viewxxx when finished
	memset(&atransform, 0x00, sizeof(FTransform));

	HWR_SetTransformAiming(&atransform, player, false);
	atransform.angley = (float)(viewangle>>ANGLETOFINESHIFT)*(360.0f/(float)FINEANGLES);

	gl_viewludsin = FIXED_TO_FLOAT(FINECOSINE(gl_aimingangle>>ANGLETOFINESHIFT));
	gl_viewludcos = FIXED_TO_FLOAT(-FINESINE(gl_aimingangle>>ANGLETOFINESHIFT));

	if (*type == postimg_flip)
		atransform.flip = true;
	else
		atransform.flip = false;

	if (postimgmirror[viewssnum]) // [ZE]: Mirror independently of distortion/flip.
		atransform.mirror = true;
	else
		atransform.mirror = false;

	atransform.x      = gl_viewx;  // FIXED_TO_FLOAT(viewx)
	atransform.y      = gl_viewy;  // FIXED_TO_FLOAT(viewy)
	atransform.z      = gl_viewz;  // FIXED_TO_FLOAT(viewz)
	atransform.scalex = 1;
	atransform.scaley = (float)vid.width/vid.height;
	atransform.scalez = 1;

	atransform.fovxangle = fpov; // Tails
	atransform.fovyangle = fpov; // Tails
	HWR_RollTransform(&atransform, viewroll);
	atransform.splitscreen = r_splitscreen;

	gl_fovlud = (float)(1.0l/tan((double)(fpov*M_PIl/360l)));

	//------------------------------------------------------------------------
// [ZE]: Clear depth and stencil at the root and use the current viewport inside a portal.
#ifdef HAVE_VIBERANT
	if (!HWR_VibeRant() || hwr_portallevel == 0)
#endif
		HWR_ClearView(); // Whole-screen depth/stencil clear only outside recursion
#ifdef HAVE_VIBERANT
	else
		HWD.pfnGClipRect((INT32)gl_viewwindowx,(INT32)gl_viewwindowy,
			(INT32)(gl_viewwindowx+gl_viewwidth),(INT32)(gl_viewwindowy+gl_viewheight),ZCLIP_PLANE);
	if (HWR_VibeRant())
	{
		VibeRant_SetPortalStencil(hwr_portallevel);
		VibeRant_SetPortalPlane(NULL); // sky/fog live at infinity, not behind an exit plane
	}
#endif

	if (drawSkyTexture)
	// [ZE]: Group the sky draw and its state update so the remaining void can stay black.
	{
		HWR_DrawSkyBackground(player);
// [ZE]: Record that the background sky is available for the view's sky surfaces.
#ifdef HAVE_VIBERANT
		hwr_skydrawn = true;
#endif
	}
	if (hwr_viewfog)
		HWR_DrawViewFogSky();

	//Hurdler: it doesn't work in splitscreen mode
	drawsky = r_splitscreen;
// [ZE]: Set the portal clip plane and view lighting before the driver draws the destination scene.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
	{
		HWD.pfnSetTransform(&atransform);
		VibeRant_SetPortalPlane(hwr_portalexit ? hwr_portalplane : NULL);
		if (hwr_portallevel > 0 && cv_glshaders.value) HWR_SetPortalViewLight();
		HWR_SetShaderState();
		if (!gl_skyboxview && hwr_maphasportals && cv_maxportals.value > hwr_portallevel
			&& VibeRant_PortalsSupported())
			HWR_RenderPortalViews(player);
	}
#endif

	HWR_ClearSprites();

	drawcount = 0;

	{
		angle_t a1 = gld_FrustumAngle(gl_aimingangle);
		gld_clipper_Clear();
		gld_clipper_SafeAddClipRange(viewangle + a1, viewangle - a1);
// [ZE]: Clip the traversal to the portal's angular opening so geometry outside it is skipped.
#ifdef HAVE_VIBERANT
		if (HWR_VibeRant() && hwr_portalexit)
			gld_clipper_SafeAddClipRange(hwr_portalangle1,hwr_portalangle2);
#endif
#ifdef HAVE_SPHEREFRUSTRUM
		gld_FrustrumSetup();
#endif
	}

	//04/01/2000: Hurdler: added for T&L
	//                     Actually it only works on Walls and Planes
	HWD.pfnSetTransform(&atransform);

	// Reset the shader state.
	HWR_SetShaderState();

	if (timing)
	{
		ps_numbspcalls = 0;
		ps_numpolyobjects = 0;
		ps_bsptime = I_GetPreciseTime();
	}

	validcount++;

	if (cv_glbatching.value)
		HWR_StartBatching();

	HWR_RenderBSPNode((INT32)numnodes-1);

#ifdef HWPRECIP
	HWR_AddPrecipitationSprites();
#endif

	if (timing)
	{
		ps_bsptime = I_GetPreciseTime() - ps_bsptime;
	}

	if (cv_glbatching.value)
		HWR_RenderBatches();

#ifdef HAVE_VIBERANT
	// [ZE]: The level's opaque geometry and the sky claims (depth-only sky surfaces) are done. Software draws what
	// nothing covers black, but the sky was drawn over the whole view first, so blacken the pixels with no depth. This
	// comes before the sprites and the sorted translucent draws, which Software draws over the void.
	if (HWR_VibeRant() && hwr_skydrawn)
		VibeRant_FillVoid();
#endif

#ifdef ALAM_LIGHTING
	//14/11/99: Hurdler: moved here because it doesn't work with
	// subsector, see other comments;
	HWR_ResetLights();
#endif

	// Draw MD2 and sprites

	if (timing)
	{
		ps_numsprites = gl_visspritecount;
		ps_hw_spritesorttime = I_GetPreciseTime();
	}

	HWR_SortVisSprites();

	if (timing)
	{
		ps_hw_spritesorttime = I_GetPreciseTime() - ps_hw_spritesorttime;
		ps_hw_spritedrawtime = I_GetPreciseTime();
	}

	HWR_DrawSprites();

	if (timing)
	{
		ps_hw_spritedrawtime = I_GetPreciseTime() - ps_hw_spritedrawtime;
	}

#ifdef NEWCORONAS
	//Hurdler: they must be drawn before translucent planes, what about gl fog?
	HWR_DrawCoronas();
#endif

	if (timing)
	{
		ps_numdrawnodes = 0;
		ps_hw_nodesorttime = 0;
		ps_hw_nodedrawtime = 0;
	}

	// [ZE]: Run the shared transparent pass even when its only entries are sprites.
	if (numplanes || numpolyplanes || numwalls || HWR_TransparentSpriteCount())
	{
		HWR_CreateDrawNodes();
	}

// [ZE]: Free the portal list and clear clip and stencil state before leaving the view.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
	{
		HWR_FreePortalViews();
		VibeRant_SetPortalPlane(NULL);
		VibeRant_SetPortalStencil(0);
	}
#endif
	HWD.pfnSetTransform(NULL);
	HWD.pfnUnSetShader();

	// added by Hurdler for correct splitscreen
	// moved here by hurdler so it works with the new near clipping plane
	HWD.pfnGClipRect(0, 0, vid.width, vid.height, NZCLIP_PLANE);
	hwr_viewfog = NULL; // [ZE]: do not leak into skybox, split-screen or subsequent 2D draws
}

#ifdef HAVE_VIBERANT
// Only renderer globals are saved. validcount remains monotonic: restoring
// an old value would alias sectors/subsectors stamped by a recursive traversal.
// Lists of sprites/batches/drawnodes are empty before children and fully consumed
// in each child, before the parent collects any of its own deferred drawing.
typedef struct
{
	fixed_t x,y,z,sine,cosine,dupx,dupy,dupz;
	angle_t yaw,pitch,roll,dupyaw,glpitch;
	float glx,gly,glz,glsine,glcosine,ludsine,ludcosine,fov;
	FTransform transform;
	sector_t *sector,*fog;
	line_t *exit;
	float plane[4];
	angle_t angle1,angle2;
	INT32 level;
	boolean sky;
	hwr_portal_t *list;
	void *clipper;
} hwr_viewcontext_t;

static void HWR_SavePortalView(hwr_viewcontext_t *c)
{
	c->x=viewx; c->y=viewy; c->z=viewz; c->yaw=viewangle;
	c->pitch=aimingangle; c->roll=viewroll; c->sine=viewsin; c->cosine=viewcos;
	c->dupx=dup_viewx; c->dupy=dup_viewy; c->dupz=dup_viewz; c->dupyaw=dup_viewangle;
	c->glx=gl_viewx; c->gly=gl_viewy; c->glz=gl_viewz;
	c->glsine=gl_viewsin; c->glcosine=gl_viewcos;
	c->ludsine=gl_viewludsin; c->ludcosine=gl_viewludcos; c->glpitch=gl_aimingangle; c->fov=gl_fovlud;
	c->transform=atransform; c->sector=viewsector; c->fog=hwr_viewfog;
	c->exit=hwr_portalexit; memcpy(c->plane,hwr_portalplane,sizeof c->plane);
	c->angle1=hwr_portalangle1; c->angle2=hwr_portalangle2; c->level=hwr_portallevel;
	c->sky=drawsky; c->list=hwr_portallist; c->clipper=gld_clipper_SaveState();
}

static void HWR_RestorePortalView(const hwr_viewcontext_t *c)
{
	viewx=c->x; viewy=c->y; viewz=c->z; viewangle=c->yaw;
	aimingangle=c->pitch; viewroll=c->roll; viewsin=c->sine; viewcos=c->cosine;
	dup_viewx=c->dupx; dup_viewy=c->dupy; dup_viewz=c->dupz; dup_viewangle=c->dupyaw;
	gl_viewx=c->glx; gl_viewy=c->gly; gl_viewz=c->glz;
	gl_viewsin=c->glsine; gl_viewcos=c->glcosine;
	gl_viewludsin=c->ludsine; gl_viewludcos=c->ludcosine; gl_aimingangle=c->glpitch; gl_fovlud=c->fov;
	atransform=c->transform; viewsector=c->sector; hwr_viewfog=c->fog;
	hwr_portalexit=c->exit; memcpy(hwr_portalplane,c->plane,sizeof c->plane);
	hwr_portalangle1=c->angle1; hwr_portalangle2=c->angle2; hwr_portallevel=c->level;
	drawsky=c->sky; hwr_portallist=c->list; gld_clipper_RestoreState(c->clipper);
	HWD.pfnGClipRect((INT32)gl_viewwindowx,(INT32)gl_viewwindowy,
		(INT32)(gl_viewwindowx+gl_viewwidth),(INT32)(gl_viewwindowy+gl_viewheight),ZCLIP_PLANE);
	HWD.pfnSetTransform(&atransform);
	VibeRant_SetPortalPlane(hwr_portalexit ? hwr_portalplane : NULL);
	VibeRant_SetPortalStencil(hwr_portallevel);
	if (cv_glshaders.value) HWR_SetPortalViewLight();
	HWR_SetShaderState();
}

// Portals are drawn children-first through the stencil buffer, an approach
// inspired by SRB2Kart Saturn's Legacy GL portals (Indev450/SRB2Kart-Saturn)
static void HWR_RenderPortalViews(player_t *player)
{
	hwr_portal_t *portal;
#ifdef _UWP
	const precise_t start = I_GetPreciseTime();
	const boolean root = hwr_portallevel == 0;
#endif
	angle_t frustum = gld_FrustumAngle(gl_aimingangle);
	gld_clipper_Clear();
	gld_clipper_SafeAddClipRange(viewangle+frustum,viewangle-frustum);
	if (hwr_portalexit)
		gld_clipper_SafeAddClipRange(hwr_portalangle1,hwr_portalangle2);
	hwr_portalsearch = true;
	HWR_RenderBSPNode((INT32)numnodes-1); // search: lines only; no draws or deferred lists
	hwr_portalsearch = false;
	for (portal=hwr_portallist; portal; portal=portal->next)
	{
		hwr_viewcontext_t parent;
		const line_t *exit = portal->exit;
		const float dx=FIXED_TO_FLOAT(exit->dx), dy=FIXED_TO_FLOAT(exit->dy);
		const float length=sqrtf(dx*dx+dy*dy);
		if (length == 0 || !VibeRant_DrawPortalAperture(portal->aperture,hwr_portallevel,false))
			continue;
		// The first mask tests against the frame's cleared depth. Ancestors reset
		// only their mask to far; finished siblings contribute entrance depth.
		// Parent foreground has not drawn yet: it occludes portal color later.
		VibeRant_ResetPortalDepth(hwr_portallevel+1);
		HWR_SavePortalView(&parent);
		viewx=portal->x; viewy=portal->y; viewz=portal->z; viewangle=portal->yaw;
		viewsin=FINESINE(viewangle>>ANGLETOFINESHIFT); viewcos=FINECOSINE(viewangle>>ANGLETOFINESHIFT);
		viewsector=exit->frontsector;
		hwr_portalexit=portal->exit; hwr_portallevel++;
		hwr_portalangle1=portal->angle1; hwr_portalangle2=portal->angle2;
		hwr_portalplane[0]=dy/length; hwr_portalplane[1]=0; hwr_portalplane[2]=-dx/length;
		hwr_portalplane[3]=-hwr_portalplane[0]*FIXED_TO_FLOAT(exit->v1->x)
			-hwr_portalplane[2]*FIXED_TO_FLOAT(exit->v1->y);
		hwr_portallist=NULL;
#ifdef _UWP
		ps_hw_portals++;
#endif
		// Software adds skybox portals once, after the MAIN traversal. Line
		// portal children therefore use the regular sky, not another skybox.
		HWR_RenderViewPass(player,true,false);
		HWR_RestorePortalView(&parent);
		// ALWAYS depth overwrites child scene depth with the entrance depth;
		// simultaneously decrement only stencil == n+1 back to n. No color.
		VibeRant_DrawPortalAperture(portal->aperture,hwr_portallevel,true);
		portal->rendered=true;
	}
#ifdef _UWP
	// Only root accounts elapsed recursion, avoiding double-counting children.
	if (root) ps_hw_portaltime += I_GetPreciseTime()-start;
#endif
}
#endif

#ifdef HAVE_VIBERANT
static void HWR_FreePortalViews(void)
{
	while (hwr_portallist)
	{
		hwr_portal_t *next=hwr_portallist->next;
		Z_Free(hwr_portallist);
		hwr_portallist=next;
	}
}
#endif

static void HWR_RenderViewpoint(player_t *player, boolean drawSkyTexture, boolean timing)
{
	{
		// do we really need to save player (is it not the same)?
		player_t *saved_player = stplyr;
		stplyr = player;
		ST_doPaletteStuff();
		stplyr = saved_player;
#ifdef ALAM_LIGHTING
		HWR_SetLights(viewssnum);
#endif
	}

#ifdef HAVE_VIBERANT
	hwr_portallevel=0;
	hwr_portalexit=NULL;
	hwr_portallist=NULL;
	hwr_portalsearch=false;
#endif
	HWR_RenderViewPass(player,drawSkyTexture,timing);
}

// ==========================================================================
// Same as rendering the player view, but from the skybox object
// ==========================================================================
void HWR_RenderSkyboxView(player_t *player)
{
	// note: sets viewangle, viewx, viewy, viewz
	R_SkyboxFrame(viewssnum);

	// [ZE]: Mark the skybox pass so its traversal can omit hidden objects and precipitation.
	gl_skyboxview = true;
	HWR_RenderViewpoint(player, drawsky, false);
	// [ZE]: End skybox filtering and make the completed background available to the main view's sky surfaces.
	gl_skyboxview = false;
#ifdef HAVE_VIBERANT
	hwr_skydrawn = true; // the main view's sky surfaces show this view; the rest of its void is black
#endif
}

// ==========================================================================
//
// ==========================================================================

static void HWR_RollTransform(FTransform *tr, angle_t roll)
{
	if (roll != 0)
	{
		tr->rollangle = roll / (float)ANG1;
		tr->roll = true;
		tr->rollx = 1.0f;
		tr->rollz = 0.0f;
	}
}

void HWR_RenderPlayerView(void)
{
	player_t * player = &players[displayplayers[viewssnum]];

// [UWP]: Reset Xbox portal counts and timing before rendering the frame's first view.
#ifdef _UWP
	if (viewssnum == 0) ps_hw_portals=0, ps_hw_portaltime=0;
#endif
	const boolean skybox = (player->skybox.viewpoint && cv_skybox.value); // True if there's a skybox object and skyboxes are on

	FRGBAFloat ClearColor;

	ClearColor.red = 0.0f;
	ClearColor.green = 0.0f;
	ClearColor.blue = 0.0f;
	ClearColor.alpha = 1.0f;

	if (cv_glshaders.value)
	{
		HWD.pfnSetShaderInfo(HWD_SHADERINFO_LEVELTIME, (INT32)leveltime); // The water surface shader needs the leveltime.

		const angle_t light_angle = maplighting.angle - viewangle + ANGLE_90; // I fucking hate OGL's coordinate system
		HWD.pfnSetShaderInfo(HWD_SHADERINFO_LIGHT_X, FINECOSINE(light_angle >> ANGLETOFINESHIFT));
		HWD.pfnSetShaderInfo(HWD_SHADERINFO_LIGHT_Y, 0);
		HWD.pfnSetShaderInfo(HWD_SHADERINFO_LIGHT_Z,  -FINESINE(light_angle >> ANGLETOFINESHIFT));

		HWD.pfnSetShaderInfo(HWD_SHADERINFO_LIGHT_CONTRAST, maplighting.contrast);
		HWD.pfnSetShaderInfo(HWD_SHADERINFO_LIGHT_BACKLIGHT, maplighting.backlight);
	}

// [ZE]: Capture a single unbatched primary view so surface diagnostics can identify individual submissions.
#ifdef HAVE_VIBERANT
	const boolean surfaceprobe = HWR_VibeRant() && viewssnum == 0 && !con_destlines && !cv_glbatching.value && !r_splitscreen
		&& VibeRant_BeginSurfaceProbe();
#endif
	if (viewssnum == 0) // Only do it if it's the first screen being rendered
		HWD.pfnClearBuffer(true, false, &ClearColor); // Clear the Color Buffer, stops HOMs. Also seems to fix the skybox issue on Intel GPUs.

// [ZE]: Clear the background sky flag before setting up the new view.
#ifdef HAVE_VIBERANT
	hwr_skydrawn = false;
#endif
	ps_hw_skyboxtime = I_GetPreciseTime();
	if (skybox && drawsky) // If there's a skybox and we should be drawing the sky, draw the skybox
		HWR_RenderSkyboxView(player); // This is drawn before everything else so it is placed behind
	ps_hw_skyboxtime = I_GetPreciseTime() - ps_hw_skyboxtime;

	// note: sets viewangle, viewx, viewy, viewz
	R_SetupFrame(viewssnum);
// [ZE]: Record the camera and render settings so the captured surfaces can be diagnosed in context.
#ifdef HAVE_VIBERANT
	if (surfaceprobe)
		I_OutputMsg("Surface probe camera: map=%d lt=%u camera=(%.2f,%.2f,%.2f) yaw=%.2f pitch=%.2f roll=%.2f fov=%.2f batching=%d shaders=%d\n",
			gamemap, (unsigned)leveltime, FIXED_TO_FLOAT(viewx), FIXED_TO_FLOAT(viewy), FIXED_TO_FLOAT(viewz),
			(double)viewangle*(360.0/4294967296.0), (double)(INT32)aimingangle*(360.0/4294967296.0),
			(double)(INT32)viewroll*(360.0/4294967296.0), FIXED_TO_FLOAT(R_FOV(viewssnum)+player->fovadd),
			cv_glbatching.value, HWR_UseShader());
#endif
	framecount++; // timedemo

	HWR_RenderViewpoint(player,
			!skybox && drawsky, // Don't draw the regular sky if there's a skybox
			true); // Main view is profiled

// [ZE]: End the driver's surface capture after the view completes.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
		VibeRant_EndSurfaceProbe();
#endif
	HWR_DoPostProcessor(player);
}

void HWR_LoadLevel(void)
{
#ifdef HAVE_VIBERANT
	// [ZE]: Specials and BSP may have changed even when level sizes match.
	HWR_InvalidateHorizonCache();
#endif
#ifdef HAVE_VIBERANT
	size_t i;
	hwr_maphasportals=false;
	Z_Free(hwr_portalpartners);
	hwr_portalpartners=NULL;
	if (HWR_VibeRant())
		for (i=0; i<numlines; i++)
			if (lines[i].special == 40) { hwr_maphasportals=true; break; }
	if (HWR_VibeRant() && hwr_maphasportals)
	{
		Z_Malloc(numlines*sizeof(*hwr_portalpartners),PU_LEVEL,&hwr_portalpartners);
		for (i=0; i<numlines; i++)
		{
			size_t p;
			INT32 partner;
			const mtag_t tag=Tag_FGet(&lines[i].tags);
			hwr_portalpartners[i]=-1;
			if (lines[i].special != 40 || !lines[i].frontsector) continue;
			for (p=0; (partner=Tag_Iterate_Lines(tag,p)) >= 0; p++)
			{
				if (partner == (INT32)i || lines[partner].special != 40
					|| Tag_FGet(&lines[partner].tags) != tag || !lines[partner].frontsector) continue;
				hwr_portalpartners[i]=partner;
				break;
			}
		}
	}
#endif
#ifdef ALAM_LIGHTING
	// BP: reset light between levels (we draw preview frame lights on current frame)
	HWR_ResetLights();
#endif

	HWR_CreatePlanePolygons((INT32)numnodes - 1);

	// Build the sky dome
	HWR_ClearSkyDome();
	HWR_BuildSkyDome();

	gl_maploaded = true;
}

// ==========================================================================
//                                                         3D ENGINE COMMANDS
// ==========================================================================

CV_PossibleValue_t glshaders_cons_t[] = {{HWD_SHADEROPTION_OFF, "Off"}, {HWD_SHADEROPTION_ON, "On"}, {HWD_SHADEROPTION_NOCUSTOM, "Ignore custom shaders"}, {0, NULL}};

CV_PossibleValue_t glfiltermode_cons_t[]= {{HWD_SET_TEXTUREFILTER_POINTSAMPLED, "Nearest"},
	{HWD_SET_TEXTUREFILTER_BILINEAR, "Bilinear"}, {HWD_SET_TEXTUREFILTER_TRILINEAR, "Trilinear"},
	{HWD_SET_TEXTUREFILTER_MIXED1, "Linear_Nearest"},
	{HWD_SET_TEXTUREFILTER_MIXED2, "Nearest_Linear"},
	{HWD_SET_TEXTUREFILTER_MIXED3, "Nearest_Mipmap"},
	{0, NULL}};

CV_PossibleValue_t glanisotropicmode_cons_t[] = {{1, "MIN"}, {16, "MAX"}, {0, NULL}};

void CV_glfiltermode_OnChange(void);
void CV_glfiltermode_OnChange(void)
{
	if (rendermode == render_opengl)
		HWD.pfnSetSpecialState(HWD_SET_TEXTUREFILTERMODE, cv_glfiltermode.value);
}

void CV_glanisotropic_OnChange(void);
void CV_glanisotropic_OnChange(void)
{
	if (rendermode == render_opengl)
		HWD.pfnSetSpecialState(HWD_SET_TEXTUREANISOTROPICMODE, cv_glanisotropicmode.value);
}

#ifdef HAVE_VIBERANT
static void TextureAtlas_OnChange(void);
consvar_t cv_grdriverthread = CVAR_INIT("gr_driverthread", "On", 0, CV_OnOff, NULL); // [ZE]: VibeRant D3D worker; a console diagnostic, not saved
static consvar_t cv_grtextureatlas = CVAR_INIT("gr_textureatlas", "On", CV_SAVE|CV_CALL, CV_OnOff, TextureAtlas_OnChange);
static void TextureAtlas_OnChange(void)
{
	if (rendermode == render_opengl && HWR_VibeRant())
		HWD.pfnSetSpecialState(HWD_SET_TEXTUREATLAS, cv_grtextureatlas.value);
}

static void HWR_SurfaceProbe_f(void)
{
	INT32 x = 15, y = 35;
	if (!HWR_VibeRant())
	{
		CONS_Printf("The surface probe requires a VibeRant renderer.\n");
		return;
	}
	if (COM_Argc() != 1 && COM_Argc() != 3)
	{
		CONS_Printf("gr_surfaceprobe [x_percent y_percent]: one world frame, top-left origin. Default: 15 35.\n");
		return;
	}
	if (COM_Argc() == 3)
	{
		char *end;
		long values[2];
		INT32 i;
		for (i = 0; i < 2; ++i)
		{
			const char *arg = COM_Argv(i+1);
			values[i] = strtol(arg, &end, 10);
			if (!*arg || *end || values[i] < 0 || values[i] > 100)
			{
				CONS_Printf("Surface probe coordinates must be whole percentages from 0 to 100.\n");
				return;
			}
		}
		x = (INT32)values[0]; y = (INT32)values[1];
	}
	if (rendermode != render_opengl || gamestate != GS_LEVEL || r_splitscreen)
	{
		CONS_Printf("Surface probe requires hardware rendering during a single-player view of a level.\n");
		return;
	}
	if (cv_glbatching.value)
	{
		CONS_Printf("Turn Batching Off first (gr_batching off), then request the surface probe.\n");
		return;
	}
	if (VibeRant_RequestSurfaceProbe(x, y))
		CONS_Printf("Surface probe armed at %d%% across, %d%% down. Close the console to capture one world frame; that frame may pause briefly.\n", x, y);
	else
		CONS_Printf("A surface probe is already pending.\n");
}
#endif

//added by Hurdler: console varibale that are saved
void HWR_AddCommands(void)
{
	{
		extern struct CVarList *cvlist_opengl;
		CV_RegisterList(cvlist_opengl);
	}
}

void HWR_AddSessionCommands(void)
{
	if (gl_sessioncommandsadded)
		return;
// [ZE]: Register texture atlas controls and surface probes when the driver is available.
#ifdef HAVE_VIBERANT
	CV_RegisterVar(&cv_grtextureatlas);
	CV_RegisterVar(&cv_grdriverthread); // [ZE]: VibeRant D3D worker
	COM_AddCommand("gr_surfaceprobe", HWR_SurfaceProbe_f);
#endif
	// Kept in case we ever need this again.
	gl_sessioncommandsadded = true;
}

// --------------------------------------------------------------------------
// Setup the hardware renderer
// --------------------------------------------------------------------------
void HWR_Startup(void)
{
	if (!gl_init)
	{
		CONS_Printf("HWR_Startup()...\n");

		HWR_InitPolyPool();
		HWR_AddSessionCommands();
		HWR_InitMapTextures();
		HWR_InitModels();
#ifdef ALAM_LIGHTING
		HWR_InitLight();
#endif

		HWR_LoadAllCustomShaders();
		if (!HWR_CompileShaders())
			gl_shadersavailable = false;
	}

	if (rendermode == render_opengl)
		textureformat = patchformat = GL_TEXFMT_RGBA;

	gl_init = true;
}

// --------------------------------------------------------------------------
// Called after switching to the hardware renderer
// --------------------------------------------------------------------------
void HWR_Switch(void)
{
	// Add session commands
	if (!gl_sessioncommandsadded)
		HWR_AddSessionCommands();

	// Set special states from CVARs
	HWD.pfnSetSpecialState(HWD_SET_TEXTUREFILTERMODE, cv_glfiltermode.value);
// [ZE]: Apply the saved atlas setting to the active driver when initializing renderer state.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant()) HWD.pfnSetSpecialState(HWD_SET_TEXTUREATLAS, cv_grtextureatlas.value);
#endif
	HWD.pfnSetSpecialState(HWD_SET_TEXTUREANISOTROPICMODE, cv_glanisotropicmode.value);
	HWD.pfnSetSpecialState(HWD_SET_PALETTE_RENDERING, gl_palette_rendering_state); // [ZE]
	HWR_UpdatePaletteRendering(); // [ZE]

	// Load textures
	if (!gl_maptexturesloaded)
		HWR_LoadMapTextures(numtextures);

	// Create plane polygons
	if (!gl_maploaded && (gamestate == GS_LEVEL || (gamestate == GS_TITLESCREEN && titlemapinaction)))
	{
		HWR_ClearAllTextures();
		HWR_LoadLevel();
	}
}

// --------------------------------------------------------------------------
// Free resources allocated by the hardware renderer
// --------------------------------------------------------------------------
void HWR_Shutdown(void)
{
	CONS_Printf("HWR_Shutdown()\n");
	HWR_FreeExtraSubsectors();
	HWR_FreePolyPool();
	HWR_FreeMapTextures();
	HWD.pfnFlushScreenTextures();
}

void transform(float *cx, float *cy, float *cz)
{
	float tr_x,tr_y;
	// translation
	tr_x = *cx - gl_viewx;
	tr_y = *cz - gl_viewy;
//	*cy = *cy;

	// rotation around vertical y axis
	*cx = (tr_x * gl_viewsin) - (tr_y * gl_viewcos);
	tr_x = (tr_x * gl_viewcos) + (tr_y * gl_viewsin);

	//look up/down ----TOTAL SUCKS!!!--- do the 2 in one!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!
	tr_y = *cy - gl_viewz;

	*cy = (tr_x * gl_viewludcos) + (tr_y * gl_viewludsin);
	*cz = (tr_x * gl_viewludsin) - (tr_y * gl_viewludcos);

	//scale y before frustum so that frustum can be scaled to screen height
	*cy *= ORIGINAL_ASPECT * gl_fovlud;
	*cx *= gl_fovlud;
}

void HWR_AddTransparentWall(FOutVector *wallVerts, FSurfaceInfo *pSurf, INT32 texnum, INT32 basetexnum, FBITFIELD blend, boolean fogwall, INT32 lightlevel, extracolormap_t *wallcolormap)
{
	static size_t allocedwalls = 0;

	// Force realloc if buffer has been freed
	if (!wallinfo)
		allocedwalls = 0;

	if (allocedwalls < numwalls + 1)
	{
		allocedwalls += MAX_TRANSPARENTWALL;
		Z_Realloc(wallinfo, allocedwalls * sizeof (*wallinfo), PU_LEVEL, &wallinfo);
	}

	M_Memcpy(wallinfo[numwalls].wallVerts, wallVerts, sizeof (wallinfo[numwalls].wallVerts));
	M_Memcpy(&wallinfo[numwalls].Surf, pSurf, sizeof (FSurfaceInfo));
	wallinfo[numwalls].texnum = texnum;
	wallinfo[numwalls].basetexnum = basetexnum;
	wallinfo[numwalls].blend = blend;
	wallinfo[numwalls].drawcount = drawcount++;
	wallinfo[numwalls].fogwall = fogwall;
	wallinfo[numwalls].lightlevel = lightlevel;
	wallinfo[numwalls].wallcolormap = wallcolormap;
	numwalls++;
}

void HWR_RenderWall(FOutVector *wallVerts, FSurfaceInfo *pSurf, FBITFIELD blend, boolean fogwall, INT32 lightlevel, extracolormap_t *wallcolormap)
{
	FBITFIELD blendmode = blend;
	UINT8 alpha = pSurf->PolyColor.s.alpha; // retain the alpha

	INT32 shader = SHADER_DEFAULT;

	// Lighting is done here instead so that fog isn't drawn incorrectly on transparent walls after sorting
	// [ZE]: Apply gameplay darkness to deferred walls before sorting so fog uses the same adjusted light.
	HWR_Lighting(pSurf, HWR_AdjustLevelLight(lightlevel), wallcolormap, P_SectorUsesDirectionalLighting(gl_frontsector));

	pSurf->PolyColor.s.alpha = alpha; // put the alpha back after lighting

	if (blend & PF_Environment)
		blendmode |= PF_Occlude;	// PF_Occlude must be used for solid objects

	if (HWR_UseShader())
	{
		if (fogwall)
			shader = SHADER_FOG;
		else
			shader = SHADER_WALL;

		blendmode |= PF_ColorMapped;
	}

	if (fogwall)
		blendmode |= PF_Fog;

	blendmode |= PF_Modulated;	// No PF_Occlude means overlapping (incorrect) transparency
// [ZE]: Identify deferred wall submissions in the surface probe.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
		VibeRant_SurfaceProbeSource("deferred wall", -1);
#endif
	HWR_ProcessPolygon(pSurf, wallVerts, 4, blendmode, shader, false);
}

INT32 HWR_GetTextureUsed(void)
{
	return HWD.pfnGetTextureUsed();
}

void HWR_DoPostProcessor(player_t *player)
{
	postimg_t *type = &postimgtype[R_GetViewNumber()];

	HWD.pfnUnSetShader();

	// Armageddon Blast Flash!
	// Could this even be considered postprocessor?
	// [ZE]: Palette rendering shows the flash's palette instead
	if (player->flashcount && !HWR_ShouldUsePaletteRendering())
	{
		FOutVector      v[4];
		FSurfaceInfo Surf;

		v[0].x = v[2].y = v[3].x = v[3].y = -4.0f;
		v[0].y = v[1].x = v[1].y = v[2].x = 4.0f;
		v[0].z = v[1].z = v[2].z = v[3].z = 4.0f; // 4.0 because of the same reason as with the sky, just after the screen is cleared so near clipping plane is 3.99

// [UWP]: Trace postprocessing palette flashes on Xbox to diagnose fade and title brightness.
#ifdef _UWP
		UWPTraceFade("HWR_DoPostProcessor flashcount=%d flashpal=%d view=%d", player->flashcount, player->flashpal, R_GetViewNumber());
#endif
		// This won't change if the flash palettes are changed unfortunately, but it works for its purpose
		if (player->flashpal == PAL_NUKE)
		{
			Surf.PolyColor.s.red = 0xff;
			Surf.PolyColor.s.green = Surf.PolyColor.s.blue = 0x7F; // The nuke palette is kind of pink-ish
		}
		else
			Surf.PolyColor.s.red = Surf.PolyColor.s.green = Surf.PolyColor.s.blue = 0xff;

		Surf.PolyColor.s.alpha = 0xc0; // match software mode

		HWD.pfnDrawPolygon(&Surf, v, 4, PF_Modulated|PF_Additive|PF_NoTexture|PF_NoDepthTest);
	}

	// Capture the screen for intermission and screen waving
	if(gamestate != GS_INTERMISSION)
		HWD.pfnMakeScreenTexture();

	// [ZE]: Respect reduced effects on the active driver while retaining the older grid's split-screen restriction.
	if (HWR_VibeRant())
	{
		if (cv_reducevfx.value) // Match Software's accessibility gating for water and heat.
			return;
	}
	else if (r_splitscreen) // Not supported in splitscreen - someone want to add support?
		return;

	// Drunken vision! WooOOooo~
	if (*type == postimg_water || *type == postimg_heat)
	{
		// 10 by 10 grid. 2 coordinates (xy)
		float v[SCREENVERTS][SCREENVERTS][2];
		static double disStart = 0;

		UINT8 x, y;
		INT32 WAVELENGTH;
		INT32 AMPLITUDE;
		INT32 FREQUENCY;

		// [ZE]: Select the shader-driven distortion at run time so the active backend gets the right input.
		if (HWR_VibeRant())
		{
			// [ZE]: Initialize the unused grid because this driver samples distortion in its pixel shader.
			// D3D samples in its pixel shader; the driver ignores the legacy grid.
			memset(v, 0, sizeof v);
		}
		else
		{
			// [ZE]: Choose the legacy distortion wave based on whether the effect is water or heat.
			// Modifies the wave.
			if (*type == postimg_water)
			{
				// [ZE]: Generate the legacy sampling grid with distinct water and heat wave parameters.
				WAVELENGTH = 5;
				AMPLITUDE = 20;
				FREQUENCY = 8;
			}
			else
			{
				WAVELENGTH = 10;
				AMPLITUDE = 60;
				FREQUENCY = 4;
			}

			for (x = 0; x < SCREENVERTS; x++)
			{
				for (y = 0; y < SCREENVERTS; y++)
				{
					// Change X position based on its Y position.
					v[x][y][0] = (x/((float)(SCREENVERTS-1.0f)/9.0f))-4.5f + (float)sin((disStart+(y*WAVELENGTH))/FREQUENCY)/AMPLITUDE;
					v[x][y][1] = (y/((float)(SCREENVERTS-1.0f)/9.0f))-4.5f;
				}
			}
		}
		// [ZE]: Scope the shader distortion redraw to the current player's viewport.
		if (HWR_VibeRant())
			HWD.pfnGClipRect((INT32)gl_viewwindowx, (INT32)gl_viewwindowy,
				(INT32)(gl_viewwindowx + gl_viewwidth), (INT32)(gl_viewwindowy + gl_viewheight), NZCLIP_PLANE);
		HWD.pfnPostImgRedraw(v);
		// [ZE]: Restore full-screen clipping after shader distortion and advance the legacy wave only when it is active.
		if (HWR_VibeRant())
			HWD.pfnGClipRect(0, 0, vid.width, vid.height, NZCLIP_PLANE);
		if (!HWR_VibeRant() && !(paused || P_AutoPause()))
			disStart += FIXED_TO_FLOAT(renderdeltatics);

		// Capture the screen again for screen waving on the intermission
		if(gamestate != GS_INTERMISSION)
			HWD.pfnMakeScreenTexture();
	}
	// Flipping of the screen isn't done here anymore
}

void HWR_StartScreenWipe(void)
{
	//CONS_Debug(DBG_RENDER, "In HWR_StartScreenWipe()\n");
	HWD.pfnStartScreenWipe();
}

void HWR_EndScreenWipe(void)
{
	//CONS_Debug(DBG_RENDER, "In HWR_EndScreenWipe()\n");
	HWD.pfnEndScreenWipe();
}

void HWR_DrawIntermissionBG(void)
{
	HWD.pfnDrawIntermissionBG();
}

//
// hwr mode wipes
//
static lumpnum_t wipelumpnum;

// puts wipe lumpname in wipename[9]
static boolean HWR_WipeCheck(UINT8 wipenum, UINT8 scrnnum)
{
	static char lumpname[9] = "FADEmmss";
	size_t lsize;

	// not a valid wipe number
	if (wipenum > 99 || scrnnum > 99)
		return false; // shouldn't end up here really, the loop should've stopped running beforehand

	// puts the numbers into the wipename
	lumpname[4] = '0'+(wipenum/10);
	lumpname[5] = '0'+(wipenum%10);
	lumpname[6] = '0'+(scrnnum/10);
	lumpname[7] = '0'+(scrnnum%10);
	wipelumpnum = W_CheckNumForName(lumpname);

	// again, shouldn't be here really
	if (wipelumpnum == LUMPERROR)
		return false;

	lsize = W_LumpLength(wipelumpnum);
	if (!(lsize == 256000 || lsize == 64000 || lsize == 16000 || lsize == 4000))
	{
		CONS_Alert(CONS_WARNING, "Fade mask lump %s of incorrect size, ignored\n", lumpname);
		return false; // again, shouldn't get here if it is a bad size
	}

	return true;
}

void HWR_DoWipe(UINT8 wipenum, UINT8 scrnnum)
{
	if (!HWR_WipeCheck(wipenum, scrnnum))
		return;

	HWR_GetFadeMask(wipelumpnum);
	HWD.pfnDoScreenWipe();
}

void HWR_DoTintedWipe(UINT8 wipenum, UINT8 scrnnum)
{
	// It does the same thing
	HWR_DoWipe(wipenum, scrnnum);
}

void HWR_MakeScreenFinalTexture(void)
{
    HWD.pfnMakeScreenFinalTexture();
}

void HWR_DrawScreenFinalTexture(int width, int height)
{
    HWD.pfnDrawScreenFinalTexture(width, height);
}

static inline UINT16 HWR_FindShaderDefs(UINT16 wadnum)
{
	UINT16 i;
	lumpinfo_t *lump_p;

	lump_p = wadfiles[wadnum]->lumpinfo;
	for (i = 0; i < wadfiles[wadnum]->numlumps; i++, lump_p++)
		if (memcmp(lump_p->name, "SHADERS", 7) == 0)
			return i;

	return INT16_MAX;
}

boolean HWR_CompileShaders(void)
{
	return HWD.pfnCompileShaders();
}

customshaderxlat_t shaderxlat[] =
{
	{"Flat", SHADER_FLOOR},
	{"WallTexture", SHADER_WALL},
	{"Sprite", SHADER_SPRITE},
	{"Model", SHADER_MODEL},
	{"ModelLighting", SHADER_MODEL_LIGHTING},
	{"WaterRipple", SHADER_WATER},
	{"Fog", SHADER_FOG},
	{"Sky", SHADER_SKY},
	{NULL, 0},
};

void HWR_LoadAllCustomShaders(void)
{
	INT32 i;

	// read every custom shader
	for (i = 0; i < numwadfiles; i++)
		HWR_LoadCustomShadersFromFile(i, (wadfiles[i]->type == RET_PK3));
}

void HWR_LoadCustomShadersFromFile(UINT16 wadnum, boolean PK3)
{
	UINT16 lump;
	char *shaderdef, *line;
	char *stoken;
	char *value;
	size_t size;
	int linenum = 1;
	int shadertype = 0;
	int i;

	lump = HWR_FindShaderDefs(wadnum);
	if (lump == INT16_MAX)
		return;

	shaderdef = W_CacheLumpNumPwad(wadnum, lump, PU_CACHE);
	size = W_LumpLengthPwad(wadnum, lump);

	line = Z_Malloc(size+1, PU_STATIC, NULL);
	M_Memcpy(line, shaderdef, size);
	line[size] = '\0';

	stoken = strtok(line, "\r\n ");
	while (stoken)
	{
		if ((stoken[0] == '/' && stoken[1] == '/')
			|| (stoken[0] == '#'))// skip comments
		{
			stoken = strtok(NULL, "\r\n");
			goto skip_field;
		}

		if (!stricmp(stoken, "GLSL"))
		{
			value = strtok(NULL, "\r\n ");
			if (!value)
			{
				CONS_Alert(CONS_WARNING, "HWR_LoadCustomShadersFromFile: Missing shader type (file %s, line %d)\n", wadfiles[wadnum]->filename, linenum);
				stoken = strtok(NULL, "\r\n"); // skip end of line
				goto skip_lump;
			}

			if (!stricmp(value, "VERTEX"))
				shadertype = 1;
			else if (!stricmp(value, "FRAGMENT"))
				shadertype = 2;

skip_lump:
			stoken = strtok(NULL, "\r\n ");
			linenum++;
		}
		else
		{
			value = strtok(NULL, "\r\n= ");
			if (!value)
			{
				CONS_Alert(CONS_WARNING, "HWR_LoadCustomShadersFromFile: Missing shader target (file %s, line %d)\n", wadfiles[wadnum]->filename, linenum);
				stoken = strtok(NULL, "\r\n"); // skip end of line
				goto skip_field;
			}

			if (!shadertype)
			{
				CONS_Alert(CONS_ERROR, "HWR_LoadCustomShadersFromFile: Missing shader type (file %s, line %d)\n", wadfiles[wadnum]->filename, linenum);
				Z_Free(line);
				return;
			}

			for (i = 0; shaderxlat[i].type; i++)
			{
				if (!stricmp(shaderxlat[i].type, stoken))
				{
					size_t shader_size;
					char *shader_source;
					char *shader_lumpname;
					UINT16 shader_lumpnum;

					if (PK3)
					{
						shader_lumpname = Z_Malloc(strlen(value) + 12, PU_STATIC, NULL);
						strcpy(shader_lumpname, "Shaders/sh_");
						strcat(shader_lumpname, value);
						shader_lumpnum = W_CheckNumForFullNamePK3(shader_lumpname, wadnum, 0);
					}
					else
					{
						shader_lumpname = Z_Malloc(strlen(value) + 4, PU_STATIC, NULL);
						strcpy(shader_lumpname, "SH_");
						strcat(shader_lumpname, value);
						shader_lumpnum = W_CheckNumForNamePwad(shader_lumpname, wadnum, 0);
					}

					if (shader_lumpnum == INT16_MAX)
					{
						CONS_Alert(CONS_ERROR, "HWR_LoadCustomShadersFromFile: Missing shader source %s (file %s, line %d)\n", shader_lumpname, wadfiles[wadnum]->filename, linenum);
						Z_Free(shader_lumpname);
						continue;
					}

					shader_size = W_LumpLengthPwad(wadnum, shader_lumpnum);
					shader_source = Z_Malloc(shader_size, PU_STATIC, NULL);
					W_ReadLumpPwad(wadnum, shader_lumpnum, shader_source);

					HWD.pfnLoadCustomShader(shaderxlat[i].id, shader_source, shader_size, (shadertype == 2));

					Z_Free(shader_source);
					Z_Free(shader_lumpname);
				}
			}

skip_field:
			stoken = strtok(NULL, "\r\n= ");
			linenum++;
		}
	}

	Z_Free(line);
	return;
}

const char *HWR_GetShaderName(INT32 shader)
{
	INT32 i;

	if (shader)
	{
		for (i = 0; shaderxlat[i].type; i++)
		{
			if (shaderxlat[i].id == shader)
				return shaderxlat[i].type;
		}

		return "Unknown";
	}

	return "Default";
}

#endif // HWRENDER
