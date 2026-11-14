#pragma once
// gh_fast_load_materials: the owner's one-byte, in-memory engine.dll patch (default on).
//
// After every map/save load the engine's CModelLoader::PurgeUnusedModels calls
// materials->UncacheUnusedMaterials(true). With this patch that one call passes false: unused
// materials and textures are still freed, but the shader state snapshots are not rebuilt and the
// material contexts are not cleared there. Every other UncacheUnusedMaterials call (device
// reset, video mode change, ...) is untouched, and the mod never calls the material system's
// cleanup itself. The owner measured a 34% shorter median to the first client frame on
// d1_canals_01. The flag also applies on a first map load and a map change, not only on a save
// load.
//
// The site is the bool argument pushed for that call: context 6A 01 8B 01 FF 90 08 01 00 00 at
// RVA 0x11B3D2 (push 1, then the virtual call), and the byte at RVA 0x11B3D3 goes 01 -> 00.
// It is written only when, in this order:
//   1. engine.dll is loaded and its PE header says a 32-bit x86 (PE32) image that holds the site;
//   2. the SHA-256 of the loaded module's file is the supported build (hashed once, cached);
//   3. all 10 context bytes match in memory (with 01 or 00 at the patched byte).
// Anything else: no write, one printed reason, the engine keeps its normal behaviour. Only our
// own byte is ever put back (gh_fast_load_materials 0, server.dll shutdown), and only while it
// still holds our 00 inside the intact context.
//
// This header is the pure part (no SDK, no windows.h), shared with the unit test
// tools/saveload_lab/fast_load_materials_tests.cpp. GhostRecord.cpp reads the memory, hashes the
// file and writes through GhEnginePatchSet; gh_engine_patches.h has the ConVars.
#include <stddef.h>

namespace GhFlm {

// engine.dll build the patch is for: the installed rel_singleplayer_win32 engine.
// GH_FLM_TEST_WRONG_HASH (test builds only) expects the owner's private patched copy instead, a
// different real hash, so the skip path can be seen in a lab game.
#ifdef GH_FLM_TEST_WRONG_HASH
static const char kEngineSha256[] = "f9e8d4948998e04e984d0627849c13b1c119d37765fd4791c7a5c4e135ed113b";
#else
static const char kEngineSha256[] = "8b926f2832555354ea40a73aa607762605323b119c27453e80ed1b865920de46";
#endif

// The ConVar's default (gh_engine_patches.h), here so the unit test sees the shipped value.
static const char kSwitchDefault[] = "1";	// on since 2026-10-28 (the owner's decision)
// _gh_fast_load_materials_applied's default string in the in-mod patch build: the state the default
// switch gives on the supported build, which DLLInit applies. The run verifier lists every tracked
// cvar that differs from its default, so a run with the default settings shows neither of the two.
// SGT_INTEGRATION_BUILD does not use it: the add-on owns the patch, DLLInit publishes "0" and that
// is the cvar's default there (gh_engine_patches.h, kGhFlmAppliedCvarDefault).
static const char* const kAppliedCvarDefault = kSwitchDefault;

static const unsigned int kContextRva = 0x0011B3D2u;
enum { kContextLen = 10, kSiteOffset = 1 };
static const unsigned char kContext[kContextLen] = { 0x6A, 0x01, 0x8B, 0x01, 0xFF, 0x90, 0x08, 0x01, 0x00, 0x00 };
static const unsigned int kSiteRva = kContextRva + kSiteOffset;	// 0x0011B3D3
static const unsigned char kOriginal = 0x01;	// UncacheUnusedMaterials(true)
static const unsigned char kPatched = 0x00;		// UncacheUnusedMaterials(false)
static const unsigned short kMachineI386 = 0x014C;

// One guard's result. The order of the guards is the order of these groups.
enum Check {
	CHECK_OK = 0,
	CHECK_NO_MODULE,			// engine.dll is not loaded
	CHECK_PE_TOO_SHORT,			// PE header: unreadable
	CHECK_PE_NO_MZ,
	CHECK_PE_BAD_OFFSET,
	CHECK_PE_NO_SIGNATURE,
	CHECK_PE_NOT_X86,
	CHECK_PE_NOT_PE32,
	CHECK_PE_SITE_OUTSIDE,
	CHECK_HASH_UNREADABLE,		// SHA-256 of the module file
	CHECK_HASH_MISMATCH,
	CHECK_CONTEXT_SHORT,		// the 10 bytes in memory
	CHECK_CONTEXT_MISMATCH,
	CHECK_COUNT
};

enum Bytes { BYTES_UNKNOWN = 0, BYTES_ORIGINAL, BYTES_PATCHED };

inline const char* Describe(Check c) {
	switch (c) {
	case CHECK_OK:					return "ok";
	case CHECK_NO_MODULE:			return "engine.dll is not loaded";
	case CHECK_PE_TOO_SHORT:		return "engine.dll's PE header cannot be read";
	case CHECK_PE_NO_MZ:			return "engine.dll has no MZ header";
	case CHECK_PE_BAD_OFFSET:		return "engine.dll's PE header offset is out of range";
	case CHECK_PE_NO_SIGNATURE:		return "engine.dll has no PE signature";
	case CHECK_PE_NOT_X86:			return "engine.dll is not a 32-bit x86 image";
	case CHECK_PE_NOT_PE32:			return "engine.dll is not a PE32 image";
	case CHECK_PE_SITE_OUTSIDE:		return "the patch site is outside engine.dll's image";
	case CHECK_HASH_UNREADABLE:		return "engine.dll's file could not be read to hash it";
	case CHECK_HASH_MISMATCH:		return "engine.dll is not the supported build (SHA-256 differs)";
	case CHECK_CONTEXT_SHORT:		return "fewer than 10 readable bytes at the call site";
	case CHECK_CONTEXT_MISMATCH:	return "the 10 bytes at the call site are not the expected call";
	default:						return "unknown check";
	}
}

inline unsigned ReadLe16(const unsigned char* p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
inline unsigned long ReadLe32(const unsigned char* p) {
	return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

// Guard 1. `header` is the start of the loaded module, `length` how many bytes of it are readable.
// *machine gets the PE machine field once it could be read.
inline Check CheckPe(const unsigned char* header, size_t length, unsigned* machine = NULL) {
	if (!header || length < 0x40) return CHECK_PE_TOO_SHORT;
	if (header[0] != 'M' || header[1] != 'Z') return CHECK_PE_NO_MZ;
	// "PE\0\0" (4), the file header (20) and the optional header up to SizeOfImage (60).
	const unsigned long lfanew = ReadLe32(header + 0x3C);
	if (lfanew > length || length - lfanew < 4 + 20 + 60) return CHECK_PE_BAD_OFFSET;
	const unsigned char* nt = header + lfanew;
	if (nt[0] != 'P' || nt[1] != 'E' || nt[2] != 0 || nt[3] != 0) return CHECK_PE_NO_SIGNATURE;
	const unsigned m = ReadLe16(nt + 4);
	if (machine) *machine = m;
	if (m != kMachineI386) return CHECK_PE_NOT_X86;
	if (ReadLe16(nt + 20) < 60 || ReadLe16(nt + 24) != 0x10B) return CHECK_PE_NOT_PE32;
	if (ReadLe32(nt + 24 + 56) < (unsigned long)kContextRva + kContextLen) return CHECK_PE_SITE_OUTSIDE;
	return CHECK_OK;
}

// Guard 2. `sha256Hex` is the module file's hash (NULL or "" = it could not be read).
inline Check CheckHash(const char* sha256Hex, const char* expectedHex) {
	if (!sha256Hex || !sha256Hex[0]) return CHECK_HASH_UNREADABLE;
	if (!expectedHex) return CHECK_HASH_MISMATCH;
	for (int i = 0; i < 64; ++i) {
		char a = sha256Hex[i], b = expectedHex[i];
		if (a >= 'A' && a <= 'F') a = (char)(a - 'A' + 'a');
		if (b >= 'A' && b <= 'F') b = (char)(b - 'A' + 'a');
		if (!a || a != b) return CHECK_HASH_MISMATCH;
	}
	return sha256Hex[64] || expectedHex[64] ? CHECK_HASH_MISMATCH : CHECK_OK;
}

// Guard 3. `site` is engine.dll + kContextRva, `readable` how many bytes from there can be read.
// All 10 must match, the patched byte being either 01 (original) or 00 (patched).
inline Check CheckContext(const unsigned char* site, size_t readable, Bytes* bytes) {
	if (bytes) *bytes = BYTES_UNKNOWN;
	if (!site || readable < (size_t)kContextLen) return CHECK_CONTEXT_SHORT;
	for (int i = 0; i < kContextLen; ++i)
		if (i != kSiteOffset && site[i] != kContext[i]) return CHECK_CONTEXT_MISMATCH;
	Bytes state;
	if (site[kSiteOffset] == kOriginal) state = BYTES_ORIGINAL;
	else if (site[kSiteOffset] == kPatched) state = BYTES_PATCHED;
	else return CHECK_CONTEXT_MISMATCH;
	if (bytes) *bytes = state;
	return CHECK_OK;
}

enum Action {
	ACT_NOTHING,			// no write (already in the wanted state, or nothing of ours to put back)
	ACT_WRITE_PATCHED,		// every guard passed and the bytes are original: write 00
	ACT_WRITE_ORIGINAL,		// switch off / shutdown, our byte, still patched: write 01
	ACT_SKIP				// a guard failed: no write, print why
};

struct Decision {
	Action action;
	Check why;				// the first failed guard (ACT_SKIP), else CHECK_OK
	bool checked;			// false: nothing was needed, so nothing was read (the state is unchanged)
	bool appliedAfter;		// the patched byte is in place once the action is done
	bool ownedAfter;		// the mod wrote it, and puts the original back later
	bool foreign;			// patched, but not by the mod: left as found, never restored by the mod
};

// Off, with nothing of ours in engine.dll: no guard is run (no read, no hash, no write).
inline bool NeedsChecks(bool want, bool owned) { return want || owned; }

// want = gh_fast_load_materials (false at shutdown), owned = we wrote the byte and still hold it.
// The guards are given in order; the first failure is the reason, so the caller may stop
// evaluating at the first one that fails (the ones after it are then ignored).
inline Decision Decide(bool want, bool owned, Check pe, Check hash, Check context, Bytes bytes) {
	Decision d = { ACT_NOTHING, CHECK_OK, false, false, false, false };
	if (!NeedsChecks(want, owned)) return d;
	d.checked = true;
	const Check first = pe != CHECK_OK ? pe : hash != CHECK_OK ? hash : context;
	if (first != CHECK_OK || bytes == BYTES_UNKNOWN) {
		// Never write bytes we cannot vouch for; an owned byte inside a context that changed is
		// no longer ours to put back.
		d.action = ACT_SKIP;
		d.why = first != CHECK_OK ? first : CHECK_CONTEXT_MISMATCH;
		return d;
	}
	if (bytes == BYTES_ORIGINAL) {
		if (want) {
			d.action = ACT_WRITE_PATCHED;
			d.appliedAfter = d.ownedAfter = true;
		}
		return d;	// off: already original (ownership, if any, ends)
	}
	// BYTES_PATCHED
	if (want) {
		d.appliedAfter = true;
		d.ownedAfter = owned;
		d.foreign = !owned;
		return d;
	}
	d.action = ACT_WRITE_ORIGINAL;	// off and owned (NeedsChecks)
	return d;
}

} // namespace GhFlm
