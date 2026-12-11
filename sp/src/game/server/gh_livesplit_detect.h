#pragma once
//=============================================================================
// A run starts only while LiveSplit with SourceSplit is attached to the game
// (owner, 2026-11-27). gh_livesplit_detect.cpp keeps the status fresh on a
// background thread (gh_livesplit_probe.h does the looking); the game thread
// only reads it. gh_livesplit_required 0 lifts the rule (the lab, or a runner
// who knowingly plays without LiveSplit); the run log says which it was.
//
// The texts are pure, for tools\livesplit\livesplit_detect_tests.cpp. Their
// Russian halves are octal escapes: VS2013 reads a source without a BOM in the
// machine's code page, so only escapes put the same UTF-8 into every build.
// hud_timer.cpp (client) includes it too, for GhLsd_PipeDeniedText.
//=============================================================================
#include <string.h>

enum GhLsdStatus {
	GH_LSD_UNKNOWN = 0,	// not looked yet
	GH_LSD_NONE,		// no LiveSplit.exe
	GH_LSD_RUNNING,		// LiveSplit.exe, but none of its handles reads this game
	GH_LSD_ATTACHED,	// a LiveSplit.exe holds a PROCESS_VM_READ handle to this process
	GH_LSD_UNCHECKED	// LiveSplit.exe, but whether it reads this game could not be told (an
						// elevated LiveSplit where Windows hides kernel addresses, the table unread)
};

// Game side (gh_livesplit_detect.cpp).
int GhLsd_Status();
bool GhLsd_Attached();
// BeginRun and gh_timer_start: true when a run may start; otherwise says why
// (console, and a rate-limited plate on the screen) and returns false.
bool GhLsd_StartAllowed();
// GhostRecord::record: the run's evidence line, "livesplit: attached" or why not.
void GhLsd_LogRunStart();

// The start hint's memory, zeroed to begin (GH_LSD_UNKNOWN is 0).
struct GhLsdHint {
	int last;	// the latest status from the first hint on; UNKNOWN until it
	int seen;	// the latest look, and how many in a row gave it
	int same;
};

// The start hint in the console: the first status once it holds - ATTACHED at
// once, any other at the third equal look in a row (~6 s), so LiveSplit and the
// game starting together print only where it settles - then LiveSplit attaching
// and letting go, at once. Moves among NONE, RUNNING and UNCHECKED say nothing
// new (a refused start still says which it is, at once). A failed look (UNKNOWN)
// changes nothing.
inline bool GhLsd_ShouldHint(GhLsdHint& h, int status) {
	if (status == GH_LSD_UNKNOWN)
		return false;
	h.same = status == h.seen ? h.same + 1 : 1;
	h.seen = status;
	const bool first = h.last == GH_LSD_UNKNOWN;
	const bool due = first ? status == GH_LSD_ATTACHED || h.same >= 3
		: status != h.last && (status == GH_LSD_ATTACHED || h.last == GH_LSD_ATTACHED);
	if (due || !first)
		h.last = status;
	return due;
}

// "Ран не начат."
inline const char* GhLsd_RefusedText() {
	return "[LiveSplit] The run did not start. / \320\240\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202.\n";
}

// The console text of a status: an English line, then a Russian one. The start
// hint prints it as it is, a refused start after GhLsd_RefusedText.
#ifndef _WIN32
// Linux (2026-11-30): the same statuses, told with the native LiveSplit's names and causes.
// Octal UTF-8 escapes keep the header pure ASCII so VS2013 /W4 /WX never hits C4819 on DBCS locales.
inline const char* GhLsd_ConsoleTextLinux(int status, bool sourceSplitDll) {
	switch (status) {
	case GH_LSD_NONE:
		return "[LiveSplit] LiveSplit is not running. Start LiveSplit for Linux (github.com/kanoyo-git/LiveSplitLinux) with the SourceSplit component - runs will not start without it.\n"
			"[LiveSplit] LiveSplit \320\275\320\265 \320\267\320\260\320\277\321\203\321\211\320\265\320\275. \320\227\320\260\320\277\321\203\321\201\321\202\320\270\321\202\320\265 LiveSplit \320\264\320\273\321\217 Linux (github.com/kanoyo-git/LiveSplitLinux) \321\201 \320\272\320\276\320\274\320\277\320\276\320\275\320\265\320\275\321\202\320\276\320\274 SourceSplit - \320\261\320\265\320\267 \320\275\320\265\320\263\320\276 \321\200\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217.\n";
	case GH_LSD_RUNNING:
		if (!sourceSplitDll)
			return "[LiveSplit] LiveSplit is running, but SourceSplit is not installed (no Components/LiveSplit.SourceSplit.Linux.dll next to LiveSplit). Install LiveSplit for Linux with its SourceSplit and add SourceSplit to the layout - runs will not start without it.\n"
				"[LiveSplit] LiveSplit \320\267\320\260\320\277\321\203\321\211\320\265\320\275, \320\275\320\276 SourceSplit \320\275\320\265 \321\203\321\201\321\202\320\260\320\275\320\276\320\262\320\273\320\265\320\275 (\321\200\321\217\320\264\320\276\320\274 \321\201 LiveSplit \320\275\320\265\321\202 Components/LiveSplit.SourceSplit.Linux.dll). \320\243\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 LiveSplit \320\264\320\273\321\217 Linux \321\201 \320\265\320\263\320\276 SourceSplit \320\270 \320\264\320\276\320\261\320\260\320\262\321\214\321\202\320\265 SourceSplit \320\262 \320\274\320\260\320\272\320\265\321\202 - \320\261\320\265\320\267 \320\275\320\265\320\263\320\276 \321\200\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217.\n";
		return "[LiveSplit] LiveSplit is running, but SourceSplit is not attached to the game. Add SourceSplit to the LiveSplit layout and wait until it hooks the game (LiveSplit needs the right to read the game: right click > Auto-Splitter > Process & Module Inspector) - runs will not start without it.\n"
			"[LiveSplit] LiveSplit \320\267\320\260\320\277\321\203\321\211\320\265\320\275, \320\275\320\276 SourceSplit \320\275\320\265 \320\277\320\276\320\264\320\272\320\273\321\216\321\207\321\221\320\275 \320\272 \320\270\320\263\321\200\320\265. \320\224\320\276\320\261\320\260\320\262\321\214\321\202\320\265 SourceSplit \320\262 \320\274\320\260\320\272\320\265\321\202 LiveSplit \320\270 \320\264\320\276\320\266\320\264\320\270\321\202\320\265\321\201\321\214, \320\277\320\276\320\272\320\260 \320\276\320\275 \320\277\320\276\320\264\320\272\320\273\321\216\321\207\320\270\321\202\321\201\321\217 \320\272 \320\270\320\263\321\200\320\265 (LiveSplit \320\275\321\203\320\266\320\275\320\276 \320\277\321\200\320\260\320\262\320\276 \321\207\320\270\321\202\320\260\321\202\321\214 \320\270\320\263\321\200\321\203: \320\237\320\232\320\234 > Auto-Splitter > Process & Module Inspector) - \320\261\320\265\320\267 \320\275\320\265\320\263\320\276 \321\200\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217.\n";
	case GH_LSD_UNCHECKED:
		return "[LiveSplit] Could not check LiveSplit: /proc does not show its process (mounted with hidepid?). Run LiveSplit and the game as the same user - runs will not start until it can be checked.\n"
			"[LiveSplit] \320\235\320\265 \321\203\320\264\320\260\320\273\320\276\321\201\321\214 \320\277\321\200\320\276\320\262\320\265\321\200\320\270\321\202\321\214 LiveSplit: /proc \320\275\320\265 \320\277\320\276\320\272\320\260\320\267\321\213\320\262\320\260\320\265\321\202 \320\265\320\263\320\276 \320\277\321\200\320\276\321\206\320\265\321\201\321\201 (\321\201\320\274\320\276\320\275\321\202\320\270\321\200\320\276\320\262\320\260\320\275 \321\201 hidepid?). \320\227\320\260\320\277\321\203\321\201\320\272\320\260\320\271\321\202\320\265 LiveSplit \320\270 \320\270\320\263\321\200\321\203 \320\276\321\202 \320\276\320\264\320\275\320\276\320\263\320\276 \320\277\320\276\320\273\321\214\320\267\320\276\320\262\320\260\321\202\320\265\320\273\321\217 - \320\261\320\265\320\267 \320\277\321\200\320\276\320\262\320\265\321\200\320\272\320\270 \321\200\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217.\n";
	default:
		return 0;
	}
}
#endif

inline const char* GhLsd_ConsoleText(int status, bool sourceSplitDll) {
#ifndef _WIN32
	if (const char* linuxText = GhLsd_ConsoleTextLinux(status, sourceSplitDll))
		return linuxText;
#endif
	switch (status) {
	case GH_LSD_ATTACHED:
		// "LiveSplit подключён к игре - раны можно начинать."
		return "[LiveSplit] LiveSplit is attached to the game - runs can start.\n"
			"[LiveSplit] LiveSplit \320\277\320\276\320\264\320\272\320\273\321\216\321\207\321\221\320\275 \320\272 \320\270\320\263\321\200\320\265 - \321\200\320\260\320\275\321\213 \320\274\320\276\320\266\320\275\320\276 \320\275\320\260\321\207\320\270\320\275\320\260\321\202\321\214.\n";
	case GH_LSD_NONE:
		// "LiveSplit не запущен. Запустите LiveSplit с компонентом SourceSplit (...) - без него ран не начнётся."
		return "[LiveSplit] LiveSplit is not running. Start LiveSplit with the SourceSplit component (github.com/thisis2838/SourceSplit) - runs will not start without it.\n"
			"[LiveSplit] LiveSplit \320\275\320\265 \320\267\320\260\320\277\321\203\321\211\320\265\320\275. \320\227\320\260\320\277\321\203\321\201\321\202\320\270\321\202\320\265 LiveSplit \321\201 \320\272\320\276\320\274\320\277\320\276\320\275\320\265\320\275\321\202\320\276\320\274 SourceSplit (github.com/thisis2838/SourceSplit) - \320\261\320\265\320\267 \320\275\320\265\320\263\320\276 \321\200\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217.\n";
	case GH_LSD_RUNNING:
		if (!sourceSplitDll)
			// "LiveSplit запущен, но SourceSplit не установлен (рядом с LiveSplit.exe нет Components\LiveSplit.SourceSplit.dll).
			//  Установите SourceSplit (...) и добавьте его в макет - без него ран не начнётся."
			return "[LiveSplit] LiveSplit is running, but SourceSplit is not installed (no Components\\LiveSplit.SourceSplit.dll next to LiveSplit.exe). Install SourceSplit (github.com/thisis2838/SourceSplit) and add it to the layout - runs will not start without it.\n"
				"[LiveSplit] LiveSplit \320\267\320\260\320\277\321\203\321\211\320\265\320\275, \320\275\320\276 SourceSplit \320\275\320\265 \321\203\321\201\321\202\320\260\320\275\320\276\320\262\320\273\320\265\320\275 (\321\200\321\217\320\264\320\276\320\274 \321\201 LiveSplit.exe \320\275\320\265\321\202 Components\\LiveSplit.SourceSplit.dll). \320\243\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 SourceSplit (github.com/thisis2838/SourceSplit) \320\270 \320\264\320\276\320\261\320\260\320\262\321\214\321\202\320\265 \320\265\320\263\320\276 \320\262 \320\274\320\260\320\272\320\265\321\202 - \320\261\320\265\320\267 \320\275\320\265\320\263\320\276 \321\200\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217.\n";
		// "LiveSplit запущен, но SourceSplit не подключён к игре. Добавьте SourceSplit в макет LiveSplit
		//  и дождитесь, пока он подключится к игре - без него ран не начнётся."
		return "[LiveSplit] LiveSplit is running, but SourceSplit is not attached to the game. Add SourceSplit to the LiveSplit layout and wait until it hooks the game - runs will not start without it.\n"
			"[LiveSplit] LiveSplit \320\267\320\260\320\277\321\203\321\211\320\265\320\275, \320\275\320\276 SourceSplit \320\275\320\265 \320\277\320\276\320\264\320\272\320\273\321\216\321\207\321\221\320\275 \320\272 \320\270\320\263\321\200\320\265. \320\224\320\276\320\261\320\260\320\262\321\214\321\202\320\265 SourceSplit \320\262 \320\274\320\260\320\272\320\265\321\202 LiveSplit \320\270 \320\264\320\276\320\266\320\264\320\270\321\202\320\265\321\201\321\214, \320\277\320\276\320\272\320\260 \320\276\320\275 \320\277\320\276\320\264\320\272\320\273\321\216\321\207\320\270\321\202\321\201\321\217 \320\272 \320\270\320\263\321\200\320\265 - \320\261\320\265\320\267 \320\275\320\265\320\263\320\276 \321\200\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217.\n";
	case GH_LSD_UNCHECKED:
		// "Не удалось проверить LiveSplit: возможно, он запущен от имени администратора. Попробуйте запустить
		//  LiveSplit не от имени администратора (или игру тоже от имени администратора) - без проверки ран не начнётся."
		return "[LiveSplit] Could not check LiveSplit: it may run as administrator. Try starting LiveSplit not as administrator (or start the game as administrator too) - runs will not start until it can be checked.\n"
			"[LiveSplit] \320\235\320\265 \321\203\320\264\320\260\320\273\320\276\321\201\321\214 \320\277\321\200\320\276\320\262\320\265\321\200\320\270\321\202\321\214 LiveSplit: \320\262\320\276\320\267\320\274\320\276\320\266\320\275\320\276, \320\276\320\275 \320\267\320\260\320\277\321\203\321\211\320\265\320\275 \320\276\321\202 \320\270\320\274\320\265\320\275\320\270 \320\260\320\264\320\274\320\270\320\275\320\270\321\201\321\202\321\200\320\260\321\202\320\276\321\200\320\260. \320\237\320\276\320\277\321\200\320\276\320\261\321\203\320\271\321\202\320\265 \320\267\320\260\320\277\321\203\321\201\321\202\320\270\321\202\321\214 LiveSplit \320\275\320\265 \320\276\321\202 \320\270\320\274\320\265\320\275\320\270 \320\260\320\264\320\274\320\270\320\275\320\270\321\201\321\202\321\200\320\260\321\202\320\276\321\200\320\260 (\320\270\320\273\320\270 \320\270\320\263\321\200\321\203 \321\202\320\276\320\266\320\265 \320\276\321\202 \320\270\320\274\320\265\320\275\320\270 \320\260\320\264\320\274\320\270\320\275\320\270\321\201\321\202\321\200\320\260\321\202\320\276\321\200\320\260) - \320\261\320\265\320\267 \320\277\321\200\320\276\320\262\320\265\321\200\320\272\320\270 \321\200\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217.\n";
	default:
		// "Проверка LiveSplit ещё идёт - попробуйте через секунду."
		return "[LiveSplit] Still checking for LiveSplit - try again in a moment.\n"
			"[LiveSplit] \320\237\321\200\320\276\320\262\320\265\321\200\320\272\320\260 LiveSplit \320\265\321\211\321\221 \320\270\320\264\321\221\321\202 - \320\277\320\276\320\277\321\200\320\276\320\261\321\203\320\271\321\202\320\265 \321\207\320\265\321\200\320\265\320\267 \321\201\320\265\320\272\321\203\320\275\320\264\321\203.\n";
	}
}

// A refused start on the screen: the client's text plate (gh_plate.h), a line
// per row. One GhPlate user message carries it, so at most 254 bytes.
// NULL when attached: nothing to refuse.
inline const char* GhLsd_ScreenText(int status, bool sourceSplitDll) {
	switch (status) {
	case GH_LSD_ATTACHED:
		return 0;
	case GH_LSD_NONE:
		// "Ран не начат: LiveSplit не запущен" / "Запустите LiveSplit с SourceSplit"
		return "Run not started: LiveSplit is not running\nStart LiveSplit with SourceSplit\n"
			"\320\240\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202: LiveSplit \320\275\320\265 \320\267\320\260\320\277\321\203\321\211\320\265\320\275\n"
			"\320\227\320\260\320\277\321\203\321\201\321\202\320\270\321\202\320\265 LiveSplit \321\201 SourceSplit";
	case GH_LSD_RUNNING:
		if (!sourceSplitDll)
			// "Ран не начат: SourceSplit не установлен" / "Установите SourceSplit в LiveSplit"
			return "Run not started: SourceSplit is not installed\nInstall SourceSplit into LiveSplit\n"
				"\320\240\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202: SourceSplit \320\275\320\265 \321\203\321\201\321\202\320\260\320\275\320\276\320\262\320\273\320\265\320\275\n"
				"\320\243\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 SourceSplit \320\262 LiveSplit";
		// "Ран не начат: SourceSplit не подключён" / "Добавьте SourceSplit в макет LiveSplit"
		return "Run not started: SourceSplit is not attached\nAdd SourceSplit to the LiveSplit layout\n"
			"\320\240\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202: SourceSplit \320\275\320\265 \320\277\320\276\320\264\320\272\320\273\321\216\321\207\321\221\320\275\n"
			"\320\224\320\276\320\261\320\260\320\262\321\214\321\202\320\265 SourceSplit \320\262 \320\274\320\260\320\272\320\265\321\202 LiveSplit";
	case GH_LSD_UNCHECKED:
#ifndef _WIN32
		// "Ран не начат: не удалось проверить LiveSplit" / "Запустите LiveSplit и игру от одного пользователя"
		return "Run not started: could not check LiveSplit\nRun LiveSplit and the game as the same user\n"
			"\320\240\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202: \320\275\320\265 \321\203\320\264\320\260\320\273\320\276\321\201\321\214 \320\277\321\200\320\276\320\262\320\265\321\200\320\270\321\202\321\214 LiveSplit\n"
			"\320\227\320\260\320\277\321\203\321\201\321\202\320\270\321\202\320\265 LiveSplit \320\270 \320\270\320\263\321\200\321\203 \320\276\321\202 \320\276\320\264\320\275\320\276\320\263\320\276 \320\277\320\276\320\273\321\214\320\267\320\276\320\262\320\260\321\202\320\265\320\273\321\217";
#else
		// The player's words for it (owner 2026-12-07): LiveSplit runs, but the game cannot see into it.
		// "Ран не начат: LiveSplit не найден" / "Попробуйте открыть LiveSplit не от имени администратора"
		return "Run not started: LiveSplit not found\nTry opening LiveSplit not as administrator\n"
			"\320\240\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202: LiveSplit \320\275\320\265 \320\275\320\260\320\271\320\264\320\265\320\275\n"
			"\320\237\320\276\320\277\321\200\320\276\320\261\321\203\320\271\321\202\320\265 \320\276\321\202\320\272\321\200\321\213\321\202\321\214 LiveSplit \320\275\320\265 \320\276\321\202 \320\270\320\274\320\265\320\275\320\270 \320\260\320\264\320\274\320\270\320\275\320\270\321\201\321\202\321\200\320\260\321\202\320\276\321\200\320\260";
#endif
	default:
		// "Ран не начат: проверка LiveSplit ещё идёт" / "Попробуйте через секунду"
		return "Run not started: still checking for LiveSplit\nTry again in a moment\n"
			"\320\240\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202: \320\277\321\200\320\276\320\262\320\265\321\200\320\272\320\260 LiveSplit \320\265\321\211\321\221 \320\270\320\264\321\221\321\202\n"
			"\320\237\320\276\320\277\321\200\320\276\320\261\321\203\320\271\321\202\320\265 \321\207\320\265\321\200\320\265\320\267 \321\201\320\265\320\272\321\203\320\275\320\264\321\203";
	}
}

// The run log's word for a status: "livesplit: <this>".
inline const char* GhLsd_LogName(int status) {
	switch (status) {
	case GH_LSD_ATTACHED: return "attached";
	case GH_LSD_NONE: return "not attached (LiveSplit not running)";
	case GH_LSD_RUNNING: return "not attached (LiveSplit running)";
	case GH_LSD_UNCHECKED: return "not attached (could not check)";
	default: return "not attached (not checked yet)";
	}
}

// The mirror's failed pipe open (every 2 s): true at the third in a row while attached, the one time the
// hint below is due. Not sooner: a closing LiveSplit drops its pipe before the detector (every 2 s) sees
// the process go, and that is no old LiveSplit. Nor is a pipe that refuses the game (denied:
// GhLsPipe_Open's ERROR_ACCESS_DENIED), never counted. misses: the caller's counter, reset on a good open.
inline bool GhLsd_PipeMissed(int& misses, bool attached, bool denied = false) {
	misses = attached && !denied ? misses + 1 : 0;
	return misses == 3;
}

// The mirror's one-time hint and the HUD's warning (timer source 3) when LiveSplit's pipe refuses the game:
// a LiveSplit run as administrator lets everyone else only read it. Never the update hint for that.
// "LiveSplit запущен от имени администратора, а игра нет - запускайте их одинаково, чтобы игровой таймер
// мог показывать время LiveSplit."
inline const char* GhLsd_PipeDeniedText() {
#ifndef _WIN32
	return "[LiveSplit] LiveSplit's pipe refuses the game (LiveSplit runs as another user?) - run both as the same user so the in-game timer can show LiveSplit's time.\n"
		"[LiveSplit] \320\232\320\260\320\275\320\260\320\273 LiveSplit \320\275\320\265 \320\277\321\203\321\201\320\272\320\260\320\265\321\202 \320\270\320\263\321\200\321\203 (LiveSplit \320\267\320\260\320\277\321\203\321\211\320\265\320\275 \320\276\321\202 \320\264\321\200\321\203\320\263\320\276\320\263\320\276 \320\277\320\276\320\273\321\214\320\267\320\276\320\262\320\260\321\202\320\265\320\273\321\217?) - \320\267\320\260\320\277\321\203\321\201\320\272\320\260\320\271\321\202\320\265 \320\270\321\205 \320\276\321\202 \320\276\320\264\320\275\320\276\320\263\320\276 \320\277\320\276\320\273\321\214\320\267\320\276\320\262\320\260\321\202\320\265\320\273\321\217, \321\207\321\202\320\276\320\261\321\213 \320\270\320\263\321\200\320\276\320\262\320\276\320\271 \321\202\320\260\320\271\320\274\320\265\321\200 \320\274\320\276\320\263 \320\277\320\276\320\272\320\260\320\267\321\213\320\262\320\260\321\202\321\214 \320\262\321\200\320\265\320\274\321\217 LiveSplit.\n";
#else
	return "[LiveSplit] LiveSplit runs as administrator and the game does not - run both the same way so the in-game timer can show LiveSplit's time.\n"
		"[LiveSplit] LiveSplit \320\267\320\260\320\277\321\203\321\211\320\265\320\275 \320\276\321\202 \320\270\320\274\320\265\320\275\320\270 \320\260\320\264\320\274\320\270\320\275\320\270\321\201\321\202\321\200\320\260\321\202\320\276\321\200\320\260, \320\260 \320\270\320\263\321\200\320\260 \320\275\320\265\321\202 - \320\267\320\260\320\277\321\203\321\201\320\272\320\260\320\271\321\202\320\265 \320\270\321\205 \320\276\320\264\320\270\320\275\320\260\320\272\320\276\320\262\320\276, \321\207\321\202\320\276\320\261\321\213 \320\270\320\263\321\200\320\276\320\262\320\276\320\271 \321\202\320\260\320\271\320\274\320\265\321\200 \320\274\320\276\320\263 \320\277\320\276\320\272\320\260\320\267\321\213\320\262\320\260\321\202\321\214 \320\262\321\200\320\265\320\274\321\217 LiveSplit.\n";
#endif
}

// gh_timer_mirror's hint, once a run: LiveSplit is attached and answers, our run has run 5 s (its own
// clock), yet LiveSplit's timer stands - SourceSplit's autostart off, or a start it did not see. The
// mirror asks getcurrenttimerphase only while GhLsd_IdleAsk holds. hintedRun: the run last hinted (runs
// count from 1, so 0 is none).
inline bool GhLsd_IdleAsk(unsigned hintedRun, unsigned run, bool running, double seconds) {
	return running && seconds >= 5.0 && run != hintedRun;
}

// LiveSplit's timer stands: a time of 0, or phase NotRunning (lsSeconds < 0: no time read).
inline bool GhLsd_LiveSplitIdle(float lsSeconds, const char* phase) {
	return lsSeconds == 0.0f || !strcmp(phase, "NotRunning");
}

// "LiveSplit подключён, но его таймер не запущен - запустите его (или включите автостарт в SourceSplit),
// а до тех пор игровой таймер показывает часы самой игры."
inline const char* GhLsd_TimerIdleText() {
	return "[LiveSplit] LiveSplit is attached, but its timer is not running - start it (or turn on SourceSplit's autostart); the in-game timer shows the game's own clock meanwhile.\n"
		"[LiveSplit] LiveSplit \320\277\320\276\320\264\320\272\320\273\321\216\321\207\321\221\320\275, \320\275\320\276 \320\265\320\263\320\276 \321\202\320\260\320\271\320\274\320\265\321\200 \320\275\320\265 \320\267\320\260\320\277\321\203\321\211\320\265\320\275 - \320\267\320\260\320\277\321\203\321\201\321\202\320\270\321\202\320\265 \320\265\320\263\320\276 (\320\270\320\273\320\270 \320\262\320\272\320\273\321\216\321\207\320\270\321\202\320\265 \320\260\320\262\321\202\320\276\321\201\321\202\320\260\321\200\321\202 \320\262 SourceSplit), \320\260 \320\264\320\276 \321\202\320\265\321\205 \320\277\320\276\321\200 \320\270\320\263\321\200\320\276\320\262\320\276\320\271 \321\202\320\260\320\271\320\274\320\265\321\200 \320\277\320\276\320\272\320\260\320\267\321\213\320\262\320\260\320\265\321\202 \321\207\320\260\321\201\321\213 \321\201\320\260\320\274\320\276\320\271 \320\270\320\263\321\200\321\213.\n";
}

// gh_timer_mirror's one-time hint: attached, but LiveSplit's pipe cannot be opened (a LiveSplit from
// before it opened one by itself). "LiveSplit подключён, но его канал \\.\pipe\LiveSplit не отвечает -
// обновите LiveSplit до текущей версии, чтобы игровой таймер показывал время LiveSplit."
inline const char* GhLsd_PipeHintText() {
#ifndef _WIN32
	return "[LiveSplit] LiveSplit is attached, but neither its pipe (CoreFxPipe_LiveSplit) nor its TCP server answers - update LiveSplit for Linux so the in-game timer shows LiveSplit's time.\n"
		"[LiveSplit] LiveSplit \320\277\320\276\320\264\320\272\320\273\321\216\321\207\321\221\320\275, \320\275\320\276 \320\275\320\270 \320\265\320\263\320\276 \320\272\320\260\320\275\320\260\320\273 (CoreFxPipe_LiveSplit), \320\275\320\270 TCP-\321\201\320\265\321\200\320\262\320\265\321\200 \320\275\320\265 \320\276\321\202\320\262\320\265\321\207\320\260\321\216\321\202 - \320\276\320\261\320\275\320\276\320\262\320\270\321\202\320\265 LiveSplit \320\264\320\273\321\217 Linux, \321\207\321\202\320\276\320\261\321\213 \320\270\320\263\321\200\320\276\320\262\320\276\320\271 \321\202\320\260\320\271\320\274\320\265\321\200 \320\277\320\276\320\272\320\260\320\267\321\213\320\262\320\260\320\273 \320\262\321\200\320\265\320\274\321\217 LiveSplit.\n";
#else
	return "[LiveSplit] LiveSplit is attached, but its pipe \\\\.\\pipe\\LiveSplit does not answer - update LiveSplit to the current version so the in-game timer shows LiveSplit's time.\n"
		"[LiveSplit] LiveSplit \320\277\320\276\320\264\320\272\320\273\321\216\321\207\321\221\320\275, \320\275\320\276 \320\265\320\263\320\276 \320\272\320\260\320\275\320\260\320\273 \\\\.\\pipe\\LiveSplit \320\275\320\265 \320\276\321\202\320\262\320\265\321\207\320\260\320\265\321\202 - \320\276\320\261\320\275\320\276\320\262\320\270\321\202\320\265 LiveSplit \320\264\320\276 \321\202\320\265\320\272\321\203\321\211\320\265\320\271 \320\262\320\265\321\200\321\201\320\270\320\270, \321\207\321\202\320\276\320\261\321\213 \320\270\320\263\321\200\320\276\320\262\320\276\320\271 \321\202\320\260\320\271\320\274\320\265\321\200 \320\277\320\276\320\272\320\260\320\267\321\213\320\262\320\260\320\273 \320\262\321\200\320\265\320\274\321\217 LiveSplit.\n";
#endif
}

//=============================================================================
// The SourceSplit build gate (2026-11-29): written and tested, switched OFF.
// GH_LSD_SS_HASH_GATE 1: while LiveSplit is attached, a run (full run, chapter
// run, gh_timer_start - all through GhLsd_StartAllowed) starts only when the
// SHA-256 of that LiveSplit's Components\LiveSplit.SourceSplit.dll is in the
// table below. The game hashes the file itself, on the detector's thread
// (gh_livesplit_probe.h), never on the game thread. gh_livesplit_required 0
// lifts it with the LiveSplit rule, and a platform without a detector
// (GH_LSD_ENFORCED 0) never has it.
// 0 (now): nothing is hashed, refused or printed; only the pure code below is
// compiled, and nothing calls it.
//=============================================================================
#ifndef GH_LSD_SS_HASH_GATE
#define GH_LSD_SS_HASH_GATE 0
#endif

struct GhLsdSourceSplitBuild {
	const char* sha256;	// of LiveSplit.SourceSplit.dll: 64 hex digits, either case
	const char* label;	// what build it is
};

// The allowed builds, one row each above the end mark. Empty: with the gate on, no build would pass.
static const GhLsdSourceSplitBuild kGhLsdSourceSplitBuilds[] = {
	// { "<the file's SHA-256>", "SourceSplit 3.3.4.6 (HLSR 1.0.15)" },
	{ 0, 0 }
};

// The label of the allowed build with this SHA-256; NULL when the table has none or the text is not a hash
// ("": the file was not read).
inline const char* GhLsd_SourceSplitBuild(const char* sha256, const GhLsdSourceSplitBuild* table = kGhLsdSourceSplitBuilds) {
	if (!sha256 || strlen(sha256) != 64)
		return 0;
	for (; table->sha256; ++table) {
		int i = 0;
		for (; i < 64; ++i) {
			const char a = table->sha256[i], b = sha256[i];
			if ((a >= 'A' && a <= 'F' ? a + 32 : a) != (b >= 'A' && b <= 'F' ? b + 32 : b))
				break;	// a short row ends here too: its 0 is no digit of a 64-digit text
		}
		if (i == 64 && !table->sha256[64])
			return table->label;
	}
	return 0;
}

// GhLsd_StartAllowed with the gate on: an attached LiveSplit whose SourceSplit is not an allowed build.
// Any other status is the LiveSplit rule's own to refuse.
inline bool GhLsd_SourceSplitRefused(int status, bool required, bool allowedBuild) {
	return status == GH_LSD_ATTACHED && required && !allowedBuild;
}

// The console text of that refusal (after GhLsd_RefusedText), and the detector's hint when such a LiveSplit attaches.
// "Этот SourceSplit не входит в список разрешённых сборок (файл Components\LiveSplit.SourceSplit.dll подключённого
//  LiveSplit изменён, устарел или не прочитан). Установите SourceSplit из комплекта HLSR и перезапустите LiveSplit -
//  с другой сборкой ран не начнётся."
inline const char* GhLsd_SourceSplitConsoleText() {
	return "[LiveSplit] This SourceSplit is not one of the allowed builds (Components\\LiveSplit.SourceSplit.dll of the attached LiveSplit is modified, outdated or could not be read). Install the SourceSplit that comes with HLSR and restart LiveSplit - runs will not start with another build.\n"
		"[LiveSplit] \320\255\321\202\320\276\321\202 SourceSplit \320\275\320\265 \320\262\321\205\320\276\320\264\320\270\321\202 \320\262 \321\201\320\277\320\270\321\201\320\276\320\272 \321\200\320\260\320\267\321\200\320\265\321\210\321\221\320\275\320\275\321\213\321\205 \321\201\320\261\320\276\321\200\320\276\320\272 (\321\204\320\260\320\271\320\273 Components\\LiveSplit.SourceSplit.dll \320\277\320\276\320\264\320\272\320\273\321\216\321\207\321\221\320\275\320\275\320\276\320\263\320\276 LiveSplit \320\270\320\267\320\274\320\265\320\275\321\221\320\275, \321\203\321\201\321\202\320\260\321\200\320\265\320\273 \320\270\320\273\320\270 \320\275\320\265 \320\277\321\200\320\276\321\207\320\270\321\202\320\260\320\275). \320\243\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 SourceSplit \320\270\320\267 \320\272\320\276\320\274\320\277\320\273\320\265\320\272\321\202\320\260 HLSR \320\270 \320\277\320\265\321\200\320\265\320\267\320\260\320\277\321\203\321\201\321\202\320\270\321\202\320\265 LiveSplit - \321\201 \320\264\321\200\321\203\320\263\320\276\320\271 \321\201\320\261\320\276\321\200\320\272\320\276\320\271 \321\200\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217.\n";
}

// The plate of that refusal: one GhPlate user message (at most 254 bytes).
// "Ран не начат: эта сборка SourceSplit не разрешена" / "Установите SourceSplit из комплекта HLSR"
inline const char* GhLsd_SourceSplitScreenText() {
	return "Run not started: this SourceSplit build is not allowed\nInstall the SourceSplit that comes with HLSR\n"
		"\320\240\320\260\320\275 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202: \321\215\321\202\320\260 \321\201\320\261\320\276\321\200\320\272\320\260 SourceSplit \320\275\320\265 \321\200\320\260\320\267\321\200\320\265\321\210\320\265\320\275\320\260\n"
		"\320\243\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 SourceSplit \320\270\320\267 \320\272\320\276\320\274\320\277\320\273\320\265\320\272\321\202\320\260 HLSR";
}
