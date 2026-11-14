//==== Half-Life 2 with GoldSrc Movement: true HL1 movement for Source SDK 2013 ====//
//
// Purpose: the Source <-> HL1 movement adapter. With -truehl1 the vendored HL1
//			SDK pm_shared.c moves the player every tick (walk, air, duck,
//			steps, water, brush ladders); CHL2GameMovement::PlayerMove
//			dispatches here. Compiled into client.dll and server.dll, so client
//			prediction runs the same code.
//
//=============================================================================//
#ifndef TRUEHL1_MOVEMENT_H
#define TRUEHL1_MOVEMENT_H
#ifdef _WIN32
#pragma once
#endif

class CGameMovement;
class CMoveData;
class CBasePlayer;	// C_BasePlayer on the client (shared_classnames.h)
class CUserCmd;

// True when the HL1 code takes this player's tick: MOVETYPE_WALK (which covers
// walking, swimming and brush ladders). False for noclip, observers, HL2
// func_useableladder ladders (MOVETYPE_LADDER, and MOVETYPE_NONE during HL2's
// forced move onto or off one), vehicles, dead players (MOVETYPE_FLYGRAVITY):
// those keep the default movement code. Only meaningful with TrueHL1_Active().
bool TrueHL1_HandlesMove( CBasePlayer *player );

// Runs one usercmd through HL1's PM_Move instead of CGameMovement::PlayerMove:
// fills the HL1 playermove_t from the player and mv, moves, writes the result
// back (the state table at the top of truehl1_movement.cpp). gm must be the
// game's CHL2GameMovement.
void TrueHL1_PlayerMove( CGameMovement *gm, CBasePlayer *player, CMoveData *mv );

// OpenAG's cl_autojump and +ducktap on one command, on the buttons the client sent,
// before anything else edits them (server: first thing in CBasePlayer::PlayerRunCommand, so a
// frozen player, the toggled duck and the map's forced / disabled buttons apply after it;
// client prediction: CPrediction::RunCommand). Reads and strips the intent bits IN_TH1_AUTOJUMP / IN_TH1_DUCKTAP
// (truehl1.h); with -truehl1 it then releases or adds IN_JUMP / IN_DUCK by OpenAG's rules
// on the player's state at the start of the command. Without -truehl1 it only strips.
void TrueHL1_ApplyInputRules( CBasePlayer *player, CUserCmd *ucmd );

// The HL1 movement settings (movevars, player hulls) are plain memory that HL1's code reads every
// tick; TrueHL1_PlayerMove compares them with the HL1 values first, puts back what differs and
// prints a console warning once per change. A game may also hand the finding on: the hook is
// called on every tick a change is found (a value kept frozen is found every tick), with
// pszWhat "HL1 MOVEVARS MEMORY EDIT: <field>" and pszDetail the values, so it can keep one
// entry per field and run. NULL (the default) = no hook.
typedef void ( *TrueHL1_TamperHook_t )( const char *pszWhat, const char *pszDetail );
void TrueHL1_SetTamperHook( TrueHL1_TamperHook_t pfnHook );

#endif // TRUEHL1_MOVEMENT_H
