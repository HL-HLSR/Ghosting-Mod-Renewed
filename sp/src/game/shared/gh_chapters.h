#ifndef GH_CHAPTERS_H
#define GH_CHAPTERS_H
// Chapter runs (individual levels; owner 2026-11-28): the 14 levels of speedrun.com/hl2hl1 ("Cutsceneless") with
// their maps (wiki.sourceruns.org Half-Life-2-Maps), the commands that start them and what the game says.
// The run itself is server\gh_chapter_run.h. Pure (no engine): tools\chapter_run\chapter_run_tests.cpp.
//
// A level starts on its first map, loaded the way the New Game chapter select loads it (cfg\chapterN.cfg holds
// "map <first map>" and nothing else), and ends at the level change from its last map to the next level's first
// map; level 14 ends at the game's own finish. d1_town_03 and d2_coast_08 are optional: speedruns skip them.
// The Russian halves of the texts are octal escapes: VS2013 reads a source without a BOM in the machine's code
// page, so only escapes put the same UTF-8 into every build (as gh_livesplit_detect.h).
#include <string.h>

// The commands are client.dll's (GhostClient.cpp): a server.dll command does not run without a server, and the
// key must work from the main menu too. They hand the command to server.dll, which holds the run, through this
// (server.dll's CreateInterface; both DLLs are in the one process).
#define GH_CHAPTER_RUN_INTERFACE "GhChapterRun001"
class IGhChapterRun {
public:
	// The console command as typed: its name ("gh_chapter" or a level's own) and its first argument or NULL.
	virtual void Command(const char* name, const char* number) = 0;
};

namespace GhChapters {

enum { LEVELS = 14, MAX_MAPS = 8 };

struct Level {
	const char* name;				// speedrun.com's level name
	const char* command;			// its own command; "gh_chapter <number>" is the other way
	const char* maps[MAX_MAPS + 1];	// in story order, NULL after the last; maps[0] is where the level starts
	const char* optional;			// the map of maps[] a run may skip, or NULL
	const char* exit;				// the next level's first map; NULL = the level ends at the game's finish
};

// Level 1-14, NULL for anything else.
inline const Level* Get(int level) {
	static const Level kTable[LEVELS] = {
		{ "Point Insertion", "gh_chapter_point_insertion",
			{ "d1_trainstation_01", "d1_trainstation_02", "d1_trainstation_03", "d1_trainstation_04" }, NULL, "d1_trainstation_05" },
		{ "A Red Letter Day", "gh_chapter_red_letter_day",
			{ "d1_trainstation_05", "d1_trainstation_06" }, NULL, "d1_canals_01" },
		{ "Route Kanal", "gh_chapter_route_kanal",
			{ "d1_canals_01", "d1_canals_01a", "d1_canals_02", "d1_canals_03", "d1_canals_05" }, NULL, "d1_canals_06" },
		{ "Water Hazard", "gh_chapter_water_hazard",
			{ "d1_canals_06", "d1_canals_07", "d1_canals_08", "d1_canals_09", "d1_canals_10", "d1_canals_11", "d1_canals_12",
			"d1_canals_13" }, NULL, "d1_eli_01" },
		{ "Black Mesa East", "gh_chapter_black_mesa_east",
			{ "d1_eli_01", "d1_eli_02" }, NULL, "d1_town_01" },
		{ "We Don't Go To Ravenholm...", "gh_chapter_ravenholm",
			{ "d1_town_01", "d1_town_01a", "d1_town_02", "d1_town_03", "d1_town_02a", "d1_town_04", "d1_town_05" },
			"d1_town_03", "d2_coast_01" },
		{ "Highway 17", "gh_chapter_highway_17",
			{ "d2_coast_01", "d2_coast_03", "d2_coast_04", "d2_coast_05", "d2_coast_07", "d2_coast_08" }, "d2_coast_08", "d2_coast_09" },
		{ "Sandtraps", "gh_chapter_sandtraps",
			{ "d2_coast_09", "d2_coast_10", "d2_coast_11", "d2_coast_12", "d2_prison_01" }, NULL, "d2_prison_02" },
		{ "Nova Prospekt", "gh_chapter_nova_prospekt",
			{ "d2_prison_02", "d2_prison_03", "d2_prison_04", "d2_prison_05" }, NULL, "d2_prison_06" },
		{ "Entanglement", "gh_chapter_entanglement",
			{ "d2_prison_06", "d2_prison_07", "d2_prison_08", "d3_c17_01" }, NULL, "d3_c17_02" },
		{ "Anticitizen One", "gh_chapter_anticitizen_one",
			{ "d3_c17_02", "d3_c17_03", "d3_c17_04", "d3_c17_05", "d3_c17_06a", "d3_c17_06b", "d3_c17_07", "d3_c17_08" },
			NULL, "d3_c17_09" },
		{ "Follow Freeman!", "gh_chapter_follow_freeman",
			{ "d3_c17_09", "d3_c17_10a", "d3_c17_10b", "d3_c17_11", "d3_c17_12", "d3_c17_12b", "d3_c17_13" }, NULL, "d3_citadel_01" },
		{ "Our Benefactors", "gh_chapter_our_benefactors",
			{ "d3_citadel_01", "d3_citadel_02", "d3_citadel_03", "d3_citadel_04", "d3_citadel_05" }, NULL, "d3_breen_01" },
		{ "Dark Energy", "gh_chapter_dark_energy",
			{ "d3_breen_01" }, NULL, NULL },
	};
	return level >= 1 && level <= LEVELS ? &kTable[level - 1] : NULL;
}

inline bool Same(const char* a, const char* b) {
	if (!a || !b) return false;
	for (; *a && *b; ++a, ++b) {
		const char x = *a >= 'A' && *a <= 'Z' ? char(*a - 'A' + 'a') : *a;
		const char y = *b >= 'A' && *b <= 'Z' ? char(*b - 'A' + 'a') : *b;
		if (x != y) return false;
	}
	return *a == *b;
}

// The map's place in the level's list, -1 when it is not one of the level's maps.
inline int MapIndex(int level, const char* map) {
	const Level* l = Get(level);
	for (int i = 0; l && l->maps[i]; ++i)
		if (Same(l->maps[i], map)) return i;
	return -1;
}

inline bool InLevel(int level, const char* map) { return MapIndex(level, map) >= 0; }

// A level change from `from` to `to` is the level's end: to its exit map, from its last required map or from an
// optional map listed after it (level 7: d2_coast_07 or d2_coast_08 -> d2_coast_09).
inline bool Finishes(int level, const char* from, const char* to) {
	const Level* l = Get(level);
	if (!l || !l->exit || !Same(to, l->exit)) return false;
	int lastRequired = 0;
	for (int i = 0; l->maps[i]; ++i)
		if (!Same(l->maps[i], l->optional)) lastRequired = i;
	return MapIndex(level, from) >= lastRequired;
}

// Owner 2026-11-29: the level's clock stops at that level change, but the run closes on the map the player arrives
// on - its last demo segment is the short arrival there, then RUN_END, and the completion box appears there.
// The close, asked every server frame the player is in the game after the stop (frames: since this level came up):
// once the recorder has begun the arrival's demo segment and ARRIVE_TICKS frames of it have passed; without a new
// segment (the level change did not happen, the run records no native demo) after ARRIVE_GIVE_UP frames.
enum { ARRIVE_TICKS = 10, ARRIVE_GIVE_UP = 300 };
inline bool ArrivalCloses(int frames, bool newSegment, int framesOfSegment) {
	return newSegment ? framesOfSegment >= ARRIVE_TICKS : frames >= ARRIVE_GIVE_UP;
}

// "gh_chapter 7" / "gh_chapter_highway_17": the level, 0 for anything else. number: the argument of gh_chapter.
inline int LevelOfCommand(const char* command, const char* number) {
	if (Same(command, "gh_chapter")) {
		int n = 0;
		if (!number || !number[0] || strlen(number) > 2) return 0;
		for (const char* p = number; *p; ++p) {
			if (*p < '0' || *p > '9') return 0;
			n = n * 10 + (*p - '0');
		}
		return Get(n) ? n : 0;
	}
	for (int level = 1; level <= LEVELS; ++level)
		if (Same(command, Get(level)->command)) return level;
	return 0;
}

// Why the command did nothing.
enum Refusal {
	REFUSED_RECORDING,	// a run is being recorded
	REFUSED_TIMER,		// the run timer is running or armed
	REFUSED_DEMO,		// a demo is playing
	REFUSED_LOADING,	// a level is loading
	REFUSED_SPECTATING,	// gh_spectate
	REFUSED_GAME,		// Episode One / Two
	REFUSED_NO_MAP,		// the level's first map is not in this game
	REFUSED_FINISHING,	// a finished run's file is still being closed (its zip is not packed yet)
	REFUSED_LEFTOVER,	// the main menu, and a run (not a chapter run) of the game the player left is still going
	REFUSALS
};

// The console text of a refusal: an English line, then a Russian one.
inline const char* RefusedConsoleText(int why) {
	switch (why) {
	case REFUSED_RECORDING:
		// "Ран уже идёт - команда ничего не сделала. Сначала остановите его (gh_stop), потом нажмите ещё раз."
		return "[Chapter run] A run is already going - the command did nothing. Stop it first (gh_stop), then press again.\n"
			"[Chapter run] \320\240\320\260\320\275 \321\203\320\266\320\265 \320\270\320\264\321\221\321\202 - \320\272\320\276\320\274\320\260\320\275\320\264\320\260 \320\275\320\270\321\207\320\265\320\263\320\276 \320\275\320\265 \321\201\320\264\320\265\320\273\320\260\320\273\320\260. \320\241\320\275\320\260\321\207\320\260\320\273\320\260 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 \320\265\320\263\320\276 (gh_stop), \320\277\320\276\321\202\320\276\320\274 \320\275\320\260\320\266\320\274\320\270\321\202\320\265 \320\265\321\211\321\221 \321\200\320\260\320\267.\n";
	case REFUSED_TIMER:
		// "Таймер рана идёт или взведён - команда ничего не сделала. Сначала остановите его (gh_timer_stop), потом нажмите ещё раз."
		return "[Chapter run] The run timer is running or armed - the command did nothing. Stop it first (gh_timer_stop), then press again.\n"
			"[Chapter run] \320\242\320\260\320\271\320\274\320\265\321\200 \321\200\320\260\320\275\320\260 \320\270\320\264\321\221\321\202 \320\270\320\273\320\270 \320\262\320\267\320\262\320\265\320\264\321\221\320\275 - \320\272\320\276\320\274\320\260\320\275\320\264\320\260 \320\275\320\270\321\207\320\265\320\263\320\276 \320\275\320\265 \321\201\320\264\320\265\320\273\320\260\320\273\320\260. \320\241\320\275\320\260\321\207\320\260\320\273\320\260 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 \320\265\320\263\320\276 (gh_timer_stop), \320\277\320\276\321\202\320\276\320\274 \320\275\320\260\320\266\320\274\320\270\321\202\320\265 \320\265\321\211\321\221 \321\200\320\260\320\267.\n";
	case REFUSED_DEMO:
		// "Нельзя, пока проигрывается демка - сначала остановите её."
		return "[Chapter run] Not while a demo is playing - stop the demo first.\n"
			"[Chapter run] \320\235\320\265\320\273\321\214\320\267\321\217, \320\277\320\276\320\272\320\260 \320\277\321\200\320\276\320\270\320\263\321\200\321\213\320\262\320\260\320\265\321\202\321\201\321\217 \320\264\320\265\320\274\320\272\320\260 - \321\201\320\275\320\260\321\207\320\260\320\273\320\260 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 \320\265\321\221.\n";
	case REFUSED_LOADING:
		// "Нельзя во время загрузки уровня - дождитесь загрузки карты."
		return "[Chapter run] Not during a level load - wait until the map has loaded.\n"
			"[Chapter run] \320\235\320\265\320\273\321\214\320\267\321\217 \320\262\320\276 \320\262\321\200\320\265\320\274\321\217 \320\267\320\260\320\263\321\200\321\203\320\267\320\272\320\270 \321\203\321\200\320\276\320\262\320\275\321\217 - \320\264\320\276\320\266\320\264\320\270\321\202\320\265\321\201\321\214 \320\267\320\260\320\263\321\200\321\203\320\267\320\272\320\270 \320\272\320\260\321\200\321\202\321\213.\n";
	case REFUSED_SPECTATING:
		// "Нельзя во время наблюдения за призраком - сначала gh_spectate_stop."
		return "[Chapter run] Not while spectating a ghost - gh_spectate_stop first.\n"
			"[Chapter run] \320\235\320\265\320\273\321\214\320\267\321\217 \320\262\320\276 \320\262\321\200\320\265\320\274\321\217 \320\275\320\260\320\261\320\273\321\216\320\264\320\265\320\275\320\270\321\217 \320\267\320\260 \320\277\321\200\320\270\320\267\321\200\320\260\320\272\320\276\320\274 - \321\201\320\275\320\260\321\207\320\260\320\273\320\260 gh_spectate_stop.\n";
	case REFUSED_GAME:
		// "Раны по главам есть только в Half-Life 2."
		return "[Chapter run] Chapter runs are for Half-Life 2 only.\n"
			"[Chapter run] \320\240\320\260\320\275\321\213 \320\277\320\276 \320\263\320\273\320\260\320\262\320\260\320\274 \320\265\321\201\321\202\321\214 \321\202\320\276\320\273\321\214\320\272\320\276 \320\262 Half-Life 2.\n";
	case REFUSED_LEFTOVER:
		// "Ран из игры, из которой вы вышли, ещё идёт - команда ничего не сделала. Загрузите его сейв, чтобы продолжить,
		//  или остановите его на любой карте (gh_stop, gh_timer_stop), потом нажмите ещё раз."
		// (gh_stop and gh_timer_stop are server.dll's: they do not run in the main menu.)
		return "[Chapter run] A run from the game you left is still going - the command did nothing. Load its save to go on with it, "
			"or stop it on any map (gh_stop, gh_timer_stop), then press again.\n"
			"[Chapter run] \320\240\320\260\320\275 \320\270\320\267 \320\270\320\263\321\200\321\213, \320\270\320\267 \320\272\320\276\321\202\320\276\321\200\320\276\320\271 \320\262\321\213 \320\262\321\213\321\210\320\273\320\270, \320\265\321\211\321\221 \320\270\320\264\321\221\321\202 - \320\272\320\276\320\274\320\260\320\275\320\264\320\260 \320\275\320\270\321\207\320\265\320\263\320\276 \320\275\320\265 \321\201\320\264\320\265\320\273\320\260\320\273\320\260. \320\227\320\260\320\263\321\200\321\203\320\267\320\270\321\202\320\265 \320\265\320\263\320\276 \321\201\320\265\320\271\320\262, \321\207\321\202\320\276\320\261\321\213 \320\277\321\200\320\276\320\264\320\276\320\273\320\266\320\270\321\202\321\214, \320\270\320\273\320\270 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 \320\265\320\263\320\276 \320\275\320\260 \320\273\321\216\320\261\320\276\320\271 \320\272\320\260\321\200\321\202\320\265 (gh_stop, gh_timer_stop), \320\277\320\276\321\202\320\276\320\274 \320\275\320\260\320\266\320\274\320\270\321\202\320\265 \320\265\321\211\321\221 \321\200\320\260\320\267.\n";
	case REFUSED_FINISHING:
		// "Пройденный ран ещё сохраняется - команда ничего не сделала. Подождите секунду и нажмите ещё раз."
		return "[Chapter run] The finished run is still being saved - the command did nothing. Wait a second, then press again.\n"
			"[Chapter run] \320\237\321\200\320\276\320\271\320\264\320\265\320\275\320\275\321\213\320\271 \321\200\320\260\320\275 \320\265\321\211\321\221 \321\201\320\276\321\205\321\200\320\260\320\275\321\217\320\265\321\202\321\201\321\217 - \320\272\320\276\320\274\320\260\320\275\320\264\320\260 \320\275\320\270\321\207\320\265\320\263\320\276 \320\275\320\265 \321\201\320\264\320\265\320\273\320\260\320\273\320\260. \320\237\320\276\320\264\320\276\320\266\320\264\320\270\321\202\320\265 \321\201\320\265\320\272\321\203\320\275\320\264\321\203 \320\270 \320\275\320\260\320\266\320\274\320\270\321\202\320\265 \320\265\321\211\321\221 \321\200\320\260\320\267.\n";
	default:
		// "Первой карты этой главы нет в игре."
		return "[Chapter run] The first map of this chapter is not in the game.\n"
			"[Chapter run] \320\237\320\265\321\200\320\262\320\276\320\271 \320\272\320\260\321\200\321\202\321\213 \321\215\321\202\320\276\320\271 \320\263\320\273\320\260\320\262\321\213 \320\275\320\265\321\202 \320\262 \320\270\320\263\321\200\320\265.\n";
	}
}

// The center print of a refusal. One TextMsg carries it (at most 249 bytes) and the client uses it as a format
// string, so it holds no '%'.
inline const char* RefusedScreenText(int why) {
	switch (why) {
	case REFUSED_RECORDING:
		// "Глава не начата: ран уже идёт" / "Сначала остановите его: gh_stop"
		return "Chapter run not started: a run is already going\nStop it first: gh_stop\n"
			"\320\223\320\273\320\260\320\262\320\260 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202\320\260: \321\200\320\260\320\275 \321\203\320\266\320\265 \320\270\320\264\321\221\321\202\n\320\241\320\275\320\260\321\207\320\260\320\273\320\260 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 \320\265\320\263\320\276: gh_stop";
	case REFUSED_TIMER:
		// "Глава не начата: таймер идёт или взведён" / "Сначала остановите его: gh_timer_stop"
		return "Chapter run not started: the timer is running or armed\nStop it first: gh_timer_stop\n"
			"\320\223\320\273\320\260\320\262\320\260 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202\320\260: \321\202\320\260\320\271\320\274\320\265\321\200 \320\270\320\264\321\221\321\202 \320\270\320\273\320\270 \320\262\320\267\320\262\320\265\320\264\321\221\320\275\n\320\241\320\275\320\260\321\207\320\260\320\273\320\260 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\270\321\202\320\265 \320\265\320\263\320\276: gh_timer_stop";
	case REFUSED_DEMO:
		// "Глава не начата: проигрывается демка"
		return "Chapter run not started: a demo is playing\n\320\223\320\273\320\260\320\262\320\260 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202\320\260: \320\277\321\200\320\276\320\270\320\263\321\200\321\213\320\262\320\260\320\265\321\202\321\201\321\217 \320\264\320\265\320\274\320\272\320\260";
	case REFUSED_LOADING:
		// "Глава не начата: идёт загрузка уровня"
		return "Chapter run not started: a level is loading\n\320\223\320\273\320\260\320\262\320\260 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202\320\260: \320\270\320\264\321\221\321\202 \320\267\320\260\320\263\321\200\321\203\320\267\320\272\320\260 \321\203\321\200\320\276\320\262\320\275\321\217";
	case REFUSED_SPECTATING:
		// "Глава не начата: идёт наблюдение за призраком"
		return "Chapter run not started: spectating a ghost\n\320\223\320\273\320\260\320\262\320\260 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202\320\260: \320\270\320\264\321\221\321\202 \320\275\320\260\320\261\320\273\321\216\320\264\320\265\320\275\320\270\320\265 \320\267\320\260 \320\277\321\200\320\270\320\267\321\200\320\260\320\272\320\276\320\274";
	case REFUSED_GAME:
		// "Раны по главам есть только в Half-Life 2"
		return "Chapter runs are for Half-Life 2 only\n\320\240\320\260\320\275\321\213 \320\277\320\276 \320\263\320\273\320\260\320\262\320\260\320\274 \320\265\321\201\321\202\321\214 \321\202\320\276\320\273\321\214\320\272\320\276 \320\262 Half-Life 2";
	case REFUSED_LEFTOVER:
		// "Глава не начата: прежний ран ещё идёт" / "Загрузите его сейв или gh_stop на карте"
		return "Chapter run not started: a run you left is still going\nLoad its save, or gh_stop on a map\n"
			"\320\223\320\273\320\260\320\262\320\260 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202\320\260: \320\277\321\200\320\265\320\266\320\275\320\270\320\271 \321\200\320\260\320\275 \320\265\321\211\321\221 \320\270\320\264\321\221\321\202\n\320\227\320\260\320\263\321\200\321\203\320\267\320\270\321\202\320\265 \320\265\320\263\320\276 \321\201\320\265\320\271\320\262 \320\270\320\273\320\270 gh_stop \320\275\320\260 \320\272\320\260\321\200\321\202\320\265";
	case REFUSED_FINISHING:
		// "Глава не начата: пройденный ран ещё сохраняется"
		return "Chapter run not started: the finished run is still being saved\n\320\223\320\273\320\260\320\262\320\260 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202\320\260: \320\277\321\200\320\276\320\271\320\264\320\265\320\275\320\275\321\213\320\271 \321\200\320\260\320\275 \320\265\321\211\321\221 \321\201\320\276\321\205\321\200\320\260\320\275\321\217\320\265\321\202\321\201\321\217";
	default:
		// "Глава не начата: её первой карты нет в игре"
		return "Chapter run not started: its first map is not in the game\n\320\223\320\273\320\260\320\262\320\260 \320\275\320\265 \320\275\320\260\321\207\320\260\321\202\320\260: \320\265\321\221 \320\277\320\265\321\200\320\262\320\276\320\271 \320\272\320\260\321\200\321\202\321\213 \320\275\320\265\321\202 \320\262 \320\270\320\263\321\200\320\265";
	}
}

// The command's request, from the command to the run's start (server\gh_chapter_run.h holds it).
// A level coming up is a new game the command did not load (New Game, `map`) when a game began for it (GameInit:
// `map` and `load` run it, a level change does not), it is no save, and the command's own `map` is not the one on
// its way. Such a game is never a chapter run: a request left waiting dies there and a chapter run still on ends.
inline bool ForeignNewGame(bool gameInit, bool loadGame, bool issued) { return gameInit && !loadGame && !issued; }

// The request after a level came up (CServerGameDLL::LevelInit): it lives on (the level, else 0) only on its
// level's first map, loaded by the command - level 1 from a save of that map too (its run begins at the map's
// start point either way).
inline int RequestAtLevelInit(int pending, const char* map, bool loadGame, bool background, bool foreign) {
	const Level* l = Get(pending);
	return l && !foreign && !background && Same(map, l->maps[0]) && (!loadGame || pending == 1) ? pending : 0;
}

// The command's `map` that has met no level after this long never will (the load failed): the request is dropped,
// and the command works again.
enum { REQUEST_SECONDS = 60 };
inline bool RequestExpired(double now, double issuedAt) { return now - issuedAt > REQUEST_SECONDS; }

// How a chapter run ended without its finish.
enum NotFinished {
	LEFT_CHAPTER,	// a map that is not the level's (map, changelevel, a save of another map)
	RUN_STOPPED,	// gh_stop
	TIMER_STOPPED,	// gh_timer_stop, or another run took the timer
	NOT_FINISHED_REASONS
};

// Console, after "[Chapter run] Level N "name" NOT finished: " (English) and its Russian line.
inline const char* NotFinishedText(int why, bool russian) {
	switch (why) {
	case LEFT_CHAPTER:
		// "вы вышли за карты главы"
		return russian ? "\320\262\321\213 \320\262\321\213\321\210\320\273\320\270 \320\267\320\260 \320\272\320\260\321\200\321\202\321\213 \320\263\320\273\320\260\320\262\321\213" : "the chapter's maps were left";
	case RUN_STOPPED:
		// "ран остановлен (gh_stop)"
		return russian ? "\321\200\320\260\320\275 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\273\320\265\320\275 (gh_stop)" : "the run was stopped (gh_stop)";
	default:
		// "таймер рана остановлен"
		return russian ? "\321\202\320\260\320\271\320\274\320\265\321\200 \321\200\320\260\320\275\320\260 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\273\320\265\320\275" : "the run timer was stopped";
	}
}

// The center print of a chapter run that ended without its finish (no '%', at most 249 bytes).
inline const char* NotFinishedScreenText(int why) {
	switch (why) {
	case LEFT_CHAPTER:
		// "Ран по главе НЕ пройден: вы вышли за карты главы"
		return "Chapter run NOT finished: the chapter's maps were left\n\320\240\320\260\320\275 \320\277\320\276 \320\263\320\273\320\260\320\262\320\265 \320\235\320\225 \320\277\321\200\320\276\320\271\320\264\320\265\320\275: \320\262\321\213 \320\262\321\213\321\210\320\273\320\270 \320\267\320\260 \320\272\320\260\321\200\321\202\321\213 \320\263\320\273\320\260\320\262\321\213";
	case RUN_STOPPED:
		// "Ран по главе НЕ пройден: ран остановлен"
		return "Chapter run NOT finished: the run was stopped\n\320\240\320\260\320\275 \320\277\320\276 \320\263\320\273\320\260\320\262\320\265 \320\235\320\225 \320\277\321\200\320\276\320\271\320\264\320\265\320\275: \321\200\320\260\320\275 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\273\320\265\320\275";
	default:
		// "Ран по главе НЕ пройден: таймер остановлен"
		return "Chapter run NOT finished: the timer was stopped\n\320\240\320\260\320\275 \320\277\320\276 \320\263\320\273\320\260\320\262\320\265 \320\235\320\225 \320\277\321\200\320\276\320\271\320\264\320\265\320\275: \321\202\320\260\320\271\320\274\320\265\321\200 \320\276\321\201\321\202\320\260\320\275\320\276\320\262\320\273\320\265\320\275";
	}
}

// What gh_chapter says without a level, before the list of the 14.
// "gh_chapter <1-14> начинает ран по главе (отдельный уровень): загружает первую карту главы, как Новая игра;
//  ран начинается и заканчивается сам. Пока идёт ран, команда ничего не делает."
inline const char* UsageText() {
	return "gh_chapter <1-14> starts a chapter run (an individual level): it loads the chapter's first map as New Game does; "
		"the run starts and ends by itself. While a run is going the command does nothing.\n"
		"gh_chapter <1-14> \320\275\320\260\321\207\320\270\320\275\320\260\320\265\321\202 \321\200\320\260\320\275 \320\277\320\276 \320\263\320\273\320\260\320\262\320\265 (\320\276\321\202\320\264\320\265\320\273\321\214\320\275\321\213\320\271 \321\203\321\200\320\276\320\262\320\265\320\275\321\214): \320\267\320\260\320\263\321\200\321\203\320\266\320\260\320\265\321\202 \320\277\320\265\321\200\320\262\321\203\321\216 \320\272\320\260\321\200\321\202\321\203 \320\263\320\273\320\260\320\262\321\213, \320\272\320\260\320\272 \320\235\320\276\320\262\320\260\321\217 \320\270\320\263\321\200\320\260; \321\200\320\260\320\275 \320\275\320\260\321\207\320\270\320\275\320\260\320\265\321\202\321\201\321\217 \320\270 \320\267\320\260\320\272\320\260\320\275\321\207\320\270\320\262\320\260\320\265\321\202\321\201\321\217 \321\201\320\260\320\274. \320\237\320\276\320\272\320\260 \320\270\320\264\321\221\321\202 \321\200\320\260\320\275, \320\272\320\276\320\274\320\260\320\275\320\264\320\260 \320\275\320\270\321\207\320\265\320\263\320\276 \320\275\320\265 \320\264\320\265\320\273\320\260\320\265\321\202.\n";
}

// Console lines with the level number, its name and one more string (printf formats: %d %s %s), English then Russian.
// "Уровень N "имя": загружается КАРТА - ран начнётся сам."
inline const char* LoadingFormat() {
	return "[Chapter run] Level %d \"%s\": loading %s - the run starts by itself.\n"
		"[Chapter run] \320\243\321\200\320\276\320\262\320\265\320\275\321\214 %d \"%s\": \320\267\320\260\320\263\321\200\321\203\320\266\320\260\320\265\321\202\321\201\321\217 %s - \321\200\320\260\320\275 \320\275\320\260\321\207\320\275\321\221\321\202\321\201\321\217 \321\201\320\260\320\274.\n";
}
// "Уровень N "имя": ран начат на карте КАРТА."
inline const char* StartedFormat() {
	return "[Chapter run] Level %d \"%s\": the run started on %s.\n"
		"[Chapter run] \320\243\321\200\320\276\320\262\320\265\320\275\321\214 %d \"%s\": \321\200\320\260\320\275 \320\275\320\260\321\207\320\260\321\202 \320\275\320\260 \320\272\320\260\321\200\321\202\320\265 %s.\n";
}
// "Уровень N "имя" пройден: ВРЕМЯ."
inline const char* FinishedFormat() {
	return "[Chapter run] Level %d \"%s\" finished: %s.\n"
		"[Chapter run] \320\243\321\200\320\276\320\262\320\265\320\275\321\214 %d \"%s\" \320\277\321\200\320\276\320\271\320\264\320\265\320\275: %s.\n";
}
// "Уровень N "имя" НЕ пройден: ПРИЧИНА."
inline const char* NotFinishedFormat() {
	return "[Chapter run] Level %d \"%s\" NOT finished: %s.\n"
		"[Chapter run] \320\243\321\200\320\276\320\262\320\265\320\275\321\214 %d \"%s\" \320\235\320\225 \320\277\321\200\320\276\320\271\320\264\320\265\320\275: %s.\n";
}

}
#endif
