# VibeRant driver thread

VibeRant D3D can record and present frames on a second CPU thread while the
game builds the next frame. It is always on. For troubleshooting, the console
command `gr_driverthread Off` (or `On`) switches it at the next
`FinishUpdate`, on Xbox and Windows desktop. The game doesn't save it, so every
launch starts with the thread on. Vulkan and Metal call the
driver on the main thread, where their presenters can use SDL.

## Command order and ownership

The main thread publishes commands to a 16 MiB byte ring. Each record starts on
a 16-byte boundary and carries its size and dispatch function. A padding record
wraps the queue. The producer waits if it runs out of room, and a single record
too large for the ring runs synchronously. Release and acquire operations
publish both the records and the space the worker has finished using. The
worker spins briefly when idle, then waits on a condition variable. Publishers
notify only when a waiter is armed. On Xbox the worker keeps looking for the
next command for 2 ms before it waits, unless it has just presented a frame:
sprites and models reach the queue one at a time, and waking the worker for
each cost the main thread a system call. While it looks, it keeps reading the
queue's position, so it relies on running in the main thread's L2 cache, where
the driver thread is kept on Xbox. The perf line counts the commands per frame
that found the worker asleep; one wake-up can take several, since each command
queued before the worker runs again signals it again.

A synchronous call waits for all published commands, then calls the same
driver implementation on the main thread. The worker can run no more driver
code until the main thread publishes another command. Only the main thread
calls the proxies. The driver functions themselves call other implementations
directly.

| Entry points | Execution with threading on |
| --- | --- |
| `DrawPolygon`, `DrawIndexedTriangles`, `Draw2DLine`, `ClearBuffer`, `SetTransform`, `SetPortalPlane`, `SetScreenPalette` | Queued with copies of pointed-to arguments. Indexed draws copy through the highest referenced index. |
| `DrawModel` | Queued with copied transform and surface, and with the scale of the model's texture coordinates and whether its VBOs match that scale, both read when the draw is queued. The worker applies the scale to the model's original coordinates, so the engine rewrites a sprite-textured model's coordinates without draining. Loaded models stay allocated, and VBO creation is synchronous. |
| `RenderSkyDome` | Copies the sky descriptor and loops for a draw from the existing GPU buffer. Rebuilds are synchronous because they read the source vertices and update the caller's descriptor. A queued draw without a GPU buffer or source data skips the draw and logs once. |
| `SetTexture`, `UpdateTexture` | `SetTexture` binds a copied name and brightmap flag, or unbinds for null. An upload of a texture without a name, and an `UpdateTexture`, are queued with a copy of the texture's format, flags, size, and pixels; see below. `DeleteTexture` and `ClearMipMapCache` are synchronous. |
| `SetSpecialState` | Water surface, model lighting, and palette rendering queue. A changed shader option, texture filter, atlas, or anisotropy setting is synchronous. The last shader option is cached to skip redundant calls. |
| `SetBlend`, `GClipRect`, `SetShader`, `UnSetShader`, `SetShaderInfo`, `MakeScreenTexture`, `MakeScreenFinalTexture`, `DrawScreenFinalTexture`, `PostImgRedraw` | Queued. The post-image shader samples per pixel, so it needs only the copied time and effect type. |
| `SetPortalStencil`, `ResetPortalDepth`, `FillVoid`, `DrawPortalAperture` | Queued, with copied aperture vertices. An aperture reports accepted. GPU failures can still prevent a draw. |
| `PortalsSupported`, `CanRollSprite`, `TakeTextureFlushRequest` | Portal support synchronizes until the driver has preflighted the pipelines, then uses the cached answer. Roll eligibility reads shader validity, the shader option, and filters, all written synchronously. A clear atomic flush request returns immediately, and a pending request synchronizes. |
| `RunBatches`, `WaitBatches`, `BatchesDone`, `CanRunBatches`, `NoteMainBatches`, and the `Batch` calls | The hardware renderer's batch stage. `RunBatches` queues one record that sorts and draws a view's collected polygons on the worker, which makes the `Batch` calls inside it. The others only read or count the main thread's own bookkeeping; `WaitBatches` waits for the record to run. See [The batch stage](#the-batch-stage). |
| `FinishUpdate`, `LogPerf` | Queued with snapshots. Window work and effect source loading can make the frame synchronous. |
| `Init`, `Surface`, `SelectBackend`, `ReleaseWindow`, `Shutdown`, `GetPresentTrace` | Synchronous. Release and shutdown stop the worker before touching the window. `Surface` keeps its nested startup calls on the main thread. |
| `ReadRect`, `GetTextureUsed`, `CreateModelVBOs`, `CompileShaders`, `CleanShaders`, `LoadCustomShader`, `SetPalette`, `SetPaletteLookup`, `CreateLightTable`, `UpdateLightTable`, `ClearLightTables`, `ApplyFadeMap` | Synchronous. |
| `FlushScreenTextures`, `StartScreenWipe`, `EndScreenWipe`, `DoScreenWipe`, `DrawIntermissionBG`, surface probes, and test hooks | Synchronous when a probe starts or ends. From a successful `BeginSurfaceProbe` to `EndSurfaceProbe`, draws and state changes also run directly. Inactive probe hooks return immediately, including the source and texture labels called for individual draws. |

## Game symbols and thread boundaries

The game's mutable inputs are either read on the main thread and copied into
commands or accessed by synchronous calls. The lists below come from
`nm --undefined-only` on the Linux driver objects and inspection of both
D3D presenters, the D3D paths in the device core, and the UWP perf call.

| Game symbols | Access |
| --- | --- |
| `cv_reducevfx` | Copied into `DrawPolygon`, `DrawIndexedTriangles`, `SetShader`, and `RunBatches` for the water shader and refraction decisions. |
| `cv_glshaders`, `gl_shadersavailable`, `HWR_VibeRant()` | Read by the main thread when it prepares a batch pass, and kept with the pass as two booleans. The sort and the draw loop read those, not the globals. |
| `leveltime`, `postimgtype`, `viewcontext` | The main thread selects the current view's post-image type and captures time and type in `PostImgRedraw`. |
| `cv_scr_effect` | Captured for each frame and perf sample. Synchronous test readbacks use the current value. |
| `hwr_roll_cpu`, `hwr_roll_geometry`, `hwr_roll_shader`, `HWR_UWPTakeLazyModelLoads` | Taken and reset on the main thread before it queues a perf sample. |
| `cv_grdriverthread` | Read only by the main thread at the frame boundary. |
| `F_WipeIsToBlack`, `F_WipeIsToInvert`, `F_WipeIsToWhite`, `g_wipeencorewiggle`, `g_wipeframe`, `g_wipemode`, `g_wipereverse`, `g_wipetype`, `W_CheckNumForName`, `W_LumpLength`, `W_ReadLump` | Used by synchronous wipe calls. |
| `W_ReadShader`, `TranslateScreenEffect`, `TranslateLegacyShader` | Run during synchronous effect loading or add-on shader compilation. A worker frame can only use previously built effects. |
| `glanisotropicmode_cons_t`, `HWR_Startup` | Updated or called from synchronous `Surface`. |
| `pMasterPalette` | Read in synchronous `SetPaletteLookup`. The final palette pass uses the driver's own uploaded textures. |
| `finesine` | Read-only lookup table. |
| `I_GetPreciseTime`, `I_GetPrecisePrecision`, `I_OutputMsg`, `I_Error` | The timers use SDL's performance counter. Logging can write from either thread, with the log stream kept open until the worker stops. Worker logs skip TTF and the interactive terminal cursor. The Xbox logging timer is atomic and excludes worker time. Only the main thread calls `I_Error`. |
| `vid`, `cv_scr_scaling`, `uwp_GetScreenSize`, `UWPTraceFrameId`, `window`, presenter SDL/ANGLE calls | The main thread measures the layout and captures the trace ID. Window lookup, take, and release use SDL and ANGLE on the main thread. |
| `I_UWPProfileDriverThread` | Registers the worker with the sampler using a locked thread handle. The sampler resumes the main thread before sampling the worker. |
| `I_UWPKeepDriverThreadOffSystemCache` | Called by the worker as it starts, on its own thread. It keeps the worker on the main thread's processors, so the queue's cache lines stay in one L2 cache. |

Queued texture binding never dereferences a `GLMipmap_t`.

**Queued texture uploads.** The game puts a texture's data back in its cache the moment `SetTexture` returns, and changes
the `GLMipmap_t` when it likes, so a queued upload carries a copy of what the synchronous one read: the format, flags,
width, height, and the pixels (`width * height` times 1, 2, or 4 bytes, by format), in the command. The worker converts
the copy with the same code as before, on a `GLMipmap_t` of its own, so it never reads or writes the game's. It keeps the
game's pointer only as the key `ClearMipMapCache` clears the name through, and a flush is synchronous, as is
`DeleteTexture`, so every queued upload has run before either reads it. Two things the synchronous upload gave the game's
`GLMipmap_t` are given by the main thread, when it queues: the name (`downloaded`) and `TF_TRANSPARENT` for a chromakeyed
palette texture with a hole (the game builds walls from the flag right after the upload). The main thread reserves the name
from the counter the worker's own names come from (`TextureNames` in `texture_upload.h`), so the two never give one name
twice, and a draw can bind it before the worker has made the texture: the bind comes after the upload in the queue. An
`UpdateTexture` of a texture that has a name keeps it, and creates the texture under it if the worker has none. Once the
counter has been through all 4,294,967,294 names, which would take years of uploading, the main thread uploads
synchronously, since a name must then be checked against the textures that exist. A synchronous upload also covers a texture
of a format the driver doesn't convert, and pixels larger than a quarter of the queue (a 1024x1024 texture is 4 MB, the most it
takes in the 16 MB queue). The palette a palette texture is converted with, the texture filter, the atlas, and anisotropy are
changed only in synchronous calls, so they are what they were when the game asked. The perf line counts the uploads queued
per second and their bytes, and the `texture uploads` syncs left are the ones above.
The worker can set an atomic texture-flush request. Shader eligibility and
render-target dimensions only change in synchronous calls. The placement
fallback flag is atomic because a worker present can change the next frame's
layout. Model geometry stays allocated. Queued model draws read a model's
original UVs, which never change, and not the adjusted copy the main thread
rewrites. Render statistics are read and reset in command order.

## The batch stage

With batching on, the hardware renderer collects each view's polygons, and `HWR_RenderBatches` sorts them by shader,
texture, brightmap, flags, colors, and light, gathers their vertices, and sends each batch to the driver. On an Xbox One
X that was 9% of the 3D view on the main thread, about 0.8 ms per frame in 16-racer Joypolis races, while the driver
thread was busy only 4 to 5 ms of a 24 ms frame. With the driver thread, the main thread now hands the collected
polygons to the worker as one record (`VibeRant_RunBatches`), and the worker sorts them and makes the calls itself.
The record runs after every earlier command and before every later one. Its calls are the ones the main thread would
have queued, in the same order with the same arguments: `VibeRant_BatchSetShader` is what a queued `SetShader` runs,
`VibeRant_BatchBindTexture` is what a queued `SetTexture` of a texture that has its name runs, and
`VibeRant_BatchDrawIndexedTriangles` is what a queued `DrawIndexedTriangles` runs. The effects setting is read when the
pass is handed off, which is the value the main thread would have copied into each call, since nothing changes it
while the renderer draws a view.

**One thread at a time.** The renderer keeps two sets of polygon and vertex arrays. The game collects into one while
the other holds the polygons that a pass sorts and draws, and `HWR_RenderBatches` swaps them. The arrays being drawn, the
texture names read for them, and the sort's scratch space belong to the worker while a pass runs, and to the main thread
otherwise. `HWR_RenderBatches` therefore waits for the previous pass (`VibeRant_WaitBatches`) before it swaps, which in
practice has finished long ago, since a whole walk of the level lies between two passes. At most one pass is queued at a
time. The pass reads no `GLMipmap_t`: the main thread reads each polygon's texture and brightmap names (`downloaded`)
into an array first, and the sort and the draw loop use those names and compare the texture pointers without
dereferencing them. A polygon drawn without a texture (`PF_NoTexture`) gets no names, and its pointers are not
followed, as before: they are whatever texture was selected last, which the game can have freed since.

**When the main thread draws instead.** A pass is handed off only when it makes no upload and no synchronous call, so
that its commands are the ones the main thread would have queued. There are two cases where it draws on the main thread,
as before:

- A texture or brightmap of a polygon that is drawn with a texture has no name yet, so binding it uploads it.
- One `GLMipmap_t` is a texture in one polygon and a brightmap in another, or both in one. The driver picks the texture
  unit from `TF_BRIGHTMAP`, which the draw loop writes before each bind, so each bind is right in any order, but the flag
  such a mipmap is left with (which later binds outside the loop read) depends on the sorted order. Before
  it hands a pass off, the main thread writes the flags that the loop would leave behind and checks that no mipmap has
  both roles. If one has, the loop, which rewrites every flag, runs on the main thread as before.

The perf line counts these passes by reason.

**Statistics.** The performance statistics' batch sort time is the main thread's time to read the names and write the
flags, and the batch render time is its time to queue the record, so with a handed-off pass they no longer hold the sort
and the drawing; the worker's busy time does. The counts of the pass (vertices, draw calls, shaders, textures, polygon
flags, and colors) are copied to the statistics by `HWR_CollectBatchStats`, which the statistics screen and the Xbox
perf log call just before they read them. A pass that has not finished by then leaves the previous values for that
frame.

**Errors.** The sort's fatal errors (a table too large to allocate) are raised through the worker's error path, which
the main thread raises as it does the worker's other errors, and the pass draws nothing.

## Present, pacing, and errors

Before publishing a present for frame N, the main thread waits for the worker
to finish the present for frame N−1. It can queue frame N's draws while the prior
present runs. The main thread measures the current window or screen, chooses
the layout, and records the scaling and trace information. A window take,
swap-chain resize, or desktop child-window resize makes that frame synchronous.
On desktop the wait dispatches sent window messages so DXGI can complete a
present while SDL's main thread is waiting. It leaves queued input for SDL.

The first frame that would load an effect from the WAD runs synchronously.
Later frames use the cached result, including a failed build. A worker frame
runs palette postprocessing, the chosen effect, placement, submission, and
present using the snapshot and the driver's resources.

After a worker fatal, the queue drops pending commands and the next proxy call
raises the error on the main thread. Shutdown gives the worker two seconds to
drain. On a timeout, it logs the failure and leaves the live graphics objects
for process teardown so shutdown cannot destroy resources under a stuck call.

## Measurements and coverage

The `VibeRant perf: driver thread:` line reports worker command time, main
thread waiting for the previous present and for queue space, bytes queued per
frame, and drain counts and wait time by reason, and, at the end of the line, the batch passes per frame the worker drew, those the
main thread drew with the count by reason, and the waits for a pass with their total time. Worker time includes the
sorting and drawing of batch passes and waits in the present, and excludes idle queue waits. On Xbox the sampling profiler
records the worker during play under **VibeRant D3D: driver thread**.
`uwp/tools/profile-report.py` lists that phase separately from main-thread samples.

The WARP harness runs the pixel scenes both ways and checks copied inputs,
queue wrap, present pacing, and synchronization counts. Its headless presenter
exercises GPU submission, and a separate Windows executable checks desktop
window presentation. Xbox behavior, real-GPU timing, and performance gains
require hardware measurements.
