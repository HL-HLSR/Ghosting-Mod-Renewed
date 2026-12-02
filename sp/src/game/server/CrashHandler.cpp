//======================================
// Thanks to tmp64 for crash handler code from his BugfixedHL-Rebased.
// https://github.com/tmp64/BugfixedHL-Rebased
// https://github.com/tmp64/BugfixedHL-Rebased/blob/master/src/game/client/engine_patches_windows.cpp#L749-L1225
//======================================

#include "cbase.h"
#ifdef WIN32
#pragma warning( disable : 4005 )
#pragma comment(lib, "Dbghelp.lib")
#pragma comment( lib, "psapi.lib" )
#include <Windows.h>
#include <DbgHelp.h>
#include <psapi.h>
#include <TlHelp32.h>
#include <intrin.h>
#include <stdlib.h>
#include <time.h>
#include "GhostEngine.h"
#include "GhostRecord.h"
#include "StackWalker.h"
#include "CrashHandler.h"
#include "filesystem.h"
#include "tier0/icommandline.h"
#include "gh_crash_text.h"
#include "gh_crash_dialog.h"
#include "gh_crash_chat_mark.h"
#include "gh_verify_api.h"
#include "gh_memory_journal.h"
#include "gh_crash_zip_writer.h"
#include "datacache/idatacache.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/idebugtextureinfo.h"

// tier0's protected_things.h renames CreateThread/WaitForSingleObject to
// *__USE_VCR_MODE, which do not exist; undo it and declare the kernel32 imports.
#ifdef CreateThread
#undef CreateThread
extern "C" __declspec(dllimport) HANDLE WINAPI CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD);
#endif
#ifdef WaitForSingleObject
#undef WaitForSingleObject
extern "C" __declspec(dllimport) DWORD WINAPI WaitForSingleObject(HANDLE, DWORD);
#endif

extern HMODULE win32DLLHandle;
extern IDataCache* datacache;	// gameinterface.cpp

//---------------------------------------------------------------
// The memory journal (gh_memory_journal.h)
//
// One sample about a second after each level is in game (not inside the
// load, so load times are untouched): process private bytes, free address
// space, the engine's data cache, the textures the material system has
// loaded and its material count. The crash log prints the ring (MEMORY
// HISTORY), the end of a run prints the totals and the part that grew most,
// and a sample with little address space left prints a console warning.
// A player's run crashed with 146 MB of 4 GB left after 4 hours (2026-11-06).
//---------------------------------------------------------------
static GhMemJournal s_MemJournal;			// static: the crash path reads it
static double s_flMemStart = 0.0;			// Plat_FloatTime when server.dll started
static IMaterialSystem* s_pMemMaterials = NULL;
static IDebugTextureInfo* s_pMemTextures = NULL;
static bool s_bMemArmed = false;			// a level began: take its sample once it is in game
static char s_cMemKind = GH_MEM_NEW_MAP;
static double s_flMemInGameSince = 0.0;		// when the armed level was first seen in game (0 = not yet)
static double s_flMemLastTakeMs = 0.0;		// what the last sample cost, for gh_memory

//---------------------------------------------------------------
// The crash archive (gh_crash_zip_writer.h): the .txt and the .dmp in one
// .zip next to them, so a player sends one file (owner, 2026-11-06). Plain
// ZIP that Windows opens by itself. Static work memory: no heap on the
// crash path, which may run with the address space used up.
//---------------------------------------------------------------
static unsigned char s_aZipArena[512 * 1024];
static unsigned char s_aZipIn[64 * 1024];
static unsigned char s_aZipOut[64 * 1024];
static GhZipEntry s_aZipEntries[2];

static bool GhZipFile_Write(void* ctx, const void* data, unsigned n)
{
	DWORD written = 0;
	return WriteFile((HANDLE)ctx, data, n, &written, NULL) && written == n;
}
static bool GhZipFile_Seek(void* ctx, unsigned pos)
{
	return SetFilePointer((HANDLE)ctx, (LONG)pos, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER;
}
static bool GhZipFile_SeekEnd(void* ctx)
{
	return SetFilePointer((HANDLE)ctx, 0, NULL, FILE_END) != INVALID_SET_FILE_POINTER;
}
static bool GhZipFile_Read(void* ctx, void* data, unsigned cap, unsigned& got)
{
	DWORD n = 0;
	if (!ReadFile((HANDLE)ctx, data, cap, &n, NULL))
		return false;
	got = n;
	return true;
}

// One crash file into the archive (its name in the archive is its file name).
static bool GhZip_AddCrashFile(GhZipIo& io, unsigned& pos, const char* pszPath, const tm& when, GhZipEntry& e)
{
	memset(&e, 0, sizeof(e));
	if (!GhZip_EntryName(pszPath, e.name, sizeof(e.name)))
		return false;
	GhZip_DosTime(when.tm_year, when.tm_mon, when.tm_mday, when.tm_hour, when.tm_min, when.tm_sec, e.dosTime, e.dosDate);
	HANDLE hIn = CreateFileA(pszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
		FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
	if (hIn == INVALID_HANDLE_VALUE)
		return false;
	GhZipSource src = { hIn, GhZipFile_Read };
	GhZipWork work = { s_aZipArena, (unsigned)sizeof(s_aZipArena), 0, s_aZipIn, s_aZipOut, (unsigned)sizeof(s_aZipIn) };
	const bool ok = GhZip_AddEntry(io, pos, src, e, work, 6);
	CloseHandle(hIn);
	return ok;
}

static ConVar gh_memory_warn_mb("gh_memory_warn_mb", "600", FCVAR_ARCHIVE,
	"A console warning after a level loads while less than this much of the game's address space (MB) is free: "
	"the game may soon run out of memory. 0 turns the warning off.");

// Process counters only: what the crash path may ask too.
static bool GhMem_ProcessCounters(unsigned& privateMB, unsigned& freeMB, unsigned& totalMB)
{
	MEMORYSTATUSEX mem;
	mem.dwLength = sizeof(mem);
	PROCESS_MEMORY_COUNTERS_EX pmc;
	memset(&pmc, 0, sizeof(pmc));
	pmc.cb = sizeof(pmc);
	if (!GlobalMemoryStatusEx(&mem) || !GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
		return false;
	privateMB = (unsigned)(pmc.PrivateUsage >> 20);
	freeMB = (unsigned)(mem.ullAvailVirtual >> 20);
	totalMB = (unsigned)(mem.ullTotalVirtual >> 20);
	return true;
}

// The size of the last allocation tier0 could not make (0 = none reported).
static unsigned GhMem_FailedAllocation()
{
	__try { return g_pMemAlloc ? (unsigned)g_pMemAlloc->MemoryAllocFailed() : 0u; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return 0u; }
}

// A full sample: main thread only (the data cache and the material system are asked).
static void GhMem_Take(GhMemSample& s, char kind)
{
	const double t0 = Plat_FloatTime();
	memset(&s, 0, sizeof(s));
	s.kind = kind;
	GhMem_SetMap(s, gpGlobals ? STRING(gpGlobals->mapname) : "");
	const double since = t0 - s_flMemStart;
	s.seconds = since > 0.0 ? (unsigned)since : 0u;
	GhMem_ProcessCounters(s.privateMB, s.freeMB, s.totalMB);
	s.cacheMB = GH_MEM_UNKNOWN;
	if (datacache)
	{
		DataCacheStatus_t status;
		memset(&status, 0, sizeof(status));
		datacache->GetStatus(&status);
		s.cacheMB = (int)(status.nBytes >> 20);
	}
	s.textureMB = GH_MEM_UNKNOWN;
	if (s_pMemTextures)
	{
		const int bytes = s_pMemTextures->GetTextureMemoryUsed(IDebugTextureInfo::MEMORY_TOTAL_LOADED);
		if (bytes > 0)
			s.textureMB = bytes >> 20;
	}
	s.materials = s_pMemMaterials ? s_pMemMaterials->GetNumMaterials() : GH_MEM_UNKNOWN;
	s_flMemLastTakeMs = (Plat_FloatTime() - t0) * 1000.0;
}

static void GhMem_AddAndWarn(char kind)
{
	GhMemSample s;
	GhMem_Take(s, kind);
	s_MemJournal.Add(s);
	if (GhMem_ShouldWarn(s, gh_memory_warn_mb.GetInt()))
	{
		char line[320];
		GhMem_WarningLine(s, line, sizeof(line));
		Warning("%s\n", line);
	}
}

// GhostRecord::endRun, once the run file is complete: the session's memory totals.
void GhMemJournal_RunEnd()
{
	GhMemSample s;
	GhMem_Take(s, GH_MEM_RUN_END);
	s_MemJournal.Add(s);
	const GhMemSample& first = *s_MemJournal.First();
	char line[320];
	for (int i = 0; i < 3; i++)
	{
		if (!GhMem_RunEndLine(i, first, s, line, sizeof(line)))
			continue;
		if (i == 2)
			Warning("%s\n", line);
		else
			Msg("%s\n", line);
	}
}

class CGhMemoryJournalSystem : public CAutoGameSystemPerFrame
{
public:
	CGhMemoryJournalSystem() : CAutoGameSystemPerFrame("GhMemoryJournal") {}
	virtual bool Init()
	{
		s_flMemStart = Plat_FloatTime();
		CreateInterfaceFn factory = Sys_GetFactory("materialsystem.dll");
		if (factory)
			s_pMemMaterials = (IMaterialSystem*)factory(MATERIAL_SYSTEM_INTERFACE_VERSION, NULL);
		// The texture counters belong to the shader API; the material system hands them out (lab 2026-11-06:
		// materialsystem.dll's own factory has no DebugTextureInfo001).
		if (s_pMemMaterials)
			s_pMemTextures = (IDebugTextureInfo*)s_pMemMaterials->QueryInterface(DEBUG_TEXTURE_INFO_VERSION);
		if (!s_pMemTextures)
		{
			CreateInterfaceFn shaderApi = Sys_GetFactory("shaderapidx9.dll");
			if (shaderApi)
				s_pMemTextures = (IDebugTextureInfo*)shaderApi(DEBUG_TEXTURE_INFO_VERSION, NULL);
		}
		return true;
	}
	virtual void LevelInitPostEntity()
	{
		// The menu's background map is no part of a session's play.
		s_bMemArmed = gpGlobals && gpGlobals->eLoadType != MapLoad_Background;
		s_cMemKind = !gpGlobals ? GH_MEM_NEW_MAP : gpGlobals->eLoadType == MapLoad_LoadGame ? GH_MEM_LOAD
			: gpGlobals->eLoadType == MapLoad_Transition ? GH_MEM_TRANSITION : GH_MEM_NEW_MAP;
		s_flMemInGameSince = 0.0;
	}
	virtual void FrameUpdatePostEntityThink()
	{
		if (!s_bMemArmed)
			return;
		if (!GhostEngine::IsClientInGame())
		{
			s_flMemInGameSince = 0.0;
			return;
		}
		const double now = Plat_FloatTime();
		if (s_flMemInGameSince == 0.0)
		{
			s_flMemInGameSince = now;
			return;
		}
		if (now - s_flMemInGameSince < 1.0)
			return;
		s_bMemArmed = false;
		GhMem_AddAndWarn(s_cMemKind);
	}
};
static CGhMemoryJournalSystem s_GhMemoryJournalSystem;

CON_COMMAND(gh_memory, "Shows the game's memory now and after each level of this session (the journal the crash log prints).")
{
	GhMemSample now;
	GhMem_Take(now, 'C');
	char line[320];
	now.seq = s_MemJournal.total + 1;
	GhMem_SampleLine(now, line, sizeof(line));
	Msg("Memory now: %s\n", line);
	const int count = s_MemJournal.Count();
	if (s_MemJournal.total > (unsigned)count)
	{
		GhMem_SampleLine(s_MemJournal.first, line, sizeof(line));
		Msg("  first: %s\n", line);
	}
	for (int i = 0; i < count; i++)
	{
		GhMem_SampleLine(s_MemJournal.At(i), line, sizeof(line));
		Msg("  %s\n", line);
	}
	if (s_MemJournal.total)
	{
		GhMem_GrowthLine(s_MemJournal.first, now, line, sizeof(line));
		Msg("Growth %s\n", line);
		GhMem_CauseLine(s_MemJournal.first, now, line, sizeof(line));
		Msg("Memory: %s.\n", line);
	}
	Msg("Warning below %d MB free (gh_memory_warn_mb). Counters: data cache %s, textures %s, materials %s; this sample took %.3f ms.\n",
		gh_memory_warn_mb.GetInt(), datacache ? "yes" : "no", s_pMemTextures ? (now.textureMB >= 0 ? "yes" : "reported 0") : "no",
		s_pMemMaterials ? "yes" : "no", s_flMemLastTakeMs);
	// Lab 2026-11-06: the shader API of the installed engine reports 0 for all loaded textures and counts only
	// what the last frame drew, which is no total; that one is shown here, never put in the journal.
	if (s_pMemTextures && now.textureMB < 0)
		Msg("Textures: the shader API does not count loaded texture memory (the last frame drew %d MB of textures).\n",
			s_pMemTextures->GetTextureMemoryUsed(IDebugTextureInfo::MEMORY_BOUND_LAST_FRAME) >> 20);
}

//---------------------------------------------------------------
// The console ring (ruling R6)
//
// tier0's spew function sees every console line: Msg / ConMsg / Warning go
// straight to it, and the engine's Con_Printf ends in Msg (console.cpp,
// Con_ColorPrint). The chain calls the previous function first and returns its
// result, then appends the text to a fixed ring - no heap per line. Writers
// spin on the lock (any thread may print); the crash path only tries it.
//---------------------------------------------------------------
static GhCrashRing s_ConsoleRing;			// 76.8 KB: static, never on a stack
static GhCrashRing s_ConsoleRingCopy;		// what the report prints (a copy taken under the lock)
static volatile LONG s_lConsoleRingLock = 0;
static SpewOutputFunc_t s_pfnPrevSpew = NULL;
static volatile LONG s_lSpewHooked = 0;		// GhCrashSpew is in tier0's chain
static volatile LONG s_lSpewPassThrough = 0;	// left in a chain it could not leave: only forwards
static volatile LONG s_lSpewInFlight = 0;		// threads inside GhCrashSpew right now
static SpewOutputFunc_t s_pfnPinnedTop = NULL;	// the function on top of ours when the DLL pinned itself
// Lab finding D15: the thread printing a chat echo right now (0 = none). What it prints between
// GhCrash_ChatEchoBegin and GhCrash_ChatEchoEnd enters the ring marked, and the report prints those
// lines as "(chat line hidden)". By thread, so another thread's line printed meanwhile stays itself.
static volatile LONG s_lChatEchoThread = 0;
// Set for good by the first chat echo of the session (D17): console.log has that line too, without a
// mark, so from then on the report never falls back to the console.log tail.
static volatile LONG s_lChatEchoShown = 0;

void GhCrash_ChatEchoBegin()
{
	InterlockedExchange(&s_lChatEchoShown, 1);
	InterlockedExchange(&s_lChatEchoThread, (LONG)GetCurrentThreadId());
}

void GhCrash_ChatEchoEnd()
{
	InterlockedExchange(&s_lChatEchoThread, 0);
}

// The same mark for client.dll's echoes of the engine's `say` chat (gh_crash_chat_mark.h, ruling E2).
class CGhCrashChatMark : public IGhCrashChatMark
{
public:
	virtual void ChatEchoBegin() { GhCrash_ChatEchoBegin(); }
	virtual void ChatEchoEnd() { GhCrash_ChatEchoEnd(); }
};
EXPOSE_SINGLE_INTERFACE(CGhCrashChatMark, IGhCrashChatMark, GH_CRASH_CHAT_MARK_INTERFACE);

// One report per process. Whichever thread gets into the handler first owns it;
// a fault inside the reporter itself, or a second thread faulting meanwhile,
// falls through to SEH (the engine's minidump / WER) instead of starting the
// report again - which used to recurse until the stack ran out and left nothing.
// Set, it also tells the console hook to only forward (the crashed thread may
// hold the ring lock) and DLLShutdown to keep server.dll loaded.
static volatile LONG s_lCrashHandlerBusy = 0;

static SpewRetval_t GhCrashSpew(SpewType_t spewType, const tchar* pMsg)
{
	InterlockedIncrement(&s_lSpewInFlight);
	SpewOutputFunc_t pfnPrev = s_pfnPrevSpew;
	const SpewRetval_t ret = pfnPrev ? pfnPrev(spewType, pMsg) : DefaultSpewFunc(spewType, pMsg);
	// During a crash report only forward: the crashed thread may hold the ring lock for good (a crash
	// inside Append), and the crash window's message loop can make other threads print.
	if (!s_lSpewPassThrough && !s_lCrashHandlerBusy && pMsg)
	{
		// Backs off like the crash path: a preempted lower-priority holder gets to run.
		const bool bChatEcho = s_lChatEchoThread != 0 && (DWORD)s_lChatEchoThread == GetCurrentThreadId();
		for (int k = 0; InterlockedCompareExchange(&s_lConsoleRingLock, 1, 0) != 0; k++)
			Sleep((k % 100) == 99 ? 1 : 0);
		s_ConsoleRing.Append(pMsg, bChatEcho);
		InterlockedExchange(&s_lConsoleRingLock, 0);
	}
	InterlockedDecrement(&s_lSpewInFlight);
	return ret;
}

// R6: nothing may ever call into an unloaded server.dll.
static void GhCrash_PinSelf()
{
	HMODULE hSelf = NULL;
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
		(LPCSTR)&GhCrashSpew, &hSelf);
}

// Spew functions as plain addresses, for GhCrash_Spew*Action (compared only, never called).
static const void* GhCrash_SpewAddr(SpewOutputFunc_t pfn)
{
	return reinterpret_cast<const void*>(pfn);
}

// DLLInit (main thread), after the engine installed its own function
// (Sys_InitGame runs before Host_Init loads this DLL).
static void GhCrash_InstallSpew()
{
	SpewOutputFunc_t pfnCurrent = GetSpewOutputFunc();
	if (s_lSpewHooked)
	{
		// A pinned server.dll initialised again: ring again only while tier0 still reaches ours;
		// the engine may have reset the chain since (SpewOutputFunc(0) in Sys_ShutdownGame).
		if (GhCrash_SpewReinitAction(GhCrash_SpewAddr(pfnCurrent), GhCrash_SpewAddr(GhCrashSpew),
				GhCrash_SpewAddr(s_pfnPinnedTop)) == GH_CRASH_SPEW_REENABLE)
		{
			InterlockedExchange(&s_lSpewPassThrough, 0);
			return;
		}
		InterlockedExchange(&s_lSpewHooked, 0);
	}
	if (pfnCurrent == GhCrashSpew)
		return;
	s_pfnPrevSpew = pfnCurrent;
	s_pfnPinnedTop = NULL;
	InterlockedExchange(&s_lSpewPassThrough, 0);
	SpewOutputFunc(GhCrashSpew);
	InterlockedExchange(&s_lSpewHooked, 1);
}

// DLLShutdown (rulings R6, C22; the rule is GhCrash_SpewShutdownAction).
// On a normal quit the engine has already set tier0 back to its default
// (Sys_ShutdownGame ends with SpewOutputFunc(0), before SV_ShutdownGameDLL
// calls DLLShutdown): nothing calls ours any more, so the hook is simply left
// out and server.dll unloads as before. While ours is still current, the
// previous function goes back. Either way a thread that entered GhCrashSpew
// just before (it may sit in the previous function, which can block) gets up
// to 100 ms to leave; if it does not, the DLL pins itself. Only an unknown
// function on top (it may call ours), or a crash report running on another
// thread, makes the DLL pin itself at once and the hook only forward.
static void GhCrash_UninstallSpew()
{
	if (!s_lSpewHooked)
		return;
	SpewOutputFunc_t pfnCurrent = GetSpewOutputFunc();
	const int action = GhCrash_SpewShutdownAction(GhCrash_SpewAddr(pfnCurrent), GhCrash_SpewAddr(GhCrashSpew),
		GhCrash_SpewAddr(s_pfnPrevSpew), GhCrash_SpewAddr(DefaultSpewFunc), s_lCrashHandlerBusy != 0);
	if (action == GH_CRASH_SPEW_PIN)
	{
		s_pfnPinnedTop = pfnCurrent;
		InterlockedExchange(&s_lSpewPassThrough, 1);
		GhCrash_PinSelf();
		return;
	}
	if (action == GH_CRASH_SPEW_RESTORE)
		SpewOutputFunc(s_pfnPrevSpew);
	InterlockedExchange(&s_lSpewHooked, 0);
	FILETIME start;
	GetSystemTimeAsFileTime(&start);
	while (s_lSpewInFlight > 0)
	{
		FILETIME now;
		GetSystemTimeAsFileTime(&now);
		ULARGE_INTEGER a, b;
		a.LowPart = start.dwLowDateTime; a.HighPart = start.dwHighDateTime;
		b.LowPart = now.dwLowDateTime; b.HighPart = now.dwHighDateTime;
		if (b.QuadPart < a.QuadPart || b.QuadPart - a.QuadPart >= 100 * 10000ULL)
			break;
		Sleep(1);
	}
	if (s_lSpewInFlight > 0)
		GhCrash_PinSelf();
}

//---------------------------------------------------------------
// The pure-call handler (ruling R5): server.dll's own CRT only. Raised, not
// returned: the vectored handler below takes GH_CRASH_PURECALL_CODE as fatal.
//---------------------------------------------------------------
static void __cdecl GhCrashPurecall()
{
	RaiseException(GH_CRASH_PURECALL_CODE, EXCEPTION_NONCONTINUABLE, 0, NULL);
}

//---------------------------------------------------------------
// Taken at DLLInit, on the main thread, so the crash path does not have to ask:
// the mod directory (else the filesystem interface), %USERPROFILE% (else
// GetEnvironmentVariable, which the brief allows into a stack buffer - the W
// form, since the A form converts through the heap), and two ntdll exports.
//---------------------------------------------------------------
typedef LONG (WINAPI* GhRtlGetVersionFn)(PRTL_OSVERSIONINFOW);
typedef LONG (WINAPI* GhNtQueryInformationThreadFn)(HANDLE, int, PVOID, ULONG, PULONG);
static DWORD s_dwMainThreadId = 0;
static char s_szModDirCache[MAX_PATH * 2] = "";
static char s_szProfileCache[GH_CRASH_PATH_MAX] = "";
static char s_szProfileUtf8Cache[GH_CRASH_PATH_MAX] = "";
static GhRtlGetVersionFn s_pfnRtlGetVersion = NULL;
static GhNtQueryInformationThreadFn s_pfnNtQueryInformationThread = NULL;

// %USERPROFILE% in the ANSI code page (the one every path in the report is in) and in UTF-8 (console
// text may carry that form), each "" when not known or too long for GhCrash_RewriteProfile.
static void GhCrash_ReadProfile(char* pszAnsi, char* pszUtf8, int nOutSize)
{
	pszAnsi[0] = 0;
	pszUtf8[0] = 0;
	wchar_t wszProfile[GH_CRASH_PATH_MAX];
	const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", wszProfile, GH_CRASH_PATH_MAX);
	if (!n || n >= GH_CRASH_PATH_MAX)
		return;
	if (!WideCharToMultiByte(CP_ACP, 0, wszProfile, -1, pszAnsi, nOutSize, NULL, NULL))
		pszAnsi[0] = 0;
	if (!WideCharToMultiByte(CP_UTF8, 0, wszProfile, -1, pszUtf8, nOutSize, NULL, NULL) ||
		Q_strlen(pszUtf8) > GH_CRASH_PATH_MAX - 2)
		pszUtf8[0] = 0;
}

//---------------------------------------------------------------
// The report's .txt: Win32 file calls through a static buffer (not the
// filesystem interface, whose locks the crashed thread may hold; no heap).
// Every line goes through GhCrash_RewriteProfile. While mem is set, lines go
// to that buffer instead (the faulting thread's call stack is walked before
// SUMMARY, which names its first frame).
//---------------------------------------------------------------
struct CCrashTxt
{
	HANDLE hFile;
	int nUsed;
	char buf[8192];
	char raw[2048];				// one formatted line
	char line[4096];			// ...with %USERPROFILE%
	char line2[4096];			// ...also for the UTF-8 form of the profile
	char profile[GH_CRASH_PATH_MAX];
	char profileUtf8[GH_CRASH_PATH_MAX];	// only when it differs from profile
	char* mem;
	int nMemCap;
	int nMemUsed;
	bool bMemCut;
};
static CCrashTxt s_Txt;

static void Txt_Flush()
{
	if (s_Txt.hFile && s_Txt.hFile != INVALID_HANDLE_VALUE && s_Txt.nUsed > 0)
	{
		DWORD dwWritten = 0;
		WriteFile(s_Txt.hFile, s_Txt.buf, (DWORD)s_Txt.nUsed, &dwWritten, NULL);
	}
	s_Txt.nUsed = 0;
}

static void Txt_Raw(const char* s, int n)
{
	if (!s || n <= 0)
		return;
	if (s_Txt.mem)
	{
		const int room = s_Txt.nMemCap - 1 - s_Txt.nMemUsed;
		if (n > room)
		{
			n = room;
			s_Txt.bMemCut = true;
		}
		if (n > 0)
		{
			memcpy(s_Txt.mem + s_Txt.nMemUsed, s, n);
			s_Txt.nMemUsed += n;
		}
		s_Txt.mem[s_Txt.nMemUsed] = 0;
		return;
	}
	if (!s_Txt.hFile || s_Txt.hFile == INVALID_HANDLE_VALUE)
		return;
	while (n > 0)
	{
		int chunk = (int)sizeof(s_Txt.buf) - s_Txt.nUsed;
		if (chunk > n)
			chunk = n;
		memcpy(s_Txt.buf + s_Txt.nUsed, s, chunk);
		s_Txt.nUsed += chunk;
		s += chunk;
		n -= chunk;
		if (s_Txt.nUsed == (int)sizeof(s_Txt.buf))
			Txt_Flush();
	}
}

// One line; never as a format (paths and console text may hold '%'). Two passes when the profile's
// UTF-8 form differs from its ANSI one (a non-ASCII user name).
static void Txt_Text(const char* s)
{
	const char* pszProfile = s_Txt.profile[0] ? s_Txt.profile : NULL;
	int n = GhCrash_RewriteProfile(s ? s : "", pszProfile, s_Txt.line, (int)sizeof(s_Txt.line));
	const char* pszOut = s_Txt.line;
	if (s_Txt.profileUtf8[0])
	{
		n = GhCrash_RewriteProfile(s_Txt.line, s_Txt.profileUtf8, s_Txt.line2, (int)sizeof(s_Txt.line2));
		pszOut = s_Txt.line2;
	}
	Txt_Raw(pszOut, n);
	Txt_Raw("\r\n", 2);
}

static void Txt_Line(PRINTF_FORMAT_STRING const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	Q_vsnprintf(s_Txt.raw, sizeof(s_Txt.raw), fmt, args);
	va_end(args);
	Txt_Text(s_Txt.raw);
}

//---------------------------------------------------------------
// The module table of the report (module+RVA everywhere), taken once per crash.
// EnumProcessModules / GetModuleInformation / GetModuleFileNameExW read the
// loader's list through ReadProcessMemory: no loader lock, no heap.
//---------------------------------------------------------------
#define GH_CRASH_MAX_MODULES 512
static HMODULE s_aModHandles[1024];
static GhCrashModule s_aMods[GH_CRASH_MAX_MODULES];
static char s_aModNames[GH_CRASH_MAX_MODULES][64];
static char s_aModPaths[GH_CRASH_MAX_MODULES][MAX_PATH];
static int s_nMods = 0;

static void GhCrash_SnapshotModules()
{
	s_nMods = 0;
	HANDLE hProcess = GetCurrentProcess();
	DWORD cbNeeded = 0;
	if (!EnumProcessModules(hProcess, s_aModHandles, sizeof(s_aModHandles), &cbNeeded))
		return;
	// cbNeeded is what the whole list WOULD need when it is longer than the array.
	int count = (int)(cbNeeded / sizeof(HMODULE));
	if (count > (int)ARRAYSIZE(s_aModHandles))
		count = (int)ARRAYSIZE(s_aModHandles);
	for (int i = 0; i < count && s_nMods < GH_CRASH_MAX_MODULES; i++)
	{
		MODULEINFO info;
		if (!GetModuleInformation(hProcess, s_aModHandles[i], &info, sizeof(info)))
			continue;
		const int k = s_nMods;
		wchar_t wszPath[MAX_PATH];
		s_aModPaths[k][0] = 0;
		const DWORD n = GetModuleFileNameExW(hProcess, s_aModHandles[i], wszPath, MAX_PATH);
		if (n && n < MAX_PATH)
		{
			wszPath[n] = 0;
			if (!WideCharToMultiByte(CP_ACP, 0, wszPath, -1, s_aModPaths[k], MAX_PATH, NULL, NULL))
				s_aModPaths[k][0] = 0;
		}
		const char* pszName = s_aModPaths[k];
		for (const char* p = s_aModPaths[k]; *p; ++p)
			if (*p == '\\' || *p == '/')
				pszName = p + 1;
		Q_strncpy(s_aModNames[k], pszName, sizeof(s_aModNames[k]));
		s_aMods[k].base = (unsigned)(size_t)info.lpBaseOfDll;
		s_aMods[k].size = (unsigned)info.SizeOfImage;
		s_aMods[k].name = s_aModNames[k];
		s_nMods = k + 1;	// only whole rows count
	}
}

// "  server.dll+0x1A2B" for an address inside a module, else "".
static const char* GhCrash_InModule(unsigned addr, char* pszOut, int nOutSize)
{
	pszOut[0] = 0;
	if (GhCrash_FindModule(s_aMods, s_nMods, addr) < 0)
		return pszOut;
	char where[128];
	GhCrash_FormatAddress(s_aMods, s_nMods, addr, where, sizeof(where));
	Q_snprintf(pszOut, nOutSize, "  %s", where);
	return pszOut;
}

// Committed and readable for all of [addr, addr + len): VirtualQuery each region.
static bool GhCrash_Readable(unsigned addr, unsigned len)
{
	const unsigned end = addr + len;
	if (end < addr)
		return false;
	unsigned p = addr;
	while (p < end)
	{
		MEMORY_BASIC_INFORMATION mbi;
		if (!VirtualQuery((LPCVOID)(size_t)p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT)
			return false;
		if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))
			return false;
		if (!(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
				PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
			return false;
		const unsigned regionEnd = (unsigned)(size_t)mbi.BaseAddress + (unsigned)mbi.RegionSize;
		if (regionEnd <= p)
			return false;
		p = regionEnd;
	}
	return true;
}

//---------------------------------------------------------------
// The report's stack walker: StackWalker with ruling R3's options as amended
// by C5 (never SymUseSymSrv; no RetrieveFileVersion - MODULES reads versions
// from the mapped images), one line per frame with module+RVA, at most a
// given number of frames per walk, and a symbol search path without network
// entries. Whether it may exist at all is decided before (PrepareStacks).
//---------------------------------------------------------------
static char s_szFaultSymbol[1024] = "";	// SUMMARY: the faulting frame's symbol
static char s_szSearchPath[4096];
static char s_szSearchLocal[4096];
static char s_szSymbol[1200];
static char s_szSource[1200];

// Without dbghelp: the EBP chain (below). Also where the walker exists but cannot walk.
static void GhCrash_RawFrames(const CONTEXT* ctx, int nMaxFrames);

class CCrashStackWalker : public StackWalker
{
public:
	CCrashStackWalker()
		: StackWalker(StackWalker::RetrieveSymbol | StackWalker::RetrieveLine | StackWalker::RetrieveModuleInfo |
			StackWalker::SymBuildPath, NULL, GetCurrentProcessId(), GetCurrentProcess())
	{
	}

	// ctx is copied by ShowCallstack (StackWalk64 changes its copy only).
	void Walk(HANDLE hThread, const CONTEXT* ctx, int nMaxFrames, bool bCaptureFirst)
	{
		m_nFrames = 0;
		m_nMaxFrames = nMaxFrames;
		m_bLimitHit = false;
		m_bCaptureFirst = bCaptureFirst;
		if (!m_modulesLoaded)
			LoadModules();
		// Last guard only: PrepareStacks creates no walker when the dbghelp in use could differ from
		// the one OnSymInit changes, so this is the system dbghelp refusing SymSetSearchPath.
		if (m_bNetworkPath)
		{
			Txt_Line("no symbols: the symbol search path has network entries (a symbol server or share) that could "
				"not be removed; frames from the EBP chain only");
			GhCrash_RawFrames(ctx, nMaxFrames);
			return;
		}
		if (!ShowCallstack(hThread, ctx, ReadMemory, this))
		{
			const DWORD dwError = GetLastError();
			Txt_Line("no symbols: dbghelp.dll could not be loaded (error %u); frames from the EBP chain only", dwError);
			GhCrash_RawFrames(ctx, nMaxFrames);
			return;
		}
		if (m_nFrames == 0)
		{
			// StackWalk64 failed on the first frame: no line came out, so the EBP chain says where it was.
			Txt_Line("no frames: the symbol walk produced none; frames from the EBP chain instead");
			GhCrash_RawFrames(ctx, nMaxFrames);
			return;
		}
		if (m_nFrames >= m_nMaxFrames)
			Txt_Line("(frame limit %d reached)", m_nMaxFrames);
	}

protected:
	// The walk ends after m_nMaxFrames frames: from then on no memory reads, so StackWalk64 fails.
	static BOOL __stdcall ReadMemory(HANDLE hProcess, DWORD64 qwBaseAddress, PVOID lpBuffer, DWORD nSize,
		LPDWORD lpNumberOfBytesRead, LPVOID pUserData)
	{
		const CCrashStackWalker* pSelf = (const CCrashStackWalker*)pUserData;
		if (lpNumberOfBytesRead)
			*lpNumberOfBytesRead = 0;
		if (pSelf && pSelf->m_bLimitHit)
			return FALSE;
		SIZE_T nRead = 0;
		const BOOL bOk = ReadProcessMemory(hProcess, (LPCVOID)(size_t)qwBaseAddress, lpBuffer, nSize, &nRead);
		if (lpNumberOfBytesRead)
			*lpNumberOfBytesRead = (DWORD)nRead;
		return bOk;
	}

	virtual void OnCallstackEntry(CallstackEntryType eType, CallstackEntry& entry) override
	{
		if (eType == lastEntry)
			return;
		if (m_nFrames >= m_nMaxFrames)
		{
			m_bLimitHit = true;
			return;
		}
		const int index = m_nFrames++;
		if (m_nFrames >= m_nMaxFrames)
			m_bLimitHit = true;

		const unsigned pc = (unsigned)entry.offset;
		char where[160];
		if (GhCrash_FindModule(s_aMods, s_nMods, pc) >= 0)
			GhCrash_FormatAddress(s_aMods, s_nMods, pc, where, sizeof(where));
		else if (entry.baseOfImage && entry.moduleName[0] && pc >= (unsigned)entry.baseOfImage)
			Q_snprintf(where, sizeof(where), "%s+0x%X", entry.moduleName, pc - (unsigned)entry.baseOfImage);
		else
			Q_strncpy(where, "(no module)", sizeof(where));

		// The name only (file:line tells overloads apart); an export of a module without its
		// PDB can be far away, so it says so.
		const char* pszName = entry.undName[0] ? entry.undName : entry.name;
		const bool bExport = entry.symTypeString && !V_strcmp(entry.symTypeString, "-exported-");
		s_szSymbol[0] = 0;
		if (pszName[0])
			Q_snprintf(s_szSymbol, sizeof(s_szSymbol), "%s+0x%X%s", pszName, (unsigned)entry.offsetFromSmybol,
				bExport ? " (nearest export - unreliable without the matching PDB)" : "");
		s_szSource[0] = 0;
		if (entry.lineFileName[0])
			Q_snprintf(s_szSource, sizeof(s_szSource), "%s:%u", entry.lineFileName, (unsigned)entry.lineNumber);

		Txt_Line("#%02d 0x%08X %s%s%s%s%s%s", index, pc, where, s_szSymbol[0] ? "  " : "", s_szSymbol,
			s_szSource[0] ? "  [" : "", s_szSource, s_szSource[0] ? "]" : "");

		if (index == 0 && m_bCaptureFirst)
		{
			if (s_szSymbol[0] && s_szSource[0])
				Q_snprintf(s_szFaultSymbol, sizeof(s_szFaultSymbol), "%s [%s]", s_szSymbol, s_szSource);
			else
				Q_strncpy(s_szFaultSymbol, s_szSymbol, sizeof(s_szFaultSymbol));
		}
	}

	virtual void OnDbgHelpErr(LPCSTR szFuncName, DWORD gle, DWORD64 addr) override
	{
		if (!szFuncName)
			return;
		// Per-frame and per-module misses are normal (no PDBs for the engine's modules); the frame
		// line shows what is known.
		if (!V_strcmp(szFuncName, "SymGetSymFromAddr64") || !V_strcmp(szFuncName, "SymGetLineFromAddr64") ||
			!V_strcmp(szFuncName, "SymGetModuleInfo64") || !V_strcmp(szFuncName, "LoadModule") ||
			!V_strcmp(szFuncName, "SymGetSearchPath"))
			return;
		if (!V_strcmp(szFuncName, "StackWalk64"))
		{
			if (!m_bLimitHit)
				Txt_Line("(end of stack at 0x%08X)", (unsigned)addr);
			return;
		}
		Txt_Line("dbghelp: %s failed, error %u, address 0x%08X", szFuncName, gle, (unsigned)addr);
	}

	// Right after SymInitialize, before any module or symbol loads. The user name is never written.
	// SymBuildPath adds _NT_SYMBOL_PATH and _NT_ALTERNATE_SYMBOL_PATH: a symbol server, share or URL
	// there would make dbghelp go to the network, so only the local part stays. That is only
	// possible through the dbghelp.dll this DLL imports; when StackWalker could load another one
	// (Debugging Tools for Windows) with such a path, PrepareStacks made no walker at all. Through
	// the same dbghelp also deferred loads (symbols only for modules a stack touches) and no prompts.
	virtual void OnSymInit(LPCSTR szSearchPath, DWORD symOptions, LPCSTR szUserName) override
	{
		Txt_Line("symbol options: 0x%08X (StackWalker's)", symOptions);
		s_szSearchPath[0] = 0;
		const bool bSameDbgHelp = SymGetSearchPath(m_hProcess, s_szSearchPath, sizeof(s_szSearchPath)) != FALSE;
		if (bSameDbgHelp)
		{
			const DWORD options = SymSetOptions(SymGetOptions() | SYMOPT_DEFERRED_LOADS | SYMOPT_NO_PROMPTS |
				SYMOPT_FAIL_CRITICAL_ERRORS);
			Txt_Line("symbol options: 0x%08X (with deferred loads and no prompts)", options);
		}
		const char* pszPath = bSameDbgHelp ? s_szSearchPath : (szSearchPath ? szSearchPath : "");
		int network = 0;
		GhCrash_LocalSearchPath(pszPath, s_szSearchLocal, sizeof(s_szSearchLocal), &network);
		m_bNetworkPath = false;
		if (network > 0)
		{
			m_bNetworkPath = !(bSameDbgHelp && SymSetSearchPath(m_hProcess, s_szSearchLocal) &&
				SymGetSearchPath(m_hProcess, s_szSearchPath, sizeof(s_szSearchPath)) &&
				!V_strcmp(s_szSearchPath, s_szSearchLocal));
			Txt_Line("symbol search path: %d network entries %s", network, m_bNetworkPath ? "could not be removed" : "removed");
		}
		Txt_Line("symbol search path: %s", s_szSearchLocal);
	}

	virtual void OnLoadModule(LPCSTR img, LPCSTR mod, DWORD64 baseAddr, DWORD size, DWORD result,
		LPCSTR symType, LPCSTR pdbName, ULONGLONG fileVersion) override
	{
	}

	virtual void OnOutput(LPCSTR szText) override
	{
		// Only StackWalker's own defaults print through here; all of them are overridden above.
		if (!szText)
			return;
		char text[1024];
		Q_strncpy(text, szText, sizeof(text));
		int n = Q_strlen(text);
		while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r'))
			text[--n] = 0;
		Txt_Text(text);
	}

private:
	int m_nFrames = 0;
	int m_nMaxFrames = 0;
	bool m_bLimitHit = false;
	bool m_bCaptureFirst = false;
	bool m_bNetworkPath = false;
};

// One walker per crash, constructed in static storage (no destructor runs: the
// process is dying, and its FreeLibrary would take the loader lock).
static __declspec(align(16)) unsigned char s_aWalkerMem[sizeof(CCrashStackWalker)];
static CCrashStackWalker* s_pWalker = NULL;
static DWORD s_dwWalkerError = 0;

static __declspec(noinline) void GhCrash_CreateWalker()
{
	s_pWalker = new (s_aWalkerMem) CCrashStackWalker();
}

// The faulting thread's call stack: walked before SUMMARY into this buffer.
static char s_aFaultStack[64 * 1024];
static int s_nFaultStackLen = 0;
static bool s_bFaultStackCut = false;
static DWORD s_dwFaultStackError = 0;

#define GH_CRASH_FAULT_FRAMES 128
#define GH_CRASH_MAX_THREADS 32
#define GH_CRASH_THREAD_FRAMES 48

struct CCrashThread
{
	DWORD id;
	HANDLE h;
	bool bHasContext;
	DWORD dwError;
	CONTEXT ctx;
};
static CCrashThread s_aThreads[GH_CRASH_MAX_THREADS];

// The last lines of the console, printed in LAST CONSOLE OUTPUT.
static char s_aLogTail[64 * 1024 + 1];
static const ConCommandBase* s_aGhVars[512];
static char s_szVerdict[1024];
static char s_szMasked[4096];		// a console line / the command line without addresses and accounts
static char s_szWalkSkip[320];		// why PrepareStacks made no walker, or ""

// The network entries (GhCrash_LocalSearchPath's count) of one of the environment's symbol paths,
// read into a stack buffer; 1 when it is too long to check.
static int GhCrash_EnvNetworkEntries(const wchar_t* pwszName)
{
	wchar_t wszValue[1024];
	const DWORD n = GetEnvironmentVariableW(pwszName, wszValue, 1024);
	if (!n)
		return 0;
	if (n >= 1024 || !WideCharToMultiByte(CP_ACP, 0, wszValue, -1, s_szSearchPath, sizeof(s_szSearchPath), NULL, NULL))
		return 1;
	int network = 0;
	GhCrash_LocalSearchPath(s_szSearchPath, s_szSearchLocal, sizeof(s_szSearchLocal), &network);
	return network;
}

// A Debugging Tools for Windows dbghelp.dll where StackWalker looks first (StackWalker.cpp:301-340,
// x86): it would load that one, not the one this DLL imports, and it comes with symsrv - downloads.
// The ".local" exception StackWalker also checks is ignored: that errs towards no walker.
static bool GhCrash_DebuggingToolsDbgHelp()
{
	wchar_t wszDir[MAX_PATH];
	const DWORD n = GetEnvironmentVariableW(L"ProgramFiles", wszDir, MAX_PATH);
	if (!n)
		return false;		// StackWalker does not probe either
	if (n >= MAX_PATH)
		return true;		// too long to check here; StackWalker's buffer is longer
	static const wchar_t* const s_apwszTails[] = {
		L"\\Debugging Tools for Windows (x86)\\dbghelp.dll", L"\\Debugging Tools for Windows\\dbghelp.dll",
	};
	for (int k = 0; k < (int)ARRAYSIZE(s_apwszTails); k++)
	{
		wchar_t wszPath[MAX_PATH + 64];
		int used = 0;
		for (const wchar_t* p = wszDir; *p && used < MAX_PATH; ++p)
			wszPath[used++] = *p;
		for (const wchar_t* p = s_apwszTails[k]; *p && used < MAX_PATH + 63; ++p)
			wszPath[used++] = *p;
		wszPath[used] = 0;
		if (GetFileAttributesW(wszPath) != INVALID_FILE_ATTRIBUTES)
			return true;
	}
	return false;
}

// GhCrash_FrameWalk's reader: VirtualQuery first, the read itself under __try.
static bool GhCrash_ReadDword(void* pCtx, unsigned addr, unsigned& value)
{
	if (!GhCrash_Readable(addr, 4))
		return false;
	__try
	{
		value = *(const volatile unsigned*)(size_t)addr;
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		return false;
	}
}

// Without dbghelp: the EBP chain, module+RVA per frame, no names. Code built without frame pointers
// ends the chain early (or skips its frames).
static void GhCrash_RawFrames(const CONTEXT* ctx, int nMaxFrames)
{
	static unsigned s_aFrames[GH_CRASH_FAULT_FRAMES];
	if (nMaxFrames > GH_CRASH_FAULT_FRAMES)
		nMaxFrames = GH_CRASH_FAULT_FRAMES;
	const int n = GhCrash_FrameWalk(ctx->Eip, ctx->Ebp, GhCrash_ReadDword, NULL, s_aFrames, nMaxFrames);
	char where[160];
	for (int k = 0; k < n; k++)
	{
		// Outside every module the address is not printed twice: "(no module)", as the dbghelp lines say.
		if (GhCrash_FindModule(s_aMods, s_nMods, s_aFrames[k]) >= 0)
			GhCrash_FormatAddress(s_aMods, s_nMods, s_aFrames[k], where, sizeof(where));
		else
			Q_strncpy(where, "(no module)", sizeof(where));
		Txt_Line("#%02d 0x%08X %s", k, s_aFrames[k], where);
	}
	Txt_Line("(EBP chain, %d frames%s)", n, n >= nMaxFrames ? ", frame limit reached" : "");
}

//---------------------------------------------------------------
// Vectored Exceptions Handler
//---------------------------------------------------------------
static LONG NTAPI CrashHandlerCaller(PEXCEPTION_POINTERS pExceptionInfo);
static DWORD WINAPI CrashReporterProc(LPVOID pParam);

// (s_lCrashHandlerBusy, one report per process, is defined with the console hook above.)

class CWindowsCrashHandler
{
public:
	void OnDLLAttach()
	{
		if (!m_hHandler)
		{
			m_hHandler = AddVectoredExceptionHandler(TRUE, CrashHandlerCaller);
		}
	}

	void OnDLLDetach()
	{
		m_bIsDetaching = true;

		PVOID hHandler = InterlockedExchangePointer(&m_hHandler, NULL);
		if (hHandler)
			RemoveVectoredExceptionHandler(hHandler);
	}

	//-----------------------------------------------------------------------
	// Stack overflow reporter.
	//
	// STATUS_STACK_OVERFLOW leaves the faulting thread a few KB past its guard
	// page, and the report needs far more than that (4 KB module arrays, the
	// StackWalker's frame records, dbghelp itself) - so building it there
	// faulted again with no guard page left and the process vanished. This
	// thread, created up front with a stack of its own, writes the report
	// while the faulting thread only signals and waits.
	//
	// Stack overflows only. Every other crash is still reported on the faulting
	// thread: that thread may hold the heap or loader lock (heap corruption is
	// the classic case), and a second thread waiting on that lock would turn a
	// crash into a hang.
	//
	// Started at DLLInit (CCrashReporterSystem below), outside the loader lock;
	// a thread created in DllMain could not run before DllMain returned.
	//-----------------------------------------------------------------------
	void StartReporter()
	{
		if (m_hReporter)
			return;

		m_hReqEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
		m_hWrittenEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
		m_hDoneEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
		m_bReporterQuit = false;
		m_pPending = NULL;

		DWORD dwTid = 0;
		if (m_hReqEvent && m_hWrittenEvent && m_hDoneEvent)
		{
			// Reserved, not committed: the stack only costs memory if a report runs.
			m_hReporter = CreateThread(NULL, 512 * 1024, CrashReporterProc, NULL,
				STACK_SIZE_PARAM_IS_A_RESERVATION, &dwTid);
		}
		m_dwReporterTid = dwTid;

		if (!m_hReporter)
			CloseReporterHandles();
	}

	void StopReporter()
	{
		if (!m_hReporter)
			return;

		m_bReporterReady = false;	// nothing may hand it a report from here on
		m_bReporterQuit = true;
		SetEvent(m_hReqEvent);

		// It is only ever waiting for a request, so it leaves at once. If it does
		// not, the handles are left alone rather than closed under a live thread.
		if (WaitForSingleObject(m_hReporter, 2000) == WAIT_OBJECT_0)
		{
			CloseHandle(m_hReporter);
			m_hReporter = NULL;
			CloseReporterHandles();
		}
	}

	// DLLInit, main thread: what the crash path would rather not ask for.
	void CacheForCrash()
	{
		s_dwMainThreadId = GetCurrentThreadId();
		if (!GetModDirectoryFromEngine(s_szModDirCache, sizeof(s_szModDirCache)))
			GetModDirectoryFromModule(s_szModDirCache, sizeof(s_szModDirCache));
		GhCrash_ReadProfile(s_szProfileCache, s_szProfileUtf8Cache, sizeof(s_szProfileCache));
		HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
		if (hNtdll)
		{
			s_pfnRtlGetVersion = (GhRtlGetVersionFn)GetProcAddress(hNtdll, "RtlGetVersion");
			s_pfnNtQueryInformationThread = (GhNtQueryInformationThreadFn)GetProcAddress(hNtdll, "NtQueryInformationThread");
		}
	}

	void ReporterMain()
	{
		if (!m_bReporterQuit)
			m_bReporterReady = true;
		WaitForSingleObject(m_hReqEvent, INFINITE);
		if (m_bReporterQuit || !m_pPending)
			return;

		WriteReport(m_pPending, m_dwFaultTid);
		SetEvent(m_hWrittenEvent);

		__try { ShowCrashDialog(m_pPending); } __except (EXCEPTION_EXECUTE_HANDLER) {}
		SetEvent(m_hDoneEvent);
	}

	LONG VectoredExceptionsHandler(PEXCEPTION_POINTERS pExceptionInfo)
	{
		DWORD exceptionCode = pExceptionInfo->ExceptionRecord->ExceptionCode;
		//DWORD exceptionAddress = (long)pExceptionInfo->ExceptionRecord->ExceptionAddress;

		if (exceptionCode == 0xE06D7363u) // SEH
			return EXCEPTION_CONTINUE_SEARCH;

		// We will handle all fatal unexpected exceptions, like STATUS_ACCESS_VIOLATION
		// But skip DLL Not Found exception, which happen on old non-steam when steam is running
		// Also skip while detach is in process, cos we can't write files (not sure about message boxes, but anyway...)
		// server.dll's own pure-call code (ruling R5) is fatal too.
		const bool bFatal = ((exceptionCode & 0xF0000000L) == 0xC0000000L && exceptionCode != 0xC0000139) ||
			exceptionCode == GH_CRASH_PURECALL_CODE;
		if (bFatal && !m_bIsDetaching)
		{
			if (InterlockedCompareExchange(&s_lCrashHandlerBusy, 1, 0) != 0)
				return EXCEPTION_CONTINUE_SEARCH;

			// Application will die anyway, so futher exceptions are not interesting to us.
			// Unregistered FIRST, so a fault inside the reporter goes to the __except
			// blocks below instead of back into this handler.
			PVOID hHandler = InterlockedExchangePointer(&m_hHandler, NULL);
			if (hHandler)
				RemoveVectoredExceptionHandler(hHandler);

			if (exceptionCode == STATUS_STACK_OVERFLOW)
			{
				// No stack left to report on: hand it to the reporter thread, or
				// leave it to SEH when there is none. The CONTEXT and EXCEPTION_RECORD
				// stay valid on this thread's stack for as long as it waits here.
				if (m_hReporter && m_bReporterReady && GetCurrentThreadId() != m_dwReporterTid)
				{
					m_dwFaultTid = GetCurrentThreadId();
					m_pPending = pExceptionInfo;
					SetEvent(m_hReqEvent);

					// Bounded while files are written, in case the dead thread holds
					// a lock the reporter needs; unbounded once the dialog is up.
					if (WaitForSingleObject(m_hWrittenEvent, 60000) == WAIT_OBJECT_0)
						WaitForSingleObject(m_hDoneEvent, INFINITE);
				}
				return EXCEPTION_CONTINUE_SEARCH;
			}

			ReportOnThisThread(pExceptionInfo);
		}

		return EXCEPTION_CONTINUE_SEARCH;
	}

	// Out of line, as is ShowCrashDialog: inlined into the handler above, their
	// locals would widen its frame, which is allocated on entry - so also on an
	// overflowed stack, before the handoff branch, where there is no room for it.
	__declspec(noinline) void ReportOnThisThread(PEXCEPTION_POINTERS pExceptionInfo)
	{
		WriteReport(pExceptionInfo, GetCurrentThreadId());
		__try { ShowCrashDialog(pExceptionInfo); } __except (EXCEPTION_EXECUTE_HANDLER) {}
	}

	// Each step on its own: a corrupt heap or a half-initialised DLL can make
	// any of them fault, and that must not cost the steps after it.
	void WriteReport(PEXCEPTION_POINTERS pExceptionInfo, DWORD dwFaultTid)
	{
		m_szTxtPath[0] = 0;
		m_szDmpPath[0] = 0;
		m_szZipPath[0] = 0;
		m_szHeadline[0] = 0;
		m_ullDumpSize = 0;
		m_dwDumpError = 0;
		m_nDumpAttempts = 0;
		m_dwDumpFullError = 0;
		m_dwDumpNormalError = 0;

		time_t timestamp = time(nullptr);
		m_tCrashTime = timestamp;
		localtime_s(&m_CrashTime, &timestamp);
		strftime(m_szCrashFileName, sizeof(m_szCrashFileName), "crash-%Y-%m-%d-%H-%M-%S", &m_CrashTime);
		// The process id too: two games (-multirun) crashing in the same second would share a name.
		const int nStamp = Q_strlen(m_szCrashFileName);
		Q_snprintf(m_szCrashFileName + nStamp, sizeof(m_szCrashFileName) - nStamp, "-%u", (unsigned)GetCurrentProcessId());

		__try { GhCrash_SnapshotModules(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { BuildHeadline(pExceptionInfo); } __except (EXCEPTION_EXECUTE_HANDLER) {}
		if (!m_szHeadline[0])
			Q_strncpy(m_szHeadline, "UNKNOWN_EXCEPTION", sizeof(m_szHeadline));

		// Minidump first: the most valuable of the two, and it does not need the
		// filesystem interface.
		__try { CreateMiniDump(pExceptionInfo, dwFaultTid); } __except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { CreateCrashReport(pExceptionInfo, dwFaultTid); } __except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { Txt_Flush(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
		if (s_Txt.hFile && s_Txt.hFile != INVALID_HANDLE_VALUE)
		{
			CloseHandle(s_Txt.hFile);
			s_Txt.hFile = NULL;
		}
		// Both files are closed: the one archive a player sends.
		__try { CreateCrashZip(); } __except (EXCEPTION_EXECUTE_HANDLER) { m_szZipPath[0] = 0; }
	}

	// The .txt and the .dmp (each when written) in one .zip next to the .txt (else next to the .dmp). Any
	// failure leaves no .zip; the two files stay as they are either way.
	void CreateCrashZip()
	{
		m_szZipPath[0] = 0;
		char path[MAX_PATH * 2];
		if (!GhZip_ArchivePath(m_szTxtPath[0] ? m_szTxtPath : m_szDmpPath, path, sizeof(path)))
			return;
		HANDLE hZip = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (hZip == INVALID_HANDLE_VALUE)
			return;
		bool ok = false;
		__try { ok = WriteCrashZip(hZip); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
		CloseHandle(hZip);
		if (ok)
			Q_strncpy(m_szZipPath, path, sizeof(m_szZipPath));
		else
			DeleteFileA(path);	// a half-written archive is no archive
	}

	bool WriteCrashZip(HANDLE hZip)
	{
		GhZipIo io = { hZip, GhZipFile_Write, GhZipFile_Seek, GhZipFile_SeekEnd };
		unsigned pos = 0;
		int n = 0;
		const char* apszFiles[2] = { m_szTxtPath, m_szDmpPath };
		for (int k = 0; k < 2; k++)
		{
			if (!apszFiles[k][0])
				continue;
			if (!GhZip_AddCrashFile(io, pos, apszFiles[k], m_CrashTime, s_aZipEntries[n]))
				return false;
			n++;
		}
		return GhZip_Finish(io, pos, s_aZipEntries, n);
	}

	// "EXCEPTION_ACCESS_VIOLATION in server.dll+0x1A2B3C": the dialog's line and SUMMARY's crash line.
	void BuildHeadline(PEXCEPTION_POINTERS pExceptionInfo)
	{
		const EXCEPTION_RECORD* pRecord = pExceptionInfo->ExceptionRecord;
		char where[128];
		GhCrash_FormatAddress(s_aMods, s_nMods, (unsigned)(size_t)pRecord->ExceptionAddress, where, sizeof(where));
		GhCrash_HeadlineLine(GhCrash_ExceptionName(pRecord->ExceptionCode), where, m_szHeadline, sizeof(m_szHeadline));
	}

	// The folder of both files: the mod directory taken at DLLInit (GetModDirectoryFromEngine), else -
	// a crash before DLLInit - the folder above server.dll's own bin\.
	bool GetReportDirectory(char* pszOut, int nOutSize)
	{
		if (s_szModDirCache[0])
		{
			Q_strncpy(pszOut, s_szModDirCache, nOutSize);
			return true;
		}
		return GetModDirectoryFromModule(pszOut, nOutSize);
	}

	//-----------------------------------------------------------------------
	// The text report: 13 sections "== NAME ==" in GhCrash_Section order, each
	// in its own __try. Plain Win32 file calls; the file goes next to the dump.
	// No .txt without the mod directory (a crash before DLLInit): the dump
	// still falls back to the working directory.
	//-----------------------------------------------------------------------
	void CreateCrashReport(PEXCEPTION_POINTERS pExceptionInfo, DWORD dwFaultTid)
	{
		char dir[MAX_PATH * 2];
		if (!GetReportDirectory(dir, sizeof(dir)))
			return;
		char path[MAX_PATH * 2];
		Q_snprintf(path, sizeof(path), "%s%cghosting_%s.txt", dir, CORRECT_PATH_SEPARATOR, m_szCrashFileName);

		s_Txt.hFile = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (s_Txt.hFile == INVALID_HANDLE_VALUE)
		{
			s_Txt.hFile = NULL;
			return;
		}
		Q_strncpy(m_szTxtPath, path, sizeof(m_szTxtPath));
		s_Txt.nUsed = 0;
		s_Txt.mem = NULL;

		// %USERPROFILE%'s real value: the one taken at DLLInit, else read now into a stack buffer.
		Q_strncpy(s_Txt.profile, s_szProfileCache, sizeof(s_Txt.profile));
		Q_strncpy(s_Txt.profileUtf8, s_szProfileUtf8Cache, sizeof(s_Txt.profileUtf8));
		if (!s_Txt.profile[0])
		{
			__try { GhCrash_ReadProfile(s_Txt.profile, s_Txt.profileUtf8, sizeof(s_Txt.profile)); }
			__except (EXCEPTION_EXECUTE_HANDLER) { s_Txt.profile[0] = 0; s_Txt.profileUtf8[0] = 0; }
		}
		if (!V_strcmp(s_Txt.profileUtf8, s_Txt.profile))
			s_Txt.profileUtf8[0] = 0;	// an ASCII name: one pass does it

		PrepareStacks(pExceptionInfo);

		for (int i = 0; i < GH_CRASH_SECTION_COUNT; i++)
		{
			Txt_Line("== %s ==", GhCrash_Section(i));
			__try
			{
				WriteSection(i, pExceptionInfo, dwFaultTid);
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				s_Txt.mem = NULL;
				Txt_Line("section failed: exception 0x%08X", GetExceptionCode());
			}
			Txt_Raw("\r\n", 2);
			Txt_Flush();	// on disk section by section: a later fault keeps what was written
		}
	}

	// The walker, and the faulting thread's stack walked into s_aFaultStack.
	void PrepareStacks(PEXCEPTION_POINTERS pExceptionInfo)
	{
		s_szFaultSymbol[0] = 0;
		s_nFaultStackLen = 0;
		s_aFaultStack[0] = 0;
		s_bFaultStackCut = false;
		s_dwFaultStackError = 0;
		s_dwWalkerError = 0;
		s_szWalkSkip[0] = 0;

		// No network from the crash path: decided before any dbghelp work, because StackWalker's
		// LoadModules looks up every module's symbols with the search path it was given. Only when
		// the environment's symbol paths hold a symbol server, share or URL AND StackWalker could
		// load a dbghelp other than the one OnSymInit can correct, there is no walker at all.
		int network = 0;
		__try { network = GhCrash_EnvNetworkEntries(L"_NT_SYMBOL_PATH") + GhCrash_EnvNetworkEntries(L"_NT_ALTERNATE_SYMBOL_PATH"); }
		__except (EXCEPTION_EXECUTE_HANDLER) { network = 1; }
		if (network > 0)
		{
			bool bOtherDbgHelp = true;
			__try { bOtherDbgHelp = GhCrash_DebuggingToolsDbgHelp(); } __except (EXCEPTION_EXECUTE_HANDLER) { bOtherDbgHelp = true; }
			if (bOtherDbgHelp)
			{
				Q_snprintf(s_szWalkSkip, sizeof(s_szWalkSkip), "no symbols: _NT_SYMBOL_PATH / _NT_ALTERNATE_SYMBOL_PATH "
					"hold %d network entries and a Debugging Tools for Windows dbghelp.dll (it downloads symbols) "
					"may be loaded instead of the system one; frames from the EBP chain only", network);
				return;
			}
		}

		__try { GhCrash_CreateWalker(); } __except (EXCEPTION_EXECUTE_HANDLER) { s_pWalker = NULL; s_dwWalkerError = GetExceptionCode(); }
		if (!s_pWalker)
			return;

		s_Txt.mem = s_aFaultStack;
		s_Txt.nMemCap = (int)sizeof(s_aFaultStack);
		s_Txt.nMemUsed = 0;
		s_Txt.bMemCut = false;
		// Walks the context it is given, reading memory through its own callback,
		// so the thread handle is only a token - which is why this also works from
		// the reporter thread for a stack overflow on another thread.
		__try { s_pWalker->Walk(GetCurrentThread(), pExceptionInfo->ContextRecord, GH_CRASH_FAULT_FRAMES, true); }
		__except (EXCEPTION_EXECUTE_HANDLER) { s_dwFaultStackError = GetExceptionCode(); }
		s_nFaultStackLen = s_Txt.nMemUsed;
		s_bFaultStackCut = s_Txt.bMemCut;
		s_Txt.mem = NULL;
	}

	void WriteSection(int i, PEXCEPTION_POINTERS pExceptionInfo, DWORD dwFaultTid)
	{
		switch (i)
		{
		case 0: SectionSummary(pExceptionInfo, dwFaultTid); break;
		case 1: SectionException(pExceptionInfo); break;
		case 2: SectionRegisters(pExceptionInfo->ContextRecord); break;
		case 3: SectionCode(pExceptionInfo->ContextRecord); break;
		case 4: SectionStackMemory(pExceptionInfo->ContextRecord); break;
		case 5: SectionCallStack(dwFaultTid, pExceptionInfo->ContextRecord); break;
		case 6: SectionOtherThreads(dwFaultTid); break;
		case 7: SectionGame(); break;
		case 8: SectionConsole(); break;
		case 9: SectionSystem(); break;
		case 10: SectionMemoryHistory(); break;
		case 11: SectionModules(pExceptionInfo); break;
		case 12: SectionBuild(); break;
		case 13: SectionFiles(); break;
		}
	}

	const char* ThreadRole(DWORD tid)
	{
		if (!s_dwMainThreadId)
			return " (main thread not known: the crash came before DLLInit)";
		return tid == s_dwMainThreadId ? " (the main thread)" : " (not the main thread)";
	}

	void SectionSummary(PEXCEPTION_POINTERS pExceptionInfo, DWORD dwFaultTid)
	{
		const EXCEPTION_RECORD* pRecord = pExceptionInfo->ExceptionRecord;
		const DWORD code = pRecord->ExceptionCode;
		const unsigned addr = (unsigned)(size_t)pRecord->ExceptionAddress;
		Txt_Line("log format: 1");
		// The files first: these lines read nothing of the engine's, so a fault in what follows
		// (gpGlobals, the cvar list) still leaves where the files are (C22 M4).
		Txt_Line("log file: %s", m_szTxtPath);
		DumpLine("dump file");
		char flags[160];
		GhCrash_DumpFlagsLine(m_nDumpAttempts, m_szDmpPath[0] != 0, m_dwDumpFullError, m_dwDumpNormalError,
			flags, sizeof(flags));
		Txt_Line("%s", flags);
		Txt_Line("program: Ghosting Mod Renewed");
		Txt_Line("crash: %s", m_szHeadline);
		Txt_Line("exception: %s (0x%08X)", GhCrash_ExceptionName(code), code);
		char text[256];
		if ((code == STATUS_ACCESS_VIOLATION || code == STATUS_IN_PAGE_ERROR) && pRecord->NumberParameters >= 2)
		{
			GhCrash_DescribeAccess((unsigned)pRecord->ExceptionInformation[0], (unsigned)pRecord->ExceptionInformation[1],
				text, sizeof(text));
			if (code == STATUS_IN_PAGE_ERROR && pRecord->NumberParameters >= 3)
				Txt_Line("access: %s, status 0x%08X", text, (unsigned)pRecord->ExceptionInformation[2]);
			else
				Txt_Line("access: %s", text);
		}
		Txt_Line("address: 0x%08X", addr);
		const int m = GhCrash_FindModule(s_aMods, s_nMods, addr);
		if (m >= 0)
		{
			Txt_Line("module: %s", s_aMods[m].name);
			Txt_Line("offset: 0x%X", addr - s_aMods[m].base);
		}
		else
		{
			Txt_Line("module: none (the address is in no loaded module)");
		}
		Txt_Line("symbol: %s", s_szFaultSymbol[0] ? s_szFaultSymbol : "not known");
		Txt_Line("thread: %u%s", dwFaultTid, ThreadRole(dwFaultTid));
		if (GetCurrentThreadId() != dwFaultTid)
			Txt_Line("reported by: thread %u (the stack overflow reporter)", GetCurrentThreadId());
		Txt_Line("map: %s", (gpGlobals && STRING(gpGlobals->mapname)[0]) ? STRING(gpGlobals->mapname) : "none");
		Txt_Line("client in game: %s", GhostEngine::IsClientInGame() ? "yes" : "no (loading, changing level or in the menu)");
		Txt_Line("load phase: not tracked by the mod");
		{
			unsigned privateMB = 0, freeMB = 0, totalMB = 0;
			char memLine[256];
			if (GhMem_ProcessCounters(privateMB, freeMB, totalMB))
			{
				GhMem_CrashSummaryLine(freeMB, totalMB, privateMB, GhMem_FailedAllocation(), memLine, sizeof(memLine));
				Txt_Line("%s", memLine);
			}
			else
			{
				Txt_Line("memory: not known");
			}
		}
		char when[64];
		strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &m_CrashTime);
		Txt_Line("local time: %s", when);
		tm utc;
		time_t t = m_tCrashTime;
		if (gmtime_s(&utc, &t) == 0)
		{
			strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &utc);
			Txt_Line("utc time: %s", when);
		}
	}

	void DumpLine(const char* pszKey)
	{
		if (m_szDmpPath[0])
			Txt_Line("%s: %s (%llu bytes)", pszKey, m_szDmpPath, (unsigned long long)m_ullDumpSize);
		else
			Txt_Line("%s: not written (error 0x%08X)", pszKey, m_dwDumpError);
	}

	void SectionException(PEXCEPTION_POINTERS pExceptionInfo)
	{
		const EXCEPTION_RECORD* pRecord = pExceptionInfo->ExceptionRecord;
		const DWORD code = pRecord->ExceptionCode;
		char where[160];
		Txt_Line("code: 0x%08X %s", code, GhCrash_ExceptionName(code));
		Txt_Line("flags: 0x%08X%s", pRecord->ExceptionFlags,
			(pRecord->ExceptionFlags & EXCEPTION_NONCONTINUABLE) ? " (non-continuable)" : "");
		Txt_Line("address: 0x%08X%s", (unsigned)(size_t)pRecord->ExceptionAddress,
			GhCrash_InModule((unsigned)(size_t)pRecord->ExceptionAddress, where, sizeof(where)));
		DWORD count = pRecord->NumberParameters;
		Txt_Line("parameters: %u", count);
		if (count > EXCEPTION_MAXIMUM_PARAMETERS)
			count = EXCEPTION_MAXIMUM_PARAMETERS;
		const bool bAccess = code == STATUS_ACCESS_VIOLATION || code == STATUS_IN_PAGE_ERROR;
		for (DWORD k = 0; k < count; k++)
		{
			const unsigned value = (unsigned)pRecord->ExceptionInformation[k];
			const char* pszMeaning = "";
			if (bAccess && k == 0)
				pszMeaning = " (access kind: 0 read, 1 write, 8 execute)";
			else if (bAccess && k == 1)
				pszMeaning = " (address)";
			else if (code == STATUS_IN_PAGE_ERROR && k == 2)
				pszMeaning = " (NTSTATUS of the failed page read)";
			Txt_Line("parameter %u: 0x%08X%s", k, value, pszMeaning);
		}
		if (bAccess && pRecord->NumberParameters >= 2)
		{
			char text[128];
			GhCrash_DescribeAccess((unsigned)pRecord->ExceptionInformation[0], (unsigned)pRecord->ExceptionInformation[1],
				text, sizeof(text));
			Txt_Line("access: %s", text);
		}
		// The chain of nested records (an exception raised while another was handled).
		const EXCEPTION_RECORD* pNested = pRecord->ExceptionRecord;
		int depth = 0;
		if (!pNested)
			Txt_Line("nested records: none");
		while (pNested && depth < 8)
		{
			++depth;
			const unsigned nestedAddr = (unsigned)(size_t)pNested->ExceptionAddress;
			Txt_Line("nested record %d: code 0x%08X %s, flags 0x%08X, address 0x%08X%s", depth, pNested->ExceptionCode,
				GhCrash_ExceptionName(pNested->ExceptionCode), pNested->ExceptionFlags, nestedAddr,
				GhCrash_InModule(nestedAddr, where, sizeof(where)));
			pNested = pNested->ExceptionRecord;
		}
		if (pNested)
			Txt_Line("nested records: more than 8, the rest not shown");
	}

	void Register(const char* pszName, DWORD value)
	{
		char where[160];
		Txt_Line("%s = 0x%08X%s", pszName, value, GhCrash_InModule(value, where, sizeof(where)));
	}

	void SectionRegisters(const CONTEXT* ctx)
	{
		Txt_Line("context flags: 0x%08X", ctx->ContextFlags);
		Register("EAX", ctx->Eax);
		Register("EBX", ctx->Ebx);
		Register("ECX", ctx->Ecx);
		Register("EDX", ctx->Edx);
		Register("ESI", ctx->Esi);
		Register("EDI", ctx->Edi);
		Register("EBP", ctx->Ebp);
		Register("ESP", ctx->Esp);
		Register("EIP", ctx->Eip);
		Txt_Line("EFLAGS = 0x%08X", ctx->EFlags);
		Txt_Line("CS = 0x%04X  DS = 0x%04X  ES = 0x%04X  FS = 0x%04X  GS = 0x%04X  SS = 0x%04X",
			ctx->SegCs & 0xFFFF, ctx->SegDs & 0xFFFF, ctx->SegEs & 0xFFFF, ctx->SegFs & 0xFFFF, ctx->SegGs & 0xFFFF,
			ctx->SegSs & 0xFFFF);
	}

	// 32 bytes before and 32 after EIP, only where VirtualQuery says committed and readable.
	void SectionCode(const CONTEXT* ctx)
	{
		static unsigned char bytes[64];
		const unsigned eip = ctx->Eip;
		unsigned start = eip - 32;
		int len = 64;
		if (eip < 32 || !GhCrash_Readable(start, 64))
		{
			start = eip;
			len = 32;
			if (!GhCrash_Readable(start, 32))
			{
				Txt_Line("not readable at EIP 0x%08X", eip);
				return;
			}
		}
		memcpy(bytes, (const void*)(size_t)start, len);
		char where[160];
		Txt_Line("%d bytes from 0x%08X; EIP 0x%08X%s", len, start, eip, GhCrash_InModule(eip, where, sizeof(where)));
		for (int row = 0; row < len; row += 16)
		{
			char hex[16 * 3 + 1];
			int used = 0;
			for (int k = 0; k < 16 && row + k < len; k++)
				used += Q_snprintf(hex + used, sizeof(hex) - used, "%02X ", bytes[row + k]);
			const unsigned rowAddr = start + row;
			Txt_Line("0x%08X: %s%s", rowAddr, hex, rowAddr == eip ? "<- EIP" : "");
		}
	}

	// The top 512 bytes at ESP as dwords, each that points into a module as module+RVA.
	void SectionStackMemory(const CONTEXT* ctx)
	{
		static DWORD words[128];
		const unsigned esp = ctx->Esp;
		MEMORY_BASIC_INFORMATION mbi;
		if (!VirtualQuery((LPCVOID)(size_t)esp, &mbi, sizeof(mbi)) || !GhCrash_Readable(esp, 4))
		{
			Txt_Line("not readable at ESP 0x%08X", esp);
			return;
		}
		const unsigned regionEnd = (unsigned)(size_t)mbi.BaseAddress + (unsigned)mbi.RegionSize;
		unsigned len = 512;
		if (regionEnd > esp && regionEnd - esp < len)
			len = (regionEnd - esp) & ~3u;
		memcpy(words, (const void*)(size_t)esp, len);
		Txt_Line("%u bytes at ESP 0x%08X", len, esp);
		char where[160];
		for (unsigned k = 0; k < len / 4; k++)
			Txt_Line("ESP+0x%03X: 0x%08X%s", k * 4, words[k], GhCrash_InModule(words[k], where, sizeof(where)));
	}

	// Why there is no walker, for CALL STACK and OTHER THREADS.
	static void NoWalkerLine()
	{
		if (s_szWalkSkip[0])
			Txt_Line("%s", s_szWalkSkip);
		else
			Txt_Line("no symbols: the stack walker could not start (exception 0x%08X); frames from the EBP chain only",
				s_dwWalkerError);
	}

	void SectionCallStack(DWORD dwFaultTid, const CONTEXT* ctx)
	{
		Txt_Line("thread: %u%s", dwFaultTid, ThreadRole(dwFaultTid));
		if (!s_pWalker)
		{
			NoWalkerLine();
			GhCrash_RawFrames(ctx, GH_CRASH_FAULT_FRAMES);
			return;
		}
		Txt_Raw(s_aFaultStack, s_nFaultStackLen);
		if (s_bFaultStackCut)
			Txt_Line("(cut: more than %u bytes of call stack text)", (unsigned)sizeof(s_aFaultStack));
		if (s_dwFaultStackError)
		{
			// The symbol walk died (inside dbghelp, say): the EBP chain still says where it was.
			Txt_Line("walk failed: exception 0x%08X; frames from the EBP chain instead", s_dwFaultStackError);
			RawFramesGuarded(ctx, GH_CRASH_FAULT_FRAMES);
		}
	}

	// Suspend -> GetThreadContext -> resume, with nothing else in between (the
	// thread may hold the heap or loader lock; only a syscall runs while it is
	// stopped). Never the faulting thread or this one.
	static void CaptureThread(CCrashThread& t)
	{
		t.h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, t.id);
		if (!t.h)
		{
			t.dwError = GetLastError();
			return;
		}
		if (SuspendThread(t.h) == (DWORD)-1)
		{
			t.dwError = GetLastError();
			return;
		}
		__try
		{
			memset(&t.ctx, 0, sizeof(t.ctx));
			t.ctx.ContextFlags = CONTEXT_FULL;
			t.bHasContext = GetThreadContext(t.h, &t.ctx) != FALSE;
			if (!t.bHasContext)
				t.dwError = GetLastError();
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			t.bHasContext = false;
		}
		ResumeThread(t.h);
	}

	// The saved context walked while the thread runs again: its stack may change
	// under the walk, which only reads through ReadProcessMemory.
	static void WalkThread(CCrashThread& t)
	{
		char where[160];
		unsigned start = 0;
		if (t.h && s_pfnNtQueryInformationThread)
		{
			// ThreadQuerySetWin32StartAddress
			if (s_pfnNtQueryInformationThread(t.h, 9, &start, sizeof(start), NULL) != 0)
				start = 0;
		}
		if (!t.bHasContext)
		{
			Txt_Line("thread %u%s: context not read (error %u)", t.id, t.id == s_dwMainThreadId ? " (the main thread)" : "",
				t.dwError);
			return;
		}
		char startText[160];
		startText[0] = 0;
		if (start)
		{
			char at[128];
			GhCrash_FormatAddress(s_aMods, s_nMods, start, at, sizeof(at));
			Q_snprintf(startText, sizeof(startText), ", start %s", at);
		}
		Txt_Line("thread %u%s%s, EIP 0x%08X%s, ESP 0x%08X", t.id, t.id == s_dwMainThreadId ? " (the main thread)" : "",
			startText, t.ctx.Eip, GhCrash_InModule(t.ctx.Eip, where, sizeof(where)), t.ctx.Esp);
		__try
		{
			if (s_pWalker)
				s_pWalker->Walk(t.h, &t.ctx, GH_CRASH_THREAD_FRAMES, false);
			else
				GhCrash_RawFrames(&t.ctx, GH_CRASH_THREAD_FRAMES);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			// A symbol walk that died gets the EBP chain; a dead EBP walk is not repeated.
			Txt_Line("walk failed: exception 0x%08X%s", GetExceptionCode(), s_pWalker ? "; frames from the EBP chain instead" : "");
			if (s_pWalker)
				RawFramesGuarded(&t.ctx, GH_CRASH_THREAD_FRAMES);
		}
	}

	static void RawFramesGuarded(const CONTEXT* ctx, int nMaxFrames)
	{
		__try { GhCrash_RawFrames(ctx, nMaxFrames); }
		__except (EXCEPTION_EXECUTE_HANDLER) { Txt_Line("EBP chain failed: exception 0x%08X", GetExceptionCode()); }
	}

	void SectionOtherThreads(DWORD dwFaultTid)
	{
		HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
		if (hSnap == INVALID_HANDLE_VALUE)
		{
			Txt_Line("thread list: not available (error %u)", GetLastError());
			return;
		}
		const DWORD pid = GetCurrentProcessId();
		const DWORD self = GetCurrentThreadId();
		int total = 0, taken = 0, over = 0;
		THREADENTRY32 te;
		te.dwSize = sizeof(te);
		for (BOOL bOk = Thread32First(hSnap, &te); bOk; bOk = Thread32Next(hSnap, &te))
		{
			if (te.th32OwnerProcessID != pid)
				continue;
			++total;
			const DWORD tid = te.th32ThreadID;
			if (tid == dwFaultTid || tid == self || (m_dwReporterTid && tid == m_dwReporterTid))
				continue;
			if (taken >= GH_CRASH_MAX_THREADS)
			{
				++over;
				continue;
			}
			CCrashThread& t = s_aThreads[taken++];
			t.id = tid;
			t.h = NULL;
			t.bHasContext = false;
			t.dwError = 0;
		}
		CloseHandle(hSnap);

		Txt_Line("threads in process: %d", total);
		if (self == dwFaultTid)
			Txt_Line("not listed: the faulting thread %u (see CALL STACK)%s", dwFaultTid,
				m_dwReporterTid ? ", the idle stack overflow reporter" : "");
		else
			Txt_Line("not listed: the faulting thread %u (see CALL STACK), the reporter thread %u writing this", dwFaultTid, self);
		Txt_Line("listed: %d, at most %d frames each%s", taken, GH_CRASH_THREAD_FRAMES, over ? " (more threads not shown)" : "");
		if (!s_pWalker)
			NoWalkerLine();

		// First every context, each thread stopped only for its own read; then the walks.
		for (int k = 0; k < taken; k++)
			CaptureThread(s_aThreads[k]);
		for (int k = 0; k < taken; k++)
		{
			WalkThread(s_aThreads[k]);
			if (s_aThreads[k].h)
			{
				CloseHandle(s_aThreads[k].h);
				s_aThreads[k].h = NULL;
			}
		}
	}

	// Values that are someone's address or account: named, never shown.
	static bool HiddenCvar(const ConCommandBase* pVar)
	{
		if (pVar->IsFlagSet(FCVAR_PROTECTED))
			return true;
		static const char* const s_aHidden[] = { "gh_online_ip", "gh_chat_channel", "gh_name", "gh_run_name", "gh_demo_name" };
		for (int k = 0; k < (int)ARRAYSIZE(s_aHidden); k++)
			if (!V_stricmp(pVar->GetName(), s_aHidden[k]))
				return true;
		return false;
	}

	static void CvarLine(const ConVar* pVar)
	{
		const char* pszName = pVar->GetName();
		if (HiddenCvar(pVar))
		{
			Txt_Line("%s = (hidden)", pszName);
			return;
		}
		const char* pszValue = pVar->GetString();
		const char* pszDefault = pVar->GetDefault();
		if (!pszValue)
			pszValue = "";
		if (pszDefault && V_strcmp(pszValue, pszDefault) != 0)
			Txt_Line("%s = %s (default %s)", pszName, pszValue[0] ? pszValue : "(empty)", pszDefault[0] ? pszDefault : "(empty)");
		else
			Txt_Line("%s = %s", pszName, pszValue[0] ? pszValue : "(empty)");
	}

	// Every gh_* cvar and every read-only _gh_* state cvar (the patches' "applied" values) through the
	// cvar list (no console command runs), by name.
	static void GameCvars()
	{
		if (!g_pCVar)
		{
			Txt_Line("gh cvars: not available (no cvar interface yet)");
			return;
		}
		int n = 0, seen = 0;
		bool bMore = false;
		for (const ConCommandBase* p = g_pCVar->GetCommands(); p && seen < 50000; p = p->GetNext(), ++seen)
		{
			const char* pszName = p->GetName();
			if (!pszName || (V_strnicmp(pszName, "gh_", 3) != 0 && V_strnicmp(pszName, "_gh_", 4) != 0) || p->IsCommand())
				continue;
			if (n >= (int)ARRAYSIZE(s_aGhVars))
			{
				bMore = true;
				continue;
			}
			// Insertion by name.
			int k = n++;
			while (k > 0 && V_stricmp(s_aGhVars[k - 1]->GetName(), pszName) > 0)
			{
				s_aGhVars[k] = s_aGhVars[k - 1];
				--k;
			}
			s_aGhVars[k] = p;
		}
		Txt_Line("gh cvars (gh_* and _gh_*): %d%s", n, bMore ? " (more not shown)" : "");
		for (int k = 0; k < n; k++)
			CvarLine(static_cast<const ConVar*>(s_aGhVars[k]));
	}

	// The verification module's crash-log text (gh_verify_api.h); nothing without it.
	static void GameVerdict()
	{
		s_szVerdict[0] = 0;
		GhVerify()->CrashLogText(s_szVerdict, sizeof(s_szVerdict));
		if (s_szVerdict[0])
			Txt_Line("%s", s_szVerdict);
	}

	void SectionGame()
	{
		char dir[MAX_PATH * 2];
		dir[0] = 0;
		if (engine)
			engine->GetGameDir(dir, sizeof(dir));
		Txt_Line("game dir: %s", dir[0] ? dir : "not known");
		if (gpGlobals)
		{
			Txt_Line("map: %s", STRING(gpGlobals->mapname)[0] ? STRING(gpGlobals->mapname) : "none");
			Txt_Line("game time: %.3f", gpGlobals->curtime);
			Txt_Line("maxclients: %d", gpGlobals->maxClients);
		}
		else
		{
			Txt_Line("map: not known (no globals yet)");
		}
		Txt_Line("run recording: %s", GhostRecord::shouldRecord ? "yes" : "no");
		Txt_Line("demo recording: %s", GhostRecord::demoRecording ? "yes" : "no");
		// Without addresses, Steam IDs and the values of +gh_online_ip / +gh_name / +gh_chat_channel /
		// +gh_run_name / +connect.
		const int nCmd = GhCrash_MaskPrivate(GetCommandLineA(), GH_CRASH_MASK_COMMAND_LINE, s_szMasked, sizeof(s_szMasked));
		Txt_Line("command line: %.1900s%s", s_szMasked, nCmd > 1900 ? " (cut)" : "");

		__try { GameCvars(); } __except (EXCEPTION_EXECUTE_HANDLER) { Txt_Line("gh cvars failed: exception 0x%08X", GetExceptionCode()); }

		static const char* const s_aEngineVars[] = {
			"sv_cheats", "host_timescale", "fps_max", "mat_queue_mode", "mat_hdr_level", "mat_dxlevel", "r_radiosity",
		};
		for (int k = 0; k < (int)ARRAYSIZE(s_aEngineVars); k++)
		{
			const ConVar* pVar = g_pCVar ? g_pCVar->FindVar(s_aEngineVars[k]) : NULL;
			if (pVar)
				CvarLine(pVar);
			else
				Txt_Line("%s = (not registered)", s_aEngineVars[k]);
		}

		__try { GameVerdict(); } __except (EXCEPTION_EXECUTE_HANDLER) { Txt_Line("verify module text failed: exception 0x%08X", GetExceptionCode()); }
	}

	// The tail of console.log (-condebug), split into lines by the ring's own rules.
	bool ReadConsoleLogTail()
	{
		char dir[MAX_PATH * 2];
		if (!GetReportDirectory(dir, sizeof(dir)))
			return false;
		char path[MAX_PATH * 2];
		Q_snprintf(path, sizeof(path), "%s%cconsole.log", dir, CORRECT_PATH_SEPARATOR);
		HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
			OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		if (h == INVALID_HANDLE_VALUE)
			return false;
		LARGE_INTEGER size;
		size.QuadPart = 0;
		DWORD got = 0;
		const LONGLONG tail = (LONGLONG)(sizeof(s_aLogTail) - 1);
		bool bOk = GetFileSizeEx(h, &size) != FALSE;
		LARGE_INTEGER from;
		from.QuadPart = size.QuadPart > tail ? size.QuadPart - tail : 0;
		if (bOk)
			bOk = SetFilePointerEx(h, from, NULL, FILE_BEGIN) && ReadFile(h, s_aLogTail, (DWORD)tail, &got, NULL);
		CloseHandle(h);
		if (!bOk)
			return false;
		s_aLogTail[got] = 0;
		const char* pszStart = s_aLogTail;
		if (from.QuadPart > 0)
		{
			// Started inside a line: from the next one on.
			const char* pszNewline = strchr(s_aLogTail, '\n');
			pszStart = pszNewline ? pszNewline + 1 : s_aLogTail + got;
		}
		s_ConsoleRingCopy.Clear();
		s_ConsoleRingCopy.Append(pszStart);
		return true;
	}

	void SectionConsole()
	{
		const bool bCondebug = CommandLine() && CommandLine()->FindParm("-condebug") != 0;
		bool bLocked = false;
		int lines = 0;
		if (s_lSpewHooked && !s_lSpewPassThrough)
		{
			// Only tried: the lock may be held by a thread that will never run again (this one,
			// when it crashed inside the hook).
			for (int k = 0; k < 1000; k++)
			{
				if (InterlockedCompareExchange(&s_lConsoleRingLock, 1, 0) == 0)
				{
					bLocked = true;
					break;
				}
				Sleep((k % 100) == 99 ? 1 : 0);
			}
			s_ConsoleRingCopy = s_ConsoleRing;
			if (bLocked)
				InterlockedExchange(&s_lConsoleRingLock, 0);
			lines = s_ConsoleRingCopy.Count();
		}

		const int nSource = GhCrash_ConsoleSource(lines > 0, bCondebug, s_lChatEchoShown != 0);
		if (nSource == GH_CRASH_CONSOLE_RING)
		{
			Txt_Line("source: spew ring%s", bLocked ? "" : " (read without lock)");
		}
		else if (nSource == GH_CRASH_CONSOLE_LOG_TAIL && ReadConsoleLogTail())
		{
			Txt_Line("source: console.log tail (%s)", s_lSpewHooked ? "the ring is empty" : "the console hook was not installed");
		}
		else if (nSource == GH_CRASH_CONSOLE_NONE_CHAT)
		{
			// The tail would print other people's chat names and messages unmarked (D17).
			Txt_Line("source: none (console.log carries chat lines without marks)");
			return;
		}
		else
		{
			Txt_Line("source: none (%s, %s)", !s_lSpewHooked ? "the console hook was not installed" : "the ring is empty",
				bCondebug ? "console.log could not be read" : "-condebug is off");
			return;
		}
		lines = s_ConsoleRingCopy.Count();
		Txt_Line("lines: %d (oldest first, each indented by two spaces)", lines);
		for (int k = 0; k < lines; k++)
		{
			// No addresses, Steam IDs, echoed account values, persona or Twitch channel; indented, so no
			// console line can look like a section header. The ring stores lines cut at 255 characters:
			// a value that crossed that column is cut too and can pass here unmasked. A chat echo
			// (marked in the ring, D15) prints as "(chat line hidden)". The console.log fallback
			// above carries no marks, so it is only used before any chat echo (D17).
			GhCrash_RingLineOut(s_ConsoleRingCopy, k, s_szMasked, sizeof(s_szMasked));
			Q_snprintf(s_Txt.raw, sizeof(s_Txt.raw), "  %s", s_szMasked);
			Txt_Text(s_Txt.raw);
		}
	}

	// Windows' version, CPU, memory, this process, the screen.
	void SectionSystem()
	{
		GhRtlGetVersionFn pfnRtlGetVersion = s_pfnRtlGetVersion;
		if (!pfnRtlGetVersion)
		{
			HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
			pfnRtlGetVersion = hNtdll ? (GhRtlGetVersionFn)GetProcAddress(hNtdll, "RtlGetVersion") : NULL;
		}
		RTL_OSVERSIONINFOEXW ver;
		memset(&ver, 0, sizeof(ver));
		ver.dwOSVersionInfoSize = sizeof(ver);
		if (pfnRtlGetVersion && pfnRtlGetVersion((PRTL_OSVERSIONINFOW)&ver) == 0)
		{
			char csd[128];
			csd[0] = 0;
			WideCharToMultiByte(CP_ACP, 0, ver.szCSDVersion, -1, csd, sizeof(csd), NULL, NULL);
			Txt_Line("windows: %u.%u build %u%s%s, product type %u", ver.dwMajorVersion, ver.dwMinorVersion,
				ver.dwBuildNumber, csd[0] ? " " : "", csd, (unsigned)ver.wProductType);
		}
		else
		{
			Txt_Line("windows: RtlGetVersion not available");
		}
		// kernel32's own file version carries the update revision RtlGetVersion leaves out.
		for (int k = 0; k < s_nMods; k++)
		{
			if (V_stricmp(s_aMods[k].name, "kernel32.dll") != 0)
				continue;
			unsigned ms = 0, ls = 0;
			if (ReadPeVersion(k, ms, ls))
				Txt_Line("kernel32.dll version: %u.%u.%u.%u", ms >> 16, ms & 0xFFFF, ls >> 16, ls & 0xFFFF);
			break;
		}
		BOOL bWow64 = FALSE;
		IsWow64Process(GetCurrentProcess(), &bWow64);
		SYSTEM_INFO native;
		GetNativeSystemInfo(&native);
		const char* pszArch = native.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? "x64"
			: native.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL ? "x86"
			: native.wProcessorArchitecture == 12 ? "ARM64" : "other";
		Txt_Line("process: 32-bit%s, windows architecture %s", bWow64 ? " (WOW64)" : "", pszArch);

		int regs[4];
		char vendor[13];
		__cpuid(regs, 0);
		memcpy(vendor + 0, &regs[1], 4);
		memcpy(vendor + 4, &regs[3], 4);
		memcpy(vendor + 8, &regs[2], 4);
		vendor[12] = 0;
		__cpuid(regs, 1);
		const unsigned eax1 = (unsigned)regs[0];
		unsigned family = (eax1 >> 8) & 0xF, model = (eax1 >> 4) & 0xF;
		if (family == 0xF)
			family += (eax1 >> 20) & 0xFF;
		if (family >= 6)
			model |= ((eax1 >> 16) & 0xF) << 4;
		char brand[49];
		brand[0] = 0;
		__cpuid(regs, (int)0x80000000u);
		if ((unsigned)regs[0] >= 0x80000004u)
		{
			for (int k = 0; k < 3; k++)
			{
				__cpuid(regs, (int)(0x80000002u + (unsigned)k));
				memcpy(brand + k * 16, regs, 16);
			}
			brand[48] = 0;
		}
		const char* pszBrand = brand;
		while (*pszBrand == ' ')
			++pszBrand;
		Txt_Line("cpu: %s", pszBrand[0] ? pszBrand : "(no brand string)");
		Txt_Line("cpu id: %s family %u model %u stepping %u", vendor, family, model, eax1 & 0xF);
		SYSTEM_INFO info;
		GetSystemInfo(&info);
		Txt_Line("logical processors: %u", info.dwNumberOfProcessors);

		MEMORYSTATUSEX mem;
		mem.dwLength = sizeof(mem);
		if (GlobalMemoryStatusEx(&mem))
		{
			Txt_Line("ram: %llu MB total, %llu MB available, %u%% in use", mem.ullTotalPhys >> 20, mem.ullAvailPhys >> 20,
				mem.dwMemoryLoad);
			Txt_Line("commit: %llu MB limit, %llu MB available", mem.ullTotalPageFile >> 20, mem.ullAvailPageFile >> 20);
			Txt_Line("address space: %llu MB, %llu MB free", mem.ullTotalVirtual >> 20, mem.ullAvailVirtual >> 20);
		}
		PROCESS_MEMORY_COUNTERS_EX pmc;
		memset(&pmc, 0, sizeof(pmc));
		pmc.cb = sizeof(pmc);
		if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
		{
			Txt_Line("process private bytes: %u MB", (unsigned)(pmc.PrivateUsage >> 20));
			Txt_Line("process working set: %u MB (peak %u MB)", (unsigned)(pmc.WorkingSetSize >> 20),
				(unsigned)(pmc.PeakWorkingSetSize >> 20));
		}
		DWORD handles = 0;
		if (GetProcessHandleCount(GetCurrentProcess(), &handles))
			Txt_Line("process handles: %u", handles);
		Txt_Line("process gdi objects: %u, user objects: %u", GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS),
			GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS));
		FILETIME created, exited, kernel, user, now;
		if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
		{
			GetSystemTimeAsFileTime(&now);
			ULARGE_INTEGER a, b, k, u;
			a.LowPart = created.dwLowDateTime; a.HighPart = created.dwHighDateTime;
			b.LowPart = now.dwLowDateTime; b.HighPart = now.dwHighDateTime;
			k.LowPart = kernel.dwLowDateTime; k.HighPart = kernel.dwHighDateTime;
			u.LowPart = user.dwLowDateTime; u.HighPart = user.dwHighDateTime;
			const unsigned up = b.QuadPart > a.QuadPart ? (unsigned)((b.QuadPart - a.QuadPart) / 10000000ULL) : 0;
			Txt_Line("process uptime: %u s (%u:%02u:%02u)", up, up / 3600, (up / 60) % 60, up % 60);
			Txt_Line("process cpu time: %u s user, %u s kernel", (unsigned)(u.QuadPart / 10000000ULL),
				(unsigned)(k.QuadPart / 10000000ULL));
		}
		Txt_Line("screen: %d x %d, monitors: %d", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
			GetSystemMetrics(SM_CMONITORS));
	}

	// The memory journal: the session's first sample, the ring, what grew and the counters at the crash.
	// Only the process counters are read here: the data cache and the material system are not asked
	// from the crash path (the fault may be inside them, holding their locks).
	void SectionMemoryHistory()
	{
		const GhMemJournal& j = s_MemJournal;
		char line[320];
		Txt_Line("samples: %u this session (one about 1 s after each level is in game, one at each run end)", j.total);
		const GhMemSample* pLast = j.Last();
		if (!pLast)
		{
			Txt_Line("none: the crash came before a level of this session was in game");
		}
		else
		{
			GhMem_SampleLine(j.first, line, sizeof(line));
			Txt_Line("first: %s", line);
			const int count = j.Count();
			Txt_Line("latest %d:", count);
			for (int i = 0; i < count; i++)
			{
				GhMem_SampleLine(j.At(i), line, sizeof(line));
				Txt_Line("  %s", line);
			}
			GhMem_GrowthLine(j.first, *pLast, line, sizeof(line));
			Txt_Line("growth %s", line);
			GhMem_CauseLine(j.first, *pLast, line, sizeof(line));
			Txt_Line("cause: %s", line);
		}
		unsigned privateMB = 0, freeMB = 0, totalMB = 0;
		if (GhMem_ProcessCounters(privateMB, freeMB, totalMB))
		{
			GhMem_AtCrashLine(pLast, privateMB, freeMB, totalMB, line, sizeof(line));
			Txt_Line("%s", line);
		}
		const unsigned failed = GhMem_FailedAllocation();
		if (failed)
			Txt_Line("failed allocation: %u bytes (tier0's last)", failed);
		Txt_Line("console warning below: %d MB free (gh_memory_warn_mb)", gh_memory_warn_mb.GetInt());
	}

	// The PE header of module k, read from its mapped image (no file, no heap).
	static bool ReadPeVersion(int k, unsigned& ms, unsigned& ls)
	{
		__try
		{
			return GhCrash_PeFileVersion((const unsigned char*)(size_t)s_aMods[k].base, s_aMods[k].size, ms, ls);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	static bool ReadPeTimeStamp(int k, unsigned& stamp)
	{
		__try
		{
			return GhCrash_PeTimeStamp((const unsigned char*)(size_t)s_aMods[k].base, s_aMods[k].size, stamp);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	void SectionModules(PEXCEPTION_POINTERS pExceptionInfo)
	{
		const unsigned addr = (unsigned)(size_t)pExceptionInfo->ExceptionRecord->ExceptionAddress;
		const int crashModule = GhCrash_FindModule(s_aMods, s_nMods, addr);
		Txt_Line("count: %d", s_nMods);
		Txt_Line("base       size       link time  file version     path");
		for (int k = 0; k < s_nMods; k++)
		{
			unsigned stamp = 0, ms = 0, ls = 0;
			char version[32];
			if (ReadPeVersion(k, ms, ls))
				Q_snprintf(version, sizeof(version), "%u.%u.%u.%u", ms >> 16, ms & 0xFFFF, ls >> 16, ls & 0xFFFF);
			else
				Q_strncpy(version, "-", sizeof(version));
			char stampText[16];
			if (ReadPeTimeStamp(k, stamp))
				Q_snprintf(stampText, sizeof(stampText), "0x%08X", stamp);
			else
				Q_strncpy(stampText, "-", sizeof(stampText));
			char marker[64];
			marker[0] = 0;
			if (k == crashModule)
				Q_snprintf(marker, sizeof(marker), "  <== crash at +0x%X", addr - s_aMods[k].base);
			Txt_Line("0x%08X 0x%08X %-10s %-15s %s%s", s_aMods[k].base, s_aMods[k].size, stampText, version,
				s_aModPaths[k][0] ? s_aModPaths[k] : s_aMods[k].name, marker);
		}
	}

	// Ruling R7: no build system change, so no commit id.
	void SectionBuild()
	{
		Txt_Line("build date: %s %s (when CrashHandler.cpp was compiled)", __DATE__, __TIME__);
		Txt_Line("git commit: not recorded at build time");
#ifdef _DEBUG
		Txt_Line("configuration: Debug");
#else
		Txt_Line("configuration: Release");
#endif
#ifdef HL2_EPISODIC
		Txt_Line("server.dll variant: episodic");
#else
		Txt_Line("server.dll variant: hl2");
#endif
		const int self = GhCrash_FindModule(s_aMods, s_nMods, (unsigned)(size_t)win32DLLHandle);
		unsigned stamp = 0;
		if (self >= 0 && ReadPeTimeStamp(self, stamp))
		{
			char when[64];
			when[0] = 0;
			tm utc;
			time_t t = (time_t)stamp;
			if (gmtime_s(&utc, &t) == 0)
				strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S UTC", &utc);
			Txt_Line("server.dll link time: %s (0x%08X)", when, stamp);
		}
	}

	void SectionFiles()
	{
		Txt_Line("log: %s", m_szTxtPath);
		DumpLine("dump");
		char zip[MAX_PATH * 2];
		if (GhZip_ArchivePath(m_szTxtPath, zip, sizeof(zip)))
			Txt_Line("archive: %s (written right after this log; it holds this .txt and the .dmp)", zip);
		Txt_Line("Send the .zip (this log and the dump in one file) to the Ghosting Mod Renewed Discord: %s", GH_CRASH_DISCORD_URL);
		Txt_Line("No .zip next to this file: send this .txt (and the .dmp if asked).");
	}

	// Каталог мода в абсолютном виде - тот, где лежит gameinfo.txt (например
	// ...\ghosting-renewed\ghostingmod). В него пишутся оба файла краша, .txt и
	// .dmp, через CreateFile (MiniDumpWriteDump требует настоящий HANDLE), и
	// из него же читается хвост console.log.
	//
	// Берётся у движка: engine->GetGameDir отдаёт com_gamedir, то есть
	// абсолютный путь каталога с gameinfo.txt (common.cpp, m_ModPath из
	// filesystem_init.cpp). Имя каталога не вписано строкой, переименование
	// мода ничего не ломает. Один раз, в DLLInit (CacheForCrash).
	//
	// Раньше это был первый поисковый путь "MOD" файловой системы. Но
	// gameinfo.txt подключает |gameinfo_path|custom/* раньше |gameinfo_path|.,
	// поэтому первым оказывалась любая папка аддона в custom\, и туда же
	// уходили файлы краша. Поисковые пути для этого больше не используются.
	static bool GetModDirectoryFromEngine(char* pszOut, int nOutSize)
	{
		pszOut[0] = 0;
		if (!engine)
			return false;
		engine->GetGameDir(pszOut, nOutSize);
		Q_StripTrailingSlash(pszOut);
		return pszOut[0] != 0;
	}

	// Краш до DLLInit (кэша ещё нет) или без движка: каталог над bin\, в
	// котором лежит сам server.dll (<мод>\bin\server.dll, GhCrash_ModDirFromModulePath).
	// Ни кучи, ни вызовов движка - годится и на пути краша. Если и это не
	// вышло, .txt не пишется, а дамп уходит в рабочий каталог, как раньше.
	static bool GetModDirectoryFromModule(char* pszOut, int nOutSize)
	{
		pszOut[0] = 0;
		HMODULE hSelf = win32DLLHandle;
		if (!hSelf && !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				(LPCSTR)&GhCrashSpew, &hSelf))
			return false;
		char szSelf[MAX_PATH * 2];
		const DWORD n = GetModuleFileNameA(hSelf, szSelf, sizeof(szSelf));
		if (!n || n >= sizeof(szSelf))
			return false;
		return GhCrash_ModDirFromModulePath(szSelf, pszOut, nOutSize) > 0;
	}

	// dwFaultTid is the thread that crashed, which is not this one when the
	// reporter thread writes the dump for a stack overflow.
	void CreateMiniDump(PEXCEPTION_POINTERS pExceptionInfo, DWORD dwFaultTid)
	{
		char filename[MAX_PATH * 2];
		char dir[MAX_PATH * 2];

		// Рядом с текстовым отчётом. Если каталог мода почему-то не
		// определился, остаётся прежнее поведение (рабочий каталог): потерять
		// дамп целиком хуже, чем положить его не туда. The working directory
		// is spelled out, so the path the dialog shows is absolute.
		if (GetReportDirectory(dir, sizeof(dir)))
		{
			Q_snprintf(filename, sizeof(filename), "%s%cghosting_%s.dmp", dir, CORRECT_PATH_SEPARATOR, m_szCrashFileName);
		}
		else
		{
			const DWORD n = GetCurrentDirectoryA(sizeof(dir), dir);
			if (n && n < sizeof(dir))
			{
				Q_StripTrailingSlash(dir);
				Q_snprintf(filename, sizeof(filename), "%s%cghosting_%s.dmp", dir, CORRECT_PATH_SEPARATOR, m_szCrashFileName);
			}
			else
			{
				Q_snprintf(filename, sizeof(filename), "ghosting_%s.dmp", m_szCrashFileName);
			}
		}

		HANDLE hProcess = GetCurrentProcess();
		HANDLE hMiniDumpFile = CreateFileA(filename, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
		if (hMiniDumpFile == INVALID_HANDLE_VALUE)
		{
			m_dwDumpError = GetLastError();
			return;
		}

		// Ruling R2: bounded. No MiniDumpWithDataSegs - with GPU driver DLLs loaded its size has
		// no bound, and the .txt carries the detail.
		const MINIDUMP_TYPE type = (MINIDUMP_TYPE)(MiniDumpWithHandleData | MiniDumpWithUnloadedModules |
			MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory);
		MINIDUMP_EXCEPTION_INFORMATION eInfo;
		eInfo.ThreadId = dwFaultTid;
		eInfo.ExceptionPointers = pExceptionInfo;
		eInfo.ClientPointers = FALSE;
		bool bWritten = false;
		m_nDumpAttempts = 1;
		if (MiniDumpWriteDump(hProcess, GetCurrentProcessId(), hMiniDumpFile, type, &eInfo, NULL, NULL))
		{
			bWritten = true;
		}
		else
		{
			// Ruling C20: an in-process dump can race the threads that still run (the lab saw
			// 0x8007012B, ERROR_PARTIAL_COPY, once in 44). One more try, no wait: the same file
			// rewound and truncated, the old flags (MiniDumpNormal: less to read, less to race).
			m_dwDumpFullError = GetLastError();
			m_dwDumpError = m_dwDumpFullError;
			if (SetFilePointer(hMiniDumpFile, 0, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER && SetEndOfFile(hMiniDumpFile))
			{
				m_nDumpAttempts = 2;
				if (MiniDumpWriteDump(hProcess, GetCurrentProcessId(), hMiniDumpFile, MiniDumpNormal, &eInfo, NULL, NULL))
				{
					bWritten = true;
				}
				else
				{
					m_dwDumpNormalError = GetLastError();
					m_dwDumpError = m_dwDumpNormalError;
				}
			}
		}
		if (bWritten)
		{
			LARGE_INTEGER size;
			if (GetFileSizeEx(hMiniDumpFile, &size))
				m_ullDumpSize = (ULONGLONG)size.QuadPart;
		}
		CloseHandle(hMiniDumpFile);

		if (bWritten)
			Q_strncpy(m_szDmpPath, filename, sizeof(m_szDmpPath));
		else
			DeleteFileA(filename);	// a half-written dump is no dump: nothing to point at
	}

	// noinline: see ReportOnThisThread. The crash window (gh_crash_dialog.cpp) on
	// this thread - the faulting one, or the reporter for a stack overflow - with
	// the headline and both real paths; it returns once the player closed it, and
	// falls back to MessageBoxA itself when it cannot be shown.
	__declspec(noinline) void ShowCrashDialog(PEXCEPTION_POINTERS pExceptionInfo)
	{
		(void)pExceptionInfo;
		GhCrashDialog_Show(m_szHeadline, m_szTxtPath, m_szDmpPath, m_szZipPath);
	}

private:
	void CloseReporterHandles()
	{
		if (m_hReqEvent) { CloseHandle(m_hReqEvent); m_hReqEvent = NULL; }
		if (m_hWrittenEvent) { CloseHandle(m_hWrittenEvent); m_hWrittenEvent = NULL; }
		if (m_hDoneEvent) { CloseHandle(m_hDoneEvent); m_hDoneEvent = NULL; }
	}

	bool m_bIsDetaching = false;
	PVOID m_hHandler = nullptr;
	tm m_CrashTime;
	time_t m_tCrashTime = 0;
	char m_szCrashFileName[MAX_PATH]; // Name of crash log and dump without extention

	// What the crash window shows (Task 3): absolute, real, ANSI; empty when not written.
	char m_szTxtPath[MAX_PATH * 2];
	char m_szDmpPath[MAX_PATH * 2];
	char m_szZipPath[MAX_PATH * 2];		// the archive of both (CreateCrashZip)
	char m_szHeadline[256];
	ULONGLONG m_ullDumpSize = 0;
	DWORD m_dwDumpError = 0;			// the last failure (CreateFile, or the last MiniDumpWriteDump)
	int m_nDumpAttempts = 0;			// MiniDumpWriteDump calls: 0, 1 (full set) or 2 (+ MiniDumpNormal)
	DWORD m_dwDumpFullError = 0;		// the full set's error, when it failed
	DWORD m_dwDumpNormalError = 0;		// MiniDumpNormal's error, when the second try failed too

	// Stack overflow reporter thread - see StartReporter.
	HANDLE m_hReporter = NULL;
	DWORD m_dwReporterTid = 0;
	HANDLE m_hReqEvent = NULL;		// faulting thread -> reporter: write it
	HANDLE m_hWrittenEvent = NULL;	// reporter -> faulting thread: files are on disk
	HANDLE m_hDoneEvent = NULL;		// reporter -> faulting thread: dialog closed
	volatile bool m_bReporterReady = false;	// the thread is running and waiting
	volatile bool m_bReporterQuit = false;
	PEXCEPTION_POINTERS m_pPending = NULL;	// set before m_hReqEvent is signalled
	DWORD m_dwFaultTid = 0;
};

CWindowsCrashHandler s_CrashHandler;

static LONG NTAPI CrashHandlerCaller(PEXCEPTION_POINTERS pExceptionInfo)
{
	return s_CrashHandler.VectoredExceptionsHandler(pExceptionInfo);
}

static DWORD WINAPI CrashReporterProc(LPVOID pParam)
{
	s_CrashHandler.ReporterMain();
	return 0;
}

// Starts the stack overflow reporter at DLLInit and stops it at DLLShutdown,
// both on the main thread and outside the loader lock - so it never outlives
// the DLL whose code it runs. The console hook follows it in and leaves before
// it; the pure-call handler stays for the DLL's life (its CRT is this DLL's).
class CCrashReporterSystem : public CAutoGameSystem
{
public:
	CCrashReporterSystem() : CAutoGameSystem("CrashReporterSystem") {}
	virtual bool Init()
	{
		s_CrashHandler.StartReporter();
		s_CrashHandler.CacheForCrash();
		GhCrash_InstallSpew();
		_set_purecall_handler(GhCrashPurecall);
		return true;
	}
	virtual void Shutdown()
	{
		GhCrash_UninstallSpew();
		s_CrashHandler.StopReporter();
	}
};
static CCrashReporterSystem s_CrashReporterSystem;

HMODULE win32DLLHandle;

//-------------------------------------------------------------------
// DLL Entry Point
//-------------------------------------------------------------------
BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
	// ensure data sizes are stable
	if (sizeof(inputfunc_t) != sizeof(int))
	{
		Assert(sizeof(inputfunc_t) == sizeof(int));
		return FALSE;
	}

	if (fdwReason == DLL_PROCESS_ATTACH)
	{
		win32DLLHandle = hinstDLL;
		DisableThreadLibraryCalls(hinstDLL); // said to increase performance?
		s_CrashHandler.OnDLLAttach();
	}
	else if (fdwReason == DLL_PROCESS_DETACH)
	{
		s_CrashHandler.OnDLLDetach();
		// DLLShutdown normally took the console hook out already; never leave
		// tier0 pointing into an unloading DLL.
		if (s_lSpewHooked && !s_lSpewPassThrough && GetSpewOutputFunc() == GhCrashSpew)
			SpewOutputFunc(s_pfnPrevSpew);
	}

	return TRUE;
}

// Explicit opt-in for local crash-handler labs, including optimized builds.
// DEV_BUILD is also set in normal Release projects and must not expose this.
#if defined(GH_DEVELOPER_CRASH_TEST)
//-------------------------------------------------------------------
// gh_crash_test <kind>: crashes on purpose, to test the crash log and window.
// FCVAR_CHEAT alone does not stop it in single player (the engine lets cheat
// commands run there), so the body checks sv_cheats itself (ruling R4).
//-------------------------------------------------------------------
#pragma optimize("", off)
static volatile size_t s_GhCrashTestAddress = 0;
static volatile int s_GhCrashTestZero = 0;
static volatile bool s_bGhCrashTestStop = false;

static __declspec(noinline) void GhCrashTest_AvRead()
{
	volatile int value = *(volatile int*)s_GhCrashTestAddress;
	(void)value;
}

static __declspec(noinline) void GhCrashTest_AvWrite()
{
	*(volatile int*)s_GhCrashTestAddress = 1;
}

static __declspec(noinline) void GhCrashTest_Div0()
{
	volatile int value = 100 / s_GhCrashTestZero;
	(void)value;
}

// Real in Release: not inlined, not a tail call (optimizer off), 4 KB of
// volatile stack per level.
static __declspec(noinline) int GhCrashTest_Recurse(int depth)
{
	volatile char pad[4096];
	pad[0] = (char)depth;
	pad[sizeof(pad) - 1] = (char)depth;
	if (s_bGhCrashTestStop)
		return pad[0];
	return GhCrashTest_Recurse(depth + 1) + pad[sizeof(pad) - 1];
}

// A pure virtual called from the base constructor, through a non-virtual
// member: the vtable is still the base's, whose slot is _purecall.
class CGhCrashTestPureBase
{
public:
	CGhCrashTestPureBase() { CallPure(); }
	virtual ~CGhCrashTestPureBase() {}
	virtual void Pure() = 0;
	__declspec(noinline) void CallPure() { Pure(); }
};

class CGhCrashTestPureDerived : public CGhCrashTestPureBase
{
public:
	virtual void Pure() {}
};

static __declspec(noinline) void GhCrashTest_PureCall()
{
	CGhCrashTestPureDerived object;
	(void)object;
}

// The address space taken until allocations fail, about 128 MB given back (a player's crash had 146 MB
// left), one more allocation that cannot fit, and a write through its NULL - what materialsystem.dll
// did (2026-11-06). The blocks are never touched, so they cost commit charge, not RAM.
static void* s_aGhCrashTestBlocks[8192];
static __declspec(noinline) void GhCrashTest_OutOfMemory()
{
	int n = 0;
	static const size_t sizes[] = { (size_t)64 << 20, (size_t)4 << 20, (size_t)256 << 10 };
	for (int k = 0; k < 3; k++)
	{
		while (n < (int)(sizeof(s_aGhCrashTestBlocks) / sizeof(s_aGhCrashTestBlocks[0])))
		{
			void* p = malloc(sizes[k]);
			if (!p)
				break;
			s_aGhCrashTestBlocks[n++] = p;
		}
	}
	Msg("gh_crash_test: %d blocks taken\n", n);
	if (n >= 2)
	{
		free(s_aGhCrashTestBlocks[0]);		// two 64 MB blocks back
		free(s_aGhCrashTestBlocks[1]);
	}
	volatile char* p = (volatile char*)malloc((size_t)0x7FF00000);
	p[0] = 0;
}
#pragma optimize("", on)

CON_COMMAND_F(gh_crash_test, "Crashes the game on purpose to test the crash log and window. Needs sv_cheats 1. Kinds: av_read, av_write, div0, stack_overflow, pure_call, out_of_memory.", FCVAR_CHEAT)
{
	const ConVar* pCheats = g_pCVar ? g_pCVar->FindVar("sv_cheats") : NULL;
	if (!pCheats || !pCheats->GetBool())
	{
		Msg("gh_crash_test: needs sv_cheats 1 (this command crashes the game on purpose)\n");
		return;
	}
	const char* pszKind = args.ArgC() > 1 ? args.Arg(1) : "";
	if (!V_stricmp(pszKind, "av_read") || !V_stricmp(pszKind, "av_write") || !V_stricmp(pszKind, "div0") ||
		!V_stricmp(pszKind, "stack_overflow") || !V_stricmp(pszKind, "pure_call") || !V_stricmp(pszKind, "out_of_memory"))
	{
		Msg("gh_crash_test: crashing the game on purpose (%s)\n", pszKind);
	}
	if (!V_stricmp(pszKind, "av_read"))
		GhCrashTest_AvRead();
	else if (!V_stricmp(pszKind, "av_write"))
		GhCrashTest_AvWrite();
	else if (!V_stricmp(pszKind, "div0"))
		GhCrashTest_Div0();
	else if (!V_stricmp(pszKind, "stack_overflow"))
		GhCrashTest_Recurse(0);
	else if (!V_stricmp(pszKind, "pure_call"))
		GhCrashTest_PureCall();
	else if (!V_stricmp(pszKind, "out_of_memory"))
		GhCrashTest_OutOfMemory();
	else
		Msg("gh_crash_test: unknown kind \"%s\". Kinds: av_read, av_write, div0, stack_overflow, pure_call, out_of_memory.\n", pszKind);
}
#endif // GH_DEVELOPER_CRASH_TEST

#else // !WIN32: the Linux crash handler (gh_crash_posix_handler.h) and the parts of the Windows half above
      // that are no Win32: the memory journal, the console ring with its chat marks, gh_memory, GAME.
// The game's parts of the report, defined below (gh_crash_posix_handler.h calls them).
static void GhCrashGame_Summary();
static void GhCrashGame_Game();
static void GhCrashGame_Console();
static void GhCrashGame_MemoryHistory();
static void GhCrashGame_Build();
// System headers first: Source's headers rename some libc names (strncpy, sprintf) by macro.
#include "gh_crash_posix_handler.h"
#include <link.h>
#include "GhostEngine.h"
#include "GhostRecord.h"
#include "CrashHandler.h"
#include "filesystem.h"
#include "tier0/icommandline.h"
#include "gh_crash_chat_mark.h"
#include "gh_verify_api.h"
#include "gh_memory_journal.h"
#include "datacache/idatacache.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/idebugtextureinfo.h"
#include "igamesystem.h"

extern IDataCache* datacache;	// gameinterface.cpp

//---------------------------------------------------------------
// The memory journal (gh_memory_journal.h), as on Windows. The process counters are /proc's: private =
// the anonymous resident and swapped pages (what the game itself allocated), free = the 32-bit address
// space (4 GB on a 64-bit kernel, 3 GB on a 32-bit one) less every mapping (VmSize).
//---------------------------------------------------------------
static GhMemJournal s_MemJournal;
static double s_flMemStart = 0.0;
static IMaterialSystem* s_pMemMaterials = NULL;
static IDebugTextureInfo* s_pMemTextures = NULL;
static bool s_bMemArmed = false;
static char s_cMemKind = GH_MEM_NEW_MAP;
static double s_flMemInGameSince = 0.0;
static double s_flMemLastTakeMs = 0.0;

static ConVar gh_memory_warn_mb("gh_memory_warn_mb", "600", FCVAR_ARCHIVE,
	"A console warning after a level loads while less than this much of the game's address space (MB) is free: "
	"the game may soon run out of memory. 0 turns the warning off.");

static bool GhMem_ProcessCounters(unsigned& privateMB, unsigned& freeMB, unsigned& totalMB)
{
	char buf[4096];
	const int n = GhCrashPosix_ReadFile("/proc/self/status", buf, (int)sizeof(buf));
	if (n <= 0)
		return false;
	const long long vmSize = GhCrashPosix_Field(buf, n, "VmSize:");
	const long long anon = GhCrashPosix_Field(buf, n, "RssAnon:");
	const long long swap = GhCrashPosix_Field(buf, n, "VmSwap:");
	if (vmSize < 0 || anon < 0)
		return false;
	struct utsname u;
	totalMB = (uname(&u) == 0 && !strcmp(u.machine, "x86_64")) ? 4096u : 3072u;
	const unsigned usedMB = (unsigned)(vmSize >> 10);
	freeMB = usedMB < totalMB ? totalMB - usedMB : 0u;
	privateMB = (unsigned)((anon + (swap > 0 ? swap : 0)) >> 10);
	return true;
}

// The Linux engine is built without tier0's allocator (NO_MALLOC_OVERRIDE: glibc's malloc), so no failed
// allocation is ever reported to it: 0, which the report reads as "none reported".
static unsigned GhMem_FailedAllocation()
{
	return 0u;
}

static void GhMem_Take(GhMemSample& s, char kind)
{
	const double t0 = Plat_FloatTime();
	memset(&s, 0, sizeof(s));
	s.kind = kind;
	GhMem_SetMap(s, gpGlobals ? STRING(gpGlobals->mapname) : "");
	const double since = t0 - s_flMemStart;
	s.seconds = since > 0.0 ? (unsigned)since : 0u;
	GhMem_ProcessCounters(s.privateMB, s.freeMB, s.totalMB);
	s.cacheMB = GH_MEM_UNKNOWN;
	if (datacache)
	{
		DataCacheStatus_t status;
		memset(&status, 0, sizeof(status));
		datacache->GetStatus(&status);
		s.cacheMB = (int)(status.nBytes >> 20);
	}
	s.textureMB = GH_MEM_UNKNOWN;
	if (s_pMemTextures)
	{
		const int bytes = s_pMemTextures->GetTextureMemoryUsed(IDebugTextureInfo::MEMORY_TOTAL_LOADED);
		if (bytes > 0)
			s.textureMB = bytes >> 20;
	}
	s.materials = s_pMemMaterials ? s_pMemMaterials->GetNumMaterials() : GH_MEM_UNKNOWN;
	s_flMemLastTakeMs = (Plat_FloatTime() - t0) * 1000.0;
}

static void GhMem_AddAndWarn(char kind)
{
	GhMemSample s;
	GhMem_Take(s, kind);
	s_MemJournal.Add(s);
	if (GhMem_ShouldWarn(s, gh_memory_warn_mb.GetInt()))
	{
		char line[320];
		GhMem_WarningLine(s, line, sizeof(line));
		Warning("%s\n", line);
	}
}

void GhMemJournal_RunEnd()
{
	GhMemSample s;
	GhMem_Take(s, GH_MEM_RUN_END);
	s_MemJournal.Add(s);
	const GhMemSample& first = *s_MemJournal.First();
	char line[320];
	for (int i = 0; i < 3; i++)
	{
		if (!GhMem_RunEndLine(i, first, s, line, sizeof(line)))
			continue;
		if (i == 2)
			Warning("%s\n", line);
		else
			Msg("%s\n", line);
	}
}

// A module's CreateInterface by file name: the loader's own list (outside the crash path only).
static CreateInterfaceFn GhCrash_PosixFactory(const char* pszFile)
{
	struct Find { const char* file; char path[1024]; };
	Find find = { pszFile, "" };
	dl_iterate_phdr([](struct dl_phdr_info* info, size_t, void* ctx) -> int {
		Find* f = (Find*)ctx;
		const char* name = info->dlpi_name;
		if (!name)
			return 0;
		const char* base = strrchr(name, '/');
		base = base ? base + 1 : name;
		if (strcmp(base, f->file) != 0)
			return 0;
		GhCrashPosix_Copy(f->path, (int)sizeof(f->path), name);
		return 1;
	}, &find);
	if (!find.path[0])
		return NULL;
	void* h = dlopen(find.path, RTLD_NOW | RTLD_NOLOAD);
	if (!h)
		return NULL;
	CreateInterfaceFn fn = (CreateInterfaceFn)dlsym(h, CREATEINTERFACE_PROCNAME);
	dlclose(h);	// RTLD_NOLOAD took a reference of its own; the module stays loaded by the engine's
	return fn;
}

class CGhMemoryJournalSystem : public CAutoGameSystemPerFrame
{
public:
	CGhMemoryJournalSystem() : CAutoGameSystemPerFrame("GhMemoryJournal") {}
	virtual bool Init()
	{
		s_flMemStart = Plat_FloatTime();
		CreateInterfaceFn factory = GhCrash_PosixFactory("materialsystem.so");
		if (factory)
			s_pMemMaterials = (IMaterialSystem*)factory(MATERIAL_SYSTEM_INTERFACE_VERSION, NULL);
		if (s_pMemMaterials)
			s_pMemTextures = (IDebugTextureInfo*)s_pMemMaterials->QueryInterface(DEBUG_TEXTURE_INFO_VERSION);
		if (!s_pMemTextures)
		{
			CreateInterfaceFn shaderApi = GhCrash_PosixFactory("shaderapidx9.so");
			if (shaderApi)
				s_pMemTextures = (IDebugTextureInfo*)shaderApi(DEBUG_TEXTURE_INFO_VERSION, NULL);
		}
		return true;
	}
	virtual void LevelInitPostEntity()
	{
		s_bMemArmed = gpGlobals && gpGlobals->eLoadType != MapLoad_Background;
		s_cMemKind = !gpGlobals ? GH_MEM_NEW_MAP : gpGlobals->eLoadType == MapLoad_LoadGame ? GH_MEM_LOAD
			: gpGlobals->eLoadType == MapLoad_Transition ? GH_MEM_TRANSITION : GH_MEM_NEW_MAP;
		s_flMemInGameSince = 0.0;
	}
	virtual void FrameUpdatePostEntityThink()
	{
		if (!s_bMemArmed)
			return;
		if (!GhostEngine::IsClientInGame())
		{
			s_flMemInGameSince = 0.0;
			return;
		}
		const double now = Plat_FloatTime();
		if (s_flMemInGameSince == 0.0)
		{
			s_flMemInGameSince = now;
			return;
		}
		if (now - s_flMemInGameSince < 1.0)
			return;
		s_bMemArmed = false;
		GhMem_AddAndWarn(s_cMemKind);
	}
};
static CGhMemoryJournalSystem s_GhMemoryJournalSystem;

CON_COMMAND(gh_memory, "Shows the game's memory now and after each level of this session (the journal the crash log prints).")
{
	GhMemSample now;
	GhMem_Take(now, 'C');
	char line[320];
	now.seq = s_MemJournal.total + 1;
	GhMem_SampleLine(now, line, sizeof(line));
	Msg("Memory now: %s\n", line);
	const int count = s_MemJournal.Count();
	if (s_MemJournal.total > (unsigned)count)
	{
		GhMem_SampleLine(s_MemJournal.first, line, sizeof(line));
		Msg("  first: %s\n", line);
	}
	for (int i = 0; i < count; i++)
	{
		GhMem_SampleLine(s_MemJournal.At(i), line, sizeof(line));
		Msg("  %s\n", line);
	}
	if (s_MemJournal.total)
	{
		GhMem_GrowthLine(s_MemJournal.first, now, line, sizeof(line));
		Msg("Growth %s\n", line);
		GhMem_CauseLine(s_MemJournal.first, now, line, sizeof(line));
		Msg("Memory: %s.\n", line);
	}
	Msg("Warning below %d MB free (gh_memory_warn_mb). Counters: data cache %s, textures %s, materials %s; this sample took %.3f ms.\n",
		gh_memory_warn_mb.GetInt(), datacache ? "yes" : "no", s_pMemTextures ? (now.textureMB >= 0 ? "yes" : "reported 0") : "no",
		s_pMemMaterials ? "yes" : "no", s_flMemLastTakeMs);
	if (s_pMemTextures && now.textureMB < 0)
		Msg("Textures: the shader API does not count loaded texture memory (the last frame drew %d MB of textures).\n",
			s_pMemTextures->GetTextureMemoryUsed(IDebugTextureInfo::MEMORY_BOUND_LAST_FRAME) >> 20);
}

//---------------------------------------------------------------
// The console ring (ruling R6), as on Windows: tier0's spew chain, a fixed ring, chat echoes marked by
// thread; the crash path only tries the lock. The DLL cannot pin itself on Linux (dlopen of itself with
// RTLD_NODELETE does it instead).
//---------------------------------------------------------------
static GhCrashRing s_ConsoleRing;
static GhCrashRing s_ConsoleRingCopy;
static volatile int s_lConsoleRingLock = 0;
static SpewOutputFunc_t s_pfnPrevSpew = NULL;
static volatile int s_lSpewHooked = 0;
static volatile int s_lSpewPassThrough = 0;
static volatile int s_lSpewInFlight = 0;
static SpewOutputFunc_t s_pfnPinnedTop = NULL;
static volatile int s_lChatEchoThread = 0;
static volatile int s_lChatEchoShown = 0;

void GhCrash_ChatEchoBegin()
{
	__sync_lock_test_and_set(&s_lChatEchoShown, 1);
	__sync_lock_test_and_set(&s_lChatEchoThread, GhCrashPosix_Tid());
}

void GhCrash_ChatEchoEnd()
{
	__sync_lock_test_and_set(&s_lChatEchoThread, 0);
}

class CGhCrashChatMark : public IGhCrashChatMark
{
public:
	virtual void ChatEchoBegin() { GhCrash_ChatEchoBegin(); }
	virtual void ChatEchoEnd() { GhCrash_ChatEchoEnd(); }
};
EXPOSE_SINGLE_INTERFACE(CGhCrashChatMark, IGhCrashChatMark, GH_CRASH_CHAT_MARK_INTERFACE);

static SpewRetval_t GhCrashSpew(SpewType_t spewType, const tchar* pMsg)
{
	__sync_fetch_and_add(&s_lSpewInFlight, 1);
	SpewOutputFunc_t pfnPrev = s_pfnPrevSpew;
	const SpewRetval_t ret = pfnPrev ? pfnPrev(spewType, pMsg) : DefaultSpewFunc(spewType, pMsg);
	if (!s_lSpewPassThrough && !s_lCrashHandlerBusy && pMsg)
	{
		const bool bChatEcho = s_lChatEchoThread != 0 && s_lChatEchoThread == GhCrashPosix_Tid();
		for (int k = 0; !__sync_bool_compare_and_swap(&s_lConsoleRingLock, 0, 1); k++)
		{
			if ((k % 100) == 99)
				usleep(1000);
			else
				sched_yield();
		}
		s_ConsoleRing.Append(pMsg, bChatEcho);
		__sync_lock_release(&s_lConsoleRingLock);
	}
	__sync_fetch_and_sub(&s_lSpewInFlight, 1);
	return ret;
}

// R6: nothing may ever call into an unloaded server.so.
static void GhCrash_PinSelf()
{
	Dl_info info;
	if (dladdr((const void*)&GhCrashSpew, &info) && info.dli_fname)
		dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
}

static const void* GhCrash_SpewAddr(SpewOutputFunc_t pfn)
{
	return reinterpret_cast<const void*>(pfn);
}

static void GhCrash_InstallSpew()
{
	SpewOutputFunc_t pfnCurrent = GetSpewOutputFunc();
	if (s_lSpewHooked)
	{
		if (GhCrash_SpewReinitAction(GhCrash_SpewAddr(pfnCurrent), GhCrash_SpewAddr(GhCrashSpew),
				GhCrash_SpewAddr(s_pfnPinnedTop)) == GH_CRASH_SPEW_REENABLE)
		{
			__sync_lock_test_and_set(&s_lSpewPassThrough, 0);
			return;
		}
		__sync_lock_test_and_set(&s_lSpewHooked, 0);
	}
	if (pfnCurrent == GhCrashSpew)
		return;
	s_pfnPrevSpew = pfnCurrent;
	s_pfnPinnedTop = NULL;
	__sync_lock_test_and_set(&s_lSpewPassThrough, 0);
	SpewOutputFunc(GhCrashSpew);
	__sync_lock_test_and_set(&s_lSpewHooked, 1);
}

static void GhCrash_UninstallSpew()
{
	if (!s_lSpewHooked)
		return;
	SpewOutputFunc_t pfnCurrent = GetSpewOutputFunc();
	const int action = GhCrash_SpewShutdownAction(GhCrash_SpewAddr(pfnCurrent), GhCrash_SpewAddr(GhCrashSpew),
		GhCrash_SpewAddr(s_pfnPrevSpew), GhCrash_SpewAddr(DefaultSpewFunc), s_lCrashHandlerBusy != 0);
	if (action == GH_CRASH_SPEW_PIN)
	{
		s_pfnPinnedTop = pfnCurrent;
		__sync_lock_test_and_set(&s_lSpewPassThrough, 1);
		GhCrash_PinSelf();
		return;
	}
	if (action == GH_CRASH_SPEW_RESTORE)
		SpewOutputFunc(s_pfnPrevSpew);
	__sync_lock_test_and_set(&s_lSpewHooked, 0);
	const double start = Plat_FloatTime();
	while (s_lSpewInFlight > 0 && Plat_FloatTime() - start < 0.1)
		usleep(1000);
	if (s_lSpewInFlight > 0)
		GhCrash_PinSelf();
}

// The pure-call handler (ruling R5): server.so's own. Hidden, so the static linker binds server.so's
// vtables to it and not to libstdc++'s (which would only abort, with no report).
extern "C" __attribute__((visibility("hidden"))) void __cxa_pure_virtual()
{
	GhCrashPosix_PureCall();
}

//---------------------------------------------------------------
// The game's parts of the report (gh_crash_posix_handler.h calls them)
//---------------------------------------------------------------
static const ConCommandBase* s_aGhVars[512];
static char s_szMasked[4096];
static char s_szVerdict[8192];
static char s_aLogTail[GhCrashRing::kLines * 120];

static void GhCrashGame_Summary()
{
	GhCrashPosix_Line("map: %s", (gpGlobals && STRING(gpGlobals->mapname)[0]) ? STRING(gpGlobals->mapname) : "none");
	GhCrashPosix_Line("client in game: %s", GhostEngine::IsClientInGame() ? "yes" : "no (loading, changing level or in the menu)");
	GhCrashPosix_Line("load phase: not tracked by the mod");
	unsigned privateMB = 0, freeMB = 0, totalMB = 0;
	char memLine[256];
	if (GhMem_ProcessCounters(privateMB, freeMB, totalMB))
	{
		GhMem_CrashSummaryLine(freeMB, totalMB, privateMB, GhMem_FailedAllocation(), memLine, sizeof(memLine));
		GhCrashPosix_Line("%s", memLine);
	}
	else
	{
		GhCrashPosix_Line("memory: not known");
	}
}

static bool GhCrash_HiddenCvar(const ConCommandBase* pVar)
{
	if (pVar->IsFlagSet(FCVAR_PROTECTED))
		return true;
	static const char* const s_aHidden[] = { "gh_online_ip", "gh_chat_channel", "gh_name", "gh_run_name", "gh_demo_name" };
	for (int k = 0; k < (int)ARRAYSIZE(s_aHidden); k++)
		if (!V_stricmp(pVar->GetName(), s_aHidden[k]))
			return true;
	return false;
}

static void GhCrash_CvarLine(const ConVar* pVar)
{
	const char* pszName = pVar->GetName();
	if (GhCrash_HiddenCvar(pVar))
	{
		GhCrashPosix_Line("%s = (hidden)", pszName);
		return;
	}
	const char* pszValue = pVar->GetString();
	const char* pszDefault = pVar->GetDefault();
	if (!pszValue)
		pszValue = "";
	if (pszDefault && V_strcmp(pszValue, pszDefault) != 0)
		GhCrashPosix_Line("%s = %s (default %s)", pszName, pszValue[0] ? pszValue : "(empty)", pszDefault[0] ? pszDefault : "(empty)");
	else
		GhCrashPosix_Line("%s = %s", pszName, pszValue[0] ? pszValue : "(empty)");
}

static void GhCrash_GameCvars()
{
	if (!g_pCVar)
	{
		GhCrashPosix_Line("gh cvars: not available (no cvar interface yet)");
		return;
	}
	int n = 0, seen = 0;
	bool bMore = false;
	for (const ConCommandBase* p = g_pCVar->GetCommands(); p && seen < 50000; p = p->GetNext(), ++seen)
	{
		const char* pszName = p->GetName();
		if (!pszName || (V_strnicmp(pszName, "gh_", 3) != 0 && V_strnicmp(pszName, "_gh_", 4) != 0) || p->IsCommand())
			continue;
		if (n >= (int)ARRAYSIZE(s_aGhVars))
		{
			bMore = true;
			continue;
		}
		int k = n++;
		while (k > 0 && V_stricmp(s_aGhVars[k - 1]->GetName(), pszName) > 0)
		{
			s_aGhVars[k] = s_aGhVars[k - 1];
			--k;
		}
		s_aGhVars[k] = p;
	}
	GhCrashPosix_Line("gh cvars (gh_* and _gh_*): %d%s", n, bMore ? " (more not shown)" : "");
	for (int k = 0; k < n; k++)
		GhCrash_CvarLine(static_cast<const ConVar*>(s_aGhVars[k]));
}

static void GhCrashGame_Game()
{
	char dir[1024];
	dir[0] = 0;
	if (engine)
		engine->GetGameDir(dir, sizeof(dir));
	GhCrashPosix_Line("game dir: %s", dir[0] ? dir : "not known");
	if (gpGlobals)
	{
		GhCrashPosix_Line("map: %s", STRING(gpGlobals->mapname)[0] ? STRING(gpGlobals->mapname) : "none");
		GhCrashPosix_Line("game time: %.3f", gpGlobals->curtime);
		GhCrashPosix_Line("maxclients: %d", gpGlobals->maxClients);
	}
	else
	{
		GhCrashPosix_Line("map: not known (no globals yet)");
	}
	GhCrashPosix_Line("run recording: %s", GhostRecord::shouldRecord ? "yes" : "no");
	GhCrashPosix_Line("demo recording: %s", GhostRecord::demoRecording ? "yes" : "no");
	const char* pszCmd = CommandLine() ? CommandLine()->GetCmdLine() : "";
	const int nCmd = GhCrash_MaskPrivate(pszCmd ? pszCmd : "", GH_CRASH_MASK_COMMAND_LINE, s_szMasked, sizeof(s_szMasked));
	GhCrashPosix_Line("command line: %.1900s%s", s_szMasked, nCmd > 1900 ? " (cut)" : "");

	if (!GhCrashPosix_Guard([] { GhCrash_GameCvars(); }))
		GhCrashPosix_Line("gh cvars failed: signal %d", s_nCrashGuardSig);

	static const char* const s_aEngineVars[] = {
		"sv_cheats", "host_timescale", "fps_max", "mat_queue_mode", "mat_hdr_level", "mat_dxlevel", "r_radiosity",
	};
	for (int k = 0; k < (int)ARRAYSIZE(s_aEngineVars); k++)
	{
		const ConVar* pVar = g_pCVar ? g_pCVar->FindVar(s_aEngineVars[k]) : NULL;
		if (pVar)
			GhCrash_CvarLine(pVar);
		else
			GhCrashPosix_Line("%s = (not registered)", s_aEngineVars[k]);
	}

	if (!GhCrashPosix_Guard([] {
			s_szVerdict[0] = 0;
			GhVerify()->CrashLogText(s_szVerdict, sizeof(s_szVerdict));
			if (s_szVerdict[0])
				GhCrashPosix_Line("%s", s_szVerdict);
		}))
		GhCrashPosix_Line("verify module text failed: signal %d", s_nCrashGuardSig);
}

static bool GhCrash_ReadConsoleLogTail()
{
	if (!s_szCrashModDir[0])
		return false;
	char path[1200];
	Q_snprintf(path, sizeof(path), "%s/console.log", s_szCrashModDir);
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	const off_t size = lseek(fd, 0, SEEK_END);
	const off_t tail = (off_t)(sizeof(s_aLogTail) - 1);
	const off_t from = size > tail ? size - tail : 0;
	int got = 0;
	if (size >= 0 && lseek(fd, from, SEEK_SET) == from)
	{
		for (;;)
		{
			const ssize_t r = read(fd, s_aLogTail + got, (size_t)(tail - got));
			if (r < 0 && errno == EINTR)
				continue;
			if (r <= 0)
				break;
			got += (int)r;
		}
	}
	close(fd);
	if (size < 0)
		return false;
	s_aLogTail[got] = 0;
	const char* pszStart = s_aLogTail;
	if (from > 0)
	{
		const char* pszNewline = strchr(s_aLogTail, '\n');
		pszStart = pszNewline ? pszNewline + 1 : s_aLogTail + got;
	}
	s_ConsoleRingCopy.Clear();
	s_ConsoleRingCopy.Append(pszStart);
	return true;
}

static void GhCrashGame_Console()
{
	const bool bCondebug = CommandLine() && CommandLine()->FindParm("-condebug") != 0;
	bool bLocked = false;
	int lines = 0;
	if (s_lSpewHooked && !s_lSpewPassThrough)
	{
		for (int k = 0; k < 1000; k++)
		{
			if (__sync_bool_compare_and_swap(&s_lConsoleRingLock, 0, 1))
			{
				bLocked = true;
				break;
			}
			if ((k % 100) == 99)
				usleep(1000);
			else
				sched_yield();
		}
		s_ConsoleRingCopy = s_ConsoleRing;
		if (bLocked)
			__sync_lock_release(&s_lConsoleRingLock);
		lines = s_ConsoleRingCopy.Count();
	}

	const int nSource = GhCrash_ConsoleSource(lines > 0, bCondebug, s_lChatEchoShown != 0);
	if (nSource == GH_CRASH_CONSOLE_RING)
	{
		GhCrashPosix_Line("source: spew ring%s", bLocked ? "" : " (read without lock)");
	}
	else if (nSource == GH_CRASH_CONSOLE_LOG_TAIL && GhCrash_ReadConsoleLogTail())
	{
		GhCrashPosix_Line("source: console.log tail (%s)", s_lSpewHooked ? "the ring is empty" : "the console hook was not installed");
	}
	else if (nSource == GH_CRASH_CONSOLE_NONE_CHAT)
	{
		GhCrashPosix_Line("source: none (console.log carries chat lines without marks)");
		return;
	}
	else
	{
		GhCrashPosix_Line("source: none (%s, %s)", !s_lSpewHooked ? "the console hook was not installed" : "the ring is empty",
			bCondebug ? "console.log could not be read" : "-condebug is off");
		return;
	}
	lines = s_ConsoleRingCopy.Count();
	GhCrashPosix_Line("lines: %d (oldest first, each indented by two spaces)", lines);
	for (int k = 0; k < lines; k++)
	{
		GhCrash_RingLineOut(s_ConsoleRingCopy, k, s_szMasked, sizeof(s_szMasked));
		Q_snprintf(s_CrashTxt.raw, sizeof(s_CrashTxt.raw), "  %s", s_szMasked);
		GhCrashPosix_Text(s_CrashTxt.raw);
	}
}

static void GhCrashGame_MemoryHistory()
{
	const GhMemJournal& j = s_MemJournal;
	char line[320];
	GhCrashPosix_Line("samples: %u this session (one about 1 s after each level is in game, one at each run end)", j.total);
	const GhMemSample* pLast = j.Last();
	if (!pLast)
	{
		GhCrashPosix_Line("none: the crash came before a level of this session was in game");
	}
	else
	{
		GhMem_SampleLine(j.first, line, sizeof(line));
		GhCrashPosix_Line("first: %s", line);
		const int count = j.Count();
		GhCrashPosix_Line("latest %d:", count);
		for (int i = 0; i < count; i++)
		{
			GhMem_SampleLine(j.At(i), line, sizeof(line));
			GhCrashPosix_Line("  %s", line);
		}
		GhMem_GrowthLine(j.first, *pLast, line, sizeof(line));
		GhCrashPosix_Line("growth %s", line);
		GhMem_CauseLine(j.first, *pLast, line, sizeof(line));
		GhCrashPosix_Line("cause: %s", line);
	}
	unsigned privateMB = 0, freeMB = 0, totalMB = 0;
	if (GhMem_ProcessCounters(privateMB, freeMB, totalMB))
	{
		GhMem_AtCrashLine(pLast, privateMB, freeMB, totalMB, line, sizeof(line));
		GhCrashPosix_Line("%s", line);
	}
	const unsigned failed = GhMem_FailedAllocation();
	if (failed)
		GhCrashPosix_Line("failed allocation: %u bytes (tier0's last)", failed);
	GhCrashPosix_Line("console warning below: %d MB free (gh_memory_warn_mb)", gh_memory_warn_mb.GetInt());
}

static void GhCrashGame_Build()
{
#ifdef _DEBUG
	GhCrashPosix_Line("configuration: Debug");
#else
	GhCrashPosix_Line("configuration: Release");
#endif
#ifdef HL2_EPISODIC
	GhCrashPosix_Line("server.so variant: episodic");
#else
	GhCrashPosix_Line("server.so variant: hl2");
#endif
}

// The mod folder: the engine's game dir (com_gamedir, the folder with gameinfo.txt), else - before the
// engine is there - the folder above server.so's own bin/.
static void GhCrash_PosixModDir(char* pszOut, int nOutSize)
{
	pszOut[0] = 0;
	if (engine)
	{
		engine->GetGameDir(pszOut, nOutSize);
		Q_StripTrailingSlash(pszOut);
		if (pszOut[0])
			return;
	}
	Dl_info info;
	if (dladdr((const void*)&GhCrash_PosixModDir, &info) && info.dli_fname)
		GhCrash_ModDirFromModulePath(info.dli_fname, pszOut, nOutSize);
}

// The handlers go in at DLLInit and out at DLLShutdown (both on the main thread), as on Windows.
class CCrashReporterSystem : public CAutoGameSystem
{
public:
	CCrashReporterSystem() : CAutoGameSystem("CrashReporterSystem") {}
	virtual bool Init()
	{
		char dir[1024];
		GhCrash_PosixModDir(dir, sizeof(dir));
		GhCrashPosix_Install(dir);
		GhCrash_InstallSpew();
		return true;
	}
	virtual void Shutdown()
	{
		GhCrash_UninstallSpew();
		GhCrashPosix_Uninstall();
	}
};
static CCrashReporterSystem s_CrashReporterSystem;

// CrashHandler.h names the Windows class; Linux has its handler in gh_crash_posix_handler.h.
class CWindowsCrashHandler
{
public:
	CWindowsCrashHandler() {}
};
CWindowsCrashHandler s_CrashHandler;

#if defined(GH_DEVELOPER_CRASH_TEST)
//-------------------------------------------------------------------
// gh_crash_test <kind>: crashes on purpose, to test the crash log and window (as on Windows).
//-------------------------------------------------------------------
static volatile size_t s_GhCrashTestAddress = 0;
static volatile int s_GhCrashTestZero = 0;
__attribute__((noinline, optimize("O0"))) static void GhCrashTest_AvRead() { volatile int v = *(volatile int*)s_GhCrashTestAddress; (void)v; }
__attribute__((noinline, optimize("O0"))) static void GhCrashTest_AvWrite() { *(volatile int*)s_GhCrashTestAddress = 1; }
__attribute__((noinline, optimize("O0"))) static void GhCrashTest_Div0() { volatile int v = 1 / s_GhCrashTestZero; (void)v; }
__attribute__((noinline, optimize("O0"))) static int GhCrashTest_Recurse(int depth)
{
	volatile char pad[4096];
	pad[0] = (char)depth;
	return GhCrashTest_Recurse(depth + 1) + pad[0];
}
struct CGhCrashTestPure;
static void GhCrashTest_CallPure(CGhCrashTestPure* p);
struct CGhCrashTestPure
{
	CGhCrashTestPure() { GhCrashTest_CallPure(this); }
	virtual ~CGhCrashTestPure() {}
	virtual void Pure() = 0;
};
__attribute__((noinline)) static void GhCrashTest_CallPure(CGhCrashTestPure* p) { p->Pure(); }
struct CGhCrashTestPureDerived : CGhCrashTestPure { virtual void Pure() {} };
__attribute__((noinline)) static void GhCrashTest_PureCall() { CGhCrashTestPureDerived d; }
static void GhCrashTest_OutOfMemory()
{
	static const size_t sizes[] = { (size_t)64 << 20, (size_t)4 << 20, (size_t)256 << 10 };
	int n = 0;
	for (int k = 0; k < 3; k++)
		while (void* p = malloc(sizes[k]))
		{
			memset(p, 1, 4096);
			n++;
		}
	Msg("gh_crash_test: %d blocks taken\n", n);
	*(volatile int*)s_GhCrashTestAddress = n;
}

CON_COMMAND_F(gh_crash_test, "Crashes the game on purpose to test the crash log and window. Needs sv_cheats 1. Kinds: av_read, av_write, div0, stack_overflow, pure_call, out_of_memory.", FCVAR_CHEAT)
{
	const ConVar* pCheats = g_pCVar ? g_pCVar->FindVar("sv_cheats") : NULL;
	if (!pCheats || !pCheats->GetBool())
	{
		Msg("gh_crash_test: needs sv_cheats 1 (this command crashes the game on purpose)\n");
		return;
	}
	const char* pszKind = args.ArgC() > 1 ? args.Arg(1) : "";
	Msg("gh_crash_test: crashing the game on purpose (%s)\n", pszKind);
	if (!V_stricmp(pszKind, "av_read"))
		GhCrashTest_AvRead();
	else if (!V_stricmp(pszKind, "av_write"))
		GhCrashTest_AvWrite();
	else if (!V_stricmp(pszKind, "div0"))
		GhCrashTest_Div0();
	else if (!V_stricmp(pszKind, "stack_overflow"))
		GhCrashTest_Recurse(0);
	else if (!V_stricmp(pszKind, "pure_call"))
		GhCrashTest_PureCall();
	else if (!V_stricmp(pszKind, "out_of_memory"))
		GhCrashTest_OutOfMemory();
	else
		Msg("gh_crash_test: unknown kind \"%s\". Kinds: av_read, av_write, div0, stack_overflow, pure_call, out_of_memory.\n", pszKind);
}
#endif // GH_DEVELOPER_CRASH_TEST
#endif // WIN32
