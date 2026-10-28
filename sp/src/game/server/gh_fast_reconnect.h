#pragma once
// gh_fast_reconnect: no 6 s stall on rapid save loads.
//
// A save load restarts the local server and the client connects to it again.
// The engine rate-limits connect packets per IP (sv_max_connects_sec 2.0 over
// sv_max_connects_window 4 s) and drops the excess without a reply; the client
// then waits cl_resend (6 s) before it tries again. Rapid loads hit that limit
// (lab: every 8th load stalled 6.3 s; 0 stalls in 174 loads at 20).
//
// So, on a local single-player server only, the mod raises the engine's own
// sv_max_connects_sec to 20 (found with FindVar, set with SetValue; never a
// second ConVar), remembers the old value and owns the change:
//   - applied at server LevelInit, which runs before the client reconnects and
//     is the first point where the mode (dedicated, maxClients) is reliable;
//   - never lowers a higher value, and never touches a dedicated or a
//     multi-player server;
//   - if the value later differs from ours, the user changed it: ownership is
//     dropped silently and it is left alone (until gh_fast_reconnect is turned
//     on again, which is an explicit request);
//   - the old value comes back only while still owned: on gh_fast_reconnect 0,
//     at a LevelInit of a dedicated or multi-player server, and at server.dll
//     shutdown. Between save loads nothing is restored.
//
// This header is the pure decision (no SDK includes), shared with the unit test
// tools/saveload_lab/fast_reconnect_tests.cpp; gh_fast_reconnect.cpp does the
// cvar work and prints one console line per apply / skip / restore.

static const float GH_FAST_RECONNECT_LIMIT = 20.0f;   // lab-verified, see above

enum GhFrPoint {
	GH_FR_AT_LEVELINIT,		// CServerGameDLL::LevelInit
	GH_FR_AT_DISABLE,		// gh_fast_reconnect set to 0
	GH_FR_AT_SHUTDOWN		// CServerGameDLL::DLLShutdown
};

enum GhFrAction {
	GH_FR_NOTHING,			// no change, no console line
	GH_FR_APPLY,			// remember the current value, set the limit, own it
	GH_FR_RESTORE,			// set the remembered value back, stop owning it
	GH_FR_SKIP				// no change; one console line saying why
};

enum GhFrReason {
	GH_FR_R_NONE,
	GH_FR_R_OURS,			// still holds the value we set
	GH_FR_R_LOCAL_SP,		// apply: local single-player server
	GH_FR_R_HIGH_ENOUGH,	// skip: already 20 or more, never lowered
	GH_FR_R_USER_CHANGED,	// skip: the user changed it after we set it
	GH_FR_R_DISABLED,		// skip / restore: gh_fast_reconnect 0
	GH_FR_R_NOT_LOCAL_SP,	// skip / restore: dedicated or maxClients != 1
	GH_FR_R_SHUTDOWN		// restore: server.dll shutdown
};

struct GhFrDecision {
	GhFrAction action;
	GhFrReason reason;
	bool drop;				// the value is no longer ours: forget ownership, never restore over it
};

inline bool GhFastReconnect_IsLocalSP(bool dedicated, int maxClients) {
	return !dedicated && maxClients == 1;
}

inline bool GhFastReconnect_Same(float a, float b) {
	// These are the floats actually stored by ConVar, not measurements. The
	// target 20 is exactly representable: an epsilon would lose ownership of
	// a successful near-target write, or overwrite a user's later near value.
	return a == b;
}

// What to do at one decision point. Pure: no engine, no cvars, no globals.
//   enabled      gh_fast_reconnect
//   current      sv_max_connects_sec now
//   owned, ours  we set it, and to what
//   userChanged  the user changed it after us (cleared when gh_fast_reconnect is turned on)
inline GhFrDecision GhFastReconnect_Decide(GhFrPoint point, bool enabled, bool dedicated, int maxClients,
	float current, bool owned, float ours, bool userChanged) {
	GhFrDecision d = { GH_FR_NOTHING, GH_FR_R_NONE, false };
	if (owned && !GhFastReconnect_Same(current, ours)) {
		d.drop = true;
		owned = false;
		userChanged = true;
	}
	if (point == GH_FR_AT_SHUTDOWN || point == GH_FR_AT_DISABLE) {
		if (owned) {
			d.action = GH_FR_RESTORE;
			d.reason = point == GH_FR_AT_SHUTDOWN ? GH_FR_R_SHUTDOWN : GH_FR_R_DISABLED;
		}
		return d;
	}
	const bool localSP = GhFastReconnect_IsLocalSP(dedicated, maxClients);
	if (owned) {
		if (!localSP) { d.action = GH_FR_RESTORE; d.reason = GH_FR_R_NOT_LOCAL_SP; }
		else if (!enabled) { d.action = GH_FR_RESTORE; d.reason = GH_FR_R_DISABLED; }
		else d.reason = GH_FR_R_OURS;
		return d;
	}
	d.action = GH_FR_SKIP;
	if (!enabled) d.reason = GH_FR_R_DISABLED;
	else if (!localSP) d.reason = GH_FR_R_NOT_LOCAL_SP;
	else if (userChanged) d.reason = GH_FR_R_USER_CHANGED;
	else if (current >= GH_FAST_RECONNECT_LIMIT) d.reason = GH_FR_R_HIGH_ENOUGH;
	else { d.action = GH_FR_APPLY; d.reason = GH_FR_R_LOCAL_SP; }
	return d;
}

inline const char* GhFastReconnect_ActionName(GhFrAction action) {
	switch (action) {
	case GH_FR_APPLY: return "apply";
	case GH_FR_RESTORE: return "restore";
	case GH_FR_SKIP: return "skip";
	default: return "nothing";
	}
}

// server.dll hooks (gh_fast_reconnect.cpp), called from gameinterface.cpp.
void GhFastReconnect_LevelInit(bool dedicated, int maxClients);
void GhFastReconnect_DLLShutdown();
