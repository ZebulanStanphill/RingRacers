// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// Copyright (C) 2025 by Kart Krew.
// Copyright (C) 2020 by Sonic Team Junior.
//
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file hw_batching.h
/// \brief Draw call batching and related things.

#ifndef __HWR_BATCHING_H__
#define __HWR_BATCHING_H__

#include "hw_defs.h"
#include "hw_data.h"
#include "hw_drv.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
	FSurfaceInfo surf;// surf also has its own polyflags for some reason, but it seems unused
	unsigned int vertsIndex;// location of verts in unsortedVertexArray
	FUINT numVerts;
	FBITFIELD polyFlags;
	GLMipmap_t *texture;
	GLMipmap_t *brightmap;
	int shader;
	// this tells batching that the plane belongs to a horizon line and must be drawn in correct order with the skywalls
	boolean horizonSpecial;
} PolygonArrayEntry;

// [ZE]: Whether polygons are being collected (between HWR_StartBatching and HWR_RenderBatches).
extern boolean currently_batching;
void HWR_StartBatching(void);
void HWR_SetCurrentTexture(GLMipmap_t *texture);
void HWR_ProcessPolygon(FSurfaceInfo *pSurf, FOutVector *pOutVerts, FUINT iNumPts, FBITFIELD PolyFlags, int shader, boolean horizonSpecial);
// [ZE]: HWR_ProcessPolygon's batching half for a caller that builds the vertices itself: write iNumPts vertices at the
// pointer Begin returns, then Commit (nothing may add a polygon or render batches in between). Only while batching.
FOutVector *HWR_BeginBatchPolygon(FUINT iNumPts);
void HWR_CommitBatchPolygon(FSurfaceInfo *pSurf, FUINT iNumPts, FBITFIELD PolyFlags, int shader, boolean horizonSpecial);
void HWR_RenderBatches(void);
// [ZE]: Copies the counts of a pass that the VibeRant driver thread drew to the ps_hw_ statistics, if it has finished.
// Call on the main thread just before reading them.
void HWR_CollectBatchStats(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
