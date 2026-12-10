#pragma once
#include <stddef.h>
#include <string.h>
#include "gh_demo_paths.h"

// No engine or VGUI dependencies: all world-changing operations pass this gate.
namespace GhViewer {
// A demo's console frame as stored. The engine reads its bytes into a buffer it never clears and runs that buffer
// up to the first NUL, so only a frame of 1..limit bytes whose last byte is its only NUL is exactly what will run:
// an empty frame runs the frame before it again, and one without the NUL runs that frame's tail after its own text.
inline bool ConsoleFrameOk(const char* data, int length, int limit = 1024) {
    if (length < 1 || length > limit || data[length - 1]) return false;
    for (int i = 0; i + 1 < length; ++i)
        if (!data[i]) return false;
    return true;
}
// One console text cut into commands the way the engine's command buffer cuts it (tier1 commandbuffer.cpp,
// GetNextCommandLength): a command ends at ';' outside quotes and outside a // comment, and at every '\n', where
// the quote state starts anew; a // comment outside quotes hides the rest of its line. The command's own text
// (without the comment, cut to size) goes to part and text moves past it; false at the end of the text.
inline bool NextCommand(const char*& text, char* part, size_t size) {
    if (!*text) return false;
    size_t n = 0;
    bool quoted = false, commented = false;
    for (;; ++text) {
        const char c = *text;
        if (!c) break;
        if (c == '\n') { ++text; break; }
        if (commented) continue;
        if (c == '"') quoted = !quoted;
        else if (!quoted && c == '/' && text[1] == '/') { commented = true; continue; }
        else if (!quoted && c == ';') { ++text; break; }
        if (n + 1 < size) part[n++] = c;
    }
    part[n] = 0;
    return true;
}
class PresentationState {
public:
    // A segment whose recorded usercmds never decode (no usercmd frames, a
    // command-number mismatch) must not keep the frozen frame over its whole
    // playback: once its world has rendered for kFallbackFrames frames and about
    // a second, it presents without input. (HEAD released after 3 demo frames.)
    enum { kFallbackFrames=3 };
    static double FallbackSeconds() { return 1.0; }
    PresentationState() { Clear(); }
    void Clear() { m_ready=false;m_worldFrames=0;m_worldSince=0; }
    // ready: every presentation condition of the current segment holds.
    // world: the current segment has rendered a valid world frame.
    // now: a monotonic clock in seconds.
    void Observe(bool ready,bool world,double now) {
        if(ready) { m_ready=true;return; }
        if(!world)return;
        if(!m_worldFrames)m_worldSince=now;
        if(m_worldFrames<kFallbackFrames)++m_worldFrames;
        if(m_worldFrames>=kFallbackFrames&&now-m_worldSince>=FallbackSeconds())m_ready=true;
    }
    bool Ready() const { return m_ready; }
    unsigned ResetHud(unsigned generation,unsigned previousReset,unsigned input) {
        m_ready=false;m_worldFrames=0;m_worldSince=0;
        return generation&&previousReset==generation&&input==generation?input:0;
    }
private:
    bool m_ready;int m_worldFrames;double m_worldSince;
};
class EscapeProvenance {
public:
    EscapeProvenance() : m_down(false) {}
    // True on a fresh Esc press or an explicit escape command: the viewer
    // interrupted the current transition. Console or GameUI visibility is not an
    // escape (GameUI also opens by itself at demo EOF); an open console is
    // HoldPolicy::Update's viewerUI, "not while it is open", never a latch.
    bool Observe(bool down,bool explicitCommand) {
        const bool edge=down&&!m_down;m_down=down;
        return edge||explicitCommand;
    }
private:
    bool m_down;
};
inline bool PresentationReady(unsigned generation,unsigned reset,unsigned input,unsigned hud,unsigned world) {
    return generation&&reset==generation&&input==generation&&hud==generation&&world==generation;
}
enum RunRoute { RUN_LEGACY,RUN_CANONICAL,RUN_REJECT };
inline RunRoute CanonicalRunRoute(bool exists,bool valid) { return exists?(valid?RUN_CANONICAL:RUN_REJECT):RUN_LEGACY; }
inline bool CaptureAllowed(bool active,bool loading,bool resizing,int width,int height,int backWidth,int backHeight,bool holding) {
    return active&&!loading&&!resizing&&!holding&&width>0&&height>0&&width==backWidth&&height==backHeight;
}
class PlaybackScale {
public:
    PlaybackScale() : m_requested(1.0f),m_applied(0),m_owned(false),m_original(1),m_restoreValue(1),m_restoreExpected(1),m_baseline(false),m_pending(false) {}
    void Request(float value) { m_requested=value; }
    float Requested() const { return m_requested; }
    void Applied(float actual) { m_applied=actual;m_owned=true; }
    bool Owns(float current) const { const float delta=current-m_applied;return m_owned&&delta>-0.0001f&&delta<0.0001f; }
    void Release() { m_owned=false; }
    void Begin(float current) { m_original=m_pending?m_restoreValue:current;m_baseline=true; }
    bool Cancel(float current) {
        if(m_baseline&&!m_pending&&Owns(current)) {
            m_restoreValue=m_original;m_restoreExpected=m_applied;m_pending=true;
        }
        m_baseline=false;Release();return m_pending;
    }
    bool RestorePending() const { return m_pending; }
    bool ConsumeRestore(float current,float& value) {
        if(!m_pending)return false;m_pending=false;
        const float delta=current-m_restoreExpected;
        if(!(delta>-0.0001f&&delta<0.0001f))return false;
        value=m_restoreValue;return true;
    }
private:
    float m_requested,m_applied;bool m_owned;
    float m_original,m_restoreValue,m_restoreExpected;bool m_baseline,m_pending;
};
class HoldPolicy {
public:
    HoldPolicy() { Clear(); }
    void Clear() { m_holding=m_have=m_escaped=m_presenting=m_consoleOwned=false;m_width=m_height=0; }
    void Captured(int width,int height) { if(!m_holding&&width>0&&height>0){m_have=true;m_width=width;m_height=height;} }
    // A transition starts holding. An Esc belongs to one transition: one from an
    // earlier transition, or from normal playback in between, never carries over.
    // Repeated Hold calls of the same transition (stop, level shutdown, playdemo)
    // keep that transition's Esc.
    // consoleVisible: Con_IsVisible() as the transition starts. The first Hold of a
    // transition runs inside the engine's disconnect, before the demo's end
    // activates GameUI, so this is the console as it was over the playing segment.
    // segmentEnded: a segment's end or a step (OnStopped, Step) always starts a new
    // transition, even when the last one never presented (a segment with no world,
    // such as one whose map is missing, never becomes ready).
    void Hold(bool consoleVisible,bool segmentEnded) {
        if(!m_holding||segmentEnded) { m_escaped=false;m_consoleOwned=consoleVisible; }
        m_holding=true;
    }
    void Release() { m_holding=m_presenting=false; }
    // The viewer interrupted the current transition: show its raw load to the end.
    void Escape() { m_escaped=true;m_presenting=false; }
    // toggleconsole/showconsole: the viewer acts on the console now, so from here
    // on its visibility is theirs (until the next transition starts).
    void ConsoleCommand() { m_consoleOwned=true; }
    // Whether a visible console belongs to the viewer for this transition: open as
    // it started, or opened by them during it. A finished load hides GameUI but
    // not the console dialog, and the next demo end shows GameUI again, so the
    // engine brings back a console the viewer saw vanish at that load: it must not
    // keep every later transition from holding (Task 7 lab, demos I4).
    bool ConsoleIsViewers(bool consoleVisible) const { return consoleVisible&&m_consoleOwned; }
    bool Escaped() const { return m_escaped; }
    // viewerUI: the viewer's console (ConsoleIsViewers) or a dialog is open right
    // now. The hold steps aside while it is and comes back when it closes, if the
    // transition is still running; it is not a latch.
    bool Update(bool ready,bool focused,bool viewerUI,int width,int height) {
        if(ready)m_holding=false;
        if(!focused||width!=m_width||height!=m_height)m_have=false;
        m_presenting=m_holding&&focused&&!m_escaped&&!viewerUI&&width>0&&height>0;
        return m_presenting;
    }
    bool Holding() const { return m_holding; }
    // The last Update's decision; paint-time code re-asserts only while it holds.
    bool Presenting() const { return m_presenting; }
    bool HaveFrame() const { return m_have; }
private:
    bool m_holding,m_have,m_escaped,m_presenting,m_consoleOwned;int m_width,m_height;
};
// The hold and VGUI's paint restriction. The material-system surface refuses
// RestrictPaintToSinglePanel while another restricted panel is app-modal, and
// makes a newly restricted panel app-modal when none is (vguimatsurface,
// CMatSystemSurface::RestrictPaintToSinglePanel). The engine loading dialog
// restricts paint to itself when it opens (GameUI CLoadingDialog::
// HideOtherDialogs), during the synchronous map load. So while the hold presents
// it is restricted AND app-modal: the loading dialog's restriction is then
// refused for the whole load, which is HEAD's lab-verified state (dc544fdf). Every
// way the hold stops presenting gives the modal state back.
enum ModalOwner { MODAL_NONE,MODAL_OURS,MODAL_LOADING_DIALOG,MODAL_OTHER };
// loadingDialog: the modal panel is GameUI's "LoadingDialog"; loading: the engine
// draws its loading image. After the load that dialog shows errors: the viewer's.
inline ModalOwner ClassifyModal(bool none,bool ours,bool loadingDialog,bool loading) {
    return none?MODAL_NONE:ours?MODAL_OURS:(loadingDialog&&loading)?MODAL_LOADING_DIALOG:MODAL_OTHER;
}
enum PaintClaim { CLAIM_YIELD,CLAIM_RESTRICT,CLAIM_TAKE_OVER };
// CLAIM_TAKE_OVER: the load began before the hold could present (the console was
// open, the game was unfocused); the loading dialog is modal only because it
// restricted paint to itself, so its modal state is cleared before restricting.
inline PaintClaim ClaimPaint(ModalOwner modal) {
    return modal==MODAL_NONE||modal==MODAL_OURS?CLAIM_RESTRICT:modal==MODAL_LOADING_DIALOG?CLAIM_TAKE_OVER:CLAIM_YIELD;
}
// Any other modal panel is a dialog for the viewer: the hold steps aside.
inline bool ForeignDialog(ModalOwner modal) { return modal==MODAL_OTHER; }
// A load that GameUI ends with an error display: it turns that load's loading
// dialog into the error (CGameUI::StopProgressBar(bError) -> DisplayGenericError,
// e.g. a disconnect with a reason). Its own paint restriction is refused while the
// hold is restricted and modal, so it is neither modal nor painted; the hold must
// step aside for it. (A segment whose map is missing shows no such dialog: the
// engine prints Host_Error, plays the segment without a world and the playlist
// goes on - Task 7 lab; the hold keeps the last frame over it.) But after a good load
// GameUI closes the dialog and it fades out for Frame.TransitionEffectTime
// (0.3 s): still visible, same name, and a segment shorter than that ends with
// nothing loading and no demo playing either. The handle tells them apart: a
// dialog seen while a demo plays and nothing loads is closing after a good load,
// and every load opens a new dialog. Handles are forgotten once their dialog is
// gone, so a later dialog at a reused address is judged afresh.
class LoadingDialogWatch {
public:
    LoadingDialogWatch() : m_closing(0) {}
    // dialogs: every visible popup named "LoadingDialog". True: an error display.
    bool Observe(const size_t* dialogs,int count,bool loading,bool playingDemo) {
        bool closingShown=false,other=false;
        for(int i=0;i<count;++i) { if(dialogs[i]==m_closing)closingShown=true;else other=true; }
        if(!closingShown)m_closing=0;
        if(loading)return false;
        if(playingDemo) { if(count)m_closing=dialogs[count-1];return false; }
        return other;
    }
private:
    size_t m_closing;
};
// Our restriction is lifted on release even when a dialog became modal over the
// hold (it would otherwise stay hidden behind our invisible panel). Only the
// loading dialog keeps what it took: it restricts paint to itself and lifts that
// when it closes. Lifting another dialog's own restriction leaves it modal and on
// top; keeping ours over a dialog would leave a blank, input-dead screen.
inline bool LiftOnRelease(ModalOwner modal) { return modal!=MODAL_LOADING_DIALOG; }
// GHRD HEARTBEAT records carry the run clock and the HUD timer, which only move
// forward during a run (loads freeze them): going back means the clock was reset
// mid-run. The baseline belongs to one position in the chain: a new playback, a
// run start (TIMER_START) and a jump to another segment (gh_demo_next/prev) all
// start over, or an earlier segment's first heartbeat would look like a reset.
class HeartbeatWatch {
public:
    HeartbeatWatch() { Reset(); }
    void Reset() { m_known=false;m_t=m_timer=0; }
    // True when this heartbeat goes back against the previous one.
    bool Observe(float t,float timer) {
        const bool back=m_known&&(t+0.5f<m_t||timer+0.5f<m_timer);
        m_t=t;m_timer=timer;m_known=true;return back;
    }
private:
    bool m_known;float m_t,m_timer;
};
class RecordedInput {
public:
    RecordedInput() { Reset(); }
    void Reset() { m_ready=false;m_sequence=-1;m_buttons=0;m_pitch=m_yaw=0; }
    void Note(int sequence,unsigned buttons,float pitch,float yaw) {
        m_sequence=sequence;m_buttons=buttons;m_pitch=pitch;m_yaw=yaw;m_ready=true;
    }
    bool Ready() const { return m_ready; }
    unsigned Buttons() const { return m_ready?m_buttons:0; }
    int Sequence() const { return m_sequence; }
    float Pitch() const { return m_pitch; }
    float Yaw() const { return m_yaw; }
private:
    bool m_ready;int m_sequence;unsigned m_buttons;float m_pitch,m_yaw;
};
class Navigation {
public:
    Navigation() { Reset(); }
    void Reset() { m_target=-1; }
    bool Request(int current,int direction,int count) {
        if(m_target>=0||current<0||count<=0||current>=count||(direction!=-1&&direction!=1))return false;
        const int next=current+direction;if(next<0||next>=count)return false;
        m_target=next;return true;
    }
    bool Ready(bool playing,bool stopped) const { return m_target>=0&&(!playing||stopped); }
    bool Pending() const { return m_target>=0; }
    int Take() { const int target=m_target;Reset();return target; }
    // The viewer bar's seek: any entry, and a later one replaces the one not taken yet.
    bool Go(int target,int count) { if(target<0||target>=count)return false;m_target=target;return true; }
    int Target() const { return m_target; }
private:
    int m_target;
};
inline bool DemoRequest(const char* requested,char* out,size_t capacity) {
    if(!out||!capacity)return false;out[0]=0;
    if(!requested||!*requested||strlen(requested)>149)return false;
    char normalized[160];strcpy(normalized,requested);
    for(char* p=normalized;*p;++p)if(*p>='A'&&*p<='Z')*p=(char)(*p+('a'-'A'));
    char file[160];const bool prefix=!strncmp(normalized,"demos/",6);
    const char* slash=strrchr(normalized,'/');const char* leaf=slash?slash+1:normalized;
    const bool addExtension=strchr(leaf,'.')==NULL;
    const size_t length=strlen(normalized)+(prefix?0:6)+(addExtension?4:0);
    if(length>=sizeof(file)||length>=capacity)return false;
    strcpy(file,prefix?"":"demos/");strcat(file,normalized);if(addExtension)strcat(file,".dem");
    if(!GhDemoPath::SafeFile(file))return false;
    strcpy(out,file);return true;
}
inline bool ManifestCandidate(const char* canonical,char* out,size_t capacity) {
    if(!out||!capacity)return false;out[0]=0;
    char normalized[160];if(!DemoRequest(canonical,normalized,sizeof(normalized)))return false;
    canonical=normalized;
    const char* leaf=canonical+6;const char* slash=strchr(leaf,'/');char stem[160];
    if(slash) {
        if(strcmp(slash+1,"segment001.dem"))return false;
        const size_t length=(size_t)(slash-leaf);memcpy(stem,leaf,length);stem[length]=0;
    } else {
        const size_t length=strlen(leaf);const char suffix[]="_seg001.dem";
        if(length<=sizeof(suffix)-1||strcmp(leaf+length-(sizeof(suffix)-1),suffix))return false;
        const size_t base=length-(sizeof(suffix)-1);memcpy(stem,leaf,base);stem[base]=0;
        // A flat first demo always names its flat manifest, even when its old
        // stem now also matches the numbered-folder grammar.
        const char extension[]=".ghplaylist";
        if(!GhDemoPath::SafeStem(stem)||6+base+sizeof(extension)>capacity)return false;
        memcpy(out,"demos/",6);memcpy(out+6,stem,base);memcpy(out+6+base,extension,sizeof(extension));return true;
    }
    return GhDemoPath::PlaylistName(stem,out,capacity,true);
}
inline char LowerAscii(char c) { return c>='A'&&c<='Z'?(char)(c+('a'-'A')):c; }
inline bool SameNoCase(const char* a,const char* b,size_t n) {
    for(size_t i=0;i<n;++i)if(LowerAscii(a[i])!=LowerAscii(b[i]))return false;
    return true;
}
// The name a demo's recorded command is judged by. toggle, incrementvar and multvar set the cvar their first
// argument names, and setinfo sets a userinfo one, so they are judged by that name: a recorded
// "incrementvar gh_demo_allow_commands 0 1 1" is the mod's own cvar like any other, not a harmless engine
// command that opens the filter for the next segment.
inline const char* JudgedName(const char* name,const char* first) {
    static const char* const setters[]={"toggle","incrementvar","multvar","setinfo"};
    for(size_t i=0;first&&*first&&i<sizeof(setters)/sizeof(setters[0]);++i) {
        const size_t n=strlen(setters[i]);
        if(strlen(name)==n&&SameNoCase(name,setters[i],n))return first;
    }
    return name;
}
// Completion emits only a complete first argument; never a segment, another
// path level or a command tail. The filesystem caller supplies folder entries
// that have a finalized playlist.
inline bool CompleteRunFolder(const char* partial,const char* folder,char* out,size_t capacity) {
    if(!out||!capacity)return false;out[0]=0;
    if(!partial||!GhDemoPath::SessionFolder(folder))return false;
    static const char* const names[]={"gh_playdemo"};
    const size_t length=strlen(partial);
    for(size_t i=0;i<sizeof(names)/sizeof(names[0]);++i) {
        const size_t command=strlen(names[i]);
        if(length<command||!SameNoCase(partial,names[i],command)||
           (partial[command]&&partial[command]!=' '&&partial[command]!='\t'))continue;
        const char* prefix=partial+command;while(*prefix==' '||*prefix=='\t')++prefix;
        size_t prefixLength=strlen(prefix);
        if(prefixLength>=6&&SameNoCase(prefix,"demos/",6)) { prefix+=6;prefixLength-=6; }
        const size_t folderLength=strlen(folder);
        if(prefixLength>folderLength||!SameNoCase(prefix,folder,prefixLength)||command+1+folderLength>=capacity)return false;
        memcpy(out,names[i],command);out[command]=' ';memcpy(out+command+1,folder,folderLength+1);return true;
    }
    return false;
}
inline int CompareRunFolderCompletions(const char* a,const char* b) {
    const char* first=strchr(a,' ');const char* second=strchr(b,' ');
    first=first?first+1:a;second=second?second+1:b;
    size_t x=strlen(first),y=strlen(second);
    while(x&&first[x-1]>='0'&&first[x-1]<='9')--x;
    while(y&&second[y-1]>='0'&&second[y-1]<='9')--y;
    if(x==y&&SameNoCase(first,second,x)) {
        size_t i=x,j=y;while(first[i]=='0')++i;while(second[j]=='0')++j;
        const size_t n=strlen(first+i),m=strlen(second+j);
        if(n!=m)return n<m?-1:1;
        const int value=strcmp(first+i,second+j);if(value)return value;
    }
    while(*first&&*second) { const char u=LowerAscii(*first++),v=LowerAscii(*second++);if(u!=v)return u<v?-1:1; }
    return *first?1:(*second?-1:0);
}
template<size_t Items,size_t Width>
inline int AddRunFolderCompletion(const char* partial,const char* folder,char commands[][Width],int count) {
    if(count<0||(size_t)count>Items)return 0;
    char candidate[Width];if(!CompleteRunFolder(partial,folder,candidate,sizeof(candidate)))return count;
    int at=0;while(at<count&&CompareRunFolderCompletions(commands[at],candidate)<0)++at;
    if(at<count&&!CompareRunFolderCompletions(commands[at],candidate))return count;
    if((size_t)at>=Items)return count;
    if((size_t)count<Items)++count;
    for(int i=count-1;i>at;--i)memcpy(commands[i],commands[i-1],Width);
    memcpy(commands[at],candidate,strlen(candidate)+1);return count;
}
// `gh_playdemo <name>`: a run's file as GhostUtils::generateFileName writes it,
// <name>_NNN.run (at least 3 digits). The number, or -1 for any other file.
inline long RunNumber(const char* found,const char* base) {
    if(!found||!base||!*base)return -1;
    const size_t baseLength=strlen(base);
    if(strlen(found)<=baseLength||!SameNoCase(found,base,baseLength)||found[baseLength]!='_')return -1;
    const char* p=found+baseLength+1;long value=0;size_t digits=0;
    for(;*p>='0'&&*p<='9';++p,++digits) { if(digits>=9)return -1;value=value*10+(*p-'0'); }
    if(digits<3||strlen(p)!=4||!SameNoCase(p,".run",4))return -1;
    return value;
}
// The newest candidate `usable` accepts, trying them by number from the highest
// down and at most `limit` of them (each try reads a run's public block); the
// same number found twice (two search paths) is tried once. Index, or -1.
template<class Usable> int NewestUsable(const long* numbers,int count,int limit,Usable& usable) {
    long below=0;bool first=true;
    for(int tried=0;tried<limit;++tried) {
        int best=-1;
        for(int i=0;i<count;++i)if((first||numbers[i]<below)&&(best<0||numbers[i]>numbers[best]))best=i;
        if(best<0)return -1;
        if(usable(best))return best;
        below=numbers[best];first=false;
    }
    return -1;
}
// `gh_playdemo <folder>.ghplaylist`: an alias of the run folder's playlist.
// Keep the helper's historical name for callers handling the dated format.
inline bool DatedPlaylistAlias(const char* leaf,char* out,size_t capacity) {
    if(!out||!capacity)return false;out[0]=0;
    static const char kExtension[]=".ghplaylist";const size_t extension=sizeof(kExtension)-1;
    if(!leaf)return false;const size_t length=strlen(leaf);
    if(length<=extension||length-extension>=65||!SameNoCase(leaf+length-extension,kExtension,extension))return false;
    char stem[65];memcpy(stem,leaf,length-extension);stem[length-extension]=0;
    return GhDemoPath::SessionFolder(stem)&&GhDemoPath::PlaylistName(stem,out,capacity,true);
}
template<class Exists>
inline bool ExplicitPlaylistFile(const char* leaf,char* out,size_t capacity,Exists& exists) {
    if(!out||!capacity)return false;out[0]=0;
    static const char extension[]=".ghplaylist";const size_t suffix=sizeof(extension)-1;
    if(!GhDemoPath::Identifier(leaf,149))return false;
    const size_t length=strlen(leaf);
    if(length<=suffix||!SameNoCase(leaf+length-suffix,extension,suffix)||6+length>=capacity)return false;
    memcpy(out,"demos/",6);memcpy(out+6,leaf,length+1);
    if(exists(out))return true;
    char alias[180];
    if(DatedPlaylistAlias(leaf,alias,sizeof(alias))&&strlen(alias)<capacity&&exists(alias))strcpy(out,alias);
    return true;
}
inline bool FirstMember(const char* requested,const char* first) {
    char a[160],b[160];return DemoRequest(requested,a,sizeof(a))&&DemoRequest(first,b,sizeof(b))&&!strcmp(a,b);
}
class CommandSink {
public:
    virtual ~CommandSink() {}
    virtual void QueueToken(unsigned generation, unsigned token) = 0;
    virtual void DispatchCommand(const char* command) = 0;
};
class CommandGate {
public:
    explicit CommandGate(CommandSink* sink) : m_sink(sink), m_generation(1), m_next(0) { memset(m_pending,0,sizeof(m_pending)); }
    void Cancel() {
        if (!++m_generation) ++m_generation;
        memset(m_pending,0,sizeof(m_pending));
    }
    bool Request(const char* command) {
        if (!m_sink || !command || !*command || strlen(command)>=sizeof(m_pending[0].text)) return false;
        for (unsigned i=0;i<kCapacity;++i) if (!m_pending[i].token) {
            if (!++m_next) ++m_next;
            m_pending[i].token=m_next;
            strcpy(m_pending[i].text,command);
            m_sink->QueueToken(m_generation,m_next);
            return true;
        }
        return false;
    }
    bool Consume(unsigned generation, unsigned token) {
        if (generation!=m_generation || !token) return false;
        for (unsigned i=0;i<kCapacity;++i) if (m_pending[i].token==token) {
            char command[sizeof(m_pending[0].text)];strcpy(command,m_pending[i].text);
            m_pending[i].token=0;
            // Clear before dispatch: native lifecycle callbacks can cancel us.
            m_sink->DispatchCommand(command);
            return true;
        }
        return false;
    }
private:
    CommandSink* m_sink;
    unsigned m_generation, m_next;
    enum { kCapacity=64 };
    struct Pending { unsigned token;char text[256]; } m_pending[kCapacity];
};
}
