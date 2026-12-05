#pragma once
//=============================================================================
// Is a LiveSplit.exe attached to this process? The Win32 half of
// gh_livesplit_detect.cpp, plain Win32 (no cbase.h), so that
// tools\livesplit\livesplit_detect_tests.cpp runs this very code.
//
// SourceSplit, like every LiveSplit autosplitter, reads the game with
// ReadProcessMemory, so while it is hooked LiveSplit.exe holds a process handle
// to the game with PROCESS_VM_READ. SourceSplit is .NET and an IL assembly is
// not in the loader's module list, so that handle is the signal: the system
// handle table lists LiveSplit's handles, and each process handle with VM_READ
// is duplicated into this process and asked whose it is. LiveSplit is 64-bit and
// the game 32-bit; WOW64 hands the table over in the 32-bit layout, and this
// process's own entry in it proves the layout was read right.
//=============================================================================
#include <windows.h>
#include <tlhelp32.h>
#include "gh_livesplit_detect.h"
#if GH_LSD_SS_HASH_GATE
#include "../shared/gh_crypto.h"
#endif

#define GH_LSD_MAX_LIVESPLITS 8
#define GH_LSD_TABLE_CAP ((size_t)64 << 20)	// the system handle table rarely passes 10 MB
#define GH_LSD_DLL_PATH (MAX_PATH + 40)		// <LiveSplit folder>\Components\LiveSplit.SourceSplit.dll, in WCHARs

struct GhLsdProbe {
	void* buf;				// the system handle table, only during a look (hours in a 32-bit game)
	size_t size;			// its size; kept between looks as the next one's first try
	ULONG infoClass;		// what the last look read it with: 0x40, 0x10, 0 = neither worked
	bool sourceSplitDll;	// <LiveSplit folder>\Components\LiveSplit.SourceSplit.dll exists
#if GH_LSD_SS_HASH_GATE
	char ssSha256[65];		// the attached LiveSplit's SourceSplit dll, "" = no file or not read. Only an ATTACHED
							// look's is to be used: a look that finds no LiveSplit.exe leaves the last one's
	WCHAR ssPath[GH_LSD_DLL_PATH];	// the file ssSha256 is of, and its size and write time then
	ULONGLONG ssSize;
	FILETIME ssWritten;
#endif
};

// SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX (SystemExtendedHandleInformation, 0x40) and
// SYSTEM_HANDLE_TABLE_ENTRY_INFO (SystemHandleInformation, 0x10: 16-bit pid and handle).
struct GhLsdHandleEx { void* object; ULONG_PTR pid; ULONG_PTR handle; ULONG access; USHORT backTrace; USHORT type; ULONG attributes; ULONG reserved; };
struct GhLsdHandle { USHORT pid; USHORT backTrace; UCHAR type; UCHAR attributes; USHORT handle; void* object; ULONG access; };

inline void GhLsdProbe_Free(GhLsdProbe& p) {
	if (p.buf)
		VirtualFree(p.buf, 0, MEM_RELEASE);
	p.buf = NULL;
	p.size = 0;
}

// The handle table into p.buf, grown on STATUS_INFO_LENGTH_MISMATCH up to the cap.
inline bool GhLsdProbe_Query(GhLsdProbe& p, ULONG infoClass) {
	typedef LONG (WINAPI *QueryFn)(ULONG, void*, ULONG, ULONG*);
	QueryFn query = (QueryFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation");
	if (!query)
		return false;
	for (;;) {
		if (!p.buf) {
			if (!p.size)
				p.size = (size_t)1 << 20;
			p.buf = VirtualAlloc(NULL, p.size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
			if (!p.buf) {
				p.size = 0;
				return false;
			}
		}
		ULONG needed = 0;
		const LONG status = query(infoClass, p.buf, (ULONG)p.size, &needed);
		if (status >= 0)
			return true;
		if (status != (LONG)0xC0000004L || p.size >= GH_LSD_TABLE_CAP)	// STATUS_INFO_LENGTH_MISMATCH
			return false;
		size_t next = p.size * 2;
		if (next < (size_t)needed + needed / 4)	// it grows between the two calls
			next = (size_t)needed + needed / 4;
		if (next > GH_LSD_TABLE_CAP)
			next = GH_LSD_TABLE_CAP;
		GhLsdProbe_Free(p);
		p.size = next;
	}
}

// <the folder of the LiveSplit.exe pid>\Components\LiveSplit.SourceSplit.dll into path (GH_LSD_DLL_PATH WCHARs);
// false when the process cannot be asked for its image.
inline bool GhLsdProbe_SourceSplitPath(DWORD pid, WCHAR* path) {
	typedef BOOL (WINAPI *ImageNameFn)(HANDLE, DWORD, LPWSTR, PDWORD);	// Vista+
	ImageNameFn imageName = (ImageNameFn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "QueryFullProcessImageNameW");
	HANDLE process = imageName ? OpenProcess(0x1000 /* PROCESS_QUERY_LIMITED_INFORMATION */, FALSE, pid) : NULL;
	if (!process)
		return false;
	static const WCHAR kDll[] = L"Components\\LiveSplit.SourceSplit.dll";
	DWORD len = MAX_PATH;
	const BOOL ok = imageName(process, 0, path, &len);
	CloseHandle(process);
	if (!ok)
		return false;
	while (len > 0 && path[len - 1] != L'\\')	// keep "<folder>\"
		--len;
	for (size_t i = 0; i < sizeof(kDll) / sizeof(kDll[0]); ++i)
		path[len + i] = kDll[i];
	return true;
}

inline bool GhLsdProbe_HasSourceSplit(DWORD pid) {
	WCHAR path[GH_LSD_DLL_PATH];
	if (!GhLsdProbe_SourceSplitPath(pid, path))
		return false;
	const DWORD attributes = GetFileAttributesW(path);
	return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

#if GH_LSD_SS_HASH_GATE
// The gate's own hash: p.ssSha256 of the SourceSplit dll of the LiveSplit.exe pid ("" for pid 0, no file, a file
// that cannot be read). On the detector's thread at every look (2 s); the file itself (~350 KB, a few ms) is read
// only when its path, size or write time is not the last look's.
// shortcut: the file on disk beside the attached LiveSplit.exe, not the bytes LiveSplit loaded (a 32-bit game cannot
// see where a 64-bit LiveSplit mapped it); the run package's own look (ghosting_verify) has the same limit.
inline void GhLsdProbe_HashSourceSplit(GhLsdProbe& p, DWORD pid) {
	WCHAR path[GH_LSD_DLL_PATH];
	WIN32_FILE_ATTRIBUTE_DATA file;
	if (!pid || !GhLsdProbe_SourceSplitPath(pid, path) || !GetFileAttributesExW(path, GetFileExInfoStandard, &file)
		|| (file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
		p.ssSha256[0] = 0;
		return;
	}
	const ULONGLONG size = ((ULONGLONG)file.nFileSizeHigh << 32) | file.nFileSizeLow;
	if (p.ssSha256[0] && !lstrcmpiW(path, p.ssPath) && size == p.ssSize && !CompareFileTime(&file.ftLastWriteTime, &p.ssWritten))
		return;	// the file hashed at an earlier look
	p.ssSha256[0] = 0;
	lstrcpyW(p.ssPath, path);
	p.ssSize = size;
	p.ssWritten = file.ftLastWriteTime;
	HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
		FILE_FLAG_SEQUENTIAL_SCAN, NULL);
	if (f == INVALID_HANDLE_VALUE)
		return;
	GhCrypto::Sha256 sha;
	unsigned char buf[16384];
	DWORD got = 0;
	BOOL ok;
	while ((ok = ReadFile(f, buf, sizeof(buf), &got, NULL)) != FALSE && got)
		sha.Update(buf, got);
	CloseHandle(f);
	if (!ok)
		return;	// a read error is not a hash of the file
	unsigned char digest[32];
	sha.Final(digest);
	GhCrypto::ToHex(digest, sizeof(digest), p.ssSha256);
}
#endif

// One table layout. -1: this process's own handle is not in it, so the table is not what it seems.
// UNCHECKED: a LiveSplit handle that might be ours could be neither duplicated nor matched by address.
// *attached (optional): the LiveSplit.exe that holds our handle, when the answer is ATTACHED.
template <typename Entry>
inline int GhLsdProbe_Scan(const Entry* e, ULONG_PTR count, HANDLE selfHandle, const DWORD* livesplit, int n, DWORD* attached = NULL) {
	const DWORD self = GetCurrentProcessId();
	ULONG_PTR i = 0;
	while (i < count && !(e[i].pid == (decltype(e[i].pid))self && e[i].handle == (decltype(e[i].handle))(ULONG_PTR)selfHandle))
		++i;
	if (i == count)
		return -1;
	const UCHAR processType = (UCHAR)e[i].type;	// the Process object type, from our own handle
	void* const selfObject = e[i].object;		// zero where Windows hides kernel addresses

	HANDLE owner[GH_LSD_MAX_LIVESPLITS] = {};
	bool tried[GH_LSD_MAX_LIVESPLITS] = {};
	int status = GH_LSD_RUNNING;
	bool undecided = false;
	for (i = 0; i < count && status != GH_LSD_ATTACHED; ++i) {
		if ((UCHAR)e[i].type != processType || !(e[i].access & PROCESS_VM_READ))
			continue;
		int k = 0;
		while (k < n && e[i].pid != (decltype(e[i].pid))livesplit[k])
			++k;
		if (k == n)
			continue;
		if (!tried[k]) {
			tried[k] = true;
			owner[k] = OpenProcess(PROCESS_DUP_HANDLE, FALSE, livesplit[k]);
		}
		if (!owner[k]) {
			// LiveSplit runs elevated: no duplicate. The object addresses still tell, where Windows shows them.
			if (selfObject && e[i].object == selfObject)
				status = GH_LSD_ATTACHED;
			undecided = undecided || !selfObject;
			if (status == GH_LSD_ATTACHED && attached)
				*attached = livesplit[k];
			continue;
		}
		HANDLE dup = NULL;
		if (DuplicateHandle(owner[k], (HANDLE)(ULONG_PTR)e[i].handle, GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
			if (GetProcessId(dup) == self)
				status = GH_LSD_ATTACHED;
			CloseHandle(dup);
		}
		if (status == GH_LSD_ATTACHED && attached)
			*attached = livesplit[k];
	}
	for (int k = 0; k < n; ++k)
		if (owner[k])
			CloseHandle(owner[k]);
	return status != GH_LSD_ATTACHED && undecided ? GH_LSD_UNCHECKED : status;
}

// SourceSplit only, no ASL script (owner 2026-11-29): a LiveSplit that reads the game but has no SourceSplit
// installed counts as running, not attached - the run does not start and the text says "SourceSplit is not installed".
// shortcut: the file beside the attached LiveSplit.exe, not what its layout runs (a 32-bit game cannot see which
// autosplitter of a 64-bit LiveSplit does the reading); upgrade when SourceSplit itself can answer the game.
inline int GhLsdProbe_Gate(int status, bool sourceSplitDll) {
	return status == GH_LSD_ATTACHED && !sourceSplitDll ? GH_LSD_RUNNING : status;
}

// One look: GH_LSD_NONE, RUNNING, ATTACHED or UNCHECKED (UNKNOWN only when the process list fails).
// Never leaves a handle open or the table allocated. fromClass 1 skips class 0x40 (the test of the
// fallback), 2 both (the test of a table that cannot be read).
inline int GhLsdProbe_Run(GhLsdProbe& p, int fromClass = 0) {
	p.infoClass = 0;
	p.sourceSplitDll = false;

	DWORD livesplit[GH_LSD_MAX_LIVESPLITS];
	int n = 0;
	HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
		return GH_LSD_UNKNOWN;
	PROCESSENTRY32W entry;
	entry.dwSize = sizeof(entry);
	for (BOOL more = Process32FirstW(snapshot, &entry); more && n < GH_LSD_MAX_LIVESPLITS; more = Process32NextW(snapshot, &entry))
		if (!lstrcmpiW(entry.szExeFile, L"LiveSplit.exe"))
			livesplit[n++] = entry.th32ProcessID;
	CloseHandle(snapshot);
	if (!n)
		return GH_LSD_NONE;
	for (int k = 0; k < n && !p.sourceSplitDll; ++k)
		p.sourceSplitDll = GhLsdProbe_HasSourceSplit(livesplit[k]);

	// A handle of our own to ourselves, to find in the table.
	HANDLE selfHandle = OpenProcess(SYNCHRONIZE, FALSE, GetCurrentProcessId());
	if (!selfHandle)
		return GH_LSD_UNCHECKED;
	int status = GH_LSD_UNCHECKED;	// stays so when no table could be read or none held our own entry
	DWORD attached = 0;				// the LiveSplit.exe holding our handle
	static const ULONG kClasses[2] = { 0x40, 0x10 };	// SystemExtendedHandleInformation, SystemHandleInformation
	for (int c = fromClass; c < 2 && !p.infoClass; ++c) {
		if (!GhLsdProbe_Query(p, kClasses[c]))
			continue;
		const ULONG_PTR* header = (const ULONG_PTR*)p.buf;
		int scanned;
		if (kClasses[c] == 0x40) {
			const ULONG_PTR count = header[0];	// NumberOfHandles, Reserved, then the entries
			const size_t room = (p.size - 2 * sizeof(ULONG_PTR)) / sizeof(GhLsdHandleEx);
			scanned = GhLsdProbe_Scan((const GhLsdHandleEx*)(header + 2), count < room ? count : room, selfHandle, livesplit, n, &attached);
		} else {
			const ULONG count = *(const ULONG*)p.buf;	// NumberOfHandles, then the entries at pointer alignment
			const size_t room = (p.size - sizeof(void*)) / sizeof(GhLsdHandle);
			scanned = GhLsdProbe_Scan((const GhLsdHandle*)((const char*)p.buf + sizeof(void*)), count < room ? count : room,
				selfHandle, livesplit, n, &attached);
		}
		if (scanned >= 0) {
			p.infoClass = kClasses[c];
			status = scanned;
		}
	}
	CloseHandle(selfHandle);
	if (status == GH_LSD_ATTACHED && attached)	// the gate below asks about the attached one, not any LiveSplit.exe
		p.sourceSplitDll = GhLsdProbe_HasSourceSplit(attached);
#if GH_LSD_SS_HASH_GATE
	GhLsdProbe_HashSourceSplit(p, status == GH_LSD_ATTACHED ? attached : 0);
#endif
	const size_t size = p.size;
	GhLsdProbe_Free(p);
	p.size = size;
	return status;
}

//=============================================================================
// Under Wine (Proton) the LiveSplit attached to the game may be the native Linux one (LiveSplitLinux): it is not
// a process of this Wine prefix, so the handle table above never shows it (NONE). Its SourceSplit announces itself
// through the attach block instead (gh_livesplit_attach.h), and the host's /proc is read through Wine's Z: drive.
// Same answers as the Linux probe (gh_livesplit_probe_linux.h); plain Win32, no CRT formatting (VS2013).
//=============================================================================
#include "../shared/gh_livesplit_attach.h"

inline bool GhLsdWine_Is() {
	HMODULE ntdll = GetModuleHandleA("ntdll.dll");
	return ntdll && GetProcAddress(ntdll, "wine_get_version") != NULL;
}

// "Z:" + unixPath with '\' for '/' into out (outSize chars); false when it does not fit.
inline bool GhLsdWine_HostPath(const char* unixPath, char* out, int outSize) {
	if (!unixPath || unixPath[0] != '/' || outSize < 4)
		return false;
	int n = 0;
	out[n++] = 'Z';
	out[n++] = ':';
	for (const char* c = unixPath; *c; ++c) {
		if (n >= outSize - 1)
			return false;
		out[n++] = *c == '/' ? '\\' : *c;
	}
	out[n] = 0;
	return true;
}

// A small host file, whole, into buf (NUL-terminated): its size, -1 unreadable, -2 absent.
inline int GhLsdWine_ReadHost(const char* unixPath, char* buf, int size) {
	char path[MAX_PATH + 64];
	if (!GhLsdWine_HostPath(unixPath, path, sizeof(path)))
		return -1;
	HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		const DWORD error = GetLastError();
		return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? -2 : -1;
	}
	int total = 0;
	DWORD got = 0;
	while (total < size - 1 && ReadFile(f, buf + total, (DWORD)(size - 1 - total), &got, NULL) && got)
		total += (int)got;
	CloseHandle(f);
	buf[total] = 0;
	return total;
}

inline bool GhLsdWine_HostFileExists(const char* unixPath) {
	char path[MAX_PATH + 64];
	if (!GhLsdWine_HostPath(unixPath, path, sizeof(path)))
		return false;
	const DWORD attributes = GetFileAttributesA(path);
	return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// "/proc/<pid>/<leaf>" into out (64 chars).
inline void GhLsdWine_ProcPath(unsigned pid, const char* leaf, char* out) {
	char digits[16];
	int n = 0;
	do { digits[n++] = (char)('0' + pid % 10); pid /= 10; } while (pid && n < 15);
	int k = 0;
	const char* head = "/proc/";
	while (*head) out[k++] = *head++;
	while (n) out[k++] = digits[--n];
	if (leaf) {
		out[k++] = '/';
		while (*leaf && k < 62) out[k++] = *leaf++;
	}
	out[k] = 0;
}

// The host pid of this process (Wine pids are not the host's): the first field of /proc/self/stat.
inline unsigned GhLsdWine_HostSelfPid() {
	char stat[256];
	if (GhLsdWine_ReadHost("/proc/self/stat", stat, sizeof(stat)) <= 0)
		return 0;
	unsigned pid = 0;
	for (const char* c = stat; *c >= '0' && *c <= '9'; ++c)
		pid = pid * 10 + (unsigned)(*c - '0');
	return pid;
}

// Wall time in Unix milliseconds (the clock SourceSplit for Linux stamps the heartbeat with).
inline unsigned long long GhLsdWine_NowUnixMs() {
	FILETIME ft;
	GetSystemTimeAsFileTime(&ft);
	const unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
	return t >= 116444736000000000ULL ? (t - 116444736000000000ULL) / 10000ULL : 0;
}

// Is Components\LiveSplit.SourceSplit*.dll beside the native LiveSplit folder lsDir (a host path)?
inline bool GhLsdWine_HasSourceSplit(const char* lsDir) {
	for (int i = 0; kGhLsAttachSourceSplitFiles[i]; ++i) {
		char path[MAX_PATH + 64];
		int n = 0;
		for (const char* c = lsDir; *c && n < (int)sizeof(path) - 2; ++c)
			path[n++] = *c;
		if (n && path[n - 1] != '/')
			path[n++] = '/';
		for (const char* c = kGhLsAttachSourceSplitFiles[i]; *c && n < (int)sizeof(path) - 1; ++c)
			path[n++] = *c;
		path[n] = 0;
		if (GhLsdWine_HostFileExists(path))
			return true;
	}
	return false;
}

// Is a native LiveSplit running on the host (any /proc/<pid> whose command line is LiveSplit's)?
inline bool GhLsdWine_NativeLiveSplitRunning(unsigned selfPid) {
	WIN32_FIND_DATAA entry;
	HANDLE find = FindFirstFileA("Z:\\proc\\*", &entry);
	if (find == INVALID_HANDLE_VALUE)
		return false;
	bool found = false;
	do {
		unsigned pid = 0;
		const char* c = entry.cFileName;
		for (; *c >= '0' && *c <= '9'; ++c)
			pid = pid * 10 + (unsigned)(*c - '0');
		if (*c || !pid || pid == selfPid)
			continue;
		char path[64];
		GhLsdWine_ProcPath(pid, "cmdline", path);
		char cmd[4096];
		const int size = GhLsdWine_ReadHost(path, cmd, sizeof(cmd));
		found = size > 0 && GhLsAttach_IsLiveSplitCmdline(cmd, size);
	} while (!found && FindNextFileA(find, &entry));
	FindClose(find);
	return found;
}

// GhLsdProbe_Run, and under Wine, when no LiveSplit.exe was found, the native LiveSplit through the attach block.
inline int GhLsdProbe_RunWithAttach(GhLsdProbe& p, const volatile GhLiveSplitAttach* attach) {
	const int status = GhLsdProbe_Run(p);
	if (status != GH_LSD_NONE || !attach || !GhLsdWine_Is())
		return status;
	const unsigned self = GhLsdWine_HostSelfPid();
	if (!self)
		return status;
	GhLiveSplitAttach claim;
	if (GhLsAttach_Read(attach, claim) && GhLsAttach_Fresh(claim, self, GhLsdWine_NowUnixMs())
		&& (claim.flags & GH_LS_ATTACH_F_SOURCESPLIT)) {
		char path[64];
		GhLsdWine_ProcPath(claim.lsPid, "cmdline", path);
		char cmd[4096];
		const int size = GhLsdWine_ReadHost(path, cmd, sizeof(cmd));
		if (size == -1)
			return GH_LSD_UNCHECKED;
		char dir[MAX_PATH + 64];
		if (size > 0 && GhLsAttach_IsLiveSplitCmdline(cmd, size, dir, sizeof(dir))
			&& (!dir[0] || GhLsAttach_SameDir(dir, claim.lsDir))) {
			p.sourceSplitDll = GhLsdWine_HasSourceSplit(claim.lsDir);
#if GH_LSD_SS_HASH_GATE
			p.ssSha256[0] = 0;	// the native SourceSplit is not in the Windows build list: the gate refuses it
#endif
			return GH_LSD_ATTACHED;
		}
	}
	if (!GhLsdWine_NativeLiveSplitRunning(self))
		return GH_LSD_NONE;
	p.sourceSplitDll = true;	// a native LiveSplit's folder is not told here: say "not attached", not "not installed"
	return GH_LSD_RUNNING;
}
