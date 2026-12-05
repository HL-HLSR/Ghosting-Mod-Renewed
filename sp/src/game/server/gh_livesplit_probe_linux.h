#pragma once
//=============================================================================
// Is LiveSplit's SourceSplit attached to this process? The Linux half of gh_livesplit_detect.cpp; the Windows
// half is gh_livesplit_probe.h. Plain POSIX (no cbase.h), so linux/tests/livesplit_attach_tests.cpp runs this
// very code against a /proc of its own.
//
// Same answers as on Windows (gh_livesplit_detect.h):
//   NONE      - no native LiveSplit process and no live attach heartbeat;
//   RUNNING   - LiveSplit runs, but no SourceSplit of it writes the attach block (not hooked, or no SourceSplit);
//   ATTACHED  - the block holds a fresh heartbeat for this pid from a running LiveSplit (gh_livesplit_attach.h);
//   UNCHECKED - a fresh heartbeat whose writer's /proc entry cannot be read (/proc mounted hidepid).
// sourceSplitDll: Components/LiveSplit.SourceSplit*.dll beside the attached LiveSplit (beside any running one when
// none is attached), so GhLsdProbe_Gate turns "attached without SourceSplit installed" into RUNNING as on Windows.
//=============================================================================
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "gh_livesplit_detect.h"
#include "../shared/gh_livesplit_attach.h"
#if GH_LSD_SS_HASH_GATE
#include "../shared/gh_crypto.h"
#endif

#define GH_LSD_MAX_LIVESPLITS 8
#define GH_LSD_PATH 512

struct GhLsdProbe {
	bool sourceSplitDll;		// the SourceSplit file exists beside the attached (else any running) LiveSplit
	unsigned attachedPid;		// the LiveSplit whose heartbeat counted, 0 = none
	char attachedDir[GH_LSD_PATH];	// validated lsDir of the attached claim (avoids second read TOCTOU)
	char ssPath[GH_LSD_PATH];	// that SourceSplit file, "" = none
	char procRoot[64];			// "/proc"; the tests point it elsewhere ("" = "/proc")
#if GH_LSD_SS_HASH_GATE
	char ssSha256[65];			// of ssPath of an ATTACHED look; "" = no file or not read
	char ssHashedPath[GH_LSD_PATH];
	long long ssSize;
	long long ssMtime;
#endif
};

inline const char* GhLsdProbe_ProcRoot(const GhLsdProbe& p) {
	return p.procRoot[0] ? p.procRoot : "/proc";
}

inline void GhLsdProbe_Free(GhLsdProbe&) {}	// nothing held between looks (the Windows probe keeps a table)

// The whole of a small file into buf (NUL-terminated), its size, or -1.
inline int GhLsdProbe_ReadSmall(const char* path, char* buf, int size) {
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	int total = 0;
	while (total < size - 1) {
		const ssize_t n = read(fd, buf + total, (size_t)(size - 1 - total));
		if (n < 0) {
			close(fd);
			return -1;
		}
		if (n == 0)
			break;
		total += (int)n;
	}
	close(fd);
	buf[total] = 0;
	return total;
}

inline unsigned long long GhLsdProbe_NowMs() {
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)ts.tv_nsec / 1000000ULL;
}

// The first SourceSplit file beside LiveSplit's folder into found (GH_LSD_PATH bytes); false when there is none.
inline bool GhLsdProbe_FindSourceSplit(const char* lsDir, char* found) {
	found[0] = 0;
	if (!lsDir || lsDir[0] != '/')
		return false;
	for (int i = 0; kGhLsAttachSourceSplitFiles[i]; ++i) {
		char path[GH_LSD_PATH];
		const size_t len = strlen(lsDir);
		const int n = snprintf(path, sizeof(path), len && lsDir[len - 1] == '/' ? "%s%s" : "%s/%s", lsDir, kGhLsAttachSourceSplitFiles[i]);
		if (n <= 0 || n >= (int)sizeof(path))
			continue;
		struct stat st;
		if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
			memcpy(found, path, (size_t)n + 1);
			return true;
		}
	}
	return false;
}

// /proc/<pid>/cmdline into buf; its size, -1 unreadable, -2 no such process.
inline int GhLsdProbe_Cmdline(const GhLsdProbe& p, unsigned pid, char* buf, int size) {
	char path[128];
	snprintf(path, sizeof(path), "%s/%u", GhLsdProbe_ProcRoot(p), pid);
	struct stat st;
	if (stat(path, &st) != 0)
		return -2;
	snprintf(path, sizeof(path), "%s/%u/cmdline", GhLsdProbe_ProcRoot(p), pid);
	return GhLsdProbe_ReadSmall(path, buf, size);
}

// The native LiveSplit processes: their pids and, where the command line names it absolutely, their folders.
inline int GhLsdProbe_FindLiveSplits(const GhLsdProbe& p, unsigned selfPid, unsigned* pids, char (*dirs)[GH_LSD_PATH]) {
	DIR* d = opendir(GhLsdProbe_ProcRoot(p));
	if (!d)
		return 0;
	int n = 0;
	struct dirent* e;
	while ((e = readdir(d)) != NULL && n < GH_LSD_MAX_LIVESPLITS) {
		char* endp = NULL;
		const unsigned long pid = strtoul(e->d_name, &endp, 10);
		if (!pid || !endp || *endp || pid == selfPid)
			continue;
		char cmd[4096];
		const int size = GhLsdProbe_Cmdline(p, (unsigned)pid, cmd, sizeof(cmd));
		if (size > 0 && GhLsAttach_IsLiveSplitCmdline(cmd, size, dirs[n], GH_LSD_PATH))
			pids[n++] = (unsigned)pid;
	}
	closedir(d);
	return n;
}

#if GH_LSD_SS_HASH_GATE
// p.ssSha256 of p.ssPath (re-read only when the file's path, size or write time changed); "" when unreadable.
inline void GhLsdProbe_HashSourceSplit(GhLsdProbe& p) {
	struct stat st;
	if (!p.ssPath[0] || stat(p.ssPath, &st) != 0 || !S_ISREG(st.st_mode)) {
		p.ssSha256[0] = 0;
		return;
	}
	if (p.ssSha256[0] && !strcmp(p.ssPath, p.ssHashedPath) && st.st_size == p.ssSize && (long long)st.st_mtime == p.ssMtime)
		return;
	p.ssSha256[0] = 0;
	strcpy(p.ssHashedPath, p.ssPath);
	p.ssSize = st.st_size;
	p.ssMtime = (long long)st.st_mtime;
	FILE* f = fopen(p.ssPath, "rb");
	if (!f)
		return;
	GhCrypto::Sha256 sha;
	unsigned char buf[16384];
	size_t got;
	while ((got = fread(buf, 1, sizeof(buf), f)) > 0)
		sha.Update(buf, got);
	const bool ok = !ferror(f);
	fclose(f);
	if (!ok)
		return;
	unsigned char digest[32];
	sha.Final(digest);
	GhCrypto::ToHex(digest, sizeof(digest), p.ssSha256);
}
#endif

// /proc/<pid>/exe target when readable; returns >0 length, 0 if unreadable/missing (e.g. cap_sys_ptrace or fake proc).
inline int GhLsdProbe_Exe(const GhLsdProbe& p, unsigned pid, char* buf, int size) {
	if (!buf || size <= 1)
		return 0;
	buf[0] = 0;
	char path[128];
	snprintf(path, sizeof(path), "%s/%u/exe", GhLsdProbe_ProcRoot(p), pid);
	const ssize_t n = readlink(path, buf, (size_t)(size - 1));
	if (n <= 0)
		return 0;
	buf[n] = 0;
	return (int)n;
}

// Verify /proc/<pid>/exe (when readable) matches LiveSplit or dotnet and, for apphost LiveSplit, matches claimDir.
inline bool GhLsdProbe_SameRealDir(const char* a, const char* b) {
	if (GhLsAttach_SameDir(a, b))
		return true;
	if (!a || !b || !a[0] || !b[0])
		return false;
	char ra[PATH_MAX], rb[PATH_MAX];
	if (realpath(a, ra) && realpath(b, rb))
		return GhLsAttach_SameDir(ra, rb);
	return false;
}

inline bool GhLsdProbe_ExeMatchesClaim(const GhLsdProbe& p, unsigned pid, const char* claimDir) {
	char exe[GH_LSD_PATH];
	if (GhLsdProbe_Exe(p, pid, exe, sizeof(exe)) <= 0)
		return true;	// unreadable (cap_sys_ptrace) or synthetic /proc test without exe symlink
	const size_t elen = strlen(exe);
	if (elen > 10 && !strcmp(exe + elen - 10, " (deleted)"))
		return false;	// deleted binary: reject
	const char* base = GhLsAttach_Base(exe);
	if (!strcmp(base, "LiveSplit")) {
		const char* slash = strrchr(exe, '/');
		if (!slash)
			return false;
		char dir[GH_LSD_PATH];
		int len = (int)(slash - exe);
		if (len == 0) len = 1;
		if (len >= (int)sizeof(dir))
			return false;
		memcpy(dir, exe, (size_t)len);
		dir[len] = 0;
		return !claimDir || !claimDir[0] || GhLsdProbe_SameRealDir(dir, claimDir);
	}
	return !strcmp(base, "dotnet") || !strncmp(base, "dotnet-", 7);
}

// One look. block: this process's GhostingLiveSplitAttach; selfPid: this process's pid; nowMs: wall time.
inline int GhLsdProbe_RunLinux(GhLsdProbe& p, const volatile GhLiveSplitAttach* block, unsigned selfPid, unsigned long long nowMs) {
	p.sourceSplitDll = false;
	p.attachedPid = 0;
	p.attachedDir[0] = 0;
	p.ssPath[0] = 0;

	GhLiveSplitAttach claim;
	if (block && GhLsAttach_Read(block, claim) && GhLsAttach_Fresh(claim, selfPid, nowMs)
		&& (claim.flags & GH_LS_ATTACH_F_SOURCESPLIT)) {
		char cmd[4096];
		const int size = GhLsdProbe_Cmdline(p, claim.lsPid, cmd, sizeof(cmd));
		if (size == -1)
			return GH_LSD_UNCHECKED;	// the writer lives, but /proc does not show who it is
		char dir[GH_LSD_PATH];
		// The claim counts from a running LiveSplit whose command line (and /proc/<pid>/exe when readable)
		// matches LiveSplit and the folder the claim gives.
		if (size > 0 && GhLsAttach_IsLiveSplitCmdline(cmd, size, dir, sizeof(dir))
			&& (!dir[0] || GhLsdProbe_SameRealDir(dir, claim.lsDir))
			&& GhLsdProbe_ExeMatchesClaim(p, claim.lsPid, claim.lsDir)) {
			p.attachedPid = claim.lsPid;
			snprintf(p.attachedDir, sizeof(p.attachedDir), "%s", claim.lsDir);
			p.sourceSplitDll = GhLsdProbe_FindSourceSplit(claim.lsDir, p.ssPath);
#if GH_LSD_SS_HASH_GATE
			GhLsdProbe_HashSourceSplit(p);
#endif
			return GH_LSD_ATTACHED;
		}
	}
#if GH_LSD_SS_HASH_GATE
	p.ssSha256[0] = 0;	// only an attached look's hash is to be used
#endif

	unsigned pids[GH_LSD_MAX_LIVESPLITS];
	char dirs[GH_LSD_MAX_LIVESPLITS][GH_LSD_PATH];
	const int n = GhLsdProbe_FindLiveSplits(p, selfPid, pids, dirs);
	if (!n)
		return GH_LSD_NONE;
	bool unknownDir = false;
	for (int k = 0; k < n && !p.sourceSplitDll; ++k) {
		if (!dirs[k][0])
			unknownDir = true;	// started by a relative path: its folder is not known from outside
		else
			p.sourceSplitDll = GhLsdProbe_FindSourceSplit(dirs[k], p.ssPath);
	}
	// A folder that cannot be told is not "SourceSplit is not installed": say "not attached" instead.
	if (!p.sourceSplitDll && unknownDir)
		p.sourceSplitDll = true;
	return GH_LSD_RUNNING;
}

// SourceSplit only, no ASL script (owner 2026-11-29), as gh_livesplit_probe.h: attached without SourceSplit
// installed counts as running.
inline int GhLsdProbe_Gate(int status, bool sourceSplitDll) {
	return status == GH_LSD_ATTACHED && !sourceSplitDll ? GH_LSD_RUNNING : status;
}
