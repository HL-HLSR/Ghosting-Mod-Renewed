#pragma once
// LAB ONLY (2026-11-28 demo fidelity measurement): compiled only with GH_LAB_FIDELITY defined
// (cl /DGH_LAB_FIDELITY through the CL environment variable of a lab build), never in a shipped
// client.dll - a normal build has none of this code, so no run can use it.
//
// _gh_lab_fidelity <label>   writes <mod>/gh_fidelity/<label>.tsv while in game (empty: off):
//   F  tick demoTick curtime    each new server tick received (tick = the snapshot's server tick)
//   E  tick idx class model  network origin xyz  network angles xyz  render origin xyz  render angles xyz
//      dormant sequence cycle   every entity (client-only ones too) each _gh_lab_fidelity_every ticks
//   V  tick class curtime       a temp entity received (the engine asks its class for the event object)
//   X  tick effect curtime      a client effect dispatched (DispatchEffect / TE effect dispatch)
//   S  tick name demoTick       _gh_lab_shot fired "jpeg name"
// _gh_lab_shot <tick> <name> [demoTick] issues "jpeg <name>" on the first frame whose server tick >= tick (up to 32 queued); with demoTick only while a demo plays, from that demo tick on.
#ifdef GH_LAB_FIDELITY
#include "filesystem.h"
#include <typeinfo>
#include "c_te_effect_dispatch.h"
#include "client_class.h"

static ConVar _gh_lab_fidelity("_gh_lab_fidelity", "", FCVAR_HIDDEN | FCVAR_DONTRECORD, "LAB ONLY: fidelity dump label");
static ConVar _gh_lab_fidelity_every("_gh_lab_fidelity_every", "11", FCVAR_HIDDEN | FCVAR_DONTRECORD, "LAB ONLY: dump every N ticks");

namespace GhLabFid {

static FileHandle_t s_file = FILESYSTEM_INVALID_HANDLE;
static char s_label[64] = "";
static int s_lastTick = -1;
static int s_shotTick[32];
static char s_shotName[32][64];
static int s_shots = 0;
static int s_shotDemoTick[32];	// -1: any time; else only while a demo plays, from this demo tick on

inline int ServerTick() {
	const float interval = gpGlobals->interval_per_tick > 0.0f ? gpGlobals->interval_per_tick : 0.015f;
	return (int)(engine->GetLastTimeStamp() / interval + 0.5f);
}

inline FileHandle_t File() {
	const char* label = _gh_lab_fidelity.GetString();
	if (Q_strcmp(label, s_label)) {
		if (s_file != FILESYSTEM_INVALID_HANDLE) { filesystem->Close(s_file); s_file = FILESYSTEM_INVALID_HANDLE; }
		Q_strncpy(s_label, label, sizeof(s_label));
		s_lastTick = -1;
		if (s_label[0]) {
			char path[MAX_PATH];
			filesystem->CreateDirHierarchy("gh_fidelity", "DEFAULT_WRITE_PATH");
			Q_snprintf(path, sizeof(path), "gh_fidelity/%s.tsv", s_label);
			s_file = filesystem->Open(path, "ab", "DEFAULT_WRITE_PATH");
		}
	}
	return s_file;
}

// Thunks: one per client class / effect registration, so each knows its own name.
enum { kMax = 400 };
static CreateEventFn s_event[kMax];
static const char* s_eventName[kMax];
static ClientEffectCallback s_effect[kMax];
static const char* s_effectName[kMax];

inline void Line(char kind, const char* name) {
	FileHandle_t f = s_file;
	if (f != FILESYSTEM_INVALID_HANDLE) filesystem->FPrintf(f, "%c\t%d\t%s\t%.4f\n", kind, ServerTick(), name, gpGlobals->curtime);
}
template<int I> struct Thunk {
	static IClientNetworkable* Event() { Line('V', s_eventName[I]); return s_event[I](); }
	static void Effect(const CEffectData& data) { Line('X', s_effectName[I]); s_effect[I](data); }
};
template<int I> struct Fill {
	static void Do(CreateEventFn* ev, ClientEffectCallback* ef) { ev[I] = &Thunk<I>::Event; ef[I] = &Thunk<I>::Effect; Fill<I - 1>::Do(ev, ef); }
};
template<> struct Fill<-1> { static void Do(CreateEventFn*, ClientEffectCallback*) {} };

inline void Install() {
	static bool done = false;
	if (done) return;
	done = true;
	static CreateEventFn ev[kMax];
	static ClientEffectCallback ef[kMax];
	Fill<kMax - 1>::Do(ev, ef);
	int n = 0;
	for (ClientClass* c = g_pClientClassHead; c && n < kMax; c = c->m_pNext) {
		if (!c->m_pCreateEventFn) continue;
		s_event[n] = c->m_pCreateEventFn;
		s_eventName[n] = c->m_pNetworkName;
		c->m_pCreateEventFn = ev[n++];
	}
	int m = 0;
	for (CClientEffectRegistration* r = CClientEffectRegistration::s_pHead; r && m < kMax; r = r->m_pNext) {
		s_effect[m] = r->m_pFunction;
		s_effectName[m] = r->m_pEffectName;
		r->m_pFunction = ef[m++];
	}
	Msg("[GH lab fidelity] hooked %d temp entity classes, %d client effects\n", n, m);
}

inline void Dump(FileHandle_t f, int tick) {
	C_BaseEntityIterator it;
	C_BaseEntity* e;
	while ((e = it.Next()) != NULL) {
		const int idx = e->entindex();
		ClientClass* cc = idx >= 0 ? e->GetClientClass() : NULL;
		const char* cls = cc ? cc->m_pNetworkName : typeid(*e).name();
		const model_t* model = e->GetModel();
		const char* mdl = model ? modelinfo->GetModelName(model) : "";
		const Vector& no = e->GetNetworkOrigin();
		const QAngle& na = e->GetNetworkAngles();
		const Vector& ro = e->GetAbsOrigin();
		const QAngle& ra = e->GetAbsAngles();
		C_BaseAnimating* a = e->GetBaseAnimating();
		filesystem->FPrintf(f, "E\t%d\t%d\t%s\t%s\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%d\t%d\t%.4f\n",
			tick, idx, cls, mdl, no.x, no.y, no.z, na.x, na.y, na.z, ro.x, ro.y, ro.z, ra.x, ra.y, ra.z,
			e->IsDormant() ? 1 : 0, a ? a->GetSequence() : -1, a ? a->GetCycle() : -1.0f);
	}
}

inline void Frame() {
	Install();
	FileHandle_t f = File();
	if (!engine->IsInGame()) return;
	const int tick = ServerTick();
	for (int i = 0; i < s_shots; ++i) {
		if (s_shotTick[i] < 0 || tick < s_shotTick[i]) continue;
		if (s_shotDemoTick[i] >= 0 && (!engine->IsPlayingDemo() || engine->GetDemoPlaybackTick() < s_shotDemoTick[i])) continue;
		char cmd[96];
		Q_snprintf(cmd, sizeof(cmd), "jpeg \"%s\"\n", s_shotName[i]);
		engine->ClientCmd_Unrestricted(cmd);
		if (f != FILESYSTEM_INVALID_HANDLE) filesystem->FPrintf(f, "S\t%d\t%s\t%d\n", tick, s_shotName[i],
			engine->IsPlayingDemo() ? engine->GetDemoPlaybackTick() : engine->IsRecordingDemo() ? engine->GetDemoRecordingTick() : -1);
		s_shotTick[i] = -1;
	}
	if (f == FILESYSTEM_INVALID_HANDLE || tick == s_lastTick) return;
	s_lastTick = tick;
	const int demoTick = engine->IsPlayingDemo() ? engine->GetDemoPlaybackTick() : engine->IsRecordingDemo() ? engine->GetDemoRecordingTick() : -1;
	filesystem->FPrintf(f, "F\t%d\t%d\t%.4f\n", tick, demoTick, gpGlobals->curtime);
	const int every = _gh_lab_fidelity_every.GetInt() > 0 ? _gh_lab_fidelity_every.GetInt() : 11;
	if (tick % every == 0) Dump(f, tick);
	filesystem->Flush(f);
}

}

CON_COMMAND_F(_gh_lab_shot, "LAB ONLY: jpeg <name> at server tick <tick>", FCVAR_HIDDEN | FCVAR_DONTRECORD) {
	if (args.ArgC() < 3 || GhLabFid::s_shots >= 32) return;
	GhLabFid::s_shotDemoTick[GhLabFid::s_shots] = args.ArgC() > 3 ? atoi(args.Arg(3)) : -1;
	GhLabFid::s_shotTick[GhLabFid::s_shots] = atoi(args.Arg(1));
	Q_strncpy(GhLabFid::s_shotName[GhLabFid::s_shots++], args.Arg(2), sizeof(GhLabFid::s_shotName[0]));
}
#endif
