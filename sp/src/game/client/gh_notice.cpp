//========= Ghosting Mod ==================================================//
//
// Purpose: the main-menu notice (owner, 2026-11-11): his message about the
// HLSR launcher, in a vgui Frame centred and modal over the main menu, with a
// "don't show again" checkbox and OK.
//
//   - Shown once per game start, when the main menu is up and settled and no
//     level is loaded, until the player ticks the box and presses OK. OK
//     without the tick and the window's X (also Esc, where vgui lets Esc
//     close a modal frame) close it for this game start.
//   - Never under -ghrender (launcher video exports, lab renders), never when
//     the HLSR launcher started the game (HLSR_PRESENCE_PIPE and a valid
//     HLSR_PRESENCE_TOKEN, gh_presence.cpp's rule; neither is logged), never
//     when a level or demo came before the menu settled. A level or demo that
//     starts under it (console, lab automation) closes it, not dismissed.
//   - The dismissal is the id GH_NOTICE_ID in cfg/gh_notice_seen.txt (one id
//     per line, DEFAULT_WRITE_PATH = the mod folder), not a cvar: HLSR config
//     builds overwrite config.cfg. A missing or broken file means not
//     dismissed; a failed write only means it shows again next start.
//   - Russian when engine->GetUILanguage() is "russian" - the language the
//     engine loaded the menu's and the mod's localization in - else English.
//     A small RU / EN switch at the top right (its own row, under the title
//     bar, above the text) swaps the text, the checkbox label and OK in place
//     for this game start; the checkbox keeps its state, and the frame, fitted
//     for the longer of the two texts, keeps its size. Not remembered.
//   - The two links open in the default browser through explorer.exe, as the
//     crash window opens its Discord link (gh_crash_dialog.cpp).
//
// Logs only with developer >= 1, one line per decision ("[GH notice] ...").
// The pure half (who, when, the file, wrapping, fitting, links) is
// gh_notice_logic.h, unit-tested by tools\saveload_lab\notice_tests.
//
// GH_NOTICE_LAB_HOOKS (lab builds only, build-notice-lab-client.cmd; never in
// a release DLL) adds the hidden _gh_notice_lab command: clicks on the
// notice's controls (their own click handlers) for check_notice_lab.py, and
// links that only log.
//
//=========================================================================//
#include "cbase.h"

#ifdef WIN32
// windows.h and the vgui headers disagree about a handful of macros: the
// Win32 names are only used through their W/A forms below.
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
#include <errno.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "ienginevgui.h"
#include "filesystem.h"
#include "tier0/icommandline.h"
#include "tier1/utlbuffer.h"
#include <vgui/IInput.h>
#include <vgui/IPanel.h>
#include <vgui/IScheme.h>
#include <vgui/ISurface.h>
#include <vgui/IVGui.h>
#include <vgui/Cursor.h>
#include <vgui_controls/Frame.h>
#include <vgui_controls/Button.h>
#include <vgui_controls/CheckButton.h>
#include "gh_notice_logic.h"
#include "gh_notice_text.h"
#include "gh_mainmenu.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// The menu must be up this long, without a break, before the notice opens:
// the menu has drawn, and a +map / +playdemo from the command line has begun.
#define GH_NOTICE_SETTLE_S		1.0
// The "on screen" line is written this long after opening (the Frame fades in).
#define GH_NOTICE_REPORT_S		0.5

//-----------------------------------------------------------------------------
// Fonts: Tahoma (Arial if that fails) at every size the fit can ask for, with
// no glyph range, so Cyrillic renders whatever the scheme fonts allow
// (ClientScheme's Default* fonts stop at 0x017F). Made on first use; vgui
// keeps fonts for the life of the process.
//-----------------------------------------------------------------------------
static vgui::HFont GhNotice_Font(int tall)
{
	static vgui::HFont s_Fonts[GH_NOTICE_FONT_MAX + 1];
	static bool s_bTried[GH_NOTICE_FONT_MAX + 1];
	if (tall < GH_NOTICE_FONT_MIN) tall = GH_NOTICE_FONT_MIN;
	if (tall > GH_NOTICE_FONT_MAX) tall = GH_NOTICE_FONT_MAX;
	if (!s_bTried[tall])
	{
		s_bTried[tall] = true;
		vgui::HFont font = vgui::surface()->CreateFont();
		if (font)
		{
#ifdef WIN32
			if (vgui::surface()->SetFontGlyphSet(font, "GorDIN", tall, 400, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS)
				|| vgui::surface()->SetFontGlyphSet(font, "Tahoma", tall, 400, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS)
				|| vgui::surface()->SetFontGlyphSet(font, "Arial", tall, 400, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS))
				s_Fonts[tall] = font;
#else
			// Prefer the 20th Anniversary GorDIN custom font (native Cyrillic + Latin),
			// falling back to a clean regular Linux sans-serif rather than Tahoma.
			if (vgui::surface()->SetFontGlyphSet(font, "GorDIN", tall, 400, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS)
				|| vgui::surface()->SetFontGlyphSet(font, "DejaVu Sans", tall, 400, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS)
				|| vgui::surface()->SetFontGlyphSet(font, "Liberation Sans", tall, 400, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS)
				|| vgui::surface()->SetFontGlyphSet(font, "Noto Sans", tall, 400, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS)
				|| vgui::surface()->SetFontGlyphSet(font, "Arial", tall, 400, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS))
				s_Fonts[tall] = font;
#endif
		}
	}
	return s_Fonts[tall];
}

static int GhNotice_CharWidth(void* ctx, wchar_t ch)
{
	return vgui::surface()->GetCharacterWidth(*(const vgui::HFont*)ctx, ch);
}

// A couple of pixels of slack between what the wrap measures and the panel's
// width: DrawPrintText places glyphs itself.
#define GH_NOTICE_WRAP_SLACK	2

// Space between lines: a GDI font's height is its cell, so lines would touch.
static int GhNotice_Leading(int fontTall)
{
	return fontTall / 5 > 2 ? fontTall / 5 : 2;
}

//-----------------------------------------------------------------------------
// Opening a link: "<windows dir>\explorer.exe" "<one of the two URLs>", the
// crash window's way (no ShellExecute). Nothing waited for, no handle kept.
//-----------------------------------------------------------------------------
static void GhNotice_OpenUrl(int url)
{
#ifdef WIN32
	wchar_t wszWindows[MAX_PATH];
	const UINT n = GetSystemWindowsDirectoryW(wszWindows, MAX_PATH);
	if (!n || n >= MAX_PATH)
		return;
	wchar_t wszCommand[MAX_PATH + 128];
	if (!GhNotice_BuildOpenCommand(wszWindows, url, wszCommand, ARRAYSIZE(wszCommand)))
		return;
	// The program is the command's first token, between its first two quotes.
	wchar_t wszProgram[MAX_PATH + 32];
	int k = 0;
	const wchar_t* p = wszCommand + 1;
	while (*p && *p != L'"' && k < (int)ARRAYSIZE(wszProgram) - 1)
		wszProgram[k++] = *p++;
	wszProgram[k] = 0;
	if (*p != L'"')
		return;
#ifdef GH_NOTICE_LAB_HOOKS
	// Lab builds never start anything: a browser could open on the owner's desktop.
	DevMsg("[GH notice lab] link: would start explorer.exe with %s\n", GhNotice_Url(url));
	return;
#else
	STARTUPINFOW si;
	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi;
	memset(&pi, 0, sizeof(pi));
	if (CreateProcessW(wszProgram, wszCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
	{
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		DevMsg("[GH notice] link opened: %s\n", GhNotice_Url(url));
	}
#endif
#else
	const char* pszUrl = GhNotice_Url(url);
	if (!pszUrl || !pszUrl[0])
		return;
#ifdef GH_NOTICE_LAB_HOOKS
	DevMsg("[GH notice lab] link: would start xdg-open with %s\n", pszUrl);
	return;
#else
	pid_t pid = fork();
	if (pid == 0)
	{
		pid_t grand = fork();
		if (grand == 0)
		{
			setsid();
			unsetenv("LD_LIBRARY_PATH");
			unsetenv("LD_PRELOAD");
			execlp("xdg-open", "xdg-open", pszUrl, (char*)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
	{
		int status = 0;
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
		DevMsg("[GH notice] link opened: %s\n", pszUrl);
	}
#endif
#endif
}

// The main menu's link marks (gh_mainmenu.cpp) open theirs the same way.
void GhNotice_OpenLink(int url) { GhNotice_OpenUrl(url); }

//-----------------------------------------------------------------------------
// The environment the HLSR launcher gives the game. Both values stay in this
// function's buffers and are wiped; neither is logged or stored.
//-----------------------------------------------------------------------------
static bool GhNotice_LaunchedByHlsrEnv()
{
	char szPipe[256];
	char szToken[80];
#ifdef WIN32
	const DWORD nPipe = GetEnvironmentVariableA("HLSR_PRESENCE_PIPE", szPipe, sizeof(szPipe));
	const DWORD nToken = GetEnvironmentVariableA("HLSR_PRESENCE_TOKEN", szToken, sizeof(szToken));
	const bool bResult = GhNotice_LaunchedByHlsr(nPipe > 0 && nPipe < sizeof(szPipe) ? szPipe : NULL,
		nToken > 0 && nToken < sizeof(szToken) ? szToken : NULL);
	SecureZeroMemory(szPipe, sizeof(szPipe));
	SecureZeroMemory(szToken, sizeof(szToken));
	return bResult;
#else
	const char* envPipe = getenv("HLSR_PRESENCE_PIPE");
	const char* envToken = getenv("HLSR_PRESENCE_TOKEN");
	szPipe[0] = 0; szToken[0] = 0;
	if (envPipe) Q_strncpy(szPipe, envPipe, sizeof(szPipe));
	if (envToken) Q_strncpy(szToken, envToken, sizeof(szToken));
	const bool bResult = GhNotice_LaunchedByHlsr(szPipe[0] ? szPipe : NULL, szToken[0] ? szToken : NULL);
	volatile char* vp = szPipe; for (size_t i = 0; i < sizeof(szPipe); ++i) vp[i] = 0;
	volatile char* vt = szToken; for (size_t i = 0; i < sizeof(szToken); ++i) vt[i] = 0;
	return bResult;
#endif
}

//-----------------------------------------------------------------------------
// The dismissal file
//-----------------------------------------------------------------------------
static bool GhNotice_IsDismissed()
{
	if (!g_pFullFileSystem)
		return false;
	CUtlBuffer buf;
	if (!g_pFullFileSystem->ReadFile(GH_NOTICE_SEEN_FILE, "DEFAULT_WRITE_PATH", buf, GH_NOTICE_SEEN_MAX_READ))
		return false;
	return GhNotice_SeenListsId((const char*)buf.Base(), buf.TellPut(), GH_NOTICE_ID);
}

static bool GhNotice_SaveDismissal()
{
	if (!g_pFullFileSystem)
		return false;
	CUtlBuffer old;
	const bool bHad = g_pFullFileSystem->ReadFile(GH_NOTICE_SEEN_FILE, "DEFAULT_WRITE_PATH", old, GH_NOTICE_SEEN_MAX_READ);
	char text[4096];
	const int n = GhNotice_BuildSeen(bHad ? (const char*)old.Base() : NULL, bHad ? old.TellPut() : 0,
		GH_NOTICE_ID, text, sizeof(text));
	if (n < 0)
		return false;
	g_pFullFileSystem->CreateDirHierarchy("cfg", "DEFAULT_WRITE_PATH");
	CUtlBuffer out;
	out.Put(text, n);
	if (!g_pFullFileSystem->WriteFile(GH_NOTICE_SEEN_FILE, "DEFAULT_WRITE_PATH", out))
		return false;
	return GhNotice_IsDismissed();		// read back: what the next start will see
}

static void GhNotice_FrameClosed(GhNoticeClose how, bool bTicked);

//-----------------------------------------------------------------------------
// The text: wrapped by GhNotice_Wrap, drawn line by line, the two URLs in a
// link colour, underlined, with a hand cursor, opened on a left click.
//-----------------------------------------------------------------------------
class CGhNoticeBody : public vgui::Panel
{
	DECLARE_CLASS_SIMPLE(CGhNoticeBody, vgui::Panel);
public:
	CGhNoticeBody(vgui::Panel* pParent, const wchar_t* pText)
		: BaseClass(pParent, "NoticeText"), m_pText(pText), m_nLen((int)wcslen(pText)), m_hFont(vgui::INVALID_FONT),
		m_nLeading(0), m_nLineHeight(1), m_nLines(0), m_nHover(-1), m_TextColor(230, 230, 230, 255)
	{
		m_nLinks = GhNotice_FindLinks(m_pText, m_nLen, m_Links, (int)ARRAYSIZE(m_Links));
		SetPaintBackgroundEnabled(false);
		SetKeyBoardInputEnabled(false);
		SetMouseInputEnabled(true);
	}

	const wchar_t* Text() const { return m_pText; }
	int Length() const { return m_nLen; }

	void SetTextFont(vgui::HFont font, int leading)
	{
		m_hFont = font;
		m_nLeading = leading;
		m_nLineHeight = (font ? vgui::surface()->GetFontTall(font) : 0) + leading;
		if (m_nLineHeight < 1)
			m_nLineHeight = 1;
		InvalidateLayout();
	}

	// The RU / EN switch: the other language's text, wrapped again at the next layout.
	void SetNoticeText(const wchar_t* pText)
	{
		m_pText = pText;
		m_nLen = (int)wcslen(pText);
		m_nLinks = GhNotice_FindLinks(m_pText, m_nLen, m_Links, (int)ARRAYSIZE(m_Links));
		m_nHover = -1;
		m_nLines = 0;
		InvalidateLayout();
		Repaint();
	}

	// Lab hooks: the centre of a link's first run, in this panel.
	bool LinkCenter(int url, int& x, int& y)
	{
		for (int line = 0; line < m_nLines; ++line)
		{
			Run runs[8];
			const int n = LineRuns(line, runs, (int)ARRAYSIZE(runs));
			for (int i = 0; i < n; ++i)
				if (runs[i].link >= 0 && m_Links[runs[i].link].url == url)
				{
					x = runs[i].x + runs[i].w / 2;
					y = line * m_nLineHeight + m_nLineHeight / 2;
					return true;
				}
		}
		return false;
	}

protected:
	virtual void ApplySchemeSettings(vgui::IScheme* pScheme)
	{
		BaseClass::ApplySchemeSettings(pScheme);
		m_TextColor = GetSchemeColor("Label.TextColor", Color(230, 230, 230, 255), pScheme);
		SetPaintBackgroundEnabled(false);
	}

	virtual void PerformLayout()
	{
		BaseClass::PerformLayout();
		vgui::HFont font = m_hFont;
		m_nLines = font ? GhNotice_Wrap(m_pText, m_nLen, GetWide() - GH_NOTICE_WRAP_SLACK, GhNotice_CharWidth, &font,
			m_Lines, (int)ARRAYSIZE(m_Lines)) : 0;
		if (m_nLines > (int)ARRAYSIZE(m_Lines))
			m_nLines = (int)ARRAYSIZE(m_Lines);
	}

	virtual void Paint()
	{
		if (!m_hFont)
			return;
		vgui::surface()->DrawSetTextFont(m_hFont);
		for (int line = 0; line < m_nLines; ++line)
		{
			const int y = line * m_nLineHeight + m_nLeading / 2;
			Run runs[8];
			const int n = LineRuns(line, runs, (int)ARRAYSIZE(runs));
			for (int i = 0; i < n; ++i)
			{
				const Run& r = runs[i];
				const Color c = r.link < 0 ? m_TextColor : r.link == m_nHover ? Color(170, 215, 255, 255) : Color(110, 180, 255, 255);
				vgui::surface()->DrawSetTextColor(c);
				vgui::surface()->DrawSetTextPos(r.x, y);
				vgui::surface()->DrawPrintText(m_pText + r.a, r.b - r.a);
				if (r.link >= 0)
				{
					const int base = y + m_nLineHeight - m_nLeading;	// the font cell's bottom
					vgui::surface()->DrawSetColor(c);
					vgui::surface()->DrawFilledRect(r.x, base - 1, r.x + r.w, base);
				}
			}
		}
	}

	virtual void OnCursorMoved(int x, int y)
	{
		const int link = LinkAt(x, y);
		if (link != m_nHover)
		{
			m_nHover = link;
			Repaint();
		}
		SetCursor(link >= 0 ? vgui::dc_hand : vgui::dc_arrow);
	}

	virtual void OnCursorExited()
	{
		if (m_nHover >= 0)
		{
			m_nHover = -1;
			Repaint();
		}
	}

	virtual void OnMousePressed(vgui::MouseCode code)
	{
		if (code != MOUSE_LEFT)
			return;
		int x, y;
		vgui::input()->GetCursorPos(x, y);
		ScreenToLocal(x, y);
		ClickAt(x, y);
	}

public:
	// A left click at x, y (this panel's coordinates): the link under it, if any, opens.
	void ClickAt(int x, int y)
	{
		const int link = LinkAt(x, y);
		if (link >= 0)
			GhNotice_OpenUrl(m_Links[link].url);
	}

private:
	struct Run { int a, b, x, w, link; };	// text[a, b) drawn at x, w wide; link: index into m_Links or -1

	int LineRuns(int line, Run* runs, int maxRuns)
	{
		vgui::HFont font = m_hFont;
		int pos = m_Lines[line].start, x = 0, n = 0;
		const int end = m_Lines[line].end;
		while (pos < end && n < maxRuns)
		{
			int link = -1, stop = end;
			for (int k = 0; k < m_nLinks; ++k)
			{
				if (pos >= m_Links[k].start && pos < m_Links[k].end)
				{
					link = k;
					stop = m_Links[k].end < end ? m_Links[k].end : end;
					break;
				}
				if (m_Links[k].start > pos && m_Links[k].start < stop)
					stop = m_Links[k].start;
			}
			Run& r = runs[n++];
			r.a = pos;
			r.b = stop;
			r.x = x;
			r.w = GhNotice_TextWidth(m_pText, pos, stop, GhNotice_CharWidth, &font);
			r.link = link;
			x += r.w;
			pos = stop;
		}
		return n;
	}

	int LinkAt(int x, int y)
	{
		if (y < 0 || x < 0)
			return -1;
		const int line = y / m_nLineHeight;
		if (line >= m_nLines)
			return -1;
		Run runs[8];
		const int n = LineRuns(line, runs, (int)ARRAYSIZE(runs));
		for (int i = 0; i < n; ++i)
			if (runs[i].link >= 0 && x >= runs[i].x && x < runs[i].x + runs[i].w)
				return runs[i].link;
		return -1;
	}

	const wchar_t* m_pText;
	int m_nLen;
	vgui::HFont m_hFont;
	int m_nLeading;
	int m_nLineHeight;
	GhNoticeLine m_Lines[160];
	int m_nLines;
	GhNoticeLink m_Links[4];
	int m_nLinks;
	int m_nHover;
	Color m_TextColor;
};

//-----------------------------------------------------------------------------
// The RU / EN switch, top right above the text: "RU" and "EN", the active one
// bright and underlined, the other dim (lighter under the mouse, hand cursor).
// A click on the other one posts "NoticeLanguage" to the frame, which swaps
// the text, the checkbox label and OK in place.
//-----------------------------------------------------------------------------
class CGhNoticeLangSwitch : public vgui::Panel
{
	DECLARE_CLASS_SIMPLE(CGhNoticeLangSwitch, vgui::Panel);
public:
	CGhNoticeLangSwitch(vgui::Panel* pParent, bool bRussian)
		: BaseClass(pParent, "NoticeLanguage"), m_hFont(vgui::INVALID_FONT), m_nGap(8), m_bRussian(bRussian),
		m_eHover(GH_NOTICE_SWITCH_NONE)
	{
		SetPaintBackgroundEnabled(false);
		SetKeyBoardInputEnabled(false);
		SetMouseInputEnabled(true);
	}

	void SetSwitchFont(vgui::HFont font, int gap)
	{
		m_hFont = font;
		m_nGap = gap;
		Repaint();
	}

	void SetRussian(bool bRussian)
	{
		m_bRussian = bRussian;
		Repaint();
	}

	int ContentWide()
	{
		return GhNotice_SwitchWidth(LabelWide(GH_NOTICE_SWITCH_RU_LABEL), m_nGap, LabelWide(GH_NOTICE_SWITCH_EN_LABEL));
	}

	// A left click at x, y (this panel's coordinates): the item under it, if it is not the
	// active one already, becomes the notice's language.
	void ClickAt(int x, int y)
	{
		if (y < 0 || y >= GetTall())
			return;
		const GhNoticeSwitchItem item = Hit(x);
		if (item == GH_NOTICE_SWITCH_NONE || GhNotice_SwitchIsRussian(item) == m_bRussian)
			return;
		if (GetParent())
			PostMessage(GetParent(), new KeyValues("NoticeLanguage", "russian", GhNotice_SwitchIsRussian(item) ? 1 : 0));
	}

	// Lab hooks: the centre of an item, in this panel.
	void ItemCenter(GhNoticeSwitchItem item, int& x, int& y)
	{
		const int wideRu = LabelWide(GH_NOTICE_SWITCH_RU_LABEL);
		x = item == GH_NOTICE_SWITCH_RU ? wideRu / 2 : wideRu + m_nGap + LabelWide(GH_NOTICE_SWITCH_EN_LABEL) / 2;
		y = GetTall() / 2;
	}

protected:
	virtual void Paint()
	{
		if (!m_hFont)
			return;
		const int fontTall = vgui::surface()->GetFontTall(m_hFont);
		const int y = (GetTall() - fontTall - 2) / 2;
		vgui::surface()->DrawSetTextFont(m_hFont);
		for (int i = 0; i < 2; ++i)
		{
			const GhNoticeSwitchItem item = i == 0 ? GH_NOTICE_SWITCH_RU : GH_NOTICE_SWITCH_EN;
			const wchar_t* label = i == 0 ? GH_NOTICE_SWITCH_RU_LABEL : GH_NOTICE_SWITCH_EN_LABEL;
			const int x = i == 0 ? 0 : LabelWide(GH_NOTICE_SWITCH_RU_LABEL) + m_nGap;
			const bool bActive = GhNotice_SwitchIsRussian(item) == m_bRussian;
			const Color c = bActive ? Color(255, 255, 255, 255) : item == m_eHover ? Color(225, 225, 225, 255) : Color(185, 185, 185, 255);
			vgui::surface()->DrawSetTextColor(c);
			vgui::surface()->DrawSetTextPos(x, y);
			vgui::surface()->DrawPrintText(label, 2);
			if (bActive)
			{
				vgui::surface()->DrawSetColor(c);
				vgui::surface()->DrawFilledRect(x, y + fontTall + 1, x + LabelWide(label), y + fontTall + 2);
			}
		}
	}

	virtual void OnCursorMoved(int x, int y)
	{
		GhNoticeSwitchItem item = Hit(x);
		if (item != GH_NOTICE_SWITCH_NONE && GhNotice_SwitchIsRussian(item) == m_bRussian)
			item = GH_NOTICE_SWITCH_NONE;		// the active one is not a link
		if (item != m_eHover)
		{
			m_eHover = item;
			Repaint();
		}
		SetCursor(item != GH_NOTICE_SWITCH_NONE ? vgui::dc_hand : vgui::dc_arrow);
	}

	virtual void OnCursorExited()
	{
		if (m_eHover != GH_NOTICE_SWITCH_NONE)
		{
			m_eHover = GH_NOTICE_SWITCH_NONE;
			Repaint();
		}
	}

	virtual void OnMousePressed(vgui::MouseCode code)
	{
		if (code != MOUSE_LEFT)
			return;
		int x, y;
		vgui::input()->GetCursorPos(x, y);
		ScreenToLocal(x, y);
		ClickAt(x, y);
	}

private:
	int LabelWide(const wchar_t* label)
	{
		int w = 0, h = 0;
		if (m_hFont)
			vgui::surface()->GetTextSize(m_hFont, label, w, h);
		return w;
	}

	GhNoticeSwitchItem Hit(int x)
	{
		return GhNotice_SwitchHit(x, LabelWide(GH_NOTICE_SWITCH_RU_LABEL), m_nGap, LabelWide(GH_NOTICE_SWITCH_EN_LABEL));
	}

	vgui::HFont m_hFont;
	int m_nGap;
	bool m_bRussian;
	GhNoticeSwitchItem m_eHover;
};

//-----------------------------------------------------------------------------
// The frame: title bar with its X, the RU / EN switch, the text, then the
// checkbox and OK.
//-----------------------------------------------------------------------------
struct GhNoticeMeasureCtx
{
	const wchar_t* text[2];
	int len[2];
};

// The line height and the larger line count of the two languages: one frame
// size for both, so the switch never clips the text or resizes the window.
static void GhNotice_Measure(void* ctx, int fontTall, int textWide, int* lineHeight, int* lines)
{
	const GhNoticeMeasureCtx* m = (const GhNoticeMeasureCtx*)ctx;
	vgui::HFont font = GhNotice_Font(fontTall);
	*lineHeight = (font ? vgui::surface()->GetFontTall(font) : fontTall) + GhNotice_Leading(fontTall);
	if (*lineHeight < 1)
		*lineHeight = 1;
	*lines = 0;
	for (int i = 0; font && i < 2; ++i)
	{
		const int n = m->text[i] ? GhNotice_Wrap(m->text[i], m->len[i], textWide - GH_NOTICE_WRAP_SLACK, GhNotice_CharWidth,
			&font, NULL, 0) : 0;
		if (n > *lines)
			*lines = n;
	}
}

static GhNoticeMeasureCtx GhNotice_MeasureCtx(const wchar_t* text0, const wchar_t* text1)
{
	GhNoticeMeasureCtx ctx;
	ctx.text[0] = text0;
	ctx.len[0] = text0 ? (int)wcslen(text0) : 0;
	ctx.text[1] = text1;
	ctx.len[1] = text1 ? (int)wcslen(text1) : 0;
	return ctx;
}

class CGhNoticeFrame : public vgui::Frame
{
	DECLARE_CLASS_SIMPLE(CGhNoticeFrame, vgui::Frame);
public:
	CGhNoticeFrame(vgui::VPANEL parent, bool bRussian)
		: BaseClass(NULL, "GhNotice", false, true), m_bRussian(bRussian), m_eClose(GH_NOTICE_CLOSE_X), m_bClosed(false),
		m_nScreenWide(0), m_nScreenTall(0)
	{
		memset(&m_Layout, 0, sizeof(m_Layout));
		SetParent(parent);
		SetTitle(GH_NOTICE_TITLE, false);
		SetDeleteSelfOnClose(true);
		SetSizeable(false);
		SetMoveable(true);
		SetMenuButtonVisible(false);
		SetMinimizeButtonVisible(false);
		SetMaximizeButtonVisible(false);
		SetCloseButtonVisible(true);

		m_pSwitch = new CGhNoticeLangSwitch(this, bRussian);
		m_pBody = new CGhNoticeBody(this, GhNotice_Text(bRussian));
		m_pDontShow = new vgui::CheckButton(this, "DontShowAgain", "");
		m_pDontShow->SetText(GhNotice_DontShowLabel(bRussian));
		m_pDontShow->SetSelected(false);
		m_pOk = new vgui::Button(this, "Ok", "", this, "ok");
		m_pOk->SetText(GhNotice_OkLabel(bRussian));
		GetFocusNavGroup().SetDefaultButton(m_pOk);
	}

	bool IsRussian() const { return m_bRussian; }

	// CRC32 of what the controls hold now (their UTF-8): the text the body draws,
	// the checkbox label and OK. The log lines prove the swap byte for byte.
	void ReadBack(unsigned int& text, unsigned int& label, unsigned int& ok)
	{
		wchar_t buf[256];
		text = GhNotice_WideCrc(m_pBody->Text());
		buf[0] = 0;
		m_pDontShow->GetText(buf, sizeof(buf));
		label = GhNotice_WideCrc(buf);
		buf[0] = 0;
		m_pOk->GetText(buf, sizeof(buf));
		ok = GhNotice_WideCrc(buf);
	}

	// Lines of one language's text at the fitted font and width.
	int LinesFor(bool bRussian)
	{
		GhNoticeMeasureCtx ctx = GhNotice_MeasureCtx(GhNotice_Text(bRussian), NULL);
		int lineHeight = 0, lines = 0;
		GhNotice_Measure(&ctx, m_Layout.fontTall, m_Layout.textWide, &lineHeight, &lines);
		return lines;
	}

	// Font and size for the current screen. The Frame's edges (title bar,
	// borders) come from its scheme, so the scheme is applied first.
	void Fit()
	{
		MakeReadyForUse();
		int sw = 0, sh = 0;
		vgui::surface()->GetScreenSize(sw, sh);
		const int probe = 1000;
		SetSize(probe, probe);
		int cx, cy, cw, ch;
		GetClientArea(cx, cy, cw, ch);
		GhNoticeMeasureCtx ctx = GhNotice_MeasureCtx(GH_NOTICE_TEXT_RU, GH_NOTICE_TEXT_EN);	// one size for both languages
		m_Layout = GhNotice_Fit(sw, sh, probe - cw, probe - ch, GhNotice_Measure, &ctx);
		m_nScreenWide = sw;
		m_nScreenTall = sh;

		vgui::HFont font = GhNotice_Font(m_Layout.fontTall);
		m_pBody->SetTextFont(font, GhNotice_Leading(m_Layout.fontTall));
		m_pSwitch->SetSwitchFont(font, m_Layout.fontTall);
		if (font)
		{
			m_pDontShow->SetFont(font);
			m_pOk->SetFont(font);
		}
		SetSize(m_Layout.frameWide, m_Layout.frameTall);
		MoveToCenterOfScreen();
		InvalidateLayout(true);
	}

	const GhNoticeLayout& Layout() const { return m_Layout; }
	bool IsTicked() { return m_pDontShow->IsSelected(); }
	int ScreenWide() const { return m_nScreenWide; }
	int ScreenTall() const { return m_nScreenTall; }

	// A level or demo started under the notice: closed, not dismissed.
	void CloseForLevel()
	{
		if (m_bClosed)
			return;		// closing already (the Frame may still be fading out)
		m_eClose = GH_NOTICE_CLOSE_LEVEL;
		Close();
	}

#ifdef GH_NOTICE_LAB_HOOKS
	// A click on a control, through the control's own click handler: what a mouse
	// click on it ends in (the checkbox toggles, OK and the title bar's X fire
	// their commands at this frame; a link is hit-tested at its centre and opened).
	bool LabClick(const char* what)
	{
		vgui::Button* button = NULL;
		if (!Q_stricmp(what, "ru") || !Q_stricmp(what, "en"))
		{
			int x = 0, y = 0;
			m_pSwitch->ItemCenter(!Q_stricmp(what, "ru") ? GH_NOTICE_SWITCH_RU : GH_NOTICE_SWITCH_EN, x, y);
			m_pSwitch->ClickAt(x, y);
			return true;
		}
		if (!Q_stricmp(what, "tick")) button = m_pDontShow;
		else if (!Q_stricmp(what, "ok")) button = m_pOk;
		else if (!Q_stricmp(what, "x")) button = dynamic_cast<vgui::Button*>(FindChildByName("frame_close"));
		else if (!Q_stricmp(what, "hlsr") || !Q_stricmp(what, "discord"))
		{
			int x = 0, y = 0;
			if (!m_pBody->LinkCenter(!Q_stricmp(what, "hlsr") ? GH_NOTICE_URL_HLSR_INDEX : GH_NOTICE_URL_DISCORD_INDEX, x, y))
				return false;
			m_pBody->ClickAt(x, y);
			return true;
		}
		if (!button || !button->IsVisible() || !button->IsEnabled())
			return false;
		button->DoClick();
		return true;
	}
#endif

protected:
	virtual void PerformLayout()
	{
		BaseClass::PerformLayout();
		int x, y, w, h;
		GetClientArea(x, y, w, h);
		const GhNoticeLayout& L = m_Layout;
		// The switch: right-aligned in its own row under the title bar, so it touches neither the title nor the text.
		const int switchWide = m_pSwitch->ContentWide() + 2;
		m_pSwitch->SetBounds(x + w - L.pad - switchWide, y + L.pad, switchWide, L.switchTall);
		const int textY = y + L.pad + L.switchTall + L.switchGap;
		m_pBody->SetBounds(x + L.pad, textY, L.textWide, L.textTall);
		const int rowY = textY + L.textTall + L.gap;
		int okWide = L.fontTall * 6;
		if (okWide < 64)
			okWide = 64;
		m_pOk->SetBounds(x + w - L.pad - okWide, rowY, okWide, L.rowTall);
		const int checkWide = (x + w - L.pad - okWide - L.pad) - (x + L.pad);
		m_pDontShow->SetBounds(x + L.pad, rowY, checkWide > 0 ? checkWide : 1, L.rowTall);
	}

	// From the RU / EN switch: the text, the checkbox label and OK in the other
	// language, in place. The frame keeps its size (fitted for both languages),
	// the checkbox keeps its state, nothing closes.
	MESSAGE_FUNC_INT(OnNoticeLanguage, "NoticeLanguage", russian)
	{
		const bool bRussian = russian != 0;
		if (bRussian == m_bRussian || m_bClosed)
			return;
		m_bRussian = bRussian;
		m_pBody->SetNoticeText(GhNotice_Text(bRussian));
		m_pDontShow->SetText(GhNotice_DontShowLabel(bRussian));
		m_pOk->SetText(GhNotice_OkLabel(bRussian));
		m_pSwitch->SetRussian(bRussian);
		InvalidateLayout();
		Repaint();
		unsigned int text = 0, label = 0, ok = 0;
		ReadBack(text, label, ok);
		int fx, fy, fw, fh;
		GetBounds(fx, fy, fw, fh);
		DevMsg("[GH notice] language: %s (switch) text_crc=%08x label_crc=%08x ok_crc=%08x ticked=%d frame=%dx%d\n",
			bRussian ? "russian" : "english", text, label, ok, m_pDontShow->IsSelected() ? 1 : 0, fw, fh);
	}

	virtual void OnCommand(const char* command)
	{
		if (!Q_stricmp(command, "ok"))
		{
			m_eClose = GH_NOTICE_CLOSE_OK;
			Close();
			return;
		}
		BaseClass::OnCommand(command);
	}

	// Every way out ends here once: OK (m_eClose set above), the X or Esc
	// (the default, GH_NOTICE_CLOSE_X), a level start (CloseForLevel).
	virtual void OnClose()
	{
		if (!m_bClosed)
		{
			m_bClosed = true;
			GhNotice_FrameClosed(m_eClose, m_pDontShow->IsSelected());
		}
		BaseClass::OnClose();
	}

	virtual void OnScreenSizeChanged(int iOldWide, int iOldTall)
	{
		BaseClass::OnScreenSizeChanged(iOldWide, iOldTall);
		Fit();
	}

private:
	CGhNoticeLangSwitch* m_pSwitch;
	CGhNoticeBody* m_pBody;
	vgui::CheckButton* m_pDontShow;
	vgui::Button* m_pOk;
	bool m_bRussian;
	GhNoticeClose m_eClose;
	bool m_bClosed;
	GhNoticeLayout m_Layout;
	int m_nScreenWide, m_nScreenTall;
};

//-----------------------------------------------------------------------------
// When: once per game start, from the client's per-frame game systems (they
// run in the main menu too).
//-----------------------------------------------------------------------------
class CGhNoticeSystem : public CAutoGameSystemPerFrame
{
public:
	CGhNoticeSystem() : CAutoGameSystemPerFrame("CGhNoticeSystem"), m_bRenderChecked(false), m_bDecided(false),
		m_dOpenedAt(0.0), m_bReportPending(false) {}

	virtual void Update(float frametime)
	{
		if (!engine || !enginevgui || !ThreadInMainThread())
			return;
		CGhNoticeFrame* pFrame = m_hFrame.Get();
		if (pFrame)
		{
			if (LevelLoadingOrDemo())
			{
				pFrame->CloseForLevel();
				return;
			}
			if (m_bReportPending && Plat_FloatTime() - m_dOpenedAt >= GH_NOTICE_REPORT_S)
			{
				m_bReportPending = false;
				ReportOnScreen(pFrame);
			}
			return;
		}
		if (m_bDecided)
			return;
		if (!m_bRenderChecked)
		{
			m_bRenderChecked = true;
			if (CommandLine()->FindParm("-ghrender"))
			{
				m_bDecided = true;
				DevMsg("[GH notice] not shown: %s\n", GhNotice_GateName(GH_NOTICE_GATE_RENDER));
				return;
			}
		}
		const GhNoticeStep step = m_Start.Step(MenuReady(), LevelOrDemo(), Plat_FloatTime(), GH_NOTICE_SETTLE_S);
		if (step == GH_NOTICE_STEP_WAIT)
			return;
		m_bDecided = true;
		if (step == GH_NOTICE_STEP_MISSED)
		{
			DevMsg("[GH notice] not shown: a level or demo started before the main menu\n");
			return;
		}
		if (step != GH_NOTICE_STEP_OPEN)
			return;
		const GhNoticeGate gate = GhNotice_Gate(false, GhNotice_LaunchedByHlsrEnv(), GhNotice_IsDismissed());
		if (gate != GH_NOTICE_GATE_SHOW)
		{
			DevMsg("[GH notice] not shown: %s\n", GhNotice_GateName(gate));
			return;
		}
		Open();
	}

private:
	// The main menu is up: GameUI visible, nothing loading, no level (a menu
	// background map is not one), no other modal dialog (a startup video).
	static bool MenuReady()
	{
		if (!enginevgui->IsGameUIVisible() || engine->IsDrawingLoadingImage() || engine->IsPlayingDemo())
			return false;
		if (!GhMainMenu_IsSettled())
			return false;
		if (engine->IsConnected() && !(engine->IsInGame() && engine->IsLevelMainMenuBackground()))
			return false;
		return vgui::input()->GetAppModalSurface() == 0;
	}

	static bool LevelOrDemo()
	{
		return engine->IsPlayingDemo() || (engine->IsInGame() && !engine->IsLevelMainMenuBackground());
	}

	// While the notice is open: anything but the menu (or its background map).
	static bool LevelLoadingOrDemo()
	{
		return engine->IsPlayingDemo() || engine->IsDrawingLoadingImage()
			|| (engine->IsConnected() && !(engine->IsInGame() && engine->IsLevelMainMenuBackground()));
	}

	void Open()
	{
		char szLanguage[64];
		szLanguage[0] = 0;
		engine->GetUILanguage(szLanguage, sizeof(szLanguage));
		const bool bRussian = GhNotice_IsRussianUi(szLanguage);
		CGhNoticeFrame* pFrame = new CGhNoticeFrame(enginevgui->GetPanel(PANEL_GAMEUIDLL), bRussian);
		m_hFrame = pFrame;
		pFrame->Fit();
		pFrame->DoModal();
		const GhNoticeLayout& L = pFrame->Layout();
		unsigned int text = 0, label = 0, ok = 0;
		pFrame->ReadBack(text, label, ok);
		// lines = the text block (the longer language); lines_ru / lines_en = each language at this font and width.
		DevMsg("[GH notice] shown: id=%s lang=%s ui_language=%s text_crc=%08x label_crc=%08x ok_crc=%08x font=%d lines=%d "
			"lines_ru=%d lines_en=%d text=%dx%d frame=%dx%d screen=%dx%d fits=%d\n", GH_NOTICE_ID,
			bRussian ? "russian" : "english", szLanguage[0] ? szLanguage : "-", text, label, ok, L.fontTall, L.lines,
			pFrame->LinesFor(true), pFrame->LinesFor(false), L.textWide, L.textTall, L.frameWide, L.frameTall,
			pFrame->ScreenWide(), pFrame->ScreenTall(), L.fits ? 1 : 0);
		m_dOpenedAt = Plat_FloatTime();
		m_bReportPending = true;
	}

	// What vgui says about the frame a moment after it opened.
	static void ReportOnScreen(CGhNoticeFrame* pFrame)
	{
		const vgui::VPANEL v = pFrame->GetVPanel();
		int x, y, w, h;
		pFrame->GetBounds(x, y, w, h);
		int sw = 0, sh = 0;
		vgui::surface()->GetScreenSize(sw, sh);
		DevMsg("[GH notice] on screen: visible=%d fully_visible=%d popup=%d modal=%d gameui_visible=%d parent_gameui=%d "
			"bounds=%d,%d,%dx%d inside_screen=%d alpha=%d\n",
			vgui::ipanel()->IsVisible(v) ? 1 : 0, vgui::ipanel()->IsFullyVisible(v) ? 1 : 0, pFrame->IsPopup() ? 1 : 0,
			vgui::input()->GetAppModalSurface() == v ? 1 : 0, enginevgui->IsGameUIVisible() ? 1 : 0,
			pFrame->GetVParent() == enginevgui->GetPanel(PANEL_GAMEUIDLL) ? 1 : 0, x, y, w, h,
			(x >= 0 && y >= 0 && x + w <= sw && y + h <= sh) ? 1 : 0, pFrame->GetAlpha());
	}

	bool m_bRenderChecked;
	bool m_bDecided;
	GhNoticeStart m_Start;
	vgui::DHANDLE<CGhNoticeFrame> m_hFrame;
	double m_dOpenedAt;
	bool m_bReportPending;

#ifdef GH_NOTICE_LAB_HOOKS
public:
	CGhNoticeFrame* LabFrame() { return m_hFrame.Get(); }
#endif
};

static CGhNoticeSystem s_GhNoticeSystem;

static void GhNotice_FrameClosed(GhNoticeClose how, bool bTicked)
{
	if (!GhNotice_ShouldSave(how, bTicked))
	{
		DevMsg("[GH notice] closed by %s, don't show again %s: nothing saved, shown again next game start\n",
			GhNotice_CloseName(how), bTicked ? "ticked" : "not ticked");
		return;
	}
	const bool bSaved = GhNotice_SaveDismissal();
	DevMsg("[GH notice] closed by %s, don't show again ticked: %s %s\n", GhNotice_CloseName(how),
		bSaved ? "saved" : "could not save", GH_NOTICE_SEEN_FILE);
}

#ifdef GH_NOTICE_LAB_HOOKS
//-----------------------------------------------------------------------------
// Lab only: _gh_notice_lab state | click <tick|ok|x|hlsr|discord|ru|en>. A click
// runs the control's own click handler (CGhNoticeFrame::LabClick). Mouse input
// injected into vgui (IInputInternal) did not reach the buttons on the lab's
// hidden desktop (2026-11-11: no tick, no close), so the hook starts one step
// later, where a real click lands.
//-----------------------------------------------------------------------------
CON_COMMAND_F(_gh_notice_lab, "", FCVAR_HIDDEN | FCVAR_DONTRECORD)
{
	CGhNoticeFrame* pFrame = s_GhNoticeSystem.LabFrame();
	if (args.ArgC() >= 2 && !Q_stricmp(args[1], "state"))
	{
		unsigned int text = 0, label = 0, ok = 0;
		if (pFrame)
			pFrame->ReadBack(text, label, ok);
		Msg("[GH notice lab] state: open=%d ticked=%d modal=%d lang=%s text_crc=%08x label_crc=%08x ok_crc=%08x\n",
			pFrame ? 1 : 0, pFrame && pFrame->IsTicked() ? 1 : 0,
			pFrame && vgui::input()->GetAppModalSurface() == pFrame->GetVPanel() ? 1 : 0,
			!pFrame ? "-" : pFrame->IsRussian() ? "russian" : "english", text, label, ok);
		return;
	}
	if (args.ArgC() >= 3 && !Q_stricmp(args[1], "click"))
	{
		if (!pFrame || !pFrame->LabClick(args[2]))
		{
			Msg("[GH notice lab] click %s: no such control open\n", args[2]);
			return;
		}
		Msg("[GH notice lab] click %s\n", args[2]);
		return;
	}
	Msg("[GH notice lab] usage: _gh_notice_lab state | click <tick|ok|x|hlsr|discord|ru|en>\n");
}
#endif
