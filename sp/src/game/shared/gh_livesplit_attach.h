#pragma once
//=============================================================================
// LiveSplit attach handshake (Linux, 2026-11-30): how the game learns that LiveSplit's SourceSplit is attached
// to it where the Windows signal - a LiveSplit.exe handle with PROCESS_VM_READ in the system handle table
// (gh_livesplit_probe.h) - does not exist: process_vm_readv leaves no handle behind.
//
// server.so (and server.dll) export one block, GhostingLiveSplitAttach. The game fills `version` at load.
// SourceSplit for Linux (LiveSplit.SourceSplit.Linux, LiveSplitLinux) finds the block by that exported name
// while it is hooked to the game and rewrites it about once a second with process_vm_writev: its own pid, the
// game's pid as it sees it, the LiveSplit folder and the time. Writing into this process needs the same ptrace
// access that reading it does, so a fresh heartbeat proves that a process attached to THIS game wrote it; the
// game then checks that the pid is a running LiveSplit and that SourceSplit is installed beside it (the
// Windows rule: Components/LiveSplit.SourceSplit*.dll next to the LiveSplit that holds the game).
//
// Plain C++ (no cbase.h): the probe and linux/tests/livesplit_attach_tests.cpp share it. The layout is fixed
// (LiveSplitLinux mirrors it in SourceSplitAttachWriter.cs): change both together and bump the version.
//=============================================================================
#include <stdint.h>
#include <string.h>
#if defined(_MSC_VER)
#include <intrin.h>
#define GH_LS_ATTACH_BARRIER() _ReadWriteBarrier()	// x86: loads are not reordered with loads; the compiler must not either
#else
#define GH_LS_ATTACH_BARRIER() __sync_synchronize()
#endif

#define GH_LS_ATTACH_EXPORT "GhostingLiveSplitAttach"
#define GH_LS_ATTACH_VERSION 1u
#define GH_LS_ATTACH_FRESH_MS 3000u		// a heartbeat older than this is a LiveSplit that let go (writer: ~1 s)
#define GH_LS_ATTACH_FUTURE_MS 5000u	// clock skew tolerated the other way

enum {
	GH_LS_ATTACH_F_SOURCESPLIT = 1u	// the writer is the SourceSplit component (not a script)
};

#pragma pack(push, 1)
struct GhLiveSplitAttach {
	uint32_t version;		// game: GH_LS_ATTACH_VERSION at load. A writer leaves the block alone unless it reads its version.
	uint32_t seq;			// writer's seqlock: odd while writing, even when done
	uint32_t lsPid;			// LiveSplit's pid (the host's, never a Wine pid)
	uint32_t gamePid;		// the game's pid as LiveSplit sees it (the host's)
	uint64_t heartbeatMs;	// CLOCK_REALTIME at the write, milliseconds since 1970; 0 = LiveSplit let go
	uint32_t flags;			// GH_LS_ATTACH_F_*
	uint32_t reserved;
	char component[32];		// "LiveSplit.SourceSplit.Linux", NUL-terminated
	char lsDir[224];		// LiveSplit's folder (AppContext.BaseDirectory), absolute, NUL-terminated
};
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(GhLiveSplitAttach) == 288, "GhLiveSplitAttach is 288 bytes");
#endif

// One consistent copy of the block, or false (being written twice in a row, or never written).
inline bool GhLsAttach_Read(const volatile GhLiveSplitAttach* block, GhLiveSplitAttach& out) {
	for (int attempt = 0; attempt < 4; ++attempt) {
		const uint32_t before = block->seq;
		if (before & 1u)
			continue;
		GH_LS_ATTACH_BARRIER();
		memcpy(&out, (const void*)block, sizeof(out));
		GH_LS_ATTACH_BARRIER();
		if (block->seq == before) {
			out.component[sizeof(out.component) - 1] = 0;
			out.lsDir[sizeof(out.lsDir) - 1] = 0;
			return out.version == GH_LS_ATTACH_VERSION;
		}
	}
	return false;
}

// Is a copy a live claim of attachment to the game with host pid selfPid, at wall time nowMs?
inline bool GhLsAttach_Fresh(const GhLiveSplitAttach& a, uint32_t selfPid, uint64_t nowMs) {
	if (a.version != GH_LS_ATTACH_VERSION || !a.heartbeatMs || !a.lsPid || a.lsPid == selfPid)
		return false;
	if (a.gamePid != selfPid)
		return false;
	if (a.heartbeatMs > nowMs)
		return a.heartbeatMs - nowMs <= GH_LS_ATTACH_FUTURE_MS;
	return nowMs - a.heartbeatMs <= GH_LS_ATTACH_FRESH_MS;
}

// The basename of a path ('/' separated).
inline const char* GhLsAttach_Base(const char* path) {
	const char* slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

// Is a process with this NUL-separated command line (as /proc/<pid>/cmdline) the native LiveSplit?
// The apphost `LiveSplit`, or `dotnet .../LiveSplit.Linux.UI.dll` (HLSR's livesplit_capture.rs uses the same rule).
// dirOut (optional, dirSize bytes): the folder the command line names LiveSplit from, when absolute ("" if not).
inline bool GhLsAttach_IsLiveSplitCmdline(const char* cmdline, int size, char* dirOut = 0, int dirSize = 0) {
	if (dirOut && dirSize > 0)
		dirOut[0] = 0;
	if (!cmdline || size <= 0 || !cmdline[0])
		return false;
	const char* end = cmdline + size;
	const char* arg0 = cmdline;
	const char* base = GhLsAttach_Base(arg0);
	const char* named = 0;	// the argument that names LiveSplit itself
	if (!strcmp(base, "LiveSplit")) {
		named = arg0;
	} else if (!strcmp(base, "dotnet")) {
		for (const char* a = arg0 + strlen(arg0) + 1; a < end && *a; a += strlen(a) + 1) {
			const char* b = GhLsAttach_Base(a);
			if (!strcmp(b, "LiveSplit.Linux.UI.dll") || !strcmp(b, "LiveSplit.dll")) {
				named = a;
				break;
			}
		}
	}
	if (!named)
		return false;
	if (dirOut && dirSize > 0 && named[0] == '/') {
		const char* slash = strrchr(named, '/');
		int len = (int)(slash - named);
		if (len == 0)
			len = 1;	// "/LiveSplit"
		if (len < dirSize) {
			memcpy(dirOut, named, len);
			dirOut[len] = 0;
		}
	}
	return true;
}

// Two folder paths naming the same folder, a trailing '/' aside.
inline bool GhLsAttach_SameDir(const char* a, const char* b) {
	size_t la = strlen(a), lb = strlen(b);
	while (la > 1 && a[la - 1] == '/') --la;
	while (lb > 1 && b[lb - 1] == '/') --lb;
	return la == lb && !strncmp(a, b, la);
}

// The SourceSplit files that count as "SourceSplit installed" beside a LiveSplit, in the order looked at:
// the Linux component, then the Windows one (LiveSplitLinux maps it to the Linux component).
static const char* const kGhLsAttachSourceSplitFiles[] = {
	"Components/LiveSplit.SourceSplit.Linux.dll",
	"Components/LiveSplit.SourceSplit.dll",
	0
};
