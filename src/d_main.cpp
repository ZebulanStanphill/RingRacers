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
/// \file  d_main.c
/// \brief SRB2 main program
///
///        SRB2 main program (D_SRB2Main) and game loop (D_SRB2Loop),
///        plus functions to parse command line parameters, configure game
///        parameters, and call the startup functions.

#include <tracy/tracy/Tracy.hpp>

#if (defined (__unix__) && !defined (MSDOS)) || defined(__APPLE__) || defined (UNIXCOMMON)
#include <sys/stat.h>
#include <sys/types.h>
#endif

#ifdef __GNUC__
#include <unistd.h> // for getcwd
#endif

#ifdef _WIN32
#include <direct.h>
#include <malloc.h>
#endif

#include <time.h>
// [UWP]: Standard headers for the formatting and math in the frame trace.
#ifdef _UWP
#include <cstdarg>
#include <cmath>
#endif

#include "doomdef.h"
// [ZE]: Include the fork version, which the title screen, the version command, and the log show.
#include "fork_version.h"
#ifdef _UWP
#include "sdl/i_uwptrace.h"
#include "i_uwpdata.h"
#endif
#include "am_map.h"
#include "console.h"
// [ZE]: Include frame capture mode, which draws and saves frames for comparing renderers.
#include "d_framecapture.h"
#include "d_net.h"
#include "f_finale.h"
#include "g_game.h"
#include "hu_stuff.h"
#include "i_joy.h"
#include "i_sound.h"
#include "i_system.h"
#include "i_time.h"
// [UWP]: Include the schedule that paces the frame cap.
#ifdef _UWP
#include "d_frame_schedule.h"
#endif
#include "i_threads.h"
#include "i_video.h"
#include "m_argv.h"
#include "k_menu.h"
#include "m_misc.h"
#include "p_setup.h"
#include "p_saveg.h"
#include "r_main.h"
#include "r_local.h"
#include "s_sound.h"
#include "st_stuff.h"
#include "v_video.h"
#include "w_wad.h"
// [UWP]: Include the cache of lump headers read at startup.
#ifdef _UWP
#include "w_uwpheadercache.h"
#endif
#include "z_zone.h"
#include "d_main.h"
#include "d_netfil.h"
#include "m_cheat.h"
#include "y_inter.h"
#include "p_local.h" // chasecam
#include "m_misc.h" // screenshot functionality
#include "deh_tables.h" // Dehacked list test
#include "m_cond.h" // condition initialization
#include "fastcmp.h"
#include "r_fps.h" // Frame interpolation/uncapped
#include "keys.h"
#include "g_input.h" // tutorial mode control scheming
#include "m_perfstats.h"
#include "m_bench.h" // [ZE]: The replay benchmark
#include "core/memory.h"

#include "monocypher/monocypher.h"
#include "stun.h"

// SRB2Kart
#include "k_grandprix.h"
#include "doomstat.h"
#include "m_random.h" // P_ClearRandom
#include "k_specialstage.h"
#include "acs/interface.h"
#include "k_podium.h"
#include "k_vote.h"
#include "k_serverstats.h"
#include "music.h"
#include "k_dialogue.h"
#include "k_bans.h"
#include "k_credits.h"
#include "r_debug.hpp"
#include "k_director.h"
#include "m_pw.h"

#ifdef HWRENDER
#include "hardware/hw_main.h" // 3D View Rendering
// [ZE]: Include the hardware driver interface and VibeRant's headers, so the renderer's behavior is decided at run time.
#include "hardware/hw_driver.h"
#ifdef HAVE_VIBERANT
#include "hardware/hw_glob.h"
#include "hardware/r_viberant/r_viberant.h"
#endif
#endif

#include "lua_script.h"

#include "lua_profile.h"

extern "C" consvar_t cv_lua_profile, cv_menuframeskip;

/* Manually defined asset hashes
 */
 
#define ASSET_HASH_BIOS_PK3						"36201c4690256d133dff7d3879436dff"
#define ASSET_HASH_SCRIPTS_PK3					"56be3c47192870c3265f19cf024e860e"
#define ASSET_HASH_GFX_PK3						"76c824a221bd4745e002a8b7d0520621"
#define ASSET_HASH_TEXTURES_GENERAL_PK3			"4f3d2665bb6d734df320e9c34fe9bdcb"
#define ASSET_HASH_TEXTURES_SEGAZONES_PK3		"05ecca580606e4e631b3149570a7ff78"
#define ASSET_HASH_TEXTURES_ORIGINALZONES_PK3	"d78b0c80f5128f1ae83b6d7d1058eac8"
#define ASSET_HASH_CHARS_PK3					"5c8c34c5623acf984e3f654da4509126"
#define ASSET_HASH_FOLLOWERS_PK3				"4b61428e5f2ec806de398de8a5fba5f0"
#define ASSET_HASH_MAPS_PK3						"97ded03bb428f32e55fbf1df7b1dd6e9"
#define ASSET_HASH_UNLOCKS_PK3					"a4de35ba9f83829ced44dfc1316ba33e"
#define ASSET_HASH_STAFFGHOSTS_PK3				"54078aba0e42bfee54640a94c295dd65"
#define ASSET_HASH_SHADERS_PK3					"bc0b47744d457956db2ee9ea00f59eff"
#ifdef USE_PATCH_FILE
#define ASSET_HASH_PATCH_PK3					"00000000000000000000000000000000"
#endif

// Version numbers for netplay :upside_down_face:
int    VERSION;
int SUBVERSION;

UINT8 comprevision_abbrev_bin[GIT_SHA_ABBREV];

#ifdef HAVE_DISCORDRPC
#include "discord.h"
#endif

// platform independant focus loss
UINT8 window_notinfocus = false;
INT32 window_x;
INT32 window_y;

//
// DEMO LOOP
//
static size_t num_startupiwads = 0;
static initmultiplefilesentry_t startupiwads[MAX_WADFILES];
static size_t num_startuppwads = 0;
static initmultiplefilesentry_t startuppwads[MAX_WADFILES];

boolean devparm = false; // started game with -devparm

boolean g_singletics = false; // timedemo
boolean lastdraw = false;

tic_t g_fast_forward = 0;
tic_t g_fast_forward_clock_stop = INFTICS;

postimg_t postimgtype[MAXSPLITSCREENPLAYERS];
boolean postimgmirror[MAXSPLITSCREENPLAYERS]; // [ZE]: Mirror independently of water, heat and gravity flip.
INT32 postimgparam[MAXSPLITSCREENPLAYERS];

// These variables are in effect
// whether the respective sound system is disabled
// or they're init'ed, but the player just toggled them

boolean sound_disabled = false;
boolean digital_disabled = false;
boolean g_voice_disabled = false;

#ifdef DEBUGFILE
INT32 debugload = 0;
#endif

UINT16 numskincolors = SKINCOLOR_FIRSTFREESLOT;
menucolor_t *menucolorhead, *menucolortail;

char savegamename[256];
char gpbackup[256];

char srb2home[256] = ".";
char srb2path[256] = ".";
boolean usehome = true;
const char *pandf = "%s" PATHSEP "%s";
const char *spandf = "%s" PATHSEP "%s" PATHSEP "%s"; // subdirs wooo
char addonsdir[MAX_WADPATH];
char downloaddir[sizeof addonsdir + sizeof DOWNLOADDIR_PART] = "DOWNLOAD";

//
// EVENT HANDLING
//
// Events are asynchronous inputs generally generated by the game user.
// Events can be discarded if no responder claims them
// referenced from i_system.c for I_GetKey()

event_t events[MAXEVENTS];
INT32 eventhead, eventtail;

boolean dedicated = false;

//
// D_PostEvent
// Called by the I/O functions when input is detected
//
void D_PostEvent(const event_t *ev)
{
	// [ZE]: A full queue used to wrap around, which lost everything in it. Startup opens pads early and polls them
	// all through the loading screen while nothing reads the queue, so stick movement there could push out the pad's
	// own added event, and its input was then ignored for the whole session. Drop the oldest event instead, after
	// the device bookkeeping it may carry. That can post events itself, hence the loop.
	while (((eventhead+1) & (MAXEVENTS-1)) == eventtail)
	{
		event_t oldest = events[eventtail];
		eventtail = (eventtail+1) & (MAXEVENTS-1);
		HandleGamepadDeviceEvents(&oldest);
	}

	events[eventhead] = *ev;
	eventhead = (eventhead+1) & (MAXEVENTS-1);
}

// modifier keys
// Now handled in I_OsPolling
UINT8 shiftdown = 0; // 0x1 left, 0x2 right
UINT8 ctrldown = 0; // 0x1 left, 0x2 right
UINT8 altdown = 0; // 0x1 left, 0x2 right
boolean capslock = 0;	// gee i wonder what this does.

static void HandleGamepadDeviceAdded(event_t *ev)
{
	char guid[64];
	char name[256];

	I_Assert(ev != NULL);
	I_Assert(ev->type == ev_gamepad_device_added);

	G_RegisterAvailableGamepad(ev->device);
	I_GetGamepadGuid(ev->device, guid, sizeof(guid));
	I_GetGamepadName(ev->device, name, sizeof(name));
	CONS_Alert(CONS_NOTICE, "Gamepad device %d connected: %s (%s)\n", ev->device, name, guid);
}

static void HandleGamepadDeviceRemoved(event_t *ev)
{
	int i = 0;
	I_Assert(ev != NULL);
	I_Assert(ev->type == ev_gamepad_device_removed);
	CONS_Alert(CONS_NOTICE, "Gamepad device %d disconnected\n", ev->device);

	boolean playerinterrupted = false;

	for (i = 0; i < MAXSPLITSCREENPLAYERS; i++)
	{
		INT32 device = G_GetDeviceForPlayer(i);
		if (device == ev->device)
		{
			G_SetDeviceForPlayer(i, -1);
			playerinterrupted = true;
		}
	}

	// Downstream responders need to update player gamepad assignments, pause, etc
	G_UnregisterAvailableGamepad(ev->device);

	if (playerinterrupted && Playing() && !netgame && !demo.playback)
	{
		M_StartControlPanel();
	}
}

/// Respond to added/removed device events, for bookkeeping available gamepads.
void HandleGamepadDeviceEvents(event_t *ev)
{
	I_Assert(ev != NULL);

	switch (ev->type)
	{
	case ev_gamepad_device_added:
		HandleGamepadDeviceAdded(ev);
		break;
	case ev_gamepad_device_removed:
		HandleGamepadDeviceRemoved(ev);
		break;
	default:
		break;
	}
}

//
// D_ProcessEvents
// Send all the events of the given timestamp down the responder chain
//
void D_ProcessEvents(boolean callresponders)
{
	event_t *ev;
	int i;

	boolean eaten;

	G_ResetAllDeviceResponding();

	// Save these in local variables because eventtail !=
	// eventhead was evaluating true when they were equal,
	// but only when using the Y button to restart a Time
	// Attack??
	INT32 tail = eventtail;
	INT32 head = eventhead;

	eventtail = eventhead;

	for (; tail != head; tail = (tail+1) & (MAXEVENTS-1))
	{
		ev = &events[tail];

		HandleGamepadDeviceEvents(ev);

		// console input
#ifdef HAVE_THREADS
		I_lock_mutex(&con_mutex);
#endif
		{
			eaten = CON_Responder(ev);
		}
#ifdef HAVE_THREADS
		I_unlock_mutex(con_mutex);
#endif

		if (eaten)
		{
			hu_keystrokes = true;
			continue; // ate the event
		}

		// update keys current state
		G_MapEventsToControls(ev);

		if (!callresponders)
			continue; // eat

		// Menu input
#ifdef HAVE_THREADS
		I_lock_mutex(&k_menu_mutex);
#endif
		{
			eaten = M_Responder(ev);
		}
#ifdef HAVE_THREADS
		I_unlock_mutex(k_menu_mutex);
#endif

		if (eaten)
			continue; // menu ate the event

		G_Responder(ev);
	}

	// Update menu CMD
	for (i = 0; i < MAXSPLITSCREENPLAYERS; i++)
	{
		M_UpdateMenuCMD(i, false, chat_keydown);
	}
}

//
// D_Display
// draw current display, possibly wiping it from the previous
//

// wipegamestate can be set to -1 to force a wipe on the next draw
// added comment : there is a wipe eatch change of the gamestate
gamestate_t wipegamestate = GS_LEVEL;
// -1: Default; 0-n: Wipe index; INT16_MAX: do not wipe
INT16 wipetypepre = -1;
INT16 wipetypepost = -1;

// [UWP]: Main-thread state for tracing frames, fades, and title timing.
#ifdef _UWP
// Main-thread diagnostics only. The clocks, counters and snapshots below are trace-owned.
static precise_t uwp_traceOrigin, uwp_fadeStart, uwp_levelStart;
static bool uwp_traceStarted = false, uwp_levelStarted = false;
static INT32 uwp_traceState = GS_NULL;
static UINT32 uwp_traceFrame, uwp_traceLoad, uwp_fadeLines, uwp_titleSamples;
static UINT32 uwp_frameLines[2], uwp_lightFadeSamples;
static INT32 uwp_lightFadeSector = -1;
static bool uwp_windowNoted[2];
static tic_t uwp_lastDrawTic;
static INT32 uwp_lastPalette = INT32_MIN;
static bool uwp_frameWanted, uwp_frameCaptured, uwp_worldDrawn;
static INT32 uwp_frameWindow;
#ifdef HAVE_VIBERANT
// [UWP]: `UWP frame:` lines whose present slot the driver thread is still reading (see UWPTraceFinishFrame), oldest
// first. Each holds the line up to its slot fields, which the main thread knows when the frame ends.
static struct
{
	char head[640];
	const char *present;
} uwp_frameBacklog[VIBERANT_PRESENT_TRACES];
static UINT32 uwp_backlogFirst, uwp_backlogCount;
// Lines that waited for the driver thread because the backlog was full
static UINT32 uwp_backlogSyncs;
#endif
static struct
{
	UINT32 frame;
	tic_t tic, lt;
	precise_t time;
	fixed_t frac, x, y, z, rawx, rawy, rawz, vx, vy, vz;
	angle_t va;
	bool hasMobj;
} uwp_frame;

static precise_t UWPTraceNow(void)
{
	const precise_t now = I_GetPreciseTime();
	if (!uwp_traceStarted)
	{
		uwp_traceStarted = true;
		uwp_traceOrigin = uwp_fadeStart = now;
	}
	return now;
}

static double UWPTraceMs(precise_t elapsed)
{
	return elapsed * 1000.0 / I_GetPrecisePrecision();
}

static const char *UWPTraceRenderer(void)
{
	return rendermode == render_soft ? "Software/RHI" :
		rendermode == render_opengl ? "VibeRant D3D" : "none";
}

static void UWPTraceResetFade(precise_t now)
{
	uwp_fadeStart = now;
	uwp_fadeLines = uwp_titleSamples = uwp_lightFadeSamples = 0;
	uwp_lightFadeSector = -1;
}

void UWPTraceGamestate(INT32 oldstate, INT32 newstate)
{
	if (oldstate == newstate)
		return;
	const precise_t now = UWPTraceNow();
	uwp_traceState = newstate;
	UWPTraceResetFade(now);
	// Transitions always open a new window; they cannot be hidden by the previous cap.
	char line[384];
	snprintf(line, sizeof line, "UWP fade: f=%u t=%.1f dt=0.0 load=%u gs=%d path=%s state=%d->%d wipegs=%d titlemap=%d\n",
		uwp_traceFrame, UWPTraceMs(now - uwp_traceOrigin), uwp_traceLoad, newstate,
		UWPTraceRenderer(), oldstate, newstate, (INT32)wipegamestate, titlemapinaction);
	I_OutputMsg("%s", line);
	uwp_fadeLines++;
}

void UWPTraceFade(const char *format, ...)
{
	if (uwp_traceState != (INT32)gamestate)
		UWPTraceGamestate(uwp_traceState, (INT32)gamestate);
	const precise_t now = UWPTraceNow();
	if (now - uwp_fadeStart >= 10 * I_GetPrecisePrecision() || uwp_fadeLines >= 200)
		return;
	char event[384], line[640];
	va_list args;
	va_start(args, format);
	vsnprintf(event, sizeof event, format, args);
	va_end(args);
	snprintf(line, sizeof line, "UWP fade: f=%u t=%.1f dt=%.1f load=%u gs=%d path=%s %s\n",
		uwp_traceFrame, UWPTraceMs(now - uwp_traceOrigin), UWPTraceMs(now - uwp_fadeStart),
		uwp_traceLoad, (INT32)gamestate, UWPTraceRenderer(), event);
	I_OutputMsg("%s", line);
	uwp_fadeLines++;
}

// [UWP]: The frame line, once its slot is known.
static void UWPTraceEmitFrame(const char *head, const char *present, INT32 copied, INT32 shown, UINT32 copyframe, UINT32 showframe)
{
	char line[1024];
	snprintf(line, sizeof line, "%sslot=%d/shown=%d copyf=%u/showf=%u present=%s\n",
		head, copied, shown, copyframe, showframe, present);
	I_OutputMsg("%s", line);
}

#ifdef HAVE_VIBERANT
// [UWP]: Logs the backlog's lines whose slot the driver thread has read, oldest first. With wait, it first waits for the driver
// thread to read them all, so nothing stays behind.
static void UWPTraceDrainFrames(bool wait)
{
	if (!uwp_backlogCount)
		return;
	if (wait)
		VibeRant_WaitPresentTraces();
	bool abandoned = false;
	while (uwp_backlogCount)
	{
		INT32 copied, shown;
		UINT32 copyframe, showframe;
		if (!VibeRant_TakePresentTrace(&copied, &shown, &copyframe, &showframe))
		{
			if (!wait)
				return;
			// The driver thread will never run the read (it was abandoned after a hang): log what the driver has now.
			VibeRant_GetPresentTrace(&copied, &shown, &copyframe, &showframe);
			abandoned = true;
		}
		UWPTraceEmitFrame(uwp_frameBacklog[uwp_backlogFirst].head, uwp_frameBacklog[uwp_backlogFirst].present,
			copied, shown, copyframe, showframe);
		uwp_backlogFirst = (uwp_backlogFirst + 1) % VIBERANT_PRESENT_TRACES;
		uwp_backlogCount--;
	}
	if (abandoned)
		VibeRant_ForgetPresentTraces();
}
#endif

// [UWP]: Logs every frame line still waiting for its slot, for the places where waiting does no harm: before the driver shuts
// down or the renderer changes, and the end of the game.
void UWPTraceFlush(void)
{
#ifdef HAVE_VIBERANT
	UWPTraceDrainFrames(true);
#endif
}

void UWPTraceLevelLoad(boolean loaded)
{
#ifdef HAVE_VIBERANT
	// [UWP]: A level load is a place to wait for the frame lines that still lack their slot.
	UWPTraceDrainFrames(true);
#endif
	const precise_t now = UWPTraceNow();
	if (uwp_traceState != (INT32)gamestate)
		UWPTraceGamestate(uwp_traceState, (INT32)gamestate);
	if (!loaded)
	{
		uwp_traceLoad++;
		uwp_levelStarted = false;
		uwp_frameWanted = uwp_frameCaptured = uwp_worldDrawn = false;
	}
	UWPTraceResetFade(now);
	if (loaded)
	{
		uwp_levelStart = now;
		uwp_levelStarted = true;
		uwp_frameLines[0] = uwp_frameLines[1] = 0;
		uwp_windowNoted[0] = uwp_windowNoted[1] = false;
		uwp_lastDrawTic = gametic;
	}
	UWPTraceFade("level-load=%s map=%d lt=%u", loaded ? "ready" : "begin", gamemap, (UINT32)leveltime);
}

void UWPTraceBeginFrame(void)
{
	++uwp_traceFrame; // D_Display and each actual wipe draw, including outside trace windows.
}

UINT32 UWPTraceFrameId(void)
{
	return uwp_traceFrame;
}

void UWPTraceTitleBackground(boolean started)
{
	static INT32 lastStarted = -1, lastColor, lastHide, lastMap;
	static UINT32 lastLoad;
	static precise_t lastWindow;
	if (gamestate != GS_TITLESCREEN)
		return;
	if (lastStarted != (INT32)started || lastColor != curbgcolor || lastHide != curbghide
		|| lastMap != titlemapinaction || lastLoad != uwp_traceLoad || lastWindow != uwp_fadeStart)
	{
		UWPTraceFade("title-bg=%s started=%d bgcolor=%d bghide=%d titlemap=%d",
			!started ? "black" : curbgcolor >= 0 ? "fill" :
			(!curbghide || !titlemapinaction) ? "sky-scroll" : "title-map",
			started, curbgcolor, curbghide, titlemapinaction);
		lastStarted = started; lastColor = curbgcolor; lastHide = curbghide;
		lastMap = titlemapinaction; lastLoad = uwp_traceLoad; lastWindow = uwp_fadeStart;
	}
}

void UWPTraceTitleLightFade(INT32 sector, INT32 light, INT32 source, INT32 dest, INT32 timer, INT32 step)
{
	if (gamestate != GS_TITLESCREEN || uwp_lightFadeSamples >= 20)
		return;
	if (uwp_lightFadeSector == -1)
		uwp_lightFadeSector = sector;
	if (sector == uwp_lightFadeSector)
		UWPTraceFade("title-lightfade[%u] lt=%u sector=%d light=%d source=%d dest=%d timer=%d step=%.3f",
			uwp_lightFadeSamples++, (UINT32)leveltime, sector, light, source, dest, timer, FIXED_TO_FLOAT(step));
}

void UWPTraceView(void)
{
	// Called at the end of R_SetupFrame for player 1, after view interpolation and
	// before either renderer can replace the main camera with a skybox/portal camera.
	if (viewssnum != 0)
		return;
	if (gamestate == GS_TITLESCREEN && uwp_titleSamples < 20)
	{
		const extracolormap_t *cm = viewsector ? viewsector->extra_colormap : NULL;
		UWPTraceFade("title-light[%u] lt=%u curfade=%d lt_fade=%u sector=%d light=%d tint=%08x fog=%08x range=%u/%u",
			uwp_titleSamples++, (UINT32)leveltime, curfadevalue, (UINT32)lt_fade,
			viewsector ? (INT32)(viewsector - sectors) : -1, viewsector ? viewsector->lightlevel : -1,
			cm ? (UINT32)cm->rgba : 0, cm ? (UINT32)cm->fadergba : 0,
			cm ? cm->fadestart : 0, cm ? cm->fadeend : 31);
	}
	if (!uwp_frameWanted || !uwp_worldDrawn || gamestate != GS_LEVEL)
		return;
	uwp_frame.frame = uwp_traceFrame;
	uwp_frame.time = I_GetPreciseTime();
	uwp_frame.tic = gametic; uwp_frame.lt = leveltime; uwp_frame.frac = rendertimefrac;
	uwp_frame.vx = viewx; uwp_frame.vy = viewy; uwp_frame.vz = viewz; uwp_frame.va = viewangle;
	mobj_t *mo = players[displayplayers[0]].mo;
	uwp_frame.hasMobj = mo != NULL;
	if (mo)
	{
		interpmobjstate_t interp;
		R_InterpolateMobjState(mo, R_UsingFrameInterpolation() && !paused ? rendertimefrac : FRACUNIT, &interp);
		uwp_frame.x = interp.x; uwp_frame.y = interp.y; uwp_frame.z = interp.z;
		uwp_frame.rawx = mo->x; uwp_frame.rawy = mo->y; uwp_frame.rawz = mo->z;
	}
	else
	{
		uwp_frame.x = uwp_frame.y = uwp_frame.z = 0;
		uwp_frame.rawx = uwp_frame.rawy = uwp_frame.rawz = 0;
	}
	uwp_frameCaptured = true;
}

static void UWPTraceFinishFrame(bool wipe, bool presented)
{
	if (st_palette != uwp_lastPalette)
	{
		if (uwp_lastPalette == INT32_MIN)
			UWPTraceFade("st_palette=%d initial", st_palette);
		else
			UWPTraceFade("st_palette=%d->%d", uwp_lastPalette, st_palette);
		uwp_lastPalette = st_palette;
	}
#ifdef HAVE_VIBERANT
	// [UWP]: Log the lines the driver thread has finished. A frame that isn't traced means the window has closed (or
	// hasn't opened), so there the main thread waits for the rest.
	UWPTraceDrainFrames(!uwp_frameWanted);
#endif
	if (uwp_frameCaptured)
	{
		INT32 copied = -1, shown = -1;
		UINT32 copyframe = 0, showframe = 0;
		char head[640];
		snprintf(head, sizeof head, "UWP frame: f=%u load=%u t=%.1f lt=%u tics=%u frac=%.3f mo=%d p=(%.1f,%.1f,%.1f) raw=(%.1f,%.1f,%.1f) view=(%.1f,%.1f,%.1f,%.1f) title=%u/%u ",
			uwp_frame.frame, uwp_traceLoad, UWPTraceMs(uwp_frame.time - uwp_levelStart),
			(UINT32)uwp_frame.lt, (UINT32)(uwp_frame.tic - uwp_lastDrawTic), FIXED_TO_FLOAT(uwp_frame.frac),
			uwp_frame.hasMobj, FIXED_TO_FLOAT(uwp_frame.x), FIXED_TO_FLOAT(uwp_frame.y), FIXED_TO_FLOAT(uwp_frame.z),
			FIXED_TO_FLOAT(uwp_frame.rawx), FIXED_TO_FLOAT(uwp_frame.rawy), FIXED_TO_FLOAT(uwp_frame.rawz),
			FIXED_TO_FLOAT(uwp_frame.vx), FIXED_TO_FLOAT(uwp_frame.vy), FIXED_TO_FLOAT(uwp_frame.vz),
			uwp_frame.va / (double)ANG1, (UINT32)lt_ticker, (UINT32)lt_lasttic);
		const char *present = presented ? (wipe ? "wipe" : "normal") : "none";
		bool queued = false;
#ifdef HAVE_VIBERANT
		if (HWR_VibeRant() && presented && rendermode == render_opengl)
		{
			// [UWP]: The slot is whatever the last present left, which the driver thread knows once it has run the frame's
			// commands. With a driver thread, it reads the slot then, and a later frame logs the line. Waiting for it
			// here took 23% of the HUD phase's time in 16-racer Joypolis. Without one, or with VIBERANT_PRESENT_TRACES
			// lines waiting already, the line goes out here, after the older ones.
			const bool full = uwp_backlogCount >= VIBERANT_PRESENT_TRACES;
			if (!full && VibeRant_QueuePresentTrace())
			{
				const UINT32 at = (uwp_backlogFirst + uwp_backlogCount) % VIBERANT_PRESENT_TRACES;
				memcpy(uwp_frameBacklog[at].head, head, sizeof head);
				uwp_frameBacklog[at].present = present;
				uwp_backlogCount++;
				queued = true;
			}
			else
			{
				if (full)
					I_OutputMsg("UWP frame backlog: %u lines waiting, so the line for f=%u waited for the driver thread (%u times)\n",
						(UINT32)uwp_backlogCount, uwp_frame.frame, ++uwp_backlogSyncs);
				UWPTraceDrainFrames(true);
				VibeRant_GetPresentTrace(&copied, &shown, &copyframe, &showframe);
			}
		}
#endif
		if (!queued)
			UWPTraceEmitFrame(head, present, copied, shown, copyframe, showframe);
		uwp_frameLines[uwp_frameWindow]++;
	}
	// Count all actual world draws, including the gap between the two trace windows.
	if (uwp_worldDrawn)
		uwp_lastDrawTic = gametic;
	uwp_frameWanted = uwp_frameCaptured = uwp_worldDrawn = false;
}
#endif

static bool D_Display(bool world)
{
	bool ranwipe = false;
	boolean forcerefresh = false;
	static boolean wipe = false;
	INT32 wipedefindex = 0;
	UINT8 i;

	ZoneScoped;

// [UWP]: Time the 2D phase, trace gamestate changes, and reset what the frame trace tracks.
#ifdef _UWP
	UWPProfPhase uwpprofphase(UWPPROF_2D);
	if (uwp_traceState != (INT32)gamestate)
		UWPTraceGamestate(uwp_traceState, (INT32)gamestate);
	uwp_frameCaptured = uwp_frameWanted = uwp_worldDrawn = false;

#endif

	if (g_takemapthumbnail != TMT_NO)
	{
		forcerefresh = true;
	}

	if (!dedicated)
	{
		if (nodrawers)
			return false; // for comparative timing/profiling

		// Lactozilla: Switching renderers works by checking
		// if the game has to do it right when the frame
		// needs to render. If so, five things will happen:
		// 1. Interface functions will be called so
		//    that switching to OpenGL creates a
		//    GL context, and switching to Software
		//    allocates screen buffers.
		// 2. Software will set drawer functions,
		//    and OpenGL will load textures and
		//    create plane polygons, if necessary.
		// 3. Functions related to switching video
		//    modes (resolution) are called.
		// 4. The frame is ready to be drawn!

		// Check for change of renderer or screen size (video mode)
		if ((setrenderneeded || setmodeneeded) && !wipe)
			SCR_SetMode(); // change video mode

		// Recalc the screen
		if (vid.recalc)
			SCR_Recalc(); // NOTE! setsizeneeded is set by SCR_Recalc()

		if (rendermode == render_soft)
		{
			for (i = 0; i <= r_splitscreen; ++i)
			{
				R_SetViewContext(static_cast<viewcontext_e>(VIEWCONTEXT_PLAYER1 + i));
				R_InterpolateViewRollAngle(rendertimefrac);
				R_CheckViewMorph(i);
			}
		}

		// Change the view size if needed
		// Set by changing video mode or renderer
		if (setsizeneeded)
		{
			R_ExecuteSetViewSize();
			forcerefresh = true; // force background redraw
		}

		// draw buffered stuff to screen
		// Used only by linux GGI version
		I_UpdateNoBlit();
	}

// [ZE]: Flush the textures when VibeRant asks, before any frame drawing or wipe capture.
#ifdef HAVE_VIBERANT
	// Before any frame drawing or wipe capture: no in-flight batches hold GLMipmap pointers here.
	if (HWR_VibeRant() && rendermode == render_opengl && VibeRant_TakeTextureFlushRequest())
		HWR_ClearAllTextures();
#endif

	// save the current screen if about to wipe
	wipe = (gamestate != wipegamestate);
	if (wipe)
	{
		// MUST be set for all later
		wipedefindex = gamestate; // wipe_xxx_toblack
		if (gamestate == GS_TITLESCREEN && wipegamestate != GS_INTRO)
			wipedefindex = wipe_titlescreen_toblack;
	}

	if (wipe && wipetypepre != INT16_MAX)
	{
		if (wipetypepre < 0 || !F_WipeExists(wipetypepre))
			wipetypepre = wipedefs[wipedefindex];

		if (rendermode != render_none)
		{
			// Fade to black first
			if (G_GamestateUsesLevel() == false // fades to black on its own timing, always
				// Wipe between credits slides.
				// But not back from attract demo, since F_CreditsDemoExitFade exists.
				&& (gamestate != GS_CREDITS || wipegamestate != GS_LEVEL)
				&& wipetypepre != UINT8_MAX)
			{
				F_WipeStartScreen();
				F_WipeColorFill(31);
				F_WipeEndScreen();
				F_RunWipe(wipedefindex, wipetypepre, gamestate != GS_MENU, "FADEMAP0", false, false);
				ranwipe = true;
			}

			if (G_GamestateUsesLevel() == false && rendermode != render_none)
			{
				V_SetPaletteLump("PLAYPAL"); // Reset the palette
				R_ReInitColormaps(0, NULL, 0);
			}

			F_WipeStartScreen();
		}
		else //dedicated servers
		{
			F_RunWipe(wipedefindex, wipedefs[wipedefindex], gamestate != GS_MENU, "FADEMAP0", false, false);
			ranwipe = true;
			wipegamestate = gamestate;
		}

		wipetypepre = -1;
	}
	else
		wipetypepre = -1;

	if (dedicated) //bail out after wipe logic
		return false;

// [UWP]: Begin the frame trace and decide whether this frame's details are logged.
#ifdef _UWP
	UWPTraceBeginFrame();
	const bool titleWindow = lt_ticker < lt_endtime + TICRATE;
	const bool raceWindow = leveltime >= 10 * TICRATE && leveltime < 20 * TICRATE;
	uwp_frameWindow = titleWindow ? 0 : 1;
	if (gamestate == GS_LEVEL && uwp_levelStarted && (titleWindow || raceWindow)
		&& uwp_frameLines[uwp_frameWindow] < 300)
	{
		uwp_frameWanted = true;
		if (!uwp_windowNoted[uwp_frameWindow])
		{
			I_OutputMsg("UWP frame window: f=%u load=%u window=%s interp=%d frac=%.3f limit=300 angle=degrees slots=last-present copyf/showf=source-draw\n",
				uwp_traceFrame, uwp_traceLoad, titleWindow ? "title" : "10-20s",
				R_UsingFrameInterpolation(), FIXED_TO_FLOAT(rendertimefrac));
			uwp_windowNoted[uwp_frameWindow] = true;
		}
	}
#endif

	// Catch runaway clipping rectangles.
	V_ClearClipRect();

	// do buffered drawing
	switch (gamestate)
	{
		case GS_TITLESCREEN:
			if (!titlemapinaction || !curbghide)
			{
				F_TitleScreenDrawer();
			}
			break;

		case GS_INTERMISSION:
			Y_IntermissionDrawer();
			break;

		case GS_VOTING:
			Y_VoteDrawer();
			break;

		case GS_INTRO:
			F_IntroDrawer();
			if (wipegamestate == (gamestate_t)-1)
			{
				wipe = true;
				wipedefindex = gamestate; // wipe_xxx_toblack
			}
			break;

		case GS_CUTSCENE:
			F_CutsceneDrawer();
			break;

		case GS_EVALUATION:
			F_GameEvaluationDrawer();
			break;

		case GS_CREDITS:
			F_CreditDrawer();
			break;

		case GS_WAITINGPLAYERS:
			// The clientconnect drawer is independent...
			if (netgame)
			{
				// I don't think HOM from nothing drawing is independent...
				F_WaitingPlayersDrawer();
			}
		case GS_DEDICATEDSERVER:
		case GS_NULL:
		default:
			break;
	}

	HU_Erase();

	// STUPID race condition...
	{
		wipegamestate = gamestate;

		// clean up border stuff
		// see if the border needs to be initially drawn
		if (G_GamestateUsesLevel() == true)
		{
			if (!automapactive && !dedicated && cv_renderview.value && (world || forcerefresh))
			{
// [UWP]: Note that the world was drawn this frame, for the trace.
#ifdef _UWP
				uwp_worldDrawn = true;
#endif
				R_ApplyLevelInterpolators(R_UsingFrameInterpolation() ? rendertimefrac : FRACUNIT);

				viewwindowy = 0;
				viewwindowx = 0;

				topleft = screens[0] + viewwindowy*vid.width + viewwindowx;
				objectsdrawn = 0;

				ps_rendercalltime = I_GetPreciseTime();
// [UWP]: Time the 3D rendering phase for the performance summary.
#ifdef _UWP
				// [UWP]: Split VibeRant 3D view samples by 3D models on vs off so mixed sessions stay comparable.
				UWPProfPhase uwpprofphase3d(
#ifdef HWRENDER
					(rendermode == render_opengl && !cv_glmodels.value) ? UWPPROF_3D_NOMODELS :
#endif
					UWPPROF_3D);
#endif

				if (rendermode == render_soft)
				{
					if (cv_homremoval.value)
					{
						if (cv_homremoval.value == 1)
						{
							// Clear the software screen buffer to remove HOM
							memset(screens[0], 31, vid.width * vid.height * vid.bpp);
						}
						else
						{
							//'development' HOM removal -- makes it blindingly obvious if HOM is spotted.
							memset(screens[0], 32+(timeinmap&15), vid.width * vid.height * vid.bpp);
						}
					}

					if (r_splitscreen == 2)
					{
						// Draw over the fourth screen so you don't have to stare at a HOM :V
						V_DrawFill(viewwidth, viewheight, viewwidth, viewheight, 31|V_NOSCALESTART);
					}
				}

				for (i = 0; i <= r_splitscreen; i++)
				{
					if (players[displayplayers[i]].mo || players[displayplayers[i]].playerstate == PST_DEAD)
					{
						viewssnum = i;

#ifdef HWRENDER
						if (rendermode == render_opengl)
							HWR_RenderPlayerView();
						else
#endif
						if (rendermode == render_soft)
						{
							if (i > 0) // Splitscreen-specific
							{
								switch (i)
								{
									case 1:
										if (r_splitscreen > 1)
										{
											viewwindowx = viewwidth;
											viewwindowy = 0;
										}
										else
										{
											viewwindowx = 0;
											viewwindowy = viewheight;
										}
										M_Memcpy(ylookup, ylookup2, viewheight*sizeof (ylookup[0]));
										break;
									case 2:
										viewwindowx = 0;
										viewwindowy = viewheight;
										M_Memcpy(ylookup, ylookup3, viewheight*sizeof (ylookup[0]));
										break;
									case 3:
										viewwindowx = viewwidth;
										viewwindowy = viewheight;
										M_Memcpy(ylookup, ylookup4, viewheight*sizeof (ylookup[0]));
									default:
										break;
								}


								topleft = screens[0] + viewwindowy*vid.width + viewwindowx;
							}

							R_RenderPlayerView();

							if (i > 0)
								M_Memcpy(ylookup, ylookup1, viewheight*sizeof (ylookup[0]));
						}
					}
				}

				if (rendermode == render_soft)
				{
					for (i = 0; i <= r_splitscreen; i++)
					{
						R_ApplyViewMorph(i);
					}
				}

				ps_rendercalltime = I_GetPreciseTime() - ps_rendercalltime;
				R_RestoreLevelInterpolators();
			}

			// rhi: display the software framebuffer to the screen
			//if (rendermode == render_soft)
			if (g_takemapthumbnail == TMT_NO)
			{
				// TODO: THIS SHOULD IDEALLY BE IN REGULAR HUD CODE !!
				// (st_stuff.c ST_Drawer, also duplicated in k_podium.c)
				// Unfortunately this is the latest place we can do it
				// If we could immediately tint the GPU data a lot
				// of problems could be solved (including GL support)
				// ---
				// last minute toast edit: We need to run most of this so
				// that the fallback GL behaviour activates at the right time

				if (gamestate != GS_TITLESCREEN
				&& G_GamestateUsesLevel() == true
				&& lt_fade < 16)
				{
					// Level fade-in
					V_DrawCustomFadeScreen(((levelfadecol == 0) ? "FADEMAP1" : "FADEMAP0"), 31-(lt_fade*2));
				}

				if (demo.attract == DEMO_ATTRACT_CREDITS)
				{
					INT32 val = F_CreditsDemoExitFade();
					if (val >= 0)
					{
						V_DrawCustomFadeScreen("FADEMAP0", val);
					}
				}
				else if (demo.attract == DEMO_ATTRACT_TITLE)
				{
					if (INT32 fade = F_AttractDemoExitFade())
					{
						V_DrawCustomFadeScreen("FADEMAP0", fade);
					}
				}
			}

			if (rendermode == render_soft)
			{
// [UWP]: Time the Software screen display, and mark its start for GPU timing.
#ifdef _UWP
				const precise_t screenstart = I_GetPreciseTime();
				I_UWPAngleMark(UWPANGLE_SCREEN_START);
#endif
				VID_DisplaySoftwareScreen();
// [UWP]: Mark the end of the Software screen display, and add its time to the performance summary.
#ifdef _UWP
				I_UWPAngleMark(UWPANGLE_SCREEN_END);
				ps_uwp_screentime += I_GetPreciseTime() - screenstart;
#endif
			}

			if (lastdraw)
			{
				if (rendermode == render_soft)
				{
					VID_BlitLinearScreen(screens[0], screens[1], vid.width*vid.bpp, vid.height, vid.width*vid.bpp, vid.rowbytes);
				}

				lastdraw = false;
			}

			ps_uitime = I_GetPreciseTime();

			switch (gamestate)
			{
				case GS_LEVEL:
				{
					AM_Drawer();
					ST_Drawer();
					srb2::r_debug::draw_frame_list();
					F_TextPromptDrawer();
					break;
				}
				case GS_TITLESCREEN:
				{
					F_TitleScreenDrawer();
					break;
				}
				case GS_CEREMONY:
				{
					K_CeremonyDrawer();
					break;
				}
				default:
				{
					break;
				}
			}
		}
		else
		{
			ps_uitime = I_GetPreciseTime();
		}
	}

	if (Playing() || demo.playback)
	{
		HU_Drawer();
	}

	// change gamma if needed
	// (GS_LEVEL handles this already due to level-specific palettes)
	if (forcerefresh && G_GamestateUsesLevel() == false)
		V_SetPalette(0);

	// vid size change is now finished if it was on...
	vid.recalc = 0;

#ifdef HAVE_THREADS
	I_lock_mutex(&k_menu_mutex);
#endif
	M_Drawer(); // menu is drawn even on top of everything
#ifdef HAVE_THREADS
	I_unlock_mutex(k_menu_mutex);
#endif
	// focus lost moved to M_Drawer

	CON_Drawer();

	ps_uitime = I_GetPreciseTime() - ps_uitime;

	//
	// wipe update
	//
	if (wipe && wipetypepost != INT16_MAX)
	{
		// note: moved up here because NetUpdate does input changes
		// and input during wipe tends to mess things up
		wipedefindex += WIPEFINALSHIFT;

		if (wipetypepost < 0 || !F_WipeExists(wipetypepost))
			wipetypepost = wipedefs[wipedefindex];

		if (rendermode != render_none)
		{
			F_WipeEndScreen();

			F_RunWipe(wipedefindex, wipedefs[wipedefindex], gamestate != GS_MENU && gamestate != GS_TITLESCREEN, "FADEMAP0", true, false);
			ranwipe = true;
		}

		// reset counters so timedemo doesn't count the wipe duration
		if (demo.timing)
		{
			framecount = 0;
			demostarttime = I_GetTime();
		}

		// [ZE]: The replay benchmark doesn't count the wipe either, whether it plays in real time or not.
		M_BenchOnLevelReady();

		wipetypepost = -1;
	}
	else
		wipetypepost = -1;

	// It's safe to end the game now.
	if (G_GetExitGameFlag())
	{
		Command_ExitGame_f();
		G_ClearExitGameFlag();
	}

	//
	// normal update
	//
	if (!wipe)
	{
		if (cv_netstat.value)
		{
			char s[50];
			Net_GetNetStat();

			s[sizeof s - 1] = '\0';

			snprintf(s, sizeof s - 1, "get %d b/s", getbps);
			V_DrawRightAlignedString(BASEVIDWIDTH, BASEVIDHEIGHT-ST_HEIGHT-40, V_YELLOWMAP, s);
			snprintf(s, sizeof s - 1, "send %d b/s", sendbps);
			V_DrawRightAlignedString(BASEVIDWIDTH, BASEVIDHEIGHT-ST_HEIGHT-30, V_YELLOWMAP, s);
			snprintf(s, sizeof s - 1, "GameMiss %.2f%%", gamelostpercent);
			V_DrawRightAlignedString(BASEVIDWIDTH, BASEVIDHEIGHT-ST_HEIGHT-20, V_YELLOWMAP, s);
			snprintf(s, sizeof s - 1, "SysMiss %.2f%%", lostpercent);
			V_DrawRightAlignedString(BASEVIDWIDTH, BASEVIDHEIGHT-ST_HEIGHT-10, V_YELLOWMAP, s);
		}

		if (cv_perfstats.value)
		{
			M_DrawPerfStats();
		}

		if (cv_lua_profile.value > 0)
		{
			LUA_RenderTimers();
		}

		ps_swaptime = I_GetPreciseTime();
		I_FinishUpdate(); // page flip or blit buffer
		ps_swaptime = I_GetPreciseTime() - ps_swaptime;
	}

// [UWP]: Finish the frame trace.
#ifdef _UWP
	UWPTraceFinishFrame(wipe, !wipe || ranwipe);
#endif
	return ranwipe;
}

// =========================================================================
// D_SRB2Loop
// =========================================================================

tic_t rendergametic;

extern "C" consvar_t cv_skiprender;

void D_SRB2Loop(void)
{
	tic_t entertic = 0, oldentertics = 0, realtics = 0, rendertimeout = INFTICS;
	double deltatics = 0.0;
	double deltasecs = 0.0;

	boolean interp = false;
	boolean doDisplay = false;
	int frameskip = 0;
	bool skiplaggyworld = false;
	double sincelastworld = 0.0;
	double minworldfps = 0.5;

	double worldfpsrun = 0.0;
	int worldfpscount = 0;
	int worldfpsavg = 0;

	if (dedicated)
		server = true;
	connectedtodedicated = dedicated;

	// Pushing of + parameters is now done back in D_SRB2Main, not here.

#ifdef _UWP
	// [UWP]: Startup has ended before the profiler starts below; clear the startup flag and finish the header cache.
	i_uwpprofstartup = false;
	W_UWPHeaderCacheFinish(); // saves the startup lump header cache and stops using it
#endif

	I_UpdateTime();
	oldentertics = I_GetTime();

	// end of loading screen: CONS_Printf() will no more call FinishUpdate()
	con_startup = false;

	// make sure to do a d_display to init mode _before_ load a level
	SCR_SetMode(); // change video mode
	SCR_Recalc();

	// [ZE]: No renderer is chosen yet, because the hardware driver is selected separately from the render mode.
	chosenrendermode = RENDERER_UNCHOSEN;

	// Check and print which version is executed.
	// Use this as the border between setup and the main game loop being entered.
	CONS_Printf(
	"===========================================================================\n"
	"                   We hope you enjoy this game as\n"
	"                     much as we did making it!\n"
	"===========================================================================\n");

	// hack to start on a nice clear console screen.
	COM_ImmedExecute("cls;version");

	I_FinishUpdate(); // page flip or blit buffer
	/*
	LMFAO this was showing garbage under OpenGL
	because I_FinishUpdate was called afterward
	*/

	// Make sure audio volume is initialized since S_UpdateSounds won't be called during the
	// initial wipe.
	S_SetMasterVolume();
	S_SetMusicVolume();
	S_SetSfxVolume();

#ifdef _UWP
	// [UWP]: Start the sampling profiler only after startup DLL loads, graphics/ANGLE init, and the first frame finish.
	// Suspending the CoreWindow UI thread during D_SRB2Main can deadlock on the Windows loader lock if stack unwinding
	// faults while a DLL is loading, leaving the console stuck on a black screen.
	I_UWPStartProfiler();
	// [UWP]: Queue a one-shot benchmark if <LocalState>\autobench.txt was placed before launch.
	M_BenchCheckAutoStart();
#endif

	for (;;)
	{
		// capbudget is the minimum precise_t duration of a single loop iteration
		precise_t capbudget;
		precise_t enterprecise = I_GetPreciseTime();
		precise_t finishprecise = enterprecise;

		g_dc = {};
		Z_Frame_Reset();
		srb2::r_debug::clear_frame_list();

		{
			// Casting the return value of a function is bad practice (apparently)
#ifdef _UWP
			// [UWP]: Unlimited must not divide by zero or convert infinity to precise_t.
			const double cap = R_GetFramerateCap();
			const double budget = cap > 0 ? round(I_GetPrecisePrecision() / cap) : 0;
			capbudget = std::isfinite(budget) && budget > 0 && budget < (double)(INT64_MAX / 4)
				? (precise_t)budget : 0;
#else
			double budget = round((1.0 / R_GetFramerateCap()) * I_GetPrecisePrecision());
			capbudget = (precise_t) budget;
// [UWP]: End of the frame cap budget that cannot divide by zero.
#endif
		}

		bool ranwipe = false;
		bool world = false;
// [ZE]: Track whether this loop drew a frame, for the replay benchmark and the Xbox performance summary.
		bool displayed = false;
// [UWP]: Track whether it skipped one, for the schedule.
#ifdef _UWP
		bool skippedframe = false;
#endif

		I_UpdateTime();

		if (lastwipetic)
		{
			oldentertics = lastwipetic;
			lastwipetic = 0;
		}

		// get real tics
		entertic = I_GetTime();
		realtics = entertic - oldentertics;
		oldentertics = entertic;

		if (demo.playback && gamestate == GS_LEVEL && demo.simplerewind == DEMO_REWIND_OFF)
		{
			// Nicer place to put this.
			realtics = realtics * cv_playbackspeed.value;
		}

#ifdef DEBUGFILE
		if (!realtics)
			if (debugload)
				debugload--;
#endif

		// [ZE]: Start frame capture mode's work for this loop.
		FrameCapture_BeginLoop();

		interp = R_UsingFrameInterpolation() && !dedicated;
		doDisplay = false;

		renderisnewtic = (realtics > 0 || singletics);

		bool timeisprogressing = (!(paused || P_AutoPause()) && !hu_stopped);
// [UWP]: Tell the performance summary whether time is progressing in a level.
#ifdef _UWP
		i_uwpprofinlevel = gamestate == GS_LEVEL && timeisprogressing;
#endif

		if (renderisnewtic)
		{
			P_ResetInterpHudRandSeed(timeisprogressing);

			// don't skip more than 10 frames at a time
			// (fadein / fadeout cause massive frame skip!)
			if (realtics > 8)
				realtics = 1;

			// process tics (but maybe not if realtic == 0)
			{
				ZoneScopedN("TryRunTics");
				TryRunTics(realtics);
			}

			if (lastdraw || singletics || gametic > rendergametic)
			{
				rendergametic = gametic;
				rendertimeout = entertic + TICRATE/17;

				doDisplay = true;
			}
			else if (rendertimeout < entertic) // in case the server hang or netsplit
			{
				// Lagless camera! Yay!
				if (gamestate == GS_LEVEL && netgame)
				{
					// Evaluate the chase cam once for every local realtic
					// This might actually be better suited inside G_Ticker or TryRunTics
					for (tic_t chasecamtics = 0; chasecamtics < realtics; chasecamtics++)
					{
						P_RunChaseCameras();
					}
					R_UpdateViewInterpolation();
				}

				doDisplay = true;
			}
		}

		if (interp)
		{
			renderdeltatics = FLOAT_TO_FIXED(deltatics);

			if (timeisprogressing)
			{
				rendertimefrac = g_time.timefrac;
			}
			else
			{
				rendertimefrac = FRACUNIT;
			}

			rendertimefrac_unpaused = g_time.timefrac;
		}
		else
		{
			renderdeltatics = realtics * FRACUNIT;
			rendertimefrac = FRACUNIT;
			rendertimefrac_unpaused = FRACUNIT;
		}

		// [UWP]: Frame capture mode draws one frame per tic. What animates by the time between frames (Legacy GL's water
		// and heat waves, the HUD's scrolling) would otherwise go by how long the machine took over the last one.
		renderdeltatics = FrameCapture_DeltaTics(renderdeltatics);

		if ((interp || doDisplay) && !frameskip && g_fast_forward == 0)
		{
			if (!renderisnewtic)
				P_ResetInterpHudRandSeed(false);

			world = true;

			// TODO: skipping 3D rendering does not work in
			// Legacy GL -- the screen gets filled with a
			// single color.
			// In software, the last frame is preserved,
			// which is the intended effect.
			if (rendermode == render_soft)
			{
				auto none_freecam = []
				{
					for (UINT8 i = 0; i <= r_splitscreen; ++i)
					{
						if (camera[i].freecam || (players[displayplayers[i]].spectator && !K_DirectorIsAvailable(i)))
							return false;
					}
					return true;
				};
				auto can_skip = [&]
				{
					// Always do 3d rendering, even when paused.
					if (cv_renderview.value == 2)
						return false;

					// Would interfere with "Advanced Frame" button in replays.
					if (demo.playback)
						return false;

					// 3D rendering is stopped ENTIRELY if the game is paused.
					// - In single player, opening the menu pauses the game, so it's perfect.
					// - One exception: freecam is allowed to move when the game is paused.
					if ((paused || P_AutoPause()) && none_freecam())
						return true;

					// 3D framerate is always allowed to at least drop if the menu is open.
					if (skiplaggyworld && menuactive)
						return true;

					return false;
				};
				if (can_skip())
					world = false;
			}

			ranwipe = D_Display(world);
// [ZE]: Note that this loop drew a frame, for the replay benchmark and the Xbox performance summary.
			displayed = true;
		}
// [UWP]: Note when a frame was skipped to catch up, so the schedule does not sleep after it.
#ifdef _UWP
		else if ((interp || doDisplay) && frameskip && g_fast_forward == 0)
		{
			skippedframe = true;
		}
#endif

		FrameCapture_Request(world);

#ifdef HWRENDER
		// Only take screenshots after drawing.
		if (moviemode && rendermode == render_opengl)
			M_LegacySaveFrame();
		if (rendermode == render_opengl && takescreenshot)
			M_DoLegacyGLScreenShot();
#endif

		if ((moviemode || takescreenshot) && rendermode == render_soft)
			I_CaptureVideoFrame();

		// [ZE]: Finish frame capture mode's work for this frame.
		FrameCapture_EndFrame();

		// consoleplayer -> displayplayers (hear sounds from viewpoint)
		S_UpdateSounds(); // move positional sounds
		NetVoiceUpdate(); // update voice recording whenever possible
		if (realtics > 0 || singletics)
		{
			S_UpdateClosedCaptions();
			S_TickSoundTest();
		}

		LUA_Step();

#ifdef HAVE_DISCORDRPC
		if (! dedicated)
		{
			Discord_RunCallbacks();
		}
#endif

		Music_Tick();
		S_UpdateVoicePositionalProperties();

		// Fully completed frame made.
		finishprecise = I_GetPreciseTime();

		// Use the time before sleep for frameskip calculations:
		// post-sleep time is literally being intentionally wasted
		deltasecs = (double)((INT64)(finishprecise - enterprecise)) / I_GetPrecisePrecision();
		deltatics = deltasecs * NEWTICRATE;

		// If time spent this game loop exceeds a single tic,
		// it's probably because of rendering.
		//
		// Skip rendering the next frame, up to a limit of 3
		// frames before a frame is rendered no matter what.
		//
		// Wipes run an inner loop and artificially increase
		// the measured time.
		if (staffsync)
		{
			// SPECIAL: When checking staff demos for sync,
			// draw as little as possible for speeeeeeed
			if (frameskip < TICRATE*10)
				frameskip++;
			else
				frameskip = 0;
		}
		else if (cv_skiprender.value > 1)
		{
			if (frameskip < cv_skiprender.value)
				frameskip++;
			else
				frameskip = 0;
		}
		else
		{
			if (!ranwipe && frameskip < 3 && deltatics > 1.0)
			{
				frameskip++;
			}
			else
			{
				frameskip = 0;
			}
		}


		// [ZE]: Frame capture mode: every tic is drawn, however long that took
		if (g_framecapture)
			frameskip = 0;

		if (world)
		{
			sincelastworld = 0.0;

			worldfpsrun += deltasecs;
			worldfpscount++;
			if (worldfpsrun > 1.0)
			{
				worldfpsavg = worldfpscount;
				worldfpsrun = 0.0;
				worldfpscount = 0;
			}
		}
		else if (skiplaggyworld)
		{
			sincelastworld += deltasecs;
		}

		// Try to skip 3D rendering if the theoretical framerate drops below 60.
		// This measures the time spent rendering a single frame.
		// If the framrate is capped at a lower value than 60,
		// the time spent on each frame will not artificially increase.
		// So this measurement is accurate regardless of fpscap.
		if (sincelastworld <= minworldfps)
		{
			double goal = cv_menuframeskip.value;
			if (worldfpsavg < goal)
			{
				skiplaggyworld = true;
				minworldfps = 1.0 / std::max(worldfpsavg * worldfpsavg / goal, 2.0);
			}
		}
		else
		{
			skiplaggyworld = false;
		}

#ifdef _UWP
		const precise_t worktime = finishprecise - enterprecise;
#endif

#ifdef _UWP
		// [UWP]: Carry slow-loop debt forward instead of padding each fast loop.
		// Skipped catch-up frames advance the schedule but never sleep.
		static precise_t deadline = 0;
		static bool scheduled = false;
		const precise_t sleep = D_FrameSchedule(enterprecise, finishprecise,
			capbudget, !singletics, skippedframe, deadline, scheduled);
		if (sleep)
			I_SleepDuration(sleep);
#else
		if (!singletics)
		{
			INT64 elapsed = (INT64)(finishprecise - enterprecise);

			// in the case of "match refresh rate" + vsync, don't sleep at all
			const boolean vsync_with_match_refresh = cv_vidwait.value && cv_fpscap.value == 0;

			if (elapsed > 0 && (INT64)capbudget > elapsed && !vsync_with_match_refresh)
			{
				I_SleepDuration(capbudget - (finishprecise - enterprecise));
			}
		}
// [UWP]: End of the scheduled sleep that replaces the fixed sleep.
#endif
		// Capture the time once more to get the real delta time.
		finishprecise = I_GetPreciseTime();
		deltasecs = (double)((INT64)(finishprecise - enterprecise)) / I_GetPrecisePrecision();
		deltatics = deltasecs * NEWTICRATE;
		// [ZE]: Add this loop to the benchmark before PS_UWPAddLoop zeroes ps_rendercalltime.
		if (M_BenchIsActive())
			M_BenchAddFrame(displayed);
// [UWP]: Run any queued one-shot autobench.txt trigger on the first loop, and add this loop's work time.
#ifdef _UWP
		M_BenchRunAutoStart();
		PS_UWPAddLoop(worktime, displayed);
#endif
	}
}

// =========================================================================
// D_SRB2Main
// =========================================================================

//
// D_ClearState
//
void D_ClearState(void)
{
	INT32 i;

	// okay, stop now
	// (otherwise the game still thinks we're playing!)
	CURLAbortFile();
	SV_StopServer();
	SV_ResetServer();
	serverlistultimatecount = 0;
	serverlistmode = false;

	for (i = 0; i < MAXPLAYERS; i++)
		CL_ClearPlayer(i);

	splitscreen = 0;
	SplitScreen_OnChange();

	cht_debug = 0;
	memset(&luabanks, 0, sizeof(luabanks));

	// In case someone exits out at the same time they start a time attack run,
	// reset modeattacking
	modeattacking = ATTACKING_NONE;
	marathonmode = static_cast<marathonmode_t>(0);

	// Reset GP and roundqueue
	memset(&grandprixinfo, 0, sizeof(struct grandprixinfo));
	memset(&roundqueue, 0, sizeof(struct roundqueue));
	memset(&menuqueue, 0, sizeof(struct menuqueue));

	// empty some other semi-important state
	maptol = 0;
	nextmapoverride = 0;
	skipstats = 0;
	tutorialchallenge = TUTORIALSKIP_NONE;
	gamemap = 1;

	gameaction = ga_nothing;
	memset(displayplayers, 0, sizeof(displayplayers));
	memset(g_localplayers, 0, sizeof g_localplayers);
	consoleplayer = 0;
	G_SetGametype(GT_RACE); // SRB2kart
	paused = false;

	// clear cmd building stuff
	G_ResetAllDeviceGameKeyDown();
	G_ResetAllDeviceResponding();

	// Reset the palette
	if (rendermode != render_none)
		V_SetPaletteLump("PLAYPAL");

	if (!Music_Playing("credits"))
		S_StopMusicCredit();

	S_StopSounds();
	S_SetSfxVolume(); // reset sound volume

	if (gamedata && gamedata->deferredsave)
		G_SaveGameData();

	P_FreeLevelState();
	P_InvalidateThinkersWithoutInit();

	G_SetGamestate(GS_NULL);
	wipegamestate = GS_NULL;

	demo.waitingfortally = false;
}

static boolean g_deferredtitle = false;

//
// D_StartTitle
//
void D_StartTitle(void)
{
	demo.attract = DEMO_ATTRACT_OFF;

	Music_StopAll();

	D_ClearState();
	F_StartTitleScreen();
	M_ClearMenus(false);
	g_deferredtitle = false;
}

void D_SetDeferredStartTitle(boolean deferred)
{
	g_deferredtitle = deferred;
}

boolean D_IsDeferredStartTitle(void)
{
	return g_deferredtitle;
}

//
// D_AddFile
//
static void D_AddFile(initmultiplefilesentry_t *list, size_t index, const char *file, const char *md5sum)
{
	char *filecopy = NULL;
	if (file)
	{
		size_t len = strlen(file) + 1;
		filecopy = (char*)malloc(len);
		memcpy(filecopy, file, len);
	}
	char *md5copy = NULL;
	if (md5sum)
	{
		size_t len = strlen(md5sum) + 1;
		md5copy = (char*)malloc(len);
		memcpy(md5copy, md5sum, len);
	}
	list[index].filename = filecopy;
	list[index].md5sum = md5copy;
}

// [UWP]: Test builds only. Load the same downloaded files for an offline
// Joypolis benchmark, using the normal startup path before the race starts.
#ifdef _UWP
static void D_TestBenchDownloads()
{
	const char *local = I_UWPLocalFolder();
	if (!local || !*local || num_startuppwads != 0)
		return;

	char path[MAX_WADPATH];
	snprintf(path, sizeof path, "%s" PATHSEP "autobench.txt", local);
	FILE *trigger = fopen(path, "rb");
	if (!trigger)
		return;
	char line[128];
	const bool requested = fgets(line, sizeof line, trigger) &&
		(!strcmp(line, "bots RR_JOYPOLIS off tics=3500\n") || !strcmp(line, "bots RR_JOYPOLIS off realtime tics=3500\n"));
	fclose(trigger);
	if (!requested)
		return;

	snprintf(path, sizeof path, "%s" PATHSEP "bench-downloads.txt", local);
	FILE *list = fopen(path, "rb");
	if (!list)
		return;

	char names[80][64];
	size_t count = 0;
	while (count < 80 && fgets(names[count], sizeof names[count], list))
	{
		char *name = names[count];
		const size_t len = strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.");
		if (name[len] != '\n' || len < 5 || name[0] == '.')
			break;
		name[len] = '\0';
		const char *ext = name + len - 4;
		if (strcmp(ext, ".pk3") && strcmp(ext, ".lua") && strcmp(ext, ".wad"))
			break;
		++count;
	}
	const bool complete = count == 80 && fgetc(list) == EOF && !ferror(list);
	fclose(list);
	if (remove(path) != 0 || !complete || num_startupiwads + count > MAX_WADFILES)
		I_Error("Invalid offline benchmark list");

	for (size_t i = 0; i < count; ++i)
	{
		const int len = snprintf(path, sizeof path, "%s" PATHSEP "downloads" PATHSEP "%s", addonsdir, names[i]);
		if (len < 0 || static_cast<size_t>(len) >= sizeof path || !FIL_FileExists(path))
			I_Error("Missing offline benchmark download %u", static_cast<unsigned>(i));
		D_AddFile(startuppwads, num_startuppwads++, path, NULL);
	}
	I_OutputMsg("BENCH: queued 80 downloads for offline testing\n");
}
#endif

// [UWP]: A main data file is loaded from its copy in internal storage when there is a usable one (i_uwpdata.h)
static void D_AddDataFile(initmultiplefilesentry_t *list, size_t index, const char *file, const char *md5sum)
{
#ifdef _UWP
	file = I_UWPDataResolve(file, md5sum);
#endif
	D_AddFile(list, index, file, md5sum);
}

static inline void D_CleanFile(initmultiplefilesentry_t *list, size_t count)
{
	size_t i;
	for (i = 0; i < count; ++i)
	{
		if (list[i].filename != NULL)
			free((void*)list[i].filename);
		list[i].filename = NULL;
		if (list[i].md5sum != NULL)
			free((void*)list[i].md5sum);
		list[i].md5sum = NULL;
	}
}

///\brief Checks if a netgame URL is being handled, and changes working directory to the EXE's if so.
///       Done because browsers (at least, Firefox on Windows) launch the game from the browser's directory, which causes problems.
static void ChangeDirForUrlHandler(void)
{
	// URL handlers are opened by web browsers (at least Firefox) from the browser's working directory, not the game's stored directory,
	// so chdir to that directory unless overridden.
	if (M_GetUrlProtocolArg() != NULL && !M_CheckParm("-nochdir"))
	{
		size_t i;

		CONS_Printf("%s connect links load game files from the SRB2 application's stored directory. Switching to ", SERVER_URL_PROTOCOL);
		strlcpy(srb2path, myargv[0], sizeof(srb2path));

		// Get just the directory, minus the EXE name
		for (i = strlen(srb2path)-1; i > 0; i--)
		{
			if (srb2path[i] == '/' || srb2path[i] == '\\')
			{
				srb2path[i] = '\0';
				break;
			}
		}

		CONS_Printf("%s\n", srb2path);

#if defined (_WIN32)
		SetCurrentDirectoryA(srb2path);
#else
		if (chdir(srb2path) == -1)
			I_OutputMsg("Couldn't change working directory\n");
#endif
	}
}

// ==========================================================================
// Identify the SRB2 version, and IWAD file to use.
// ==========================================================================

static boolean AddIWAD(void)
{
	char * path = va(pandf,srb2path,"bios.pk3");

	if (FIL_ReadFileOK(path))
	{
		D_AddFile(startupiwads, num_startupiwads++, path, ASSET_HASH_BIOS_PK3);
		return true;
	}
	else
	{
		return false;
	}
}

static void IdentifyVersion(void)
{
	const char *srb2waddir = NULL;

#if (defined (__unix__) && !defined (MSDOS)) || defined (UNIXCOMMON) || defined (HAVE_SDL)
	// change to the directory where 'bios.pk3' is found
	srb2waddir = I_LocateWad();
#endif

	char tempsrb2path[256] = ".";
	getcwd(tempsrb2path, 256);

	// get the current directory (possible problem on NT with "." as current dir)
	if (!srb2waddir)
	{
		if (tempsrb2path[0])
			srb2waddir = tempsrb2path;
		else
			srb2waddir = ".";
	}

#if (1) // reduce the amount of findfile by only using full cwd in this func
	if (strcmp(tempsrb2path, srb2waddir))
#endif
	{
		strlcpy(srb2path, srb2waddir, sizeof (srb2path));
	}

	// Load the IWAD
	if (! AddIWAD())
	{
#ifdef _UWP
		// [UWP]: The error dialog adds what is wrong with the USB drive and what to do about it
		I_Error("Couldn't find the game's data (\"bios.pk3\" isn't in %s).\n", srb2waddir);
#else
		I_Error("\"bios.pk3\" not found! Expected in %s\n", srb2waddir);
// [UWP]: End of the Xbox message that says to check the USB drive.
#endif
	}

	// will be overwritten in case of -cdrom or unix/win home
	snprintf(configfile, sizeof configfile, "%s" PATHSEP CONFIGFILENAME, srb2waddir);
	configfile[sizeof configfile - 1] = '\0';

	// [UWP]: Load main data files through D_AddDataFile, which uses their copies on internal storage when there is a usable one.
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","scripts.pk3"), ASSET_HASH_SCRIPTS_PK3);
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","gfx.pk3"), ASSET_HASH_GFX_PK3);
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","textures_general.pk3"), ASSET_HASH_TEXTURES_GENERAL_PK3);
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","textures_segazones.pk3"), ASSET_HASH_TEXTURES_SEGAZONES_PK3);
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","textures_originalzones.pk3"), ASSET_HASH_TEXTURES_ORIGINALZONES_PK3);
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","chars.pk3"), ASSET_HASH_CHARS_PK3);
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","followers.pk3"), ASSET_HASH_FOLLOWERS_PK3);
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","maps.pk3"), ASSET_HASH_MAPS_PK3);
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","unlocks.pk3"), ASSET_HASH_UNLOCKS_PK3);
	D_AddDataFile(startupiwads, num_startupiwads++, va(spandf,srb2waddir,"data","staffghosts.pk3"), ASSET_HASH_STAFFGHOSTS_PK3);
#ifdef USE_PATCH_FILE
	// [UWP]: Same as above, for the patch file, and resolve music paths to the copy on internal storage.
	D_AddDataFile(startupiwads, num_startupiwads++, va(pandf,srb2waddir,"patch.pk3"), ASSET_HASH_PATCH_PK3);
#endif

#ifdef _UWP
#define MUSICPATH(path) I_UWPDataResolve(path, NULL)
#else
#define MUSICPATH(path) (path)
#endif

// [UWP]: The music path is resolved to the copy on internal storage.
#define MUSICTEST(str) \
		musicpath = MUSICPATH(va(spandf,srb2waddir,"data",str));\
		handle = W_OpenWadFile(&musicpath, NULL, false); \
		if (handle) \
		{ \
			int ms = W_VerifyNMUSlumps(musicpath, handle, false); \
			fclose(handle); \
			if (ms == 0) \
				I_Error("File " str " has been modified with non-music/sound lumps"); \
			if (ms == 1) \
			{ \
				D_AddFile(startupiwads, num_startupiwads++, musicpath, NULL); \
				musicwads++; \
			} \
		}

	{
		const char *musicpath;
		FILE *handle;

		MUSICTEST("sounds.pk3")
		MUSICTEST("music.pk3")
		MUSICTEST("altmusic.pk3")
	}

#undef MUSICTEST
// [UWP]: Drop the music path helper, then log where the game data came from.
#undef MUSICPATH

#ifdef _UWP
	I_UWPDataLogStartup();
#endif
}

static void
D_AbbrevCommit (void)
{
	UINT8 i;

	for (i = 0; i < GIT_SHA_ABBREV; ++i)
	{
		sscanf(&comprevision[i * 2], "%2hhx",
				&comprevision_abbrev_bin[i]);
	}
}

static void
D_ConvertVersionNumbers (void)
{
	/* leave at defaults (0) under DEVELOP */
#ifndef DEVELOP
	sscanf(SRB2VERSION, "%d.%d", &VERSION, &SUBVERSION);
#endif
}

const char *D_GetFancyBranchName(void)
{
	if (!strcmp(compbranch, ""))
	{
		// \x8b = aqua highlight
		return "\x8b" "detached HEAD" "\x80";
	}

	return compbranch;
}

static void Command_assert(void)
{
#if !defined(NDEBUG) || defined(PARANOIA)
	CONS_Printf("Yes, assertions are enabled.\n");
#else
	CONS_Printf("No, ssertions are NOT enabled.\n");
#endif
}

#ifdef DEVELOP
static void Command_crash(void)
{
	I_Error("The game crashed on PURPOSE, because of the 'crash' command. (This is only enabled in DEVELOP builds.)");
}
#endif

//
// D_SRB2Main
//
void D_SRB2Main(void)
{
	INT32 i, j, p;
#ifdef DEVELOP
	INT32 pstartmap = 1; // default to first loaded map (Test Run)
#else
	INT32 pstartmap = 0; // default to random map (0 is not a valid map number)
#endif
	boolean autostart = false;
	INT32 newgametype = -1;

	/* break the version string into version numbers, for netplay */
	D_ConvertVersionNumbers();
	D_AbbrevCommit();

	// Print GPL notice for our console users (Linux)
	CONS_Printf(
	"\n\nDr. Robotnik's Ring Racers\n"
	"Copyright (C) 2025 by Kart Krew\n\n"
	"This program comes with ABSOLUTELY NO WARRANTY.\n\n"
	"This is free software, and you are welcome to redistribute it\n"
	"and/or modify it under the terms of the GNU General Public License\n"
	"as published by the Free Software Foundation; either version 2 of\n"
	"the License, or (at your option) any later version.\n"
	"See the 'LICENSE.txt' file for details.\n\n"
	"Dr. Robotnik and related characters are trademarks of SEGA.\n"
	"We do not claim ownership of SEGA's intellectual property used\n"
	"in this program.\n\n");
	// [ZE]: Print the fork version in the log, below the game's own banner.
	CONS_Printf("Ring Racers %s\n", ForkVersion_String());

	// keep error messages until the final flush(stderr)
#if !defined(NOTERMIOS)
	if (setvbuf(stderr, NULL, _IOFBF, 1000))
		I_OutputMsg("setvbuf didnt work\n");
#endif

	// initialise locale code
	M_StartupLocale();

	// This will be done more properly on
	// level load, but for now at least make
	// sure that it is initalized at all
	P_ClearRandom(0);

	// get parameters from a response file (eg: srb2 @parms.txt)
	M_FindResponseFile();

	// MAINCFG is now taken care of where "OBJCTCFG" is handled
	G_LoadGameSettings();

	// Test Dehacked lists
	DEH_TableCheck();

	// Netgame URL special case: change working dir to EXE folder.
	ChangeDirForUrlHandler();

	// identify the main IWAD file to use
	IdentifyVersion();

#if !defined(NOTERMIOS)
	setbuf(stdout, NULL); // non-buffered output
#endif

#if 0 //defined (_DEBUG)
	devparm = M_CheckParm("-nodebug") == 0;
#else
	devparm = M_CheckParm("-debug") != 0;
#endif

	// for dedicated server
	dedicated = M_CheckParm("-dedicated") != 0;
	connectedtodedicated = dedicated;
	if (dedicated)
	{
		usedTourney = true;
	}

	if (devparm)
		CONS_Printf(M_GetText("Development mode ON.\n"));

	// default savegame
	strcpy(savegamename, SAVEGAMENAME"%u.ssg");
	strcpy(gpbackup, "gp" SAVEGAMENAME ".bkp"); // intentionally not ending with .ssg

	// Init the joined IP table for quick rejoining of past games.
	M_InitJoinedIPArray();

	{
		const char *userhome = D_Home(); //Alam: path to home

		if (!userhome)
		{
#if ((defined (__unix__) && !defined (MSDOS)) || defined(__APPLE__) || defined (UNIXCOMMON)) && !defined (__CYGWIN__)
			I_Error("Please set $HOME to your home directory\n");
#else
			if (dedicated)
				snprintf(configfile, sizeof configfile, "d" CONFIGFILENAME);
			else
				snprintf(configfile, sizeof configfile, CONFIGFILENAME);
#endif
		}
		else
		{
			// use user specific config file
#ifdef DEFAULTDIR
			snprintf(srb2home, sizeof srb2home, "%s" PATHSEP DEFAULTDIR, userhome);
			if (dedicated)
				snprintf(configfile, sizeof configfile, "%s" PATHSEP "d" CONFIGFILENAME, srb2home);
			else
				snprintf(configfile, sizeof configfile, "%s" PATHSEP CONFIGFILENAME, srb2home);

			// can't use sprintf since there is %u in savegamename
			strcatbf(savegamename, srb2home, PATHSEP);
			strcatbf(gpbackup, srb2home, PATHSEP);

			snprintf(luafiledir, sizeof luafiledir, "%s" PATHSEP "luafiles", srb2home);
#else // DEFAULTDIR
			snprintf(srb2home, sizeof srb2home, "%s", userhome);
			if (dedicated)
				snprintf(configfile, sizeof configfile, "%s" PATHSEP "d"CONFIGFILENAME, userhome);
			else
				snprintf(configfile, sizeof configfile, "%s" PATHSEP CONFIGFILENAME, userhome);

			// can't use sprintf since there is %u in savegamename
			strcatbf(savegamename, userhome, PATHSEP);
			strcatbf(gpbackup, userhome, PATHSEP);

			snprintf(luafiledir, sizeof luafiledir, "%s" PATHSEP "luafiles", userhome);
#endif // DEFAULTDIR
		}

		configfile[sizeof configfile - 1] = '\0';
	}

#ifdef _UWP
	// [UWP]: Log setup normally creates this folder, but it's skipped with -nolog
	I_mkdir(srb2home, 0755);
#endif

	// If config isn't writable, tons of behavior will be broken.
	// Fail loudly before things get confusing!
	{
		FILE *tmpfile;
		char testfile[MAX_WADPATH];

		snprintf(testfile, sizeof testfile, "%s" PATHSEP "file.tmp", srb2home);
		testfile[sizeof testfile - 1] = '\0';

		tmpfile = fopen(testfile, "w");
		if (tmpfile == NULL)
		{
#if defined (_UWP)
			// [UWP]: Tell Xbox players about the NTFS USB drive and its permissions instead of Windows desktop folders.
			I_Error("Couldn't write to the USB drive (E:\\ringracers\\ringracers).\nThe drive must be formatted as NTFS (not exFAT or FAT32) with Xbox app permissions; see the README on GitHub.");
#elif defined (_WIN32)
			I_Error("Couldn't write game config.\nMake sure the game is installed somewhere it has write permissions.\n\n(Don't use the Downloads folder, Program Files, or your desktop!\nIf unsure, we recommend making a subfolder in your Documents folder.)");
#else
			I_Error("Couldn't write game config.\nMake sure you've installed the game somewhere it has write permissions.");
#endif
		}
		else
		{
			fclose(tmpfile);
			remove(testfile);
		}
	}

	M_LoadJoinedIPs();	// load joined ips

	// Create addons dir
	snprintf(addonsdir, sizeof addonsdir, "%s%s%s", srb2home, PATHSEP, "addons");
	I_mkdir(addonsdir, 0755);

	/* and downloads in a subdirectory */
	snprintf(downloaddir, sizeof downloaddir, "%s%s%s",
			addonsdir, PATHSEP, DOWNLOADDIR_PART);

	// rand() needs seeded regardless of password
	srand((unsigned int)time(NULL));
	rand();
	rand();
	rand();

	if (M_CheckParm("-password") && M_IsNextParm())
		D_SetPassword(M_GetNextParm());

	CONS_Printf("Z_Init(): Init zone memory allocation daemon. \n");
	Z_Init();
#ifdef _UWP
	// [UWP]: Check that Direct3D 12 hardware is available before continuing startup.
	I_UWPRequireGameMode();
#endif
	CON_SetLoadingProgress(LOADED_ZINIT);

	M_NewGameDataStruct();

	// Do this up here so that WADs loaded through the command line can use ExecCfg
	COM_Init();
// [UWP]: Register the command that dumps the profile data captured for optimized builds.
#if defined(_UWP) && defined(SRB2_PGO_GENERATE)
	COM_AddCommand("pgo_dump", I_UWPPgoDump);
#endif

	COM_AddDebugCommand("assert", Command_assert);
#ifdef DEVELOP
	COM_AddDebugCommand("crash", Command_crash);
#endif

#ifndef TESTERS
	// add any files specified on the command line with -file wadfile
	// to the wad list
	if (!((M_GetUrlProtocolArg() || M_CheckParm("-connect")) && !M_CheckParm("-server")))
	{
		if (M_CheckParm("-file"))
		{
			// the parms after p are wadfile/lump names,
			// until end of parms or another - preceded parm
			while (M_IsNextParm())
			{
				const char *s = M_GetNextParm();

				if (s) // Check for NULL?
					D_AddFile(startuppwads, num_startuppwads++, s, NULL);
			}
		}
	}
#endif

#ifdef _UWP
	// [UWP]: Temporary offline test build only, before startup files are loaded.
	D_TestBenchDownloads();
#endif

	// get map from parms

	if (M_CheckParm("-server") || dedicated)
		netgame = server = true;

	// adapt tables to SRB2's needs, including extra slots for dehacked file support
	P_PatchInfoTables();

	//---------------------------------------------------- READY TIME
	// we need to check for dedicated before initialization of some subsystems

	CONS_Printf("I_InitializeTime()...\n");
	I_InitializeTime();
	CON_SetLoadingProgress(LOADED_ISTARTUPTIMER);

	// Make backups of some SOCcable tables.
	P_BackupTables();

	// load wad, including the main wad file
	CONS_Printf("W_InitMultipleFiles(): Adding IWAD and main PWADs.\n");
	W_InitMultipleFiles(startupiwads, num_startupiwads, false);
// [UWP]: Start checking the game files in the background.
#ifdef _UWP
	W_UWPStartAssetCheck();
#endif
	mainwads = num_startupiwads - musicwads;
	D_CleanFile(startupiwads, num_startupiwads);
	num_startupiwads = 0;

	// Load credits_def lump
	F_LoadCreditsDefinitions();

	// Do it before P_InitMapData because PNG patch
	// conversion sometimes needs the palette
	V_ReloadPalette();

#ifndef _UWP // [UWP]: Done after HU_Init and CON_Init below, so the loading screen shows text sooner
	//
	// search for mainwad maps
	//
	P_InitMapData();
	basenummapheaders = nummapheaders;
	basenumkartcupheaders = numkartcupheaders;

	CON_SetLoadingProgress(LOADED_IWAD);
// [UWP]: End of the map data loading that Xbox does later, so the loading screen shows text sooner.
#endif

	M_PasswordInit();

	W_InitShaderLookup(va(spandf, srb2path, "data", "shaders.pk3"));

	//---------------------------------------------------- READY SCREEN
	// we need to check for dedicated before initialization of some subsystems

	CONS_Printf("I_StartupGraphics()...\n");
	I_StartupGraphics();
	I_StartDisplayUpdate();

	I_StartupInput();

#ifdef HWRENDER
	// Lactozilla: Add every hardware mode CVAR and CCMD.
	// Has to be done before the configuration file loads,
	// but after the OpenGL library loads.
	HWR_AddCommands();
#endif

	//--------------------------------------------------------- CONSOLE
	// setup loading screen
	SCR_Startup();

	// Do this in background; lots of number crunching
	R_InitTranslucencyTables();

	CON_SetLoadingProgress(LOADED_ISTARTUPGRAPHICS);

	CONS_Printf("HU_Init()...\n");
	HU_Init();

	CON_Init();

// [UWP]: Read the map data here, after the loading text is shown, and log how long it takes.
#ifdef _UWP
	CON_SetLoadingProgress(LOADED_HUINIT);

	//
	// search for mainwad maps
	//
	{
		const precise_t mapdatastart = I_GetPreciseTime();
		const precise_t logstart = I_UWPLogTime(); // [UWP]: Read the shared logging timer.

		P_InitMapData();
		I_OutputMsg("UWP: P_InitMapData took %.1f s (%.1f s of it logging)\n",
			(double)(I_GetPreciseTime() - mapdatastart) / I_GetPrecisePrecision(),
			(double)(I_UWPLogTime() - logstart) / I_GetPrecisePrecision()); // [UWP]: Read the shared logging timer.
	}
	basenummapheaders = nummapheaders;
	basenumkartcupheaders = numkartcupheaders;

	CON_SetLoadingProgress(LOADED_IWAD);
#endif

	D_RegisterServerCommands();
	D_RegisterClientCommands(); // be sure that this is called before D_CheckNetGame
	R_RegisterEngineStuff();
	S_RegisterSoundStuff();

	I_RegisterSysCommands();

// [UWP]: Xbox already set this loading step above, before the map data was read.
#ifndef _UWP
	CON_SetLoadingProgress(LOADED_HUINIT);
// [UWP]: End of the loading step that Xbox does earlier.
#endif

	CONS_Printf("W_InitMultipleFiles(): Adding external PWADs.\n");

	// HACK: Refer to https://git.do.srb2.org/KartKrew/RingRacers/-/merge_requests/29#note_61574
	partadd_earliestfile = numwadfiles;
	W_InitMultipleFiles(startuppwads, num_startuppwads, true);

	// Only search for pwad maps and reload graphics if we actually have a pwad added
	if (num_startuppwads > 0)
	{
		//
		// search for pwad maps
		//
		P_InitMapData();
		HU_LoadGraphics();
	}

	D_CleanFile(startuppwads, num_startuppwads);
	num_startuppwads = 0;
	partadd_earliestfile = UINT16_MAX;

	CON_SetLoadingProgress(LOADED_PWAD);

	M_Init();

	//--------------------------------------------------------- CONFIG.CFG
	M_FirstLoadConfig(); // WARNING : this do a "COM_BufExecute()"

	// Load Profiles now that default controls have been defined
	PR_LoadProfiles();	// load control profiles

	SV_LoadStats();

#if (defined (__unix__) && !defined (MSDOS)) || defined (UNIXCOMMON) || defined (HAVE_SDL)
	VID_PrepareModeList(); // Regenerate Modelist according to cv_fullscreen
#endif

	// set user default mode or mode set at cmdline
	SCR_CheckDefaultMode();

	if (M_CheckParm("-noupload"))
		COM_BufAddText("downloading 0\n");

	if (M_CheckParm("-gamedata") && M_IsNextParm())
	{
		// Moved from G_LoadGameData itself, as it would cause some crazy
		// confusion issues when loading mods.
		strlcpy(gamedatafilename, M_GetNextParm(), sizeof gamedatafilename);
	}
	G_LoadGameData();

	wipegamestate = gamestate;

	savedata.lives = 0; // flag this as not-used

	CON_SetLoadingProgress(LOADED_CONFIG);

	CONS_Printf("R_InitTextureData()...\n");
	R_InitTextureData(); // seperated out from below because it takes ages by itself
	CON_SetLoadingProgress(LOADED_INITTEXTUREDATA);

	CONS_Printf("R_InitSprites()...\n");
	R_InitSprites(); // ditto
	CON_SetLoadingProgress(LOADED_INITSPRITES);

	CONS_Printf("R_InitSkins()...\n");
	R_InitSkins(); // ditto
	CON_SetLoadingProgress(LOADED_INITSKINS);

	CONS_Printf("R_Init(): Init SRB2 refresh daemon.\n");
	R_Init();
	CON_SetLoadingProgress(LOADED_RINIT);

	// setting up sound
	if (dedicated)
	{
		sound_disabled = true;
		digital_disabled = true;
		g_voice_disabled = true;
	}

	if (M_CheckParm("-noaudio")) // combines -nosound and -nomusic
	{
		sound_disabled = true;
		digital_disabled = true;
		g_voice_disabled = true;
	}
	else
	{
		if (M_CheckParm("-nosound"))
			sound_disabled = true;
		if (M_CheckParm("-nomusic")) // combines -nomidimusic and -nodigmusic
		{
			digital_disabled = true;
		}
		else
		{
			if (M_CheckParm("-nodigmusic"))
				digital_disabled = true; // WARNING: DOS version initmusic in I_StartupSound
		}
		if (M_CheckParm("-novoice"))
		{
			g_voice_disabled = true;
		}
	}

	if (!( sound_disabled && digital_disabled && g_voice_disabled ))
	{
#ifdef _UWP
		// [UWP]: sounds.pk3 stays on the USB drive, so its lumps are read once now
		if (!sound_disabled)
			I_UWPPreloadSounds();
#endif
		CONS_Printf("S_InitSfxChannels(): Setting up sound channels.\n");
		I_StartupSound();
		I_InitMusic();
		S_InitSfxChannels();
		S_SetMusicVolume();
	}

	Music_Init();

	CON_SetLoadingProgress(LOADED_SINITSFXCHANNELS);

	S_InitMusicDefs();

	CONS_Printf("ST_Init(): Init status bar.\n");
	ST_Init();
	CON_SetLoadingProgress(LOADED_STINIT);

	CONS_Printf("ACS_Init(): Init Action Code Script VM.\n");
	ACS_Init();
	CON_SetLoadingProgress(LOADED_ACSINIT);

	//------------------------------------------------ COMMAND LINE PARAMS

	// this must be done after loading gamedata,
	// to avoid setting off the corrupted gamedata code in G_LoadGameData if a SOC with custom gamedata is added
	// -- Monster Iestyn 20/02/20
	if (M_CheckParm("-warp") && M_IsNextParm())
	{
		const char *word = M_GetNextParm();

		if (WADNAMECHECK(word))
		{
			if (!(pstartmap = wadnamemap))
				I_Error("Bad '%s' level warp.\n"
#if defined (_WIN32)
				"Are you using MSDOS 8.3 filenames in Zone Builder?\n"
				"\n"
				"To check: edit the Ring Racers game configuration in Zone Builder.\n"
				"Go to the Testing tab and make sure \"Use short paths and file names\" is turned off.\n"
				"(The option is hidden by default. Check \"Customize parameters\" to show it.)\n"
#endif
				, word);
		}
		else
		{
			if (!(pstartmap = G_FindMapByNameOrCode(word, 0)))
				I_Error("Cannot find a map remotely named '%s'\n", word);
		}

		{
			if (!M_CheckParm("-server") && !dedicated)
			{
				G_SetUsedCheats();

				// Start up a "minor" grand prix session
				memset(&grandprixinfo, 0, sizeof(struct grandprixinfo));
				memset(&roundqueue, 0, sizeof(struct roundqueue));

				grandprixinfo.gamespeed = KARTSPEED_NORMAL;
				grandprixinfo.masterbots = false;

				grandprixinfo.gp = true;
				grandprixinfo.cup = NULL;
				grandprixinfo.wonround = false;

				grandprixinfo.initalize = true;
			}

			autostart = true;
		}
	}

	// Set up splitscreen players before joining!
	if (!dedicated && (M_CheckParm("-splitscreen") && M_IsNextParm()))
	{
		UINT8 num = atoi(M_GetNextParm());
		if (num >= 1 && num <= 4)
		{
			CV_StealthSetValue(&cv_splitplayers, num);
			splitscreen = num-1;
			SplitScreen_OnChange();
		}
	}

// [UWP]: Finish the background game file check before networking can start a game.
#ifdef _UWP
	// Finish verification before networking can start a game.
	W_UWPFinishAssetCheck();
#endif
	// init all NETWORK
	CONS_Printf("D_CheckNetGame(): Checking network game status.\n");
	if (D_CheckNetGame())
		autostart = true;
	CON_SetLoadingProgress(LOADED_DCHECKNETGAME);

	SV_LoadBans(); // Must be after D_CheckNetGame, or winsock getaddrinfo isn't ready and readback throws a fit

	if (splitscreen && !M_CheckParm("-connect")) // Make sure multiplayer & autostart is set if you have splitscreen, even after D_CheckNetGame
		multiplayer = autostart = true;

	// check for a driver that wants intermission stats
	// start the apropriate game based on parms
	if (M_CheckParm("-record") && M_IsNextParm())
	{
		G_RecordDemo(M_GetNextParm());
		autostart = true;
	}

	// user settings come before "+" parameters.
	if (dedicated)
		COM_ImmedExecute(va("exec \"%s" PATHSEP "ringserv.cfg\"\n", srb2home));
	else
		COM_ImmedExecute(va("exec \"%s" PATHSEP "ringexec.cfg\" -noerror\n", srb2home));

	if (!autostart)
		M_PushSpecialParameters(); // push all "+" parameters at the command buffer

	// [ZE]: Start frame capture mode when it was asked for.
	FrameCapture_Init(); // -shottics

	// demo doesn't need anymore to be added with D_AddFile()
	p = M_CheckParm("-playdemo");
	if (!p)
		p = M_CheckParm("-timedemo");
	if (p && M_IsNextParm())
	{
		char tmp[MAX_WADPATH];
		// add .lmp to identify the EXTERNAL demo file
		// it is NOT possible to play an internal demo using -playdemo,
		// rather push a playdemo command.. to do.

		strcpy(tmp, M_GetNextParm());
		// get spaced filename or directory
		while (M_IsNextParm())
		{
			strcat(tmp, " ");
			strcat(tmp, M_GetNextParm());
		}

		FIL_DefaultExtension(tmp, ".lmp");

		CONS_Printf(M_GetText("Playing demo %s.\n"), tmp);

		if (M_CheckParm("-playdemo"))
		{
			demo.quitafterplaying = true; // quit after one demo
			G_DeferedPlayDemo(tmp);
		}
		else
			G_TimeDemo(tmp);

		G_SetGamestate(GS_NULL);
		wipegamestate = GS_NULL;
		return;
	}

	/*if (M_CheckParm("-ultimatemode"))
	{
		autostart = true;
		ultimatemode = true;
	}*/

	// rei/miru: bootmap (Idea: starts the game on a predefined map)
	if (bootmap && !(M_CheckParm("-warp") && M_IsNextParm()))
	{
		pstartmap = G_MapNumber(bootmap)+1;

		if (pstartmap > nummapheaders)
		{
			I_Error("Cannot warp to map %s (not found)\n", bootmap);
		}

		autostart = true;
	}

	// Has to be done before anything else so skin, color, etc in command buffer has an affect.
	// ttlprofilen used because it's roughly equivalent in functionality - a QoL aid for quickly getting from startup to action
	if (!dedicated)
	{
		PR_ApplyProfile(cv_ttlprofilen.value, 0);

		if (gamedata->importprofilewins == true)
		{
			profile_t *pr = PR_GetProfile(cv_ttlprofilen.value);
			if (pr != NULL)
			{
				INT32 importskin = R_SkinAvailableEx(pr->skinname, false);
				if (importskin != -1)
				{
					skins[importskin]->records.wins = pr->wins;

					cupheader_t *cup;
					for (cup = kartcupheaders; cup; cup = cup->next)
					{
						for (i = 0; i < KARTGP_MAX; i++)
						{
							if (cup->windata[i].best_placement == 0)
								continue;
							cup->windata[i].best_skin.id = importskin;
							cup->windata[i].best_skin.unloaded = NULL;
						}
					}

					unloaded_cupheader_t *unloadedcup;
					for (unloadedcup = unloadedcupheaders; unloadedcup; unloadedcup = unloadedcup->next)
					{
						for (i = 0; i < KARTGP_MAX; i++)
						{
							if (unloadedcup->windata[i].best_placement == 0)
								continue;
							unloadedcup->windata[i].best_skin.id = importskin;
							unloadedcup->windata[i].best_skin.unloaded = NULL;
						}
					}

					CONS_Printf(" Wins for profile \"%s\" imported onto character \"%s\"\n", pr->profilename, skins[importskin]->name);
				}
			}

			gamedata->importprofilewins = false;
		}

		for (i = 1; i < cv_splitplayers.value; i++)
		{
			PR_ApplyProfile(cv_lastprofile[i].value, i);
		}

		if (M_CheckParm("-profile"))
		{
			UINT8 num = atoi(M_GetNextParm());
			PR_ApplyProfile(num, 0);
		}
		if (M_CheckParm("-profile2"))
		{
			UINT8 num = atoi(M_GetNextParm());
			PR_ApplyProfile(num, 1);
		}
		if (M_CheckParm("-profile3"))
		{
			UINT8 num = atoi(M_GetNextParm());
			PR_ApplyProfile(num, 2);
		}
		if (M_CheckParm("-profile4"))
		{
			UINT8 num = atoi(M_GetNextParm());
			PR_ApplyProfile(num, 3);
		}
	}

	SV_SaveStats();
	SV_SaveBans();

	if (autostart || netgame)
	{
		gameaction = ga_nothing;

		CV_ClearChangedFlags();

		// Do this here so if you run SRB2 with eg +timelimit 5, the time limit counts
		// as having been modified for the first game.
		M_PushSpecialParameters(); // push all "+" parameter at the command buffer

		COM_BufExecute(); // ensure the command buffer gets executed before the map starts (+skin)

		if (M_CheckParm("-gametype") && M_IsNextParm())
		{
			// from Command_Map_f
			const char *sgametype = M_GetNextParm();

			newgametype = G_GetGametypeByName(sgametype);

			if (newgametype == -1) // reached end of the list with no match
			{
				j = atoi(sgametype); // assume they gave us a gametype number, which is okay too
				if (j >= 0 && j < numgametypes)
					newgametype = (INT16)j;
			}

			if (newgametype != -1)
			{
				j = gametype;
				G_SetGametype(newgametype);
				D_GameTypeChanged(j);
			}
		}

		if (M_CheckParm("-skill") && M_IsNextParm())
		{
			INT16 newskill = -1;
			const char *sskill = M_GetNextParm();

			for (j = 0; gpdifficulty_cons_t[j].strvalue; j++)
			{
				if (!strcasecmp(gpdifficulty_cons_t[j].strvalue, sskill))
				{
					newskill = (INT16)gpdifficulty_cons_t[j].value;
					break;
				}
			}

			if (!gpdifficulty_cons_t[j].strvalue) // reached end of the list with no match
			{
				j = atoi(sskill); // assume they gave us a skill number, which is okay too
				if (j >= KARTSPEED_EASY && j <= KARTGP_MASTER)
					newskill = (INT16)j;
			}

			// Invalidate if locked.
			if ((newskill >= KARTSPEED_HARD && !M_SecretUnlocked(SECRET_HARDSPEED, true))
				|| (newskill >= KARTGP_MASTER && !M_SecretUnlocked(SECRET_MASTERMODE, true)))
			{
				newskill = -1;
			}

			if (newskill != -1)
			{
				if (grandprixinfo.gp == true)
				{
					if (newskill == KARTGP_MASTER)
					{
						grandprixinfo.masterbots = true;
						newskill = KARTSPEED_HARD;
					}

					grandprixinfo.gamespeed = newskill;
				}
				else if (newskill == KARTGP_MASTER)
				{
					newskill = KARTSPEED_HARD;
				}

				CV_SetValue(&cv_kartspeed, newskill);
			}
		}

		if (server && (dedicated || !M_CheckParm("+map")))
		{
			if (!pstartmap && (pstartmap = G_GetFirstMapOfGametype(gametype)+1) > nummapheaders)
			{
				I_Error("Can't get first map of gametype\n");
			}

			if (pstartmap != 1 && M_MapLocked(pstartmap))
			{
				G_SetUsedCheats();
			}

			if (grandprixinfo.gp == true && mapheaderinfo[pstartmap-1])
			{
				if (newgametype == -1)
				{
					newgametype = G_GuessGametypeByTOL(mapheaderinfo[pstartmap-1]->typeoflevel);
					if (newgametype != -1)
					{
						j = gametype;
						G_SetGametype(newgametype);
						D_GameTypeChanged(j);
					}

					multiplayer = true;
				}

				G_SetUsedCheats();
			}

			D_MapChange(pstartmap, gametype, (cv_kartencore.value == 1), true, 0, false, false);
		}
	}
	else if (M_CheckParm("-skipintro"))
	{
		F_StartTitleScreen();
		CV_StealthSetValue(&cv_currprofile, -1);
	}
	else
	{
		F_StartIntro(); // Tails 03-03-2002
		CV_StealthSetValue(&cv_currprofile, -1);
	}

	CON_ToggleOff();

#ifdef HAVE_DISCORDRPC
	if (! dedicated)
	{
		DRPC_Init();
	}
#endif

	if (con_startup_loadprogress != LOADED_ALLDONE)
	{
		I_Error("Something is wrong with the loading bar! (got %d, expected %d)\n", con_startup_loadprogress, LOADED_ALLDONE);
		return;
	}
}

const char *D_Home(void)
{
	const char *userhome = NULL;

#ifdef ANDROID
	return "/data/data/org.srb2/";
// [UWP]: Keep game data, saves, and the log in E:\ringracers.
#elif _UWP
	return "E:\\ringracers";
#endif

	if (M_CheckParm("-home") && M_IsNextParm())
		userhome = M_GetNextParm();
	else
	{
#if !((defined (__unix__) && !defined (MSDOS)) || defined(__APPLE__) || defined (UNIXCOMMON)) && !defined (__APPLE__)
		if (FIL_FileOK(CONFIGFILENAME))
			usehome = false; // Let's NOT use home
		else
#endif
			userhome = I_GetEnv("HOME"); //Alam: my new HOME for srb2
	}
#ifdef _WIN32 //Alam: only Win32 have APPDATA and USERPROFILE
	if (!userhome && usehome) //Alam: Still not?
	{
		char *testhome = NULL;
		testhome = I_GetEnv("APPDATA");
		if (testhome != NULL
			&& (FIL_FileOK(va("%s" PATHSEP "%s" PATHSEP CONFIGFILENAME, testhome, DEFAULTDIR))))
		{
			userhome = testhome;
		}
	}
#ifndef __CYGWIN__
	if (!userhome && usehome) //Alam: All else fails?
	{
		char *testhome = NULL;
		testhome = I_GetEnv("USERPROFILE");
		if (testhome != NULL
			&& (FIL_FileOK(va("%s" PATHSEP "%s" PATHSEP CONFIGFILENAME, testhome, DEFAULTDIR))))
		{
			userhome = testhome;
		}
	}
#endif// !__CYGWIN__
#endif// _WIN32
	if (usehome) return userhome;
	else return NULL;
}

void D_TakeMapSnapshots(void)
{
	// This function sucks ass!

	const INT32 old_mode = vid.modenum;
	player_t *const player = &players[consoleplayer];
	mobj_t *newViewMobj = NULL;

	newViewMobj = P_FindObjectTypeFromTag(MT_ALTVIEWMAN, 0);
	if (newViewMobj == NULL)
	{
		// No camera? Skip.
		CONS_Alert(CONS_WARNING, M_GetText("Map %s does not have an Alternate View Point with tag 0. Unable to create thumbnails.\n"), G_BuildMapName(gamemap));
		return;
	}

	P_SetTarget(&player->awayview.mobj, newViewMobj);
	player->awayview.tics = -1;
	R_ResetViewInterpolation(0);

	camera[0].x = player->awayview.mobj->x;
	camera[0].y = player->awayview.mobj->y;
	camera[0].z = player->awayview.mobj->z;
	camera[0].angle = player->awayview.mobj->angle;
	camera[0].aiming = player->awayview.mobj->pitch;
	camera[0].subsector = player->awayview.mobj->subsector;

	// Force Software mode
	if (rendermode != 0)
	{
		setrenderneeded = 0;
		D_Display(true);
	}

	// Render snapshot at game resolution (level select)
	g_takemapthumbnail = TMT_PICTURE;
	setmodeneeded = VID_GetModeForSize(BASEVIDWIDTH, BASEVIDHEIGHT) + 1;
	D_Display(true);
	I_CaptureVideoFrame();

	// Render snapshot at 1024x1024 (rich presence)
	g_takemapthumbnail = TMT_RICHPRES;
	setmodeneeded = VID_GetModeForSize(1024, 1024) + 1;
	D_Display(true);
	I_CaptureVideoFrame();

	// Revert mode to user preference
	if (vid.modenum != old_mode)
	{
		setmodeneeded = old_mode + 1;
		D_Display(true);
	}
	g_takemapthumbnail = TMT_NO;
}

