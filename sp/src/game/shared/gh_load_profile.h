#pragma once
// gh_load_profile: a timeline of every map/save load, for finding what makes
// loads slow or frames hitch.
//
//   0  off, prints nothing.
//   1  everything below: milestones, the mod's own work in each hook (scopes),
//      per-game-system costs, frame hitches and per-second frame costs.
//   2  clean timing: ONLY the load milestones (GhLoadMilestone and the
//      `server LevelInit start`/`end` pair). Nothing else is timed or printed,
//      so the timeline carries no profiler or console cost of its own.
//   Any other non-zero value behaves like 1 (as before 2 existed).
//
//   [GH load] <seconds> <what>            a milestone (Plat_FloatTime)
//   [GH load] <seconds> <what> took N ms  the mod's own code in one hook
//
// Both DLLs define gh_load_profile (cdll_client_int.cpp, gameinterface.cpp);
// FCVAR_REPLICATED on both, so the engine links them into one value (a
// non-replicated duplicate is left unlinked). Cheap when off.
#include "tier0/platform.h"
#include "tier0/dbg.h"
#include "tier1/convar.h"
#include "gh_hitch_trace.h"

extern ConVar gh_load_profile;

inline int GhLoadProfileLevel() { return gh_load_profile.GetInt(); }
// Full profiling (1): scopes, game systems, hitches, per-second costs, detail marks.
inline bool GhLoadProfileOn() { const int n = GhLoadProfileLevel(); return n != 0 && n != 2; }
// Load milestones: printed by 1 and by 2.
inline bool GhLoadMilestonesOn() { return GhLoadProfileLevel() != 0; }

// A detail mark: gh_load_profile 1 only.
inline void GhLoadMark(const char* what) {
	GhOptimizeTrace_Mark("load.detail",what);
	if (GhLoadProfileOn()) Msg("[GH load] %.4f %s\n", Plat_FloatTime(), what);
}

// A load milestone: gh_load_profile 1 and 2.
inline void GhLoadMilestone(const char* what) {
	GhOptimizeTrace_Mark("load.milestone",what);
	if (GhLoadMilestonesOn()) Msg("[GH load] %.4f %s\n", Plat_FloatTime(), what);
}

#ifdef CLIENT_DLL
// client.dll (cdll_client_int.cpp): the `client first world render` milestone;
// CViewRender::Render (view.cpp) calls it after submitting the main 3D view.
void GhLoadWorldRendered();
#endif

// gh_load_profile 2 only: a milestone when a block starts and another when it
// ends (mode 1 prints the block's CGhLoadScope line instead). No duration is
// computed here.
class CGhLoadMilestonePair {
public:
	CGhLoadMilestonePair(const char* start, const char* end) : m_end(end), m_on(GhLoadProfileLevel() == 2) {
		GhOptimizeTrace_Mark("load.milestone",start);
		if (m_on) Msg("[GH load] %.4f %s\n", Plat_FloatTime(), start);
	}
	~CGhLoadMilestonePair() { GhOptimizeTrace_Mark("load.milestone",m_end); if (m_on) Msg("[GH load] %.4f %s\n", Plat_FloatTime(), m_end); }
private:
	const char* m_end;
	bool m_on;
};

// Times a block; prints only when profiling (1) and the block took >= minMs.
class CGhLoadScope {
public:
	CGhLoadScope(const char* what, float minMs = 0.0f, const char* source = __FILE__, unsigned line = __LINE__) : m_what(what), m_minMs(minMs), m_on(GhLoadProfileOn()),
		m_start(m_on ? Plat_FloatTime() : 0.0),m_trace(what,"profile scope",source,line) {}
	~CGhLoadScope() {
		if (!m_on) return;
		const double now = Plat_FloatTime();
		const float ms = (float)((now - m_start) * 1000.0);
		if (ms >= m_minMs) Msg("[GH load] %.4f %s took %.2f ms\n", now, m_what, ms);
	}
private:
	const char* m_what;
	float m_minMs;
	bool m_on;
	double m_start;
	CGhHitchScope m_trace;
};

// gh_load_profile 1: one block split into named parts plus a remainder. A
// CGhLoadPart that runs while the split is open, also in code the block reaches
// through the engine (CWorld::Precache inside LoadGameState, for example),
// prints its own "took" line and adds its time to the split. When the split
// closes it prints
//   [GH load] <t> <rest> took <block time minus the parts> ms
// so the parts and the remainder add up to the block. Only the outermost part
// counts towards the split; splits do not nest (an inner one stays silent).
class CGhLoadSplit {
public:
	explicit CGhLoadSplit(const char* rest) : m_rest(rest), m_on(GhLoadProfileOn() && !Open()), m_start(0.0),
		m_parts(0.0), m_depth(0) {
		if (m_on) { m_start = Plat_FloatTime(); Open() = this; }
	}
	~CGhLoadSplit() {
		if (!m_on) return;
		Open() = NULL;
		const double now = Plat_FloatTime();
		Msg("[GH load] %.4f %s took %.2f ms\n", now, m_rest, (float)((now - m_start - m_parts) * 1000.0));
	}
	// The open split of this DLL, or NULL.
	static CGhLoadSplit*& Open() { static CGhLoadSplit* s_open = NULL; return s_open; }
	bool EnterPart() { return m_depth++ == 0; }
	void LeavePart(bool outermost, double seconds) { --m_depth; if (outermost) m_parts += seconds; }
private:
	const char* m_rest;
	bool m_on;
	double m_start;
	double m_parts;
	int m_depth;
};

// A named part of the open CGhLoadSplit (an ordinary CGhLoadScope when none is open).
class CGhLoadPart {
public:
	explicit CGhLoadPart(const char* what, const char* source = __FILE__, unsigned line = __LINE__) : m_what(what), m_on(GhLoadProfileOn()), m_split(NULL), m_outermost(false),
		m_start(0.0),m_trace(what,"profile part",source,line) {
		if (!m_on) return;
		m_split = CGhLoadSplit::Open();
		if (m_split) m_outermost = m_split->EnterPart();
		m_start = Plat_FloatTime();
	}
	~CGhLoadPart() {
		if (!m_on) return;
		const double now = Plat_FloatTime();
		if (m_split && m_split == CGhLoadSplit::Open()) m_split->LeavePart(m_outermost, now - m_start);
		Msg("[GH load] %.4f %s took %.2f ms\n", now, m_what, (float)((now - m_start) * 1000.0));
	}
private:
	const char* m_what;
	bool m_on;
	CGhLoadSplit* m_split;
	bool m_outermost;
	double m_start;
	CGhHitchScope m_trace;
};

// Per-second cost of one piece of per-frame mod work while profiling (1):
//   [GH load] <seconds> <what>: <sum> ms/s over <frames> frames, worst <max> ms
class CGhFrameCost {
public:
	explicit CGhFrameCost(const char* what) : m_what(what), m_sum(0.0), m_max(0.0), m_frames(0), m_since(0.0) {}
	void Add(double seconds) {
		m_sum += seconds; if (seconds > m_max) m_max = seconds; ++m_frames;
		const double now = Plat_FloatTime();
		if (!m_since) m_since = now;
		if (now - m_since >= 1.0) {
			Msg("[GH load] %.4f %s: %.2f ms/s over %d frames, worst %.2f ms\n", now, m_what,
				m_sum * 1000.0 / (now - m_since), m_frames, m_max * 1000.0);
			m_sum = m_max = 0.0; m_frames = 0; m_since = now;
		}
	}
	void Reset() { m_sum = m_max = 0.0; m_frames = 0; m_since = 0.0; }
private:
	const char* m_what;
	double m_sum, m_max;
	int m_frames;
	double m_since;
};

class CGhFrameCostScope {
public:
	explicit CGhFrameCostScope(CGhFrameCost& cost) : m_cost(cost), m_on(GhLoadProfileOn()), m_start(m_on ? Plat_FloatTime() : 0.0) {}
	~CGhFrameCostScope() { if (m_on) m_cost.Add(Plat_FloatTime() - m_start); else m_cost.Reset(); }
private:
	CGhFrameCost& m_cost;
	bool m_on;
	double m_start;
};
