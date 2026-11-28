#pragma once
// -ghrender: the launcher's video export of a whole run. Included once, after
// gh_demo_playback.h; the pure parts are in gh_demo_render_plan.h.
//
//   hl2.exe -game ghostingmod -windowed -noborder -w W -h H -novid -multirun
//     -ghrender <run: demos/<folder>/run.ghplaylist or another gh_playdemo name>
//     -ghrender_out <folder under the mod>
//     [-ghrender_fps 10..240, default 60] [-ghrender_keyshud 0|1] [-ghrender_intact 0|1, default 0]
//     [-ghrender_segments N or N-M: only these playlist entries, numbered from 1 as in the playlist]
//
// After the engine's startup the run plays like gh_playdemo (same checks) while
// startmovie writes <out>/raw_NNNN.tga and <out>/raw_.wav for every host frame.
// One frame later each raw frame becomes the next <out>/f_NNNN.tga if it was a
// frame of the run, or is deleted (loads, menu, a segment's first frames before
// its HUD, view and timer are there). At the end the audio of exactly the kept
// frames goes to <out>/audio.wav and the game exits by itself, without writing
// config.cfg. <out>/ghrender.log is the journal, one "KEY name=value ..." line
// per event; frame numbers are f_NNNN numbers.
#include "gh_demo_render_plan.h"
#include "tier0/icommandline.h"
#ifndef WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#endif

#ifdef WIN32
typedef HANDLE GhRenderFileHandle;
#define GH_RENDER_INVALID_FILE INVALID_HANDLE_VALUE
#else
typedef int GhRenderFileHandle;
#define GH_RENDER_INVALID_FILE (-1)
#endif

class CGhDemoRender {
public:
    CGhDemoRender() : m_state(IDLE),m_journal(GH_RENDER_INVALID_FILE),m_fps(60),m_raw(0),m_retries(0),m_frames(0),
        m_decided(false),m_keep(false),m_keepIndex(0),m_keepForced(false),m_keepSerial(0),m_keepStart(-1),
        m_paintSerial(0),m_usedSerial(0),m_good(false),m_goodIndex(0),m_goodForced(false),
        m_goodTimer(0),m_keepTimer(0),m_goodTick(-1),m_keepTick(-1),m_first(0),m_last(0),m_world(false),m_message(0),m_messageGeneration(0),m_generation(0),m_segment(0),m_lastIndex(-1),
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
            return;
        case RUNNING:
            Collect();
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
        if(generation!=m_generation) { m_generation=generation;m_gate.Reset(m_fps/2);m_timer.Reset(); }
        const bool gameplay=g_GhDemoPlayback.IsActive()&&m_world&&engine->IsInGame()&&engine->IsPlayingDemo()&&!engine->IsDrawingLoadingImage();
        // The run timer stays at the segment's start until the load is over for
        // the run: until then the view can still be the save's, not the runner's.
        float timer=0;bool known=m_messageGeneration==generation;
        if(known)timer=m_message;else known=g_GhDemoRdView.GetRecordedHudTime(timer);
        const bool live=m_timer.Live(known,timer,g_GhDemoPlayback.Entry(g_GhDemoPlayback.CurrentIndex()).start);
        m_good=m_gate.Keep(gameplay,g_GhDemoPlayback.FrameReady(),live);
        m_goodIndex=(int)g_GhDemoPlayback.CurrentIndex();m_goodForced=m_gate.Forced();m_goodTimer=known?timer:-1;
        m_goodTick=engine->IsPlayingDemo()?engine->GetDemoPlaybackTick():-1;
        ++m_paintSerial;m_world=false;
    }
    // GHRD run start/finish, shown on the next kept frame drawn after it.
    void TimerEvent(unsigned event,float timer) {
        if(m_state!=RUNNING||(event!=GhRd::TIMER_START&&event!=GhRd::TIMER_FINISH))return;
        m_timerEvent=event;m_timerValue=timer;m_timerSerial=m_paintSerial;
    }
private:
    enum State { IDLE,WARMUP,RUNNING,STOPPING,EXITING };
    static void SetCvar(const char* name,const char* value) { ConVarRef var(name,true);if(var.IsValid())var.SetValue(value); }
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
        char path[MAX_PATH];Path(path,sizeof(path),"ghrender.log");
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
        int width=0,height=0;engine->GetScreenSize(width,height);
        Line("JOB playlist=%s out=%s fps=%d width=%d height=%d keyshud=%s intact=%d segments=%s",
            playlist?playlist:"",m_out,m_fps,width,height,keyshud==1?"1":keyshud==0?"0":"player",intact,
            m_first?range:CommandLine()->FindParm("-ghrender_segments")?"invalid":"all");
        if(!playlist||!playlist[0]||playlist[0]=='-'||!m_fps||keyshud==-1||intact<0||!rangeOk) { Fail("BAD_OPTION","");return; }
        // Only for this process: it never writes config.cfg (it exits by itself).
        char fps[16];Q_snprintf(fps,sizeof(fps),"%d",m_fps);
        SetCvar("host_framerate",fps);
        SetCvar("snd_mute_losefocus","0");SetCvar("engine_no_focus_sleep","0");
        SetCvar("snd_mix_async","0"); // mixed in the frame that starts a sound, as measured
        SetCvar("gh_demo_seamless","0");SetCvar("gh_demo_skip_empty","1");
        SetCvar("gh_demo_overlay",intact?"1":"0");
        if(keyshud>=0)SetCvar("gh_keyshud",keyshud?"1":"0");
        SetCvar("cl_showpos","0");SetCvar("cl_showfps","0");SetCvar("net_graph","0");SetCvar("con_drawnotify","0");
        // The movie records only while the console is hidden.
        char command[160];Q_snprintf(command,sizeof(command),"gameui_hide\nhideconsole\nstartmovie %s/raw_ tga wav\n",m_out);
        engine->ClientCmd_Unrestricted(command);
        m_state=WARMUP;
    }
    void StartPlaylist() {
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
    // Samples in the raw WAV now, or -1.
    long long AudioSamples() {
        char path[MAX_PATH];Path(path,sizeof(path),"raw_.wav");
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
        struct stat st;
        if(stat(path,&st)!=0||st.st_size<0)return -1;
        const unsigned long long size=(unsigned long long)st.st_size;
        if(!m_format.rate) {
            int fd=open(path,O_RDONLY);
            if(fd<0)return -1;
            unsigned char head[64];ssize_t got=read(fd,head,sizeof(head));
            close(fd);
            if(got<=0||!GhRender::ParseWav(head,(size_t)got,size,m_format))m_format.rate=0;
            if(!m_format.rate)return -1;
        }
#endif
        return size<m_format.offset?-1:(long long)((size-m_format.offset)/(m_format.channels*m_format.bits/8));
    }
    // Takes every raw frame the engine has finished: f_NNNN.tga or deleted.
    void Collect() {
        // The audio before the frame a raw file comes from: as the WAV stood one Update ago.
        const long long before=m_samples;
        m_samples=AudioSamples();
        for(;;) {
            char raw[MAX_PATH],leaf[32];Q_snprintf(leaf,sizeof(leaf),"raw_%04d.tga",m_raw);Path(raw,sizeof(raw),leaf);
#ifdef WIN32
            if(GetFileAttributesA(raw)==INVALID_FILE_ATTRIBUTES)return;
#else
            struct stat st;
            if(stat(raw,&st)!=0)return;
#endif
            if(!m_decided) {
                // The engine wrote it in the last frame: that frame's decision.
                m_keep=m_paintSerial!=m_usedSerial&&m_good;m_keepIndex=m_goodIndex;m_keepForced=m_goodForced;
                m_keepSerial=m_paintSerial;m_usedSerial=m_paintSerial;m_decided=true;
                m_keepStart=before;m_keepTimer=m_goodTimer;m_keepTick=m_goodTick;
            }
            bool done;
            if(m_keep) {
                char name[MAX_PATH];Q_snprintf(leaf,sizeof(leaf),"f_%04d.tga",m_frames);Path(name,sizeof(name),leaf);
#ifdef WIN32
                done=MoveFileExA(raw,name,MOVEFILE_REPLACE_EXISTING)!=0;
#else
                done=(rename(raw,name)==0);
#endif
                if(done)Kept();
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
    void Kept() {
        const int frame=m_frames++;
        if(m_keepStart<0||!m_format.rate)m_audioKnown=false;
        else m_audio.Add(m_raw,m_keepStart,m_format.rate,m_fps,m_format.rate/1000); // re-anchor past 1 ms
        if(m_keepIndex!=m_lastIndex) {
            const GhDemo::PlaylistEntry& e=g_GhDemoPlayback.Entry((size_t)m_keepIndex);
            const char* kind=m_lastIndex<0?"start":Q_stricmp(e.map,m_lastMap)?"map":"load";
            char timer[24];if(m_keepTimer>=0)Q_snprintf(timer,sizeof(timer),"%.3f",m_keepTimer);else Q_strncpy(timer,"none",sizeof(timer));
            Line("SEGMENT n=%d entry=%d/%d frame=%d kind=%s map=%s start=%.3f end=%.3f timer=%s tick=%d file=%s%s",++m_segment,m_keepIndex+1,
                (int)g_GhDemoPlayback.Count(),frame,kind,e.map,e.start,e.end,timer,m_keepTick,e.file,m_keepForced?" forced=1":"");
            m_lastIndex=m_keepIndex;Q_strncpy(m_lastMap,e.map,sizeof(m_lastMap));
        }
        if(m_timerEvent&&m_keepSerial>m_timerSerial) {
            Line("TIMER frame=%d event=%s timer=%.3f",frame,m_timerEvent==GhRd::TIMER_START?"start":"finish",m_timerValue);
            m_timerEvent=0;
        }
        if(frame&&frame%m_fps==0)Line("PROGRESS segment=%d entry=%d/%d frames=%d",m_segment,m_keepIndex+1,(int)g_GhDemoPlayback.Count(),frame);
    }
    void Finish() {
        if(m_state!=STOPPING)return;
        const char* end=g_GhDemoPlayback.EndCode();
        if(Q_strcmp(end,"COMPLETE")) {
            char detail[200];Q_snprintf(detail,sizeof(detail),"entry=%d/%d file=%s",(int)g_GhDemoPlayback.EndIndex()+1,
                (int)g_GhDemoPlayback.Count(),g_GhDemoPlayback.Entry(g_GhDemoPlayback.EndIndex()).file);
            Fail(end,detail);return;
        }
        if(!m_frames) { Fail("NO_FRAMES","");return; }
        long long samples=0;
        const bool audio=Audio(samples);
        Line("DONE frames=%d segments=%d fps=%d audio=%s samples=%lld rate=%d channels=%d blocks=%d data=%s",
            m_frames,m_segment,m_fps,audio?"audio.wav":"none",samples,audio?m_format.rate:0,audio?m_format.channels:0,
            audio?(int)m_audio.Blocks().size():0,g_GhDemoRdView.Intact()?"intact":"broken");
        Exit(0);
    }
    // audio.wav: the raw WAV's audio of exactly the kept frames (GhRender::AudioMap).
    bool Audio(long long& samples) {
        char raw[MAX_PATH],out[MAX_PATH];Path(raw,sizeof(raw),"raw_.wav");Path(out,sizeof(out),"audio.wav");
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
        static unsigned char buffer[65536];
        const std::vector<GhRender::Block>& blocks=m_audio.Blocks();
        for(size_t i=0;ok&&i<blocks.size();++i) {
            for(long long at=blocks[i].from,left=blocks[i].count;ok&&left>0;) {
                // Outside what the engine wrote (it cannot be, but never read junk): silence.
                const long long n=Min<long long>(left,sizeof(buffer)/bytesPerSample);
                const long long from=Max<long long>(at,0),to=Min<long long>(at+n,have);
                memset(buffer,0,(size_t)(n*bytesPerSample));
                if(from<to) {
                    LARGE_INTEGER pos;pos.QuadPart=(LONGLONG)(wav.offset+from*bytesPerSample);
                    const DWORD bytes=(DWORD)((to-from)*bytesPerSample);
                    ok=SetFilePointerEx(in,pos,NULL,FILE_BEGIN)&&ReadFile(in,buffer+(from-at)*bytesPerSample,bytes,&got,NULL)&&got==bytes;
                }
                ok=ok&&WriteFile(file,buffer,(DWORD)(n*bytesPerSample),&written,NULL)&&written==(DWORD)(n*bytesPerSample);
                at+=n;left-=n;total+=(unsigned long long)(n*bytesPerSample);
            }
        }
        if(ok) {
            GhRender::WavHeader(header,m_format.channels,m_format.rate,m_format.bits,(unsigned long)total);
            LARGE_INTEGER zero={};ok=SetFilePointerEx(file,zero,NULL,FILE_BEGIN)&&WriteFile(file,header,sizeof(header),&written,NULL);
        }
        if(file!=INVALID_HANDLE_VALUE)CloseHandle(file);
        CloseHandle(in);
        if(!ok) { DeleteFileA(out);Line("WARN code=AUDIO_FAILED");return false; }
        DeleteFileA(raw);
#else
        int in=open(raw,O_RDONLY);
        if(in<0) { Line("WARN code=AUDIO_MISSING");return false; }
        unsigned char head[4096];struct stat st;GhRender::Wav wav={};
        ssize_t got=(fstat(in,&st)==0&&st.st_size>=0)?read(in,head,sizeof(head)):-1;
        bool ok=got>0&&GhRender::ParseWav(head,(size_t)got,(unsigned long long)st.st_size,wav)
            &&wav.rate==m_format.rate&&wav.channels==m_format.channels&&wav.bits==m_format.bits;
        const long long bytesPerSample=m_format.channels*m_format.bits/8,have=ok?(long long)(wav.bytes/bytesPerSample):0;
        int file=ok?open(out,O_WRONLY|O_CREAT|O_TRUNC,0644):-1;
        unsigned char header[44]={};unsigned long long total=0;
        ok=ok&&file>=0&&write(file,header,sizeof(header))==(ssize_t)sizeof(header);
        static unsigned char buffer[65536];
        const std::vector<GhRender::Block>& blocks=m_audio.Blocks();
        for(size_t i=0;ok&&i<blocks.size();++i) {
            for(long long at=blocks[i].from,left=blocks[i].count;ok&&left>0;) {
                const long long n=Min<long long>(left,(long long)(sizeof(buffer)/bytesPerSample));
                const long long from=Max<long long>(at,0),to=Min<long long>(at+n,have);
                memset(buffer,0,(size_t)(n*bytesPerSample));
                if(from<to) {
                    off_t pos=(off_t)(wav.offset+from*bytesPerSample);
                    size_t bytes=(size_t)((to-from)*bytesPerSample);
                    ok=(lseek(in,pos,SEEK_SET)==pos);
                    size_t done=0;
                    while(ok&&done<bytes) { ssize_t r=read(in,buffer+(from-at)*bytesPerSample+done,bytes-done); if(r<=0){ok=false;break;} done+=(size_t)r; }
                }
                size_t wbytes=(size_t)(n*bytesPerSample), wdone=0;
                while(ok&&wdone<wbytes) { ssize_t w=write(file,buffer+wdone,wbytes-wdone); if(w<=0){ok=false;break;} wdone+=(size_t)w; }
                at+=n;left-=n;total+=(unsigned long long)wbytes;
            }
        }
        if(ok) {
            GhRender::WavHeader(header,m_format.channels,m_format.rate,m_format.bits,(unsigned long)total);
            ok=(lseek(file,0,SEEK_SET)==0&&write(file,header,sizeof(header))==(ssize_t)sizeof(header));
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
    GhRenderFileHandle m_journal;
    char m_out[100],m_dir[MAX_PATH],m_lastMap[32];
    int m_fps,m_raw,m_retries,m_frames;
    bool m_decided,m_keep;int m_keepIndex;bool m_keepForced;unsigned m_keepSerial;long long m_keepStart;
    unsigned m_paintSerial,m_usedSerial;bool m_good;int m_goodIndex;bool m_goodForced;
    float m_goodTimer,m_keepTimer;
    int m_goodTick,m_keepTick;
    int m_first,m_last; // -ghrender_segments, 1-based; 0 = the whole playlist
    bool m_world;
    float m_message;unsigned m_messageGeneration;
    unsigned m_generation;
    GhRender::SegmentGate m_gate;
    GhRender::SegmentTimer m_timer;
    int m_segment,m_lastIndex;
    unsigned m_timerEvent;float m_timerValue;unsigned m_timerSerial;
    GhRender::Wav m_format;long long m_samples;bool m_audioKnown;
    GhRender::AudioMap m_audio;
    bool m_startupSeen;double m_firstUpdate,m_exitAt;int m_exitCode;
};
static CGhDemoRender g_GhDemoRender;

bool GhDemoRenderSwallow(const CCommand& command) { return g_GhDemoRender.Swallow(command); }
void GhDemoRenderTimerEvent(unsigned event,float timer) { g_GhDemoRender.TimerEvent(event,timer); }
