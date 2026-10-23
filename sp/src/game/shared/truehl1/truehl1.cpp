//==== Half-Life 2 with GoldSrc Movement: true HL1 movement for Source SDK 2013 ====//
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

// _gh_truehl1 only mirrors the launch flag and must always read exactly "1" or
// "0". If anything sets it (console, config, server replication) it goes
// straight back. The comparison is on the string: "0.5", "1.9" and "1abc" parse
// to the same int as the flag but are not the value we publish. The restoring
// SetValue re-enters this callback, finds the string equal and returns.
static void TrueHL1_FlagChanged( IConVar *var, const char *pOldValue, float flOldValue )
{
	const char *pszWant = TrueHL1_Active() ? "1" : "0";
	if ( !Q_strcmp( ConVarRef( var ).GetString(), pszWant ) )
		return;

	var->SetValue( pszWant );	// the string overload: SetValue( int ) returns early when the int value already matches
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
static ConVar s_cvTrueHL1( "_gh_truehl1", TrueHL1_Active() ? "1" : "0",
	FCVAR_REPLICATED | FCVAR_HIDDEN | FCVAR_DONTRECORD,
	"Mirrors the -truehl1 launch parameter (read-only; for run and demo evidence).",
	s_pfnFlagChanged );
