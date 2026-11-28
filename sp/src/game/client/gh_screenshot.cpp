//========= Ghosting Mod ==================================================//
//
// Purpose: F12 screenshots (owner, 2026-11-27) with a camera-shutter click.
//
//   - gh_screenshot saves screenshots/<map>_<YYYY-MM-DD>_<HH-MM-SS>.jpg in the
//     mod folder (DEFAULT_WRITE_PATH) through the engine's own "jpeg <name>",
//     at jpeg_quality; _2, _3 ... when the name is taken. Client only: no
//     run timer or ghost state is touched. "jpeg" and the F12 bind are run
//     directly (GhDemoDispatch), not through the command buffer, so a native
//     demo never records them: a viewer of the run's demo must not take a
//     screenshot named after the runner's map and clock.
//   - While a demo plays the engine's "jpeg" writes no file (lab 2026-11-28: from the console,
//     from client code, with every mod option and patch off), but its movie writer works, so
//     gh_screenshot then takes one startmovie frame as screenshots/<name>.tga instead - its endmovie is
//     sent only once that frame is on disk, so a movie the player records themselves is never ended by
//     it (the engine starts no second movie: there is then no picture); not with the console open
//     (the movie writer skips those frames, and loading screens: the wait for the frame does not count them).
//   - The click is a WAV made in memory (gh_screenshot_name.h) and played by
//     Win32 PlaySound: no sound file ships. Silent under -nosound and at
//     volume 0.
//   - F12 is bound to gh_screenshot only when F12 has no binding, checked
//     once the startup configs ran (config.cfg starts with unbindall, so a
//     bind made at client Init would be lost). An existing F12 is never
//     replaced.
//
// The pure half (name, unique suffix, click) is gh_screenshot_name.h,
// unit-tested by tools\screenshot\screenshot_name_tests.cpp.
//
//=========================================================================//
#include "cbase.h"
#include "filesystem.h"
#include "tier0/icommandline.h"
#include "gh_screenshot_name.h"
#include "gh_demo_commands.h"

// Same pragma dance as gh_image.cpp: windows.h and the Source headers
// disagree about a handful of macros.
#ifdef WIN32
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#include <mmsystem.h>	// PlaySoundA; winmm.lib is linked by client_base.vpc
#pragma warning(pop)
#else
#include <time.h>
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#define GH_SCREENSHOT_PATH_ID		"DEFAULT_WRITE_PATH"
// HudUpdate frames before the bind check: the startup configs run in the first frames.
#define GH_SCREENSHOT_BIND_FRAME	30

static bool GhScreenshot_Exists(void*, const char* relPath)
{
	return g_pFullFileSystem->FileExists(relPath, GH_SCREENSHOT_PATH_ID);
}

static void GhScreenshot_PlayClick()
{
#ifdef WIN32	// shortcut: no click outside Windows (PlaySound), add an SDL/engine sound when one is wanted
	static ConVarRef s_volume("volume");
	if (CommandLine()->FindParm("-nosound") || (s_volume.IsValid() && s_volume.GetFloat() <= 0.0f))
		return;
	// Static: SND_ASYNC plays from this buffer after the call returns.
	static unsigned char s_wav[GH_SCREENSHOT_CLICK_BYTES];
	static bool s_built = GhScreenshot_BuildClick(s_wav, (int)sizeof(s_wav));
	if (s_built)
		PlaySoundA((LPCSTR)s_wav, NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
#endif
}

// The playback picture in flight: startmovie, and once its first frame is on disk, endmovie; that frame is
// renamed to the screenshot's name and any later frame removed (GhScreenshot_PlaybackShotFrame).
static char s_szMovieName[GH_SCREENSHOT_NAME_MAX];
static int s_nMovieFrames = -1;	// -1: none in flight; else client frames since startmovie, then since endmovie
static bool s_bMovieEnded = false;	// our endmovie was sent
// Client frames to wait for the movie's first frame, and then for it to be free to rename (a slow disk; the
// engine may still hold it open), as the -ghrender collector waits (gh_demo_render.h).
#define GH_SCREENSHOT_TGA_FRAMES	200

static bool GhScreenshot_StartPlaybackShot(const char* name)
{
	const char* why = s_nMovieFrames >= 0 ? "the previous picture is still being written"
		: CommandLine()->FindParm("-ghrender") ? "-ghrender already writes every frame"
		: engine->IsDrawingLoadingImage() ? "the demo's level is loading"
		// The movie writer skips every frame drawn with the console open: no picture would come.
		: engine->Con_IsVisible() ? "while a demo plays the picture is a movie frame, and none is written with the console open - "
			"close the console and use the key (F12)"
		: NULL;
	if (why)
	{
		Warning("gh_screenshot: no picture - %s\n", why);
		return false;
	}
	char cmd[GH_SCREENSHOT_PATH_MAX + 32];
	Q_snprintf(cmd, sizeof(cmd), "startmovie %s/%s_ tga", GH_SCREENSHOT_DIR, name);
	if (!GhDemoDispatch(cmd))
	{
		Warning("gh_screenshot: the engine's startmovie command is not available\n");
		return false;
	}
	Q_strncpy(s_szMovieName, name, sizeof(s_szMovieName));
	s_nMovieFrames = 0;
	s_bMovieEnded = false;
	return true;
}

// Whether one movie frame can be written to the screenshots folder now: a file of a frame's size (24-bit .tga).
static bool GhScreenshot_CanWrite(const char* name)
{
	char probe[GH_SCREENSHOT_PATH_MAX];
	Q_snprintf(probe, sizeof(probe), "%s/%s.tmp", GH_SCREENSHOT_DIR, name);
	FileHandle_t file = g_pFullFileSystem->Open(probe, "wb", GH_SCREENSHOT_PATH_ID);
	if (!file)
		return false;
	static char s_block[65536];	// zeros; not const, so it takes no room in the DLL file
	bool written = true;
	for (int left = ScreenWidth() * ScreenHeight() * 3 + 18; written && left > 0; left -= (int)sizeof(s_block))
		written = g_pFullFileSystem->Write(s_block, sizeof(s_block), file) == (int)sizeof(s_block);
	g_pFullFileSystem->Close(file);
	g_pFullFileSystem->RemoveFile(probe, GH_SCREENSHOT_PATH_ID);
	return written;
}

static void GhScreenshot_PlaybackShotFrame()
{
	if (s_nMovieFrames < 0)
		return;
	char first[GH_SCREENSHOT_PATH_MAX], kept[GH_SCREENSHOT_PATH_MAX], extra[GH_SCREENSHOT_PATH_MAX];
	if (!GhScreenshot_TgaPath(s_szMovieName, 0, first, (int)sizeof(first)) || !GhScreenshot_TgaPath(s_szMovieName, -1, kept, (int)sizeof(kept)))
	{
		s_nMovieFrames = -1;
		return;
	}
	const bool exists = g_pFullFileSystem->FileExists(first, GH_SCREENSHOT_PATH_ID);
	if (!s_bMovieEnded)
	{
		// The endmovie is ours to send only once our movie's first frame is on disk. While the player records a
		// movie of their own the engine never starts ours (the engine has no call that tells: its tool
		// interface's IsRecordingMovie stays false for a console startmovie, lab 2026-11-28), no frame of ours
		// comes, and an endmovie would end theirs: none is sent, and the picture is given up.
		// The movie writer skips frames drawn with the console open or under a loading screen: the wait does
		// not count them, or it would give up there and leave our movie recording once they are over.
		switch (GhScreenshot_FirstFrameStep(&s_nMovieFrames, exists, engine->Con_IsVisible() || engine->IsDrawingLoadingImage(),
			GH_SCREENSHOT_TGA_FRAMES))
		{
		case GH_SCREENSHOT_END:
			GhDemoDispatch("endmovie");
			s_bMovieEnded = true;
			s_nMovieFrames = 0;
			break;
		case GH_SCREENSHOT_GIVE_UP:
			// No frame of ours although frames were written: the engine did not start our movie (the player's
			// own is recording), or ours runs and its frames cannot be written. Where a file cannot be written
			// the movie is ours to end - it would go on for the rest of the session.
			if (GhScreenshot_CanWrite(s_szMovieName))
				Warning("gh_screenshot: no picture - the engine did not start the picture's movie: a movie is being recorded already (startmovie), "
					"and the picture would end it\n");
			else
			{
				GhDemoDispatch("endmovie");
				Warning("gh_screenshot: no picture - nothing can be written to %s/ (the picture's movie was ended)\n", GH_SCREENSHOT_DIR);
			}
			s_nMovieFrames = -1;
			break;
		}
		return;
	}
	if (++s_nMovieFrames < 2)
		return;	// the movie may write one more frame after its endmovie
	// Still open in the engine: again on the next frames, for a while.
	const bool done = exists && g_pFullFileSystem->RenameFile(first, kept, GH_SCREENSHOT_PATH_ID);
	if (!done && s_nMovieFrames < GH_SCREENSHOT_TGA_FRAMES)
		return;
	if (done)
		Msg("Screenshot: %s (a demo plays: the engine writes no .jpg then)\n", kept);
	else
		Warning("gh_screenshot: the demo picture %s could not be renamed to %s\n", first, kept);
	for (int k = 1; k < 8 && GhScreenshot_TgaPath(s_szMovieName, k, extra, (int)sizeof(extra)); ++k)
		if (g_pFullFileSystem->FileExists(extra, GH_SCREENSHOT_PATH_ID))
			g_pFullFileSystem->RemoveFile(extra, GH_SCREENSHOT_PATH_ID);
	s_nMovieFrames = -1;
}

CON_COMMAND(gh_screenshot,"Save a screenshot to the mod's screenshots folder, named after the map and the local date and time: a .jpg in the game; "
	"while a demo plays a .tga (one movie frame: not while a movie is being recorded, and not with the console open - use the key).")
{
	// The last name handed to the engine: "jpeg" writes it a frame or two later, so a second
	// press in the same second must not find that name still free.
	static char s_lastBase[GH_SCREENSHOT_NAME_MAX];
	static int s_lastIndex = 0;
	static bool s_hinted = false;

	char map[GH_SCREENSHOT_MAP_MAX + 1];
	GhScreenshot_MapPart(engine->GetLevelName(), engine->IsInGame() && !engine->IsLevelMainMenuBackground(),
		map, (int)sizeof(map));
#ifdef WIN32
	SYSTEMTIME st;
	GetLocalTime(&st);
#else
	struct { int wYear, wMonth, wDay, wHour, wMinute, wSecond; } st;
	const time_t now = time(NULL);
	struct tm local;
	localtime_r(&now, &local);
	st.wYear = local.tm_year + 1900; st.wMonth = local.tm_mon + 1; st.wDay = local.tm_mday;
	st.wHour = local.tm_hour; st.wMinute = local.tm_min; st.wSecond = local.tm_sec;
#endif
	char base[GH_SCREENSHOT_NAME_MAX], name[GH_SCREENSHOT_NAME_MAX], rel[GH_SCREENSHOT_PATH_MAX];
	int index = 0;
	if (!GhScreenshot_BaseName(map, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, base, (int)sizeof(base))
		|| !GhScreenshot_UniqueName(base, Q_strcmp(base, s_lastBase) == 0 ? s_lastIndex + 1 : 1, GhScreenshot_Exists,
			NULL, name, (int)sizeof(name), &index)
		|| !GhScreenshot_RelPath(name, rel, (int)sizeof(rel)))
	{
		Warning("gh_screenshot: no free file name in %s/\n", GH_SCREENSHOT_DIR);
		return;
	}
	Q_strncpy(s_lastBase, base, sizeof(s_lastBase));
	s_lastIndex = index;

	g_pFullFileSystem->CreateDirHierarchy(GH_SCREENSHOT_DIR, GH_SCREENSHOT_PATH_ID);
	if (engine->IsPlayingDemo())
	{
		// The engine's jpeg/screenshot write nothing while a demo plays (lab 2026-11-28); its movie
		// writer does: one frame of "startmovie ... tga", kept as screenshots/<name>.tga. The console line
		// comes when the file is there (GhScreenshot_PlaybackShotFrame), or says that it is not.
		if (GhScreenshot_StartPlaybackShot(name))
			GhScreenshot_PlayClick();
		return;
	}
	char cmd[GH_SCREENSHOT_NAME_MAX + 16];
	Q_snprintf(cmd, sizeof(cmd), "jpeg \"%s\"", name);
	if (!GhDemoDispatch(cmd))
	{
		Warning("gh_screenshot: the engine's jpeg command is not available\n");
		return;
	}
	GhScreenshot_PlayClick();
	Msg("Screenshot: %s\n", rel);
	if (!s_hinted)
	{
		s_hinted = true;
		Msg("If the Steam overlay is on, its own F12 screenshot key fires too; change it in Steam settings (In Game) if you get two.\n");
	}
}

//-----------------------------------------------------------------------------
// F12 -> gh_screenshot when F12 is free: once GH_SCREENSHOT_BIND_FRAME client
// frames after start (the per-frame game systems run in the main menu too),
// and once more at the first level as a backstop in case the startup configs
// ran later than that.
//-----------------------------------------------------------------------------
static void GhScreenshot_BindF12IfFree()
{
	// Never while a demo records or plays: a recorded bind makes playback refuse the segment.
	if (engine->IsRecordingDemo() || engine->IsPlayingDemo())
		return;
	const char* pszBinding = engine->Key_BindingForKey(KEY_F12);
	if (pszBinding && pszBinding[0])
		return;
	// Now, not queued: a config still waiting in the buffer then binds F12 after us and wins.
	if (GhDemoDispatch("bind F12 gh_screenshot"))
		Msg("F12 had no binding: bound it to gh_screenshot.\n");
}

class CGhScreenshotSystem : public CAutoGameSystemPerFrame
{
public:
	CGhScreenshotSystem() : CAutoGameSystemPerFrame("CGhScreenshotSystem"), m_nFrames(0), m_bLevelChecked(false) {}

	virtual void Update(float)
	{
		GhScreenshot_PlaybackShotFrame();
		if (m_nFrames > GH_SCREENSHOT_BIND_FRAME)
			return;
		if (++m_nFrames > GH_SCREENSHOT_BIND_FRAME)
			GhScreenshot_BindF12IfFree();
	}

	// The click plays from client.dll memory: stop it before the DLL goes.
	virtual void Shutdown()
	{
#ifdef WIN32
		PlaySoundA(NULL, NULL, 0);
#endif
	}

	virtual void LevelInitPostEntity()
	{
		if (m_bLevelChecked)
			return;
		m_bLevelChecked = true;
		GhScreenshot_BindF12IfFree();
	}

private:
	int m_nFrames;
	bool m_bLevelChecked;
};

static CGhScreenshotSystem s_GhScreenshotSystem;
