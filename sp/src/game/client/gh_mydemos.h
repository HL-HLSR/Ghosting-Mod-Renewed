#pragma once
//=============================================================================
// gh_mydemos - the main menu's "My demos": the recorded runs of demos/, newest first, each with its
// LiveSplit time and its date. Play (or a double click) is `gh_playdemo <folder>`: the whole run by its
// segments, under the viewer bar (gh_demo_bar.h). The folder icon of a row shows the run's .zip in the
// file manager. All of it is display: the files read here are public and prove nothing.
//
// Included by gh_mainmenu.cpp only (after its <windows.h>), like the menu's other pieces.
//=============================================================================
#include "filesystem.h"
#include "gh_demo_playlist.h"	// GhDemo::DecodePlaylist, GhDemoPath
#include "gh_time_format.h"
#include "tier1/utlbuffer.h"
#include "tier1/utlvector.h"
#include <stdlib.h>
#include <time.h>
#ifndef WIN32
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
#endif

#include <vgui/IInput.h>
#include <vgui/IScheme.h>
#include <vgui/ISurface.h>
#include <vgui_controls/Button.h>
#include <vgui_controls/Frame.h>
#include <vgui_controls/ImageList.h>
#include <vgui_controls/Label.h>
#include <vgui_controls/ListPanel.h>
#include <vgui_controls/PHandle.h>

#define GH_MYDEMOS_PATH "DEFAULT_WRITE_PATH"
#define GH_MYDEMOS_PREFIX "[GH mydemos] "

enum
{
	GH_MYDEMOS_ROWS = 100,		// "recent": the newest runs; an older one still plays by name (gh_playdemo)
	GH_MYDEMOS_ZIP_SECONDS = 15,	// a .zip belongs to the run closed within this of the time in its name
};

enum { GHMD_COL_NAME, GHMD_COL_MAP, GHMD_COL_SEGMENTS, GHMD_COL_DATE, GHMD_COL_TIME, GHMD_COL_FOLDER, GHMD_COLUMNS };

enum GhMdTextId
{
	GHMD_TITLE, GHMD_T_RUN, GHMD_T_MAP, GHMD_T_SEGMENTS, GHMD_T_DATE, GHMD_T_TIME,
	GHMD_BTN_PLAY, GHMD_BTN_FOLDER, GHMD_BTN_CLOSE, GHMD_EMPTY, GHMD_GAME_CLOCK, GHMD_TEXT_COUNT
};

// { Russian, English }, UTF-8.
static const char *const s_GhMdTextUtf8[GHMD_TEXT_COUNT][2] =
{
	{ "\xD0\x9C\xD0\xBE\xD0\xB8 \xD0\xB4\xD0\xB5\xD0\xBC\xD0\xBE", "My demos" },	// GHMD_TITLE
	{ "\xD0\xA0\xD0\xB0\xD0\xBD", "Run" },	// GHMD_T_RUN
	{ "\xD0\x9F\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB0\xD1\x8F \xD0\xBA\xD0\xB0\xD1\x80\xD1\x82\xD0\xB0", "First map" },	// GHMD_T_MAP
	{ "\xD0\xA1\xD0\xB5\xD0\xB3\xD0\xBC\xD0\xB5\xD0\xBD\xD1\x82\xD1\x8B", "Segments" },	// GHMD_T_SEGMENTS
	{ "\xD0\x94\xD0\xB0\xD1\x82\xD0\xB0", "Date" },	// GHMD_T_DATE
	{ "\xD0\x92\xD1\x80\xD0\xB5\xD0\xBC\xD1\x8F", "Time" },	// GHMD_T_TIME
	{ "\xD0\x92\xD0\xBE\xD1\x81\xD0\xBF\xD1\x80\xD0\xBE\xD0\xB8\xD0\xB7\xD0\xB2\xD0\xB5\xD1\x81\xD1\x82\xD0\xB8", "Play" },	// GHMD_BTN_PLAY
	{ "\xD0\x9F\xD0\xBE\xD0\xBA\xD0\xB0\xD0\xB7\xD0\xB0\xD1\x82\xD1\x8C \xD0\xB0\xD1\x80\xD1\x85\xD0\xB8\xD0\xB2", "Show archive" },	// GHMD_BTN_FOLDER
	{ "\xD0\x97\xD0\xB0\xD0\xBA\xD1\x80\xD1\x8B\xD1\x82\xD1\x8C", "Close" },	// GHMD_BTN_CLOSE
	{ "\xD0\x97\xD0\xB0\xD0\xBF\xD0\xB8\xD1\x81\xD0\xB0\xD0\xBD\xD0\xBD\xD1\x8B\xD1\x85 \xD1\x80\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xB2 \xD0\xBF\xD0\xBE\xD0\xBA\xD0\xB0 \xD0\xBD\xD0\xB5\xD1\x82.", "No recorded runs yet." },	// GHMD_EMPTY
	{ "* \xD0\xB2\xD1\x80\xD0\xB5\xD0\xBC\xD1\x8F \xD0\xBF\xD0\xBE \xD1\x82\xD0\xB0\xD0\xB9\xD0\xBC\xD0\xB5\xD1\x80\xD1\x83 \xD0\xB8\xD0\xB3\xD1\x80\xD1\x8B: \xD0\xB2\xD1\x80\xD0\xB5\xD0\xBC\xD1\x8F LiveSplit \xD0\xB4\xD0\xBB\xD1\x8F \xD1\x8D\xD1\x82\xD0\xBE\xD0\xB3\xD0\xBE \xD1\x80\xD0\xB0\xD0\xBD\xD0\xB0 \xD0\xBD\xD0\xB5 \xD1\x81\xD0\xBE\xD1\x85\xD1\x80\xD0\xB0\xD0\xBD\xD0\xB5\xD0\xBD\xD0\xBE", "* the game's own timer: no LiveSplit time was saved for this run" },	// GHMD_GAME_CLOCK
};

static bool s_bGhMdRussian = false;
static wchar_t s_GhMdTextWide[GHMD_TEXT_COUNT][160];

static const wchar_t *GhMd_Text( GhMdTextId id )
{
	static bool s_bKnown = false;
	if ( !s_bKnown )
	{
		char szLang[64] = { 0 };
		engine->GetUILanguage( szLang, sizeof( szLang ) );
		s_bGhMdRussian = ( Q_stricmp( szLang, "russian" ) == 0 );
		for ( int i = 0; i < GHMD_TEXT_COUNT; ++i )
			V_UTF8ToUnicode( s_GhMdTextUtf8[i][s_bGhMdRussian ? 0 : 1], s_GhMdTextWide[i], sizeof( s_GhMdTextWide[i] ) );
		s_bKnown = true;
	}
	return s_GhMdTextWide[id];
}

//-----------------------------------------------------------------------------
// The runs on the disk
//-----------------------------------------------------------------------------
struct GhMyDemo_t
{
	char szFolder[65];	// demos/<folder>: the name gh_playdemo takes
	char szName[150];	// the run copy's name without ".run" (PLAYER_007), or the folder's
	char szMap[32];		// the first segment's map, "" = unknown
	char szZip[200];	// demos/<name>.zip, "" = none
	int nSegments;
	long nFileTime;		// when the run was closed (its playlist), else its first segment's time
	bool bPlaylist;
	float flSeconds;	// < 0 = unknown (a run that was never closed)
	bool bLiveSplit;	// flSeconds is LiveSplit's (livesplit.txt), not the game's own clock
};

static int __cdecl GhMyDemos_Newest( const GhMyDemo_t *a, const GhMyDemo_t *b )
{
	return a->nFileTime == b->nFileTime ? 0 : ( a->nFileTime > b->nFileTime ? -1 : 1 );
}

// The local time in the module's zip name, "<label>-YYYY-MM-DD-HH-MM-SS.zip"; 0 when it is not one.
static long GhMyDemos_ZipTime( const char *pszName )
{
	const size_t n = strlen( pszName );
	if ( n < 24 || Q_stricmp( pszName + n - 4, ".zip" ) )
		return 0;
	const char *p = pszName + n - 23;
	if ( p[4] != '-' || p[7] != '-' || p[10] != '-' || p[13] != '-' || p[16] != '-' )
		return 0;
	const unsigned year = GhDemoPath::Digits( p, 4 ), month = GhDemoPath::Digits( p + 5, 2 ), day = GhDemoPath::Digits( p + 8, 2 );
	const unsigned hour = GhDemoPath::Digits( p + 11, 2 ), minute = GhDemoPath::Digits( p + 14, 2 ), second = GhDemoPath::Digits( p + 17, 2 );
	if ( year < 1971 || year > 3000 || month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 59 )
		return 0;
	struct tm t;
	memset( &t, 0, sizeof( t ) );
	t.tm_year = (int)year - 1900;
	t.tm_mon = (int)month - 1;
	t.tm_mday = (int)day;
	t.tm_hour = (int)hour;
	t.tm_min = (int)minute;
	t.tm_sec = (int)second;
	t.tm_isdst = -1;
	const time_t v = mktime( &t );
	return v == (time_t)-1 ? 0 : (long)v;
}

// What is known of one run beyond its folder and time: three small public files.
static void GhMyDemos_ReadRun( GhMyDemo_t &r )
{
	// The run copy's name. Only a name of plain characters: it is drawn, and a '#' would be a token.
	Q_strncpy( r.szName, r.szFolder, sizeof( r.szName ) );
	FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
	const char *pszRun = filesystem->FindFirstEx( VarArgs( "demos/%s/*.run", r.szFolder ), GH_MYDEMOS_PATH, &find );
	if ( pszRun && GhDemoPath::Identifier( pszRun, sizeof( r.szName ) - 1 ) )
		V_StripExtension( pszRun, r.szName, sizeof( r.szName ) );
	if ( find != FILESYSTEM_INVALID_FIND_HANDLE )
		filesystem->FindClose( find );

	char szFile[180];
	if ( r.bPlaylist && GhDemoPath::PlaylistName( r.szFolder, szFile, sizeof( szFile ), true ) )
	{
		CUtlBuffer bytes;
		std::vector<GhDemo::PlaylistEntry> entries;
		float flTotal = 0.0f;
		bool bIncomplete = false;
		if ( filesystem->ReadFile( szFile, GH_MYDEMOS_PATH, bytes, GhDemo::MAX_PLAYLIST_BYTES + 1 )
			&& GhDemo::DecodePlaylist( (const unsigned char *)bytes.Base(), (size_t)bytes.TellPut(), entries, flTotal, bIncomplete ) )
		{
			r.nSegments = (int)entries.size();
			Q_strncpy( r.szMap, entries[0].map, sizeof( r.szMap ) );
			r.flSeconds = flTotal;
		}
	}

	// LiveSplit's time at the run's end, "<seconds> final|current" (server GhDemoWriteTimeFile). Runs made before
	// that file existed have only the playlist's total: the game's own clock.
	CUtlBuffer text;
	Q_snprintf( szFile, sizeof( szFile ), "demos/%s/livesplit.txt", r.szFolder );
	if ( filesystem->ReadFile( szFile, GH_MYDEMOS_PATH, text, 63 ) && text.TellPut() > 0 )
	{
		char szText[64];
		const int n = MIN( text.TellPut(), (int)sizeof( szText ) - 1 );
		memcpy( szText, text.Base(), n );
		szText[n] = 0;
		const float flSeconds = (float)strtod( szText, NULL );
		if ( GhInput::SaneNumber( flSeconds, 31536000.0f ) && flSeconds > 0.0f )
		{
			r.flSeconds = flSeconds;
			r.bLiveSplit = true;
		}
	}
}

static void GhMyDemos_Scan( CUtlVector<GhMyDemo_t> &runs )
{
	runs.RemoveAll();
	FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
	for ( const char *pszName = filesystem->FindFirstEx( "demos/*", GH_MYDEMOS_PATH, &find ); pszName; pszName = filesystem->FindNext( find ) )
	{
		if ( !filesystem->FindIsDirectory( find ) || !GhDemoPath::SessionFolder( pszName ) )
			continue;
		GhMyDemo_t r;
		memset( &r, 0, sizeof( r ) );
		r.flSeconds = -1.0f;
		Q_strncpy( r.szFolder, pszName, sizeof( r.szFolder ) );
		char szFile[180];
		if ( GhDemoPath::PlaylistName( pszName, szFile, sizeof( szFile ), true ) )
			r.nFileTime = filesystem->GetFileTime( szFile, GH_MYDEMOS_PATH );
		r.bPlaylist = r.nFileTime > 0;
		// A run that was never closed has no playlist; gh_playdemo still plays it from its first segment.
		if ( !r.bPlaylist && GhDemoPath::SegmentName( pszName, 1, szFile, sizeof( szFile ) - 4, true ) )
		{
			Q_strncat( szFile, ".dem", sizeof( szFile ), COPY_ALL_CHARACTERS );
			r.nFileTime = filesystem->GetFileTime( szFile, GH_MYDEMOS_PATH );
		}
		if ( r.nFileTime > 0 )
			runs.AddToTail( r );
	}
	if ( find != FILESYSTEM_INVALID_FIND_HANDLE )
		filesystem->FindClose( find );

	runs.Sort( GhMyDemos_Newest );
	if ( runs.Count() > GH_MYDEMOS_ROWS )
		runs.RemoveMultipleFromTail( runs.Count() - GH_MYDEMOS_ROWS );
	for ( int i = 0; i < runs.Count(); ++i )
		GhMyDemos_ReadRun( runs[i] );

	// Each .zip goes to the run closed nearest to the time in its name.
	// shortcut: matched by time, not by the .run inside the zip; read the zip's file list if a wrong archive shows.
	find = FILESYSTEM_INVALID_FIND_HANDLE;
	for ( const char *pszZip = filesystem->FindFirstEx( "demos/*.zip", GH_MYDEMOS_PATH, &find ); pszZip; pszZip = filesystem->FindNext( find ) )
	{
		const long nZipTime = GhMyDemos_ZipTime( pszZip );
		if ( !nZipTime || strlen( pszZip ) + 7 > sizeof( runs[0].szZip ) )
			continue;
		int best = -1;
		long nBest = GH_MYDEMOS_ZIP_SECONDS + 1;
		for ( int i = 0; i < runs.Count(); ++i )
		{
			const long nApart = labs( runs[i].nFileTime - nZipTime );
			if ( runs[i].bPlaylist && nApart < nBest )
			{
				best = i;
				nBest = nApart;
			}
		}
		if ( best >= 0 )
			Q_snprintf( runs[best].szZip, sizeof( runs[best].szZip ), "demos/%s", pszZip );
	}
	if ( find != FILESYSTEM_INVALID_FIND_HANDLE )
		filesystem->FindClose( find );
}

#ifndef WIN32
// Percent-encode a POSIX absolute path into a file:// URI for FileManager1.ShowItems.
static bool GhMyDemos_FileUri( const char *pszPath, char *pszOut, size_t nOut )
{
	if ( !pszPath || pszPath[0] != '/' || nOut < 10 )
		return false;
	static const char kHex[] = "0123456789ABCDEF";
	size_t n = 0;
	const char *pszPrefix = "array:string:file://";
	while ( *pszPrefix && n + 1 < nOut )
		pszOut[n++] = *pszPrefix++;
	for ( const unsigned char *p = (const unsigned char *)pszPath; *p; ++p )
	{
		const unsigned char c = *p;
		const bool bSafe = ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' ) || ( c >= '0' && c <= '9' )
			|| c == '/' || c == '-' || c == '_' || c == '.' || c == '~';
		if ( bSafe )
		{
			if ( n + 1 >= nOut ) return false;
			pszOut[n++] = (char)c;
		}
		else
		{
			if ( n + 3 >= nOut ) return false;
			pszOut[n++] = '%';
			pszOut[n++] = kHex[c >> 4];
			pszOut[n++] = kHex[c & 15];
		}
	}
	pszOut[n] = 0;
	return true;
}
#endif

// The run's .zip selected in the file manager, or its demo folder when it has no .zip (or the .zip's name is one
// this code page cannot spell). Started the way gh_notice.cpp opens a link: explorer.exe, nothing waited for.
static void GhMyDemos_Reveal( const GhMyDemo_t &r, bool bDry )
{
#ifdef WIN32
	char szRelative[220], szFull[MAX_PATH];
#else
	char szRelative[220], szFull[1024];
#endif
	bool bSelect = r.szZip[0] != 0;
	if ( !bSelect || !filesystem->RelativePathToFullPath( r.szZip, GH_MYDEMOS_PATH, szFull, sizeof( szFull ) ) )
	{
		bSelect = false;
		Q_snprintf( szRelative, sizeof( szRelative ), "demos/%s", r.szFolder );
		if ( !filesystem->RelativePathToFullPath( szRelative, GH_MYDEMOS_PATH, szFull, sizeof( szFull ) ) )
			return;
	}
	V_FixSlashes( szFull );
	if ( bDry )	// the lab: nothing may open on the owner's desktop
	{
		Msg( GH_MYDEMOS_PREFIX "would show the %s %s\n", bSelect ? "file" : "folder", szFull );
		return;
	}
#ifdef WIN32
	wchar_t wszWindows[MAX_PATH], wszFull[MAX_PATH], wszProgram[MAX_PATH + 16], wszCommand[MAX_PATH * 2 + 64];
	const UINT n = GetSystemWindowsDirectoryW( wszWindows, MAX_PATH );
	if ( !n || n >= MAX_PATH || !MultiByteToWideChar( CP_ACP, 0, szFull, -1, wszFull, MAX_PATH ) )
		return;
	V_snwprintf( wszProgram, ARRAYSIZE( wszProgram ), L"%ls\\explorer.exe", wszWindows );
	V_snwprintf( wszCommand, ARRAYSIZE( wszCommand ), bSelect ? L"\"%ls\" /select,\"%ls\"" : L"\"%ls\" \"%ls\"", wszProgram, wszFull );
	STARTUPINFOW si;
	memset( &si, 0, sizeof( si ) );
	si.cb = sizeof( si );
	PROCESS_INFORMATION pi;
	memset( &pi, 0, sizeof( pi ) );
	if ( CreateProcessW( wszProgram, wszCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ) )
	{
		CloseHandle( pi.hThread );
		CloseHandle( pi.hProcess );
	}
#else
	char szUri[3200];
	const bool bDbusSelect = bSelect && GhMyDemos_FileUri( szFull, szUri, sizeof( szUri ) );
	char szFolder[1024];
	Q_strncpy( szFolder, szFull, sizeof( szFolder ) );
	if ( bSelect )
		V_StripFilename( szFolder );
	const pid_t pid = fork();
	if ( pid == 0 )
	{
		if ( fork() == 0 )
		{
			setsid();
			unsetenv( "LD_LIBRARY_PATH" );
			unsetenv( "LD_PRELOAD" );
			if ( bDbusSelect )
			{
				const pid_t dbusPid = fork();
				if ( dbusPid == 0 )
				{
					const int devNull = open( "/dev/null", O_WRONLY );
					if ( devNull >= 0 )
					{
						dup2( devNull, STDOUT_FILENO );
						dup2( devNull, STDERR_FILENO );
						close( devNull );
					}
					execlp( "dbus-send", "dbus-send", "--session", "--print-reply=literal", "--reply-timeout=2000",
						"--dest=org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
						"org.freedesktop.FileManager1.ShowItems", szUri, "string:", (char *)NULL );
					_exit( 127 );
				}
				if ( dbusPid > 0 )
				{
					int dbusStatus = 0;
					while ( waitpid( dbusPid, &dbusStatus, 0 ) < 0 && errno == EINTR ) {}
					if ( WIFEXITED( dbusStatus ) && WEXITSTATUS( dbusStatus ) == 0 )
						_exit( 0 );
				}
			}
			execlp( "xdg-open", "xdg-open", szFolder, (char *)NULL );
			_exit( 127 );
		}
		_exit( 0 );
	}
	if ( pid > 0 )
	{
		int status = 0;
		while ( waitpid( pid, &status, 0 ) < 0 && errno == EINTR ) {}
	}
#endif
}

//-----------------------------------------------------------------------------
// The list: a double click plays (as in gh_serverlist.cpp), a click on a row's folder icon shows its archive.
//-----------------------------------------------------------------------------
class CGhMyDemosList : public vgui::ListPanel
{
	DECLARE_CLASS_SIMPLE( CGhMyDemosList, vgui::ListPanel );
public:
	CGhMyDemosList( vgui::Panel *parent, const char *name ) : BaseClass( parent, name ) {}

	virtual void OnMousePressed( vgui::MouseCode code )
	{
		BaseClass::OnMousePressed( code );
		int itemID = -1;
		if ( code == MOUSE_LEFT && OnFolderIcon( itemID ) )
			PostActionSignal( new KeyValues( "GhMyDemosFolder", "itemID", itemID ) );
	}

	virtual void OnMouseDoublePressed( vgui::MouseCode code )
	{
		if ( code != MOUSE_LEFT )
		{
			BaseClass::OnMouseDoublePressed( code );
			return;
		}
		// On the icon the first press has shown the archive already: the second only selects.
		int itemID = -1;
		const bool bIcon = OnFolderIcon( itemID );
		BaseClass::OnMousePressed( code );
		if ( !bIcon && GetSelectedItemsCount() > 0 )
			PostActionSignal( new KeyValues( "ListPanelItemChosen", "itemID", GetSelectedItem( 0 ) ) );
	}

private:
	bool OnFolderIcon( int &itemID )
	{
		int x = 0, y = 0, row = -1, column = -1;
		vgui::input()->GetCursorPos( x, y );
		if ( !GetCellAtPos( x, y, row, column ) || column != GHMD_COL_FOLDER )
			return false;
		itemID = GetItemIDFromRow( row );
		return true;
	}
};

class CGhMyDemos : public vgui::Frame
{
	DECLARE_CLASS_SIMPLE( CGhMyDemos, vgui::Frame );
public:
	CGhMyDemos( vgui::VPANEL parent ) : BaseClass( NULL, "GhMyDemos" )
	{
		// Over the main menu, with GameUI's own look (as the server list).
		SetParent( parent );
		SetScheme( vgui::scheme()->LoadSchemeFromFile( "resource/SourceScheme.res", "SourceScheme" ) );
		SetProportional( false );
		SetDeleteSelfOnClose( false );
		SetSizeable( true );
		SetMoveable( true );
		SetMinimizeButtonVisible( false );
		SetMaximizeButtonVisible( false );
		SetMinimumSize( 520, 300 );
		int sw = 0, sh = 0;
		vgui::surface()->GetScreenSize( sw, sh );
		SetSize( MIN( 760, MAX( 520, sw - 16 ) ), MIN( 480, MAX( 300, sh - 16 ) ) );
		SetTitle( GhMd_Text( GHMD_TITLE ), true );
		m_bCentered = false;

		static const char *const s_pszColumn[GHMD_COLUMNS] = { "name", "map", "segments", "date", "time", "folder" };
		static const int s_nWidth[GHMD_COLUMNS] = { 220, 150, 80, 130, 110, 28 };
		static const GhMdTextId s_Header[GHMD_COLUMNS] = { GHMD_T_RUN, GHMD_T_MAP, GHMD_T_SEGMENTS, GHMD_T_DATE, GHMD_T_TIME, GHMD_TEXT_COUNT };
		m_pList = new CGhMyDemosList( this, "DemoList" );
		for ( int c = 0; c < GHMD_COLUMNS; ++c )
		{
			if ( c == GHMD_COL_FOLDER )
				m_pList->AddColumnHeader( c, s_pszColumn[c], "", s_nWidth[c], s_nWidth[c], s_nWidth[c],
					vgui::ListPanel::COLUMN_IMAGE | vgui::ListPanel::COLUMN_FIXEDSIZE | vgui::ListPanel::COLUMN_UNHIDABLE );
			else
				m_pList->AddColumnHeader( c, s_pszColumn[c], "", s_nWidth[c], 40, 2000,
					vgui::ListPanel::COLUMN_UNHIDABLE | ( c == GHMD_COL_NAME ? vgui::ListPanel::COLUMN_RESIZEWITHWINDOW : 0 ) );
			if ( s_Header[c] != GHMD_TEXT_COUNT )
			{
				wchar_t buf[64];
				Q_wcsncpy( buf, GhMd_Text( s_Header[c] ), sizeof( buf ) );
				m_pList->SetColumnHeaderText( c, buf );
			}
			m_pList->SetColumnSortable( c, false );	// newest first, as scanned
		}
		m_pList->SetColumnTextAlignment( GHMD_COL_TIME, vgui::Label::a_east );
		vgui::ImageList *pImages = new vgui::ImageList( false );
		m_nFolderImage = pImages->AddImage( vgui::scheme()->GetImage( "resource/icon_folder", false ) );
		m_pList->SetImageList( pImages, true );
		m_pList->SetMultiselectEnabled( false );
		m_pList->SetEmptyListText( GhMd_Text( GHMD_EMPTY ) );
		m_pList->AddActionSignalTarget( this );

		m_pStatus = new vgui::Label( this, "StatusLabel", L"" );
		m_pFolder = new vgui::Button( this, "FolderButton", GhMd_Text( GHMD_BTN_FOLDER ), this, "folder" );
		m_pPlay = new vgui::Button( this, "PlayButton", GhMd_Text( GHMD_BTN_PLAY ), this, "play" );
		m_pClose = new vgui::Button( this, "CloseButton", GhMd_Text( GHMD_BTN_CLOSE ), this, "Close" );
	}

	void Open()
	{
		Refresh();
		if ( !m_bCentered )
		{
			MoveToCenterOfScreen();
			m_bCentered = true;
		}
		Activate();
	}

	virtual void PerformLayout()
	{
		BaseClass::PerformLayout();
		int x, y, wide, tall;
		GetClientArea( x, y, wide, tall );
		const int gap = 6, btnH = 24, rowY = y + tall - btnH;
		m_pList->SetBounds( x, y, wide, MAX( 0, rowY - gap - y ) );
		const int closeW = ButtonWidth( m_pClose ), playW = ButtonWidth( m_pPlay ), folderW = ButtonWidth( m_pFolder );
		m_pClose->SetBounds( x + wide - closeW, rowY, closeW, btnH );
		m_pPlay->SetBounds( x + wide - closeW - gap - playW, rowY, playW, btnH );
		m_pFolder->SetBounds( x, rowY, folderW, btnH );
		const int statusX = x + folderW + gap;
		m_pStatus->SetBounds( statusX, rowY, MAX( 0, x + wide - closeW - gap - playW - gap - statusX ), btnH );
	}

	virtual void OnCommand( const char *command )
	{
		const int itemID = m_pList->GetSelectedItemsCount() > 0 ? m_pList->GetSelectedItem( 0 ) : -1;
		if ( !Q_strcmp( command, "play" ) )
			Play( itemID, false );
		else if ( !Q_strcmp( command, "folder" ) )
			ShowFolder( itemID, false );
		else
			BaseClass::OnCommand( command );
	}

	// A row's actions by its number, for the lab - what the mouse does after its hit test. "play" and "folder" are
	// only said (nothing may open on the lab's desktop), "run" is the Play button itself.
	void TestRow( int row, const char *pszWhat )
	{
		const int itemID = row >= 0 && row < m_pList->GetItemCount() ? m_pList->GetItemIDFromRow( row ) : -1;
		if ( !Q_stricmp( pszWhat, "folder" ) )
			ShowFolder( itemID, true );
		else
			Play( itemID, Q_stricmp( pszWhat, "run" ) != 0 );
	}

	// What the dialog shows, as text: for the lab (it reads this instead of screenshots) and for bug reports.
	void Print()
	{
		int fx = 0, fy = 0, fw = 0, ft = 0;
		GetBounds( fx, fy, fw, ft );
		Msg( GH_MYDEMOS_PREFIX "%s text, %d run(s)%s, frame x=%d y=%d w=%d h=%d\n", s_bGhMdRussian ? "Russian" : "English",
			m_Runs.Count(), IsVisible() ? ", visible" : "", fx, fy, fw, ft );
		for ( int row = 0; row < m_pList->GetItemCount(); ++row )
		{
			const int itemID = m_pList->GetItemIDFromRow( row );
			const GhMyDemo_t *r = Run( itemID );
			char line[512] = { 0 };
			for ( int c = 0; c < GHMD_COL_FOLDER; ++c )
			{
				wchar_t wbuf[160];
				char utf8[320];
				m_pList->GetCellText( itemID, c, wbuf, sizeof( wbuf ) );
				V_UnicodeToUTF8( wbuf, utf8, sizeof( utf8 ) );
				Q_strncat( line, c ? " | " : "", sizeof( line ), COPY_ALL_CHARACTERS );
				Q_strncat( line, utf8, sizeof( line ), COPY_ALL_CHARACTERS );
			}
			Msg( GH_MYDEMOS_PREFIX "row %d: %s | folder=%s zip=%s livesplit=%d%s\n", row, line, r ? r->szFolder : "?",
				r && r->szZip[0] ? r->szZip : "-", r && r->bLiveSplit ? 1 : 0, m_pList->IsItemSelected( itemID ) ? "   <- selected" : "" );
		}
		vgui::Panel *const pParts[] = { m_pList, m_pFolder, m_pPlay, m_pClose, m_pStatus };
		for ( int i = 0; i < ARRAYSIZE( pParts ); ++i )
		{
			int x = 0, y = 0, w = 0, t = 0;
			pParts[i]->GetBounds( x, y, w, t );
			Msg( GH_MYDEMOS_PREFIX "part %s x=%d y=%d w=%d h=%d\n", pParts[i]->GetName(), x, y, w, t );
		}
		wchar_t wbuf[256];
		char utf8[512];
		m_pStatus->GetText( wbuf, sizeof( wbuf ) );
		V_UnicodeToUTF8( wbuf, utf8, sizeof( utf8 ) );
		Msg( GH_MYDEMOS_PREFIX "status: %s\n", utf8 );
	}

private:
	MESSAGE_FUNC_INT( OnItemChosen, "ListPanelItemChosen", itemID ) { Play( itemID, false ); }
	MESSAGE_FUNC_INT( OnFolderIcon, "GhMyDemosFolder", itemID ) { ShowFolder( itemID, false ); }

	static int ButtonWidth( vgui::Button *pButton )
	{
		int w = 0, t = 0;
		pButton->GetContentSize( w, t );
		return MAX( w + 24, 80 );
	}

	const GhMyDemo_t *Run( int itemID )
	{
		if ( !m_pList->IsValidItemID( itemID ) )
			return NULL;
		const int index = (int)m_pList->GetItemUserData( itemID );
		return index >= 0 && index < m_Runs.Count() ? &m_Runs[index] : NULL;
	}

	void Play( int itemID, bool bDry )
	{
		const GhMyDemo_t *r = Run( itemID );
		if ( !r )
			return;
		// The folder's name is GhDemoPath::SessionFolder's: letters, digits, '_' and '-' only.
		if ( bDry )
		{
			Msg( GH_MYDEMOS_PREFIX "would run: gh_playdemo %s\n", r->szFolder );
			return;
		}
		Msg( GH_MYDEMOS_PREFIX "playing %s\n", r->szFolder );
		engine->ClientCmd_Unrestricted( VarArgs( "gh_playdemo %s\n", r->szFolder ) );
		Close();
	}

	void ShowFolder( int itemID, bool bDry )
	{
		if ( const GhMyDemo_t *r = Run( itemID ) )
			GhMyDemos_Reveal( *r, bDry );
	}

	void Refresh()
	{
		GhMyDemos_Scan( m_Runs );
		m_pList->RemoveAll();
		bool bGameClock = false;
		for ( int i = 0; i < m_Runs.Count(); ++i )
		{
			const GhMyDemo_t &r = m_Runs[i];
			KeyValues *kv = new KeyValues( "run" );
			kv->SetString( "name", r.szName );
			kv->SetString( "map", r.szMap[0] ? r.szMap : "-" );
			kv->SetString( "segments", r.nSegments > 0 ? VarArgs( "%d", r.nSegments ) : "-" );
			char szDate[32] = "-";
			const time_t when = (time_t)r.nFileTime;
			if ( const struct tm *t = localtime( &when ) )
				strftime( szDate, sizeof( szDate ), s_bGhMdRussian ? "%d.%m.%Y %H:%M" : "%Y-%m-%d %H:%M", t );
			kv->SetString( "date", szDate );
			char szTime[32] = "-";
			if ( r.flSeconds >= 0.0f )
			{
				GhFormatRunTimeMs( (long long)( (double)r.flSeconds * 1000.0 + 0.5 ), szTime, 24 );
				if ( !r.bLiveSplit )
				{
					Q_strncat( szTime, " *", sizeof( szTime ), COPY_ALL_CHARACTERS );
					bGameClock = true;
				}
			}
			kv->SetString( "time", szTime );
			kv->SetInt( "folder", m_nFolderImage );
			m_pList->AddItem( kv, (unsigned int)i, false, false );
			kv->deleteThis();
		}
		if ( m_pList->GetItemCount() > 0 )
			m_pList->SetSingleSelectedItem( m_pList->GetItemIDFromRow( 0 ) );
		m_pStatus->SetText( bGameClock ? GhMd_Text( GHMD_GAME_CLOCK ) : L"" );
	}

	CGhMyDemosList *m_pList;
	vgui::Label *m_pStatus;
	vgui::Button *m_pFolder, *m_pPlay, *m_pClose;
	CUtlVector<GhMyDemo_t> m_Runs;
	int m_nFolderImage;
	bool m_bCentered;
};

static vgui::DHANDLE<CGhMyDemos> s_hGhMyDemos;

static CGhMyDemos *GhMyDemos_Dialog()
{
	if ( !s_hGhMyDemos.Get() )
	{
		const vgui::VPANEL parent = enginevgui->GetPanel( PANEL_GAMEUIDLL );
		if ( !parent )
			return NULL;
		s_hGhMyDemos = new CGhMyDemos( parent );
	}
	return s_hGhMyDemos.Get();
}

static void GhMyDemos_Open()
{
	if ( CGhMyDemos *pDialog = GhMyDemos_Dialog() )
		pDialog->Open();
}

CON_COMMAND( gh_mydemos, "Open the list of your recorded runs (the main menu's My Demos button)." )
{
	GhMyDemos_Open();
}

CON_COMMAND( gh_mydemos_print, "Print what the My Demos dialog shows (rows, archives, buttons)." )
{
	if ( CGhMyDemos *pDialog = GhMyDemos_Dialog() )
		pDialog->Print();
}

CON_COMMAND_F( _gh_mydemos_test, "Lab: _gh_mydemos_test <row> play|folder (say what it would do) | run (press Play).", FCVAR_HIDDEN )
{
	CGhMyDemos *pDialog = args.ArgC() == 3 ? GhMyDemos_Dialog() : NULL;
	if ( pDialog )
		pDialog->TestRow( atoi( args.Arg( 1 ) ), args.Arg( 2 ) );
}
