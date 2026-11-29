#pragma once
// The run state of the game for readers outside it (HLSR, 2026-11-24): the mirror's worker and the lab.
// One static exported global in server.dll (the timer's DLL), reached by its exported name GhostingLiveSplit.
// Owner 2026-11-29: SourceSplit only, no ASL - the magic the HLSR ASL script scanned for is left empty.
// Writers use the seqlock: seq odd while writing, even when stable; a reader retries on odd or changed.
#include <stdint.h>

#pragma pack(push, 1)
struct GhLiveSplitBlock {
	char magic[16];			// empty since 2026-11-29 (was the ASL's scan target)
	uint32_t seq;			// seqlock
	uint32_t runId;			// +1 at every run start
	uint32_t state;			// 0 no run, 1 running, 2 finished
	uint32_t splitIndex;	// +1 at every forward trigger_changelevel (not on a save load)
	double timeSeconds;		// exactly what the HUD timer shows
	int32_t ticks;
	float tickInterval;
	char map[64];			// current map
};
#pragma pack(pop)
static_assert(sizeof(GhLiveSplitBlock) == 112, "GhLiveSplitBlock is 112 bytes");

enum { GH_LS_NONE = 0, GH_LS_RUNNING = 1, GH_LS_FINISHED = 2 };
