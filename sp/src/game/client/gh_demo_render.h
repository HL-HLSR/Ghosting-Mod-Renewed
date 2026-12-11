#pragma once
// -ghrender: the launcher's video export of a whole run. Included once, after
// gh_demo_playback.h; the pure parts are in gh_demo_render_plan.h.
//
//   hl2.exe -game ghostingmod -windowed -noborder -w W -h H -novid -multirun
//     -ghrender <run: demos/<folder>/run.ghplaylist or another gh_playdemo name>
//     -ghrender_out <folder under the mod>
//     [-ghrender_fps 10..240, default 60] [-ghrender_keyshud 0|1] [-ghrender_intact 0|1, default 0]
//     [-ghrender_segments N or N-M: only these playlist entries, numbered from 1 as in the playlist]
//     [-ghrender_lead: the range's first entry is played and not kept. A game started in the
//      middle of a run shows the HUD's start-up animations; after one entry the HUD is where
//      the entry before left it in a whole run]
//
// After the engine's startup the run plays like gh_playdemo (same checks) while
// startmovie writes <out>/raw_NNNN.tga and <out>/raw_.wav for every host frame.
// One frame later each raw frame becomes the next <out>/f_NNNN.tga if it was a
// frame of the run, or is deleted (loads, menu, a segment's first frames before
// its HUD, view and timer are there). At the end the audio of exactly the kept
// frames goes to <out>/audio.wav and the game exits by itself, without writing
// config.cfg. <out>/ghrender.log is the journal, one "KEY name=value ..." line
// per event; frame numbers are f_NNNN numbers.
//
//     [-ghrender_pipe <path>: no frame files. <path> is a pipe the launcher made
//      and reads: \\.\pipe\<name> on Windows, a FIFO elsewhere]
//
// With a pipe the movie is only the WAV (startmovie ... wav). The engine still
// reads every frame back for it (IMatRenderContext::ReadPixelsAndStretch, BGR888) and
// drops the pixels. That read is taken over: a frame of the run is read and written
// to the pipe, rows top down; any other frame is not read at all. The PIPE line,
// written before the first frame, gives the size and the format: NV12 (BT.709,
// 16..235) made on the video card (gh_nv12/) when the card's first frame is the
// frame, else BGRX. The card is checked on every frame until one with detail has
// come out right. Frame numbers count the frames sent.
#include "gh_demo_render_plan.h"
#include "gh_demo_render_shaders.h"
#include "rendertexture.h"
#include "materialsystem/itexture.h"
#include "materialsystem/imaterial.h"
#include "tier1/KeyValues.h"
#include "tier1/utlbuffer.h"
#include "tier0/icommandline.h"
void GhKeysHud_MigrateLayout(); // bla_speedmeter.cpp
#ifndef WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdint.h>
#include <signal.h>
#endif

#ifdef WIN32
typedef HANDLE GhRenderFileHandle;
#define GH_RENDER_INVALID_FILE INVALID_HANDLE_VALUE
#define GH_RENDER_PATH_MAX MAX_PATH
#else
typedef int GhRenderFileHandle;
#define GH_RENDER_INVALID_FILE (-1)
#define GH_RENDER_PATH_MAX 1024
#ifndef O_LARGEFILE
#define O_LARGEFILE 0
#endif
#endif

// IMatRenderContext::ReadPixelsAndStretch as a plain function: this in ecx on Windows, the
// first argument elsewhere.
#ifdef WIN32
#define GH_RENDER_CALL __fastcall
#define GH_RENDER_THIS IMatRenderContext*,void*
#else
#define GH_RENDER_CALL
#define GH_RENDER_THIS IMatRenderContext*
#endif
typedef void (GH_RENDER_CALL *GhRenderReadPixels)(GH_RENDER_THIS,Rect_t*,Rect_t*,unsigned char*,ImageFormat,int);

// ReadPixelsAndStretch's slot in IMatRenderContext's vtable as this compiler lays the
// interface out: a call through a table of numbered stubs tells. -1: unknown.
static int g_GhRenderSlot=-1;
// The playlist of a -ghrender job is loading or playing: the job's settings are pinned (PinChanged).
// Set before the playlist's check thread starts and never cleared.
static bool g_GhRenderPinning=false;
// The job itself is changing its frame step (Pace): not a recording's change to put back.
static bool g_GhRenderPacing=false;
template<int N> struct GhRenderSlotStub {
    static void GH_RENDER_CALL Call(GH_RENDER_THIS,Rect_t*,Rect_t*,unsigned char*,ImageFormat,int) { g_GhRenderSlot=N; }
};
static int GhRenderReadPixelsSlot() {
#define GH_RENDER_STUB(n) (void*)&GhRenderSlotStub<n>::Call
#define GH_RENDER_STUB4(n) GH_RENDER_STUB(n),GH_RENDER_STUB(n+1),GH_RENDER_STUB(n+2),GH_RENDER_STUB(n+3)
#define GH_RENDER_STUB16(n) GH_RENDER_STUB4(n),GH_RENDER_STUB4(n+4),GH_RENDER_STUB4(n+8),GH_RENDER_STUB4(n+12)
#define GH_RENDER_STUB64(n) GH_RENDER_STUB16(n),GH_RENDER_STUB16(n+16),GH_RENDER_STUB16(n+32),GH_RENDER_STUB16(n+48)
    // The interface has about 200 functions.
    static void* table[]={GH_RENDER_STUB64(0),GH_RENDER_STUB64(64),GH_RENDER_STUB64(128),GH_RENDER_STUB64(192)};
#undef GH_RENDER_STUB64
#undef GH_RENDER_STUB16
#undef GH_RENDER_STUB4
#undef GH_RENDER_STUB
    void** object=table; // an object that is only its vtable pointer
    g_GhRenderSlot=-1;
    ((IMatRenderContext*)&object)->ReadPixelsAndStretch(NULL,NULL,NULL,IMAGE_FORMAT_BGR888,0);
    return g_GhRenderSlot;
}

class CGhDemoRender {
public:
    CGhDemoRender() : m_state(IDLE),m_journal(GH_RENDER_INVALID_FILE),m_pipe(GH_RENDER_INVALID_FILE),m_piped(false),m_reading(false),m_broken(false),
        m_nv12(0),m_layout(false),m_slot(-1),m_hookCount(0),m_width(0),m_height(0),m_started(0),m_fps(60),m_raw(0),m_retries(0),m_frames(0),
        m_decided(false),m_keep(false),m_keepIndex(0),m_keepForced(false),m_keepSerial(0),m_keepStart(-1),
        m_paintSerial(0),m_usedSerial(0),m_good(false),m_goodIndex(0),m_goodForced(false),
        m_goodTimer(0),m_keepTimer(0),m_step(1),m_keepScale(1),m_lastScale(1),m_goodTick(-1),m_keepTick(-1),m_first(0),m_last(0),m_lead(false),m_leadFrames(0),m_world(false),m_message(0),m_messageGeneration(0),m_generation(0),m_early(0),m_heldCount(0),m_heldIndex(-1),m_segment(0),m_lastIndex(-1),
        m_timerEvent(0),m_timerValue(0),m_timerSerial(0),m_samples(-1),m_audioKnown(true),
        m_startupSeen(false),m_firstUpdate(0),m_exitAt(0),m_exitCode(0) {
        m_out[0]=m_dir[0]=m_lastMap[0]=0;memset(&m_format,0,sizeof(m_format));
    }
    static bool Enabled() {
        static int on=-1;
        if(on<0)on=CommandLine()->FindParm("-ghrender")?1:0;
        return on==1;
    }
    // startupmenu and map_background never run in render mode: a background map
    // only costs time and either would cancel the playlist. The engine runs
    // startupmenu after every launch command, so the job starts after it.
    bool Swallow(const CCommand& command) {
        if(!Enabled()||command.ArgC()<1)return false;
        if(Q_stricmp(command.Arg(0),"startupmenu")&&Q_stricmp(command.Arg(0),"map_background"))return false;
        m_startupSeen=true;return true;
    }
    void Update() {
        if(!Enabled()||!ThreadInMainThread())return;
        if(m_piped&&(m_state==WARMUP||m_state==RUNNING||m_state==STOPPING)) {
            // The reader went away inside the engine's frame read: the job ends here, not there.
            if(m_broken) { engine->ClientCmd_Unrestricted("stopdemo\n");g_GhDemoPlayback.Cancel(false);Fail("PIPE_FAILED","write");return; }
            if(!TakeOver()) { Fail("PIPE_FAILED","takeover");return; }
        }
        switch(m_state) {
        case IDLE:
            if(!m_firstUpdate)m_firstUpdate=Plat_FloatTime();
            // Another launch command can take startupmenu's place: start anyway.
            if(m_startupSeen||Plat_FloatTime()-m_firstUpdate>10)Start();
            return;
        case WARMUP:
            Collect();
            // startmovie's first frames write a burst of audio; let it pass before the run.
            if(m_state==WARMUP&&m_raw>=30)StartPlaylist();
            // The engine reads no frames: nothing to take over.
            else if(m_state==WARMUP&&m_piped&&!m_raw&&Plat_FloatTime()-m_started>15)Fail("PIPE_FAILED","no frames");
            return;
        case RUNNING:
            Collect();
            Pace(); // after Collect: a frame file is the frame before this one
            if(m_state==RUNNING&&!g_GhDemoPlayback.IsActive()) {
                // A failed playlist can stop with a segment still playing.
                engine->ClientCmd_Unrestricted(engine->IsPlayingDemo()?"stopdemo\nendmovie\n":"endmovie\n");
                m_state=STOPPING;
            }
            return;
        case STOPPING:
            Collect(); // the raw frame of the frame that ran endmovie
            Finish();
            return;
        case EXITING:
#ifdef WIN32
            if(Plat_FloatTime()>=m_exitAt)TerminateProcess(GetCurrentProcess(),m_exitCode);
#else
            if(Plat_FloatTime()>=m_exitAt)_exit(m_exitCode);
#endif
            return;
        }
    }
    // The engine's own shutdown (a closed window): the hook must not outlive this DLL.
    void Shutdown() {
        for(int i=0;i<m_hookCount;++i) {
#ifdef WIN32
            DWORD old=0;
            if(VirtualProtect(m_hooks[i].entry,sizeof(*m_hooks[i].entry),PAGE_READWRITE,&old)) {
                *m_hooks[i].entry=(void*)m_hooks[i].original;
                VirtualProtect(m_hooks[i].entry,sizeof(*m_hooks[i].entry),old,&old);
            }
#else
            *m_hooks[i].entry=(void*)m_hooks[i].original;
#endif
        }
        m_hookCount=0;
        if(m_pipe!=GH_RENDER_INVALID_FILE) {
#ifdef WIN32
            CloseHandle(m_pipe);
#else
            close(m_pipe);
#endif
            m_pipe=GH_RENDER_INVALID_FILE;
        }
        if(Enabled()&&g_pCVar)g_pCVar->RemoveGlobalChangeCallback(PinChanged);
        m_target.Shutdown();m_luma.Shutdown();m_chroma.Shutdown();
    }
    // The main view of this frame was drawn.
    void WorldRendered() {
        if(m_state==RUNNING&&engine->IsInGame()&&engine->IsPlayingDemo()&&!engine->IsDrawingLoadingImage()&&C_BasePlayer::GetLocalPlayer())
            m_world=true;
    }
    // A recorded BlaTimer_Time message: the run timer as the HUD shows it.
    void TimerMessage(float seconds) {
        if(m_state==RUNNING) { m_message=seconds;m_messageGeneration=g_GhDemoPlayback.Generation(); }
    }
    // PostRenderVGui: the whole frame is drawn; decide whether it is the run's.
    void FramePainted() {
        if(m_state!=RUNNING)return;
        const unsigned generation=g_GhDemoPlayback.Generation();
        if(generation!=m_generation) { m_generation=generation;m_gate.Reset(m_fps/2);m_timer.Reset();m_pace.Reset();m_stop.Reset();m_early=m_fps/8+1; }
        const bool gameplay=g_GhDemoPlayback.IsActive()&&m_world&&engine->IsInGame()&&engine->IsPlayingDemo()&&!engine->IsDrawingLoadingImage();
        // The run timer stays at the segment's start until the load is over for
        // the run: until then the view can still be the save's, not the runner's.
        float timer=0;bool known=m_messageGeneration==generation;
        if(known)timer=m_message;else known=g_GhDemoRdView.GetRecordedHudTime(timer);
        const bool live=m_timer.Live(known,timer,g_GhDemoPlayback.Entry(g_GhDemoPlayback.CurrentIndex()).start);
        C_BasePlayer* player=C_BasePlayer::GetLocalPlayer();
        const bool paced=player&&m_pace.Paced((int)(player->GetTimeBase()/TICK_INTERVAL+0.5f));
        m_good=m_gate.Keep(gameplay,g_GhDemoPlayback.FrameReady()&&paced,live);
        // A stop of the runner's game in the segment's first frames: they are dropped, it starts after the stop.
        const bool held=m_heldCount&&m_heldIndex==(int)g_GhDemoPlayback.CurrentIndex();
        if(m_stop.Stopped(known,timer,m_step/m_fps)&&(m_early>0||held)) {
            m_good=false;m_early=m_fps/8+1;
            if(held)m_heldCount=0;
        }
        m_goodIndex=(int)g_GhDemoPlayback.CurrentIndex();m_goodForced=m_gate.Forced();m_goodTimer=known?timer:-1;
        m_goodTick=engine->IsPlayingDemo()?engine->GetDemoPlaybackTick():-1;
        ++m_paintSerial;m_world=false;
    }
    // GHRD run start/finish, shown on the next kept frame drawn after it.
    void TimerEvent(unsigned event,float timer) {
        if(m_state!=RUNNING||(event!=GhRd::TIMER_START&&event!=GhRd::TIMER_FINISH))return;
        if(m_lead&&(int)g_GhDemoPlayback.CurrentIndex()==m_first-1)return; // the lead's events are not this job's
        m_timerEvent=event;m_timerValue=timer;m_timerSerial=m_paintSerial;
    }
private:
    enum State { IDLE,WARMUP,RUNNING,STOPPING,EXITING };
    static void SetCvar(const char* name,const char* value) { ConVarRef var(name,true);if(var.IsValid())var.SetValue(value); }
    // A recording can carry the runner's config (an exec while recording). What it would change of this
    // job's own settings and of the HUD's look is put back at once: the video keeps one look and one
    // volume from start to end, and the frame step stays the job's.
    static bool Pinned(const char* name) {
        static const char* const own[]={ "host_framerate","fps_max","mat_vsync","volume","cl_showpos","cl_showfps","net_graph","con_drawnotify","gh_keyshud","gh_demo_overlay" };
        for(int i=0;i<ARRAYSIZE(own);++i)if(!Q_stricmp(name,own[i]))return true;
        return GH_IsHudSettingName(name);
    }
    static void PinChanged(IConVar* var,const char* oldValue,float) {
        static bool busy=false;
        if(busy||g_GhRenderPacing||!g_GhRenderPinning||!var||!oldValue||!Pinned(var->GetName()))return;
        busy=true;var->SetValue(oldValue);busy=false;
    }
    void Line(const char* format,...) {
        char text[1024];va_list args;va_start(args,format);Q_vsnprintf(text,sizeof(text)-1,format,args);va_end(args);
        Msg("[GH render] %s\n",text);
        if(m_journal==GH_RENDER_INVALID_FILE)return;
        Q_strncat(text,"\n",sizeof(text));
#ifdef WIN32
        DWORD written=0;
        WriteFile(m_journal,text,(DWORD)Q_strlen(text),&written,NULL);
#else
        const size_t len = (size_t)Q_strlen(text);
        ssize_t ignored = write(m_journal,text,len); (void)ignored;
#endif
    }
    void Exit(int code) {
        if(m_journal!=GH_RENDER_INVALID_FILE) {
#ifdef WIN32
            CloseHandle(m_journal);
#else
            close(m_journal);
#endif
            m_journal=GH_RENDER_INVALID_FILE;
        }
        // The reader sees the end of the video.
        if(m_pipe!=GH_RENDER_INVALID_FILE) {
#ifdef WIN32
            CloseHandle(m_pipe);
#else
            close(m_pipe);
#endif
            m_pipe=GH_RENDER_INVALID_FILE;
        }
        // A second for the launcher to see the end while the game is silent.
        m_state=EXITING;m_exitCode=code;m_exitAt=Plat_FloatTime()+1;
    }
    void Fail(const char* code,const char* detail) {
        Line("FAIL code=%s%s%s frames=%d",code,detail[0]?" ":"",detail,m_frames);
        engine->ClientCmd_Unrestricted("endmovie\n");
        Exit(1);
    }
#ifdef WIN32
    void Path(char* out,size_t size,const char* leaf) const { Q_snprintf(out,(int)size,"%s\\%s",m_dir,leaf); }
#else
    void Path(char* out,size_t size,const char* leaf) const { Q_snprintf(out,(int)size,"%s/%s",m_dir,leaf); }
#endif
    void Start() {
        Exit(2);
        const char* out=CommandLine()->ParmValue("-ghrender_out");
        if(!out||!GhRender::SafeJobDir(out)) { Warning("[GH render] -ghrender_out must name a folder under the mod (letters, digits, _ - /).\n");return; }
        Q_strncpy(m_out,out,sizeof(m_out));
#ifdef WIN32
        Q_snprintf(m_dir,sizeof(m_dir),"%s\\%s",engine->GetGameDirectory(),m_out);
        for(char* p=m_dir;*p;++p)if(*p=='/')*p='\\';
#else
        Q_snprintf(m_dir,sizeof(m_dir),"%s/%s",engine->GetGameDirectory(),m_out);
        for(char* p=m_dir;*p;++p)if(*p=='\\')*p='/';
#endif
        filesystem->CreateDirHierarchy(m_out,"DEFAULT_WRITE_PATH");
        char path[GH_RENDER_PATH_MAX];Path(path,sizeof(path),"ghrender.log");
#ifdef WIN32
        m_journal=CreateFileA(path,GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_DELETE,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
#else
        m_journal=open(path,O_WRONLY|O_CREAT|O_TRUNC,0644);
#endif
        if(m_journal==GH_RENDER_INVALID_FILE) { Warning("[GH render] Cannot write %s.\n",path);return; }
        Line("GHRENDER %d",GhRender::PROTOCOL);
        const char* playlist=CommandLine()->ParmValue("-ghrender");
        m_fps=GhRender::ParseFps(CommandLine()->ParmValue("-ghrender_fps","60"));
        const char* keys=CommandLine()->ParmValue("-ghrender_keyshud");
        const int keyshud=keys?GhRender::ParseSwitch(keys):-2,intact=GhRender::ParseSwitch(CommandLine()->ParmValue("-ghrender_intact","0"));
        const char* range=CommandLine()->ParmValue("-ghrender_segments");
        const bool rangeOk=!CommandLine()->FindParm("-ghrender_segments")||GhRender::ParseRange(range,m_first,m_last);
        // A lead needs an entry after it.
        const bool lead=CommandLine()->FindParm("-ghrender_lead")!=0;
        m_lead=lead&&rangeOk&&m_first&&m_last>m_first;
        int width=0,height=0;engine->GetScreenSize(width,height);
        Line("JOB playlist=%s out=%s fps=%d width=%d height=%d keyshud=%s intact=%d segments=%s lead=%d",
            playlist?playlist:"",m_out,m_fps,width,height,keyshud==1?"1":keyshud==0?"0":"player",intact,
            m_first?range:CommandLine()->FindParm("-ghrender_segments")?"invalid":"all",m_lead?1:0);
        if(!playlist||!playlist[0]||playlist[0]=='-'||!m_fps||keyshud==-1||intact<0||!rangeOk||lead!=m_lead) { Fail("BAD_OPTION","");return; }
        if(CommandLine()->FindParm("-ghrender_pipe")&&!OpenPipe(CommandLine()->ParmValue("-ghrender_pipe"),width,height)) { Fail("PIPE_FAILED","open");return; }
        // Only for this process: it never writes config.cfg (it exits by itself).
        char fps[16];Q_snprintf(fps,sizeof(fps),"%d",m_fps);
        SetCvar("host_framerate",fps);
        // As fast as the machine goes: the player's frame limit and vsync are for playing.
        SetCvar("fps_max","0");SetCvar("mat_vsync","0");
        SetCvar("snd_mute_losefocus","0");SetCvar("engine_no_focus_sleep","0");
        SetCvar("snd_mix_async","0"); // mixed in the frame that starts a sound, as measured
        SetCvar("gh_demo_seamless","0");SetCvar("gh_demo_skip_empty","1");
        SetCvar("gh_demo_overlay",intact?"2":"0"); // 2: the status lines always (1 draws only a problem)
        if(keyshud>=0)SetCvar("gh_keyshud",keyshud?"1":"0");
        SetCvar("cl_showpos","0");SetCvar("cl_showfps","0");SetCvar("net_graph","0");SetCvar("con_drawnotify","0");
        // The keystroke display's own one-time layout update must not be taken for a recording's change.
        GhKeysHud_MigrateLayout();
        if(g_pCVar)g_pCVar->InstallGlobalChangeCallback(PinChanged);
        // The movie records only while the console is hidden.
        char command[160];Q_snprintf(command,sizeof(command),"gameui_hide\nhideconsole\nstartmovie %s/raw_ %s\n",m_out,m_piped?"wav":"tga wav");
        engine->ClientCmd_Unrestricted(command);
        m_state=WARMUP;m_started=Plat_FloatTime();
    }
    void StartPlaylist() {
        g_GhRenderPinning=true;
        if(m_first)g_GhDemoPlayback.SetRange((size_t)m_first-1,(size_t)m_last-1);
        if(!g_GhDemoPlayback.Load(CommandLine()->ParmValue("-ghrender"))) { Fail("PLAYLIST_INVALID","");return; }
        if(m_last>(int)g_GhDemoPlayback.Count()) {
            g_GhDemoPlayback.Cancel(false);
            char detail[64];Q_snprintf(detail,sizeof(detail),"segments=%d-%d entries=%d",m_first,m_last,(int)g_GhDemoPlayback.Count());
            Fail("BAD_OPTION",detail);return;
        }
        // Only the maps the range plays.
        for(size_t i=m_first?m_first-1:0;i<(m_first?(size_t)m_last:g_GhDemoPlayback.Count());++i) {
            char map[64];Q_snprintf(map,sizeof(map),"maps/%s.bsp",g_GhDemoPlayback.Entry(i).map);
            if(filesystem->FileExists(map,"GAME"))continue;
            char detail[96];Q_snprintf(detail,sizeof(detail),"entry=%d map=%s",(int)i+1,g_GhDemoPlayback.Entry(i).map);
            g_GhDemoPlayback.Cancel(false);
            Fail("MAP_MISSING",detail);return;
        }
        m_state=RUNNING;
    }
    // The frame step follows the recording's time scale (GhRender::FrameScale). The engine takes
    // host_framerate at a frame's start, and the next frame is drawn before the next Update: m_step
    // is the scale of the frame a ReadPixelsAndStretch or FramePainted call is for.
    void Pace() {
        static ConVarRef timescale("host_timescale");
        const float want=engine->IsPlayingDemo()&&timescale.IsValid()?GhRender::FrameScale(timescale.GetFloat(),m_fps):1.0f;
        if(want==m_step)return;
        m_step=want;
        // Above 1 host_framerate is frames per second, up to 1 the seconds of a frame.
        char value[24];
        if(want==1)Q_snprintf(value,sizeof(value),"%d",m_fps);else Q_snprintf(value,sizeof(value),"%.9g",want/m_fps);
        g_GhRenderPacing=true;SetCvar("host_framerate",value);g_GhRenderPacing=false;
    }
    // Samples in the raw WAV now, or -1.
    long long AudioSamples() {
        char path[GH_RENDER_PATH_MAX];Path(path,sizeof(path),"raw_.wav");
#ifdef WIN32
        WIN32_FILE_ATTRIBUTE_DATA data;
        if(!GetFileAttributesExA(path,GetFileExInfoStandard,&data))return -1;
        const unsigned long long size=(unsigned long long)data.nFileSizeHigh<<32|data.nFileSizeLow;
        if(!m_format.rate) {
            HANDLE file=CreateFileA(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
            if(file==INVALID_HANDLE_VALUE)return -1;
            unsigned char head[64];DWORD got=0;
            if(!ReadFile(file,head,sizeof(head),&got,NULL)||!GhRender::ParseWav(head,got,size,m_format))m_format.rate=0;
            CloseHandle(file);
            if(!m_format.rate)return -1;
        }
#else
        int fd=open(path,O_RDONLY|O_LARGEFILE);
        if(fd<0)return -1;
#ifdef __linux__
        struct stat64 st;
        const bool okStat=(fstat64(fd,&st)==0&&st.st_size>=0);
#else
        struct stat st;
        const bool okStat=(fstat(fd,&st)==0&&st.st_size>=0);
#endif
        if(!okStat) { close(fd);return -1; }
        const unsigned long long size=(unsigned long long)st.st_size;
        if(!m_format.rate) {
            unsigned char head[64];ssize_t got;
            do { got=read(fd,head,sizeof(head)); } while(got<0&&errno==EINTR);
            close(fd);
            if(got<=0||!GhRender::ParseWav(head,(size_t)got,size,m_format))m_format.rate=0;
            if(!m_format.rate)return -1;
        } else {
            close(fd);
        }
#endif
        return size<m_format.offset?-1:(long long)((size-m_format.offset)/(m_format.channels*m_format.bits/8));
    }
    // Takes every raw frame the engine has finished: f_NNNN.tga or deleted.
    void Collect() {
        // The audio before the frame a raw file comes from: as the WAV stood one Update ago.
        const long long before=m_samples;
        m_samples=AudioSamples();
        if(m_piped)return; // no frame files
        for(;;) {
            char raw[GH_RENDER_PATH_MAX],leaf[32];Q_snprintf(leaf,sizeof(leaf),"raw_%04d.tga",m_raw);Path(raw,sizeof(raw),leaf);
#ifdef WIN32
            if(GetFileAttributesA(raw)==INVALID_FILE_ATTRIBUTES)return;
#else
            struct stat st;
            if(stat(raw,&st)!=0)return;
#endif
            // The engine wrote it in the last frame: that frame's decision.
            if(!m_decided)Decide(before);
            bool done;
            if(m_keep) {
                char name[GH_RENDER_PATH_MAX];Q_snprintf(leaf,sizeof(leaf),"f_%04d.tga",m_frames);Path(name,sizeof(name),leaf);
#ifdef WIN32
                done=MoveFileExA(raw,name,MOVEFILE_REPLACE_EXISTING)!=0;
#else
                done=(rename(raw,name)==0);
#endif
                // shortcut: frame files do not wait as the pipe's frames do (Send), so a stop after a segment's
                // first file stays in the video; hold the files back the same way if this path comes into use.
                if(done) { m_early=0;Kept(Now()); }
            } else {
#ifdef WIN32
                done=DeleteFileA(raw)!=0;
#else
                done=(unlink(raw)==0);
#endif
            }
            if(!done) {
#ifdef WIN32
                // Still open in the engine: try again next frame, for a while.
                if(GetLastError()==ERROR_SHARING_VIOLATION&&++m_retries<200)return;
                char detail[64];Q_snprintf(detail,sizeof(detail),"raw=%d error=%lu",m_raw,GetLastError());
#else
                char detail[64];Q_snprintf(detail,sizeof(detail),"raw=%d error=%d",m_raw,errno);
#endif
                engine->ClientCmd_Unrestricted("stopdemo\n");g_GhDemoPlayback.Cancel(false);
                Fail("WRITE_FAILED",detail);return;
            }
            m_retries=0;m_decided=false;++m_raw;
        }
    }
    // Whether the movie frame the engine has just taken is the run's; audioStart:
    // the WAV's samples when that frame began.
    void Decide(long long audioStart) {
        const bool run=m_paintSerial!=m_usedSerial&&m_good,lead=m_lead&&m_goodIndex==m_first-1;
        m_keep=run&&!lead;m_keepIndex=m_goodIndex;m_keepForced=m_goodForced;
        m_keepSerial=m_paintSerial;m_usedSerial=m_paintSerial;m_decided=true;
        m_keepStart=audioStart;m_keepTimer=m_goodTimer;m_keepTick=m_goodTick;m_keepScale=m_step;
        if(run&&lead) {
            // The first kept segment follows the lead as it follows that entry in a whole run: a load or a map change.
            m_lastIndex=m_goodIndex;Q_strncpy(m_lastMap,g_GhDemoPlayback.Entry((size_t)m_goodIndex).map,sizeof(m_lastMap));
            // The launcher takes a silent journal for a hung game.
            if(++m_leadFrames%(m_fps*5)==0)Line("PROGRESS segment=0 entry=%d/%d frames=0",m_goodIndex+1,(int)g_GhDemoPlayback.Count());
        }
    }
    static CGhDemoRender*& Hooked() { static CGhDemoRender* render=NULL;return render; }
#ifdef WIN32
    static void __fastcall ReadPixelsHook(IMatRenderContext* self,void*,Rect_t* from,Rect_t* to,unsigned char* data,ImageFormat format,int stride) {
        if(!Hooked()->Frame(self,from,to,format))Hooked()->Original(self)(self,NULL,from,to,data,format,stride);
    }
#else
    static void ReadPixelsHook(IMatRenderContext* self,Rect_t* from,Rect_t* to,unsigned char* data,ImageFormat format,int stride) {
        if(!Hooked()->Frame(self,from,to,format))Hooked()->Original(self)(self,from,to,data,format,stride);
    }
#endif
    // The ReadPixelsAndStretch a context had before the takeover.
    GhRenderReadPixels Original(IMatRenderContext* context) const {
        void** entry=*(void***)context+m_slot;
        for(int i=0;i<m_hookCount;++i)if(m_hooks[i].entry==entry)return m_hooks[i].original;
        return NULL; // cannot be: the hook runs only from a taken entry
    }
    // The main thread's render context is not always the same one (queued or
    // not): each one's frame read is taken over as it shows up, until the process ends.
    bool TakeOver() {
        CMatRenderContextPtr context(materials);
        IMatRenderContext* current=context;
        void** entry=*(void***)current+m_slot;
        if(*entry==(void*)&ReadPixelsHook)return true;
        if(m_hookCount==ARRAYSIZE(m_hooks))return false;
        // Listed before it can be called.
        m_hooks[m_hookCount].entry=entry;m_hooks[m_hookCount].original=(GhRenderReadPixels)*entry;++m_hookCount;
#ifdef WIN32
        DWORD old=0;
        if(!VirtualProtect(entry,sizeof(*entry),PAGE_READWRITE,&old))return false;
        *entry=(void*)&ReadPixelsHook;
        VirtualProtect(entry,sizeof(*entry),old,&old);
#else
        // The page stays writable: what it was before is not known here.
        const uintptr_t page=(uintptr_t)sysconf(_SC_PAGESIZE);
        if(mprotect((void*)((uintptr_t)entry&~(page-1)),page,PROT_READ|PROT_WRITE)!=0)return false;
        *entry=(void*)&ReadPixelsHook;
#endif
        return true;
    }
    // -ghrender_pipe: opens the launcher's pipe and takes over the frame reads.
    bool OpenPipe(const char* path,int width,int height) {
        // No more than 256 MiB of BGRX: a 32-bit process.
        if(!path||!path[0]||width<=0||height<=0||(long long)width*height>(64<<20))return false;
#ifdef WIN32
        if(Q_strnicmp(path,"\\\\.\\pipe\\",9))return false;
        // The pipe's server learns nothing about this process's user.
        m_pipe=CreateFileA(path,GENERIC_WRITE,0,NULL,OPEN_EXISTING,SECURITY_SQOS_PRESENT|SECURITY_ANONYMOUS,NULL);
#else
        // A missing reader is an error, at once here and in every write.
        signal(SIGPIPE,SIG_IGN);
        struct stat st;
        // Nothing but a FIFO is opened for writing.
        if(stat(path,&st)!=0||!S_ISFIFO(st.st_mode))return false;
        m_pipe=open(path,O_WRONLY|O_NONBLOCK);
        if(m_pipe>=0&&(fstat(m_pipe,&st)!=0||!S_ISFIFO(st.st_mode)||fcntl(m_pipe,F_SETFL,0)!=0)) { close(m_pipe);m_pipe=-1; }
#endif
        if(m_pipe==GH_RENDER_INVALID_FILE)return false;
        m_slot=GhRenderReadPixelsSlot();m_width=width;m_height=height;
        m_pixels.resize((size_t)width*(size_t)height*4);
        Hooked()=this;
        if(m_slot<0||!TakeOver())return false;
        m_piped=true;
        m_nv12=PrepareNv12()?1:0;
        if(!m_nv12)Line("WARN code=NV12_OFF");
        return true;
    }
    static bool ShaderIs(const char* path,const unsigned char* data,int size) {
        CUtlBuffer have;
        return filesystem->ReadFile(path,"DEFAULT_WRITE_PATH",have)&&have.TellPut()==size&&!memcmp(have.Base(),data,size);
    }
    // The shader's file in the mod, where the engine loads it by name: written unless it is there as built.
    // Copies of the game may start together: the file comes under its name whole, by a rename.
    static bool ShaderFile(const char* name,const unsigned char* data,int size) {
        char path[MAX_PATH],fresh[MAX_PATH];Q_snprintf(path,sizeof(path),"shaders/fxc/%s.vcs",name);
        if(ShaderIs(path,data,size))return true;
#ifdef WIN32
        const unsigned process=(unsigned)GetCurrentProcessId();
#else
        const unsigned process=(unsigned)getpid();
#endif
        Q_snprintf(fresh,sizeof(fresh),"%s.%u",path,process);
        filesystem->CreateDirHierarchy("shaders/fxc","DEFAULT_WRITE_PATH");
        CUtlBuffer file;file.Put(data,size);
        if(!filesystem->WriteFile(fresh,"DEFAULT_WRITE_PATH",file))return false;
#ifdef WIN32
        filesystem->RemoveFile(path,"DEFAULT_WRITE_PATH");
#endif
        filesystem->RenameFile(fresh,path,"DEFAULT_WRITE_PATH");
        filesystem->RemoveFile(fresh,"DEFAULT_WRITE_PATH"); // still there: another copy was first
        return ShaderIs(path,data,size);
    }
    IMaterial* Nv12Material(const char* shader,int rows) const {
        KeyValues* values=new KeyValues("screenspace_general");
        values->SetString("$pixshader",shader);values->SetString("$basetexture","_rt_FullFrameFB");
        // The frame's bytes as they are, in and out.
        values->SetInt("$linearread_basetexture",1);values->SetInt("$linearwrite",1);values->SetInt("$ignorez",1);
        values->SetFloat("$c0_x",(float)(m_width/4));values->SetFloat("$c0_y",(float)rows);
        values->SetFloat("$c0_z",1.0f/m_width);values->SetFloat("$c0_w",1.0f/m_height);
        return materials->CreateMaterial(shader,values); // the material owns values
    }
    // NV12 on the video card: one render target holds a frame as the encoder takes it, four
    // bytes a texel: rows 0..height-1 are Y, the height/2 rows after them are U and V in turn.
    // Two passes of the engine's screenspace_general fill it from the frame (gh_nv12/*.hlsl).
    bool PrepareNv12() {
        if(m_width%4||m_height%2)return false;
        if(!ShaderFile("gh_nv12y_ps20b",g_GhNv12YVcs,sizeof(g_GhNv12YVcs))||!ShaderFile("gh_nv12uv_ps20b",g_GhNv12UvVcs,sizeof(g_GhNv12UvVcs)))return false;
        // No depth buffer: the target is taller than the screen.
        materials->BeginRenderTargetAllocation();
        m_target.Init(materials->CreateNamedRenderTargetTextureEx2("_rt_GhRenderNv12",m_width/4,m_height*3/2,RT_SIZE_NO_CHANGE,IMAGE_FORMAT_BGRA8888,MATERIAL_RT_DEPTH_NONE));
        materials->EndRenderTargetAllocation();
        if(!m_target.IsValid()||m_target->IsError()||m_target->GetActualWidth()!=m_width/4||m_target->GetActualHeight()!=m_height*3/2)return false;
        m_luma.Init(Nv12Material("gh_nv12y_ps20b",m_height));m_chroma.Init(Nv12Material("gh_nv12uv_ps20b",m_height/2));
        if(!m_luma.IsValid()||m_luma->IsErrorMaterial()||!m_chroma.IsValid()||m_chroma->IsErrorMaterial())return false;
        m_yuv.resize((size_t)m_width*(size_t)m_height*3/2);
        return true;
    }
    // The frame on screen as NV12 in m_yuv.
    void ReadNv12(IMatRenderContext* context) {
        const int across=m_width/4;
        Rect_t all;all.x=all.y=0;all.width=m_width;all.height=m_height;
        context->CopyRenderTargetToTextureEx(GetFullFrameFrameBufferTexture(0),0,&all,&all);
        context->PushRenderTargetAndViewport(m_target,0,0,across,m_height*3/2);
        // screenspace_general leaves alpha alone, and a texel's fourth byte is a sample too.
        context->OverrideAlphaWriteEnable(true,true);
        context->DrawScreenSpaceRectangle(m_luma,0,0,across,m_height,0,0,(float)(across-1),(float)(m_height-1),across,m_height);
        context->DrawScreenSpaceRectangle(m_chroma,0,m_height,across,m_height/2,0,0,(float)(across-1),(float)(m_height/2-1),across,m_height/2);
        context->OverrideAlphaWriteEnable(false,true);
        // Read as BGRX: the engine copies the four bytes as they are.
        context->ReadPixels(0,0,across,m_height*3/2,&m_yuv[0],IMAGE_FORMAT_BGRX8888);
        context->PopRenderTargetAndViewport();
    }
    // m_pixels as NV12 in m_made, the way the shaders make it. True: the frame has light, dark
    // and colour enough to show a wrong picture (a black frame comes out right from anything).
    bool MakeNv12() {
        const int w=m_width,h=m_height;
        m_made.resize(m_yuv.size());
        const unsigned char* bgrx=&m_pixels[0];unsigned char* luma=&m_made[0];unsigned char* chroma=luma+(size_t)w*h;
        int low[3]={255,255,255},high[3]={0,0,0};
        for(int j=0;j<h;++j)for(int i=0;i<w;++i) {
            const unsigned char* p=bgrx+((size_t)j*w+i)*4;
            const int y=(int)(16.5f+(0.2126f*p[2]+0.7152f*p[1]+0.0722f*p[0])*(219.0f/255));
            luma[(size_t)j*w+i]=(unsigned char)y;low[0]=Min(low[0],y);high[0]=Max(high[0],y);
        }
        for(int j=0;j<h/2;++j)for(int i=0;i<w/2;++i) {
            float b=0,g=0,r=0;
            for(int k=0;k<4;++k) { const unsigned char* p=bgrx+((size_t)(j*2+k/2)*w+i*2+k%2)*4;b+=p[0];g+=p[1];r+=p[2]; }
            const int uv[2]={(int)(128.5f+(-0.114572f*r-0.385428f*g+0.5f*b)*(224.0f/255/4)),(int)(128.5f+(0.5f*r-0.454153f*g-0.045847f*b)*(224.0f/255/4))};
            for(int k=0;k<2;++k) { chroma[(size_t)j*w+i*2+k]=(unsigned char)uv[k];low[1+k]=Min(low[1+k],uv[k]);high[1+k]=Max(high[1+k],uv[k]); }
        }
        return high[0]-low[0]>=64&&(high[1]-low[1]>=16||high[2]-low[2]>=16);
    }
    // How far the card's m_yuv is from m_made (the same frame): the largest difference of a byte.
    int Nv12Difference() const {
        int worst=0;
        for(size_t i=0;i<m_yuv.size();++i)worst=Max(worst,abs((int)m_yuv[i]-(int)m_made[i]));
        return worst;
    }
    bool PipeWrite(const unsigned char* data,size_t size) {
        while(size) {
#ifdef WIN32
            DWORD done=0;
            if(!WriteFile(m_pipe,data,(DWORD)size,&done,NULL)||!done)return false;
#else
            const ssize_t done=write(m_pipe,data,size);
            if(done<0&&errno==EINTR)continue;
            if(done<=0)return false;
#endif
            data+=done;size-=(size_t)done;
        }
        return true;
    }
    // A ReadPixelsAndStretch call. True: it was the engine reading movie frame
    // m_raw, and that is done here: the frame is read and sent if it is the run's.
    bool Frame(IMatRenderContext* context,const Rect_t* from,const Rect_t* to,ImageFormat format) {
        if(!m_piped||m_reading||!ThreadInMainThread()||(m_state!=WARMUP&&m_state!=RUNNING&&m_state!=STOPPING))return false;
        if(!from||!to||from->x||from->y||from->width!=m_width||from->height!=m_height||to->width!=m_width||to->height!=m_height||format!=IMAGE_FORMAT_BGR888)return false;
        if(m_broken)return true; // Update() ends the job
        Decide(m_samples);m_decided=false;
        if(m_keep) {
            m_reading=true;
            if(m_nv12!=2)context->ReadPixels(0,0,m_width,m_height,&m_pixels[0],IMAGE_FORMAT_BGRX8888);
            if(m_nv12==1||m_nv12==2)ReadNv12(context);
            m_reading=false;
            if(m_nv12==1) {
                // Both ways until a frame with detail comes out the same, within rounding: then the card is trusted.
                const bool detail=MakeNv12();
                const int difference=Nv12Difference();
                if(difference>2) {
                    // The pipe's format holds once it is said: from then on NV12 is made here.
                    Line("WARN code=NV12_MISMATCH difference=%d frame=%d",difference,m_frames+m_heldCount);
                    m_nv12=m_layout?3:0;
                }
                else if(detail) { m_nv12=2;std::vector<unsigned char>().swap(m_pixels);std::vector<unsigned char>().swap(m_made); }
            }
            else if(m_nv12==3)MakeNv12();
            if(!m_layout) {
                m_layout=true;
                Line("PIPE width=%d height=%d bits=%d format=%s rows=topdown queue=%d",m_width,m_height,m_nv12?12:32,m_nv12?"nv12":"bgrx",(int)materials->GetThreadMode());
            }
            const std::vector<unsigned char>& frame=m_nv12==3?m_made:m_nv12?m_yuv:m_pixels;
            if(!Send(frame)) { m_broken=true;return true; }
        }
        ++m_raw;
        return true;
    }
    // A kept frame as the journal and the audio take it.
    struct Mark { int raw,index,tick;bool forced;unsigned serial;long long start;float timer,scale; };
    Mark Now() const { const Mark mark={m_raw,m_keepIndex,m_keepTick,m_keepForced,m_keepSerial,m_keepStart,m_keepTimer,m_keepScale};return mark; }
    struct Held { std::vector<unsigned char> data;Mark mark; };
    // A kept frame for the pipe. A segment's first frames wait here, where a stop of the runner's game
    // can still drop them (FramePainted); the rest go out after them.
    bool Send(const std::vector<unsigned char>& frame) {
        if(m_heldCount&&m_heldIndex!=m_keepIndex&&!Flush())return false;
        if(m_held.empty())m_held.resize(m_fps/8+1);
        // 96 MB of this 32-bit process at most: of larger frames fewer wait.
        if(m_early>0&&m_heldCount<(int)m_held.size()&&(m_heldCount+1)*frame.size()<=((size_t)96<<20)) {
            --m_early;m_heldIndex=m_keepIndex;
            Held& held=m_held[m_heldCount++];held.data.assign(frame.begin(),frame.end());held.mark=Now();
            return true;
        }
        m_early=0;
        if(!Flush()||!PipeWrite(&frame[0],frame.size()))return false;
        Kept(Now());return true;
    }
    bool Flush() {
        const int count=m_heldCount;m_heldCount=0;
        for(int i=0;i<count;++i) {
            if(!PipeWrite(&m_held[i].data[0],m_held[i].data.size()))return false;
            Kept(m_held[i].mark);
        }
        return true;
    }
    void Kept(const Mark& k) {
        const int frame=m_frames++;
        if(k.start<0||!m_format.rate)m_audioKnown=false;
        else m_audio.Add(k.raw,k.start,m_format.rate,m_fps,m_format.rate/1000,k.scale); // re-anchor past 1 ms
        if(k.index!=m_lastIndex) {
            const GhDemo::PlaylistEntry& e=g_GhDemoPlayback.Entry((size_t)k.index);
            const char* kind=m_lastIndex<0?"start":Q_stricmp(e.map,m_lastMap)?"map":"load";
            char timer[24];if(k.timer>=0)Q_snprintf(timer,sizeof(timer),"%.3f",k.timer);else Q_strncpy(timer,"none",sizeof(timer));
            Line("SEGMENT n=%d entry=%d/%d frame=%d kind=%s map=%s start=%.3f end=%.3f timer=%s tick=%d file=%s%s",++m_segment,k.index+1,
                (int)g_GhDemoPlayback.Count(),frame,kind,e.map,e.start,e.end,timer,k.tick,e.file,k.forced?" forced=1":"");
            m_lastIndex=k.index;Q_strncpy(m_lastMap,e.map,sizeof(m_lastMap));
        }
        // From this frame on a frame of the video is `value` frames of game time.
        if(k.scale!=m_lastScale) { Line("SCALE frame=%d value=%.4g",frame,k.scale);m_lastScale=k.scale; }
        if(m_timerEvent&&k.serial>m_timerSerial) {
            Line("TIMER frame=%d event=%s timer=%.3f",frame,m_timerEvent==GhRd::TIMER_START?"start":"finish",m_timerValue);
            m_timerEvent=0;
        }
        if(frame&&frame%m_fps==0)Line("PROGRESS segment=%d entry=%d/%d frames=%d",m_segment,k.index+1,(int)g_GhDemoPlayback.Count(),frame);
    }
    void Finish() {
        if(m_state!=STOPPING)return;
        const char* end=g_GhDemoPlayback.EndCode();
        if(Q_strcmp(end,"COMPLETE")) {
            char detail[200];Q_snprintf(detail,sizeof(detail),"entry=%d/%d file=%s",(int)g_GhDemoPlayback.EndIndex()+1,
                (int)g_GhDemoPlayback.Count(),g_GhDemoPlayback.Entry(g_GhDemoPlayback.EndIndex()).file);
            Fail(end,detail);return;
        }
        if(!Flush()) { Fail("PIPE_FAILED","write");return; }
        if(!m_frames) { Fail("NO_FRAMES","");return; }
        long long samples=0;
        const bool audio=Audio(samples);
        Line("DONE frames=%d segments=%d fps=%d audio=%s samples=%lld rate=%d channels=%d blocks=%d data=%s",
            m_frames,m_segment,m_fps,audio?"audio.wav":"none",samples,audio?m_format.rate:0,audio?m_format.channels:0,
            audio?(int)m_audio.Blocks().size():0,g_GhDemoRdView.Intact()?"intact":"broken");
        Exit(0);
    }
    // Reads `bytes` of a file from `pos`.
    static bool ReadAt(GhRenderFileHandle file,unsigned long long pos,unsigned char* data,size_t bytes) {
#ifdef WIN32
        LARGE_INTEGER at;at.QuadPart=(LONGLONG)pos;DWORD got=0;
        return SetFilePointerEx(file,at,NULL,FILE_BEGIN)&&ReadFile(file,data,(DWORD)bytes,&got,NULL)&&got==bytes;
#else
#ifdef __linux__
        if(lseek64(file,(off64_t)pos,SEEK_SET)!=(off64_t)pos)return false;
#else
        if(lseek(file,(off_t)pos,SEEK_SET)!=(off_t)pos)return false;
#endif
        for(size_t done=0;done<bytes;) {
            const ssize_t got=read(file,data+done,bytes-done);
            if(got<0&&errno==EINTR)continue;
            if(got<=0)return false;
            done+=(size_t)got;
        }
        return true;
#endif
    }
    // Writes `bytes` at the file's position.
    static bool WriteAll(GhRenderFileHandle file,const unsigned char* data,size_t bytes) {
#ifdef WIN32
        DWORD written=0;
        return WriteFile(file,data,(DWORD)bytes,&written,NULL)&&written==bytes;
#else
        for(size_t done=0;done<bytes;) {
            const ssize_t put=write(file,data+done,bytes-done);
            if(put<0&&errno==EINTR)continue;
            if(put<=0)return false;
            done+=(size_t)put;
        }
        return true;
#endif
    }
    // The blocks' audio from the raw WAV (`have` samples) to the end of `file`; total: bytes written.
    bool Cut(GhRenderFileHandle in,GhRenderFileHandle file,const GhRender::Wav& wav,long long have,unsigned long long& total) {
        static unsigned char buffer[65536],source[1<<20];
        const long long bytesPerSample=m_format.channels*m_format.bits/8;
        const long long room=(long long)sizeof(buffer)/bytesPerSample,reach=(long long)sizeof(source)/bytesPerSample;
        const std::vector<GhRender::Block>& blocks=m_audio.Blocks();
        for(size_t i=0;i<blocks.size();++i) {
            const GhRender::Block& block=blocks[i];
            for(long long done=0;done<block.count;) {
                // As many samples as both buffers hold; the WAV's share of them, one at least.
                long long n=Min<long long>(block.count-done,room);
                while(n>1&&(done+n)*block.span/block.count-done*block.span/block.count>reach)n/=2;
                const long long at=block.from+done*block.span/block.count;
                const long long m=clamp((done+n)*block.span/block.count-done*block.span/block.count,(long long)1,reach);
                // Outside what the engine wrote (it cannot be, but never read junk): silence.
                const long long from=Max<long long>(at,0),to=Min<long long>(at+m,have);
                memset(source,0,(size_t)(m*bytesPerSample));
                if(from<to&&!ReadAt(in,wav.offset+(unsigned long long)(from*bytesPerSample),source+(from-at)*bytesPerSample,(size_t)((to-from)*bytesPerSample)))return false;
                GhRender::Squeeze(source,m,buffer,done,n,block.count,block.span,m_format.channels,m_format.bits);
                if(!WriteAll(file,buffer,(size_t)(n*bytesPerSample)))return false;
                done+=n;total+=(unsigned long long)(n*bytesPerSample);
            }
        }
        return true;
    }
    // audio.wav: the raw WAV's audio of exactly the kept frames (GhRender::AudioMap).
    bool Audio(long long& samples) {
        char raw[GH_RENDER_PATH_MAX],out[GH_RENDER_PATH_MAX];Path(raw,sizeof(raw),"raw_.wav");Path(out,sizeof(out),"audio.wav");
        if(!m_audioKnown||m_audio.Frames()!=m_frames) { Line("WARN code=AUDIO_MISSING");return false; }
#ifdef WIN32
        HANDLE in=CreateFileA(raw,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,NULL);
        if(in==INVALID_HANDLE_VALUE) { Line("WARN code=AUDIO_MISSING");return false; }
        unsigned char head[4096];DWORD got=0;LARGE_INTEGER size={};GhRender::Wav wav={};
        bool ok=GetFileSizeEx(in,&size)&&ReadFile(in,head,sizeof(head),&got,NULL)&&GhRender::ParseWav(head,got,(unsigned long long)size.QuadPart,wav)
            &&wav.rate==m_format.rate&&wav.channels==m_format.channels&&wav.bits==m_format.bits;
        const long long bytesPerSample=m_format.channels*m_format.bits/8,have=ok?(long long)(wav.bytes/bytesPerSample):0;
        HANDLE file=ok?CreateFileA(out,GENERIC_WRITE,FILE_SHARE_READ,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL):INVALID_HANDLE_VALUE;
        unsigned char header[44]={};DWORD written=0;unsigned long long total=0;
        ok=ok&&file!=INVALID_HANDLE_VALUE&&WriteFile(file,header,sizeof(header),&written,NULL);
        ok=ok&&Cut(in,file,wav,have,total);
        if(ok) {
            GhRender::WavHeader(header,m_format.channels,m_format.rate,m_format.bits,(unsigned long)total);
            LARGE_INTEGER zero={};ok=SetFilePointerEx(file,zero,NULL,FILE_BEGIN)&&WriteFile(file,header,sizeof(header),&written,NULL);
        }
        if(file!=INVALID_HANDLE_VALUE)CloseHandle(file);
        CloseHandle(in);
        if(!ok) { DeleteFileA(out);Line("WARN code=AUDIO_FAILED");return false; }
        DeleteFileA(raw);
#else
        int in=open(raw,O_RDONLY|O_LARGEFILE);
        if(in<0) { Line("WARN code=AUDIO_MISSING");return false; }
        unsigned char head[4096];GhRender::Wav wav={};
#ifdef __linux__
        struct stat64 st;
        const bool okStat=(fstat64(in,&st)==0&&st.st_size>=0);
#else
        struct stat st;
        const bool okStat=(fstat(in,&st)==0&&st.st_size>=0);
#endif
        ssize_t got=-1;
        if(okStat) { do { got=read(in,head,sizeof(head)); } while(got<0&&errno==EINTR); }
        bool ok=got>0&&GhRender::ParseWav(head,(size_t)got,(unsigned long long)st.st_size,wav)
            &&wav.rate==m_format.rate&&wav.channels==m_format.channels&&wav.bits==m_format.bits;
        const long long bytesPerSample=m_format.channels*m_format.bits/8,have=ok?(long long)(wav.bytes/bytesPerSample):0;
        int file=ok?open(out,O_WRONLY|O_CREAT|O_TRUNC|O_LARGEFILE,0644):-1;
        unsigned char header[44]={};unsigned long long total=0;
        ok=ok&&file>=0&&WriteAll(file,header,sizeof(header));
        ok=ok&&Cut(in,file,wav,have,total);
        if(ok) {
            GhRender::WavHeader(header,m_format.channels,m_format.rate,m_format.bits,(unsigned long)total);
#ifdef __linux__
            ok=(lseek64(file,0,SEEK_SET)==0&&WriteAll(file,header,sizeof(header)));
#else
            ok=(lseek(file,0,SEEK_SET)==0&&WriteAll(file,header,sizeof(header)));
#endif
        }
        if(file>=0)close(file);
        close(in);
        if(!ok) { unlink(out);Line("WARN code=AUDIO_FAILED");return false; }
        unlink(raw);
#endif
        samples=(long long)(total/bytesPerSample);
        return true;
    }

    State m_state;
    GhRenderFileHandle m_journal,m_pipe;
    bool m_piped,m_reading,m_broken;
    // NV12: 0 not used, 1 the video card makes it and every frame is checked, 2 the card is trusted,
    // 3 made here from m_pixels (the card went wrong after the format was said). m_layout: the PIPE line is written.
    int m_nv12;bool m_layout;CTextureReference m_target;CMaterialReference m_luma,m_chroma;std::vector<unsigned char> m_yuv,m_made;
    struct Hook { void** entry;GhRenderReadPixels original; };
    int m_slot;Hook m_hooks[4];int m_hookCount;
    int m_width,m_height;std::vector<unsigned char> m_pixels;double m_started;
    char m_out[100],m_dir[GH_RENDER_PATH_MAX],m_lastMap[32];
    int m_fps,m_raw,m_retries,m_frames;
    bool m_decided,m_keep;int m_keepIndex;bool m_keepForced;unsigned m_keepSerial;long long m_keepStart;
    unsigned m_paintSerial,m_usedSerial;bool m_good;int m_goodIndex;bool m_goodForced;
    float m_goodTimer,m_keepTimer;
    float m_step,m_keepScale,m_lastScale; // the time scale of the frames now (Pace), of the frame taken, of the last kept
    int m_goodTick,m_keepTick;
    int m_first,m_last; // -ghrender_segments, 1-based; 0 = the whole playlist
    bool m_lead;int m_leadFrames; // -ghrender_lead
    bool m_world;
    float m_message;unsigned m_messageGeneration;
    unsigned m_generation;
    GhRender::SegmentGate m_gate;
    GhRender::SegmentTimer m_timer;
    GhRender::SegmentPace m_pace;
    GhRender::SegmentStop m_stop;
    int m_early,m_heldCount,m_heldIndex;std::vector<Held> m_held; // a segment's first frames (Send)
    int m_segment,m_lastIndex;
    unsigned m_timerEvent;float m_timerValue;unsigned m_timerSerial;
    GhRender::Wav m_format;long long m_samples;bool m_audioKnown;
    GhRender::AudioMap m_audio;
    bool m_startupSeen;double m_firstUpdate,m_exitAt;int m_exitCode;
};
static CGhDemoRender g_GhDemoRender;

bool GhDemoRenderSwallow(const CCommand& command) { return g_GhDemoRender.Swallow(command); }
bool GhDemoRenderPinning() { return g_GhRenderPinning; }
void GhDemoRenderTimerEvent(unsigned event,float timer) { g_GhDemoRender.TimerEvent(event,timer); }
