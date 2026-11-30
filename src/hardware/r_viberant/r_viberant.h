// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// Copyright (C) 2025 by Kart Krew.
//
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file r_viberant.h
/// \brief The VibeRant driver: the hardware renderer's driver, written against the Direct3D 12 interfaces and run on Direct3D 12, Vulkan, or Metal

#ifndef __R_VIBERANT_H__
#define __R_VIBERANT_H__

#include "../../doomtype.h"
#include "../hw_defs.h"

#ifdef __cplusplus
extern "C" {
#endif

// Test hook: cumulative capture counts, unaffected by perf logging.
void VibeRant_GetCaptureCountsForTest(UINT64 *fogCopies, UINT64 *waterCopies, UINT64 *waterRoundTrips);
void VibeRant_GetReuseCountsForTest(UINT64 *placed, UINT64 *blocks, UINT64 *srvs);
// Test hook: cumulative texture creations by storage: shared heap blocks, heaps of their own, committed.
void VibeRant_GetTextureStorageCountsForTest(UINT64 *placed, UINT64 *dedicated, UINT64 *committed);
// Test hook: queries an existing placed texture's block and the device's current allocation info.
boolean VibeRant_GetTexturePlacementForTest(UINT32 id, UINT32 *heap, UINT64 *offset,
	UINT64 *blockBytes, UINT64 *reportedBytes, UINT64 *alignment);
// Test hook: atlas pages that currently have a resource.
UINT32 VibeRant_GetAtlasPagesForTest(void);
// Test hook: set before initialization; zero keeps the production ring size.
void VibeRant_SetRingBytesForTest(size_t vertex, size_t index, size_t constant);
// Runs palette rendering's last step and reads its result like ReadRect reads the screen; nothing is read without it
void VibeRant_ReadPaletteRectForTest(INT32 x, INT32 y, INT32 width, INT32 height, INT32 dst_stride, UINT16 *dst_data);
// Runs the last steps before the present (palette rendering's, then the screen effect's) and reads the frame they hand to
// it like ReadRect reads the screen
void VibeRant_ReadPresentedRectForTest(INT32 x, INT32 y, INT32 width, INT32 height, INT32 dst_stride, UINT16 *dst_data);
// Puts that frame where Present_Frame would, on a screenWidth by screenHeight target filled with another color first, for
// the Screen Scaling mode (0 Fit, 1 Integer, 2 1:1), and reads a rectangle of the target (y up from its bottom). Returns
// false, reading nothing, for Fit or a frame the mode doesn't fit, which the system scales instead.
boolean VibeRant_ReadPlacedRectForTest(INT32 mode, INT32 screenWidth, INT32 screenHeight, INT32 x, INT32 y, INT32 width,
	INT32 height, INT32 dst_stride, UINT16 *dst_data);
// The same for Fit as a desktop swap chain shows it: the frame in screen_scaling::FitRect's rectangle of the target, scaled
// with linear filtering. Returns false, reading nothing, for a size that is not positive.
boolean VibeRant_ReadFitRectForTest(INT32 screenWidth, INT32 screenHeight, INT32 x, INT32 y, INT32 width, INT32 height,
	INT32 dst_stride, UINT16 *dst_data);

// Which backend the driver starts on, where the build has both: Vulkan (VibeRant Vulkan) or Direct3D 12 itself. validation
// turns on the backend's debugging layer (Vulkan's validation layers, or Direct3D 12's debug layer, whose errors go to the
// log). software picks a software device, WARP or lavapipe, over the GPU, for machines without one. Call before the driver
// is first started; later calls change nothing.
void VibeRant_SelectBackend(boolean vulkan, boolean validation, boolean software);
void *VibeRant_GetDriverFunction(const char *name);
boolean VibeRant_Surface(INT32 w, INT32 h);
void VibeRant_FinishUpdate(INT32 waitvbl);
boolean VibeRant_TakeTextureFlushRequest(void);

// Surface-probe console command: a request starts a probe at the next Begin
boolean VibeRant_RequestSurfaceProbe(INT32 x, INT32 y);
boolean VibeRant_BeginSurfaceProbe(void);
void VibeRant_EndSurfaceProbe(void);
void VibeRant_SurfaceProbeSource(const char *kind, INT32 source);
void VibeRant_SurfaceProbeTexture(const char *name);

void VibeRant_SetPortalPlane(const float *worldPlane);
void VibeRant_SetPortalStencil(INT32 level);
boolean VibeRant_PortalsSupported(void);
boolean VibeRant_DrawPortalAperture(const FOutVector *vertices, INT32 level, boolean restore);
void VibeRant_ResetPortalDepth(INT32 level);
void VibeRant_FillVoid(void);

// The hardware renderer's batch stage on the driver thread (hw_batching.c). Where the driver thread runs commands, a pass
// that sorts and draws the collected batches is one command in its queue, so it runs after every earlier command and before
// every later one, and the main thread goes on with the game meanwhile.
// Whether the driver thread would take a pass: false without it, during a surface probe, and at startup.
boolean VibeRant_CanRunBatches(void);
// Queues run() for the driver thread and returns true, or returns false, queuing nothing, when the driver thread would not
// take it; the caller then does the work itself. Only one pass is outstanding at a time: call VibeRant_WaitBatches before
// the data run() reads is changed.
boolean VibeRant_RunBatches(void (*run)(void));
// Waits until the pass queued last has run. Does nothing without one.
void VibeRant_WaitBatches(void);
// Whether the pass queued last has run: true without one.
boolean VibeRant_BatchesDone(void);
// Counts a pass that was drawn on the main thread for this reason, for the driver thread's perf line. Without the driver
// thread nothing is counted.
enum
{
	VIBERANT_MAINBATCH_UPLOAD, // a texture or brightmap had no name yet, so the first bind uploads it
	VIBERANT_MAINBATCH_BRIGHTMAP // a texture is also a brightmap in the pass, so the order of the binds matters
};
void VibeRant_NoteMainBatches(INT32 reason);
// For run() only, on the driver thread. They do what the driver thread does for a queued VibeRant_SetShader, a queued
// VibeRant_SetTexture of a texture that has its name (bound by name, brightmap or not), and a queued
// VibeRant_DrawIndexedTriangles, with the effects setting as of the VibeRant_RunBatches call.
void VibeRant_BatchSetShader(int shader);
void VibeRant_BatchBindTexture(UINT32 name, boolean brightmap);
void VibeRant_BatchDrawIndexedTriangles(FSurfaceInfo *surface, FOutVector *vertices, FUINT count, FBITFIELD flags, UINT32 *indices);
// Reports a fatal error from run(), which the main thread raises as it would a driver thread's own.
void VibeRant_BatchFatal(const char *message);

boolean VibeRant_ApplyFadeMap(const UINT8 *table, size_t size, UINT32 tableId, UINT8 strength);
void VibeRant_GetPresentTrace(INT32 *copied, INT32 *shown, UINT32 *copyframe, UINT32 *showframe);
// The Xbox build's `UWP frame:` trace reads the present trace without making the main thread wait for the driver thread.
// VibeRant_QueuePresentTrace queues the read after every command queued so far, so the driver thread runs it where the
// main thread's VibeRant_GetPresentTrace would have waited, and keeps what it read. It returns false, reading nothing,
// when there is no driver thread to run it (or VIBERANT_PRESENT_TRACES reads are already waiting to be taken), and the
// caller then calls VibeRant_GetPresentTrace. VibeRant_TakePresentTrace hands over the oldest read the driver thread has
// finished, or returns false if it hasn't finished one. VibeRant_WaitPresentTraces waits until it has finished all it was
// given, and VibeRant_ForgetPresentTraces drops reads that will never finish (a driver thread abandoned after a hang).
#define VIBERANT_PRESENT_TRACES 16
boolean VibeRant_QueuePresentTrace(void);
boolean VibeRant_TakePresentTrace(INT32 *copied, INT32 *shown, UINT32 *copyframe, UINT32 *showframe);
void VibeRant_WaitPresentTraces(void);
void VibeRant_ForgetPresentTraces(void);
void VibeRant_LogPerf(double seconds);
boolean VibeRant_CanRollSprite(void);

// Gives the window back to ANGLE if the driver's swap chain has it, for the Software renderer; no context is made
// current. The driver takes the window again when VibeRant D3D starts.
void VibeRant_ReleaseWindow(void);

// Waits for the GPU, then releases the swap chain and the device
void VibeRant_Shutdown(void);

// Worker logging skips game- and window-owned output.
boolean VibeRant_OnDriverThread(void);
// Only true after a shutdown timeout. The process must leave live graphics objects alone.
boolean VibeRant_DriverAbandoned(void);

// Test hooks. Zero ring bytes keeps the production capacity. Pass -1 to use the cvar.
void VibeRant_SetDriverThreadForTest(INT32 enabled, size_t bytes);
void VibeRant_GetDriverThreadCountsForTest(UINT64 *readbacks, UINT64 *syncs, UINT64 *wraps, UINT64 *peakPresents);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
