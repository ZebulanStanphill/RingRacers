// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// Copyright (C) 2025 by "Lat'".
// Copyright (C) 2025 by AJ "Tyron" Martinez.
// Copyright (C) 2025 by Kart Krew.
//
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file  k_profiles.c
/// \brief implements methods for profiles etc.

// [ZE]: Include save_file.hpp before engine headers so Windows SDK headers precede doomtype.h's boolean macro.
#include "save_file.hpp"
#include "m_bench.h" // [ZE]: Benchmark races use temporary progress.

#include <algorithm>
#include <filesystem>
#include <exception>

#include <fmt/format.h>

#include "core/string.h"
#include "core/vector.hpp"
#include "io/streams.hpp"
#include "doomtype.h"
#include "d_main.h" // pandf
#include "byteptr.h" // READ/WRITE macros
#include "p_saveg.h" // savebuffer_t
#include "m_misc.h" //FIL_WriteFile()
#include "k_profiles.h"
#include "z_zone.h"
#include "r_skins.h"
#include "monocypher/monocypher.h"
#include "stun.h"
#include "k_color.h"
#include "command.h"

extern "C" {
extern consvar_t cv_dummyprofilefov, cv_fov[MAXSPLITSCREENPLAYERS];

CV_PossibleValue_t lastprofile_cons_t[] = {{-1, "MIN"}, {MAXPROFILES, "MAX"}, {0, NULL}};
}

// List of all the profiles.
static profile_t *profilesList[MAXPROFILES+1]; // +1 because we're gonna add a default "GUEST' profile.
static UINT8 numprofiles = 0; // # of loaded profiles

// [ZE]: Reading and writing ringprofiles.prf, so that a power loss, a hard restart, or a pulled USB drive can't destroy
// it (save_file.hpp). The file is "RINGPRFL", four reserved zeros, and the profiles in UBJSON.
static constexpr unsigned char kProfilesHeader[12] = {'R', 'I', 'N', 'G', 'P', 'R', 'F', 'L', 0, 0, 0, 0};

// Parses a whole profiles file, so that a damaged one can be told apart before it is loaded or kept as the backup
static bool PR_ParseProfilesFile(const unsigned char *data, size_t size, srb2::ProfilesJson &out, std::string &error)
{
	if (size < sizeof kProfilesHeader || memcmp(data, kProfilesHeader, sizeof kProfilesHeader) != 0)
	{
		error = "Header is incompatible";
		return false;
	}
	try
	{
		const auto *ubjson = reinterpret_cast<const std::byte *>(data + sizeof kProfilesHeader);
		srb2::JsonValue parsed = srb2::JsonValue::from_ubjson(tcb::span<const std::byte>(ubjson, size - sizeof kProfilesHeader));
		srb2::ProfilesJson js;
		from_json(parsed, js);
		out = std::move(js);
	}
	catch (const std::exception &ex)
	{
		error = ex.what();
		return false;
	}
	catch (...)
	{
		error = "Unknown error";
		return false;
	}
	return true;
}

// Upstream renamed the profiles to ringprofiles.prf.bak and then wrote a new file in place, so a write cut off left a
// damaged ringprofiles.prf (that the next save would then make the backup), and a failed write ended the game. The
// whole file is now written to a .tmp, flushed to the disk, and renamed into place, after the previous file (if whole)
// is copied to the backup. A failed save changes nothing on the disk, so it is reported instead.
static void PR_WriteProfilesFile(const srb2::Vector<std::byte> &ubjson)
{
	std::vector<unsigned char> buffer(std::begin(kProfilesHeader), std::end(kProfilesHeader));
	const auto *ubjsonbytes = reinterpret_cast<const unsigned char *>(ubjson.data());
	buffer.insert(buffer.end(), ubjsonbytes, ubjsonbytes + ubjson.size());

	const std::string path = srb2::format("{}/{}", srb2home, PROFILESFILE).c_str();
	const save_file::SaveResult saved = save_file::SaveWithBackup(path, buffer.data(), buffer.size(),
		[](const unsigned char *data, size_t size, std::string &error)
		{
			srb2::ProfilesJson discard;
			return PR_ParseProfilesFile(data, size, discard, error);
		});
	if (!saved.ok)
	{
		CONS_Alert(CONS_ERROR, "Couldn't save profiles. Are you out of disk space / playing in a protected folder? The previous profiles file is unchanged. %s\n", saved.error.c_str());
	}
	else if (!saved.warning.empty())
	{
		CONS_Alert(CONS_WARNING, "Saved profiles, but couldn't update %s.bak: %s\n", PROFILESFILE, saved.warning.c_str());
	}
}

// Upstream read ringprofiles.prf alone and ended the game if it was damaged. A damaged or missing file is now replaced
// by ringprofiles.prf.bak when that one is whole, with a warning. A read error stops loading without replacing anything.
// False when neither file exists.
static bool PR_ReadProfilesFile(srb2::ProfilesJson &js)
{
	const std::string path = srb2::format("{}/{}", srb2home, PROFILESFILE).c_str();
	const save_file::LoadResult loaded = save_file::LoadWithBackup(path,
		[&js](const unsigned char *data, size_t size, std::string &error)
		{
			return PR_ParseProfilesFile(data, size, js, error);
		});
	switch (loaded.status)
	{
		case save_file::LoadStatus::kLoaded:
			break;
		case save_file::LoadStatus::kRecovered:
			CONS_Alert(CONS_WARNING, "%s was damaged or missing (%s). Loaded the profiles from %s.bak instead.\n",
				PROFILESFILE, loaded.error.c_str(), PROFILESFILE);
			if (!loaded.restoreerror.empty())
			{
				CONS_Alert(CONS_WARNING, "Couldn't write the recovered profiles back to %s: %s\n",
					PROFILESFILE, loaded.restoreerror.c_str());
			}
			break;
		case save_file::LoadStatus::kNotFound:
			return false;
		case save_file::LoadStatus::kUnreadable:
			I_Error("Could not read the profiles. The file was not replaced.\n"
				"Check the drive and file permissions, or move the file aside to try its backup.\n\n%s", loaded.error.c_str());
			return false;
		case save_file::LoadStatus::kFailed:
			I_Error("Could not load profiles. To start fresh, move both %s and %s.bak out of %s if present.\n\n"
				"Profiles: %s\nBackup: %s", PROFILESFILE, PROFILESFILE, srb2home,
				loaded.error.c_str(), loaded.backuperror.c_str());
			return false;
	}
	return true;
}

INT32 PR_GetNumProfiles(void)
{
	return numprofiles;
}

static void PR_GenerateProfileKeys(profile_t *newprofile)
{
	static uint8_t seed[32];
	csprng(seed, 32);
	crypto_eddsa_key_pair(newprofile->secret_key, newprofile->public_key, seed);
}

profile_t* PR_MakeProfile(
	const char *prname,
	const char *pname,
	const char *sname, const UINT16 col,
	const char *fname, const UINT16 fcol,
	INT32 controlarray[num_gamecontrols][MAXINPUTMAPPING],
	boolean guest)
{
	profile_t *newprofile = static_cast<profile_t*>(Z_Calloc(sizeof(profile_t), PU_STATIC, NULL));

	newprofile->version = PROFILEVER;

	memset(newprofile->secret_key, 0, sizeof(newprofile->secret_key));
	memset(newprofile->public_key, 0, sizeof(newprofile->public_key));

	if (!guest)
	{
		PR_GenerateProfileKeys(newprofile);
	}

	strcpy(newprofile->profilename, prname);
	newprofile->profilename[sizeof newprofile->profilename - 1] = '\0';

	strcpy(newprofile->skinname, sname);
	strcpy(newprofile->playername, pname);
	newprofile->color = col;

	strcpy(newprofile->follower, fname);
	newprofile->followercolor = fcol;
	newprofile->kickstartaccel = false;
	newprofile->autoroulette = false;
	newprofile->litesteer = false;
	newprofile->strictfastfall = false;
	newprofile->descriptiveinput = 1;
	newprofile->autoring = false;
	newprofile->rumble = true;
	newprofile->fov = atoi(cv_dummyprofilefov.defaultvalue);

	// Copy from gamecontrol directly as we'll be setting controls up directly in the profile.
	memcpy(newprofile->controls, controlarray, sizeof(newprofile->controls));

	newprofile->wins = 0;
	newprofile->rounds = 0;

	return newprofile;
}

profile_t* PR_MakeProfileFromPlayer(const char *prname, const char *pname, const char *sname, const UINT16 col, const char *fname, UINT16 fcol, UINT8 pnum)
{
	// Generate profile using the player's gamecontrol, as we set them directly when making profiles from menus.
	profile_t *newprofile = PR_MakeProfile(prname, pname, sname, col, fname, fcol, gamecontrol[pnum], false);

	// Player bound cvars:
	newprofile->kickstartaccel = cv_kickstartaccel[pnum].value;
	newprofile->autoroulette = cv_autoroulette[pnum].value;
	newprofile->litesteer = cv_litesteer[pnum].value;
	newprofile->strictfastfall = cv_strictfastfall[pnum].value;
	newprofile->descriptiveinput = cv_descriptiveinput[pnum].value;
	newprofile->autoring = cv_autoring[pnum].value;
	newprofile->rumble = cv_rumble[pnum].value;
	newprofile->fov = cv_fov[pnum].value / FRACUNIT;

	return newprofile;
}

boolean PR_AddProfile(profile_t *p)
{
	if (numprofiles < MAXPROFILES+1)
	{
		profilesList[numprofiles] = p;
		numprofiles++;

		CONS_Printf("Profile '%s' added\n", p->profilename);

		return true;
	}
	else
		return false;
}

profile_t* PR_GetProfile(INT32 num)
{
	if (num < numprofiles)
		return profilesList[num];
	else
		return NULL;
}

boolean PR_DeleteProfile(INT32 num)
{
	UINT8 i;
	profile_t* sacrifice;

	if (num <= 0 || num > numprofiles)
	{
		return false;
	}

	sacrifice = profilesList[num];

	// If we're deleting inbetween profiles, move everything.
	if (num < numprofiles)
	{
		for (i = num; i < numprofiles-1; i++)
		{
			profilesList[i] = profilesList[i+1];
		}

		// Make sure to move cv_lastprofile (and title/current profile) values as well!
		for (i = 0; i < MAXSPLITSCREENPLAYERS+2; i++)
		{
			consvar_t *cv;

			if (i < MAXSPLITSCREENPLAYERS)
				cv = &cv_lastprofile[i];
			else if (i == MAXSPLITSCREENPLAYERS)
				cv = &cv_ttlprofilen;
			else
				cv = &cv_currprofile;

			if (cv->value < num)
			{
				// Not affected.
				continue;
			}

			if (cv->value > num)
			{
				// Shift our lastprofile number down to match the new order.
				CV_StealthSetValue(cv, cv->value-1);
				continue;
			}

			if (cv != &cv_currprofile)
			{
				// There's no hope for it. If we were on the deleted profile, default back to guest.
				CV_StealthSetValue(cv, PROFILE_GUEST);
				continue;
			}

			// Oh boy, now we're really in for it.
			CV_StealthSetValue(cv, -1);
		}
	}

	// In any case, delete the last profile as well.
	profilesList[numprofiles] = NULL;
	numprofiles--;

	PR_SaveProfiles();

	// Finally, clear up our memory!
	Z_Free(sacrifice);

	return true;
}

void PR_InitNewProfile(void)
{
	char pname[PROFILENAMELEN+1] = "PRF";
	profile_t *dprofile;
	UINT8 usenum = numprofiles-1;
	UINT8 i;
	boolean nameok = false;

	pname[4] = '\0';

	// When deleting profile, it's possible to do some pretty wacko stuff that would lead a new fresh profile to share the same name as another profile we have never changed the name of.
	// This could become an infinite loop if MAXPROFILES >= 26.
	while (!nameok)
	{
		pname[3] = 'A'+usenum;

		for (i = 0; i < numprofiles; i++)
		{
			profile_t *pr = PR_GetProfile(i);
			if (!strcmp(pr->profilename, pname))
			{
				usenum++;
				if (pname[3] == 'Z')
					usenum = 0;

				break;
			}

			// if we got here, then it means the name is okay!
			if (i == numprofiles-1)
				nameok = true;
		}
	}

	dprofile = PR_MakeProfile(
		pname,
		PROFILEDEFAULTPNAME,
		PROFILEDEFAULTSKIN, PROFILEDEFAULTCOLOR,
		PROFILEDEFAULTFOLLOWER, PROFILEDEFAULTFOLLOWERCOLOR,
		gamecontroldefault,
		false
	);
	PR_AddProfile(dprofile);
}

void PR_SaveProfiles(void)
{
	// [ZE]: A bot can finish a race for the local profile during a benchmark.
	if (M_BenchIsActive())
		return;

	namespace fs = std::filesystem;
	using namespace srb2;
	namespace io = srb2::io;

	if (profilesList[PROFILE_GUEST] == NULL)
	{
		// Profiles have not been loaded yet, don't overwrite with garbage.
		return;
	}

	ProfilesJson ng{};

	for (size_t i = 1; i < numprofiles; i++)
	{
		ProfileJson jsonprof;
		profile_t* cprof = profilesList[i];

		jsonprof.version = PROFILEVER;
		jsonprof.profilename = String(cprof->profilename);
		std::copy(std::begin(cprof->public_key), std::end(cprof->public_key), std::begin(jsonprof.publickey));
		std::copy(std::begin(cprof->secret_key), std::end(cprof->secret_key), std::begin(jsonprof.secretkey));
		jsonprof.playername = String(cprof->playername);
		jsonprof.skinname = String(cprof->skinname);
		jsonprof.colorname = String(skincolors[cprof->color].name);
		jsonprof.followername = String(cprof->follower);
		if (cprof->followercolor == FOLLOWERCOLOR_MATCH)
		{
			jsonprof.followercolorname = "Match";
		}
		else if (cprof->followercolor == FOLLOWERCOLOR_OPPOSITE)
		{
			jsonprof.followercolorname = "Opposite";
		}
		else if (cprof->followercolor == SKINCOLOR_NONE)
		{
			jsonprof.followercolorname = "Default";
		}
		else if (cprof->followercolor >= numskincolors)
		{
			jsonprof.followercolorname = String();
		}
		else
		{
			jsonprof.followercolorname = String(skincolors[cprof->followercolor].name);
		}
		jsonprof.records.wins = cprof->wins;
		jsonprof.records.rounds = cprof->rounds;
		jsonprof.preferences.kickstartaccel = cprof->kickstartaccel;
		jsonprof.preferences.autoroulette = cprof->autoroulette;
		jsonprof.preferences.litesteer = cprof->litesteer;
		jsonprof.preferences.strictfastfall = cprof->strictfastfall;
		jsonprof.preferences.descriptiveinput = cprof->descriptiveinput;
		jsonprof.preferences.autoring = cprof->autoring;
		jsonprof.preferences.rumble = cprof->rumble;
		jsonprof.preferences.fov = cprof->fov;

		// [ZE]: Preserve the upstream controls list length and order.
		for (size_t j = 0; j < num_vanilla_gamecontrols; j++)
		{
			srb2::Vector<int32_t> mappings;
			for (size_t k = 0; k < MAXINPUTMAPPING; k++)
			{
				mappings.push_back(cprof->controls[j][k]);
			}
			jsonprof.controls.emplace_back(std::move(mappings));
		}

		// [ZE]: Save fork mappings by name, including unbound controls.
		for (INT32 j = num_vanilla_gamecontrols; j < num_gamecontrols; j++)
		{
			auto& mappings = jsonprof.zecontrols[G_GameControlName(j)];
			for (size_t k = 0; k < MAXINPUTMAPPING; k++)
			{
				mappings.push_back(cprof->controls[j][k]);
			}
		}

		ng.profiles.emplace_back(std::move(jsonprof));
	}

	JsonValue ngv;
	to_json(ngv, ng);
	Vector<std::byte> ubjson = ngv.to_ubjson();

	// [ZE]: Written whole to a .tmp and renamed into place, with a whole previous file kept as the backup.
	PR_WriteProfilesFile(ubjson);
}

void PR_LoadProfiles(void)
{
	namespace fs = std::filesystem;
	using namespace srb2;
	namespace io = srb2::io;

	profile_t *dprofile = PR_MakeProfile(
		PROFILEDEFAULTNAME,
		PROFILEDEFAULTPNAME,
		PROFILEDEFAULTSKIN, PROFILEDEFAULTCOLOR,
		PROFILEDEFAULTFOLLOWER, PROFILEDEFAULTFOLLOWERCOLOR,
		gamecontroldefault,
		true
	);

	// [ZE]: Read and checked whole, falling back to the backup (PR_ReadProfilesFile).
	ProfilesJson js;
	if (!PR_ReadProfilesFile(js))
	{
		PR_AddProfile(dprofile);
		return;
	}
	// [ZE]: Upstream's reading and parsing, which were here, are in PR_ReadProfilesFile.

	numprofiles = js.profiles.size() + 1; // 1 for guest
	if (numprofiles > MAXPROFILES+1)
	{
		numprofiles = MAXPROFILES+1;
	}

	for (size_t i = 1; i < numprofiles; i++)
	{
		bool converted = false;
		auto& jsprof = js.profiles[i - 1];
		profile_t* newprof = static_cast<profile_t*>(Z_Calloc(sizeof(profile_t), PU_STATIC, NULL));
		profilesList[i] = newprof;

		newprof->version = jsprof.version;
		strlcpy(newprof->profilename, jsprof.profilename.c_str(), sizeof(newprof->profilename));
		memcpy(newprof->public_key, jsprof.publickey.data(), sizeof(newprof->public_key));
		memcpy(newprof->secret_key, jsprof.secretkey.data(), sizeof(newprof->secret_key));

		strlcpy(newprof->playername, jsprof.playername.c_str(), sizeof(newprof->playername));
		strlcpy(newprof->skinname, jsprof.skinname.c_str(), sizeof(newprof->skinname));
		newprof->color = PROFILEDEFAULTCOLOR;
		for (size_t c = 0; c < numskincolors; c++)
		{
			if (jsprof.colorname == skincolors[c].name && K_ColorUsable(static_cast<skincolornum_t>(c), false, false))
			{
				newprof->color = c;
				break;
			}
		}

		strlcpy(newprof->follower, jsprof.followername.c_str(), sizeof(newprof->follower));
		newprof->followercolor = PROFILEDEFAULTFOLLOWERCOLOR;
		if (jsprof.followercolorname == "Match")
		{
			newprof->followercolor = FOLLOWERCOLOR_MATCH;
		}
		else if (jsprof.followercolorname == "Opposite")
		{
			newprof->followercolor = FOLLOWERCOLOR_OPPOSITE;
		}
		else if (jsprof.followercolorname == "Default")
		{
			newprof->followercolor = SKINCOLOR_NONE;
		}
		else if (!jsprof.followercolorname.empty())
		{
			for (size_t c = 0; c < numskincolors; c++)
			{
				if (jsprof.followercolorname == skincolors[c].name && K_ColorUsable(static_cast<skincolornum_t>(c), false, false))
				{
					newprof->followercolor = c;
					break;
				}
			}
		}

		newprof->wins = jsprof.records.wins;
		newprof->rounds = jsprof.records.rounds;
		newprof->kickstartaccel = jsprof.preferences.kickstartaccel;
		newprof->autoroulette = jsprof.preferences.autoroulette;
		newprof->litesteer = jsprof.preferences.litesteer;
		newprof->strictfastfall = jsprof.preferences.strictfastfall;
		newprof->descriptiveinput = jsprof.preferences.descriptiveinput;
		newprof->autoring = jsprof.preferences.autoring;
		newprof->rumble = jsprof.preferences.rumble;
		newprof->fov = jsprof.preferences.fov;

		try
		{
			// [ZE]: Only the upstream controls have positions in the list.
			for (size_t j = 0; j < num_vanilla_gamecontrols; j++)
			{
				if (jsprof.controls.size() <= j)
				{
					for (size_t k = 0; k < MAXINPUTMAPPING; k++)
					{
						newprof->controls[j][k] = gamecontroldefault[j][k];
					}
					continue;
				}

				auto& mappings = jsprof.controls.at(j);
				for (size_t k = 0; k < MAXINPUTMAPPING; k++)
				{
					if (mappings.size() <= k)
					{
						newprof->controls[j][k] = 0;
						continue;
					}
					newprof->controls[j][k] = mappings.at(k);
				}
			}

			// [ZE]: Read fork controls by name, using defaults for missing bindings.
			for (INT32 j = num_vanilla_gamecontrols; j < num_gamecontrols; j++)
			{
				const auto binding = jsprof.zecontrols.find(G_GameControlName(j));
				for (size_t k = 0; k < MAXINPUTMAPPING; k++)
				{
					if (binding == jsprof.zecontrols.end())
						newprof->controls[j][k] = gamecontroldefault[j][k];
					else
						newprof->controls[j][k] = k < binding->second.size() ? binding->second.at(k) : 0;
				}
			}
		}
		catch (const std::out_of_range& ex)
		{
			I_Error("Profile '%s' controls are corrupt", jsprof.playername.c_str());
			return;
		}

		if (jsprof.version == 1)
		{
			// Version 1 -> 2:
			// - litesteer is now off by default, reset old profiles
			newprof->litesteer = false;

			// - fov is now 100 by default, reset if it was left at 90 (old default)
			if (newprof->fov == 90)
			{
				newprof->fov = 100;
			}

			auto unbound = [](const INT32* map)
			{
				INT32 zero[MAXINPUTMAPPING] = {};
				return !memcmp(map, zero, sizeof zero);
			};
			if (unbound(newprof->controls[gc_talk]))
			{
				// - unbound talk control gets reset to default
				memcpy(newprof->controls[gc_talk], gamecontroldefault[gc_talk], sizeof newprof->controls[gc_talk]);
			}

			converted = true;
		}

		if (jsprof.version < 3)
		{
			// Version 2 -> 3:
			// - Auto Roulette is turned off again so people have to see the warning message
			newprof->autoroulette = false;

			converted = true;
		}

		if (jsprof.version < 4)
		{
			newprof->descriptiveinput = 1;
			converted = true;
		}

		if (converted)
		{
			CONS_Printf("Profile '%s' was converted from version %d to version %d\n",
				newprof->profilename, jsprof.version, PROFILEVER);
		}
	}

	profilesList[PROFILE_GUEST] = dprofile;
}

static void PR_ApplyProfile_Appearance(profile_t *p, UINT8 playernum)
{
	CV_StealthSet(&cv_skin[playernum], p->skinname);
	CV_StealthSetValue(&cv_playercolor[playernum], p->color);
	CV_StealthSet(&cv_playername[playernum], p->playername);

	// Followers
	CV_StealthSet(&cv_follower[playernum], p->follower);
	CV_StealthSetValue(&cv_followercolor[playernum], p->followercolor);
}

static void PR_ApplyProfile_Settings(profile_t *p, UINT8 playernum)
{
	// toggles -- be sure to also adjust M_ProfileEditApply
	CV_StealthSetValue(&cv_kickstartaccel[playernum], p->kickstartaccel);
	CV_StealthSetValue(&cv_autoroulette[playernum], p->autoroulette);
	CV_StealthSetValue(&cv_litesteer[playernum], p->litesteer);
	CV_StealthSetValue(&cv_strictfastfall[playernum], p->strictfastfall);
	CV_StealthSetValue(&cv_descriptiveinput[playernum], p->descriptiveinput);
	CV_StealthSetValue(&cv_autoring[playernum], p->autoring);
	CV_StealthSetValue(&cv_rumble[playernum], p->rumble);
	CV_StealthSetValue(&cv_fov[playernum], p->fov);

	// set controls...
	G_ApplyControlScheme(playernum, p->controls);
}

static void PR_ApplyProfile_Memory(UINT8 profilenum, UINT8 playernum)
{
	// set memory cvar
	CV_StealthSetValue(&cv_lastprofile[playernum], profilenum);

	// If we're doing this on P1, also change current profile.
	if (playernum == 0)
	{
		CV_StealthSetValue(&cv_currprofile, profilenum);
	}
}

void PR_ApplyProfile(UINT8 profilenum, UINT8 playernum)
{
	profile_t *p = PR_GetProfile(profilenum);

	// this CAN happen!!
	if (dedicated || p == NULL)
	{
		if (!dedicated)
			CONS_Printf("Profile '%d' could not be loaded as it does not exist. Guest Profile will be loaded instead.\n", profilenum);
		profilenum = 0; // make sure to set this so that the cvar is set properly.
		p = PR_GetProfile(profilenum);
	}

	PR_ApplyProfile_Appearance(p, playernum);
	PR_ApplyProfile_Settings(p, playernum);
	PR_ApplyProfile_Memory(profilenum, playernum);
}

void PR_ApplyProfileLight(UINT8 profilenum, UINT8 playernum)
{
	profile_t *p = PR_GetProfile(profilenum);

	// this CAN happen!!
	if (p == NULL)
	{
		// no need to be as loud...
		profilenum = 0; // make sure to set this so that the cvar is set properly.
		p = PR_GetProfile(profilenum);
	}

	PR_ApplyProfile_Appearance(p, playernum);
}

void PR_ApplyProfileToggles(UINT8 profilenum, UINT8 playernum)
{
	profile_t *p = PR_GetProfile(profilenum);

	// this CAN happen!!
	if (p == NULL)
	{
		// no need to be as loud...
		profilenum = 0; // make sure to set this so that the cvar is set properly.
		p = PR_GetProfile(profilenum);
	}

	PR_ApplyProfile_Settings(p, playernum);
}

void PR_ApplyProfilePretend(UINT8 profilenum, UINT8 playernum)
{
	profile_t *p = PR_GetProfile(profilenum);

	// this CAN happen!!
	if (dedicated || p == NULL)
	{
		if (!dedicated)
			CONS_Printf("Profile '%d' could not be loaded as it does not exist. Guest Profile will be loaded instead.\n", profilenum);
		profilenum = 0; // make sure to set this so that the cvar is set properly.
		p = PR_GetProfile(profilenum);
	}

	PR_ApplyProfile_Memory(profilenum, playernum);
}

UINT8 PR_GetProfileNum(profile_t *p)
{
	UINT8 i;
	for (i = 0; i < MAXPROFILES+1; i++)
	{
		profile_t *comp = PR_GetProfile(i);
		if (comp == p)
			return i;
	}
	return 0;
}

SINT8 PR_ProfileUsedBy(profile_t *p)
{
	UINT8 i;
	UINT8 prn = PR_GetProfileNum(p);

	for (i = 0; i < MAXSPLITSCREENPLAYERS; i++)
	{
		if (prn == cv_lastprofile[i].value)
			return i;
	}

	return -1;
}

profile_t *PR_GetPlayerProfile(player_t *player)
{
	const UINT8 playerNum = (player - players);
	UINT8 i;

	if (demo.playback)
	{
		return NULL;
	}

	for (i = 0; i <= splitscreen; i++)
	{
		if (playerNum == g_localplayers[i])
		{
			return PR_GetProfile(cv_lastprofile[i].value);
		}
	}

	return NULL;
}

profile_t *PR_GetLocalPlayerProfile(INT32 player)
{
	if (player >= MAXSPLITSCREENPLAYERS)
		return NULL;
	return PR_GetProfile(cv_lastprofile[player].value);
}

boolean PR_IsLocalPlayerGuest(INT32 player)
{
	return !(cv_lastprofile[player].value);
}

static char rrid_buf[256];

char *GetPrettyRRID(const unsigned char *bin, boolean brief)
{
	size_t i;
	size_t len = PUBKEYLENGTH;

	if (brief)
		len = 8;

	if (bin == NULL || len == 0)
		return NULL;

	for (i=0; i<len; i++)
	{
		rrid_buf[i*2]   = "0123456789ABCDEF"[bin[i] >> 4];
		rrid_buf[i*2+1] = "0123456789ABCDEF"[bin[i] & 0x0F];
	}

	rrid_buf[len*2] = '\0';

	return rrid_buf;
}

unsigned char *FromPrettyRRID(unsigned char *bin, const char *text)
{
	size_t i;
	size_t len = PUBKEYLENGTH * 2;

	if (strlen(text) != len)
		return NULL;

	for (i = 0; i < len; i += 2)
	{
		char byt[3] = { text[i], text[i+1], '\0' };
		char *p;

		bin[i/2] = strtol(byt, &p, 16);

		if (*p) // input is not hexadecimal
			return NULL;
	}

	return bin;
}


static char allZero[PUBKEYLENGTH];

boolean PR_IsKeyGuest(uint8_t *key)
{
	//memset(allZero, 0, PUBKEYLENGTH); -- not required, allZero is 0's
	return (memcmp(key, allZero, PUBKEYLENGTH) == 0);
}
