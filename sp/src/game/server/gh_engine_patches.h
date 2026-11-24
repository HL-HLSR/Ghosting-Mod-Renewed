#pragma once
// Small, verified in-memory patches of engine.dll that the mod applies itself
// for faster save loads (gh_fast_load). Included once, by gameinterface.cpp;
// the patch table lives in GhostRecord.cpp, which has windows.h.
//
//   load progress dialog   LoadSaveGame calls an engine-VGUI virtual right
//                          before SCR_BeginLoadingPlaque when the client is not
//                          fully signed on; skipping it fixes save loads in this
//                          build (the community's runtime progress-dialog patch).
//   server shutdown sleep  CBaseServer::Shutdown sleeps 100 ms "to let drop
//                          messages go out" - pointless for the single-player
//                          loopback server, and paid by every save load.
//
// Both are for engine.dll build 8b926f28... (rel_singleplayer_win32). The bytes
// are checked before writing, so another build is left untouched, and the
// original bytes come back when the cvar is switched off and at DLL shutdown.
//
// gh_fast_load_materials (default 1 since 2026-10-28, independent of gh_fast_load)
// is the third one, with its own entry and stricter guards: see gh_fast_load_materials.h.
// Whether its byte is actually in place goes into the run metadata and every
// demo SEGMENT_BEGIN as the read-only _gh_fast_load_materials_applied.
//
// A 4th site is client.dll's, not in this table: the native demo clock hook
// (client/gh_demo_clock.cpp) swaps CDemoRecorder vtable slot 1 at engine+0x2eff08
// from the first recorded segment on and puts it back at client.dll shutdown.
// A 5th, data only: shared/gh_mod_dir_permissions.cpp renames the "episodic" / "ep2" entries of
// engine.dll's .rdata folder-to-Steam-app table at game DLL load (never put back).
//
// The anti-cheat integrity scans cover server.dll/client.dll only; if they are
// ever extended to engine.dll, these sites must be expected there.

#include "gh_fast_load_materials.h"	// GhFlm::kSwitchDefault, kAppliedCvarDefault (pure header)
#include "sgt_host_bridge.h"

// Number of patches now in the requested state; *failed names the first one
// that is not (another engine build).
int GhEnginePatch_SetFastLoad(bool enable, const char** failed);

static void GhFastLoadChanged(IConVar* var, const char* pOldValue, float flOldValue);
static ConVar gh_fast_load("_gh_optimize_load_request", "1", FCVAR_HIDDEN | FCVAR_DONTRECORD,
	"Faster save loads: skip the engine's load progress dialog and the 100 ms sleep at server shutdown. 0 = stock engine behaviour.",
	GhFastLoadChanged);

static void GhApplyFastLoad() {
#if defined(SGT_INTEGRATION_BUILD)
	GhOptimizeBridge_LegacyChanged(SGT_SETTING_LOAD);
#else
	const bool enable = gh_fast_load.GetBool();
	const char* failed = NULL;
	GhEnginePatch_SetFastLoad(enable, &failed);
	if (failed && enable)
		DevWarning("gh_fast_load: engine.dll does not match the expected build (%s); left unchanged.\n", failed);
#endif
}

static void GhFastLoadChanged(IConVar* var, const char* pOldValue, float flOldValue) {
	GhApplyFastLoad();
}

// ---- gh_fast_load_materials ---------------------------------------------------
// Apply (enable) or put back our own byte (disable; DLLShutdown passes false).
// Prints one line per apply / restore / skip. True while the patched byte is in place.
bool GhEnginePatch_SetFastLoadMaterials(bool enable, const char* trigger);

static void GhFastLoadMaterialsChanged(IConVar* var, const char* pOldValue, float flOldValue);
static ConVar gh_fast_load_materials("gh_fast_load_materials", GhFlm::kSwitchDefault, FCVAR_ARCHIVE,
	"Faster loads, 1 by default. 1 = in engine.dll's memory, the one engine call after every map/save load "
	"(PurgeUnusedModels) passes false to UncacheUnusedMaterials: unused materials and textures are still freed, but the "
	"shader state snapshots are not rebuilt there. Known difference: with HDR on (mat_hdr_level 2), refracting glass can "
	"render differently right after an in-place video mode change (mat_setvideomode), until the next load. "
	"Only on the supported engine.dll build (x86, SHA-256 and the 10 bytes "
	"of the call are checked), otherwise skipped with the reason. Independent of gh_fast_load. 0 = stock engine behaviour.",
	GhFastLoadMaterialsChanged);

// Read-only: "1" while the patched byte is in place, set by the mod only. Run
// metadata (cheat cvar block and its change log) and the demo SEGMENT_BEGIN
// already carry tracked cvars, so this is how the applied state - not just the
// switch - reaches both without a format change. Its default string is what
// this build publishes at DLLInit (right after the cvars are registered),
// because the run verifier lists the tracked cvars that differ from their
// default: a run with nothing applied must not show it.
//   in-mod patch build: the state the default switch gives on the supported
//     engine build (GhFlm::kAppliedCvarDefault, "1"); DLLInit applies it.
//   SGT_INTEGRATION_BUILD: the add-on owns the patch, and nothing is in place
//     until its provider reports it, so DLLInit publishes "0" - the default.
//     A run with the add-on's patch applied lists "1", which it is.
#if defined(SGT_INTEGRATION_BUILD)
static const bool kGhFlmAppliedAtDllInit = false;	// gameinterface.cpp DLLInit publishes this
static const char* const kGhFlmAppliedCvarDefault = kGhFlmAppliedAtDllInit ? "1" : "0";
#else
static const char* const kGhFlmAppliedCvarDefault = GhFlm::kAppliedCvarDefault;
#endif
static bool s_bGhFastLoadMaterialsApplied = false;
static void GhFastLoadMaterialsAppliedChanged(IConVar* var, const char* pOldValue, float flOldValue) {
#if defined(SGT_INTEGRATION_BUILD)
	s_bGhFastLoadMaterialsApplied = GhOptimizeBridge_MaterialsApplied();
#endif
	const char* want = s_bGhFastLoadMaterialsApplied ? "1" : "0";
	if (Q_strcmp(((ConVar*)var)->GetString(), want))
		var->SetValue(want);	// set from outside: put the real state back (re-enters, then matches)
}
static ConVar s_cvGhFastLoadMaterialsApplied("_gh_fast_load_materials_applied", kGhFlmAppliedCvarDefault, FCVAR_DONTRECORD,
	"Read-only: 1 while the gh_fast_load_materials engine.dll patch is in place (run and demo evidence).",
	GhFastLoadMaterialsAppliedChanged);

static void GhPublishFastLoadMaterials(bool applied) {
	s_bGhFastLoadMaterialsApplied = applied;
	const char* want = applied ? "1" : "0";
	if (Q_strcmp(s_cvGhFastLoadMaterialsApplied.GetString(), want))
		s_cvGhFastLoadMaterialsApplied.SetValue(want);
}

// From the ConVar callback and from DLLInit: main thread only; it may run
// inside a load (skill cfg exec drains the command buffer), never during the
// patched call: the byte is the immediate of a push executed later on the same
// thread. With the default 1 the byte is first
// written at DLLInit, before any map; the archived value arrives from config.cfg
// after DLLInit, so an archived 0 puts the 01 back through the callback, still
// before any map. With the switch at 0 and nothing of ours in engine.dll this
// reads and writes nothing.
static void GhApplyFastLoadMaterials(const char* trigger) {
#if defined(SGT_INTEGRATION_BUILD)
	(void)trigger;
	GhOptimizeBridge_LegacyChanged(SGT_SETTING_MATERIALS);
#else
	GhPublishFastLoadMaterials(GhEnginePatch_SetFastLoadMaterials(gh_fast_load_materials.GetBool(), trigger));
#endif
}

static void GhFastLoadMaterialsChanged(IConVar* var, const char* pOldValue, float flOldValue) {
	GhApplyFastLoadMaterials("gh_fast_load_materials 0");
}
