#pragma once

#include "in_buttons.h"
#include "truehl1/truehl1.h"	// IN_TH1_DUCKTAP

// Ghost key state.
//
// The keys a ghost was holding: recorded per frame in run files (RunLine::keys,
// format v0x08+), carried in the online protocol, and networked to the client so
// a first-person spectator's key panel shows the GHOST's input instead of their
// own. Before this, the panel kept drawing the spectator's own keys - which
// while spectating only steer the free camera - and read as if they were the
// ghost's.
//
// This is a compact mask of its own rather than the engine's IN_ flags: the IN_
// set is 32 bits wide and mostly irrelevant here, and owning the order keeps old
// run files readable no matter what Valve does to its flags.
//
// The order below IS the file and wire format. Append only - never renumber,
// never reuse a retired bit.
enum GhostKeyBit_t
{
	GHOST_KEY_FORWARD	= 1 << 0,
	GHOST_KEY_BACK		= 1 << 1,
	GHOST_KEY_MOVELEFT	= 1 << 2,
	GHOST_KEY_MOVERIGHT	= 1 << 3,
	GHOST_KEY_JUMP		= 1 << 4,
	GHOST_KEY_DUCK		= 1 << 5,
	GHOST_KEY_USE		= 1 << 6,
	GHOST_KEY_ATTACK	= 1 << 7,
	GHOST_KEY_ATTACK2	= 1 << 8,
	GHOST_KEY_ATTACK3	= 1 << 9,	// middle mouse (only when bound to +attack3)
	GHOST_KEY_WHEELUP	= 1 << 10,
	GHOST_KEY_WHEELDOWN	= 1 << 11,
	GHOST_KEY_SPRINT	= 1 << 12,
	GHOST_KEY_RELOAD	= 1 << 13,
	GHOST_KEY_WALK		= 1 << 14,
	// Weapon slots. These are NOT buttons: pressing 1 sends a "slot1" command,
	// which never touches m_nButtons, so until now a run had no idea the number
	// row had been touched at all. The server latches the command instead - see
	// GhostKeys_NoteSlotCommand below.
	GHOST_KEY_SLOT1		= 1 << 15,
	GHOST_KEY_SLOT2		= 1 << 16,
	GHOST_KEY_SLOT3		= 1 << 17,
	GHOST_KEY_SLOT4		= 1 << 18,
	GHOST_KEY_SLOT5		= 1 << 19,
	GHOST_KEY_SLOT6		= 1 << 20,
	GHOST_KEY_SLOT7		= 1 << 21,
	GHOST_KEY_SLOT8		= 1 << 22,
};

// 23 bits in use. The mask outgrew 16 bits when the slots arrived, which is why
// the frame field, the send prop and the online float all carry 32.
#define GHOST_KEY_BITS 23

// Spare bits in CUserCmd::buttons. The engine's own flags stop at IN_ATTACK3
// (1<<25), so 26 and 27 are free for the client to fill in on its way out.
//
// The mouse wheel has no IN_ flag of its own - it arrives as a pair of one-shot
// key events and is normally bound straight to +jump. Without these two bits the
// server would never learn the wheel moved, so a ghost's key panel could not
// tell a wheel hop from a spacebar hop, which for a bunnyhop run is most of what
// there is to see.
#define IN_GH_WHEELUP	(1 << 26)
#define IN_GH_WHEELDOWN	(1 << 27)
// 28 and 29 are -truehl1's cl_autojump / +ducktap intent bits (IN_TH1_*, truehl1/truehl1.h).

#ifdef GAME_DLL
// A slot1..slot8 command just arrived from the client. Latched briefly, because
// the press is an instant and a key cell has to be visible for longer than one
// frame to be seen at all. Defined in gameinterface.cpp.
void GhostKeys_NoteSlotCommand( const char *pszCmd );
// The slot bits still latched, to be folded into the recorded mask.
unsigned int GhostKeys_SlotBits();
#endif

// CBasePlayer::m_nButtons (engine IN_ flags plus the two above) -> GhostKeyBit_t.
inline unsigned int GhostKeys_FromButtons( int nButtons )
{
	unsigned int k = 0;
	if ( nButtons & IN_FORWARD )		k |= GHOST_KEY_FORWARD;
	if ( nButtons & IN_BACK )			k |= GHOST_KEY_BACK;
	if ( nButtons & IN_MOVELEFT )		k |= GHOST_KEY_MOVELEFT;
	if ( nButtons & IN_MOVERIGHT )		k |= GHOST_KEY_MOVERIGHT;
	if ( nButtons & IN_JUMP )			k |= GHOST_KEY_JUMP;
	if ( nButtons & IN_DUCK )			k |= GHOST_KEY_DUCK;
	if ( nButtons & IN_USE )			k |= GHOST_KEY_USE;
	if ( nButtons & IN_ATTACK )			k |= GHOST_KEY_ATTACK;
	if ( nButtons & IN_ATTACK2 )		k |= GHOST_KEY_ATTACK2;
	if ( nButtons & IN_ATTACK3 )		k |= GHOST_KEY_ATTACK3;
	if ( nButtons & IN_SPEED )			k |= GHOST_KEY_SPRINT;
	if ( nButtons & IN_RELOAD )			k |= GHOST_KEY_RELOAD;
	if ( nButtons & IN_WALK )			k |= GHOST_KEY_WALK;
	if ( nButtons & IN_GH_WHEELUP )		k |= GHOST_KEY_WHEELUP;
	if ( nButtons & IN_GH_WHEELDOWN )	k |= GHOST_KEY_WHEELDOWN;
	// -truehl1: +ducktap held (the client's live keys and a demo's commands carry it as an
	// intent bit; the server turns it into IN_DUCK before m_nButtons)
	if ( nButtons & IN_TH1_DUCKTAP )	k |= GHOST_KEY_DUCK;
	return k;
}
