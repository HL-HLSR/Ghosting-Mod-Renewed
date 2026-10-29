#pragma once
//=============================================================================
// gh_sound_patch_fields - what a restore does with the CSoundPatch* fields of
// an object it is about to overwrite (CSoundPatchSaveRestoreOps::MakeEmpty).
// Pure (no engine), so tools\saveload_lab\sound_restore_tests checks it with
// cl.
//
// Stock Source only nulls the pointers. The pointer is non-null only when the
// restore lands on an existing object - a global entity restored over the
// map-spawned one in a level transition - and a looping sound its Spawn
// started then stays orphaned and keeps playing. Retiring that patch is an
// audible change, so it is opt-in: gh_optimize_restore_memory 1. Off (the
// default, and what the shipped SGT profile sets), the stock behaviour stands.
//
// When on, a patch is retired only while the sound controller still owns it
// (Owner::Owns: the patch is alive and not retired yet). Retire takes it out
// of the owned set, so a second pointer to the same patch - later in the same
// array or in another field, of this object or any other - finds it gone and
// is only nulled. A pointer to a patch already destroyed elsewhere is never
// owned, so it is only nulled as well. The owner destroys retired patches
// after the restore (never during it), so a freed patch's address cannot come
// back as a new patch while other fields are still being emptied.
//=============================================================================

// Owner needs: bool Owns(Patch*) and void Retire(Patch*).
template <class Patch, class Owner>
inline void GhSoundPatchFields_MakeEmpty(Patch** fields, int count, bool retireOwned, Owner& owner) {
	for (int i = 0; i < count; ++i) {
		Patch* patch = fields[i];
		fields[i] = 0;
		if (patch && retireOwned && owner.Owns(patch))
			owner.Retire(patch);
	}
}

// True when the field array holds any pointer (only then does the switch matter).
template <class Patch>
inline bool GhSoundPatchFields_Any(Patch* const* fields, int count) {
	for (int i = 0; i < count; ++i)
		if (fields[i])
			return true;
	return false;
}
