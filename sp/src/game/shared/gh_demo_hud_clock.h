#pragma once
#include "gh_demo_rd.h"
#include "gh_input_validation.h"
namespace GhDemoHud {
inline bool NeedsFallback(bool playing,bool messageKnown,float ticks) { return playing&&(!messageKnown||!GhInput::SaneNumber(ticks,1e9f)||ticks<=0); }
inline bool MessageStaleAfterSeek(bool playing,int before,int now,int message) {
    return playing&&before>=0&&now>=0&&now<before&&(message<0||message>now);
}
class Clock {
    bool m_valid,m_finished;
    float m_seconds;
    int m_tick;
    static bool Time(float value) { return GhInput::SaneNumber(value,31536000.0f)&&value>=0; }
public:
    Clock() { Reset(); }
    void Reset() { m_valid=m_finished=false;m_seconds=0;m_tick=-1; }
    void Invalidate() { Reset(); }
    void PlaybackTick(int tick) { if(tick>=0&&m_tick>=0&&tick<m_tick)Invalidate();m_tick=tick; }
    bool Get(float& seconds) const { if(!m_valid)return false;seconds=m_seconds;return true; }
    bool Observe(unsigned seq,const unsigned char* record,size_t length,const unsigned char* previous) {
        if(!record||!previous||length<3+GhRd::MAC_BYTES||length>GhRd::MAX_RECORD) { Invalidate();return false; }
        unsigned char mac[GhRd::MAC_BYTES];memcpy(mac,previous,sizeof(mac));
        if(!GhRd::VerifyRecord(mac,seq,record,length)) { Invalidate();return false; }
        const unsigned type=record[0];const size_t bytes=length-3-GhRd::MAC_BYTES;
        if(type==GhRd::SEGMENT_BEGIN) { Reset();return true; } // never substitute the run-clock origin
        if(type!=GhRd::HEARTBEAT&&type!=GhRd::TIMER&&type!=GhRd::RUN_END)return true;
        GhRd::Reader r(record+3,bytes);const float run=r.F32();float timer=0;bool finishEvent=false;
        if(type==GhRd::HEARTBEAT) {
            if(bytes!=29) { Invalidate();return false; }
            timer=r.F32();r.U32();r.F64();r.U64();
            if(r.U8()&~7u) { Invalidate();return false; }
        } else if(type==GhRd::RUN_END) {
            if(bytes!=10) { Invalidate();return false; }
            timer=r.F32();if(r.U16()>4096) { Invalidate();return false; }
        } else {
            const unsigned event=r.U8();timer=r.F32();
            if(bytes<10||record[3+9]==0||record[3+9]>63||bytes!=10u+record[3+9]||
               event<GhRd::TIMER_START||event>GhRd::TIMER_LOAD||memchr(record+3+10,0,record[3+9])) { Invalidate();return false; }
            char map[64];if(!r.Str(map,sizeof(map),false)||!GhInput::SafeIdentifier(map,63)) { Invalidate();return false; }
            finishEvent=event==GhRd::TIMER_FINISH;
        }
        if(!r.Ok()||r.Remaining()||!Time(run)||!Time(timer)) { Invalidate();return false; }
        // Finish events can contain zero after the server has stopped its timer.
        // RUN_END, not that event, carries the captured exact final tick count.
        if(finishEvent||m_finished)return true;
        m_seconds=timer;m_valid=true;m_finished=type==GhRd::RUN_END;return true;
    }
};
}
