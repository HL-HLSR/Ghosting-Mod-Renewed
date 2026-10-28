#pragma once
#include <stddef.h>
#include <string.h>
#include "gh_demo_paths.h"

// No engine or VGUI dependencies: all world-changing operations pass this gate.
namespace GhViewer {
class PresentationState {
public:
    PresentationState() : m_ready(false) {}
    void Clear() { m_ready=false; }
    void Observe(bool ready) { if(ready)m_ready=true; }
    bool Ready() const { return m_ready; }
    unsigned ResetHud(unsigned generation,unsigned previousReset,unsigned input) {
        m_ready=false;
        return generation&&previousReset==generation&&input==generation?input:0;
    }
private:
    bool m_ready;
};
class EscapeProvenance {
public:
    EscapeProvenance() : m_down(false) {}
    bool Observe(bool down,bool explicitCommand,bool consoleVisible,bool) {
        const bool edge=down&&!m_down;m_down=down;
        // GameUI visibility alone is also produced automatically at demo EOF.
        return edge||explicitCommand||consoleVisible;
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
    void Clear() { m_holding=m_have=m_escaped=false;m_width=m_height=0; }
    void Captured(int width,int height) { if(!m_holding&&width>0&&height>0){m_have=true;m_width=width;m_height=height;} }
    void Hold() { m_holding=true; }
    void Release() { m_holding=false; }
    void Escape() { m_escaped=true; }
    bool Update(bool ready,bool focused,bool viewerUI,int width,int height) {
        if(ready)m_holding=false;
        if(!focused||width!=m_width||height!=m_height)m_have=false;
        if(m_holding&&viewerUI)m_escaped=true;
        return m_holding&&focused&&!m_escaped&&width>0&&height>0;
    }
    bool Holding() const { return m_holding; }
    bool HaveFrame() const { return m_have; }
private:
    bool m_holding,m_have,m_escaped;int m_width,m_height;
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
    }
    return GhDemoPath::PlaylistName(stem,out,capacity);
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
