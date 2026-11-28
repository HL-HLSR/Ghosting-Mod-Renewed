#ifndef GH_EPISODES_H
#define GH_EPISODES_H
#ifdef _WIN32
#pragma once
#endif

//=============================================================================
// gh_episodes - detects installed HL2 episodes (Episode One / Episode Two)
// in an HLSR or standalone Ghosting Mod installation and handles switching
// between base HL2 (ghostingmod), Episode One (episodic), and Episode Two (ep2)
// on both Windows and Linux.
//=============================================================================

enum GhExpansion_t
{
	GH_EXPANSION_HL2 = 0,
	GH_EXPANSION_EP1,
	GH_EXPANSION_EP2,
};

struct GhEpisodeAvailability_t
{
	bool bHl2;
	bool bEp1;
	bool bEp2;
	bool bFromHlsr;
};

// Returns which expansion this process is currently running (-game ghostingmod|episodic|ep2).
GhExpansion_t GhEpisodes_GetCurrent();

// Directory name for an expansion ("ghostingmod", "episodic", "ep2").
const char *GhEpisodes_GameDir( GhExpansion_t exp );

// Category token for the 20th Anniversary main menu ("hl2", "episodic", "ep2").
const char *GhEpisodes_CategoryName( GhExpansion_t exp );

// Target token for the HLSR presence protocol ("hl2", "ep1", "ep2").
const char *GhEpisodes_ProtocolTarget( GhExpansion_t exp );

// Scans install root (and merges authoritative HLSR presence status when available).
void GhEpisodes_Query( GhEpisodeAvailability_t &out );

// Switches to another installed expansion: via HLSR presence bridge when running
// under a compatible HLSR launcher, or by spawning a detached relaunch otherwise.
// Returns true if the switch was initiated.
bool GhEpisodes_SwitchTo( GhExpansion_t target );

// Per-frame tick (drives the HLSR switch acknowledgement / fallback timeout).
void GhEpisodes_Think();

// True while a switch to another expansion is in flight.
bool GhEpisodes_IsSwitching();

#endif // GH_EPISODES_H
