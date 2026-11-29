// Loader, host side and no-op default of the optional verification module
// (gh_verify_api.h). Built into client.dll and server.dll.
#include "cbase.h"
#include "gh_verify_api.h"
#include "gh_demo_rd.h"
#include "gh_demo_recording.h"
#include "sgt_host_bridge.h"
#include "truehl1/truehl1.h"
#include "filesystem.h"
#include "tier1/interface.h"
#ifndef CLIENT_DLL
#include "GhostRecord.h"
#include "GhostEngine.h"
#include "timer.h"
#include "gh_lsmirror.h"
#include "player.h"
int GhChapterRun_Level();	// gameinterface.cpp (gh_chapter_run.h)
#else
#include "iclientmode.h"
#include "hud.h"
#include "gh_demo_client_api.h"
#include <vgui_controls/Panel.h>
extern unsigned int g_nGhHudResetCount;					// hud_msg.cpp: CHud::ResetHUD calls
bool GhostSpec_ClientSpectating();						// GhostHud.cpp
int GhGetPlateStackAnchorY(vgui::Panel* pPanelForScheme);	// bla_speedmeter.cpp
int GhGetCheatsWarningReserve();						// bla_speedmeter.cpp
#endif
#ifdef WIN32
#pragma warning(push)
#pragma warning(disable: 4005) // SDK protected_things intentionally wraps Win32 names
#include <windows.h>
#pragma warning(pop)
#undef GetCurrentTime // windows.h macro; BlaTimer::GetCurrentTime is meant (timer.h came first)
#else
#include <dlfcn.h>
#include <sys/stat.h>
#include "gh_posix_module.h"
#endif
#include "tier0/memdbgon.h"

namespace {
#ifdef CLIENT_DLL
const int kIsClient = 1;
#ifdef WIN32
const char kSelf[] = "client.dll";
#else
const char kSelf[] = "client.so";
#endif
#else
const int kIsClient = 0;
#ifdef WIN32
const char kSelf[] = "server.dll";
#else
const char kSelf[] = "server.so";
#endif
#endif

class CGhVerifyNone : public IGhVerify {};	// every hook keeps its no-op default
CGhVerifyNone s_none;
IGhVerify* s_verify = &s_none;
#ifdef WIN32
HMODULE s_module = NULL;
#else
void* s_module = NULL;
#endif
bool s_tailOpen = false;	// GhVerify_AppendPrivateTail is running

class CGhVerifyHost : public IGhVerifyHost {
public:
#ifdef WIN32
	virtual void* EngineFactory() { return (void*)Sys_GetFactory("engine.dll"); }
#else
	virtual void* EngineFactory() { return (void*)GhPosixGetLoadedFactory("engine.so"); }
#endif
	virtual void* GameFactory() { return (void*)Sys_GetFactoryThis(); }
	virtual void* DemoRecorder() {
#ifdef WIN32
		CreateInterfaceFn factory = Sys_GetFactory("client.dll");
#else
		CreateInterfaceFn factory = GhPosixGetLoadedFactory("client.so");
#endif
		return factory ? factory(GH_DEMO_INTERFACE, NULL) : NULL;
	}
	virtual void* SgtProviderModule() { return GhOptimizeBridge_ProviderModule(); }
	virtual void* FileSystem() { return filesystem; }
	virtual int TrueHL1Active() { return TrueHL1_Active() ? 1 : 0; }
	virtual int SgtAttached() { return GhOptimizeBridge_Attached() ? 1 : 0; }
	virtual const void* SgtProviderApi() { return GhOptimizeBridge_ProviderApi(); }
	virtual const char* SgtSiblingPath() { return GhOptimizeBridge_SiblingPath(); }
#ifndef CLIENT_DLL
	virtual int IsRecording() { return GhostRecord::shouldRecord ? 1 : 0; }
	virtual int IsDemoRecording() { return GhostRecord::demoRecording && GhostRecord::myFile ? 1 : 0; }
	virtual const char* RunFileName() { return GhostRecord::myFile ? GhostRecord::fileName : ""; }
	virtual float RunStartTime() { return GhostRecord::startTime; }
	virtual float PlayTime() { return GhostEngine::GetPlayTime(); }
	virtual int HostTick() { return GhostEngine::GetHostTick(); }
	virtual float TickInterval() { return gpGlobals ? gpGlobals->interval_per_tick : 0.0f; }
	virtual const char* MapName() { return gpGlobals ? STRING(gpGlobals->mapname) : ""; }
	virtual int TimerRunning() { return BlaTimer::timer()->IsRunning() ? 1 : 0; }
	virtual float TimerTicks() { return BlaTimer::timer()->GetCurrentTime(); }
	virtual int TimerInLevelLoad() { return BlaTimer::timer()->InLevelLoad() ? 1 : 0; }
	// Also the finished chapter run that closes on the next map (GhostRecord::s_finishLatchTicks): its finish was
	// marked on the level's last map.
	virtual int TimerCompletedOn(const char* map) {
		return (map && BlaTimer::timer()->IsCompletedOn(map)) || GhostRecord::s_finishLatchTicks >= 0.0f ? 1 : 0;
	}
	virtual int BindCount() { return GhostRecord::runMetadata.binds.Count(); }
	virtual int GetBind(int index, char* key, int keySize, char* command, int commandSize) {
		const CUtlVector<GhostBindEntry>& binds = GhostRecord::runMetadata.binds;
		if (index < 0 || index >= binds.Count() || !key || keySize <= 0 || !command || commandSize <= 0) return 0;
		Q_strncpy(key, binds[index].key, keySize);
		Q_strncpy(command, binds[index].command, commandSize);
		return 1;
	}
	virtual int DemoFileCount() { return GhostRecord::runMetadata.demoFiles.Count(); }
	virtual int GetDemoFile(int index, GhVerifyDemoFile* out) {
		const CUtlVector<GhostDemoFile>& files = GhostRecord::runMetadata.demoFiles;
		if (!out || index < 0 || index >= files.Count()) return 0;
		const GhostDemoFile& e = files[index];
		memset(out, 0, sizeof(*out));
		Q_strncpy(out->file, e.file, sizeof(out->file));
		Q_strncpy(out->map, e.map, sizeof(out->map));
		out->start = e.start; out->end = e.end; out->size = e.size; out->closed = e.closed;
		Q_strncpy(out->sha256, e.sha256, sizeof(out->sha256));
		out->startTick = e.startTick; out->endTick = e.endTick; out->headerTicks = e.headerTicks;
		return 1;
	}
	virtual int DemoIssueCount() { return GhostRecord::runMetadata.demoIssues.Count(); }
	virtual int GetDemoIssue(int index, GhVerifyDemoIssue* out) {
		const CUtlVector<GhostDemoIssue>& issues = GhostRecord::runMetadata.demoIssues;
		if (!out || index < 0 || index >= issues.Count()) return 0;
		memset(out, 0, sizeof(*out));
		out->timestamp = issues[index].timestamp;
		Q_strncpy(out->map, issues[index].map, sizeof(out->map));
		Q_strncpy(out->detail, issues[index].detail, sizeof(out->detail));
		return 1;
	}
	virtual int GetDemoSession(GhVerifyDemoSession* out) {
		if (!out) return 0;
		const GhostRunMetadata& m = GhostRecord::runMetadata;
		memset(out, 0, sizeof(*out));
		Q_strncpy(out->runName, m.demoRunName, sizeof(out->runName));
		Q_strncpy(out->firstMap, m.demoFirstMap, sizeof(out->firstMap));
		out->incomplete = m.demoIncomplete ? 1 : 0;
		out->hasChain = m.hasDemoChain ? 1 : 0;
		memcpy(out->runId, m.demoRunId, sizeof(out->runId));
		out->records = m.demoRecords;
		memcpy(out->lastMac, m.demoLastMac, sizeof(out->lastMac));
		return 1;
	}
	virtual void WriteTailBlock(int type, const unsigned char* data, int length) {
		// The public blocks stay the game's: a stray BLOCK_END would hide the display binds.
		if (!s_tailOpen || !GhostRecord::myFile || length < 0 || (length > 0 && !data)) return;
		if (type < 0 || type > 0xFE || type == BLOCK_MOD_VERSION || type == BLOCK_DISPLAY_BINDS || type == BLOCK_DEMO_PLAYLIST) return;
		GhostRecord::writeBlock((GhostTailBlockType)type, data, length);
	}
	virtual int QueryLiveSplitFinal(char* text, int textSize, float* seconds) {
		return text && textSize > 0 && seconds ? GhLsMirror_QueryFinal(text, textSize, seconds) : 0;
	}
	virtual int StartLiveSplitQuery() { return GhLsMirror_StartCurrentQuery() ? 1 : 0; }
	virtual int FinishLiveSplitQuery(float* seconds, double* latency) {
		return seconds && latency && GhLsMirror_FinishCurrentQuery(seconds, latency) ? 1 : 0;
	}
	virtual const char* DemoBuildId() { return GhostRecord::DemoBuildId(); }
	virtual int GetCommandHook(int index, char* name, int nameSize, int* replaced) {
		bool isReplaced = false;
		if (!GhostRecord::CommandHookState(index, name, nameSize, &isReplaced)) return 0;
		if (replaced) *replaced = isReplaced ? 1 : 0;
		return 1;
	}
	virtual int DemoRunActive() { return 0; }
	virtual int GetHudState(GhVerifyHudState* out) { if (out) memset(out, 0, sizeof(*out)); return 0; }
	virtual int LiveSplitSplitCount() { return GhLsMirror_SplitCount(); }
	virtual int GetLiveSplitSplit(int index, GhVerifyLsSplit* out) { return out && GhLsMirror_GetSplit(index, out) ? 1 : 0; }
	virtual int GetPlayerMotion(float* origin, float* velocity) {
		if (!origin || !velocity) return 0;
		CBasePlayer* player = UTIL_GetLocalPlayer();
		const Vector o = player ? player->GetAbsOrigin() : vec3_origin, v = player ? player->GetAbsVelocity() : vec3_origin;
		for (int i = 0; i < 3; ++i) { origin[i] = o[i]; velocity[i] = v[i]; }
		return player ? 1 : 0;
	}
	virtual int ChapterRun() { return GhChapterRun_Level(); }
	virtual void RunLoads(int* saveLoads, int* mapChanges, int* ticksEach) {
		const GhLoadCost::Count& c = BlaTimer::timer()->LoadCost();
		if (saveLoads) *saveLoads = c.saveLoads;
		if (mapChanges) *mapChanges = c.mapChanges;
		if (ticksEach) *ticksEach = GhLoadCost::kTicksEach;
	}
	virtual int GetLiveSplitLoadTicks(GhVerifyLsLoadTicks* out) { return out && GhLsMirror_LoadTicks(out) ? 1 : 0; }
	virtual int LevelFromSave() { return gpGlobals->eLoadType == MapLoad_LoadGame ? 1 : 0; }
#else
	virtual int IsRecording() { return 0; }
	virtual int IsDemoRecording() { return 0; }
	virtual const char* RunFileName() { return ""; }
	virtual float RunStartTime() { return 0.0f; }
	virtual float PlayTime() { return 0.0f; }
	virtual int HostTick() { return 0; }
	virtual float TickInterval() { return gpGlobals ? gpGlobals->interval_per_tick : 0.0f; }
	virtual const char* MapName() { return ""; }
	virtual int TimerRunning() { return 0; }
	virtual float TimerTicks() { return 0.0f; }
	virtual int TimerInLevelLoad() { return 0; }
	virtual int TimerCompletedOn(const char*) { return 0; }
	virtual int BindCount() { return 0; }
	virtual int GetBind(int, char* key, int keySize, char* command, int commandSize) {
		if (key && keySize > 0) key[0] = 0;
		if (command && commandSize > 0) command[0] = 0;
		return 0;
	}
	virtual int DemoFileCount() { return 0; }
	virtual int GetDemoFile(int, GhVerifyDemoFile*) { return 0; }
	virtual int DemoIssueCount() { return 0; }
	virtual int GetDemoIssue(int, GhVerifyDemoIssue*) { return 0; }
	virtual int GetDemoSession(GhVerifyDemoSession*) { return 0; }
	virtual void WriteTailBlock(int, const unsigned char*, int) {}
	virtual int QueryLiveSplitFinal(char* text, int textSize, float*) { if (text && textSize > 0) text[0] = 0; return 0; }
	virtual int StartLiveSplitQuery() { return 0; }
	virtual int FinishLiveSplitQuery(float*, double*) { return 0; }
	virtual const char* DemoBuildId() { return ""; }
	virtual int GetCommandHook(int, char* name, int nameSize, int* replaced) {
		if (name && nameSize > 0) name[0] = 0;
		if (replaced) *replaced = 0;
		return 0;
	}
	virtual int DemoRunActive() { return GhDemoRunActive() ? 1 : 0; }
	virtual int GetHudState(GhVerifyHudState* out) {
		if (!out) return 0;
		memset(out, 0, sizeof(*out));
		vgui::Panel* viewport = g_pClientMode ? g_pClientMode->GetViewport() : NULL;
		out->viewport = viewport ? (unsigned)viewport->GetVPanel() : 0;
		out->shouldDraw = gHUD.IsHidden(0) ? 0 : 1;
		out->spectating = GhostSpec_ClientSpectating() ? 1 : 0;
		out->plateAnchorY = GhGetPlateStackAnchorY(viewport);
		out->cheatsReserve = GhGetCheatsWarningReserve();
		out->resets = g_nGhHudResetCount;
		out->realtime = gpGlobals ? gpGlobals->realtime : 0.0f;
		return 1;
	}
	virtual int LiveSplitSplitCount() { return 0; }
	virtual int GetLiveSplitSplit(int, GhVerifyLsSplit* out) { if (out) memset(out, 0, sizeof(*out)); return 0; }
	virtual int GetPlayerMotion(float* origin, float* velocity) {
		for (int i = 0; i < 3; ++i) { if (origin) origin[i] = 0.0f; if (velocity) velocity[i] = 0.0f; }
		return 0;
	}
	virtual int ChapterRun() { return 0; }
	virtual void RunLoads(int* saveLoads, int* mapChanges, int* ticksEach) {
		if (saveLoads) *saveLoads = 0;
		if (mapChanges) *mapChanges = 0;
		if (ticksEach) *ticksEach = 0;
	}
	virtual int GetLiveSplitLoadTicks(GhVerifyLsLoadTicks* out) { if (out) memset(out, 0, sizeof(*out)); return 0; }
	virtual int LevelFromSave() { return 0; }
#endif
};
CGhVerifyHost s_verifyHost;
}

IGhVerify* GhVerify() { return s_verify; }

// The module beside this DLL is there but speaks another interface (a half-updated install: one of the two files is
// from another build). No run package can be made then, so it is said aloud, once (GhVerify_Load runs once).
static void GhVerify_WarnMismatch(const char* module) {
	Warning("[Ghosting] %s and %s are from different builds (%s needed): runs will NOT be packaged. Update or reinstall the game.\n"
		"[Ghosting] %s и %s от разных сборок (нужен %s): пакет рана НЕ будет создан. Обновите или переустановите игру.\n",
		kSelf, module, GH_VERIFY_INTERFACE, kSelf, module, GH_VERIFY_INTERFACE);
}

void GhVerify_Load() {
#ifdef WIN32
	if (s_module) return;
	// Only <folder of this DLL>\ghosting_verify.dll: never a search-path load.
	HMODULE self = NULL;
	wchar_t path[MAX_PATH * 2];
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&GhVerify_Load), &self)) {
		DevMsg("[GH verify] %s: own module path not known; verification module not loaded\n", kSelf);
		return;
	}
	const DWORD n = GetModuleFileNameW(self, path, ARRAYSIZE(path));
	wchar_t* slash = n && n < ARRAYSIZE(path) ? wcsrchr(path, L'\\') : NULL;
	static const wchar_t kName[] = L"ghosting_verify.dll";	// GH_VERIFY_DLL_NAME
	if (!slash || size_t(slash + 1 - path) + ARRAYSIZE(kName) > ARRAYSIZE(path)) {
		DevMsg("[GH verify] %s: own module path too long; verification module not loaded\n", kSelf);
		return;
	}
	wcscpy_s(slash + 1, ARRAYSIZE(path) - size_t(slash + 1 - path), kName);
	const DWORD attributes = GetFileAttributesW(path);
	if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
		DevMsg("[GH verify] %s: no %s beside it; verification hooks off\n", kSelf, GH_VERIFY_DLL_NAME);
		return;
	}
	// Full path + LOAD_WITH_ALTERED_SEARCH_PATH: its own imports resolve from its folder.
	HMODULE module = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!module) {
		DevMsg("[GH verify] %s: %s did not load (error %lu); verification hooks off\n", kSelf, GH_VERIFY_DLL_NAME, GetLastError());
		return;
	}
	GhVerifyCreateFn create = reinterpret_cast<GhVerifyCreateFn>(GetProcAddress(module, GH_VERIFY_FACTORY_NAME));
	IGhVerify* verify = create ? static_cast<IGhVerify*>(create(GH_VERIFY_INTERFACE, static_cast<IGhVerifyHost*>(&s_verifyHost), kIsClient)) : NULL;
	if (!verify) {
		GhVerify_WarnMismatch(GH_VERIFY_DLL_NAME);
		FreeLibrary(module);
		return;
	}
	s_module = module;
	s_verify = verify;
	DevMsg("[GH verify] %s: %s loaded (%s)\n", kSelf, GH_VERIFY_DLL_NAME, GH_VERIFY_INTERFACE);
	s_verify->OnInit();
#else
	if (s_module) return;
	Dl_info info;
	if (!dladdr((const void*)&GhVerify_Load, &info) || !info.dli_fname || !info.dli_fname[0]) {
		DevMsg("[GH verify] %s: own module path not known; verification module not loaded\n", kSelf);
		return;
	}
	char path[1024];
	Q_strncpy(path, info.dli_fname, sizeof(path));
	char* slash = strrchr(path, '/');
	static const char kName[] = "ghosting_verify.so";
	if (!slash || size_t(slash + 1 - path) + sizeof(kName) > sizeof(path)) {
		DevMsg("[GH verify] %s: own module path too long; verification module not loaded\n", kSelf);
		return;
	}
	Q_strncpy(slash + 1, kName, sizeof(path) - size_t(slash + 1 - path));
	struct stat st;
	if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) {
		DevMsg("[GH verify] %s: no %s beside it; verification hooks off\n", kSelf, kName);
		return;
	}
	void* module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (!module) {
		DevMsg("[GH verify] %s: %s did not load (%s); verification hooks off\n", kSelf, kName, dlerror());
		return;
	}
	GhVerifyCreateFn create = reinterpret_cast<GhVerifyCreateFn>(dlsym(module, GH_VERIFY_FACTORY_NAME));
	IGhVerify* verify = create ? static_cast<IGhVerify*>(create(GH_VERIFY_INTERFACE, static_cast<IGhVerifyHost*>(&s_verifyHost), kIsClient)) : NULL;
	if (!verify) {
		GhVerify_WarnMismatch(kName);
		dlclose(module);
		return;
	}
	s_module = module;
	s_verify = verify;
	DevMsg("[GH verify] %s: %s loaded (%s)\n", kSelf, kName, GH_VERIFY_INTERFACE);
	s_verify->OnInit();
#endif
}

void GhVerify_Unload() {
#ifdef WIN32
	if (!s_module) return;
	IGhVerify* verify = s_verify;
	// Detach first: cvar callbacks fired from OnShutdown, and anything after it, reach the no-op object.
	s_verify = &s_none;
	verify->OnShutdown();
	FreeLibrary(s_module);
	s_module = NULL;
#else
	if (!s_module) return;
	IGhVerify* verify = s_verify;
	s_verify = &s_none;
	verify->OnShutdown();
	dlclose(s_module);
	s_module = NULL;
#endif
}

void GhVerify_AppendPrivateTail() {
	s_tailOpen = true;
	s_verify->OnAppendPrivateTail();
	s_tailOpen = false;
}

// gh_demo_rd.h: the chain MAC is the module's to check.
int GhRd::CheckMac(const unsigned char prevMac[MAC_BYTES], unsigned seq, const unsigned char* head, size_t headLength,
	const unsigned char mac[MAC_BYTES]) {
	return s_verify->CheckGhrdMac(prevMac, seq, head, (int)headLength, mac);
}

// gh_demo_rd.h: so is sealing one (client.dll's recorder).
int GhRd::SealMac(const unsigned char prevMac[MAC_BYTES], unsigned seq, const unsigned char* head, size_t headLength,
	unsigned char mac[MAC_BYTES]) {
	return s_verify->SealGhrdMac(prevMac, seq, head, (int)headLength, mac);
}
