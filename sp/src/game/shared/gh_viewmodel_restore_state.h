#ifndef GH_VIEWMODEL_RESTORE_STATE_H
#define GH_VIEWMODEL_RESTORE_STATE_H
#ifdef CLIENT_DLL
#include <stdint.h>
#include <string.h>

bool GhOptimizeViewModelRestoreEnabled();

// A newly allocated client viewmodel has no facing history. Seed it before
// lag uses that zero vector as an actual direction. Leave existing history alone.
inline bool GhViewModelRestoreSeedFacing( float *lastFacing, const float *forward, bool enabled )
{
	if ( !enabled ) return false;
	uint32_t oldBits[3], forwardBits[3];
	memcpy(oldBits, lastFacing, sizeof(oldBits));
	if ( (oldBits[0] & 0x7fffffffu) || (oldBits[1] & 0x7fffffffu) || (oldBits[2] & 0x7fffffffu) ) return false;
	memcpy(forwardBits, forward, sizeof(forwardBits));
	for ( int i = 0; i < 3; ++i )
		if ( (forwardBits[i] & 0x7f800000u) == 0x7f800000u ) return false;
	memcpy(lastFacing, forwardBits, sizeof(forwardBits));
	return true;
}
#endif
#endif
