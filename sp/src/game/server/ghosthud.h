#pragma once
#include "cbase.h"
#include "GhostEngine.h"


class GhostHud {
public:
	GhostHud() {}
	~GhostHud() {}

	static GhostHud * hud() {
		static GhostHud* hud = new GhostHud();
		return hud;
	}

	// The ghost table lives in client.dll and only changes through these
	// messages. Nothing is sent unless the client is fully in game: with no
	// local player the filter is simply empty, and a reliable message during
	// the load/signon window is discarded (or a Host_Error). The client clears
	// the table on every level shutdown and GhostOnlineEngine::resyncClientHud
	// re-sends every live row once the client is back in game, so a message
	// skipped here is rebuilt rather than lost for the session.
	static CBasePlayer* Recipient() {
		CBasePlayer* pl = UTIL_GetLocalPlayer();
		return (pl && GhostEngine::IsClientInGame()) ? pl : NULL;
	}

	void RemoveGhost(size_t ptr) {
		CBasePlayer* pl = Recipient();
		if (!pl) return;
		CSingleUserRecipientFilter user(pl);
		user.MakeReliable();

		UserMessageBegin(user, "GhostHud_RemoveGhost");
		{
			WRITE_LONG(ptr);
		}
		MessageEnd();
	}

	void AddGhost(size_t ptr, const char* name, const char* map) {
		CBasePlayer* pl = Recipient();
		if (!pl) return;
		CSingleUserRecipientFilter user(pl);
		user.MakeReliable();

		UserMessageBegin(user, "GhostHud_AddGhost");
		{
			WRITE_LONG(ptr);
			WRITE_STRING(name);
			WRITE_STRING(map);
		}
		MessageEnd();
	}

	void UpdateGhost(size_t ptr, int currentStep, const char* map, float flYawDelta = .0f, float flDistance = .0f) {
		CBasePlayer* pl = Recipient();
		if (!pl) return;
		CSingleUserRecipientFilter user(pl);
		user.MakeReliable();

		UserMessageBegin(user, "GhostHud_UpdateGhost");
		{
			WRITE_LONG(ptr);
			WRITE_LONG(currentStep);
			WRITE_STRING(map);
			WRITE_FLOAT(flYawDelta);
			WRITE_FLOAT(flDistance);
		}
		MessageEnd();
	}

};
