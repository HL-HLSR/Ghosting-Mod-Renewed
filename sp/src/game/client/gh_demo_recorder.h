#pragma once
// Compatibility/host shim only. Session state, queues and GHRD sealer live in
// sourceoptimizetool.dll. GHDemoRecorder003 keeps its original twelve slots.
#include "gh_demo_recording.h"
#include "gh_demo_bridge.h"
#include "gh_demo_rd.h"
#include "filesystem.h"
#include "tier0/threadtools.h"
#include "tier1/interface.h"
#include "tier1/utlvector.h"
#include "gh_demo_commands.h"
#include "gh_load_profile.h"
#include "sgt_host_bridge.h"
#ifdef WIN32
#include <wincrypt.h>
#pragma comment(lib,"advapi32.lib")
typedef HMODULE GhDemoModHandle;
typedef LONG GhDemoAtomic;
#define GH_DEMO_TLS __declspec(thread)
inline GhDemoAtomic GhDemoInc(volatile GhDemoAtomic* p) { return InterlockedIncrement(p); }
inline GhDemoAtomic GhDemoDec(volatile GhDemoAtomic* p) { return InterlockedDecrement(p); }
inline GhDemoAtomic GhDemoExch(volatile GhDemoAtomic* p, GhDemoAtomic v) { return InterlockedExchange(p, v); }
inline GhDemoAtomic GhDemoLoad(volatile GhDemoAtomic* p) { return InterlockedCompareExchange(p, 0, 0); }
inline void GhDemoYield() { Sleep(0); }
#else
#include <dlfcn.h>
#include <link.h>
#include <fcntl.h>
#include <unistd.h>
#include <sched.h>
#include <time.h>
typedef void* GhDemoModHandle;
typedef long GhDemoAtomic;
#define GH_DEMO_TLS __thread
inline GhDemoAtomic GhDemoInc(volatile GhDemoAtomic* p) { return __sync_add_and_fetch(p, 1); }
inline GhDemoAtomic GhDemoDec(volatile GhDemoAtomic* p) { return __sync_sub_and_fetch(p, 1); }
inline GhDemoAtomic GhDemoExch(volatile GhDemoAtomic* p, GhDemoAtomic v) { return __sync_lock_test_and_set(p, v); }
inline GhDemoAtomic GhDemoLoad(volatile GhDemoAtomic* p) { return __sync_val_compare_and_swap(p, 0, 0); }
inline void GhDemoYield() { sched_yield(); }
namespace GhDemoPosix {
struct FindCtx { const char* name; void* base; char path[1024]; };
inline int FindCb(struct dl_phdr_info* info, size_t, void* data) {
    FindCtx* c = static_cast<FindCtx*>(data);
    if (!info->dlpi_name || !info->dlpi_name[0]) return 0;
    const char* b = strrchr(info->dlpi_name, '/');
    b = b ? b + 1 : info->dlpi_name;
    if (strcmp(b, c->name) == 0) {
        c->base = (void*)info->dlpi_addr;
        Q_strncpy(c->path, info->dlpi_name, sizeof(c->path));
        return 1;
    }
    return 0;
}
inline void* FindModuleBase(const char* baseName) {
    FindCtx c; c.name = baseName; c.base = NULL; c.path[0] = 0;
    dl_iterate_phdr(FindCb, &c);
    return c.base;
}
inline void* AddressBase(const void* addr) {
    Dl_info info;
    return (addr && dladdr(addr, &info)) ? info.dli_fbase : NULL;
}
inline void* AcquireModuleRef(const void* addr) {
    Dl_info info;
    if (!addr || !dladdr(addr, &info) || !info.dli_fname || !info.dli_fname[0]) return NULL;
    return dlopen(info.dli_fname, RTLD_LAZY);
}
inline void ReleaseModuleRef(void* h) { if (h) dlclose(h); }
}
#endif

// One proxy lives in this translation unit. Track only this thread's active
// server readers so a callback may revoke itself without bypassing other
// threads. Each counted reader also owns a temporary module reference.
static GH_DEMO_TLS GhDemoAtomic s_GhDemoClockReadersHere = 0;

class CGhDemoRecorder : public IGhDemoRecorder, public IGhDemoBeginStatus {
    struct MainCall { void (*callback)(float); float value; GhDemoModHandle owner; unsigned epoch; };
    CThreadMutex m_mutex, m_clockMutex;
    SGT_DemoAPI m_api;
    void* m_instance;
    GhDemoModHandle m_provider;
    volatile GhDemoAtomic m_shutdown, m_calls, m_clockReaders, m_mainReaders;
    // GH_DEMO_BEGIN_*: why the last attach and the last Begin failed (main thread).
    int m_attachResult, m_beginResult;
    GhDemoClock m_clock;
    GhDemoModHandle m_clockOwner;
    unsigned m_clockEpoch;
    CUtlVector<MainCall> m_mainCalls;
    char m_build[64],m_clientSha[65],m_serverSha[65];
    struct Call {
        CGhDemoRecorder* owner; SGT_DemoAPI api; void* instance;
        explicit Call(CGhDemoRecorder* p):owner(p),instance(NULL) { AUTO_LOCK(p->m_mutex); if(p->m_instance&&!p->IsShutdown()) { api=p->m_api;instance=p->m_instance;GhDemoInc(&p->m_calls); } }
        ~Call() { if(instance)GhDemoDec(&owner->m_calls); }
    };
    struct ClockReaderLease {
        CGhDemoRecorder* owner; GhDemoModHandle module;
        explicit ClockReaderLease(CGhDemoRecorder* p):owner(p),module(NULL) {}
        // Called under m_clockMutex, before a revoker can observe zero readers.
        void Acquire(GhDemoModHandle reference) { module=reference;if(module) { ++s_GhDemoClockReadersHere;GhDemoInc(&owner->m_clockReaders); } }
        ~ClockReaderLease() {
            if(module) {
                --s_GhDemoClockReadersHere;GhDemoDec(&owner->m_clockReaders);
#ifdef WIN32
                FreeLibrary(module);
#else
                GhDemoPosix::ReleaseModuleRef(module);
#endif
            }
        }
    private:
        ClockReaderLease(const ClockReaderLease&);
        ClockReaderLease& operator=(const ClockReaderLease&);
    };
    bool ClockEpochValid(unsigned epoch) { AUTO_LOCK(m_clockMutex);return m_clockEpoch==epoch&&m_clock.runTime&&m_clock.hostTick; }
    bool IsShutdown() { return GhDemoLoad(&m_shutdown)!=0; }
    static GhDemoModHandle AddressModule(const void* address) {
#ifdef WIN32
        HMODULE module=NULL;
        if(address)GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)address,&module);
        return module;
#else
        return GhDemoPosix::AddressBase(address);
#endif
    }
    static GhDemoModHandle ServerModule() {
#ifdef WIN32
        return GetModuleHandleA("server.dll");
#else
        return GhDemoPosix::FindModuleBase("server.so");
#endif
    }
    static bool AcquireRefFromAddr(const void* address, GhDemoModHandle* out) {
        if(!out) return false; *out = NULL;
#ifdef WIN32
        return address && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,(LPCSTR)address,out) != 0;
#else
        *out = GhDemoPosix::AcquireModuleRef(address);
        return *out != NULL;
#endif
    }
    static void ReleaseRef(GhDemoModHandle ref) {
#ifdef WIN32
        if(ref) FreeLibrary(ref);
#else
        GhDemoPosix::ReleaseModuleRef(ref);
#endif
    }
    void ReleaseProviderReference() {
        GhDemoModHandle old=NULL;
        { AUTO_LOCK(m_mutex);if(!m_instance&&!m_calls) { old=m_provider;m_provider=NULL; } }
        ReleaseRef(old); // never inside an addon callback/active call
    }
    bool EnsureAttached() {
        if(!ThreadInMainThread())return false;
        ReleaseProviderReference();
        m_attachResult=GH_DEMO_BEGIN_NOT_READY; // shutting down, or a detached provider still in a call
        { AUTO_LOCK(m_mutex);if(IsShutdown())return false;if(m_instance)return true;if(m_provider)return false; }
        GhDemoModHandle module=(GhDemoModHandle)GhOptimizeBridge_ProviderModule(),reference=NULL;
        if(!module||!AcquireRefFromAddr((const void*)module,&reference)) { m_attachResult=GH_DEMO_BEGIN_NO_PROVIDER;return false; }
#ifdef WIN32
        SGT_GetDemoApiFn get=(SGT_GetDemoApiFn)GetProcAddress(reference,"SGT_GetDemoApi");
#else
        SGT_GetDemoApiFn get=(SGT_GetDemoApiFn)dlsym(reference,"SGT_GetDemoApi");
#endif
        SGT_DemoAPI api={};void* instance=NULL;
        if(!get||get(1,sizeof(api),&api)!=0||api.size!=sizeof(api)||api.version!=1||api.pointer_bytes!=sizeof(void*)||
            !api.Attach||!api.Detach||!api.Begin||!api.End||!api.Pump||!api.Notify||!api.AllowRecord||!api.ReadEvent||!api.ReportFinished||!api.SetIdentity||!api.Emit||!api.Status||!api.Chain||!api.ShutdownHost) { m_attachResult=GH_DEMO_BEGIN_OLD_PROVIDER;ReleaseRef(reference);return false; }
        SGT_DemoHost h={};h.size=sizeof(h);h.version=1;h.pointer_bytes=sizeof(void*);h.user=this;
        h.IsMain=HostMain;h.Now=HostNow;h.Snapshot=HostSnapshot;h.FileExists=HostFileExists;h.Dispatch=HostDispatch;
        h.QueueRecorded=HostQueue;h.ReadCvar=HostCvar;h.RandomBytes=HostRandom;h.BeforeSegment=HostBeforeSegment;h.Detached=HostDetached;
        if(api.Attach(&h,&instance)!=0) { ReleaseRef(reference);return false; }
        char build[64],client[65],server[65];
        { AUTO_LOCK(m_mutex);m_api=api;m_instance=instance;m_provider=reference;Q_strncpy(build,m_build,sizeof(build));Q_strncpy(client,m_clientSha,sizeof(client));Q_strncpy(server,m_serverSha,sizeof(server)); }
        api.SetIdentity(instance,build,client,server);
        return true;
    }
    void ReadClock(SGT_DemoSnapshot& s) {
        GhDemoClock clock={};unsigned epoch=0;ClockReaderLease lease(this);
        s.clock_valid=0;s.run_time=s.timer=0;s.host_tick=s.clock_epoch=0;
        { AUTO_LOCK(m_clockMutex);if(!m_clock.runTime||!m_clock.hostTick)return;GhDemoModHandle reference=NULL;
            if(!AcquireRefFromAddr((const void*)m_clock.runTime,&reference))return;
            clock=m_clock;epoch=m_clockEpoch;lease.Acquire(reference);
        }
        // A clock function can revoke its own registration. Do not call the
        // remaining pointers after such revocation or return a stale sample.
        if(!ClockEpochValid(epoch))return;const float run=clock.runTime();
        if(!ClockEpochValid(epoch))return;const float timer=clock.timer?clock.timer():0;
        if(!ClockEpochValid(epoch))return;const unsigned tick=clock.hostTick();
        { AUTO_LOCK(m_clockMutex);if(m_clockEpoch!=epoch||!m_clock.runTime||!m_clock.hostTick)return;
            s.run_time=run;s.timer=timer;s.host_tick=tick;s.clock_epoch=epoch;s.clock_valid=1;
        }
    }
    void PumpMainCalls() {
        int count;{AUTO_LOCK(m_clockMutex);count=m_mainCalls.Count();}
        for(int i=0;i<count;++i) {
            MainCall call={};bool run=false,server=false;ClockReaderLease lease(this);
            { AUTO_LOCK(m_clockMutex);if(!m_mainCalls.Count())break;call=m_mainCalls[0];m_mainCalls.Remove(0);
                server=call.owner==ServerModule();
                run=!server||(m_clockOwner==call.owner&&m_clock.runTime&&call.epoch==m_clockEpoch);
                if(run&&server) { GhDemoModHandle reference=NULL;
                    if(AcquireRefFromAddr((const void*)call.callback,&reference))lease.Acquire(reference);else run=false;
                }
                if(run)GhDemoInc(&m_mainReaders);
            }
            if(run) {
                struct MainReaderEnd { volatile GhDemoAtomic* readers;~MainReaderEnd(){GhDemoDec(readers);} } end={&m_mainReaders};(void)end;
                call.callback(call.value);
            }
        }
    }
    static uint32_t SGT_CALL HostMain(void*) { return ThreadInMainThread()?1u:0u; }
    static double SGT_CALL HostNow(void*) { return Plat_FloatTime(); }
    static int32_t SGT_CALL HostSnapshot(void* user,SGT_DemoSnapshot* s) {
        if(!ThreadInMainThread()||!s||s->size!=sizeof(*s))return SGT_DEMO_THREAD;
        memset(s,0,sizeof(*s));s->size=sizeof(*s);s->recording=engine->IsRecordingDemo();s->playing=engine->IsPlayingDemo();s->in_game=engine->IsInGame();
        s->demo_tick=s->recording?engine->GetDemoRecordingTick():0;s->monotonic_time=Plat_FloatTime();
        V_FileBase(engine->GetLevelName(),s->map,sizeof(s->map));
#ifdef WIN32
        FILETIME now;GetSystemTimeAsFileTime(&now);const uint64_t ft=((uint64_t)now.dwHighDateTime<<32)|now.dwLowDateTime;s->utc_milliseconds=ft/10000ULL-11644473600000ULL;
#else
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
        s->utc_milliseconds = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
#endif
        ((CGhDemoRecorder*)user)->ReadClock(*s);return 0;
    }
    static int32_t SGT_CALL HostFileExists(void*,const char* file) {
        if(!ThreadInMainThread()||!GhDemo::SafeFile(file))return SGT_DEMO_ARGUMENT;
        return filesystem->FileExists(file,"DEFAULT_WRITE_PATH")?1:0;
    }
    static int32_t SGT_CALL HostDispatch(void*,uint32_t operation,const char* name) {
        // cmd_source not located (an unknown engine build): GhDemoDispatch uses
        // the command buffer, as the in-mod recorder did, instead of recording no
        // demos at all (demos M11). The run notes it once, at Begin.
        if(!ThreadInMainThread())return SGT_DEMO_UNAVAILABLE;
        char command[200];
        if(operation==SGT_DEMO_RECORD) {
            char file[180];Q_snprintf(file,sizeof(file),"%s.dem",name?name:"");if(!GhDemo::SafeFile(file))return SGT_DEMO_ARGUMENT;
            Q_snprintf(command,sizeof(command),"record %s\n",name);GhLoadMark("client record issued");
        } else if(operation==SGT_DEMO_STOP)Q_strncpy(command,"stop",sizeof(command));else return SGT_DEMO_ARGUMENT;
        CGhLoadScope scope(operation==SGT_DEMO_STOP?"client engine stop (demo file closed)":"client engine record");
        return GhDemoDispatch(command)?SGT_DEMO_OK:SGT_DEMO_UNAVAILABLE;
    }
    static void SGT_CALL HostQueue(void*,const char* text) { if(ThreadInMainThread()&&text&&!Q_strncmp(text,"_ghrd ",6))engine->ClientCmd_Unrestricted(text); }
    static int32_t SGT_CALL HostCvar(void*,const char* name,char* out,uint32_t capacity) {
        if(!ThreadInMainThread()||!name||!out||!capacity)return 0;
        // Cache identities only for this client lifetime; server-owned cvars can
        // disappear, so resolve them at a segment boundary rather than retaining.
        ConVar* var=g_pCVar->FindVar(name);if(!var)return 0;Q_strncpy(out,var->GetString(),capacity);return 1;
    }
    static void SGT_CALL HostRandom(void*,unsigned char* out,uint32_t length) {
#ifdef WIN32
        HCRYPTPROV provider=0;bool ok=CryptAcquireContextA(&provider,NULL,NULL,PROV_RSA_AES,CRYPT_VERIFYCONTEXT)&&CryptGenRandom(provider,length,out);
        if(provider)CryptReleaseContext(provider,0);
        if(!ok) { LARGE_INTEGER counter;QueryPerformanceCounter(&counter);GhCrypto::Sha256 h;h.Update(&counter,sizeof(counter));DWORD pid=GetCurrentProcessId();h.Update(&pid,sizeof(pid));unsigned char digest[32];h.Final(digest);memcpy(out,digest,length<32?length:32); }
#else
        bool ok = false;
        int fd = open("/dev/urandom", O_RDONLY);
        if (fd >= 0) {
            uint32_t got = 0;
            while (got < length) {
                ssize_t r = read(fd, out + got, length - got);
                if (r <= 0) break;
                got += (uint32_t)r;
            }
            close(fd);
            ok = (got == length);
        }
        if (!ok) {
            struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
            pid_t pid = getpid();
            GhCrypto::Sha256 h; h.Update(&ts, sizeof(ts)); h.Update(&pid, sizeof(pid));
            unsigned char digest[32]; h.Final(digest);
            memcpy(out, digest, length < 32 ? length : 32);
        }
#endif
    }
    static void SGT_CALL HostBeforeSegment(void*) { GhOptimizeBridge_PreEvidence(SGT_PHASE_SEGMENT_BEGIN); }
    static void SGT_CALL HostDetached(void* user) { CGhDemoRecorder* self=(CGhDemoRecorder*)user;AUTO_LOCK(self->m_mutex);self->m_instance=NULL;memset(&self->m_api,0,sizeof(self->m_api)); }
    SGT_DemoStatus Status() {
        SGT_DemoStatus s={};s.size=sizeof(s);Call c(this);if(c.instance)c.api.Status(c.instance,&s);return s;
    }
public:
    CGhDemoRecorder():m_instance(NULL),m_provider(NULL),m_shutdown(false),m_calls(0),m_clockReaders(0),m_mainReaders(0),
        m_attachResult(GH_DEMO_BEGIN_UNKNOWN),m_beginResult(GH_DEMO_BEGIN_UNKNOWN),m_clockOwner(NULL),m_clockEpoch(0) {
        memset(&m_api,0,sizeof(m_api));memset(&m_clock,0,sizeof(m_clock));m_build[0]=m_clientSha[0]=m_serverSha[0]=0;
    }
    bool Begin(const char* stem) {
        if(!ThreadInMainThread()) { m_beginResult=GH_DEMO_BEGIN_NOT_READY;return false; }
        EnsureAttached();Call c(this);
        if(!c.instance)m_beginResult=m_attachResult==GH_DEMO_BEGIN_UNKNOWN?GH_DEMO_BEGIN_NOT_READY:m_attachResult;
        else {
            char request[80];
            if(!(c.api.capabilities&SGT_DEMO_CAP_SESSION_FOLDER)||!GhDemoPath::SessionFolder(stem)) {
                m_beginResult=GH_DEMO_BEGIN_REFUSED;return false;
            }
            Q_snprintf(request,sizeof(request),"demos/%s",stem);
            const int32_t result=c.api.Begin(c.instance,request);
            m_beginResult=result==SGT_DEMO_OK?GH_DEMO_BEGIN_OK:result==SGT_DEMO_BUSY?GH_DEMO_BEGIN_BUSY:GH_DEMO_BEGIN_REFUSED;
        }
        return m_beginResult==GH_DEMO_BEGIN_OK;
    }
    // IGhDemoBeginStatus (the server reads it right after a failed Begin).
    int LastBeginResult() { return m_beginResult; }
    bool SynchronousNativeCommands() { return !ThreadInMainThread()||GhDemoCmd::CmdSource()!=NULL; }
    bool End(bool immediate) { Call c(this);return !c.instance||c.api.End(c.instance,immediate?1u:0u)==0; }
    void Update() { UpdateJoining(false); }
    bool ReadEvent(GhDemoEvent* event) {
        if(!event)return false;Call c(this);SGT_DemoEvent e={};if(!c.instance||c.api.ReadEvent(c.instance,&e)!=0)return false;
        memset(event,0,sizeof(*event));event->kind=e.kind;Q_strncpy(event->file,e.file,sizeof(event->file));Q_strncpy(event->map,e.map,sizeof(event->map));Q_strncpy(event->detail,e.detail,sizeof(event->detail));event->runTime=e.run_time;event->hostTick=e.host_tick;event->demoTicks=e.demo_ticks;return true;
    }
    bool ScheduleMain(void (*callback)(float),float value) {
        if(!callback)return false;GhDemoModHandle owner=AddressModule((const void*)callback);GhDemoModHandle client=AddressModule((const void*)&HostMain),server=ServerModule();
        if(!owner||(owner!=client&&owner!=server))return false;
        AUTO_LOCK(m_clockMutex);if(IsShutdown()||(owner==server&&(!m_clock.runTime||m_clockOwner!=server)))return false;
        for(int i=0;i<m_mainCalls.Count();++i)if(m_mainCalls[i].callback==callback&&m_mainCalls[i].value==value)return true;
        if(m_mainCalls.Count()>=8)return false;MainCall call={callback,value,owner,m_clockEpoch};m_mainCalls.AddToTail(call);return true;
    }
    void ReportFinished() { Call c(this);if(c.instance)c.api.ReportFinished(c.instance); }
    void SetClock(const GhDemoClock* clock) {
        GhDemoClock copy={};GhDemoModHandle owner=NULL;unsigned transaction=0;
        if(clock) { copy=*clock;owner=AddressModule((const void*)copy.runTime);GhDemoModHandle server=ServerModule();
            if(!owner||owner!=server||AddressModule((const void*)copy.hostTick)!=owner||(copy.timer&&AddressModule((const void*)copy.timer)!=owner)) { Warning("[GH demos] Rejected a clock outside the current server module.\n");memset(&copy,0,sizeof(copy));owner=NULL; } }
        { AUTO_LOCK(m_clockMutex);GhDemoModHandle old=m_clockOwner;memset(&m_clock,0,sizeof(m_clock));m_clockOwner=NULL;transaction=++m_clockEpoch;
            for(int i=m_mainCalls.Count()-1;i>=0;--i)if(m_mainCalls[i].owner==old)m_mainCalls.Remove(i);
        }
        // Never hold a transaction lock while waiting: another thread may be
        // revoking while this reader calls SetClock(NULL) from inside itself.
        // Own readers cannot finish until this call returns; their module
        // leases remain held by the outer callback scopes until they do.
        const GhDemoAtomic ownReaders=s_GhDemoClockReadersHere;
        while(GhDemoLoad(&m_clockReaders)>ownReaders)GhDemoYield();
        if(clock&&owner) { AUTO_LOCK(m_clockMutex);if(m_clockEpoch==transaction&&!IsShutdown()) { m_clock=copy;m_clockOwner=owner; } }
    }
    void SetIdentity(const char* b,const char* client,const char* server) {
        { AUTO_LOCK(m_mutex);Q_strncpy(m_build,b?b:"",sizeof(m_build));Q_strncpy(m_clientSha,client?client:"",sizeof(m_clientSha));Q_strncpy(m_serverSha,server?server:"",sizeof(m_serverSha)); }
        Call c(this);if(c.instance)c.api.SetIdentity(c.instance,b,client,server);
    }
    bool Emit(unsigned type,const unsigned char* body,int length) { if(length<0)return false;Call c(this);return c.instance&&c.api.Emit(c.instance,type,body,(uint32_t)length)==0; }
    bool Active() { return Status().active!=0; }
    int SegmentCount() { return (int)Status().segments; }
    void GetChain(unsigned char runId[16],unsigned* records,unsigned char lastMac[16]) {
        SGT_DemoChain chain={};Call c(this);if(c.instance)c.api.Chain(c.instance,&chain);if(runId)memcpy(runId,chain.run_id,16);if(records)*records=chain.records;if(lastMac)memcpy(lastMac,chain.last_mac,16);
    }
    bool ReportPending() { return Status().report_pending!=0; }
    bool AllowRecord() { Call c(this);return !c.instance||c.api.AllowRecord(c.instance)!=0; }
    void OnHudReset() { Call c(this);if(c.instance)c.api.Notify(c.instance,SGT_DEMO_HUD_RESET,NULL); }
    void OnLevelShutdown() { Call c(this);if(c.instance)c.api.Notify(c.instance,SGT_DEMO_LEVEL_SHUTDOWN,NULL); }
    void OnDelivered(const char* text) { Call c(this);if(c.instance)c.api.Notify(c.instance,SGT_DEMO_DELIVERED,text); }
    void UpdateJoining(bool joining,bool pumpCalls=true) {
        if(!ThreadInMainThread())return;EnsureAttached();if(pumpCalls)PumpMainCalls();Call c(this);if(c.instance)c.api.Pump(c.instance,joining?1u:0u);
    }
    void ShutdownAddon() {
        if(!ThreadInMainThread())return;
        End(true);SetClock(NULL);
        GhDemoExch(&m_shutdown,1);
        { AUTO_LOCK(m_clockMutex);m_mainCalls.RemoveAll(); }
        SGT_DemoAPI api={};void* instance=NULL;
        { AUTO_LOCK(m_mutex);api=m_api;instance=m_instance; }
        while(GhDemoLoad(&m_calls)||GhDemoLoad(&m_mainReaders))GhDemoYield();
        if(instance&&api.ShutdownHost(instance)!=0)Warning("[GH demos] Client shutdown abandoned unfinished demo evidence or native closure.\n");
        ReleaseProviderReference();
    }
};
static CGhDemoRecorder g_GhDemoRecorder;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CGhDemoRecorder,IGhDemoRecorder,GH_DEMO_INTERFACE,g_GhDemoRecorder);
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CGhDemoRecorder,IGhDemoBeginStatus,GH_DEMO_BEGIN_STATUS_INTERFACE,g_GhDemoRecorder);
// Exactly one carrier registration remains client-side. It must be recorded.
void GhDemoRuntimeDataPlayback(const char* chunk);
CON_COMMAND_F(_ghrd,"",FCVAR_HIDDEN) {
    if(args.ArgC()!=2)return;
    if(engine->IsPlayingDemo()) { GhDemoRuntimeDataPlayback(args.Arg(1));return; }
    if(engine->IsRecordingDemo())g_GhDemoRecorder.OnDelivered(args.Arg(1));
}
