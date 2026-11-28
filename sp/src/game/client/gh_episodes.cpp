//=============================================================================
// gh_episodes - HLSR & standalone episode discovery and switching (Win + Linux).
//=============================================================================
#include "cbase.h"

#ifdef WIN32
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#pragma warning(pop)
#undef PostMessage
#undef SendMessage
#undef CreateFont
#undef GetClassName
#undef CreateEvent
#else
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "gh_episodes.h"
#include "gh_presence.h"
#include "tier0/icommandline.h"
#include "tier1/strtools.h"
#include "tier1/utlvector.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static bool s_bSwitching = false;
static bool s_bWaitingLauncherAck = false;
static GhExpansion_t s_SwitchTarget = GH_EXPANSION_HL2;
static double s_flSwitchDeadline = 0.0;

//-----------------------------------------------------------------------------
// Cross-platform filesystem helpers (never touch engine search paths, because
// sibling episode folders episodic/ and ep2/ live outside ghostingmod/'s VPK
// mount list).
//-----------------------------------------------------------------------------
static bool GhEp_FileExists( const char *pszPath )
{
	if ( !pszPath || !pszPath[0] )
		return false;
#ifdef WIN32
	DWORD attr = GetFileAttributesA( pszPath );
	return ( attr != INVALID_FILE_ATTRIBUTES ) && !( attr & FILE_ATTRIBUTE_DIRECTORY );
#else
	struct stat st;
	return stat( pszPath, &st ) == 0 && S_ISREG( st.st_mode );
#endif
}

static bool GhEp_DirExists( const char *pszPath )
{
	if ( !pszPath || !pszPath[0] )
		return false;
#ifdef WIN32
	DWORD attr = GetFileAttributesA( pszPath );
	return ( attr != INVALID_FILE_ATTRIBUTES ) && ( ( attr & FILE_ATTRIBUTE_DIRECTORY ) != 0 );
#else
	struct stat st;
	return stat( pszPath, &st ) == 0 && S_ISDIR( st.st_mode );
#endif
}

static void GhEp_JoinPath( char *pOut, int nOutSize, const char *pszBase, const char *pszSub )
{
	char szBase[MAX_PATH];
	Q_strncpy( szBase, pszBase ? pszBase : "", sizeof( szBase ) );
	int nLen = Q_strlen( szBase );
	while ( nLen > 1 && ( szBase[nLen - 1] == '/' || szBase[nLen - 1] == '\\' ) )
		szBase[--nLen] = 0;

#ifdef WIN32
	Q_snprintf( pOut, nOutSize, "%s\\%s", szBase, pszSub );
	for ( char *p = pOut; *p; ++p )
	{
		if ( *p == '/' )
			*p = '\\';
	}
#else
	Q_snprintf( pOut, nOutSize, "%s/%s", szBase, pszSub );
#endif
}

// Mirrors HLSR's episodes::has_gameinfo: case-insensitive check for gameinfo.txt
// (on Linux some episode archives ship GameInfo.txt).
static bool GhEp_HasGameInfo( const char *pszDir )
{
	if ( !GhEp_DirExists( pszDir ) )
		return false;

	char szPath[MAX_PATH];
	GhEp_JoinPath( szPath, sizeof( szPath ), pszDir, "gameinfo.txt" );
	if ( GhEp_FileExists( szPath ) )
		return true;

	GhEp_JoinPath( szPath, sizeof( szPath ), pszDir, "GameInfo.txt" );
	if ( GhEp_FileExists( szPath ) )
		return true;

#ifndef WIN32
	DIR *pDir = opendir( pszDir );
	if ( pDir )
	{
		bool bFound = false;
		struct dirent *pEnt;
		while ( ( pEnt = readdir( pDir ) ) != NULL )
		{
			if ( strcasecmp( pEnt->d_name, "gameinfo.txt" ) == 0 )
			{
				bFound = true;
				break;
			}
		}
		closedir( pDir );
		if ( bFound )
			return true;
	}
#endif
	return false;
}

// Mirrors HLSR's episodes::status marker check: <dir>/.hlsr-episode.json must
// contain a JSON "version" string value.
// Uses Win32 / POSIX raw file I/O because client_base.vpc bans fopen on Win32.
static bool GhEp_HasValidHlsrMarker( const char *pszDir )
{
	char szMarker[MAX_PATH];
	GhEp_JoinPath( szMarker, sizeof( szMarker ), pszDir, ".hlsr-episode.json" );

	char szBuf[2048];
	int nRead = 0;
#ifdef WIN32
	HANDLE hFile = CreateFileA( szMarker, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
		NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL );
	if ( hFile == INVALID_HANDLE_VALUE )
		return false;
	DWORD dwRead = 0;
	BOOL bOk = ReadFile( hFile, szBuf, (DWORD)( sizeof( szBuf ) - 1 ), &dwRead, NULL );
	CloseHandle( hFile );
	if ( !bOk || dwRead == 0 )
		return false;
	nRead = (int)dwRead;
#else
	int fd = open( szMarker, O_RDONLY );
	if ( fd < 0 )
		return false;
	ssize_t r = read( fd, szBuf, sizeof( szBuf ) - 1 );
	close( fd );
	if ( r <= 0 )
		return false;
	nRead = (int)r;
#endif
	szBuf[nRead] = 0;

	const char *p = Q_strstr( szBuf, "\"version\"" );
	if ( !p )
		return false;
	p += 9;
	while ( *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' )
		++p;
	if ( *p != ':' )
		return false;
	++p;
	while ( *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' )
		++p;
	if ( *p != '"' )
		return false;
	++p;
	// Require a non-empty string value before closing quote.
	return ( *p != '\0' && *p != '"' );
}

static bool GhEp_HasClientBinary( const char *pszDir )
{
	char szBin[MAX_PATH];
#ifdef WIN32
	GhEp_JoinPath( szBin, sizeof( szBin ), pszDir, "bin\\client.dll" );
#else
	GhEp_JoinPath( szBin, sizeof( szBin ), pszDir, "bin/client.so" );
#endif
	return GhEp_FileExists( szBin );
}

// Returns the install root (parent directory of engine->GetGameDirectory()).
static bool GhEp_GetInstallRoot( char *pOut, int nOutSize )
{
	const char *pszGameDir = engine ? engine->GetGameDirectory() : NULL;
	if ( !pszGameDir || !pszGameDir[0] )
		return false;

	char szDir[MAX_PATH];
	Q_strncpy( szDir, pszGameDir, sizeof( szDir ) );
	int nLen = Q_strlen( szDir );
	while ( nLen > 1 && ( szDir[nLen - 1] == '/' || szDir[nLen - 1] == '\\' ) )
		szDir[--nLen] = 0;

	char *pLastSlash = NULL;
	for ( char *p = szDir; *p; ++p )
	{
		if ( *p == '/' || *p == '\\' )
			pLastSlash = p;
	}
	if ( !pLastSlash || pLastSlash == szDir )
		return false;

	*pLastSlash = 0;
	Q_strncpy( pOut, szDir, nOutSize );
	return pOut[0] != 0;
}

static bool GhEp_IsHlsrManagedInstall( const char *pszRoot )
{
#ifdef WIN32
	char szPipeEnv[256];
	DWORD nPipeLen = GetEnvironmentVariableA( "HLSR_PRESENCE_PIPE", szPipeEnv, sizeof( szPipeEnv ) );
	if ( nPipeLen > 0 && nPipeLen < sizeof( szPipeEnv ) )
		return true;
#else
	const char *pszPipe = getenv( "HLSR_PRESENCE_PIPE" );
	const char *pszPort = getenv( "HLSR_PRESENCE_PORT" );
	if ( ( pszPipe && pszPipe[0] ) || ( pszPort && pszPort[0] ) )
		return true;
#endif

	char szPath[MAX_PATH];
	GhEp_JoinPath( szPath, sizeof( szPath ), pszRoot, "ghostingmod/hlsr-build.json" );
	if ( GhEp_FileExists( szPath ) )
		return true;

	GhEp_JoinPath( szPath, sizeof( szPath ), pszRoot, "episodic/.hlsr-episode.json" );
	if ( GhEp_FileExists( szPath ) )
		return true;

	GhEp_JoinPath( szPath, sizeof( szPath ), pszRoot, "ep2/.hlsr-episode.json" );
	if ( GhEp_FileExists( szPath ) )
		return true;

	return false;
}

//-----------------------------------------------------------------------------
// Public identification helpers
//-----------------------------------------------------------------------------
GhExpansion_t GhEpisodes_GetCurrent()
{
	const char *pszGameDir = engine ? engine->GetGameDirectory() : NULL;
	if ( !pszGameDir || !pszGameDir[0] )
		return GH_EXPANSION_HL2;

	char szDir[MAX_PATH];
	Q_strncpy( szDir, pszGameDir, sizeof( szDir ) );
	int nLen = Q_strlen( szDir );
	while ( nLen > 1 && ( szDir[nLen - 1] == '/' || szDir[nLen - 1] == '\\' ) )
		szDir[--nLen] = 0;

	const char *pszLeaf = szDir;
	for ( const char *p = szDir; *p; ++p )
	{
		if ( *p == '/' || *p == '\\' )
			pszLeaf = p + 1;
	}

	if ( Q_stricmp( pszLeaf, "episodic" ) == 0 || Q_stricmp( pszLeaf, "mod_episodic" ) == 0 )
		return GH_EXPANSION_EP1;
	if ( Q_stricmp( pszLeaf, "ep2" ) == 0 )
		return GH_EXPANSION_EP2;
	return GH_EXPANSION_HL2;
}

const char *GhEpisodes_GameDir( GhExpansion_t exp )
{
	switch ( exp )
	{
	case GH_EXPANSION_EP1: return "episodic";
	case GH_EXPANSION_EP2: return "ep2";
	default:               return "ghostingmod";
	}
}

const char *GhEpisodes_CategoryName( GhExpansion_t exp )
{
	switch ( exp )
	{
	case GH_EXPANSION_EP1: return "episodic";
	case GH_EXPANSION_EP2: return "ep2";
	default:               return "hl2";
	}
}

const char *GhEpisodes_ProtocolTarget( GhExpansion_t exp )
{
	switch ( exp )
	{
	case GH_EXPANSION_EP1: return "ep1";
	case GH_EXPANSION_EP2: return "ep2";
	default:               return "hl2";
	}
}

//-----------------------------------------------------------------------------
// Episode discovery
//-----------------------------------------------------------------------------
void GhEpisodes_Query( GhEpisodeAvailability_t &out )
{
	out.bHl2 = true;
	out.bEp1 = false;
	out.bEp2 = false;
	out.bFromHlsr = false;

	char szRoot[MAX_PATH];
	if ( !GhEp_GetInstallRoot( szRoot, sizeof( szRoot ) ) )
		return;

	// Base HL2 is available if we are currently in it or ghostingmod/ exists.
	char szGhostingDir[MAX_PATH];
	GhEp_JoinPath( szGhostingDir, sizeof( szGhostingDir ), szRoot, "ghostingmod" );
	out.bHl2 = ( GhEpisodes_GetCurrent() == GH_EXPANSION_HL2 ) || GhEp_HasGameInfo( szGhostingDir );

	// Authoritative status from a connected HLSR launcher wins immediately.
	bool bLauncherEp1 = false;
	bool bLauncherEp2 = false;
	if ( GhPresence_GetLauncherEpisodes( bLauncherEp1, bLauncherEp2 ) )
	{
		out.bEp1 = bLauncherEp1;
		out.bEp2 = bLauncherEp1 && bLauncherEp2;
		out.bFromHlsr = true;
		return;
	}

	char szEp1Dir[MAX_PATH], szEp2Dir[MAX_PATH];
	GhEp_JoinPath( szEp1Dir, sizeof( szEp1Dir ), szRoot, "episodic" );
	GhEp_JoinPath( szEp2Dir, sizeof( szEp2Dir ), szRoot, "ep2" );

	const bool bHlsrInstall = GhEp_IsHlsrManagedInstall( szRoot );
	out.bFromHlsr = bHlsrInstall;

	if ( bHlsrInstall )
	{
		// Exact parity with HLSR's episodes::status: requires both valid marker and gameinfo.txt,
		// and Episode Two requires Episode One to be installed.
		out.bEp1 = GhEp_HasGameInfo( szEp1Dir ) && GhEp_HasValidHlsrMarker( szEp1Dir );
		out.bEp2 = out.bEp1 && GhEp_HasGameInfo( szEp2Dir ) && GhEp_HasValidHlsrMarker( szEp2Dir );
	}
	else
	{
		// Standalone install: detect sibling episodic/ and ep2/ mod folders that have gameinfo.txt
		// plus either their VPK or client binary.
		char szEp1Vpk[MAX_PATH], szEp2Vpk[MAX_PATH];
		GhEp_JoinPath( szEp1Vpk, sizeof( szEp1Vpk ), szEp1Dir, "ep1_pak_dir.vpk" );
		GhEp_JoinPath( szEp2Vpk, sizeof( szEp2Vpk ), szEp2Dir, "ep2_pak_dir.vpk" );

		out.bEp1 = GhEp_HasGameInfo( szEp1Dir ) && ( GhEp_HasClientBinary( szEp1Dir ) || GhEp_FileExists( szEp1Vpk ) );
		out.bEp2 = out.bEp1 && GhEp_HasGameInfo( szEp2Dir ) && ( GhEp_HasClientBinary( szEp2Dir ) || GhEp_FileExists( szEp2Vpk ) );
	}
}

//-----------------------------------------------------------------------------
// Standalone relaunch (used outside HLSR or with an older HLSR without episode.switch)
//-----------------------------------------------------------------------------
static bool GhEp_ShouldDropArgWithValue( const char *pszArg )
{
	if ( !pszArg )
		return false;
	return Q_stricmp( pszArg, "-game" ) == 0
		|| Q_stricmp( pszArg, "+map" ) == 0
		|| Q_stricmp( pszArg, "+playdemo" ) == 0
		|| Q_stricmp( pszArg, "+gh_menu_category" ) == 0;
}

static bool GhEpisodes_RelaunchStandalone( GhExpansion_t target )
{
	char szRoot[MAX_PATH];
	if ( !GhEp_GetInstallRoot( szRoot, sizeof( szRoot ) ) )
		return false;

	const char *pszNewGame = GhEpisodes_GameDir( target );
	const char *pszCategory = GhEpisodes_CategoryName( target );

#ifdef WIN32
	char szExe[MAX_PATH];
	DWORD nExeLen = GetModuleFileNameA( NULL, szExe, sizeof( szExe ) );
	if ( nExeLen == 0 || nExeLen >= sizeof( szExe ) )
		return false;

	char szCmdLine[4096];
	Q_snprintf( szCmdLine, sizeof( szCmdLine ), "\"%s\"", szExe );

	bool bHasMultirun = false;
	ICommandLine *pCmd = CommandLine();
	if ( pCmd )
	{
		const int argc = pCmd->ParmCount();
		for ( int i = 1; i < argc; ++i )
		{
			const char *pszParm = pCmd->GetParm( i );
			if ( !pszParm || !pszParm[0] )
				continue;
			if ( GhEp_ShouldDropArgWithValue( pszParm ) )
			{
				++i;
				continue;
			}
			if ( Q_stricmp( pszParm, "-multirun" ) == 0 )
				bHasMultirun = true;
			char szEsc[512];
			if ( Q_strstr( pszParm, " " ) || Q_strstr( pszParm, "\t" ) )
				Q_snprintf( szEsc, sizeof( szEsc ), " \"%s\"", pszParm );
			else
				Q_snprintf( szEsc, sizeof( szEsc ), " %s", pszParm );
			Q_strncat( szCmdLine, szEsc, sizeof( szCmdLine ), COPY_ALL_CHARACTERS );
		}
	}

	char szTail[256];
	Q_snprintf( szTail, sizeof( szTail ), "%s -game %s +gh_menu_category %s",
		bHasMultirun ? "" : " -multirun", pszNewGame, pszCategory );
	Q_strncat( szCmdLine, szTail, sizeof( szCmdLine ), COPY_ALL_CHARACTERS );

	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	Q_memset( &si, 0, sizeof( si ) );
	Q_memset( &pi, 0, sizeof( pi ) );
	si.cb = sizeof( si );

	if ( !CreateProcessA( szExe, szCmdLine, NULL, NULL, FALSE, 0, NULL, szRoot, &si, &pi ) )
	{
		Warning( "[Episodes] CreateProcessA failed (%lu) while switching to %s\n", (unsigned long)GetLastError(), pszNewGame );
		return false;
	}
	CloseHandle( pi.hThread );
	CloseHandle( pi.hProcess );
	engine->ClientCmd_Unrestricted( "quit\n" );
	return true;
#else
	char szExe[MAX_PATH];
	ssize_t nExeLen = readlink( "/proc/self/exe", szExe, sizeof( szExe ) - 1 );
	if ( nExeLen <= 0 )
		return false;
	szExe[nExeLen] = 0;

	// Read raw argv from /proc/self/cmdline so every original flag is preserved intact.
	char szRawCmd[8192];
	int nRawLen = 0;
	int fd = open( "/proc/self/cmdline", O_RDONLY );
	if ( fd >= 0 )
	{
		ssize_t r = read( fd, szRawCmd, sizeof( szRawCmd ) - 1 );
		close( fd );
		if ( r > 0 )
			nRawLen = (int)r;
	}
	szRawCmd[nRawLen] = 0;

	CUtlVector<const char *> vecArgs;
	vecArgs.AddToTail( szExe );

	if ( nRawLen > 0 )
	{
		// Collect nul-delimited arguments skipping argv[0].
		CUtlVector<const char *> rawParms;
		int pos = 0;
		while ( pos < nRawLen )
		{
			rawParms.AddToTail( szRawCmd + pos );
			pos += Q_strlen( szRawCmd + pos ) + 1;
		}
		for ( int i = 1; i < rawParms.Count(); ++i )
		{
			const char *pszParm = rawParms[i];
			if ( !pszParm[0] )
				continue;
			if ( GhEp_ShouldDropArgWithValue( pszParm ) )
			{
				++i;
				continue;
			}
			vecArgs.AddToTail( pszParm );
		}
	}

	vecArgs.AddToTail( "-game" );
	vecArgs.AddToTail( pszNewGame );
	vecArgs.AddToTail( "+gh_menu_category" );
	vecArgs.AddToTail( pszCategory );
	vecArgs.AddToTail( NULL );

	const pid_t parentPid = getpid();
	pid_t pid = fork();
	if ( pid < 0 )
	{
		Warning( "[Episodes] fork failed while switching to %s\n", pszNewGame );
		return false;
	}
	if ( pid == 0 )
	{
		// Double-fork so the relaunched process is reparented to init and leaves no zombie.
		pid_t pid2 = fork();
		if ( pid2 == 0 )
		{
			setsid();
			// Wait briefly for the exiting game process to release display/audio/configs.
			for ( int waitStep = 0; waitStep < 80 && kill( parentPid, 0 ) == 0; ++waitStep )
				usleep( 50000 );
			if ( chdir( szRoot ) != 0 )
				_exit( 127 );
			execv( szExe, const_cast<char *const *>( vecArgs.Base() ) );
			_exit( 127 );
		}
		_exit( 0 );
	}
	int nStatus = 0;
	waitpid( pid, &nStatus, 0 );
	engine->ClientCmd_Unrestricted( "quit\n" );
	return true;
#endif
}

//-----------------------------------------------------------------------------
// Switching entrypoint & per-frame poll
//-----------------------------------------------------------------------------
bool GhEpisodes_SwitchTo( GhExpansion_t target )
{
	if ( s_bSwitching )
		return false;
	if ( target == GhEpisodes_GetCurrent() )
		return false;

	GhEpisodeAvailability_t avail;
	GhEpisodes_Query( avail );
	if ( target == GH_EXPANSION_HL2 && !avail.bHl2 )
		return false;
	if ( target == GH_EXPANSION_EP1 && !avail.bEp1 )
		return false;
	if ( target == GH_EXPANSION_EP2 && !avail.bEp2 )
		return false;

	const char *pszProto = GhEpisodes_ProtocolTarget( target );
	Msg( "[Episodes] Switching to %s (%s)...\n", pszProto, GhEpisodes_GameDir( target ) );

	s_bSwitching = true;
	s_SwitchTarget = target;

	// Prefer coordinated switch via HLSR when connected to an HLSR build that
	// advertised canSwitch: HLSR cleanly returns config.cfg and launches the
	// target episode with all launcher settings, presence pipe and overlays.
	if ( GhPresence_CanSwitchEpisode() && GhPresence_RequestEpisodeSwitch( pszProto ) )
	{
		s_bWaitingLauncherAck = true;
		s_flSwitchDeadline = Plat_FloatTime() + 1.5;
		return true;
	}

	s_bWaitingLauncherAck = false;
	if ( !GhEpisodes_RelaunchStandalone( target ) )
	{
		s_bSwitching = false;
		return false;
	}
	return true;
}

void GhEpisodes_Think()
{
	if ( !s_bWaitingLauncherAck )
		return;

	if ( GhPresence_ConsumeEpisodeSwitchingAck() )
	{
		s_bWaitingLauncherAck = false;
		engine->ClientCmd_Unrestricted( "quit\n" );
		return;
	}

	if ( Plat_FloatTime() >= s_flSwitchDeadline )
	{
		Warning( "[Episodes] HLSR did not acknowledge switch in time; falling back to standalone relaunch.\n" );
		s_bWaitingLauncherAck = false;
		if ( !GhEpisodes_RelaunchStandalone( s_SwitchTarget ) )
			s_bSwitching = false;
	}
}

bool GhEpisodes_IsSwitching()
{
	return s_bSwitching;
}

//-----------------------------------------------------------------------------
// Console diagnostics & commands
//-----------------------------------------------------------------------------
CON_COMMAND( gh_episodes, "Show installed HL2 episodes detected for the main menu." )
{
	char szRoot[MAX_PATH] = "";
	GhEp_GetInstallRoot( szRoot, sizeof( szRoot ) );
	GhEpisodeAvailability_t avail;
	GhEpisodes_Query( avail );
	Msg( "[Episodes] current=%s root=\"%s\" hlsr=%d canSwitch=%d hl2=%d ep1=%d ep2=%d\n",
		GhEpisodes_ProtocolTarget( GhEpisodes_GetCurrent() ),
		szRoot,
		avail.bFromHlsr ? 1 : 0,
		GhPresence_CanSwitchEpisode() ? 1 : 0,
		avail.bHl2 ? 1 : 0,
		avail.bEp1 ? 1 : 0,
		avail.bEp2 ? 1 : 0 );
}
