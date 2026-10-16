#include "cbase.h"
#include "runline.h"
#include "GhostUtils.h"
#include "GhostAnimating.h"

#pragma once
class GhostOnlineEntity : public CGhostAnimating
{
	DECLARE_CLASS( GhostOnlineEntity, CGhostAnimating );
	DECLARE_DATADESC();
public:

	// Online ghosts belong to GhostOnlineEngine and are rebuilt from the live
	// connection on every level init (GhostOnlineEngine::ResetGhosts), so they
	// must never be written into a savegame or carried across a transition.
	// A restored copy belongs to no GhostOnlineRun, which means nothing ever
	// removes it, while ResetGhosts spawns a fresh one right next to it. Enough
	// save/loads with a busy lobby and the edict table runs dry:
	// "ED_Alloc: no free edicts". FCAP_DONT_SAVE keeps them out of the entity
	// save list, which backs both savegames and level transitions. The solo
	// ghost has done exactly this since it hit the same wall.
	virtual int ObjectCaps( void ) { return BaseClass::ObjectCaps() | FCAP_DONT_SAVE; }

	//returns the ghost's name
	const char* GetGhostName();
	//returns the ghost's model
	const char* GetGhostModel();

	bool isActive;

	void SetGhostName( const char* );
	void SetGhostModel( const char* );

	GhostUtils::GhostData ghostData;//we're only using this for colors and trail length

	void updateStep(OnlineRunLine);
	// flRecvTime: Plat_FloatTime() when the datagram was read off the socket
	// (OnlineEvent::recvTime). The one-argument form stamps it "now".
	void updateStep(OnlineRunLine, double flRecvTime);
	void EndRun();
	void CreateTrail();
	void StartRun();
	void HandleGhost();

	// Removes the entities this ghost made for itself: its trail and its held
	// prop mirror. Only its own - the handles are set where we create them, so
	// an env_spritetrail the mapper placed can never end up here.
	void RemoveOwnedEntities();

	// Whichever way this ghost goes away - EndRun, the empty-name guard in
	// Think, an engine-side cleanup - its trail goes with it.
	virtual void UpdateOnRemove();

	// Map this ghost's player is currently on (from the last received line).
	// Used by gh_spectate to follow the ghost across level changes.
	const char* GetCurrentMap() { return currentStep.map; }




protected:
	void Think( void );
	void Spawn( void );
	void Precache( void );

private:
	// Сбрасывает интерполяцию на одну точку: в буфере остаётся один снимок, и
	// промежуточных кадров нет. Телепорт, смена карты, первый пакет.
	void ResetSnapshots(const Vector& pos, float yaw, double flRecv);
	// Adds the newest snapshot to the ring, overwriting the oldest.
	void PushSnapshot(const Vector& pos, float yaw, double flRecv);
	// Position and yaw at time flRenderTime, interpolated between the two
	// snapshots that bracket it (clamped to the newest/oldest one).
	void SampleSnapshots(double flRenderTime, Vector& pos, float& yaw) const;

	char  m_gModel[256];
	char  m_gName[256];
	OnlineRunLine currentStep;
	float startTime;
	float m_flLastUpdateTime;	// wall-clock time of the last received step (staleness/timeout detection)

	// --- интерполяция позиции ---
	//
	// Призрак рисуется НЕ там, где пришёл последний пакет, а между двумя
	// последними снимками, с отставанием ровно в один интервал пакетов. Это
	// принципиально другой способ, чем прежнее «доводить до цели долей пути за
	// кадр»: тот сходился к неподвижной точке и потому всегда отставал от
	// равномерно бегущего игрока на переменную величину - на каждом пакете
	// призрак дёргался вперёд, а между пакетами замедлялся. Отсюда и бралась
	// рябь, которую видно и на призраках, и глазами наблюдателя.
	//
	// Ценой отставания на один интервал (20 мс) движение становится ровным:
	// между снимками положение меняется линейно, а в момент прихода нового
	// пакета точка отрисовки уже находится там, откуда линия продолжается.
	//
	// A ring of recent snapshots rather than just the last two. Internet
	// jitter delivers packets 10 ms apart, then 30 ms apart: with only a pair,
	// the second early packet pushed the first one out before it was drawn,
	// and the ghost skipped that packet's worth of motion. The render point now
	// trails by one interval plus one tick of margin (GH_INTERP_MARGIN). Stamps
	// are arrival times taken on the receive thread, not the per-tick drain on
	// the main thread, which used to put two packets of one batch microseconds
	// apart.
	struct GhSnapshot_t {
		Vector pos;
		float yaw;
		double t;	// arrival time (Plat_FloatTime), spaced out by PushSnapshot
	};
	enum { GH_SNAPSHOTS = 16 };
	GhSnapshot_t m_Snaps[GH_SNAPSHOTS];
	int m_nSnapNewest;		// index of the newest snapshot
	int m_nSnaps;			// how many are valid (0 = nothing received yet)
	double m_flLastRawRecv;	// arrival time of the newest packet, before spacing
	double m_flLastRender;	// last render time used by Think (kept monotonic)
	// Сглаженный интервал между пакетами - он же величина отставания.
	float m_flInterpDelay;
	bool m_bHaveSnapshots;
	// Handle, not a raw pointer: the trail can be taken down before us (level
	// change, a removal we asked for), and a stale raw pointer would then be
	// dereferenced by EndRun.
	EHANDLE m_hTrail;

public:
	// Recolour a ghost that is already on the map. Colours arrive once, in the
	// connect packet, and used to stay whatever they were at the moment somebody
	// joined - changing gh_ghost_color mid-session was invisible to everyone
	// else until they reconnected. The host relays the change now, and this is
	// what applies it without disturbing anything else about the ghost.
	void UpdateColors(unsigned char gr, unsigned char gg, unsigned char gb,
					  unsigned char tr, unsigned char tg, unsigned char tb);
};