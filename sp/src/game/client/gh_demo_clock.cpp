#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <mutex>
#include "gh_win_sync.h"
#include <string.h>
#include <stdio.h>
#include "gh_crypto.h"
#include "gh_demo_clock.h"
#include "gh_demo_clock_policy.h"

// Moved from sourceoptimizetool.dll (src/demo/recording_clock.cpp) with the demo
// recorder; the guards are unchanged. The 4th engine.dll site the mod writes
// (gh_engine_patches.h): CDemoRecorder vtable slot 1 at engine+0x2eff08.
namespace sgt { namespace demo_clock {
namespace {
// Shipped engine.dll SHA-256 8b926f...20de46, inspected from PE RTTI and
// dumpbin, with method identities checked against public SDK interfaces.
// No engine source is used. See sourceoptimizetool's docs/DEMO_RECORDING_CLOCK.md
// (its git history, a38d812).
const unsigned kRecorder=0x3b50f0,kTable=0x2eff04,kTick=0xa4560;
const unsigned kHostTick=0x6125f8,kServerState=0x5c7884,kClients=0x452920;
const unsigned kTickStart=0x540,kRecording=0x64a;
typedef int(__thiscall* NativeTick)(void*);
struct Runtime {
    GhMutex mutex;
    unsigned char* engine;
    NativeTick original;
    HANDLE file;
    HMODULE engine_reference;
    DWORD owner;
    bool installed,owned;
    const char* error;
    char error_detail[192];
    int anchor_native,anchor_host,anchor_start;
    Projection clock;
    Runtime():engine(NULL),original(NULL),file(INVALID_HANDLE_VALUE),engine_reference(NULL),owner(0),installed(false),owned(false),error(NULL),anchor_native(0),anchor_host(0),anchor_start(0) { error_detail[0]=0; }
};
Runtime& State() {
    // The native table thunk can still run after normal CRT teardown begins
    // (pinned when Uninstall finds a foreign hook on top), including in
    // pass-through mode after Disarm. Its state and lock intentionally live
    // until the process ends; neither may be destroyed.
    static Runtime* state=new Runtime;return *state;
}

bool ImageRange(const unsigned char* module,const void* address,size_t length) {
    if(!module||!address||!length)return false;
    const uintptr_t begin=reinterpret_cast<uintptr_t>(address),end=begin+length;
    if(end<begin)return false;
    uintptr_t at=begin;
    while(at<end) {
        MEMORY_BASIC_INFORMATION region={};
        if(VirtualQuery(reinterpret_cast<const void*>(at),&region,sizeof(region))!=sizeof(region)||
           region.AllocationBase!=module||region.Type!=MEM_IMAGE||region.State!=MEM_COMMIT||
           (region.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
        const uintptr_t next=reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize;
        if(next<=at)return false;at=next;
    }
    return true;
}
bool Readable(const void* address,size_t length) {
    const uintptr_t begin=reinterpret_cast<uintptr_t>(address),end=begin+length;
    if(!begin||end<begin)return false;
    uintptr_t at=begin;
    while(at<end) {
        MEMORY_BASIC_INFORMATION region={};
        if(VirtualQuery(reinterpret_cast<const void*>(at),&region,sizeof(region))!=sizeof(region)||region.State!=MEM_COMMIT||
           (region.Protect&(PAGE_GUARD|PAGE_NOACCESS))||!(region.Protect&(PAGE_READONLY|PAGE_READWRITE|PAGE_WRITECOPY|
           PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))return false;
        const uintptr_t next=reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize;
        if(next<=at)return false;at=next;
    }
    return true;
}
void Address(unsigned char* bytes,unsigned offset,const unsigned char* base,unsigned rva) {
    const uint32_t value=uint32_t(reinterpret_cast<uintptr_t>(base)+rva);
    memcpy(bytes+offset,&value,sizeof(value));
}
bool Context(unsigned char* engine) {
    unsigned char tick[]={0x83,0x3d,0x20,0x29,0x45,0x10,0x01,0x56,0x8b,0xf1,0x7e,0x1f,
        0xdd,0x05,0xc0,0xe1,0x62,0x10,0xd8,0x35,0x7c,0x19,0x61,0x10,0xd8,0x05,0x84,0x78,0x2e,0x10,
        0xe8,0xcd,0x8a,0x21,0x00,0x2b,0x86,0x40,0x05,0x00,0x00,0x5e,0xc3,
        0xa1,0xbc,0x28,0x45,0x10,0x2b,0x86,0x40,0x05,0x00,0x00,0x5e,0xc3};
    Address(tick,2,engine,kClients);Address(tick,14,engine,0x62e1c0);
    Address(tick,20,engine,0x61197c);Address(tick,26,engine,0x2e7884);Address(tick,44,engine,0x4528bc);
    unsigned char host[]={0xa1,0xf8,0x25,0x61,0x10,0xc3};Address(host,1,engine,kHostTick);
    unsigned char paused[]={0x33,0xc0,0x83,0x3d,0x84,0x78,0x5c,0x10,0x03,0x0f,0x94,0xc0,0xc3};Address(paused,4,engine,kServerState);
    const unsigned char file_open[]={0x8b,0x81,0x34,0x05,0x00,0x00,0x85,0xc0,0x74,0x09,
        0x80,0x78,0x14,0x00,0x75,0x03,0xb0,0x01,0xc3,0x32,0xc0,0xc3};
    const unsigned slots[]={0x1e5c00,kTick,0xa5e80,0xa5b90,0xa4fa0,0x3e3d0,0x3e3d0,0xa63c0,
        0xa5940,0xa5a60,0xa5980,0xa59b0,0x198480,0xa59e0,0xa5ae0};
    if(!ImageRange(engine,engine+kRecorder,kRecording+1)||!ImageRange(engine,engine+kTable,sizeof(slots))||
       !ImageRange(engine,engine+kTick,sizeof(tick))||!ImageRange(engine,engine+0x190280,sizeof(host))||
       !ImageRange(engine,engine+0x158280,sizeof(paused))||!ImageRange(engine,engine+0xe3f40,sizeof(file_open))||!ImageRange(engine,engine+kHostTick,4)||
       !ImageRange(engine,engine+kClients,4)||!ImageRange(engine,engine+kServerState,4))return false;
    if(memcmp(engine+kTick,tick,sizeof(tick))||memcmp(engine+0x190280,host,sizeof(host))||
       memcmp(engine+0x158280,paused,sizeof(paused))||memcmp(engine+0xe3f40,file_open,sizeof(file_open))||
       *reinterpret_cast<void***>(engine+kRecorder)!=reinterpret_cast<void**>(engine+kTable))return false;
    for(unsigned i=0;i<sizeof(slots)/sizeof(slots[0]);++i) {
        if(i==1)continue; // its separate exact original/owned check is atomic
        if(*reinterpret_cast<void**>(engine+kTable+i*4)!=engine+slots[i])return false;
    }
    return true;
}
bool LockExactFile(unsigned char* engine,HANDLE& locked) {
    wchar_t path[32768];const DWORD length=GetModuleFileNameW(reinterpret_cast<HMODULE>(engine),path,sizeof(path)/sizeof(path[0]));
    if(!length||length>=sizeof(path)/sizeof(path[0]))return false;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file==INVALID_HANDLE_VALUE)return false;
    LARGE_INTEGER size={};bool okay=GetFileSizeEx(file,&size)&&size.QuadPart==4210176;
    GhCrypto::Sha256 sha;unsigned char buffer[16384];DWORD count=0;
    while(okay) {
        if(!ReadFile(file,buffer,sizeof(buffer),&count,NULL)) { okay=false;break; }
        if(!count)break;sha.Update(buffer,count);
    }
    unsigned char actual[32],expected[32];sha.Final(actual);
    okay=okay&&GhCrypto::FromHex("8b926f2832555354ea40a73aa607762605323b119c27453e80ed1b865920de46",expected,32)&&!memcmp(actual,expected,32);
    if(!okay) { CloseHandle(file);return false; }
    locked=file;return true;
}
void Fail(Runtime& state,const char* error) { state.owned=false;state.clock.Disarm();if(!state.error)state.error=error; }

int __fastcall Tick(void* recorder,void*) {
    Runtime& state=State();std::lock_guard<GhMutex> lock(state.mutex);
    const int native=state.original(recorder);
    if(!state.owned||GetCurrentThreadId()!=state.owner||recorder!=state.engine+kRecorder)return native;
    if(GetModuleHandleW(L"engine.dll")!=reinterpret_cast<HMODULE>(state.engine)||
       *reinterpret_cast<void**>(state.engine+kTable+4)!=reinterpret_cast<void*>(&Tick)) {
        Fail(state,"Native demo clock ownership changed");return native;
    }
    if(!state.engine[kRecorder+kRecording])return native;
    // StartRecording sets its recording flag several host ticks before
    // StartupDemoFile opens the file and initializes [recorder+0x540]. A host
    // Snapshot can query in that pending phase: it must remain unanchored.
    const unsigned char* file_buffer=*reinterpret_cast<unsigned char**>(state.engine+kRecorder+0x538);
    if(!file_buffer)return native;
    if(!Readable(file_buffer,0x15)) { Fail(state,"Native demo file buffer is unreadable");return native; }
    if(file_buffer[0x14])return native; // exact CDemoFile::IsOpen predicate
    if(!state.clock.Ready()&&native!=0)return native;
    const int server_state=*reinterpret_cast<int*>(state.engine+kServerState);
    if(*reinterpret_cast<int*>(state.engine+kClients)!=1||(server_state!=2&&server_state!=3)) {
        Fail(state,"Native demo clock left its single-player server context");return native;
    }
    const int host=*reinterpret_cast<int*>(state.engine+kHostTick),start=*reinterpret_cast<int*>(state.engine+kRecorder+kTickStart);
    const bool was_ready=state.clock.Ready();
    const int projected=state.clock.Read(native,host,start);
    if(!was_ready&&state.clock.Ready()) { state.anchor_native=native;state.anchor_host=host;state.anchor_start=start; }
    if(state.clock.Failed()) {
        sprintf_s(state.error_detail,"Native demo clock epoch invalid: tick/host/start %d/%d/%d, anchor %d/%d/%d",native,host,start,
            state.anchor_native,state.anchor_host,state.anchor_start);
        Fail(state,state.error_detail);
    }
    return projected;
}
bool Install(Runtime& state,unsigned char* engine) {
    if(state.installed)return state.engine==engine&&Context(engine)&&
        *reinterpret_cast<void**>(engine+kTable+4)==reinterpret_cast<void*>(&Tick);
    if(!Context(engine)||*reinterpret_cast<void**>(engine+kTable+4)!=engine+kTick)return false;
    HANDLE locked=INVALID_HANDLE_VALUE;if(!LockExactFile(engine,locked))return false;
    // No pin here: Uninstall puts the slot back at client.dll shutdown.
    HMODULE engine_reference=NULL;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,reinterpret_cast<LPCWSTR>(engine),&engine_reference)) {
        CloseHandle(locked);return false;
    }
    void** slot=reinterpret_cast<void**>(engine+kTable+4);DWORD old=0,ignored=0;
    if(!VirtualProtect(slot,sizeof(*slot),PAGE_READWRITE,&old)) { CloseHandle(locked);FreeLibrary(engine_reference);return false; }
    state.engine=engine;state.original=reinterpret_cast<NativeTick>(engine+kTick);state.file=locked;state.engine_reference=engine_reference;
    void* previous=InterlockedCompareExchangePointer(slot,reinterpret_cast<void*>(&Tick),engine+kTick);
    const bool protected_again=VirtualProtect(slot,sizeof(*slot),old,&ignored)!=FALSE;
    state.installed=previous==engine+kTick;
    if(!state.installed) { CloseHandle(state.file);state.file=INVALID_HANDLE_VALUE;FreeLibrary(state.engine_reference);state.engine_reference=NULL; }
    return state.installed&&protected_again;
}
}

int Arm() {
    Runtime& state=State();std::lock_guard<GhMutex> lock(state.mutex);
    const DWORD thread=GetCurrentThreadId();
    if(state.owner&&state.owner!=thread) { state.error="Native demo clock requested off its owner thread";return -1; }
    state.owned=false;state.clock.Disarm();state.error=NULL;
    unsigned char* engine=reinterpret_cast<unsigned char*>(GetModuleHandleW(L"engine.dll"));
    if(!engine)return 0; // standalone ABI fixtures have no native engine
    if(!Install(state,engine)) { state.error="Native demo clock exact engine guard refused";return -1; }
    state.owner=thread;state.clock.Arm();state.owned=true;return 1;
}
void Disarm() { Runtime& state=State();std::lock_guard<GhMutex> lock(state.mutex);state.owned=false;state.clock.Disarm(); }
const char* ReadError() { Runtime& state=State();std::lock_guard<GhMutex> lock(state.mutex);const char* error=state.error;state.error=NULL;return error; }
void Uninstall() {
    Runtime& state=State();
    {
        std::lock_guard<GhMutex> lock(state.mutex);
        state.owned=false;state.clock.Disarm();
        if(!state.installed)return;
        void** slot=reinterpret_cast<void**>(state.engine+kTable+4);DWORD old=0,ignored=0;bool restored=false;
        if(VirtualProtect(slot,sizeof(*slot),PAGE_READWRITE,&old)) {
            // Only our own pointer goes back: a hook installed on top of ours stays.
            restored=InterlockedCompareExchangePointer(slot,state.engine+kTick,reinterpret_cast<void*>(&Tick))==reinterpret_cast<void*>(&Tick);
            VirtualProtect(slot,sizeof(*slot),old,&ignored);
        }
        if(!restored) {
            // Someone may still call through to Tick: keep this DLL (and the state) resident.
            HMODULE resident=NULL;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&Tick),&resident);
            return;
        }
        CloseHandle(state.file);state.file=INVALID_HANDLE_VALUE;
        FreeLibrary(state.engine_reference);state.engine_reference=NULL;state.installed=false;
    }
    // A Tick that read the slot before the swap may still be waiting on the lock: let it finish.
    std::lock_guard<GhMutex> drain(state.mutex);
}
}}
#else
#include <stddef.h>
#include "gh_demo_clock.h"

namespace sgt { namespace demo_clock {
int Arm() { return 0; }
void Disarm() {}
const char* ReadError() { return NULL; }
void Uninstall() {}
}}
#endif
