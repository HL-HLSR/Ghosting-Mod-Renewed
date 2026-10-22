//========= True HL1 (GoldSrc) movement for Ghosting Mod 2013 ================//
//
// Purpose: the -truehl1 launch flag and its evidence cvar.
//
//=============================================================================//
#include "cbase.h"
#include "truehl1.h"
#include "tier0/icommandline.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// -1 = not read yet. A plain static rather than a function-local one: VS2013
// has no thread-safe statics. Both DLLs read the same process command line, and
// two threads racing on the first call would store the same value.
static int s_iTrueHL1 = -1;

bool TrueHL1_Active()
{
	if ( s_iTrueHL1 < 0 )
		s_iTrueHL1 = CommandLine()->FindParm( "-truehl1" ) ? 1 : 0;
	return s_iTrueHL1 != 0;
}

#ifdef GAME_DLL

static bool s_bRestoringFlag = false;

// _gh_truehl1 only mirrors the launch flag. If anything sets it (console,
// config, server replication) it goes straight back.
static void TrueHL1_FlagChanged( IConVar *var, const char *pOldValue, float flOldValue )
{
	if ( s_bRestoringFlag )
		return;

	const int iWant = TrueHL1_Active() ? 1 : 0;
	if ( ConVarRef( var ).GetInt() == iWant )
		return;

	s_bRestoringFlag = true;
	var->SetValue( iWant );
	s_bRestoringFlag = false;
}

// Only server.dll carries the callback: when the engine links the two copies it
// keeps one callback per cvar, and prints "has multiple different change
// callbacks" at every startup if each DLL brings its own function. The copies
// are linked (both FCVAR_REPLICATED), so a set from either console reaches it.
static const FnChangeCallback_t s_pfnFlagChanged = TrueHL1_FlagChanged;

#else

static const FnChangeCallback_t s_pfnFlagChanged = NULL;

#endif

// Defined in BOTH DLLs with identical name, default and flags: the engine only
// links same-named cvars of two DLLs when both are FCVAR_REPLICATED (otherwise
// the second copy stays unlinked). The default is the flag itself, so the value
// is right from registration on.
static ConVar _gh_truehl1( "_gh_truehl1", TrueHL1_Active() ? "1" : "0",
	FCVAR_REPLICATED | FCVAR_HIDDEN | FCVAR_DONTRECORD,
	"Mirrors the -truehl1 launch parameter (read-only; for run and demo evidence).",
	s_pfnFlagChanged );
