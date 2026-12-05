#include "cbase.h"
#include "sgt_host_bridge.h"
#include "gh_archived_value.h"
#include "filesystem.h"
#include "gh_hitch_trace.h"
#include "cdll_int.h"
#include "gh_fast_load_soundscapes.h"
#include "gh_load_profile.h"
#include "tier0/threadtools.h"
#include "tier1/interface.h"
#include "sgt_verdict.h"
#include "gh_verify_api.h"
#ifdef WIN32
#pragma warning(push)
#pragma warning(disable: 4005) // SDK protected_things intentionally wraps Win32 names
#include <windows.h>
#pragma warning(pop)
#include "sgt_autoload_policy.h"
#include <wchar.h>
#else
#include "sgt_autoload_policy.h"
#include <dlfcn.h>
#include <limits.h>
#include <link.h>
#include <sys/stat.h>
#include <time.h>
#endif
#include "tier0/memdbgon.h"

#ifndef WIN32
namespace {
struct PosixModuleFind {
    const char* name;
    char path[1024];
    bool found;
};
int PosixFindPhdrCb(struct dl_phdr_info* info, size_t, void* data) {
    PosixModuleFind* ctx = static_cast<PosixModuleFind*>(data);
    if (!info->dlpi_name || !info->dlpi_name[0]) return 0;
    const char* base = strrchr(info->dlpi_name, '/');
    base = base ? base + 1 : info->dlpi_name;
    if (strcmp(base, ctx->name) == 0) {
        Q_strncpy(ctx->path, info->dlpi_name, sizeof(ctx->path));
        ctx->found = true;
        return 1;
    }
    return 0;
}
void* PosixFindLoadedModule(const char* baseName) {
    PosixModuleFind ctx;
    ctx.name = baseName;
    ctx.path[0] = 0;
    ctx.found = false;
    dl_iterate_phdr(PosixFindPhdrCb, &ctx);
    if (!ctx.found) return NULL;
    return dlopen(ctx.path, RTLD_LAZY | RTLD_NOLOAD);
}
uint64_t PosixMonotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}
}
#endif

namespace {
#ifdef CLIENT_DLL
const unsigned kRole = SGT_HOST_CLIENT;
const unsigned kSoundSetting = SGT_SETTING_CL_SOUNDSCAPES;
#else
const unsigned kRole = SGT_HOST_SERVER;
const unsigned kSoundSetting = SGT_SETTING_SOUNDSCAPES;
#endif
const SGT_API* s_provider = NULL;
const SGT_TraceAPI* s_traceApi = NULL;
const SGT_HostBridge* s_clientBridge = NULL;
bool s_ready = false, s_requests = false, s_registered = false;
unsigned s_thread = 0, s_generation = 0;
void *s_engineClient = NULL, *s_engineServer = NULL, *s_filesystem = NULL, *s_materials = NULL;
bool s_dedicated = false;
int s_maxClients = 0;
char s_map[SGT_SOUNDSCAPE_MAP] = "";
void (*s_materialPublisher)(bool) = NULL;
bool s_materialApplied = false;
int s_identity;
struct AutoloadReady {
    unsigned size,version,role,ownerThread,ready;
    void (*TryBootstrap)();
};
AutoloadReady s_autoloadReady={sizeof(AutoloadReady),1,kRole,0,0,NULL};
void* AutoloadReadyFactory(){return &s_autoloadReady;}
InterfaceReg s_autoloadReadyReg(AutoloadReadyFactory,"GHOptimizeAutoloadReady001");
#ifdef CLIENT_DLL
// The value config.cfg holds (read before bootstrap; 1 without a line), and whether a launch option was undone.
int s_archivedAutoload=1;bool s_launchAutoloadUndone=false;
// A +gh_optimize_autoload launch option decides this launch only (TryAutoload reads it from the command
// line), but the engine also runs it as a console command, so config.cfg kept it and one launch without the
// addon turned it off for good (fourth review I3). The first time the cvar takes the launch value, the
// archived value comes back; later console changes are the player's own and are saved as usual.
void AutoloadChanged(IConVar* var,const char*,float){
    if(s_launchAutoloadUndone||!g_pCVar)return;
    const char*launch=g_pCVar->GetCommandLineValue("gh_optimize_autoload");
    if(!launch||Q_strcmp(static_cast<ConVar*>(var)->GetString(),launch))return;
    s_launchAutoloadUndone=true;
    if(static_cast<ConVar*>(var)->GetInt()!=s_archivedAutoload)var->SetValue(s_archivedAutoload);
}
ConVar s_autoload("gh_optimize_autoload","1",FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "Startup-only sibling addon bootstrap. The archived value is read before bootstrap; launch option +gh_optimize_autoload overrides it for that launch only.",
    AutoloadChanged);
#ifdef WIN32
// One autoload window: the policy's timeout, and how long the I2 warning waits for an attach.
const uint64_t kAutoloadWindowMs = 15000;
sgt::autoload::Policy s_autoloadPolicy(kAutoloadWindowMs);
bool s_autoloadPathChecked=false,s_autoloadFile=false,s_autoloadNotice=false,s_autoloadExternal=false;
ULONGLONG s_autoloadStartMs = 0;
bool s_autoloadWindowChecked = false;
wchar_t s_autoloadPath[1024]={};
char s_autoloadCommand[4096]={};

void WideToUtf8(const wchar_t* in, char* out, int outLen) {
    if (!out || outLen <= 0) return;
    if (!in || !WideCharToMultiByte(CP_UTF8, 0, in, -1, out, outLen, NULL, NULL)) out[0] = 0;
}

// UTF-8: where the autoload looks for the sibling sourceoptimizetool.dll.
char s_siblingPath[1024 * 3] = "";

// --- plugin_load path bytes (sgt review M1) --------------------------------------------------------
// LoadLibraryExA reads plugin_load's argument in the file-API code page.
UINT FileApiCodePage() { return AreFileApisANSI() ? CP_ACP : CP_OEMCP; }
int CodecToAnsi(void*, const wchar_t* in, char* out, int outLen) {
    const UINT cp = FileApiCodePage();
    const UINT effective = cp == CP_ACP ? GetACP() : GetOEMCP();
    BOOL usedDefault = FALSE;
    // A UTF-8 code page (Windows' "use Unicode UTF-8" option) takes neither the flag nor the probe.
    const int n = effective == CP_UTF8 ? WideCharToMultiByte(cp, 0, in, -1, out, outLen, NULL, NULL)
        : WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, in, -1, out, outLen, NULL, &usedDefault);
    return n > 0 && !usedDefault ? n - 1 : -1;
}
int CodecFromAnsi(void*, const char* in, wchar_t* out, int outLen) {
    const int n = MultiByteToWideChar(FileApiCodePage(), MB_ERR_INVALID_CHARS, in, -1, out, outLen);
    return n > 0 ? n - 1 : -1;
}
int CodecToShort(void*, const wchar_t* in, wchar_t* out, int outLen) {
    const DWORD n = GetShortPathNameW(in, out, (DWORD)outLen);
    return n && n < (DWORD)outLen ? (int)n : -1;
}

// The command for the sibling file, or false (reported): the policy then sees no file. With autoload
// off nothing is loaded, so nothing about the path is said either (the result is the same).
bool PrepareAutoloadCommand(bool enabled) {
    SgtPathCodec codec;
    codec.context = NULL; codec.ToAnsi = CodecToAnsi; codec.FromAnsi = CodecFromAnsi; codec.ToShort = CodecToShort;
    const SgtLoadPath kind = SgtVerdict_PluginLoadCommand(s_autoloadPath, ARRAYSIZE(s_autoloadPath), codec,
        s_autoloadCommand, sizeof(s_autoloadCommand));
    if (kind == SGT_LOAD_PATH_INVALID) {
        if (enabled)
            Warning("sourceoptimizetool auto: plugin_load cannot take the path %s (a quote, ';', a device name or not a "
                "drive path); Source Ghosting Tool is not loaded\n", s_siblingPath);
        return false;
    }
    if (kind == SGT_LOAD_PATH_TOO_LONG) {
        if (enabled)
            Warning("sourceoptimizetool auto: the path %s is too long for plugin_load (more than %d bytes) and has no "
                "short 8.3 name that fits; Source Ghosting Tool is not loaded (move the game to a shorter folder)\n",
                s_siblingPath, SGT_VERDICT_MAX_LOAD_PATH_BYTES);
        return false;
    }
    if (kind == SGT_LOAD_PATH_NO_ANSI) {
        if (enabled)
            Warning("sourceoptimizetool auto: the path %s has characters outside this system's code page and no 8.3 "
                "short name; Source Ghosting Tool is not loaded (move the game to a folder with Latin letters)\n", s_siblingPath);
        return false;
    }
    if (kind == SGT_LOAD_PATH_SHORT && enabled)
        Msg("sourceoptimizetool auto: plugin_load cannot take the path as it is (outside this system's code page or "
            "too long); loading by its 8.3 short path\n");
    // The verification module may hash (and hold) what is going to be loaded (gh_verify_api.h).
    return !enabled || GhVerify()->SgtBeforeLoad(s_siblingPath) != 0;
}

bool s_archivedAutoloadRead=false;
bool ReadAutoloadFromCfg(IFileSystem* fs, const char* path, int& value) {
    FileHandle_t file=fs->Open(path,"rb","MOD");if(file==FILESYSTEM_INVALID_HANDLE)return false;
    const unsigned bytes=fs->Size(file);
    if(!bytes||bytes>256u*1024u){fs->Close(file);return false;}
    char* data=new char[bytes];const int got=fs->Read(data,bytes,file);fs->Close(file);
    const bool found=got==(int)bytes&&GhArchived::Integer(data,bytes,"gh_optimize_autoload",value);
    delete[] data;
    return found;
}
void ReadArchivedAutoload() {
    if(s_archivedAutoloadRead||!s_filesystem||!g_pCVar)return;
    s_archivedAutoloadRead=true;
    IFileSystem* fs=static_cast<IFileSystem*>(s_filesystem);
    int value=1;
    bool found=ReadAutoloadFromCfg(fs,"cfg/config.cfg",value);
    if(ReadAutoloadFromCfg(fs,"cfg/autoexec.cfg",value))found=true;
    if(found){
        s_archivedAutoload=value;
        // With a launch option the cvar is left alone: the launch decides, AutoloadChanged undoes it.
        if(!g_pCVar->GetCommandLineValue("gh_optimize_autoload"))s_autoload.SetValue(value);
    }
}
void TryAutoload(){
    ReadArchivedAutoload();
    if(s_autoloadExternal||s_autoloadPolicy.GetState()>=sgt::autoload::kComplete)return;
    if(s_autoloadPolicy.GetState()==sgt::autoload::kInitial&&
       (GetModuleHandleW(L"sourceoptimizetool.dll")||GetModuleHandleW(L"sourceghostingtool.dll"))&&!s_provider){
        s_autoloadExternal=true;Msg("sourceoptimizetool auto: existing module bootstrap owns startup; automatic duplicate suppressed\n");return;
    }
    const char*startupAutoload=g_pCVar?g_pCVar->GetCommandLineValue("gh_optimize_autoload"):NULL;
    const bool enabled=startupAutoload?atoi(startupAutoload)!=0:s_autoload.GetBool();
    if(!s_autoloadPathChecked){
        s_autoloadPathChecked=true;HMODULE own=NULL;
        if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&TryAutoload),&own)){
            const DWORD n=GetModuleFileNameW(own,s_autoloadPath,ARRAYSIZE(s_autoloadPath));
            if(n&&n<ARRAYSIZE(s_autoloadPath)){
                wchar_t*last=wcsrchr(s_autoloadPath,L'\\');
                if(last&&size_t(last-s_autoloadPath)+25<ARRAYSIZE(s_autoloadPath)){
                    wcscpy_s(last+1,ARRAYSIZE(s_autoloadPath)-size_t(last+1-s_autoloadPath),L"sourceoptimizetool.dll");
                    WideToUtf8(s_autoloadPath,s_siblingPath,sizeof(s_siblingPath));
                    const DWORD attributes=GetFileAttributesW(s_autoloadPath);
                    s_autoloadFile=attributes!=INVALID_FILE_ATTRIBUTES&&!(attributes&FILE_ATTRIBUTE_DIRECTORY)&&
                        PrepareAutoloadCommand(enabled);
                }
            }
        }
    }
    sgt::autoload::Inputs input;
    input.enabled=enabled;input.filePresent=s_autoloadFile;input.clientReady=s_ready;
    input.providerAttached=false;
    if(s_provider&&s_registered&&s_requests){
        SGT_FeatureState state={};state.size=sizeof(state);state.version=SGT_API_VERSION;
        input.providerAttached=s_provider->GetFeature(SGT_SETTING_LOAD,&state)==SGT_OK;
    }
    // The verified, typed provider above is the ownership identity. A reserved
    // canonical namespace without that provider is a conflict, independently
    // of optional developer-only status commands.
    input.knownForeignCanonical=g_pCVar&&g_pCVar->FindCommandBase("gh_optimize_load")&&!s_provider;
    input.timeMs=GetTickCount64();input.sameOwnerThread=false;
    IVEngineClient*client=static_cast<IVEngineClient*>(s_engineClient);
    input.gameActive=client&&(client->IsConnected()||client->IsInGame());
    HMODULE server=GetModuleHandleW(L"server.dll");
    CreateInterfaceFn factory=server?reinterpret_cast<CreateInterfaceFn>(GetProcAddress(server,"CreateInterface")):NULL;
    const AutoloadReady*ready=factory?static_cast<const AutoloadReady*>(factory("GHOptimizeAutoloadReady001",NULL)):NULL;
    if(ready&&ready->size>=sizeof(*ready)&&ready->version==1&&ready->role==SGT_HOST_SERVER){
        input.serverReady=ready->ready!=0;input.sameOwnerThread=ready->ownerThread==s_thread&&s_thread==GetCurrentThreadId();
    }
    const sgt::autoload::Action action=s_autoloadPolicy.Step(input);
    if(action==sgt::autoload::kQueuePluginLoad&&client){
        Msg("sourceoptimizetool auto: queue sibling addon on main thread%s\n",input.gameActive?" (late; native startup guards still apply)":"");
        client->ClientCmd_Unrestricted(s_autoloadCommand);
    }else if(action==sgt::autoload::kExecAutoloadConfig&&client){
        client->ClientCmd_Unrestricted("exec sourceoptimizetool_autoload.cfg");
        Msg("sourceoptimizetool auto: provider attached; queued dedicated config once\n");
    }else if(!s_autoloadNotice&&(s_autoloadPolicy.GetState()==sgt::autoload::kTimedOut||s_autoloadPolicy.GetState()==sgt::autoload::kForeignCanonical)){
        s_autoloadNotice=true;Msg("sourceoptimizetool auto: startup unavailable (state %u); no repeated load attempts\n",unsigned(s_autoloadPolicy.GetState()));
    }
}

// Every client frame until the autoload window is over: the policy finished, or kAutoloadWindowMs
// since client init (which also covers a module bootstrapped from outside, where the policy never
// steps) - but never while a queued plugin_load is still waiting to run; the policy ends that wait
// itself. Then the file is let go, and without an attached provider the player is told once that the
// optimizations are off (sgt review I2).
void AutoloadFrame() {
    if (s_autoloadWindowChecked) return;
    const sgt::autoload::State state = s_autoloadPolicy.GetState();
    const bool queued = state == sgt::autoload::kQueuedAwaitingAttach || state == sgt::autoload::kQueuedLateAwaitingAttach;
    if (state < sgt::autoload::kComplete &&
        (queued || !s_autoloadStartMs || GetTickCount64() - s_autoloadStartMs < kAutoloadWindowMs))
        return;
    s_autoloadWindowChecked = true;
    GhVerify()->SgtReleaseFile();
    if (!GhOptimizeBridge_Attached())
        Warning("gh_optimize: Source Ghosting Tool is not attached - load optimizations are OFF\n");
}
#else // !WIN32 (POSIX Linux client autoload)
const uint64_t kAutoloadWindowMs = 15000;
sgt::autoload::Policy s_autoloadPolicy(kAutoloadWindowMs);
bool s_autoloadPathChecked=false,s_autoloadFile=false,s_autoloadNotice=false,s_autoloadExternal=false;
uint64_t s_autoloadStartMs = 0;
bool s_autoloadWindowChecked = false;
char s_siblingPath[1024] = "";
char s_autoloadCommand[4096] = "";

bool PrepareAutoloadCommand(bool enabled) {
    s_autoloadCommand[0] = 0;
    const size_t len = strlen(s_siblingPath);
    if (!len || s_siblingPath[0] != '/') {
        if (enabled) Warning("sourceoptimizetool auto: invalid sibling path %s\n", s_siblingPath);
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        const unsigned char b = (unsigned char)s_siblingPath[i];
        if (!b || b < 32 || b == 127 || b == '"' || b == ';') {
            if (enabled) Warning("sourceoptimizetool auto: unsafe character in path %s\n", s_siblingPath);
            return false;
        }
    }
    if (len > SGT_VERDICT_MAX_LOAD_PATH_BYTES) {
        if (enabled) Warning("sourceoptimizetool auto: path %s exceeds %d bytes\n", s_siblingPath, SGT_VERDICT_MAX_LOAD_PATH_BYTES);
        return false;
    }
    Q_snprintf(s_autoloadCommand, sizeof(s_autoloadCommand), "plugin_load \"%s\"\n", s_siblingPath);
    return !enabled || GhVerify()->SgtBeforeLoad(s_siblingPath) != 0;
}

bool s_archivedAutoloadRead=false;
bool ReadAutoloadFromCfg(IFileSystem* fs, const char* path, int& value) {
    FileHandle_t file=fs->Open(path,"rb","MOD");if(file==FILESYSTEM_INVALID_HANDLE)return false;
    const unsigned bytes=fs->Size(file);
    if(!bytes||bytes>256u*1024u){fs->Close(file);return false;}
    char* data=new char[bytes];const int got=fs->Read(data,bytes,file);fs->Close(file);
    const bool found=got==(int)bytes&&GhArchived::Integer(data,bytes,"gh_optimize_autoload",value);
    delete[] data;
    return found;
}
void ReadArchivedAutoload() {
    if(s_archivedAutoloadRead||!s_filesystem||!g_pCVar)return;
    s_archivedAutoloadRead=true;
    IFileSystem* fs=static_cast<IFileSystem*>(s_filesystem);
    int value=1;
    bool found=ReadAutoloadFromCfg(fs,"cfg/config.cfg",value);
    if(ReadAutoloadFromCfg(fs,"cfg/autoexec.cfg",value))found=true;
    if(found){
        s_archivedAutoload=value;
        if(!g_pCVar->GetCommandLineValue("gh_optimize_autoload"))s_autoload.SetValue(value);
    }
}

void TryAutoload() {
    ReadArchivedAutoload();
    if(s_autoloadExternal||s_autoloadPolicy.GetState()>=sgt::autoload::kComplete)return;
    if(s_autoloadPolicy.GetState()==sgt::autoload::kInitial&&!s_provider){
        void* ext1 = PosixFindLoadedModule("sourceoptimizetool.so");
        void* ext2 = ext1 ? NULL : PosixFindLoadedModule("sourceghostingtool.so");
        if(ext1) dlclose(ext1);
        if(ext2) dlclose(ext2);
        if(ext1||ext2){
            s_autoloadExternal=true;
            Msg("sourceoptimizetool auto: existing module bootstrap owns startup; automatic duplicate suppressed\n");
            return;
        }
    }
    const char*startupAutoload=g_pCVar?g_pCVar->GetCommandLineValue("gh_optimize_autoload"):NULL;
    const bool enabled=startupAutoload?atoi(startupAutoload)!=0:s_autoload.GetBool();
    if(!s_autoloadPathChecked){
        s_autoloadPathChecked=true;
        Dl_info info;
        if(dladdr((const void*)&TryAutoload,&info)&&info.dli_fname&&info.dli_fname[0]){
            char resolved[PATH_MAX];
            const char* selfPath = realpath(info.dli_fname, resolved) ? resolved : info.dli_fname;
            Q_strncpy(s_siblingPath,selfPath,sizeof(s_siblingPath));
            char* last=strrchr(s_siblingPath,'/');
            static const char kSo[]="sourceoptimizetool.so";
            if(last&&size_t(last+1-s_siblingPath)+sizeof(kSo)<=sizeof(s_siblingPath)){
                Q_strncpy(last+1,kSo,sizeof(s_siblingPath)-size_t(last+1-s_siblingPath));
                char resolvedSo[PATH_MAX];
                if (realpath(s_siblingPath, resolvedSo))
                    Q_strncpy(s_siblingPath, resolvedSo, sizeof(s_siblingPath));
                struct stat st;
                s_autoloadFile=(stat(s_siblingPath,&st)==0&&!S_ISDIR(st.st_mode))&&PrepareAutoloadCommand(enabled);
            }
        }
    }
    sgt::autoload::Inputs input;
    input.enabled=enabled;input.filePresent=s_autoloadFile;input.clientReady=s_ready;
    input.providerAttached=false;
    if(s_provider&&s_registered&&s_requests){
        SGT_FeatureState state={};state.size=sizeof(state);state.version=SGT_API_VERSION;
        input.providerAttached=s_provider->GetFeature(SGT_SETTING_LOAD,&state)==SGT_OK;
    }
    input.knownForeignCanonical=g_pCVar&&g_pCVar->FindCommandBase("gh_optimize_load")&&!s_provider;
    input.timeMs=PosixMonotonicMs();input.sameOwnerThread=false;
    IVEngineClient*client=static_cast<IVEngineClient*>(s_engineClient);
    input.gameActive=client&&(client->IsConnected()||client->IsInGame());
    void* server=PosixFindLoadedModule("server.so");
    CreateInterfaceFn factory=server?reinterpret_cast<CreateInterfaceFn>(dlsym(server,"CreateInterface")):NULL;
    const AutoloadReady*ready=factory?static_cast<const AutoloadReady*>(factory("GHOptimizeAutoloadReady001",NULL)):NULL;
    if(ready&&ready->size>=sizeof(*ready)&&ready->version==1&&ready->role==SGT_HOST_SERVER){
        input.serverReady=ready->ready!=0;input.sameOwnerThread=ready->ownerThread==s_thread&&s_thread==(unsigned)ThreadGetCurrentId();
    }
    if(server) dlclose(server);
    const sgt::autoload::Action action=s_autoloadPolicy.Step(input);
    if(action==sgt::autoload::kQueuePluginLoad&&client){
        Msg("sourceoptimizetool auto: queue sibling addon on main thread%s\n",input.gameActive?" (late; native startup guards still apply)":"");
        client->ClientCmd_Unrestricted(s_autoloadCommand);
    }else if(action==sgt::autoload::kExecAutoloadConfig&&client){
        client->ClientCmd_Unrestricted("exec sourceoptimizetool_autoload.cfg");
        Msg("sourceoptimizetool auto: provider attached; queued dedicated config once\n");
    }else if(!s_autoloadNotice&&(s_autoloadPolicy.GetState()==sgt::autoload::kTimedOut||s_autoloadPolicy.GetState()==sgt::autoload::kForeignCanonical)){
        s_autoloadNotice=true;Msg("sourceoptimizetool auto: startup unavailable (state %u); no repeated load attempts\n",unsigned(s_autoloadPolicy.GetState()));
    }
}

void AutoloadFrame() {
    if (s_autoloadWindowChecked) return;
    const sgt::autoload::State state = s_autoloadPolicy.GetState();
    const bool queued = state == sgt::autoload::kQueuedAwaitingAttach || state == sgt::autoload::kQueuedLateAwaitingAttach;
    if (state < sgt::autoload::kComplete &&
        (queued || !s_autoloadStartMs || PosixMonotonicMs() - s_autoloadStartMs < kAutoloadWindowMs))
        return;
    s_autoloadWindowChecked = true;
    GhVerify()->SgtReleaseFile();
    if (!GhOptimizeBridge_Attached())
        Warning("gh_optimize: Source Ghosting Tool is not attached - load optimizations are OFF\n");
}
#endif

#endif

void BindTraceApi(){
    s_traceApi=NULL;
#ifdef WIN32
    HMODULE addon=NULL;
    if(s_provider)GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(s_provider->GetOwnerThreadId),&addon);
    CreateInterfaceFn factory=addon?reinterpret_cast<CreateInterfaceFn>(GetProcAddress(addon,"CreateInterface")):NULL;
    const SGT_TraceAPI*api=factory?static_cast<const SGT_TraceAPI*>(factory(SGT_TRACE_INTERFACE,NULL)):NULL;
    if(api&&api->size>=sizeof(*api)&&api->version==SGT_TRACE_API_VERSION&&api->IsEnabled&&api->Begin&&api->End&&api->Mark&&api->Frame)s_traceApi=api;
#else
    Dl_info info;
    if(s_provider&&s_provider->GetOwnerThreadId&&dladdr((const void*)s_provider->GetOwnerThreadId,&info)&&info.dli_fname){
        void* addon=dlopen(info.dli_fname,RTLD_LAZY|RTLD_NOLOAD);
        CreateInterfaceFn factory=addon?reinterpret_cast<CreateInterfaceFn>(dlsym(addon,"CreateInterface")):NULL;
        const SGT_TraceAPI*api=factory?static_cast<const SGT_TraceAPI*>(factory(SGT_TRACE_INTERFACE,NULL)):NULL;
        if(api&&api->size>=sizeof(*api)&&api->version==SGT_TRACE_API_VERSION&&api->IsEnabled&&api->Begin&&api->End&&api->Mark&&api->Frame)s_traceApi=api;
        if(addon) dlclose(addon);
    }
#endif
}
#ifndef CLIENT_DLL
// These source-owned observations outlive an addon unload. In particular a
// bootstrap engine repair may require restart to restore after a map loads.
unsigned s_observedEffects = 0;
bool s_metadataAttached = false, s_publishingMetadata = false, s_metadataReady = false;
void MetadataChanged(IConVar*, const char*, float);
ConVar s_effects("_gh_optimize_resident_effects", "0", FCVAR_DONTRECORD,
    "Last observed optimization effects bit mask, retained after provider detach; restart clears resident engine changes.", MetadataChanged);
ConVar s_attached("_gh_optimize_provider_attached", "0", FCVAR_DONTRECORD,
    "Observed cooperative provider attachment; independent of remaining engine effects.", MetadataChanged);
void PublishMetadata() {
    if (!s_metadataReady) return;
    const bool previous = s_publishingMetadata; s_publishingMetadata = true;
    if (s_effects.GetInt() != (int)s_observedEffects) s_effects.SetValue((int)s_observedEffects);
    if (s_attached.GetInt() != (s_metadataAttached ? 1 : 0)) s_attached.SetValue(s_metadataAttached ? 1 : 0);
    s_publishingMetadata = previous;
}
void MetadataChanged(IConVar*, const char*, float) { if (!s_publishingMetadata) PublishMetadata(); }
#endif

struct ProxyName { unsigned setting; const char* name; const char* applied; };
#ifdef CLIENT_DLL
const ProxyName kProxyNames[] = {
    { SGT_SETTING_CL_SOUNDSCAPES, "gh_fast_load_cl_soundscapes", NULL },
    { SGT_SETTING_PROFILE, "gh_load_profile", NULL }
};
#else
const ProxyName kProxyNames[] = {
    { SGT_SETTING_LOAD, "_gh_optimize_load_request", NULL },
    { SGT_SETTING_MATERIALS, "gh_fast_load_materials", "_gh_fast_load_materials_applied" },
    { SGT_SETTING_RECONNECT, "gh_fast_reconnect", NULL },
    { SGT_SETTING_SOUNDSCAPES, "gh_fast_load_soundscapes", NULL },
    { SGT_SETTING_PROFILE, "gh_load_profile", NULL }
};
#endif
bool OwnerThread() { return s_thread && s_thread == (unsigned)ThreadGetCurrentId(); }

void SGT_CALL FeatureState(void*, const SGT_FeatureState* state) {
    if (!state || state->size < sizeof(*state) || state->version != SGT_API_VERSION || !OwnerThread()) return;
#ifndef CLIENT_DLL
    if (state->setting == SGT_SETTING_LOAD)
        GhVerify()->OnSgtLoadFeature(state->requested != 0 && (state->flags & SGT_FEATURE_AVAILABLE) != 0);
    if (state->setting < SGT_SETTING_COUNT && state->setting < 32) {
        const unsigned bit = 1u << state->setting;
        if (state->flags & SGT_FEATURE_APPLIED) s_observedEffects |= bit;
        else s_observedEffects &= ~bit;
        PublishMetadata();
    }
#endif
    if (state->setting == SGT_SETTING_MATERIALS) {
        s_materialApplied = (state->flags & SGT_FEATURE_APPLIED) != 0;
        if (s_materialPublisher) s_materialPublisher(s_materialApplied);
    }
#ifdef CLIENT_DLL
    TryAutoload(); // queues config only after the provider reports READY
#endif
}

void SGT_CALL ProviderDetached(void*) {
    s_traceApi=NULL;
#ifndef CLIENT_DLL
    GhVerify()->OnSgtLoadFeature(GH_VERIFY_SGT_LOAD_OFF);
    s_metadataAttached = false; PublishMetadata();
#endif
    s_requests = false;
    s_registered = false;
    s_provider = NULL;
    s_clientBridge = NULL;
}

int32_t SGT_CALL FeatureRequest(void*, uint32_t setting, uint32_t value) {
    if (!OwnerThread()) return SGT_ERROR_THREAD;
    if (setting == SGT_SETTING_PROFILE) {
        // The shared replicated proxy owns the real instrumentation level.
        // Profile 2 is clean milestone timing and must not collapse to bool.
        if (gh_load_profile.GetInt() != (int)value) gh_load_profile.SetValue((int)value);
        return SGT_OK;
    }
    // These requests are serviced at the typed soundscape load/flush adapters.
    if (setting == kSoundSetting) return SGT_OK;
    return SGT_ERROR_UNAVAILABLE;
}

int32_t SGT_CALL AttachProvider(const SGT_API* api) {
#if !defined(SGT_INTEGRATION_BUILD)
    (void)api;
    return SGT_ERROR_OWNERSHIP;
#else
    if (!api || api->size < sizeof(*api) || api->version != SGT_API_VERSION || !api->GetOwnerThreadId ||
        !api->RegisterHost || !api->UnregisterHost || !api->GetFeature || !api->LegacyChanged || !api->HostEvent ||
        !api->SoundscapeKeep || !api->SoundscapeRemember || !api->SoundscapeForget || !api->Refresh)
        return SGT_ERROR_VERSION;
    if (!s_ready || !g_pCVar) return SGT_ERROR_STATE;
    if (!OwnerThread() || api->GetOwnerThreadId() != s_thread) return SGT_ERROR_THREAD;
    if (s_provider) return s_provider == api && s_registered ? SGT_OK : SGT_ERROR_OWNERSHIP;
#ifdef CLIENT_DLL
    // The verification module may refuse a provider (gh_verify_api.h); SGT_OK without it.
    const int32_t trusted = GhVerify()->SgtAttach(api);
    if (trusted != SGT_OK) return trusted;
#endif
#ifndef CLIENT_DLL
#ifdef WIN32
    // The engine supplies the server factory to plugins. Attach the client
    // synchronously as part of that transaction, including menu-time loading.
    HMODULE client = GetModuleHandleA("client.dll");
    if (client) {
        CreateInterfaceFn factory = (CreateInterfaceFn)GetProcAddress(client, "CreateInterface");
        s_clientBridge = factory ? (const SGT_HostBridge*)factory(SGT_HOST_BRIDGE_INTERFACE, NULL) : NULL;
        if (!s_clientBridge || s_clientBridge->size < sizeof(*s_clientBridge) || s_clientBridge->version != SGT_API_VERSION ||
            !s_clientBridge->AttachProvider || !s_clientBridge->DetachProvider) return SGT_ERROR_VERSION;
        const int32_t attached = s_clientBridge->AttachProvider(api);
        if (attached != SGT_OK) { s_clientBridge = NULL; return attached; }
    }
#else
    void* client = PosixFindLoadedModule("client.so");
    if (client) {
        CreateInterfaceFn factory = (CreateInterfaceFn)dlsym(client, "CreateInterface");
        s_clientBridge = factory ? (const SGT_HostBridge*)factory(SGT_HOST_BRIDGE_INTERFACE, NULL) : NULL;
        dlclose(client);
        if (!s_clientBridge || s_clientBridge->size < sizeof(*s_clientBridge) || s_clientBridge->version != SGT_API_VERSION ||
            !s_clientBridge->AttachProvider || !s_clientBridge->DetachProvider) return SGT_ERROR_VERSION;
        const int32_t attached = s_clientBridge->AttachProvider(api);
        if (attached != SGT_OK) { s_clientBridge = NULL; return attached; }
    }
#endif
#endif
    SGT_LegacyProxy proxies[ARRAYSIZE(kProxyNames)];
    memset(proxies, 0, sizeof(proxies));
    for (int i = 0; i < ARRAYSIZE(kProxyNames); ++i) {
        proxies[i].size = sizeof(proxies[i]);
        proxies[i].setting = kProxyNames[i].setting;
        proxies[i].requested = g_pCVar->FindVar(kProxyNames[i].name);
        proxies[i].applied = kProxyNames[i].applied ? g_pCVar->FindVar(kProxyNames[i].applied) : NULL;
        if (!proxies[i].requested || (kProxyNames[i].applied && !proxies[i].applied)) return SGT_ERROR_UNAVAILABLE;
    }
    SGT_HostRegistration host;
    memset(&host, 0, sizeof(host));
    host.size = sizeof(host); host.version = SGT_API_VERSION; host.role = kRole;
    host.flags = SGT_HOST_INLINE_OWNERS_DISABLED;
    host.capabilities = SGT_CAP_SOUNDSCAPE_ADAPTER | SGT_CAP_PROFILE_ADAPTER;
    host.owner_thread_id = s_thread;
    host.cvar = g_pCVar; host.filesystem = s_filesystem;
    host.engine_client = s_engineClient; host.engine_server = s_engineServer; host.material_system = s_materials;
    host.user = &s_identity; host.proxies = proxies; host.proxy_count = ARRAYSIZE(proxies);
    host.callbacks.size = sizeof(host.callbacks); host.callbacks.version = SGT_API_VERSION;
    host.callbacks.OnFeatureState = FeatureState; host.callbacks.OnProviderDetached = ProviderDetached;
    host.callbacks.OnFeatureRequest = FeatureRequest;
    s_provider = api;
    const int32_t result = api->RegisterHost(&host);
    if (result != SGT_OK) { s_provider = NULL; return result; }
    s_registered = true;
    s_requests = true;
    BindTraceApi();
#ifndef CLIENT_DLL
    s_metadataAttached = true; PublishMetadata();
#endif
    return SGT_OK;
#endif
}

void SGT_CALL DetachProvider(const SGT_API* api) {
    if (s_provider != api || !OwnerThread()) return;
#ifndef CLIENT_DLL
    GhVerify()->OnSgtLoadFeature(GH_VERIFY_SGT_LOAD_SEALED);
#endif
    // Keep proxies and callback thunks alive for the provider's restoration.
    s_requests = false;
#ifndef CLIENT_DLL
    if (s_clientBridge) s_clientBridge->DetachProvider(api);
#endif
}

SGT_HostBridge s_bridge = { sizeof(SGT_HostBridge), SGT_API_VERSION, AttachProvider, DetachProvider };
void* BridgeFactory() { return &s_bridge; }
InterfaceReg s_bridgeReg(BridgeFactory, SGT_HOST_BRIDGE_INTERFACE);

void ConvertKey(const GhSoundscapeKey& from, SGT_SoundscapeKey& to) {
    memset(&to, 0, sizeof(to));
    to.size = sizeof(to); to.version = SGT_API_VERSION;
    to.valid = from.valid && from.count >= 0 && from.count <= (int)SGT_SOUNDSCAPE_FILES;
    to.file_count = to.valid ? from.count : 0;
    Q_strncpy(to.map_name, from.map, sizeof(to.map_name));
    for (unsigned i = 0; i < to.file_count; ++i) { to.files[i].size = from.files[i].size; to.files[i].crc32 = from.files[i].crc; }
}
}

void GhOptimizeBridge_Initialize(void* engineClient, void* engineServer, void* fileSystem, void* materialSystem) {
    s_thread = (unsigned)ThreadGetCurrentId();
    s_engineClient = engineClient; s_engineServer = engineServer; s_filesystem = fileSystem; s_materials = materialSystem;
    s_ready = true;
    s_autoloadReady.ownerThread=s_thread;s_autoloadReady.ready=1;
#if defined(CLIENT_DLL)
    s_autoloadReady.TryBootstrap=TryAutoload;
#ifdef WIN32
    s_autoloadStartMs=GetTickCount64();
#else
    s_autoloadStartMs=PosixMonotonicMs();
#endif
    TryAutoload(); // queuing is safe here; execution waits for DLL Init to unwind
#elif defined(WIN32)
    HMODULE client=GetModuleHandleW(L"client.dll");
    CreateInterfaceFn factory=client?reinterpret_cast<CreateInterfaceFn>(GetProcAddress(client,"CreateInterface")):NULL;
    const AutoloadReady*other=factory?static_cast<const AutoloadReady*>(factory("GHOptimizeAutoloadReady001",NULL)):NULL;
    if(other&&other->size>=sizeof(*other)&&other->version==1&&other->role==SGT_HOST_CLIENT&&other->ready&&
        other->ownerThread==s_thread&&other->TryBootstrap)other->TryBootstrap();
#else
    void* client=PosixFindLoadedModule("client.so");
    CreateInterfaceFn factory=client?reinterpret_cast<CreateInterfaceFn>(dlsym(client,"CreateInterface")):NULL;
    const AutoloadReady*other=factory?static_cast<const AutoloadReady*>(factory("GHOptimizeAutoloadReady001",NULL)):NULL;
    if(client) dlclose(client);
    if(other&&other->size>=sizeof(*other)&&other->version==1&&other->role==SGT_HOST_CLIENT&&other->ready&&
        other->ownerThread==s_thread&&other->TryBootstrap)other->TryBootstrap();
#endif
#ifndef CLIENT_DLL
    s_metadataReady = true; PublishMetadata();
#endif
}

void* GhOptimizeBridge_ProviderModule() {
#ifdef WIN32
    HMODULE module = NULL;
    if (s_provider && OwnerThread() && s_provider->GetFeature &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(s_provider->GetFeature), &module))
        return module;
#else
    Dl_info info;
    if (s_provider && OwnerThread() && s_provider->GetFeature &&
        dladdr((const void*)s_provider->GetFeature, &info) && info.dli_fbase)
        return info.dli_fbase;
#endif
    return NULL;
}

void GhOptimizeBridge_Shutdown() {
#ifndef CLIENT_DLL
    GhVerify()->OnSgtLoadFeature(GH_VERIFY_SGT_LOAD_SEALED);
#endif
    s_autoloadReady.ready=0;s_traceApi=NULL;
    if (s_provider && OwnerThread()) {
        s_requests = false;
        const SGT_API* provider = s_provider;
        provider->UnregisterHost(kRole, &s_identity);
    }
    // sgt review M4: OnProviderDetached normally clears these. If UnregisterHost refused
    // (SGT_ERROR_STATE / SGT_ERROR_THREAD) or this is not the owner thread, nothing here may still
    // point at the provider once this module's state is gone. A late callback finds no provider
    // (DetachProvider) and no metadata to publish.
    s_provider = NULL;
    s_registered = false;
    s_requests = false;
    s_traceApi = NULL;
    s_clientBridge = NULL;
    s_ready = false;
    s_engineClient = s_engineServer = s_filesystem = s_materials = NULL;
    s_materialPublisher = NULL;
#ifndef CLIENT_DLL
    s_metadataAttached = false;
    s_metadataReady = false;
#endif
#if defined(CLIENT_DLL)
    GhVerify()->SgtReleaseFile();
#endif
}

bool GhOptimizeBridge_Attached() { return s_provider && s_registered && s_requests && OwnerThread(); }
const void* GhOptimizeBridge_ProviderApi() { return s_provider; }
const char* GhOptimizeBridge_SiblingPath() {
#if defined(CLIENT_DLL)
    return s_siblingPath;
#else
    return "";
#endif
}
void GhOptimizeBridge_LegacyChanged(unsigned setting) {
    if (GhOptimizeBridge_Attached()) s_provider->LegacyChanged(kRole, setting);
}
bool GhOptimizeBridge_GetFeature(unsigned setting, SGT_FeatureState& state) {
    memset(&state, 0, sizeof(state)); state.size = sizeof(state); state.version = SGT_API_VERSION; state.setting = setting;
    return s_provider && OwnerThread() && s_provider->GetFeature(setting, &state) == SGT_OK;
}
void GhOptimizeBridge_SetMaterialsPublisher(void (*publish)(bool)) { s_materialPublisher = publish; }
bool GhOptimizeBridge_MaterialsApplied() {
    SGT_FeatureState state;
    if (GhOptimizeBridge_GetFeature(SGT_SETTING_MATERIALS, state)) s_materialApplied = (state.flags & SGT_FEATURE_APPLIED) != 0;
    return s_materialApplied;
}
void GhOptimizeBridge_HostEvent(unsigned phase, const char* map, bool dedicated, int maxClients, void* context) {
	if (!OwnerThread()) return;
#if defined(CLIENT_DLL)
    if(phase==SGT_PHASE_CLIENT_FRAME_START){TryAutoload();AutoloadFrame();}
#endif
    if (phase == SGT_PHASE_LEVEL_INIT) { ++s_generation; Q_strncpy(s_map, map ? map : "", sizeof(s_map)); s_dedicated = dedicated; s_maxClients = maxClients; }
    if (!GhOptimizeBridge_Attached()) return;
    SGT_HostEvent event;
    memset(&event, 0, sizeof(event)); event.size = sizeof(event); event.version = SGT_API_VERSION;
    event.role = kRole; event.phase = phase; event.map_name = s_map;
    event.dedicated = s_dedicated; event.max_clients = s_maxClients; event.generation = s_generation; event.context = context;
    s_provider->HostEvent(&event);
#ifndef CLIENT_DLL
    if (phase == SGT_PHASE_LEVEL_INIT && !dedicated) {
        SGT_FeatureState state;
        if (GhOptimizeBridge_GetFeature(SGT_SETTING_LOAD,state))
            GhVerify()->OnSgtLoadFeature(state.requested != 0 && (state.flags & SGT_FEATURE_AVAILABLE) != 0);
    }
#endif
}
#ifdef SGT_INTEGRATION_BUILD
bool GhOptimizeTrace_Enabled(){return s_traceApi&&s_traceApi->IsEnabled()!=0;}
uint32_t GhOptimizeTrace_Begin(const char*name,const char*detail,const char*file,unsigned line,unsigned flags){
    if(!s_traceApi||!s_traceApi->IsEnabled())return 0;
    // Keep the identifying filename when MSBuild supplies a long absolute path.
    // role + filename + caller line resolve against this build's source snapshot.
    const char*source=file;
    if(file)for(const char*p=file;*p;++p)if(*p=='\\'||*p=='/')source=p+1;
    return s_traceApi->Begin(kRole,name,detail,source,line,flags);
}
void GhOptimizeTrace_End(uint32_t token){if(token&&s_traceApi)s_traceApi->End(token);}
void GhOptimizeTrace_Mark(const char*name,const char*detail){if(s_traceApi&&s_traceApi->IsEnabled())s_traceApi->Mark(kRole,name,detail);}
void GhOptimizeTrace_Frame(unsigned flags,const char*map,int tick){if(s_traceApi&&s_traceApi->IsEnabled())s_traceApi->Frame(flags,map,tick);}
#endif
void GhOptimizeBridge_PreEvidence(unsigned phase, void* context) {
    if (!s_provider || !OwnerThread()) return;
    s_provider->Refresh();
    SGT_FeatureState state;
    if (GhOptimizeBridge_GetFeature(SGT_SETTING_MATERIALS, state)) FeatureState(NULL, &state);
    GhOptimizeBridge_HostEvent(phase, NULL, s_dedicated, s_maxClients, context);
}
bool GhOptimizeBridge_SoundscapeEnabled() {
    SGT_FeatureState state;
    return GhOptimizeBridge_Attached() && GhOptimizeBridge_GetFeature(kSoundSetting, state) && state.requested != 0 && (state.flags & SGT_FEATURE_AVAILABLE) != 0;
}
bool GhOptimizeBridge_SoundscapeKeep(const GhSoundscapeKey& key) {
    if (!GhOptimizeBridge_Attached()) return false;
    SGT_SoundscapeKey identity; ConvertKey(key, identity);
    return s_provider->SoundscapeKeep(kRole, &identity) > 0;
}
void GhOptimizeBridge_SoundscapeRemember(const GhSoundscapeKey& key) {
    if (!GhOptimizeBridge_Attached()) return;
    SGT_SoundscapeKey identity; ConvertKey(key, identity);
    s_provider->SoundscapeRemember(kRole, &identity);
}
void GhOptimizeBridge_SoundscapeForget() {
    if (s_provider && OwnerThread()) s_provider->SoundscapeForget(kRole);
}
