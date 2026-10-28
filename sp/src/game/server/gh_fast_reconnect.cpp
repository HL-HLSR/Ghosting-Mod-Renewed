// gh_fast_reconnect: on a local single-player server, raise the engine's
// sv_max_connects_sec so rapid save loads never wait the 6 s connect retry.
// The rules and the pure decision are in gh_fast_reconnect.h.
#include "cbase.h"
#include "gh_fast_reconnect.h"
#include "sgt_host_bridge.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static void GhFastReconnectChanged(IConVar* var, const char* pOldValue, float flOldValue);
static ConVar gh_fast_reconnect("gh_fast_reconnect", "1", FCVAR_ARCHIVE,
	"Fast local reconnect: in a local single-player game, raise the engine's sv_max_connects_sec to 20 so rapid save loads never wait the 6 s connect retry (cl_resend). 0 puts the old value back; dedicated and multi-player servers are never changed.",
	GhFastReconnectChanged);

static ConVar* s_GhFrLimit = NULL;			// the engine's sv_max_connects_sec: found, never created
static bool s_GhFrMissingReported = false;
static bool s_GhFrOwned = false;			// we set it and it still holds our value
static bool s_GhFrUserChanged = false;		// the user changed it after us: hands off
static float s_GhFrOurs = 0.0f;
static char s_GhFrOriginal[64] = "";		// the value before ours, as the engine had it
static char s_GhFrLastSkip[256] = "";		// a skip line prints once per distinct text
static bool s_GhFrDedicated = false;		// as of the last LevelInit (for the reason text)
static int s_GhFrMaxClients = 0;

static ConVar* GhFr_Limit() {
	if (!s_GhFrLimit && g_pCVar)
		s_GhFrLimit = g_pCVar->FindVar("sv_max_connects_sec");
	if (!s_GhFrLimit && !s_GhFrMissingReported) {
		s_GhFrMissingReported = true;
		Warning("gh_fast_reconnect: the engine has no sv_max_connects_sec; the connect rate limit is left as it is.\n");
	}
	return s_GhFrLimit;
}

static void GhFr_Reason(GhFrReason reason, char* out, int size) {
	switch (reason) {
	case GH_FR_R_LOCAL_SP:
		Q_strncpy(out, "local single-player server: rapid loads no longer wait the 6 s connect retry", size); break;
	case GH_FR_R_HIGH_ENOUGH:
		Q_snprintf(out, size, "already %g or more, never lowered", GH_FAST_RECONNECT_LIMIT); break;
	case GH_FR_R_USER_CHANGED:
		Q_strncpy(out, "changed by the user after gh_fast_reconnect set it, left alone", size); break;
	case GH_FR_R_DISABLED:
		Q_strncpy(out, "gh_fast_reconnect 0", size); break;
	case GH_FR_R_NOT_LOCAL_SP:
		Q_snprintf(out, size, "not a local single-player server: dedicated %d, maxplayers %d",
			s_GhFrDedicated ? 1 : 0, s_GhFrMaxClients); break;
	case GH_FR_R_SHUTDOWN:
		Q_strncpy(out, "server.dll shutdown", size); break;
	default:
		Q_strncpy(out, "?", size); break;
	}
}

static void GhFr_Run(GhFrPoint point) {
	ConVar* limit = GhFr_Limit();
	if (!limit)
		return;
	const float current = limit->GetFloat();
	const GhFrDecision d = GhFastReconnect_Decide(point, gh_fast_reconnect.GetBool(), s_GhFrDedicated,
		s_GhFrMaxClients, current, s_GhFrOwned, s_GhFrOurs, s_GhFrUserChanged);
	if (d.drop) {				// silently: the user's value is theirs now
		s_GhFrOwned = false;
		s_GhFrUserChanged = true;
	}
	char reason[160];
	GhFr_Reason(d.reason, reason, sizeof(reason));
	switch (d.action) {
	case GH_FR_APPLY: {
		char before[sizeof(s_GhFrOriginal)];
		Q_strncpy(before, limit->GetString(), sizeof(before));
		limit->SetValue(GH_FAST_RECONNECT_LIMIT);
		const float now = limit->GetFloat();
		if (GhFastReconnect_Same(now, current)) {
			Warning("gh_fast_reconnect: sv_max_connects_sec did not take %g (still %s); left unchanged.\n",
				GH_FAST_RECONNECT_LIMIT, before);
			return;
		}
		Q_strncpy(s_GhFrOriginal, before, sizeof(s_GhFrOriginal));
		s_GhFrOurs = now;
		s_GhFrOwned = true;
		s_GhFrLastSkip[0] = 0;
		Msg("gh_fast_reconnect: %s sv_max_connects_sec %s -> %g (%s)\n",
			GhFastReconnect_ActionName(d.action), before, now, reason);
		break;
	}
	case GH_FR_RESTORE:
		limit->SetValue(s_GhFrOriginal);
		s_GhFrOwned = false;
		s_GhFrLastSkip[0] = 0;
		Msg("gh_fast_reconnect: %s sv_max_connects_sec %g -> %s (%s)\n",
			GhFastReconnect_ActionName(d.action), current, limit->GetString(), reason);
		break;
	case GH_FR_SKIP: {
		char line[sizeof(s_GhFrLastSkip)];
		Q_snprintf(line, sizeof(line), "gh_fast_reconnect: %s sv_max_connects_sec %s -> %s (%s)\n",
			GhFastReconnect_ActionName(d.action), limit->GetString(), limit->GetString(), reason);
		if (Q_strcmp(line, s_GhFrLastSkip)) {
			Q_strncpy(s_GhFrLastSkip, line, sizeof(s_GhFrLastSkip));
			Msg("%s", line);
		}
		break;
	}
	default:
		break;
	}
}

static void GhFastReconnectChanged(IConVar* var, const char* pOldValue, float flOldValue) {
#if defined(SGT_INTEGRATION_BUILD)
	GhOptimizeBridge_LegacyChanged(SGT_SETTING_RECONNECT);
#else
	if (gh_fast_reconnect.GetBool()) {
		// Turned on again (off -> on only; ConVar also calls back for a set to
		// the same value): an explicit request, so a value the user changed
		// earlier may be raised again at the next map or save load.
		if (flOldValue == 0.0f) {
			s_GhFrUserChanged = false;
			s_GhFrLastSkip[0] = 0;
		}
		return;
	}
	if (s_GhFrOwned)
		GhFr_Run(GH_FR_AT_DISABLE);
#endif
}

void GhFastReconnect_LevelInit(bool dedicated, int maxClients) {
#if !defined(SGT_INTEGRATION_BUILD)
	s_GhFrDedicated = dedicated;
	s_GhFrMaxClients = maxClients;
	GhFr_Run(GH_FR_AT_LEVELINIT);
#else
	(void)dedicated; (void)maxClients;
#endif
}

void GhFastReconnect_DLLShutdown() {
#if !defined(SGT_INTEGRATION_BUILD)
	if (s_GhFrOwned)
		GhFr_Run(GH_FR_AT_SHUTDOWN);
#endif
}
