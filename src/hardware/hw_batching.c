// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// Copyright (C) 2025 by Kart Krew.
// Copyright (C) 2020 by Sonic Team Junior.
//
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file hw_batching.c
/// \brief Draw call batching and related things.

#ifdef HWRENDER
#include "hw_glob.h"
#include "hw_batching.h"
// [ZE]: Include the hardware driver interface, for the run-time driver checks below.
#include "hw_driver.h"
// [ZE]: The driver thread's batch functions, for handing the batch stage to it.
#ifdef HAVE_VIBERANT
#include "r_viberant/r_viberant.h"
#endif
#include "../i_system.h"

// The texture for the next polygon given to HWR_ProcessPolygon.
// Set with HWR_SetCurrentTexture.
GLMipmap_t *current_texture = NULL;
GLMipmap_t *current_brightmap = NULL;

boolean currently_batching = false;

FOutVector* finalVertexArray = NULL;// contains subset of sorted vertices and texture coordinates to be sent to gpu
UINT32* finalVertexIndexArray = NULL;// contains indexes for glDrawElements, taking into account fan->triangles conversion
//     NOTE have this alloced as 3x finalVertexArray size
int finalVertexArrayAllocSize = 65536;
//GLubyte* colorArray = NULL;// contains color data to be sent to gpu, if needed
//int colorArrayAllocSize = 65536;
// not gonna use this for now, just sort by color and change state when it changes
// later maybe when using vertex attributes if it's needed

// [ZE]: Two families of arrays, so that the batches of one view can be sorted and drawn (by the VibeRant driver
// thread) while the game collects the next. HWR_StartBatching and HWR_ProcessPolygon write the collect family only.
// HWR_RenderBatches swaps the two families, and the sort and the draw loop (HWR_SortCollectedBatches and
// HWR_DrawSortedBatches) read the draw family only. The main thread touches the draw family and the scratch space
// that goes with it only while no pass is handed to the driver thread, and the driver thread only inside a pass.
PolygonArrayEntry* collectPolygonArray = NULL;// contains the polygon data from DrawPolygon, waiting to be processed
int collectPolygonArraySize = 0;
int collectPolygonArrayAllocSize = 65536;

FOutVector* collectVertexArray = NULL;// contains unsorted vertices and texture coordinates from DrawPolygon
int collectVertexArraySize = 0;
int collectVertexArrayAllocSize = 65536;

PolygonArrayEntry* polygonArray = NULL;// the polygons being sorted and drawn
int polygonArraySize = 0;
UINT32* polygonIndexArray = NULL;// contains sorting pointers for polygonArray
int polygonIndexArrayAllocSize = 0;// [ZE]: sized where the sort needs it, like polygonSortKeys
int polygonArrayAllocSize = 65536;

FOutVector* unsortedVertexArray = NULL;// the vertices and texture coordinates of those polygons
int unsortedVertexArraySize = 0;
int unsortedVertexArrayAllocSize = 65536;

// [ZE]: The texture names of every polygon in polygonArray (GLMipmap_t.downloaded, 0 for no texture), read on the main
// thread when the pass is prepared, so that the sort and a pass on the driver thread never read a GLMipmap_t.
typedef struct
{
	UINT32 texture, brightmap;
} PolygonTextureNames;
static PolygonTextureNames *polygonNames = NULL;
static int polygonNamesAllocSize = 0;

#ifdef HAVE_VIBERANT
// [ZE]: The (texture, brightmap) pairs HWR_PrepareBatchNames finds, in order, one for each change of pair between
// polygons that have a texture (PF_NoTexture polygons skipped). HWR_BatchRolesConflict walks these, a few
// dozen to a few hundred, instead of the whole of polygonArray.
typedef struct
{
	GLMipmap_t *texture;
	GLMipmap_t *brightmap;
} BatchRolePair;
static BatchRolePair *batchRolePairs = NULL;
static int batchRolePairsSize = 0;
static int batchRolePairsAllocSize = 0;
#endif

// [ZE]: What the sort and the draw loop ask of the world, captured with the pass so that nothing they read can
// change under the driver thread.
static boolean batchShaders = false;
#ifdef HAVE_VIBERANT
static boolean batchVibeRant = false;
#endif

// [ZE]: The counts the draw loop computes. The main thread copies them to the statistics when the pass is done.
static int batchNumVerts, batchNumCalls, batchNumShaders, batchNumTextures, batchNumPolyflags, batchNumColors;
#ifdef HAVE_VIBERANT
static boolean batchStatsPending = false;// a handed-off pass's counts have not been copied yet
#endif

// [ZE]: Reports a fatal error from the sort. On the driver thread it is handed to the main thread to raise.
static void HWR_BatchFatal(const char *message)
{
#ifdef HAVE_VIBERANT
	if (VibeRant_OnDriverThread())
	{
		VibeRant_BatchFatal(message);
		return;
	}
#endif
	I_Error("%s", message);
}

// Enables batching mode. HWR_ProcessPolygon will collect polygons instead of passing them directly to the rendering backend.
// Call HWR_RenderBatches to render all the collected geometry.
void HWR_StartBatching(void)
{
	if (currently_batching)
		I_Error("Repeat call to HWR_StartBatching without HWR_RenderBatches");

	// init arrays if that has not been done yet
	// [ZE]: The test is on a collect array, which only the main thread touches; finalVertexArray can be growing on the driver thread.
	if (!collectPolygonArray)
	{
		finalVertexArray = malloc(finalVertexArrayAllocSize * sizeof(FOutVector));
		finalVertexIndexArray = malloc(finalVertexArrayAllocSize * 3 * sizeof(UINT32));
		// [ZE]: Both families of arrays. polygonIndexArray is allocated by the sort.
		collectPolygonArray = malloc(collectPolygonArrayAllocSize * sizeof(PolygonArrayEntry));
		collectVertexArray = malloc(collectVertexArrayAllocSize * sizeof(FOutVector));
		// [ZE]: The draw family, allocated as upstream's arrays were.
		polygonArray = malloc(polygonArrayAllocSize * sizeof(PolygonArrayEntry));
		unsortedVertexArray = malloc(unsortedVertexArrayAllocSize * sizeof(FOutVector));
	}

	currently_batching = true;
}

// This replaces the direct calls to pfnSetTexture in cases where batching is available.
// The texture selection is saved for the next HWR_ProcessPolygon call.
// Doing this was easier than getting a texture pointer to HWR_ProcessPolygon.
void HWR_SetCurrentTexture(GLMipmap_t *texture)
{
	if (currently_batching)
	{
		if (texture != NULL)
		{
			if (texture->flags & TF_BRIGHTMAP)
			{
				current_brightmap = texture;
			}
			else
			{
				current_texture = texture;
				current_brightmap = NULL;
			}
		}
		else
		{
			current_texture = current_brightmap = NULL;
		}
	}
	else
	{
		HWD.pfnSetTexture(texture);
	}
}

// [ZE]: Makes room in collectVertexArray for iNumPts more vertices. Upstream's HWR_ProcessPolygon grew the array like this.
static void HWR_ReserveBatchVertices(FUINT iNumPts)
{
	while (collectVertexArraySize + (int)iNumPts > collectVertexArrayAllocSize)
	{
		FOutVector* new_array;
		// [ZE]: need more space for vertices in collectVertexArray
		collectVertexArrayAllocSize *= 2;
		new_array = malloc(collectVertexArrayAllocSize * sizeof(FOutVector));
		memcpy(new_array, collectVertexArray, collectVertexArraySize * sizeof(FOutVector));
		free(collectVertexArray);
		collectVertexArray = new_array;
	}
}

// [ZE]: Adds an entry for the iNumPts vertices that now start at collectVertexArray[collectVertexArraySize], which
// the caller has written, and counts them. The rest of upstream's HWR_ProcessPolygon.
static void HWR_AddBatchPolygon(FSurfaceInfo *pSurf, FUINT iNumPts, FBITFIELD PolyFlags, int shader, boolean horizonSpecial)
{
	// [ZE]: Upstream's polygonArray and unsortedVertexArray are the collect arrays here.
	if (collectPolygonArraySize == collectPolygonArrayAllocSize)
	{
		PolygonArrayEntry* new_array;
		// ran out of space, make new array double the size
		collectPolygonArrayAllocSize *= 2;
		new_array = malloc(collectPolygonArrayAllocSize * sizeof(PolygonArrayEntry));
		memcpy(new_array, collectPolygonArray, collectPolygonArraySize * sizeof(PolygonArrayEntry));
		free(collectPolygonArray);
		collectPolygonArray = new_array;
		// [ZE]: Upstream also redid the index array here. It belongs to the sort now.
	}

	// [ZE]: add the polygon data to the collect arrays

	collectPolygonArray[collectPolygonArraySize].surf = *pSurf;
	collectPolygonArray[collectPolygonArraySize].vertsIndex = collectVertexArraySize;
	collectPolygonArray[collectPolygonArraySize].numVerts = iNumPts;
	collectPolygonArray[collectPolygonArraySize].polyFlags = PolyFlags;
	collectPolygonArray[collectPolygonArraySize].brightmap = current_brightmap;
	collectPolygonArray[collectPolygonArraySize].texture = current_texture;
	collectPolygonArray[collectPolygonArraySize].shader = shader;
	collectPolygonArray[collectPolygonArraySize].horizonSpecial = horizonSpecial;
	collectPolygonArraySize++;
	collectVertexArraySize += iNumPts;
}

// If batching is enabled, this function collects the polygon data and the chosen texture
// for later use in HWR_RenderBatches. Otherwise the rendering backend is used to
// render the polygon immediately.
void HWR_ProcessPolygon(FSurfaceInfo *pSurf, FOutVector *pOutVerts, FUINT iNumPts, FBITFIELD PolyFlags, int shader, boolean horizonSpecial)
{
	if (currently_batching)
	{
		// [ZE]: Upstream's null check, then the vertices go to the collect array and the polygon that names them after.
		if (!pSurf)
			I_Error("Got a null FSurfaceInfo in batching");// nulls should not come in the stuff that batching currently applies to

		// [ZE]: Reserve room, copy the vertices in, then add the polygon.
		HWR_ReserveBatchVertices(iNumPts);
		memcpy(&collectVertexArray[collectVertexArraySize], pOutVerts, iNumPts * sizeof(FOutVector));
		HWR_AddBatchPolygon(pSurf, iNumPts, PolyFlags, shader, horizonSpecial);
	}
	else
	{
		if (shader)
			HWD.pfnSetShader(shader);
		HWD.pfnDrawPolygon(pSurf, pOutVerts, iNumPts, PolyFlags);
	}
}

// [ZE]: The two halves of HWR_ProcessPolygon for a caller that builds a polygon's vertices itself, so that it writes
// them where they stay instead of in a buffer that is copied (the copy was 0.62% of the 3D view on Xbox).
// Begin returns room for iNumPts vertices in the collect array, and Commit adds the polygon that names them, with the
// texture selected at that moment, exactly as HWR_ProcessPolygon(pSurf, thoseVertices, ...) does. Only while batching.
// Nothing may add a polygon (HWR_ProcessPolygon, another Begin) or start or render a batch between the two: that
// could move the array or take the room.
FOutVector *HWR_BeginBatchPolygon(FUINT iNumPts)
{
	// [ZE]: A caller that isn't batching has no collect array to write to.
	if (!currently_batching)
		I_Error("HWR_BeginBatchPolygon without HWR_StartBatching");

	// [ZE]: Room for them, and the place they go.
	HWR_ReserveBatchVertices(iNumPts);
	return &collectVertexArray[collectVertexArraySize];
}

// [ZE]: See HWR_BeginBatchPolygon.
void HWR_CommitBatchPolygon(FSurfaceInfo *pSurf, FUINT iNumPts, FBITFIELD PolyFlags, int shader, boolean horizonSpecial)
{
	if (!currently_batching)
		I_Error("HWR_CommitBatchPolygon without HWR_StartBatching");
	// [ZE]: The null check HWR_ProcessPolygon makes.
	if (!pSurf)
		I_Error("Got a null FSurfaceInfo in batching");// nulls should not come in the stuff that batching currently applies to

	// [ZE]: The vertices are in the collect array already.
	HWR_AddBatchPolygon(pSurf, iNumPts, PolyFlags, shader, horizonSpecial);
}

// [ZE]: What the sort compares, copied out of polygonArray so that comparisons stay in one
// contiguous array instead of chasing large entries and texture pointers.
// The fields are in sort order; index is the final tiebreak, which keeps the sort
// total and deterministic.
typedef struct
{
	// [ZE]: A polygon's sort key, in sort order. Shader -2 draws a masked middle texture between two skies before the sky occluders.
	INT32 shader;// -1 for skywalls and horizon lines, which must retain their order; -2 for PF_BeforeSky, drawn before them
	UINT32 texture;// the texture's `downloaded` name, or 0
	UINT32 brightmap;
	UINT64 polyFlags;
	UINT32 polyColor, tintColor, fadeColor;
	UINT32 lightLevel, fadeStart, fadeEnd, directional, lightTableId;
	UINT32 index;
} PolygonSortKey;

// [ZE]: One compact key per polygon, so sorting does not chase pointers.
static PolygonSortKey *polygonSortKeys = NULL;
static int polygonSortKeysAllocSize = 0;

// [ZE]: Compares one field of two keys, falling through to the next field when equal.
#define COMPARE_KEY_FIELD(field) \
	if (key1->field != key2->field) return key1->field < key2->field ? -1 : 1

// [ZE]: Compares two sort keys, which replaces comparing whole polygon entries.
static int comparePolygonKeys(const void *p1, const void *p2)
{
	const PolygonSortKey *key1 = (const PolygonSortKey *)p1;
	const PolygonSortKey *key2 = (const PolygonSortKey *)p2;
	COMPARE_KEY_FIELD(shader);
	COMPARE_KEY_FIELD(texture);
	COMPARE_KEY_FIELD(brightmap);
	COMPARE_KEY_FIELD(polyFlags);
	COMPARE_KEY_FIELD(polyColor);
	COMPARE_KEY_FIELD(tintColor);
	COMPARE_KEY_FIELD(fadeColor);
	COMPARE_KEY_FIELD(lightLevel);
	COMPARE_KEY_FIELD(fadeStart);
	COMPARE_KEY_FIELD(fadeEnd);
	COMPARE_KEY_FIELD(directional);
	COMPARE_KEY_FIELD(lightTableId);
	COMPARE_KEY_FIELD(index);
	return 0;
}

// [ZE]: Each group keeps its first polygon and a count that becomes its write position.
typedef struct
{
	UINT32 representative;
	UINT32 count;
} PolygonSortGroup;

// [ZE]: Reuse the grouping scratch space across frames. UINT32_MAX marks an empty slot.
static UINT32 *polygonGroupSlots = NULL;
static PolygonSortGroup *polygonSortGroups = NULL;
static UINT32 *polygonGroupOrder = NULL;
static UINT32 *polygonGroupForIndex = NULL;
static size_t polygonGroupTableCapacity = 0;

// [ZE]: Hash every field that defines a group, including both halves of the flags.
static UINT32 hashPolygonGroupKey(const PolygonSortKey *key)
{
	UINT32 hash = 2166136261U;
#define MIX_GROUP_FIELD(value) hash = (hash ^ (UINT32)(value)) * 16777619U
	MIX_GROUP_FIELD(key->shader);
	MIX_GROUP_FIELD(key->texture);
	MIX_GROUP_FIELD(key->brightmap);
	MIX_GROUP_FIELD(key->polyFlags);
	MIX_GROUP_FIELD(key->polyFlags >> 32);
	MIX_GROUP_FIELD(key->polyColor);
	MIX_GROUP_FIELD(key->tintColor);
	MIX_GROUP_FIELD(key->fadeColor);
	MIX_GROUP_FIELD(key->lightLevel);
	MIX_GROUP_FIELD(key->fadeStart);
	MIX_GROUP_FIELD(key->fadeEnd);
	MIX_GROUP_FIELD(key->directional);
	MIX_GROUP_FIELD(key->lightTableId);
#undef MIX_GROUP_FIELD

	// [ZE]: Mix high bits into the low bits used to choose a slot.
	hash ^= hash >> 16;
	hash *= 0x85ebca6bU;
	return hash ^ (hash >> 13);
}

// [ZE]: Resolve hash collisions by comparing fields, excluding the index tiebreak.
static boolean equalPolygonGroupKeys(const PolygonSortKey *key1, const PolygonSortKey *key2)
{
	return key1->shader == key2->shader
		&& key1->texture == key2->texture
		&& key1->brightmap == key2->brightmap
		&& key1->polyFlags == key2->polyFlags
		&& key1->polyColor == key2->polyColor
		&& key1->tintColor == key2->tintColor
		&& key1->fadeColor == key2->fadeColor
		&& key1->lightLevel == key2->lightLevel
		&& key1->fadeStart == key2->fadeStart
		&& key1->fadeEnd == key2->fadeEnd
		&& key1->directional == key2->directional
		&& key1->lightTableId == key2->lightTableId;
}

// [ZE]: Sort group numbers by their representative polygons using the original order.
static int comparePolygonGroups(const void *p1, const void *p2)
{
	const PolygonSortGroup *group1 = &polygonSortGroups[*(const UINT32 *)p1];
	const PolygonSortGroup *group2 = &polygonSortGroups[*(const UINT32 *)p2];
	return comparePolygonKeys(&polygonSortKeys[group1->representative], &polygonSortKeys[group2->representative]);
}

// [ZE]: Grow all scratch arrays together. At most half the slots can be occupied.
// Returns false after a fatal error on the driver thread, which raises it on the main thread; there it does not return.
static boolean reservePolygonGroups(size_t tableSize)
{
	const size_t capacity = tableSize / 2;
	if (tableSize <= polygonGroupTableCapacity)
		return true;
	if (tableSize > SIZE_MAX / sizeof(*polygonGroupSlots) || capacity > SIZE_MAX / sizeof(*polygonSortGroups))
	{
		HWR_BatchFatal("Polygon sort scratch space is too large");
		return false;
	}

	free(polygonGroupSlots);
	free(polygonSortGroups);
	free(polygonGroupOrder);
	free(polygonGroupForIndex);
	// [ZE]: The old arrays are gone, so no capacity is left should a failed allocation return.
	polygonGroupTableCapacity = 0;
	polygonGroupSlots = malloc(tableSize * sizeof(*polygonGroupSlots));
	polygonSortGroups = malloc(capacity * sizeof(*polygonSortGroups));
	polygonGroupOrder = malloc(capacity * sizeof(*polygonGroupOrder));
	polygonGroupForIndex = malloc(capacity * sizeof(*polygonGroupForIndex));
	if (!polygonGroupSlots || !polygonSortGroups || !polygonGroupOrder || !polygonGroupForIndex)
	{
		HWR_BatchFatal("Could not allocate polygon sort scratch space");
		return false;
	}
	polygonGroupTableCapacity = tableSize;
	return true;
}

// [ZE]: Group equal keys before sorting. Scatter polygons in submission order to
// keep the original index tiebreak within each group.
// [ZE]: Returns false, having sorted nothing, after a fatal error on the driver thread.
static boolean sortPolygonIndices(UINT32 *indices, UINT32 count)
{
	size_t tableSize = 2;
	size_t mask;
	UINT32 numGroups = 0;
	UINT32 offset = 0;
	UINT32 i;

	if (!count)
		return true;
	while (tableSize / 2 < count)
	{
		if (tableSize > SIZE_MAX / 2)
		{
			HWR_BatchFatal("Polygon sort table is too large");
			return false;
		}
		tableSize *= 2;
	}
	if (!reservePolygonGroups(tableSize))
		return false;
	mask = tableSize - 1;
	// [ZE]: Clear only the slots used by this frame, even after a larger frame.
	memset(polygonGroupSlots, 0xff, tableSize * sizeof(*polygonGroupSlots));

	// [ZE]: Assign group numbers in order of first appearance using linear probing.
	for (i = 0; i < count; i++)
	{
		const PolygonSortKey *key = &polygonSortKeys[i];
		size_t slot = hashPolygonGroupKey(key) & mask;
		UINT32 group = polygonGroupSlots[slot];
		while (group != UINT32_MAX
			&& !equalPolygonGroupKeys(key, &polygonSortKeys[polygonSortGroups[group].representative]))
		{
			slot = (slot + 1) & mask;
			group = polygonGroupSlots[slot];
		}
		if (group == UINT32_MAX)
		{
			group = numGroups++;
			polygonGroupSlots[slot] = group;
			polygonSortGroups[group].representative = i;
			polygonSortGroups[group].count = 0;
			polygonGroupOrder[group] = group;
		}
		polygonGroupForIndex[i] = group;
		polygonSortGroups[group].count++;
	}

	// [ZE]: Turn each group's count into its starting position in the sorted array.
	qsort(polygonGroupOrder, numGroups, sizeof(*polygonGroupOrder), comparePolygonGroups);
	for (i = 0; i < numGroups; i++)
	{
		PolygonSortGroup *group = &polygonSortGroups[polygonGroupOrder[i]];
		UINT32 start = offset;
		offset += group->count;
		group->count = start;
	}

	// [ZE]: Each group's members occupy consecutive positions in ascending index order.
	for (i = 0; i < count; i++)
		indices[polygonSortGroups[polygonGroupForIndex[i]].count++] = i;
	return true;
}

// [ZE]: Fills the sort key of every polygon. With shaders, the order is shader, texture,
// brightmap, polyflags, colors and light; without, texture, polyflags and color.
// [ZE]: The texture names come from polygonNames, which the main thread filled, so this never reads a GLMipmap_t.
static void buildPolygonSortKeys(boolean shaders)
{
	int i;
	for (i = 0; i < polygonArraySize; i++)
	{
		const PolygonArrayEntry *poly = &polygonArray[i];
		PolygonSortKey *key = &polygonSortKeys[i];
		boolean keepOrder = poly->polyFlags & PF_NoTexture || poly->horizonSpecial;

		// [ZE]: Build the key from zero, then fill in only the fields that the order uses.
		memset(key, 0, sizeof *key);
		key->index = i;
		if (!shaders)
			keepOrder = keepOrder || !poly->texture;
		if (keepOrder)
		{
			// make skywalls and horizon lines first in order
			key->shader = -1;
			continue;
		}

		if (shaders)
			key->shader = poly->shader;
		// [ZE]: Ahead of the sky occluders, which are drawn first and whose depth would hide these
		if (poly->polyFlags & PF_BeforeSky)
			key->shader = -2;
		if (poly->texture)
			key->texture = polygonNames[i].texture; // there should be a opengl texture name here, usable for comparisons
		key->polyFlags = poly->polyFlags;
		key->polyColor = poly->surf.PolyColor.rgba;
		if (!shaders)
			continue;

		if (poly->brightmap)
			key->brightmap = polygonNames[i].brightmap;
		key->tintColor = poly->surf.TintColor.rgba;
		key->fadeColor = poly->surf.FadeColor.rgba;
		key->lightLevel = poly->surf.LightInfo.light_level;
		key->fadeStart = poly->surf.LightInfo.fade_start;
		key->fadeEnd = poly->surf.LightInfo.fade_end;
		key->directional = poly->surf.LightInfo.directional;
		key->lightTableId = poly->surf.LightTableId; // [ZE]: palette rendering
	}
}

// [ZE]: Binds a batch's texture and brightmap. The driver picks the texture unit from TF_BRIGHTMAP, and by now
// the flag says how the texture was last collected, which can be the other use (see HWR_GetTexture).
static void HWR_SetBatchTextures(GLMipmap_t *texture, GLMipmap_t *brightmap)
{
	if (texture)
		texture->flags &= ~TF_BRIGHTMAP;
	HWD.pfnSetTexture(texture);
	if (brightmap)
	{
		brightmap->flags |= TF_BRIGHTMAP;
		HWD.pfnSetTexture(brightmap);
	}
}

// [ZE]: The three kinds of driver calls the draw loop makes. The main thread's calls go through the hardware driver's
// table, as upstream's did. The driver thread's go straight to the driver's implementations: see VibeRant_BatchSetShader.
typedef struct
{
	void (*SetShader)(int shader);
	// The names are those of the polygon that supplies the pair (GLMipmap_t.downloaded, 0 for none). The driver
	// thread binds by name and never reads the GLMipmap_t.
	void (*SetTextures)(GLMipmap_t *texture, GLMipmap_t *brightmap, UINT32 textureName, UINT32 brightmapName);
	void (*DrawIndexedTriangles)(FSurfaceInfo *pSurf, FOutVector *pOutVerts, FUINT iNumPts, FBITFIELD PolyFlags, UINT32 *IndexArray);
} hwr_batchcalls_t;

// [ZE]: The main thread binds through HWR_SetBatchTextures, which uploads a texture that has no name yet.
static void HWR_MainSetTextures(GLMipmap_t *texture, GLMipmap_t *brightmap, UINT32 textureName, UINT32 brightmapName)
{
	(void)textureName;
	(void)brightmapName;
	HWR_SetBatchTextures(texture, brightmap);
}

#ifdef HAVE_VIBERANT
static void HWR_DriverSetShader(int shader)
{
	VibeRant_BatchSetShader(shader);
}

// [ZE]: What the queued VibeRant_SetTexture binds for a texture that has its name. A null texture binds the name 0.
static void HWR_DriverSetTextures(GLMipmap_t *texture, GLMipmap_t *brightmap, UINT32 textureName, UINT32 brightmapName)
{
	(void)texture;
	VibeRant_BatchBindTexture(textureName, false);
	if (brightmap != NULL)
		VibeRant_BatchBindTexture(brightmapName, true);
}
#endif

// [ZE]: Fills polygonNames for every polygon of polygonArray, on the main thread, where nothing else reads or writes a
// GLMipmap_t. Returns whether a polygon that is drawn with a texture or brightmap has one with no name yet, which the
// first bind would upload (and a handed-off pass cannot).
// A polygon with PF_NoTexture gets the names 0 and its pointers are not followed. Nothing uses its names (the sort
// keeps such polygons in order without them, and the draw loop zeroes them), and upstream never followed its pointers
// either: they are whatever HWR_SetCurrentTexture was given last, perhaps in an earlier frame or level, and that
// texture can have been freed since.
static boolean HWR_PrepareBatchNames(void)
{
	GLMipmap_t *lastTexture = NULL, *lastBrightmap = NULL;
	PolygonTextureNames last = {0, 0};
	boolean haveLast = false;
	boolean needsUpload = false;
	int i;
	if (polygonNamesAllocSize < polygonArrayAllocSize)
	{
		free(polygonNames);
		polygonNames = malloc(polygonArrayAllocSize * sizeof(PolygonTextureNames));
		polygonNamesAllocSize = polygonArrayAllocSize;
	}
#ifdef HAVE_VIBERANT
	// [ZE]: A pair is recorded for at most each polygon, so this is room enough.
	if (batchRolePairsAllocSize < polygonArrayAllocSize)
	{
		free(batchRolePairs);
		batchRolePairs = malloc(polygonArrayAllocSize * sizeof(BatchRolePair));
		batchRolePairsAllocSize = polygonArrayAllocSize;
	}
	batchRolePairsSize = 0;
#endif
	for (i = 0; i < polygonArraySize; i++)
	{
		const PolygonArrayEntry *poly = &polygonArray[i];
		PolygonTextureNames *names = &polygonNames[i];
		if (poly->polyFlags & PF_NoTexture)
		{
			names->texture = names->brightmap = 0;
			continue;
		}
		// The names of a pair that was just read are still its names.
		if (!haveLast || poly->texture != lastTexture || poly->brightmap != lastBrightmap)
		{
			haveLast = true;
			lastTexture = poly->texture;
			lastBrightmap = poly->brightmap;
			last.texture = poly->texture ? poly->texture->downloaded : 0;
			last.brightmap = poly->brightmap ? poly->brightmap->downloaded : 0;
#ifdef HAVE_VIBERANT
			batchRolePairs[batchRolePairsSize].texture = lastTexture;
			batchRolePairs[batchRolePairsSize].brightmap = lastBrightmap;
			batchRolePairsSize++;
#endif
		}
		*names = last;
		if ((poly->texture && !names->texture) || (poly->brightmap && !names->brightmap))
			needsUpload = true;
	}
	return needsUpload;
}

#ifdef HAVE_VIBERANT
// [ZE]: Leaves every texture and brightmap the pass binds with the TF_BRIGHTMAP flag that the draw loop would have
// left it with, and returns whether the flag left behind would depend on the order of the loop: one GLMipmap_t that is a texture
// in one polygon and a brightmap in another, or both in one. The loop sets the flag before each bind, so the last
// bind decides, and without such a mipmap every bind of it writes the same value.
// The flags are all rewritten by the loop (every polygon without PF_NoTexture has its pair bound at least once), so
// a conflict, which draws on the main thread, is not affected by what is written here.
static boolean HWR_BatchRolesConflict(void)
{
	int i;
	// [ZE]: HWR_PrepareBatchNames recorded the pairs that this loop used to find in polygonArray: it skips PF_NoTexture
	// polygons and starts a pair at each change of (texture, brightmap), as this did, so the pairs are the same, in order.
	for (i = 0; i < batchRolePairsSize; i++)
	{
		const BatchRolePair *pair = &batchRolePairs[i];
		if (pair->texture)
			pair->texture->flags &= ~TF_BRIGHTMAP;
		if (pair->brightmap)
			pair->brightmap->flags |= TF_BRIGHTMAP;
	}
	for (i = 0; i < batchRolePairsSize; i++)
	{
		const BatchRolePair *pair = &batchRolePairs[i];
		if ((pair->texture && (pair->texture->flags & TF_BRIGHTMAP))
			|| (pair->brightmap && !(pair->brightmap->flags & TF_BRIGHTMAP)))
			return true;
	}
	return false;
}
#endif

// [ZE]: Builds the sort keys of polygonArray and sorts polygonIndexArray by them. This and HWR_DrawSortedBatches
// read no GLMipmap_t, and are all that a handed-off pass runs, on the driver thread.
// Returns false, having sorted nothing, after a fatal error on the driver thread.
static boolean HWR_SortCollectedBatches(void)
{
	// [ZE]: sort polygonIndexArray by the polygons' compact keys
	if (polygonSortKeysAllocSize < polygonArrayAllocSize)
	{
		free(polygonSortKeys);
		polygonSortKeys = malloc(polygonArrayAllocSize * sizeof(PolygonSortKey));
		polygonSortKeysAllocSize = polygonArrayAllocSize;
	}
	// [ZE]: Upstream sized polygonIndexArray along with polygonArray, while polygons were collected.
	if (polygonIndexArrayAllocSize < polygonArrayAllocSize)
	{
		free(polygonIndexArray);
		polygonIndexArray = malloc(polygonArrayAllocSize * sizeof(UINT32));
		polygonIndexArrayAllocSize = polygonArrayAllocSize;
	}
	buildPolygonSortKeys(batchShaders);
	// [ZE]: Sort groups of equal keys, retaining submission order within each group.
	return sortPolygonIndices(polygonIndexArray, polygonArraySize);
	// sort order
	// 1. shader
	// 2. texture
	// 3. brightmap
	// 4. polyflags
	// 5. colors + light level
	// not sure about what order of the last 2 should be, or if it even matters
}

// This function draws the sorted geometry in batches, through the calls that it is given.
// [ZE]: The body of what upstream's HWR_RenderBatches did after sorting. It writes its counts to the batchNum
// variables, reads the shader setting and the driver as batchShaders and batchVibeRant, and takes the texture names
// from polygonNames, so it touches nothing that the game changes while the driver thread runs it.
static void HWR_DrawSortedBatches(const hwr_batchcalls_t *calls)
{
	int finalVertexWritePos = 0;// position in finalVertexArray
	int finalIndexWritePos = 0;// position in finalVertexIndexArray

	int polygonReadPos = 0;// position in polygonIndexArray

	int currentShader;
	int nextShader = 0;
	GLMipmap_t *currentTexture = NULL;
	GLMipmap_t *nextTexture = NULL;
	GLMipmap_t *currentBrightmap = NULL;
	GLMipmap_t *nextBrightmap = NULL;
	// [ZE]: The names of those pairs, as of the polygons that supplied them
	UINT32 currentTextureName;
	UINT32 nextTextureName = 0;
	UINT32 currentBrightmapName;
	UINT32 nextBrightmapName = 0;
	FBITFIELD currentPolyFlags = 0;
	FBITFIELD nextPolyFlags = 0;
	FSurfaceInfo currentSurfaceInfo;
	FSurfaceInfo nextSurfaceInfo;
	// [ZE]: Upstream's checks and the sort that came before this are in HWR_RenderBatches and HWR_SortCollectedBatches.

	nextSurfaceInfo.LightInfo.fade_end = 0;
	nextSurfaceInfo.LightInfo.fade_start = 0;
	nextSurfaceInfo.LightInfo.light_level = 0;
	nextSurfaceInfo.LightInfo.directional = false;
	// [ZE]: Palette rendering's light table is part of the surface info too.
	nextSurfaceInfo.LightTableId = 0;

	// [ZE]: init stats vars, which are the batchNum variables here
	batchNumCalls = batchNumVerts = 0;
	batchNumShaders = batchNumTextures = batchNumPolyflags = batchNumColors = 1;

	currentShader = polygonArray[polygonIndexArray[0]].shader;
	currentTexture = polygonArray[polygonIndexArray[0]].texture;
	currentBrightmap = polygonArray[polygonIndexArray[0]].brightmap;
	// [ZE]: The names of the pair that the first polygon supplies
	currentTextureName = polygonNames[polygonIndexArray[0]].texture;
	currentBrightmapName = polygonNames[polygonIndexArray[0]].brightmap;
	currentPolyFlags = polygonArray[polygonIndexArray[0]].polyFlags;
	currentSurfaceInfo = polygonArray[polygonIndexArray[0]].surf;
	// For now, will sort and track the colors. Vertex attributes could be used instead of uniforms
	// and a color array could replace the color calls.

	// set state for first batch

	// [ZE]: The shader setting captured with the pass, and the calls through the table
	if (batchShaders)
	{
		calls->SetShader(currentShader);
	}

	if (currentPolyFlags & PF_NoTexture)
	{
		// [ZE]: The names are zeroed with the pointers.
		currentTexture = currentBrightmap = NULL;
		currentTextureName = currentBrightmapName = 0;
	}
	else
	{
		// [ZE]: Bind the texture and brightmap, each with its own role.
		calls->SetTextures(currentTexture, currentBrightmap, currentTextureName, currentBrightmapName);
	}

	while (1)// note: remember handling notexture polyflag as having texture number 0 (also in comparePolygons)
	{
		int firstIndex;
		int lastIndex;

		boolean stopFlag = false;
		boolean changeState = false;
		boolean changeShader = false;
		boolean changeTexture = false;
		boolean changePolyFlags = false;
		boolean changeSurfaceInfo = false;

		// steps:
		// write vertices
		// check for changes or end, otherwise go back to writing
			// changes will affect the next vars and the change bools
			// end could set flag for stopping
		// execute draw call
		// could check ending flag here
		// change states according to next vars and change bools, updating the current vars and reseting the bools
		// reset write pos
		// repeat loop

		int index = polygonIndexArray[polygonReadPos++];
		int numVerts = polygonArray[index].numVerts;
		// before writing, check if there is enough room
		// using 'while' instead of 'if' here makes sure that there will *always* be enough room.
		// probably never will this loop run more than once though
		while (finalVertexWritePos + numVerts > finalVertexArrayAllocSize)
		{
			FOutVector* new_array;
			unsigned int* new_index_array;
			finalVertexArrayAllocSize *= 2;
			new_array = malloc(finalVertexArrayAllocSize * sizeof(FOutVector));
			memcpy(new_array, finalVertexArray, finalVertexWritePos * sizeof(FOutVector));
			free(finalVertexArray);
			finalVertexArray = new_array;
			// also increase size of index array, 3x of vertex array since
			// going from fans to triangles increases vertex count to 3x
			new_index_array = malloc(finalVertexArrayAllocSize * 3 * sizeof(UINT32));
			memcpy(new_index_array, finalVertexIndexArray, finalIndexWritePos * sizeof(UINT32));
			free(finalVertexIndexArray);
			finalVertexIndexArray = new_index_array;
		}
		// write the vertices of the polygon
		memcpy(&finalVertexArray[finalVertexWritePos], &unsortedVertexArray[polygonArray[index].vertsIndex],
			numVerts * sizeof(FOutVector));
		// write the indexes, pointing to the fan vertexes but in triangles format
		firstIndex = finalVertexWritePos;
		lastIndex = finalVertexWritePos + numVerts;
		finalVertexWritePos += 2;
		while (finalVertexWritePos < lastIndex)
		{
			finalVertexIndexArray[finalIndexWritePos++] = firstIndex;
			finalVertexIndexArray[finalIndexWritePos++] = finalVertexWritePos - 1;
			finalVertexIndexArray[finalIndexWritePos++] = finalVertexWritePos++;
		}

		if (polygonReadPos >= polygonArraySize)
		{
			stopFlag = true;
		}
		else
		{
			// check if a state change is required, set the change bools and next vars
			int nextIndex = polygonIndexArray[polygonReadPos];
			nextShader = polygonArray[nextIndex].shader;
			nextTexture = polygonArray[nextIndex].texture;
			nextBrightmap = polygonArray[nextIndex].brightmap;
			// [ZE]: The names of the next polygon's pair
			nextTextureName = polygonNames[nextIndex].texture;
			nextBrightmapName = polygonNames[nextIndex].brightmap;
			nextPolyFlags = polygonArray[nextIndex].polyFlags;
			nextSurfaceInfo = polygonArray[nextIndex].surf;
			if (nextPolyFlags & PF_NoTexture)
			{
				// [ZE]: The names are zeroed with the pointers.
				nextTexture = nextBrightmap = 0;
				nextTextureName = nextBrightmapName = 0;
			}
			// [ZE]: The shader setting captured with the pass
			if (currentShader != nextShader && batchShaders)
			{
				changeState = true;
				changeShader = true;
			}
			if (currentTexture != nextTexture || currentBrightmap != nextBrightmap)
			{
				changeState = true;
				changeTexture = true;
			}
// [ZE]: Under VibeRant, a change in a roll sprite's flag or roll data starts a new state and surface info.
#ifdef HAVE_VIBERANT
			if (batchVibeRant && (((currentPolyFlags ^ nextPolyFlags) & PF_RollSprite)
				|| ((currentPolyFlags & nextPolyFlags & PF_RollSprite)
				&& memcmp(currentSurfaceInfo.roll, nextSurfaceInfo.roll, sizeof(currentSurfaceInfo.roll)))))
				changeState = changeSurfaceInfo = true;
#endif
			if (currentPolyFlags != nextPolyFlags)
			{
				changeState = true;
				changePolyFlags = true;
			}
			// [ZE]: The shader setting captured with the pass
			if (batchShaders)
			{
				if (currentSurfaceInfo.PolyColor.rgba != nextSurfaceInfo.PolyColor.rgba ||
					currentSurfaceInfo.TintColor.rgba != nextSurfaceInfo.TintColor.rgba ||
					currentSurfaceInfo.FadeColor.rgba != nextSurfaceInfo.FadeColor.rgba ||
					currentSurfaceInfo.LightInfo.light_level != nextSurfaceInfo.LightInfo.light_level ||
					currentSurfaceInfo.LightInfo.fade_start != nextSurfaceInfo.LightInfo.fade_start ||
					currentSurfaceInfo.LightInfo.fade_end != nextSurfaceInfo.LightInfo.fade_end ||
					// [ZE]: Palette rendering's light table also splits a batch.
					currentSurfaceInfo.LightInfo.directional != nextSurfaceInfo.LightInfo.directional ||
					currentSurfaceInfo.LightTableId != nextSurfaceInfo.LightTableId)
				{
					changeState = true;
					changeSurfaceInfo = true;
				}
			}
			else
			{
				if (currentSurfaceInfo.PolyColor.rgba != nextSurfaceInfo.PolyColor.rgba)
				{
					changeState = true;
					changeSurfaceInfo = true;
				}
			}
		}

		if (changeState || stopFlag)
		{
			// [ZE]: execute draw call, through the table
			calls->DrawIndexedTriangles(&currentSurfaceInfo, finalVertexArray, finalIndexWritePos, currentPolyFlags, finalVertexIndexArray);
			// [ZE]: update stats, in the batchNum variables
			batchNumCalls++;
			batchNumVerts += finalIndexWritePos;
			// reset write positions
			finalVertexWritePos = 0;
			finalIndexWritePos = 0;
		}
		else continue;

		// if we're here then either its time to stop or time to change state
		if (stopFlag) break;

		// change state according to change bools and next vars, update current vars and reset bools
		if (changeShader)
		{
			// [ZE]: through the table
			calls->SetShader(nextShader);
			currentShader = nextShader;
			changeShader = false;

			// [ZE]: the batchNum variables
			batchNumShaders++;
		}
		if (changeTexture)
		{
			// texture should be already ready for use from calls to SetTexture during batch collection
			// [ZE]: Bind the texture and brightmap, each with its own role.
			calls->SetTextures(nextTexture, nextBrightmap, nextTextureName, nextBrightmapName);
			// [ZE]: Upstream bound the brightmap here; HWR_SetBatchTextures does that now.
			currentTexture = nextTexture;
			currentBrightmap = nextBrightmap;
			currentTextureName = nextTextureName;
			currentBrightmapName = nextBrightmapName;

			changeTexture = false;
			// [ZE]: the batchNum variables
			batchNumTextures++;
		}
		if (changePolyFlags)
		{
			currentPolyFlags = nextPolyFlags;
			changePolyFlags = false;

			// [ZE]: the batchNum variables
			batchNumPolyflags++;
		}
		if (changeSurfaceInfo)
		{
			currentSurfaceInfo = nextSurfaceInfo;
			changeSurfaceInfo = false;

			// [ZE]: the batchNum variables
			batchNumColors++;
		}
		// and that should be it?
	}
	// [ZE]: reset the arrays (set sizes to 0); upstream's HWR_RenderBatches ended here, and the draw time went to its caller
	polygonArraySize = 0;
	unsortedVertexArraySize = 0;
}

// [ZE]: The counts of the last pass drawn, as the performance statistics show them
static void HWR_CopyBatchStats(void)
{
	ps_hw_numverts = batchNumVerts;
	ps_hw_numcalls = batchNumCalls;
	ps_hw_numshaders = batchNumShaders;
	ps_hw_numtextures = batchNumTextures;
	ps_hw_numpolyflags = batchNumPolyflags;
	ps_hw_numcolors = batchNumColors;
}

#ifdef HAVE_VIBERANT
// [ZE]: What the driver thread runs for a handed-off pass: the sort and the draw loop in one step
static void HWR_RunBatchesOnDriverThread(void)
{
	hwr_batchcalls_t calls;
	calls.SetShader = HWR_DriverSetShader;
	calls.SetTextures = HWR_DriverSetTextures;
	calls.DrawIndexedTriangles = VibeRant_BatchDrawIndexedTriangles;
	if (HWR_SortCollectedBatches())
		HWR_DrawSortedBatches(&calls);
}
#endif

// [ZE]: Copies the counts of a handed-off pass to the statistics, once the driver thread has finished it. Call on the
// main thread just before the statistics are read; until the pass is done they keep their previous values.
void HWR_CollectBatchStats(void)
{
#ifdef HAVE_VIBERANT
	if (batchStatsPending && VibeRant_BatchesDone())
	{
		batchStatsPending = false;
		HWR_CopyBatchStats();
	}
#endif
}

// This function organizes the geometry collected by HWR_ProcessPolygon calls into batches and uses
// the rendering backend to draw them.
// [ZE]: Under VibeRant with the driver thread, the sorting and the drawing run on the driver thread, in order with
// its other commands, when the pass binds only textures that are already uploaded and none of them is both a texture
// and a brightmap in it (the flag such a texture is left with depends on the sorted order). Otherwise it draws here,
// as upstream did.
void HWR_RenderBatches(void)
{
	hwr_batchcalls_t calls;
	boolean needsUpload;
	precise_t start;

	if (!currently_batching)
		I_Error("HWR_RenderBatches called without starting batching");

	currently_batching = false;// no longer collecting batches
	if (!collectPolygonArraySize)
	{
		ps_hw_numpolys = ps_hw_numcalls = ps_hw_numshaders = ps_hw_numtextures = ps_hw_numpolyflags = ps_hw_numcolors = 0;
#ifdef HAVE_VIBERANT
		batchStatsPending = false;
#endif
		return;// nothing to draw
	}

	// [ZE]: The draw family belongs to the main thread again once the previous pass is done.
#ifdef HAVE_VIBERANT
	if (HWR_VibeRant())
		VibeRant_WaitBatches();
	batchStatsPending = false;
#endif
	{
		PolygonArrayEntry *polygons = polygonArray;
		int polygonsAllocSize = polygonArrayAllocSize;
		FOutVector *vertices = unsortedVertexArray;
		int verticesAllocSize = unsortedVertexArrayAllocSize;

		polygonArray = collectPolygonArray;
		polygonArraySize = collectPolygonArraySize;
		polygonArrayAllocSize = collectPolygonArrayAllocSize;
		unsortedVertexArray = collectVertexArray;
		unsortedVertexArraySize = collectVertexArraySize;
		unsortedVertexArrayAllocSize = collectVertexArrayAllocSize;

		collectPolygonArray = polygons;
		collectPolygonArraySize = 0;
		collectPolygonArrayAllocSize = polygonsAllocSize;
		collectVertexArray = vertices;
		collectVertexArraySize = 0;
		collectVertexArrayAllocSize = verticesAllocSize;
	}

	// init stats vars
	ps_hw_numpolys = polygonArraySize;
	batchShaders = cv_glshaders.value && gl_shadersavailable;
#ifdef HAVE_VIBERANT
	batchVibeRant = HWR_VibeRant();
#endif

	// [ZE]: Read the texture names while nothing else can change them.
	start = I_GetPreciseTime();
	needsUpload = HWR_PrepareBatchNames();

#ifdef HAVE_VIBERANT
	if (HWR_VibeRant() && VibeRant_CanRunBatches())
	{
		if (needsUpload)
			VibeRant_NoteMainBatches(VIBERANT_MAINBATCH_UPLOAD);
		else if (HWR_BatchRolesConflict())
			VibeRant_NoteMainBatches(VIBERANT_MAINBATCH_BRIGHTMAP);
		else
		{
			// [ZE]: With these walks, the main thread's share is the texture names and flags. The sort and the
			// drawing, which the batch sort and render times used to hold, are the driver thread's.
			ps_hw_batchsorttime = I_GetPreciseTime() - start;
			ps_hw_batchdrawtime = I_GetPreciseTime();
			if (VibeRant_RunBatches(HWR_RunBatchesOnDriverThread))
			{
				batchStatsPending = true;
				ps_hw_batchdrawtime = I_GetPreciseTime() - ps_hw_batchdrawtime;
				return;
			}
		}
	}
#else
	(void)needsUpload;
#endif

	calls.SetShader = HWD.pfnSetShader;
	calls.SetTextures = HWR_MainSetTextures;
	calls.DrawIndexedTriangles = HWD.pfnDrawIndexedTriangles;
	// [ZE]: On the main thread a fatal error in the sort does not return.
	HWR_SortCollectedBatches();
	ps_hw_batchsorttime = I_GetPreciseTime() - start;

	ps_hw_batchdrawtime = I_GetPreciseTime();
	HWR_DrawSortedBatches(&calls);
	HWR_CopyBatchStats();
	ps_hw_batchdrawtime = I_GetPreciseTime() - ps_hw_batchdrawtime;
}


#endif // HWRENDER
