#pragma once

// Ghost weapon table - maps the compact weapon id carried in run files
// (RunLine::weapon, format v0x04+) and in the online protocol (trailing byte of
// the runline packet) to a display name for the spectator HUD and the v_ model
// shown to a first-person spectator. Id 0 = no/unknown weapon. Order is the
// wire format - only append, never reorder or remove entries.

struct GhostWeaponInfo {
	const char* classname;	// player weapon classname the id is derived from
	const char* display;	// spectator HUD label
	const char* viewmodel;	// v_ model shown while spectating in first person (empty = none)
	const char* firesound;	// soundscript played when the ghost fires (empty = silent)
};

static const GhostWeaponInfo g_GhostWeapons[] = {
	{ "",                    "",             "",                               ""                       }, // 0 = none
	{ "weapon_crowbar",      "Crowbar",      "models/weapons/v_crowbar.mdl",   "Weapon_Crowbar.Single"  },
	{ "weapon_physcannon",   "Gravity Gun",  "models/weapons/v_physcannon.mdl","Weapon_PhysCannon.Launch" },
	{ "weapon_pistol",       "Pistol",       "models/weapons/v_pistol.mdl",    "Weapon_Pistol.Single"   },
	{ "weapon_357",          ".357 Magnum",  "models/weapons/v_357.mdl",       "Weapon_357.Single"      },
	{ "weapon_smg1",         "SMG",          "models/weapons/v_smg1.mdl",      "Weapon_SMG1.Single"     },
	{ "weapon_ar2",          "AR2",          "models/weapons/v_irifle.mdl",    "Weapon_AR2.Single"      },
	{ "weapon_shotgun",      "Shotgun",      "models/weapons/v_shotgun.mdl",   "Weapon_Shotgun.Single"  },
	{ "weapon_crossbow",     "Crossbow",     "models/weapons/v_crossbow.mdl",  "Weapon_Crossbow.Single" },
	{ "weapon_frag",         "Grenade",      "models/weapons/v_grenade.mdl",   ""                       },
	{ "weapon_rpg",          "RPG",          "models/weapons/v_rpg.mdl",       "Weapon_RPG.Single"      },
	{ "weapon_slam",         "SLAM",         "models/weapons/v_slam.mdl",      ""                       },
	{ "weapon_bugbait",      "Bugbait",      "models/weapons/v_bugbait.mdl",   ""                       },
	{ "weapon_stunstick",    "Stunstick",    "models/weapons/v_stunstick.mdl", "Weapon_StunStick.Swing" },
	{ "weapon_alyxgun",      "Alyx Gun",     "",                               ""                       },
	{ "weapon_annabelle",    "Annabelle",    "",                               ""                       },
};

#define GHOST_WEAPON_COUNT ( (int)( sizeof( g_GhostWeapons ) / sizeof( g_GhostWeapons[0] ) ) )

inline int GhostWeapon_IdFromClassname( const char* classname )
{
	if ( !classname || !classname[0] )
		return 0;
	for ( int i = 1; i < GHOST_WEAPON_COUNT; i++ )
	{
		if ( !Q_stricmp( g_GhostWeapons[i].classname, classname ) )
			return i;
	}
	return 0;
}

inline const char* GhostWeapon_DisplayName( int id )
{
	if ( id <= 0 || id >= GHOST_WEAPON_COUNT )
		return "";
	return g_GhostWeapons[id].display;
}

inline const char* GhostWeapon_ViewModel( int id )
{
	if ( id <= 0 || id >= GHOST_WEAPON_COUNT )
		return "";
	return g_GhostWeapons[id].viewmodel;
}

inline const char* GhostWeapon_FireSound( int id )
{
	if ( id <= 0 || id >= GHOST_WEAPON_COUNT )
		return "";
	return g_GhostWeapons[id].firesound;
}
