// The native demo recorder (SGT_DemoAPI v1 provider), moved from
// sourceoptimizetool.dll (src/demo/demo_recorder.cpp) into client.dll; the host
// side is gh_demo_recorder.h. Plain C++ with exceptions, no cbase.h (client_base.vpc).
// The GHRD chain MAC comes from the verification module (GhRd::SealMac); without
// it the records carry a zero MAC.
#include "gh_demo_bridge.h"
#include "gh_demo_rd.h"
#include "gh_demo_paths.h"
#include "gh_demo_clock.h"
#include <mutex>
#include "gh_win_sync.h"
#include <vector>
#include <deque>
#include <string>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include <new>
#include <memory>

#ifndef _WIN32
template<size_t N>
static int sprintf_s(char (&buf)[N], const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, N, fmt, ap);
    va_end(ap);
    if (N > 0) buf[N - 1] = 0;
    return r;
}
#endif

namespace {
template<size_t N> void Copy(char (&out)[N], const char* in) {
    if(!in) in=""; size_t n=strlen(in); if(n>=N)n=N-1;
    memcpy(out,in,n); out[n]=0;
}
bool SafeStem(const char* p) {
    return GhDemoPath::SafeStem(p);
}
// v4.3 GhRd::kWatchedCvars: security-relevant cvars captured in every SEGMENT_BEGIN.
// Unregistered names are skipped.
const char* const kWatchedCvars[] = {
    "sv_cheats", "host_timescale", "host_framerate", "fps_max", "sv_airaccelerate",
    "sv_accelerate", "sv_friction", "sv_gravity", "sv_maxspeed", "sv_stopspeed",
    "sv_maxvelocity", "sv_stepsize", "sv_bounce", "sv_wateraccelerate",
    "sv_allow_wait_command", "demo_recordcommands", "mat_dxlevel", "cl_cmdrate", "cl_updaterate",
    "sv_noclipspeed", "sv_noclipaccelerate", "phys_timescale", "sv_pausable", "gh_optimize_load",
    "gh_fast_reconnect", "gh_fast_load_materials", "_gh_fast_load_materials_applied",
    "gh_fast_load_soundscapes", "gh_fast_load_cl_soundscapes",
    "gh_optimize_ambient", "_gh_optimize_ambient_applied",
    "gh_optimize_draw", "_gh_optimize_draw_applied",
    "gh_optimize_lightmaps", "_gh_optimize_lightmaps_applied",
    "gh_optimize_restore_memory", "_gh_optimize_restore_memory_applied",
    "gh_optimize_shader_reset", "_gh_optimize_shader_reset_applied",
    "_gh_optimize_shader_reset_calls",
    "_gh_optimize_resident_effects", "_gh_optimize_provider_attached",
    "_gh_optimize_ambient_reused", "_gh_optimize_lightmaps_reused", "_gh_optimize_draw_changes",
    "gh_optimize_trace", "gh_optimize_trace_threshold_ms",
    "gh_optimize_viewmodel_restore",
    "_gh_truehl1", "cl_autojump",
};
const unsigned kDetDataDropped=7; // v4.3 GhRd::DET_DATA_DROPPED
// v4.3 GhRd::Sealer, its MAC from GhRd::SealMac (zero when no module seals).
class ChainSealer {
    unsigned seq_; unsigned char prev_[GhRd::MAC_BYTES];
public:
    ChainSealer() { Reset(); }
    void Reset() { seq_=0;memset(prev_,0,sizeof(prev_)); }
    unsigned NextSeq() const { return seq_; }
    const unsigned char* LastMac() const { return prev_; }
    // The complete record (type, len, body, mac). Returns its size or 0.
    size_t Seal(unsigned type,const unsigned char* body,size_t length,unsigned char* out,size_t capacity,unsigned* seq) {
        const size_t total=3+length+GhRd::MAC_BYTES;
        if(length>0xffff||total>capacity||total>(size_t)GhRd::MAX_RECORD)return 0;
        out[0]=(unsigned char)type;out[1]=(unsigned char)length;out[2]=(unsigned char)(length>>8);
        if(length)memcpy(out+3,body,length);
        unsigned char mac[GhRd::MAC_BYTES];
        if(!GhRd::SealMac(prev_,seq_,out,3+length,mac))memset(mac,0,sizeof(mac));
        memcpy(out+3+length,mac,GhRd::MAC_BYTES);memcpy(prev_,mac,GhRd::MAC_BYTES);
        *seq=seq_++;return total;
    }
};
struct Pending { uint32_t type; std::vector<unsigned char> body; };
struct Inflight { std::string text; double issued; unsigned tries; };
struct Notice { uint32_t kind; SGT_DemoSnapshot sample; };
struct Cvar { std::string name,value; };

class Recorder {
    SGT_DemoHost host_;
    GhMutex mutex_;
    SGT_DemoSnapshot sample_;
    bool have_sample_,active_,open_,requested_,issuing_,foreign_,stop_pending_,overflow_,report_pending_;
    bool need_begin_,ending_,immediate_,pumping_,rd_overflow_,stop_error_,beginning_;
    unsigned segment_,attempt_,split_,last_tick_,rd_dropped_;
    double next_attempt_,requested_at_,end_deadline_;
    bool folder_;char stem_[65],pending_[128],file_[160],build_[64],map_[32];
    unsigned char run_id_[16],client_sha_[32],server_sha_[32];
    ChainSealer sealer_;
    std::deque<SGT_DemoEvent> events_;
    std::deque<Pending> queue_;
    std::vector<Inflight> inflight_;
    std::vector<Notice> notices_;
    void Push(int kind,const char* file,const char* detail) {
        if(events_.size()>=8191) { overflow_=true; return; }
        SGT_DemoEvent e={}; e.kind=kind; Copy(e.file,file); Copy(e.map,map_); Copy(e.detail,detail);
        e.run_time=sample_.clock_valid?sample_.run_time:0; e.host_tick=sample_.clock_valid?sample_.host_tick:0;
        e.demo_ticks=(int32_t)last_tick_; events_.push_back(e);
    }
    void Closed() { sgt::demo_clock::Disarm();if(open_) { open_=false;need_begin_=false;Push(SGT_DEMO_CLOSED,file_,""); } }
    void Opened() {
        const bool split=open_;
        if(split) { Push(SGT_DEMO_ERROR,file_,"Engine split the demo; segment closed by the engine");Closed();++split_;sprintf_s(file_,"%s_%u.dem",pending_,split_+1); }
        else { split_=0;sprintf_s(file_,"%s.dem",pending_); }
        ++segment_;open_=true;need_begin_=true;last_tick_=0;
        for(size_t i=0;i<inflight_.size();++i)inflight_[i].issued=0;
        Push(SGT_DEMO_STARTED,file_,"");
        if(!sample_.clock_valid)Push(SGT_DEMO_ERROR,file_,"Server run clock is unavailable");
        // An implicit engine split has already written a successor before its
        // HUD reset arrives. Do not claim a new clock epoch from that generic
        // notice. Close it with the explicit split error, then issue a fresh
        // owned record operation on the next Pump.
        if(split) { stop_pending_=true;next_attempt_=0; }
    }
    void Observe(const SGT_DemoSnapshot& s) { sample_=s;have_sample_=true;if(s.in_game&&!s.playing)Copy(map_,s.map); }
    void ApplyNotices() {
        for(size_t i=0;i<notices_.size();++i) {
            const Notice& n=notices_[i];Observe(n.sample);
            if(n.kind==SGT_DEMO_HUD_RESET) {
                if(!sample_.recording)continue;
                if(!active_||!requested_) { sgt::demo_clock::Disarm();if(active_&&!foreign_) { foreign_=true;Push(SGT_DEMO_ERROR,"","Another demo recording was started during the session"); } }
                else Opened();
            } else if(n.kind==SGT_DEMO_LEVEL_SHUTDOWN&&active_&&requested_&&!foreign_) { stop_pending_=true;next_attempt_=0; }
        }
        notices_.clear();
    }
    bool Snapshot(SGT_DemoSnapshot& s) {
        memset(&s,0,sizeof(s));s.size=sizeof(s);
        return host_.Snapshot(host_.user,&s)==SGT_DEMO_OK;
    }
    void StopOwned() {
        bool stop=false; SGT_DemoSnapshot s;
        { std::lock_guard<GhMutex> lock(mutex_);stop=stop_pending_&&sample_.recording; }
        int32_t result=SGT_DEMO_OK;
        if(stop) result=host_.Dispatch(host_.user,SGT_DEMO_STOP,"");
        if(!Snapshot(s))return;
        std::lock_guard<GhMutex> lock(mutex_);Observe(s);ApplyNotices();
        if(!stop_pending_)return;
        if(!sample_.recording) { sgt::demo_clock::Disarm();Closed();stop_pending_=requested_=stop_error_=false; }
        else if(result!=SGT_DEMO_OK&&!stop_error_) { stop_error_=true;Push(SGT_DEMO_ERROR,file_,"Synchronous native stop is unavailable; segment remains open"); }
    }
    bool Seal(uint32_t type,const unsigned char* body,size_t length) {
        unsigned char record[GhRd::MAX_RECORD];unsigned seq=0;
        size_t n=sealer_.Seal(type,body,length,record,sizeof(record),&seq);if(!n)return false;
        const int parts=GhRd::ChunkCount(n);
        for(int part=0;part<parts;++part) { char text[GhRd::MAX_COMMAND];if(!GhRd::BuildCommand(record,n,seq,part,text,sizeof(text)))return false;
            Inflight x;x.text=text;x.issued=0;x.tries=0;inflight_.push_back(x); }
        return true;
    }
    void SegmentBegin(const std::vector<Cvar>& cvars) {
        GhRd::Writer w;w.Bytes(run_id_,16);w.U16(segment_);w.Str8(file_);w.Str8(sample_.map);
        Copy(map_,sample_.map);w.F32(sample_.run_time);w.U32(sample_.host_tick);w.U64(sample_.utc_milliseconds);
        w.Bytes(sealer_.LastMac(),GhRd::MAC_BYTES);w.Str8(build_);w.Bytes(client_sha_,32);w.Bytes(server_sha_,32);
        w.U8((unsigned)cvars.size());for(size_t i=0;i<cvars.size();++i) { w.Str8(cvars[i].name.c_str());w.Str8(cvars[i].value.c_str()); }
        if(!w.Ok()||!Seal(GhRd::SEGMENT_BEGIN,w.Data(),w.Size()))Push(SGT_DEMO_ERROR,file_,"Could not seal SEGMENT_BEGIN");
        need_begin_=false;
    }
    void Deliver() {
        bool begin;
        { std::lock_guard<GhMutex> lock(mutex_);if(!open_||!active_||!sample_.recording||!sample_.in_game||sample_.playing)return;begin=need_begin_; }
        std::vector<Cvar> cvars;
        if(begin&&host_.BeforeSegment)host_.BeforeSegment(host_.user);
        if(begin)for(size_t i=0;i<sizeof(kWatchedCvars)/sizeof(kWatchedCvars[0]);++i) {
            char value[1024]={};if(host_.ReadCvar(host_.user,kWatchedCvars[i],value,sizeof(value))>0) { Cvar c;c.name=kWatchedCvars[i];c.value=value;cvars.push_back(c); }
        }
        std::vector<std::string> commands;
        { std::lock_guard<GhMutex> lock(mutex_);
            if(!open_||!active_||!sample_.recording||!sample_.in_game||sample_.playing)return;
            if(need_begin_)SegmentBegin(cvars);
            if(rd_overflow_) { rd_overflow_=false;GhRd::Writer w;w.F32(sample_.run_time);w.U8(kDetDataDropped);w.Str8("GHRD QUEUE OVERFLOW");char detail[64];sprintf_s(detail,"%u records dropped",rd_dropped_);w.Str16(detail);Seal(GhRd::DETECTION,w.Data(),w.Size()); }
            unsigned budget=8;
            while(!queue_.empty()&&budget--&&inflight_.size()<64) { const Pending& p=queue_.front();if(!Seal(p.type,p.body.empty()?NULL:&p.body[0],p.body.size()))Push(SGT_DEMO_ERROR,file_,"Could not seal runtime data");queue_.pop_front(); }
            budget=6;
            for(size_t i=0;i<inflight_.size()&&budget;) { Inflight& x=inflight_[i];if(x.issued&&sample_.monotonic_time-x.issued<1) { ++i;continue; }
                if(x.tries>=4) { Push(SGT_DEMO_ERROR,file_,"Runtime data chunk could not be delivered");inflight_.erase(inflight_.begin()+i);continue; }
                ++x.tries;x.issued=sample_.monotonic_time;commands.push_back(x.text+"\n");--budget;++i;
            }
        }
        for(size_t i=0;i<commands.size();++i)host_.QueueRecorded(host_.user,commands[i].c_str());
    }
    void EvaluateEnd(double now) {
        if(!ending_)return;
        if(immediate_&&active_&&(!queue_.empty()||!inflight_.empty()))Push(SGT_DEMO_ERROR,file_,"Runtime data was abandoned by immediate session end");
        if(!immediate_&&active_&&open_&&sample_.recording&&(!queue_.empty()||!inflight_.empty())) {
            if(!end_deadline_)end_deadline_=now+1.5;
            if(now<end_deadline_)return;
            Push(SGT_DEMO_ERROR,file_,"Runtime data was still queued when the session ended");
        }
        else if(!immediate_&&active_&&(!queue_.empty()||!inflight_.empty()))Push(SGT_DEMO_ERROR,file_,"Runtime data could not be delivered without an open segment");
        end_deadline_=0;active_=false;stop_pending_=requested_&&!foreign_;
        if(!sample_.recording) { Closed();stop_pending_=requested_=false; }
    }
public:
    explicit Recorder(const SGT_DemoHost& h):host_(h),have_sample_(false),active_(false),open_(false),requested_(false),issuing_(false),foreign_(false),stop_pending_(false),overflow_(false),report_pending_(false),need_begin_(false),ending_(false),immediate_(false),pumping_(false),rd_overflow_(false),stop_error_(false),beginning_(false),segment_(0),attempt_(0),split_(0),last_tick_(0),rd_dropped_(0),next_attempt_(0),requested_at_(0),end_deadline_(0) {
        folder_=false;memset(&sample_,0,sizeof(sample_));stem_[0]=pending_[0]=file_[0]=build_[0]=map_[0]=0;
        memset(run_id_,0,16);memset(client_sha_,0,32);memset(server_sha_,0,32);
    }
    void Detached() { sgt::demo_clock::Disarm();host_.Detached(host_.user); }
    bool Busy() { std::lock_guard<GhMutex> lock(mutex_);return beginning_||active_||open_||requested_||stop_pending_||report_pending_; }
    int32_t Begin(const char* stem) {
        const bool folder=stem&&!strncmp(stem,"demos/",6);
        const char* token=folder?stem+6:stem;
        if(!(folder?GhDemoPath::SessionFolder(token):SafeStem(token)))return SGT_DEMO_ARGUMENT;
        const bool main=host_.IsMain(host_.user)!=0;SGT_DemoSnapshot s={};
        if(main) { if(!Snapshot(s))return SGT_DEMO_UNAVAILABLE;std::lock_guard<GhMutex> lock(mutex_);Observe(s); }
        { std::lock_guard<GhMutex> lock(mutex_);if(beginning_||active_||report_pending_||stop_pending_||sample_.playing||(!main&&!have_sample_))return SGT_DEMO_BUSY;beginning_=true;ending_=false; }
        struct FinishBegin { Recorder* r;~FinishBegin(){std::lock_guard<GhMutex> lock(r->mutex_);r->beginning_=false;} } finishBegin={this};(void)finishBegin;
        if(main&&s.recording) { sgt::demo_clock::Disarm();if(host_.Dispatch(host_.user,SGT_DEMO_STOP,"")!=0||!Snapshot(s)||s.recording)return SGT_DEMO_UNAVAILABLE; }
        else if(!main) { std::lock_guard<GhMutex> lock(mutex_);if(sample_.recording)return SGT_DEMO_UNAVAILABLE; }
        unsigned char id[16];host_.RandomBytes(host_.user,id,sizeof(id));
        { std::lock_guard<GhMutex> lock(mutex_);if(active_||report_pending_||ending_)return SGT_DEMO_BUSY;
            folder_=folder;Copy(stem_,token);for(char* p=stem_;*p;++p)*p=(char)tolower((unsigned char)*p);
            active_=report_pending_=true;open_=requested_=foreign_=overflow_=need_begin_=ending_=immediate_=stop_error_=false;
            segment_=attempt_=split_=last_tick_=rd_dropped_=0;next_attempt_=requested_at_=end_deadline_=0;
            events_.clear();queue_.clear();inflight_.clear();notices_.clear();rd_overflow_=false;sealer_.Reset();memcpy(run_id_,id,16);
        }
        if(main)Pump(false);return SGT_DEMO_OK;
    }
    int32_t End(uint32_t immediate) {
        double now=host_.Now(host_.user);
        { std::lock_guard<GhMutex> lock(mutex_);ending_=true;immediate_=immediate_||immediate!=0;EvaluateEnd(now); }
        if(host_.IsMain(host_.user))Pump(false);
        std::lock_guard<GhMutex> lock(mutex_);return stop_pending_||open_||active_?SGT_DEMO_PENDING:SGT_DEMO_OK;
    }
    void Pump(bool joining) {
        if(!host_.IsMain(host_.user))return;
        { std::lock_guard<GhMutex> lock(mutex_);if(pumping_)return;pumping_=true; }
        struct Finish { Recorder* r;~Finish(){std::lock_guard<GhMutex> lock(r->mutex_);r->pumping_=false;} } finish={this};(void)finish;
        SGT_DemoSnapshot s;if(!Snapshot(s))return;
        { std::lock_guard<GhMutex> lock(mutex_);Observe(s);ApplyNotices(); }
        StopOwned();
        { std::lock_guard<GhMutex> lock(mutex_);
            if(requested_&&!foreign_&&open_) {
                if(sample_.recording) { if(sample_.demo_tick>0&&(unsigned)sample_.demo_tick>last_tick_)last_tick_=(unsigned)sample_.demo_tick; }
                else { sgt::demo_clock::Disarm();Push(SGT_DEMO_ERROR,file_,"Demo recording was stopped during the run; a new segment starts");Closed();requested_=false;next_attempt_=0; }
            }
            const char* clock_error=sgt::demo_clock::ReadError();if(clock_error)Push(SGT_DEMO_ERROR,file_,clock_error);
        }
        bool probe=false;char candidate[180];
        { std::lock_guard<GhMutex> lock(mutex_);probe=requested_&&!foreign_&&!open_&&sample_.recording&&sample_.in_game&&sample_.monotonic_time-requested_at_>0.25;sprintf_s(candidate,"%s.dem",pending_); }
        if(probe&&host_.FileExists(host_.user,candidate)>0) { std::lock_guard<GhMutex> lock(mutex_);if(requested_&&!open_)Opened(); }
        Deliver();
        { std::lock_guard<GhMutex> lock(mutex_);EvaluateEnd(sample_.monotonic_time); }
        StopOwned();
        bool record=false;char name[128],existing[180];
        { std::lock_guard<GhMutex> lock(mutex_);
            if(!active_||ending_||open_||stop_pending_||(!joining&&!sample_.in_game)||sample_.playing)return;
            if(sample_.recording) { if(!requested_&&!foreign_) { sgt::demo_clock::Disarm();foreign_=true;Push(SGT_DEMO_ERROR,"","Another demo recorder is active"); }return; }
            if(sample_.monotonic_time<next_attempt_)return;
            if(requested_)Push(SGT_DEMO_ERROR,pending_,"Segment start was retried");
            foreign_=false;
            if(segment_>=4096||++attempt_>16384||events_.size()>=8188) { active_=false;Push(SGT_DEMO_ERROR,"","Too many demo segments or pending events");return; }
            if(!GhDemoPath::SegmentName(stem_,segment_+1,name,sizeof(name),folder_)) { active_=false;Push(SGT_DEMO_ERROR,"","Demo segment path exceeds its bounds");return; }
            sprintf_s(existing,"%s.dem",name);record=true;
        }
        if(record) {
            const int32_t exists=host_.FileExists(host_.user,existing);
            { std::lock_guard<GhMutex> lock(mutex_);if(!active_||ending_)return;
                if(exists!=0) { active_=false;Push(SGT_DEMO_ERROR,existing,exists>0?"Demo segment file already exists; session stopped":"Demo filesystem is unavailable");return; }
                Copy(pending_,name);requested_=issuing_=true;requested_at_=sample_.monotonic_time;next_attempt_=requested_at_+0.5;
            }
            // Arm before native record: initial stringtables/packets can be
            // written synchronously by Dispatch. Keep ownership through stop,
            // which writes both the stop frame and final native header.
            sgt::demo_clock::Arm();
            int32_t result=host_.Dispatch(host_.user,SGT_DEMO_RECORD,name);
            Snapshot(s);
            { std::lock_guard<GhMutex> lock(mutex_);issuing_=false;Observe(s);ApplyNotices();
                const char* clock_error=sgt::demo_clock::ReadError();if(clock_error)Push(SGT_DEMO_ERROR,file_,clock_error);
                if(result!=0) { sgt::demo_clock::Disarm();Push(SGT_DEMO_ERROR,"","Synchronous native record command is unavailable");active_=requested_=false; }
            }
            StopOwned();
        }
    }
    void Notify(uint32_t kind,const char* text) {
        if(kind==SGT_DEMO_DELIVERED) { if(!text)return;std::lock_guard<GhMutex> lock(mutex_);
            for(size_t i=0;i<inflight_.size();++i)if(inflight_[i].text.compare(6,std::string::npos,text)==0) { inflight_.erase(inflight_.begin()+i);break; }return; }
        if(kind!=SGT_DEMO_HUD_RESET&&kind!=SGT_DEMO_LEVEL_SHUTDOWN)return;
        if(!host_.IsMain(host_.user))return;Notice n;n.kind=kind;if(!Snapshot(n.sample))return;
        bool pump;
        { std::lock_guard<GhMutex> lock(mutex_);if(notices_.size()>=32) { overflow_=true;return; }notices_.push_back(n);pump=!pumping_;if(pump)ApplyNotices(); }
        if(pump&&kind==SGT_DEMO_LEVEL_SHUTDOWN) { StopOwned(); }
    }
    uint32_t AllowRecord() { std::lock_guard<GhMutex> lock(mutex_);return !active_||issuing_; }
    int32_t ReadEvent(SGT_DemoEvent* e) { if(!e)return SGT_DEMO_ARGUMENT;std::lock_guard<GhMutex> lock(mutex_);
        if(!events_.empty()) { *e=events_.front();events_.pop_front();return 0; }
        if(overflow_) { memset(e,0,sizeof(*e));e->kind=SGT_DEMO_ERROR;Copy(e->detail,"Demo event queue overflow; coverage is incomplete");overflow_=false;return 0; }return SGT_DEMO_EMPTY;
    }
    void ReportFinished() { std::lock_guard<GhMutex> lock(mutex_);report_pending_=false; }
    void Identity(const char* b,const char* c,const char* s) { std::lock_guard<GhMutex> lock(mutex_);Copy(build_,b);if(!c||!GhCrypto::FromHex(c,client_sha_,32))memset(client_sha_,0,32);if(!s||!GhCrypto::FromHex(s,server_sha_,32))memset(server_sha_,0,32); }
    int32_t Emit(uint32_t type,const unsigned char* bytes,uint32_t count) { if((count&&!bytes)||count>GhRd::MAX_RECORD-3-GhRd::MAC_BYTES)return SGT_DEMO_ARGUMENT;std::lock_guard<GhMutex> lock(mutex_);if(!active_)return SGT_DEMO_UNAVAILABLE;
        bool essential=type==GhRd::DETECTION||type==GhRd::TIMER||type==GhRd::SEGMENT_HASH||type==GhRd::RUN_END;
        if(queue_.size()>=4096||(!essential&&queue_.size()>=3072)) { rd_overflow_=true;++rd_dropped_;return SGT_DEMO_BUSY; }
        Pending p;p.type=type;if(count)p.body.assign(bytes,bytes+count);queue_.push_back(p);return 0;
    }
    int32_t Status(SGT_DemoStatus* s) { if(!s||s->size!=sizeof(*s))return SGT_DEMO_ARGUMENT;std::lock_guard<GhMutex> lock(mutex_);s->active=active_;s->report_pending=report_pending_;s->file_open=open_;s->requested=requested_;s->segments=segment_;return 0; }
    int32_t Chain(SGT_DemoChain* c) { if(!c)return SGT_DEMO_ARGUMENT;std::lock_guard<GhMutex> lock(mutex_);memcpy(c->run_id,run_id_,16);c->records=sealer_.NextSeq();memcpy(c->last_mac,sealer_.LastMac(),16);return 0; }
};

// Win32 SRW primitives, not std::mutex / condition_variable: see gh_win_sync.h (ConcRT kept client.dll
// loaded past the engine's FreeLibrary).
GhMutex global_mutex;GhCondVar global_cv;Recorder* recorder=NULL;void* current_handle=NULL;uintptr_t next_handle=0;unsigned calls=0;bool ready=false,detaching=false;
// Handles are opaque serials, never allocation addresses: a delayed call from a
// detached client must not acquire a new Recorder at a reused heap address.
struct Lease { Recorder* r;explicit Lease(void* p,bool require_ready=false):r(NULL) { std::lock_guard<GhMutex> l(global_mutex);if(p&&p==current_handle&&recorder&&!detaching&&(!require_ready||ready)) { r=recorder;++calls; } }~Lease(){if(r){std::lock_guard<GhMutex> l(global_mutex);--calls;global_cv.notify_all();}} };
int32_t SGT_CALL Attach(const SGT_DemoHost* h,void** out) {
    if(!h||!out||h->size!=sizeof(*h)||h->version!=1||h->pointer_bytes!=sizeof(void*)||!h->IsMain||!h->Now||!h->Snapshot||!h->FileExists||!h->Dispatch||!h->QueueRecorded||!h->ReadCvar||!h->RandomBytes||!h->Detached)return SGT_DEMO_ARGUMENT;
    *out=NULL;if(!h->IsMain(h->user))return SGT_DEMO_THREAD;
    std::lock_guard<GhMutex> l(global_mutex);if(!ready)return SGT_DEMO_UNAVAILABLE;if(recorder||detaching)return SGT_DEMO_BUSY;
    if(next_handle==UINTPTR_MAX)return SGT_DEMO_UNAVAILABLE;
    try { recorder=new Recorder(*h);current_handle=(void*)++next_handle;*out=current_handle;return 0; }catch(...) { return SGT_DEMO_UNAVAILABLE; }
}
int32_t CompleteDetach(Recorder* old,int32_t result) {
    // Keep DLL/attachment exclusion through the foreign callback AND recorder
    // destruction, without holding global_mutex while entering host code.
    // Declaration order makes doomed die before completion releases exclusion.
    struct Completion { ~Completion(){std::lock_guard<GhMutex> lock(global_mutex);detaching=false;global_cv.notify_all();} } completion;(void)completion;
    std::unique_ptr<Recorder> doomed(old);
    try { doomed->Detached(); }catch(...) { result=SGT_DEMO_UNAVAILABLE; }
    return result;
}
int32_t SGT_CALL Detach(void* p) {
    Recorder* old;
    { std::unique_lock<GhMutex> l(global_mutex);if(detaching)return SGT_DEMO_BUSY;if(!p||p!=current_handle||!recorder)return SGT_DEMO_ARGUMENT;detaching=true;global_cv.wait(l,[](){return calls==0;});
        if(recorder->Busy()) { detaching=false;return SGT_DEMO_BUSY; }old=recorder;recorder=NULL;current_handle=NULL; }
    return CompleteDetach(old,SGT_DEMO_OK);
}
#define DEMO_RESULT(name,args,expr) int32_t SGT_CALL name args { try { Lease l(p);return l.r?(expr):SGT_DEMO_UNAVAILABLE; }catch(...) {return SGT_DEMO_UNAVAILABLE;} }
int32_t SGT_CALL Begin(void* p,const char* s) { try {Lease l(p,true);return l.r?l.r->Begin(s):SGT_DEMO_UNAVAILABLE;}catch(...){return SGT_DEMO_UNAVAILABLE;} }
DEMO_RESULT(End,(void* p,uint32_t i),l.r->End(i))
DEMO_RESULT(ReadEvent,(void* p,SGT_DemoEvent* e),l.r->ReadEvent(e))
DEMO_RESULT(Emit,(void* p,uint32_t t,const unsigned char* b,uint32_t n),l.r->Emit(t,b,n))
DEMO_RESULT(Status,(void* p,SGT_DemoStatus* s),l.r->Status(s))
DEMO_RESULT(Chain,(void* p,SGT_DemoChain* c),l.r->Chain(c))
void SGT_CALL Pump(void* p,uint32_t j) { try {Lease l(p);if(l.r)l.r->Pump(j!=0);}catch(...){} }
void SGT_CALL Notify(void* p,uint32_t k,const char* t) { try {Lease l(p);if(l.r)l.r->Notify(k,t);}catch(...){} }
uint32_t SGT_CALL AllowRecord(void* p) { try {Lease l(p);return l.r?l.r->AllowRecord():1;}catch(...){return 0;} }
void SGT_CALL ReportFinished(void* p) { try {Lease l(p);if(l.r)l.r->ReportFinished();}catch(...){} }
void SGT_CALL Identity(void* p,const char* b,const char* c,const char* s) { try {Lease l(p);if(l.r)l.r->Identity(b,c,s);}catch(...){} }
int32_t SGT_CALL ShutdownHost(void* p) {
    int32_t result=End(p,1);Recorder* old;
    { std::unique_lock<GhMutex> l(global_mutex);if(detaching)return SGT_DEMO_BUSY;if(!p||p!=current_handle||!recorder)return SGT_DEMO_ARGUMENT;
        detaching=true;global_cv.wait(l,[](){return calls==0;});if(recorder->Busy())result=SGT_DEMO_PENDING;old=recorder;recorder=NULL;current_handle=NULL; }
    return CompleteDetach(old,result);
}
}
extern "C" int32_t SGT_CALL SGT_GetDemoApi(uint32_t version,uint32_t bytes,SGT_DemoAPI* out) {
    if(version!=1||bytes<sizeof(SGT_DemoAPI))return SGT_DEMO_VERSION;if(!out)return SGT_DEMO_ARGUMENT;
    SGT_DemoAPI a={};a.size=sizeof(a);a.version=1;a.pointer_bytes=sizeof(void*);a.capabilities=SGT_DEMO_CAP_SESSION_FOLDER;a.Attach=Attach;a.Detach=Detach;a.Begin=Begin;a.End=End;a.Pump=Pump;a.Notify=Notify;a.AllowRecord=AllowRecord;a.ReadEvent=ReadEvent;a.ReportFinished=ReportFinished;a.SetIdentity=Identity;a.Emit=Emit;a.Status=Status;a.Chain=Chain;a.ShutdownHost=ShutdownHost;*out=a;return 0;
}
extern "C" int32_t SGT_CALL SGT_DemoSetProviderReady(uint32_t enabled) { std::lock_guard<GhMutex> l(global_mutex);if(detaching) { if(!enabled)ready=false;return SGT_DEMO_BUSY; }ready=enabled!=0;return !ready&&(calls||(recorder&&recorder->Busy()))?SGT_DEMO_BUSY:0; }
extern "C" int32_t SGT_CALL SGT_DemoCanUnload(void) { std::lock_guard<GhMutex> l(global_mutex);return detaching||calls||(recorder&&recorder->Busy())?SGT_DEMO_BUSY:0; }
extern "C" int32_t SGT_CALL SGT_DemoShutdownProvider(void) { void* p;{std::lock_guard<GhMutex> l(global_mutex);ready=false;if(detaching)return SGT_DEMO_BUSY;p=current_handle;}return p?Detach(p):0; }
