// Which launch-line tokens the other game's process inherits at an episode switch (gh_episodes.cpp). Pure: no
// engine headers, so tools\episodes\episodes_args_tests.cpp checks it.
#pragma once
#include <string.h>

// keep[i] says whether argv[i] goes into the new launch line (argv[0], the program, never does: the caller adds
// its own). Dropped: -game with its value, and every +command with its arguments - `+load quick`, `+map x`,
// `+gh_playdemo run` would run again in the other game, where the save, map or run is another one's.
// shortcut: an argument of a +command that itself starts with '-' (`+sensitivity -5`) is read as an option and
// kept; give +commands their own rule if a launch line ever needs that.
inline void GhEpArgs_Keep( const char *const *argv, int argc, bool *keep )
{
	bool bPlusArguments = false;
	for ( int i = 0; i < argc; ++i )
	{
		const char *a = argv[i] ? argv[i] : "";
		keep[i] = false;
		if ( i == 0 || !a[0] )
			continue;
		if ( a[0] == '+' )
		{
			bPlusArguments = true;
			continue;
		}
		if ( a[0] == '-' )
		{
			bPlusArguments = false;
#ifdef _WIN32
			const bool bGame = _stricmp( a, "-game" ) == 0;
#else
			const bool bGame = strcasecmp( a, "-game" ) == 0;
#endif
			if ( bGame )
			{
				if ( i + 1 < argc )
					keep[++i] = false;
				continue;
			}
			keep[i] = true;
			continue;
		}
		keep[i] = !bPlusArguments;	// the value of an option that stays
	}
}
