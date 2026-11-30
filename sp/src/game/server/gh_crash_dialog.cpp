//========= Ghosting Mod ==================================================//
//
// Purpose: The crash window: "Oops! Ghosting Mod Renewed just crashed!", the
// headline, the Discord invite link, the real paths of the .txt and the .dmp
// in read-only edits, and the Open folder and Close buttons.
//
// A Win32 dialog from an in-memory template (DialogBoxIndirectParamW): no
// resources, no comctl32, no owner window (like the MessageBoxA it replaces),
// topmost. CrashHandler.cpp shows it where that MessageBoxA ran: on the
// faulting thread, or on the stack overflow reporter thread.
//
// The crash path: everything this file keeps is static (the template, the
// paths, the command line); this code allocates nothing but the link's
// underlined font (GDI, created once, deleted with the window). Explorer is
// started only from a click on Open folder (ruling R8) or on the Discord link
// (explorer hands the URL to the default browser), never waited for.
//
// No cbase.h and no precompiled header: the scratch harness that shows the
// window on a hidden desktop compiles this file as it is.
//
//=========================================================================//

#ifdef _WIN32
#include <windows.h>
#include <string.h>

#include "gh_crash_text.h"		// GhCrash_BuildSelectCommand, GhCrash_CanSelectW, GhCrash_BuildDiscordCommand
#include "gh_crash_dialog.h"

// The dialog's own instance (no resources are loaded from it).
extern "C" IMAGE_DOS_HEADER __ImageBase;

// Control ids are fixed: the lab reads 1010 and 1011 (and can read the link, 1008, the same way).
#define GH_CRASHDLG_ID_OPEN		1001
#define GH_CRASHDLG_ID_ICON		1002
#define GH_CRASHDLG_ID_HEADING	1003
#define GH_CRASHDLG_ID_HEADLINE	1004
#define GH_CRASHDLG_ID_MESSAGE	1005
#define GH_CRASHDLG_ID_TXTLABEL	1006
#define GH_CRASHDLG_ID_DMPLABEL	1007
#define GH_CRASHDLG_ID_LINK		1008		// the Discord invite (a notifying static)
#define GH_CRASHDLG_ID_LINKLABEL	1009		// "Discord:"
#define GH_CRASHDLG_ID_TXT		1010
#define GH_CRASHDLG_ID_DMP		1011
#define GH_CRASHDLG_ID_ZIP		1012		// the archive of both (CrashHandler.cpp, CreateCrashZip)
#define GH_CRASHDLG_ID_ZIPLABEL	1013

#define GH_CRASHDLG_TITLE		"Ghosting Mod Renewed"
#define GH_CRASHDLG_HEADING		"Oops! Ghosting Mod Renewed just crashed!"
// The second paragraph says what a memory dump can hold, so a player knows what the .zip shares (owner, 2026-11-06).
// One literal: GH_CRASHDLG_WIDE widens only the first of several (VS2013 C2308 on wide + narrow).
#define GH_CRASHDLG_MSG_ZIP		"A crash archive was saved: the crash log and a memory dump of the game in one .zip. Please send the .zip file to us on Discord - drag it from the folder into the chat.\r\nThe memory dump is a copy of parts of the game's memory at the crash: it can show your Windows user name, your player name and recent chat lines."
#define GH_CRASHDLG_MSG_TXT		"A crash log was saved. Please send the .txt file to us on Discord - drag it from the folder into the chat."
#define GH_CRASHDLG_MSG_DMP		"The crash log could not be written. A minidump was saved - please send it to us on Discord."
#define GH_CRASHDLG_MSG_NONE	"No crash files could be written."
#define GH_CRASHDLG_NOT_WRITTEN	"not written"

// C15: the window is shown by this code, not only by the dialog manager (see GhCrashDialog_MakeVisible).
#define GH_CRASHDLG_WM_SHOW		(WM_APP + 0x47)		// posted from WM_INITDIALOG
#define GH_CRASHDLG_TIMER		0x4743				// re-checks during the first 2 s
#define GH_CRASHDLG_TIMER_MS	200
#define GH_CRASHDLG_TIMER_TICKS	10

#define GH_CRASHDLG_WIDE2(s)	L##s
#define GH_CRASHDLG_WIDE(s)		GH_CRASHDLG_WIDE2(s)

// Paths come from CrashHandler.cpp's MAX_PATH * 2 byte buffers: in the ANSI code page one byte or
// more per character, so as many wide characters always suffice.
#define GH_CRASHDLG_PATH_CHARS	(MAX_PATH * 2)

//---------------------------------------------------------------
// The template (dialog units, MS Shell Dlg 8):
//
//   [!]  Oops! Ghosting Mod Renewed just crashed!
//        <headline, up to two lines>
//        <message, up to five lines (the .zip one takes four at 96 DPI)>
//        Discord:    https://discord.com/invite/8Np6brWBuz   (1008: a link)
//        Archive:    [1012 .zip path, read-only, wrapped      ]
//                    [  over two lines                        ]
//        Crash log:  [1010 .txt path, read-only, wrapped      ]
//                    [  over two lines                        ]
//        Minidump:   [1011 .dmp path, read-only, wrapped      ]
//                    [  over two lines                        ]
//                                         [Open folder] [Close]
//
// Tab order is template order: the three edits, Open folder, Close (the link is
// not a tab stop: the mouse opens it, the keys stay as they were). The edits
// are multi-line so a long path wraps and its file name stays in view (C12);
// a path longer than two lines scrolls with the caret (ES_AUTOVSCROLL, no
// scroll bar).
//---------------------------------------------------------------
#define GH_CRASHDLG_CX			380
#define GH_CRASHDLG_CY			195

#define GH_CRASHDLG_BUTTON		0x0080
#define GH_CRASHDLG_EDIT		0x0081
#define GH_CRASHDLG_STATIC		0x0082

struct GhCrashDialogItem
{
	DWORD style;
	short x, y, cx, cy;
	WORD id;
	WORD cls;
	const wchar_t* text;
};

static const GhCrashDialogItem s_aItems[] =
{
	{ SS_ICON, 7, 7, 21, 20, GH_CRASHDLG_ID_ICON, GH_CRASHDLG_STATIC, L"" },
	{ SS_LEFT | SS_NOPREFIX, 40, 7, 333, 9, GH_CRASHDLG_ID_HEADING, GH_CRASHDLG_STATIC, GH_CRASHDLG_WIDE(GH_CRASHDLG_HEADING) },
	{ SS_LEFT | SS_NOPREFIX, 40, 20, 333, 17, GH_CRASHDLG_ID_HEADLINE, GH_CRASHDLG_STATIC, L"" },
	{ SS_LEFT | SS_NOPREFIX, 40, 40, 333, 41, GH_CRASHDLG_ID_MESSAGE, GH_CRASHDLG_STATIC, L"" },
	{ SS_LEFT | SS_NOPREFIX, 40, 84, 40, 8, GH_CRASHDLG_ID_LINKLABEL, GH_CRASHDLG_STATIC, L"Discord:" },
	{ SS_LEFT | SS_NOPREFIX | SS_NOTIFY, 82, 84, 291, 9, GH_CRASHDLG_ID_LINK, GH_CRASHDLG_STATIC, GH_CRASH_DISCORD_URL_W },
	{ SS_LEFT | SS_NOPREFIX, 40, 100, 40, 8, GH_CRASHDLG_ID_ZIPLABEL, GH_CRASHDLG_STATIC, L"Archive:" },
	{ ES_LEFT | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_BORDER | WS_TABSTOP | WS_GROUP, 82, 98, 291, 20,
		GH_CRASHDLG_ID_ZIP, GH_CRASHDLG_EDIT, L"" },
	{ SS_LEFT | SS_NOPREFIX, 40, 124, 40, 8, GH_CRASHDLG_ID_TXTLABEL, GH_CRASHDLG_STATIC, L"Crash log:" },
	{ ES_LEFT | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_BORDER | WS_TABSTOP | WS_GROUP, 82, 122, 291, 20,
		GH_CRASHDLG_ID_TXT, GH_CRASHDLG_EDIT, L"" },
	{ SS_LEFT | SS_NOPREFIX, 40, 148, 40, 8, GH_CRASHDLG_ID_DMPLABEL, GH_CRASHDLG_STATIC, L"Minidump:" },
	{ ES_LEFT | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_BORDER | WS_TABSTOP | WS_GROUP, 82, 146, 291, 20,
		GH_CRASHDLG_ID_DMP, GH_CRASHDLG_EDIT, L"" },
	{ BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP, 259, 174, 60, 14, GH_CRASHDLG_ID_OPEN, GH_CRASHDLG_BUTTON, L"Open folder" },
	{ BS_DEFPUSHBUTTON | WS_TABSTOP, 323, 174, 50, 14, IDCANCEL, GH_CRASHDLG_BUTTON, L"Close" },
};

// DLGTEMPLATE and the DLGITEMTEMPLATEs after it; DWORD elements, so DWORD-aligned.
static DWORD s_aTemplate[1024];

struct GhCrashDialogWriter
{
	WORD* p;
	WORD* end;
	bool bFull;
};

static void Tpl_Word(GhCrashDialogWriter& w, WORD value)
{
	if (w.p < w.end)
		*w.p++ = value;
	else
		w.bFull = true;
}

static void Tpl_Dword(GhCrashDialogWriter& w, DWORD value)
{
	Tpl_Word(w, LOWORD(value));
	Tpl_Word(w, HIWORD(value));
}

static void Tpl_Text(GhCrashDialogWriter& w, const wchar_t* s)
{
	for (; *s; ++s)
		Tpl_Word(w, (WORD)*s);
	Tpl_Word(w, 0);
}

// Every DLGITEMTEMPLATE starts on a DWORD boundary.
static void Tpl_Align(GhCrashDialogWriter& w)
{
	if (((size_t)w.p) & 2)
		Tpl_Word(w, 0);
}

static bool GhCrashDialog_BuildTemplate()
{
	GhCrashDialogWriter w;
	w.p = (WORD*)s_aTemplate;
	w.end = (WORD*)(s_aTemplate + ARRAYSIZE(s_aTemplate));
	w.bFull = false;

	// DLGTEMPLATE
	Tpl_Dword(w, DS_SETFONT | DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU);
	Tpl_Dword(w, WS_EX_TOPMOST);
	Tpl_Word(w, (WORD)ARRAYSIZE(s_aItems));
	Tpl_Word(w, 0);		// x, y: DS_CENTER places it
	Tpl_Word(w, 0);
	Tpl_Word(w, GH_CRASHDLG_CX);
	Tpl_Word(w, GH_CRASHDLG_CY);
	Tpl_Word(w, 0);		// no menu
	Tpl_Word(w, 0);		// the standard dialog class
	Tpl_Text(w, GH_CRASHDLG_WIDE(GH_CRASHDLG_TITLE));
	Tpl_Word(w, 8);		// DS_SETFONT: point size, then the face
	Tpl_Text(w, L"MS Shell Dlg");

	for (int k = 0; k < (int)ARRAYSIZE(s_aItems); k++)
	{
		const GhCrashDialogItem& item = s_aItems[k];
		Tpl_Align(w);
		Tpl_Dword(w, item.style | WS_CHILD | WS_VISIBLE);
		Tpl_Dword(w, 0);
		Tpl_Word(w, (WORD)item.x);
		Tpl_Word(w, (WORD)item.y);
		Tpl_Word(w, (WORD)item.cx);
		Tpl_Word(w, (WORD)item.cy);
		Tpl_Word(w, item.id);
		Tpl_Word(w, 0xFFFF);	// a predefined class by atom
		Tpl_Word(w, item.cls);
		Tpl_Text(w, item.text);
		Tpl_Word(w, 0);			// no creation data
	}
	return !w.bFull;
}

//---------------------------------------------------------------
// What the window shows, set before it is created. Static: one crash per
// process, and nothing on the crashed thread's stack beyond a frame or two.
//---------------------------------------------------------------
struct GhCrashDialogState
{
	wchar_t wszHeadline[512];
	wchar_t wszTxt[GH_CRASHDLG_PATH_CHARS];
	wchar_t wszDmp[GH_CRASHDLG_PATH_CHARS];
	wchar_t wszZip[GH_CRASHDLG_PATH_CHARS];
	wchar_t wszCommand[MAX_PATH + GH_CRASHDLG_PATH_CHARS + 64];
	wchar_t wszProgram[MAX_PATH + 16];
	const wchar_t* pwszOpen;		// the file Open folder selects: the .zip, else the .txt, else the .dmp,
									// each only when explorer can select it (GhCrash_CanSelectW), else NULL
	const wchar_t* pwszMessage;
	WNDPROC apfnEdit[3];			// the edits' own procedures (1010, 1011, 1012)
	HFONT hLinkFont;				// the dialog font underlined, for 1008; deleted in WM_DESTROY
	int nShowTicks;					// GH_CRASHDLG_TIMER ticks so far
	bool bEnded;					// closed by Close, Esc or the title-bar X
};
static GhCrashDialogState s_Dlg;
static char s_szFallback[4096];

// An ANSI string as shown: CP_ACP, like every path the crash handler builds. "" when absent.
static void GhCrashDialog_Widen(const char* psz, wchar_t* pwszOut, int nOutChars)
{
	pwszOut[0] = 0;
	if (!psz || !psz[0])
		return;
	if (!MultiByteToWideChar(CP_ACP, 0, psz, -1, pwszOut, nOutChars))
		pwszOut[0] = 0;
}

// Ctrl+A arrives as WM_CHAR 1; not every version of the edit control selects all on it. Copying
// (Ctrl+C) is the edit's own and works while it is read-only. A multi-line edit asks the dialog for
// every key (DLGC_WANTALLKEYS) and for Tab; these are read-only, so Enter (Close, the default),
// Esc (Close) and Tab (the next control) stay the dialog's.
static LRESULT CALLBACK GhCrashDialog_EditProc(HWND hEdit, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (msg == WM_CHAR && wParam == 1)
	{
		SendMessageW(hEdit, EM_SETSEL, 0, -1);
		return 0;
	}
	const int id = GetDlgCtrlID(hEdit);
	const WNDPROC pfnEdit = s_Dlg.apfnEdit[id == GH_CRASHDLG_ID_ZIP ? 2 : (id == GH_CRASHDLG_ID_DMP ? 1 : 0)];
	if (!pfnEdit)
		return DefWindowProcW(hEdit, msg, wParam, lParam);
	const LRESULT result = CallWindowProcW(pfnEdit, hEdit, msg, wParam, lParam);
	if (msg == WM_GETDLGCODE)
		return result & ~(LRESULT)(DLGC_WANTALLKEYS | DLGC_WANTTAB);
	return result;
}

static void GhCrashDialog_Subclass(HWND hDlg, int id, int k)
{
	s_Dlg.apfnEdit[k] = NULL;
	HWND hEdit = GetDlgItem(hDlg, id);
	if (hEdit)
		s_Dlg.apfnEdit[k] = (WNDPROC)(LONG_PTR)SetWindowLongPtrW(hEdit, GWLP_WNDPROC, (LONG_PTR)GhCrashDialog_EditProc);
}

// C15: a launcher's STARTUPINFO show value (STARTF_USESHOWWINDOW: hidden, minimized, maximized)
// replaces the first ShowWindow(SW_SHOWNORMAL) of the process's top-level windows, once. The game
// window does not always use it up, and then the dialog manager's own show of this window took it: the
// window stayed hidden or minimized while the process waited for Close. So the window is shown here, a
// second time when the first call was the replaced one (C18: a maximized one too, so it is not left
// full-screen with its controls in a corner), then put on top and in front (SWP_SHOWWINDOW is not
// replaced). bFocusClose: the first time only, so later re-checks never move the player's focus.
static void GhCrashDialog_MakeVisible(HWND hDlg, bool bFocusClose)
{
	for (int k = 0; k < 2 && (!IsWindowVisible(hDlg) || IsIconic(hDlg) || IsZoomed(hDlg)); k++)
		ShowWindow(hDlg, SW_SHOWNORMAL);
	SetWindowPos(hDlg, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
	SetForegroundWindow(hDlg);
	if (bFocusClose)
		SendMessageW(hDlg, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(hDlg, IDCANCEL), TRUE);
}

// The Discord link: the dialog's font underlined (created once, deleted in WM_DESTROY), and the control
// narrowed to its text, so the hand cursor and the click end where the URL does.
static void GhCrashDialog_InitLink(HWND hDlg)
{
	HWND hLink = GetDlgItem(hDlg, GH_CRASHDLG_ID_LINK);
	HFONT hDlgFont = (HFONT)SendMessageW(hDlg, WM_GETFONT, 0, 0);
	if (!hLink || !hDlgFont)
		return;
	LOGFONTW lf;
	if (GetObjectW(hDlgFont, sizeof(lf), &lf) == sizeof(lf))
	{
		lf.lfUnderline = TRUE;
		s_Dlg.hLinkFont = CreateFontIndirectW(&lf);
		if (s_Dlg.hLinkFont)
			SendMessageW(hLink, WM_SETFONT, (WPARAM)s_Dlg.hLinkFont, FALSE);
	}
	HDC hdc = GetDC(hLink);
	if (!hdc)
		return;
	HGDIOBJ hOld = SelectObject(hdc, s_Dlg.hLinkFont ? s_Dlg.hLinkFont : hDlgFont);
	SIZE size;
	const bool bMeasured = GetTextExtentPoint32W(hdc, GH_CRASH_DISCORD_URL_W, (int)(sizeof(GH_CRASH_DISCORD_URL) - 1),
		&size) != FALSE;
	SelectObject(hdc, hOld);
	ReleaseDC(hLink, hdc);
	RECT rc;
	if (bMeasured && size.cx > 0 && GetClientRect(hLink, &rc) && size.cx + 2 < rc.right)
		SetWindowPos(hLink, NULL, 0, 0, size.cx + 2, rc.bottom, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void GhCrashDialog_Init(HWND hDlg)
{
	HICON hIcon = LoadIcon(NULL, IDI_WARNING);
	if (hIcon)
		SendDlgItemMessageW(hDlg, GH_CRASHDLG_ID_ICON, STM_SETICON, (WPARAM)hIcon, 0);
	GhCrashDialog_InitLink(hDlg);
	SetDlgItemTextW(hDlg, GH_CRASHDLG_ID_HEADLINE, s_Dlg.wszHeadline);
	SetDlgItemTextW(hDlg, GH_CRASHDLG_ID_MESSAGE, s_Dlg.pwszMessage);
	SetDlgItemTextW(hDlg, GH_CRASHDLG_ID_TXT, s_Dlg.wszTxt[0] ? s_Dlg.wszTxt : GH_CRASHDLG_WIDE(GH_CRASHDLG_NOT_WRITTEN));
	SetDlgItemTextW(hDlg, GH_CRASHDLG_ID_DMP, s_Dlg.wszDmp[0] ? s_Dlg.wszDmp : GH_CRASHDLG_WIDE(GH_CRASHDLG_NOT_WRITTEN));
	SetDlgItemTextW(hDlg, GH_CRASHDLG_ID_ZIP, s_Dlg.wszZip[0] ? s_Dlg.wszZip : GH_CRASHDLG_WIDE(GH_CRASHDLG_NOT_WRITTEN));
	EnableWindow(GetDlgItem(hDlg, GH_CRASHDLG_ID_OPEN), s_Dlg.pwszOpen ? TRUE : FALSE);
	GhCrashDialog_Subclass(hDlg, GH_CRASHDLG_ID_TXT, 0);
	GhCrashDialog_Subclass(hDlg, GH_CRASHDLG_ID_DMP, 1);
	GhCrashDialog_Subclass(hDlg, GH_CRASHDLG_ID_ZIP, 2);
	// Enter and the first focus are Close's: nothing starts without a deliberate click.
	SendMessageW(hDlg, DM_SETDEFID, IDCANCEL, 0);
	SetFocus(GetDlgItem(hDlg, IDCANCEL));
	SetForegroundWindow(hDlg);
	// Shown from the modal loop, whichever comes first of this and the dialog manager's own show; then
	// checked again for 2 s in case a later show is the replaced one.
	if (!PostMessageW(hDlg, GH_CRASHDLG_WM_SHOW, 0, 0))
		GhCrashDialog_MakeVisible(hDlg, true);
	SetTimer(hDlg, GH_CRASHDLG_TIMER, GH_CRASHDLG_TIMER_MS, NULL);
}

// %SystemRoot% as GetSystemWindowsDirectoryW gives it (R8); false when it does not fit.
static bool GhCrashDialog_WindowsDir(wchar_t* pwszOut)
{
	const UINT n = GetSystemWindowsDirectoryW(pwszOut, MAX_PATH);
	return n && n < MAX_PATH;
}

// Starts s_Dlg.wszCommand: the program is its first token, between its first two quotes. No handle is
// inherited, nothing is waited for, both handles are closed. When anything fails the window stays as it is.
static void GhCrashDialog_Start()
{
	int k = 0;
	const wchar_t* p = s_Dlg.wszCommand + 1;
	while (*p && *p != L'"' && k < (int)ARRAYSIZE(s_Dlg.wszProgram) - 1)
		s_Dlg.wszProgram[k++] = *p++;
	s_Dlg.wszProgram[k] = 0;
	if (s_Dlg.wszCommand[0] != L'"' || *p != L'"')
		return;

	STARTUPINFOW si;
	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi;
	memset(&pi, 0, sizeof(pi));
	if (CreateProcessW(s_Dlg.wszProgram, s_Dlg.wszCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
	{
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
	}
}

// Ruling R8: "<windows dir>\explorer.exe" /select,"<path>" with the .zip (else the .txt, else the .dmp) selected; the
// command and its quoting are GhCrash_BuildSelectCommand's, which refuses a relative path, a '"' or a
// trailing '\'.
static void GhCrashDialog_OpenFolder()
{
	if (!s_Dlg.pwszOpen)
		return;		// the button is disabled then; a stray WM_COMMAND starts nothing
	wchar_t wszWindows[MAX_PATH];
	if (!GhCrashDialog_WindowsDir(wszWindows))
		return;
	if (!GhCrash_BuildSelectCommand(wszWindows, s_Dlg.pwszOpen, s_Dlg.wszCommand, (int)ARRAYSIZE(s_Dlg.wszCommand)))
		return;
	GhCrashDialog_Start();
}

// The Discord link, on a click only: "<windows dir>\explorer.exe" "https://discord.com/invite/8Np6brWBuz"
// (GhCrash_BuildDiscordCommand; a constant URL). Explorer hands it to the default browser; no ShellExecute.
static void GhCrashDialog_OpenDiscord()
{
	wchar_t wszWindows[MAX_PATH];
	if (!GhCrashDialog_WindowsDir(wszWindows))
		return;
	if (!GhCrash_BuildDiscordCommand(wszWindows, s_Dlg.wszCommand, (int)ARRAYSIZE(s_Dlg.wszCommand)))
		return;
	GhCrashDialog_Start();
}

static void GhCrashDialog_End(HWND hDlg)
{
	s_Dlg.bEnded = true;
	EndDialog(hDlg, IDCANCEL);
}

// Whatever faults in here (Open folder on a corrupt heap, say) leaves the window open as it was.
static INT_PTR CALLBACK GhCrashDialog_Proc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
	__try
	{
		switch (msg)
		{
		case WM_INITDIALOG:
			GhCrashDialog_Init(hDlg);
			return FALSE;	// the focus is set (Close)
		case GH_CRASHDLG_WM_SHOW:
			GhCrashDialog_MakeVisible(hDlg, true);
			return TRUE;
		case WM_TIMER:
			if (wParam != GH_CRASHDLG_TIMER)
				break;
			if (++s_Dlg.nShowTicks >= GH_CRASHDLG_TIMER_TICKS)
				KillTimer(hDlg, GH_CRASHDLG_TIMER);
			if (!IsWindowVisible(hDlg) || IsIconic(hDlg) || IsZoomed(hDlg))
				GhCrashDialog_MakeVisible(hDlg, false);
			return TRUE;
		case WM_COMMAND:
			switch (LOWORD(wParam))
			{
			case GH_CRASHDLG_ID_OPEN:
				if (HIWORD(wParam) == BN_CLICKED)
					GhCrashDialog_OpenFolder();
				return TRUE;
			case GH_CRASHDLG_ID_LINK:
				if (HIWORD(wParam) == STN_CLICKED)
					GhCrashDialog_OpenDiscord();
				return TRUE;
			case IDOK:
			case IDCANCEL:		// Close, Enter, Esc
				GhCrashDialog_End(hDlg);
				return TRUE;
			}
			break;
		case WM_CLOSE:			// the title-bar X
			GhCrashDialog_End(hDlg);
			return TRUE;
		case WM_CTLCOLORSTATIC:	// the link in the system's link colour (also used by the read-only edits: untouched)
			if ((HWND)lParam != GetDlgItem(hDlg, GH_CRASHDLG_ID_LINK))
				break;
			SetTextColor((HDC)wParam, GetSysColor(COLOR_HOTLIGHT));
			SetBkColor((HDC)wParam, GetSysColor(COLOR_BTNFACE));
			return (INT_PTR)GetSysColorBrush(COLOR_BTNFACE);
		case WM_SETCURSOR:		// the hand over the link
		{
			if ((HWND)wParam != GetDlgItem(hDlg, GH_CRASHDLG_ID_LINK))
				break;
			HCURSOR hHand = LoadCursor(NULL, IDC_HAND);
			if (!hHand)
				break;
			SetCursor(hHand);
			SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, TRUE);
			return TRUE;
		}
		case WM_DESTROY:		// the link's font goes with the window (the static gets the dialog's back first)
			if (s_Dlg.hLinkFont)
			{
				SendDlgItemMessageW(hDlg, GH_CRASHDLG_ID_LINK, WM_SETFONT, (WPARAM)SendMessageW(hDlg, WM_GETFONT, 0, 0), FALSE);
				DeleteObject(s_Dlg.hLinkFont);
				s_Dlg.hLinkFont = NULL;
			}
			break;
		}
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
	}
	return FALSE;
}

static void GhCrashDialog_Add(int& used, const char* s)
{
	while (s && *s && used < (int)sizeof(s_szFallback) - 1)
		s_szFallback[used++] = *s++;
	s_szFallback[used] = 0;
}

void GhCrashDialog_Show(const char* headline, const char* txtPath, const char* dmpPath, const char* zipPath)
{
	memset(&s_Dlg, 0, sizeof(s_Dlg));
	GhCrashDialog_Widen(headline, s_Dlg.wszHeadline, (int)ARRAYSIZE(s_Dlg.wszHeadline));
	GhCrashDialog_Widen(txtPath, s_Dlg.wszTxt, (int)ARRAYSIZE(s_Dlg.wszTxt));
	GhCrashDialog_Widen(dmpPath, s_Dlg.wszDmp, (int)ARRAYSIZE(s_Dlg.wszDmp));
	GhCrashDialog_Widen(zipPath, s_Dlg.wszZip, (int)ARRAYSIZE(s_Dlg.wszZip));
	const bool bTxt = s_Dlg.wszTxt[0] != 0;
	const bool bDmp = s_Dlg.wszDmp[0] != 0;
	const bool bZip = s_Dlg.wszZip[0] != 0;
	// Open folder selects the .zip, else the .txt, else the .dmp - only a path explorer can select
	// (GhCrash_CanSelectW, the rule GhCrash_BuildSelectCommand applies): the dump's fallback name is
	// relative when even the working directory was not known (C22 M6). None: the button is off.
	s_Dlg.pwszOpen = GhCrash_CanSelectW(s_Dlg.wszZip) ? s_Dlg.wszZip
		: (GhCrash_CanSelectW(s_Dlg.wszTxt) ? s_Dlg.wszTxt
		: (GhCrash_CanSelectW(s_Dlg.wszDmp) ? s_Dlg.wszDmp : NULL));
	const char* pszMessage = bZip ? GH_CRASHDLG_MSG_ZIP
		: (bTxt ? GH_CRASHDLG_MSG_TXT : (bDmp ? GH_CRASHDLG_MSG_DMP : GH_CRASHDLG_MSG_NONE));
	s_Dlg.pwszMessage = bZip ? GH_CRASHDLG_WIDE(GH_CRASHDLG_MSG_ZIP) : (bTxt ? GH_CRASHDLG_WIDE(GH_CRASHDLG_MSG_TXT)
		: (bDmp ? GH_CRASHDLG_WIDE(GH_CRASHDLG_MSG_DMP) : GH_CRASHDLG_WIDE(GH_CRASHDLG_MSG_NONE)));

	// A WM_QUIT already waiting on this thread (a crash while the game quits) would end the modal
	// loop at once (C12); the process is going away, so it is not posted again.
	MSG quit;
	PeekMessageW(&quit, NULL, WM_QUIT, WM_QUIT, PM_REMOVE);

	if (GhCrashDialog_BuildTemplate())
	{
		__try
		{
			DialogBoxIndirectParamW((HINSTANCE)&__ImageBase, (LPCDLGTEMPLATEW)s_aTemplate, NULL, GhCrashDialog_Proc, 0);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
		}
	}
	if (s_Dlg.bEnded)
		return;

	// No window, or it went away without Close: the same text in a message box.
	int used = 0;
	s_szFallback[0] = 0;
	GhCrashDialog_Add(used, GH_CRASHDLG_HEADING "\n\n");
	GhCrashDialog_Add(used, headline);
	GhCrashDialog_Add(used, "\n\n");
	GhCrashDialog_Add(used, pszMessage);
	GhCrashDialog_Add(used, "\nDiscord: " GH_CRASH_DISCORD_URL);
	GhCrashDialog_Add(used, "\n\nArchive: ");
	GhCrashDialog_Add(used, bZip ? zipPath : GH_CRASHDLG_NOT_WRITTEN);
	GhCrashDialog_Add(used, "\nCrash log: ");
	GhCrashDialog_Add(used, bTxt ? txtPath : GH_CRASHDLG_NOT_WRITTEN);
	GhCrashDialog_Add(used, "\nMinidump: ");
	GhCrashDialog_Add(used, bDmp ? dmpPath : GH_CRASHDLG_NOT_WRITTEN);
	GhCrashDialog_Add(used, "\n");
	MessageBoxA(NULL, s_szFallback, GH_CRASHDLG_TITLE, MB_OK | MB_ICONEXCLAMATION | MB_SETFOREGROUND | MB_TOPMOST);
}
#else // !_WIN32: the crash window on Linux (2026-11-30)
// The same window - the heading, the headline, what was saved, the file, the Discord invite, Open folder
// and Close - from a desktop dialog tool (zenity, kdialog, else xmessage; notify-send as the last resort)
// in a process of its own. The game cannot draw it: its window and its SDL / X11 state belong to the
// process that just crashed. The process is forked with the raw syscall (glibc's fork() runs atfork
// handlers and takes the heap lock, which the faulting thread may hold), leaves the game's session (the
// launcher may kill the game's process group) and the game's 32-bit library paths behind, and is not
// waited for: the game then dies as on Windows after Close, and the window stays until the player
// closes it. Open folder opens the folder with the file selected (org.freedesktop.FileManager1), else
// the folder (xdg-open), and leaves the window open, as the Win32 button does.
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <sys/syscall.h>

#include "gh_crash_posix.h"     // GhCrashPosix_FileUri, GhCrashPosix_KeepEnv, GH_CRASH_DISCORD_URL
#include "gh_crash_dialog.h"

extern char** environ;

#define GH_CRASHDLG_TITLE		"Ghosting Mod Renewed"
#define GH_CRASHDLG_HEADING		"Oops! Ghosting Mod Renewed just crashed!"
#define GH_CRASHDLG_MSG_ZIP		"A crash archive was saved: the crash log in one .zip. Please send the .zip file to us on Discord - drag it from the folder into the chat."
#define GH_CRASHDLG_MSG_TXT		"A crash log was saved. Please send the .txt file to us on Discord - drag it from the folder into the chat."
#define GH_CRASHDLG_MSG_NONE	"No crash files could be written."

// $1 title, $2 heading, $3 headline, $4 message, $5 file, $6 folder, $7 file URI, $8 Discord invite.
static const char s_szCrashDlgScript[] =
	"t=$1; h=$2; c=$3; m=$4; f=$5; d=$6; u=$7; l=$8\n"
	"body=\"$h\n\n$c\n\n$m\"\n"
	"[ -n \"$f\" ] && body=\"$body\n\nFile: $f\"\n"
	"body=\"$body\nDiscord: $l\"\n"
	"open_folder() {\n"
	"  if [ -n \"$u\" ] && command -v gdbus >/dev/null 2>&1 && gdbus call --session --dest org.freedesktop.FileManager1 "
	"--object-path /org/freedesktop/FileManager1 --method org.freedesktop.FileManager1.ShowItems \"['$u']\" \"\" >/dev/null 2>&1; then return 0; fi\n"
	"  [ -n \"$d\" ] && command -v xdg-open >/dev/null 2>&1 && { xdg-open \"$d\" >/dev/null 2>&1 & }\n"
	"  return 0\n"
	"}\n"
	"ask() {\n"
	"  case \"${XDG_CURRENT_DESKTOP:-}\" in *KDE*) order=\"kdialog zenity xmessage\" ;; *) order=\"zenity kdialog xmessage\" ;; esac\n"
	"  for tool in $order; do\n"
	"    command -v \"$tool\" >/dev/null 2>&1 || continue\n"
	"    case $tool in\n"
	"      zenity) zenity --question --title=\"$t\" --text=\"$body\" --ok-label=\"Open folder\" --cancel-label=\"Close\" --no-markup --width=560 2>/dev/null; r=$? ;;\n"
	"      kdialog) kdialog --title \"$t\" --yes-label \"Open folder\" --no-label \"Close\" --warningyesno \"$body\" 2>/dev/null; r=$? ;;\n"
	"      xmessage) xmessage -center -buttons \"Open folder:0,Close:1\" -default Close \"$body\" 2>/dev/null; r=$? ;;\n"
	"    esac\n"
	"    [ \"$r\" -le 1 ] && return \"$r\"\n"   // 0 Open folder, 1 Close; else the tool could not run: the next one
	"  done\n"
	"  command -v notify-send >/dev/null 2>&1 && notify-send -u critical \"$t\" \"$body\"\n"
	"  return 1\n"
	"}\n"
	"while ask; do open_folder; done\n";

static char s_szCrashDlgFolder[1200];
static char s_szCrashDlgUri[4000];
static char* s_apCrashDlgArgv[16];
static char* s_apCrashDlgEnv[1024];

void GhCrashDialog_Show(const char* headline, const char* txtPath, const char* dmpPath, const char* zipPath)
{
	if (getenv("GH_CRASH_NO_DIALOG"))
		return;
	if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY"))
		return;	// no desktop: the report's path is on stderr
	const bool bZip = zipPath && zipPath[0], bTxt = txtPath && txtPath[0], bDmp = dmpPath && dmpPath[0];
	const char* file = bZip ? zipPath : bTxt ? txtPath : bDmp ? dmpPath : "";
	const char* message = bZip ? GH_CRASHDLG_MSG_ZIP : bTxt ? GH_CRASHDLG_MSG_TXT : GH_CRASHDLG_MSG_NONE;

	int n = 0;
	while (file[n] && n < (int)sizeof(s_szCrashDlgFolder) - 1) { s_szCrashDlgFolder[n] = file[n]; ++n; }
	s_szCrashDlgFolder[n] = 0;
	char* slash = strrchr(s_szCrashDlgFolder, '/');
	if (slash && slash != s_szCrashDlgFolder) *slash = 0;
	else s_szCrashDlgFolder[0] = 0;
	GhCrashPosix_FileUri(file, s_szCrashDlgUri, (int)sizeof(s_szCrashDlgUri));

	int a = 0;
	s_apCrashDlgArgv[a++] = (char*)"/bin/sh";
	s_apCrashDlgArgv[a++] = (char*)"-c";
	s_apCrashDlgArgv[a++] = (char*)s_szCrashDlgScript;
	s_apCrashDlgArgv[a++] = (char*)"ghosting-crash-window";
	s_apCrashDlgArgv[a++] = (char*)GH_CRASHDLG_TITLE;
	s_apCrashDlgArgv[a++] = (char*)GH_CRASHDLG_HEADING;
	s_apCrashDlgArgv[a++] = (char*)(headline ? headline : "");
	s_apCrashDlgArgv[a++] = (char*)message;
	s_apCrashDlgArgv[a++] = (char*)file;
	s_apCrashDlgArgv[a++] = s_szCrashDlgFolder;
	s_apCrashDlgArgv[a++] = s_szCrashDlgUri;
	s_apCrashDlgArgv[a++] = (char*)GH_CRASH_DISCORD_URL;
	s_apCrashDlgArgv[a] = NULL;

	int e = 0;
	for (char** p = environ; p && *p && e < (int)(sizeof(s_apCrashDlgEnv) / sizeof(s_apCrashDlgEnv[0])) - 1; ++p)
		if (GhCrashPosix_KeepEnv(*p))
			s_apCrashDlgEnv[e++] = *p;
	s_apCrashDlgEnv[e] = NULL;

	const long pid = syscall(SYS_fork);
	if (pid == 0)
	{
		setsid();
		execve("/bin/sh", s_apCrashDlgArgv, s_apCrashDlgEnv);
		_exit(127);
	}
}
#endif // _WIN32
