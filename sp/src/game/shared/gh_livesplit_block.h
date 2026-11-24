#pragma once
// The run state a LiveSplit auto splitter (ASL) reads straight from game memory (HLSR, 2026-11-24).
// One static exported global in server.dll (the timer's DLL); the ASL finds it by its magic, which must
// not appear anywhere else in the image: the literal below is split so the string pool never holds it.
// Writers use the seqlock: seq odd while writing, even when stable; a reader retries on odd or changed.
#include <stdint.h>

#pragma pack(push, 1)
struct GhLiveSplitBlock {
	char magic[16];			// "GHOSTING-LS-v1\0\0"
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
