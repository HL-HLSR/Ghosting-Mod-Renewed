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
//     gh_screenshot then takes one startmovie frame as screenshots/<name>.tga instead.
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
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#include <mmsystem.h>	// PlaySoundA; winmm.lib is linked by client_base.vpc
#pragma warning(pop)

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
	static ConVarRef s_volume("volume");
	if (CommandLine()->FindParm("-nosound") || (s_volume.IsValid() && s_volume.GetFloat() <= 0.0f))
		return;
	// Static: SND_ASYNC plays from this buffer after the call returns.
	static unsigned char s_wav[GH_SCREENSHOT_CLICK_BYTES];
	static bool s_built = GhScreenshot_BuildClick(s_wav, (int)sizeof(s_wav));
	if (s_built)
		PlaySoundA((LPCSTR)s_wav, NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

// The playback picture in flight: startmovie runs for a frame or two, then endmovie; its first frame is
// renamed to the screenshot's name and any later frame removed (CGhScreenshotSystem::Update).
static char s_szMovieName[GH_SCREENSHOT_NAME_MAX];
static int s_nMovieFrames = -1;	// -1: none in flight

static bool GhScreenshot_StartPlaybackShot(const char* name)
{
	if (s_nMovieFrames >= 0 || CommandLine()->FindParm("-ghrender"))
	{
		Warning("gh_screenshot: %s\n", s_nMovieFrames >= 0 ? "the previous picture is still being written"
			: "-ghrender already writes every frame");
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
	return true;
}

static void GhScreenshot_PlaybackShotFrame()
{
	if (s_nMovieFrames < 0)
		return;
	++s_nMovieFrames;
	if (s_nMovieFrames == 1)
		GhDemoDispatch("endmovie");	// the movie wrote this frame; at most one more follows
	if (s_nMovieFrames < 3)
		return;
	char first[GH_SCREENSHOT_PATH_MAX], kept[GH_SCREENSHOT_PATH_MAX], extra[GH_SCREENSHOT_PATH_MAX];
	if (GhScreenshot_TgaPath(s_szMovieName, 0, first, (int)sizeof(first)) && GhScreenshot_TgaPath(s_szMovieName, -1, kept, (int)sizeof(kept)))
	{
		if (!g_pFullFileSystem->FileExists(first, GH_SCREENSHOT_PATH_ID) || !g_pFullFileSystem->RenameFile(first, kept, GH_SCREENSHOT_PATH_ID))
			Warning("gh_screenshot: the demo picture %s was not written\n", first);
		for (int k = 1; k < 8 && GhScreenshot_TgaPath(s_szMovieName, k, extra, (int)sizeof(extra)); ++k)
			if (g_pFullFileSystem->FileExists(extra, GH_SCREENSHOT_PATH_ID))
				g_pFullFileSystem->RemoveFile(extra, GH_SCREENSHOT_PATH_ID);
	}
	s_nMovieFrames = -1;
}

CON_COMMAND(gh_screenshot,"Save a .jpg screenshot to the mod's screenshots folder, named after the map and the local date and time.")
{
	// The last name handed to the engine: "jpeg" writes it a frame or two later, so a second
	// press in the same second must not find that name still free.
	static char s_lastBase[GH_SCREENSHOT_NAME_MAX];
	static int s_lastIndex = 0;
	static bool s_hinted = false;

	char map[GH_SCREENSHOT_MAP_MAX + 1];
	GhScreenshot_MapPart(engine->GetLevelName(), engine->IsInGame() && !engine->IsLevelMainMenuBackground(),
		map, (int)sizeof(map));
	SYSTEMTIME st;
	GetLocalTime(&st);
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
		// writer does: one frame of "startmovie ... tga", kept as screenshots/<name>.tga.
		if (!GhScreenshot_StartPlaybackShot(name))
			return;
		GhScreenshot_PlayClick();
		char tga[GH_SCREENSHOT_PATH_MAX];
		GhScreenshot_TgaPath(name, -1, tga, (int)sizeof(tga));
		Msg("Screenshot: %s (a demo plays: the engine writes no .jpg then)\n", tga);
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
		PlaySoundA(NULL, NULL, 0);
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
