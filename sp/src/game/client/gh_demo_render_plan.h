#pragma once
// Pure parts of the -ghrender job (gh_demo_render.h): launch options, the frame
// gate at a segment's start, the kept frames and the audio cut. No engine
// dependencies; unit test tools\demo-recording\render_plan_tests.cpp.
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace GhRender {
// The journal's first line is "GHRENDER <PROTOCOL>"; bump it on any change an
// older launcher would misread. 2: -ghrender_segments, JOB segments=, SEGMENT tick=.
enum { PROTOCOL = 2 };

// -ghrender_out: a folder under the mod folder, as startmovie takes its paths:
// parts of ASCII letters, digits, '_' and '-' joined by single '/'.
inline bool SafeJobDir(const char* dir) {
    if(!dir||!*dir||strlen(dir)>96||*dir=='/')return false;
    for(const char* p=dir;*p;++p) {
        const char c=*p;
        if(c=='/') { if(p[1]=='/'||!p[1])return false;continue; }
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return false;
    }
    return true;
}
// -ghrender_fps: whole frames per second for host_framerate; 0 = invalid.
inline int ParseFps(const char* text) {
    if(!text||!*text)return 0;
    char* end=NULL;const long value=strtol(text,&end,10);
    return end&&!*end&&value>=10&&value<=240?(int)value:0;
}
// -ghrender_segments: "N" or "N-M", playlist entries numbered from 1, N <= M.
// The playlist's size is checked after it is read.
inline bool ParseRange(const char* text,int& first,int& last) {
    first=last=0;
    if(!text||*text<'1'||*text>'9')return false;
    char* end=NULL;const long a=strtol(text,&end,10);long b=a;
    if(*end=='-') { const char* rest=end+1;if(*rest<'1'||*rest>'9')return false;b=strtol(rest,&end,10); }
    if(*end||a<1||b<a||b>65535)return false;
    first=(int)a;last=(int)b;return true;
}
// A 0/1 option: 0 or 1, -1 for anything else.
inline int ParseSwitch(const char* text) { return text&&text[0]>='0'&&text[0]<='1'&&!text[1]?text[0]-'0':-1; }

// The first frames of a segment are not the run yet: no HUD or the previous
// segment's view until gh_playdemo's presentation conditions hold, and after a
// load the run timer stays paused at the segment's start (shown as zero until
// its first message, the view still the save's) until the load is over for the
// run. A segment opens at its first gameplay frame that is ready with the timer
// past the segment's start (live), or at its maxWait-th gameplay frame whatever
// it shows; from then on every gameplay frame of the segment is kept.
class SegmentGate {
public:
    SegmentGate() { Reset(1); }
    void Reset(int maxWait) { m_open=m_forced=false;m_waited=0;m_maxWait=maxWait>0?maxWait:1; }
    bool Keep(bool gameplay,bool ready,bool timerLive) {
        if(!gameplay)return false;
        if(!m_open) {
            if(ready&&timerLive)m_open=true;
            else if(++m_waited>=m_maxWait)m_open=m_forced=true;
        }
        return m_open;
    }
    bool Forced() const { return m_forced; }
private:
    bool m_open,m_forced;int m_waited,m_maxWait;
};

// Whether a segment's run timer is live: past the segment's start in the
// playlist, or past the lowest value the segment showed when the playlist's
// times do not match the demo's own (a rebuilt or legacy playlist).
class SegmentTimer {
public:
    SegmentTimer() { Reset(); }
    void Reset() { m_low=1e30f; }
    bool Live(bool known,float timer,float start) {
        if(!known)return false;
        const float base=m_low<start?m_low:start;
        if(timer<m_low)m_low=timer;
        return timer>base+0.005f;
    }
private:
    float m_low;
};

// After a load the runner's game drew its first frames many ticks apart (the load's hitches): the demo
// has no view between them, and playback holds or slides one across the gap and then jumps. The local
// player's tick base tells: it stays through such a gap and steps at its end. The segment is at the
// run's pace from the second step on (the first is the first packet after the signon data), or from a
// step no longer than a frame's.
class SegmentPace {
public:
    SegmentPace() { Reset(); }
    void Reset() { m_tick=-1;m_steps=0;m_paced=false; }
    bool Paced(int tickBase) {
        if(!m_paced&&m_tick>=0&&tickBase>m_tick)m_paced=tickBase-m_tick<=3||++m_steps>=2;
        m_tick=tickBase;
        return m_paced;
    }
private:
    int m_tick,m_steps;bool m_paced;
};

// The runner's game can also stop for a moment a few frames after a load: the run timer steps by far more
// than a frame's time, and the view comes back turned by what the mouse did meanwhile. Stopped() is true
// for the frame with such a step and for the one after it: a segment that has only begun starts after them.
class SegmentStop {
public:
    SegmentStop() { Reset(); }
    void Reset() { m_known=false;m_timer=0;m_skip=0; }
    // step: the game time of one frame, seconds.
    bool Stopped(bool known,float timer,float step) {
        if(known) {
            if(m_known&&timer-m_timer>0.2f+step)m_skip=2;
            m_known=true;m_timer=timer;
        }
        if(!m_skip)return false;
        --m_skip;return true;
    }
private:
    bool m_known;float m_timer;int m_skip;
};

// Output frame k lasts [Boundary(k), Boundary(k+1)) samples.
inline long long Boundary(long long frame,int rate,int fps) { return frame*rate/fps; }

// The audio of the kept frames, as blocks of the raw movie WAV copied in order.
// The engine mixes a sound into the WAV in the frame that starts it, so a kept
// frame's audio starts where the WAV stood when that frame began. In game the
// WAV grows by one frame of samples per frame (to a few samples), but frames
// written outside a game (the menu between segments) get whatever the device
// clock gave them, and the first frames after startmovie settle: so each frame
// is placed at its own start. Consecutive frames whose starts stay within
// `slack` samples of one contiguous block share it, so the audio has no seams
// inside a segment.
// A frame the game ran at a time scale (FrameScale) took `scale` frames of game time, and the WAV
// grew by as many frames of samples: its block gives `count` samples made of `span` of the WAV's
// (Squeeze), so the sound is as fast as the picture.
// The engine also mixes ahead by a running mean of the frame's time: after a change of scale the WAV
// runs ahead of the frames by up to the difference of the two frames' samples (`swing`), and comes
// back within a second of the scale's return. Consecutive frames within that stay one stretch of the
// WAV, a block per scale: the sound has no seam at the change and is late by a part of the swing
// while it lasts. The wider tolerance stays until the stretch ends (a load, a frame not kept).
// shortcut: a stretch that begins at a scale (a load inside a fast-forward) keeps that scale's
// mix-ahead as its origin, so after the return to 1 its sound leads by the swing (150 ms for 10 at
// 60) until the next load; anchor such a stretch anew once the scale is back if runs come to do that.
struct Block { long long from,count,span;float scale; };
class AudioMap {
public:
    AudioMap() : m_frames(0),m_lastRaw(-2),m_swing(0) {}
    // raw: the movie frame; start: WAV samples written before it; scale: the frame's time scale.
    void Add(int raw,long long start,int rate,int fps,long long slack,float scale=1) {
        const long long length=Boundary(m_frames+1,rate,fps)-Boundary(m_frames,rate,fps);
        const long long span=scale==1?length:(long long)(length*(double)scale+0.5);
        const long long swing=span>length?span-length:length-span;
        ++m_frames;
        const bool next=raw==m_lastRaw+1&&!m_blocks.empty();m_lastRaw=raw;
        if(!next||swing>m_swing)m_swing=swing;
        if(next) {
            Block& block=m_blocks.back();
            const long long expected=block.from+block.span,loose=(scale>1?(long long)(slack*(double)scale):slack)+m_swing;
            if(start>=expected-loose&&start<=expected+loose) {
                if(block.scale==scale) { block.count+=length;block.span+=span;return; }
                start=expected;
            }
            else m_swing=swing;
        }
        Block block={start,length,span,scale};m_blocks.push_back(block);
    }
    const std::vector<Block>& Blocks() const { return m_blocks; }
    int Frames() const { return m_frames; }
private:
    std::vector<Block> m_blocks;int m_frames,m_lastRaw;long long m_swing;
};

// The PCM layout of a RIFF WAV: data offset and size in bytes.
struct Wav { int channels,rate,bits;unsigned long long offset,bytes; };
inline unsigned Le16(const unsigned char* p) { return p[0]|(unsigned)p[1]<<8; }
inline unsigned long Le32(const unsigned char* p) { return p[0]|(unsigned long)p[1]<<8|(unsigned long)p[2]<<16|(unsigned long)p[3]<<24; }
// head: the first bytes of the file; size: the whole file. A data size of zero
// or past the end (a movie whose header was never finished) means "to the end".
inline bool ParseWav(const unsigned char* head,size_t length,unsigned long long size,Wav& wav) {
    memset(&wav,0,sizeof(wav));
    if(!head||length<12||memcmp(head,"RIFF",4)||memcmp(head+8,"WAVE",4))return false;
    bool format=false;
    for(size_t at=12;at+8<=length;) {
        const unsigned long chunk=Le32(head+at+4);
        if(!memcmp(head+at,"fmt ",4)) {
            if(chunk<16||at+8+16>length||Le16(head+at+8)!=1)return false;
            wav.channels=(int)Le16(head+at+10);wav.rate=(int)Le32(head+at+12);wav.bits=(int)Le16(head+at+22);
            format=wav.channels>0&&wav.channels<=8&&wav.rate>0&&wav.rate<=192000&&(wav.bits==8||wav.bits==16||wav.bits==24||wav.bits==32);
            if(!format)return false;
        } else if(!memcmp(head+at,"data",4)) {
            wav.offset=at+8;
            if(!format||wav.offset>size)return false;
            wav.bytes=chunk&&chunk<=size-wav.offset?chunk:size-wav.offset;
            const unsigned frame=(unsigned)(wav.channels*wav.bits/8);
            wav.bytes-=wav.bytes%frame;
            return true;
        }
        at+=8+chunk+(chunk&1);
    }
    return false;
}
// A 44-byte PCM header for `bytes` of data.
inline void WavHeader(unsigned char out[44],int channels,int rate,int bits,unsigned long bytes) {
    const unsigned long align=(unsigned long)(channels*bits/8),rest[]={36+bytes,16,(unsigned long)rate,(unsigned long)rate*align,bytes};
    memcpy(out,"RIFF",4);memcpy(out+8,"WAVEfmt ",8);memcpy(out+36,"data",4);
    const size_t at[]={4,16,24,28,40};
    for(int i=0;i<5;++i)for(int b=0;b<4;++b)out[at[i]+b]=(unsigned char)(rest[i]>>(8*b));
    const unsigned shorts[]={1,(unsigned)channels,(unsigned)align,(unsigned)bits};const size_t at16[]={20,22,32,34};
    for(int i=0;i<4;++i) { out[at16[i]]=(unsigned char)shorts[i];out[at16[i]+1]=(unsigned char)(shorts[i]>>8); }
}

// The time scale a frame of the job runs at, from the recording's host_timescale (the shipped
// d3_citadel_05 and d3_breen_01 fast-forward their rides at 10): a frame is 1/fps of the video and
// scale/fps of game time. host_framerate, which sets the job's frame step, makes the engine ignore
// host_timescale, so the step itself follows it. Only a fast-forward up to 20 and a frame no longer
// than a second: anything else plays at 1, as it did before the step followed the scale.
inline float FrameScale(float timescale,int fps) { return timescale>1.0f&&timescale<=20.0f&&timescale<=fps?timescale:1.0f; }

// Samples first..first+n-1 of a block of `count` made of `span` of the WAV's: each is the mean of its
// share of them (sound span/count times as fast), or the one at its place when it has none. in: the
// WAV's samples from the first one's share on, `have` of them. 16-bit samples; any other width takes
// the first sample of the share.
inline void Squeeze(const unsigned char* in,long long have,unsigned char* out,long long first,long long n,long long count,long long span,int channels,int bits) {
    const int width=bits/8,frame=channels*width;
    if(span==count) { memcpy(out,in,(size_t)((n<have?n:have)*frame));return; }
    const long long base=first*span/count;
    for(long long j=0;j<n;++j) {
        long long from=(first+j)*span/count-base,to=(first+j+1)*span/count-base;
        if(from>=have)from=have-1;
        if(to<=from)to=from+1;
        if(to>have)to=have;
        for(int c=0;c<channels;++c) {
            unsigned char* o=out+j*frame+c*width;
            if(width!=2) { memcpy(o,in+from*frame+c*width,(size_t)width);continue; }
            long long sum=0;
            for(long long k=from;k<to;++k) { const unsigned char* p=in+k*frame+c*2;sum+=(short)(p[0]|p[1]<<8); }
            const int mean=(int)(sum/(to-from));
            o[0]=(unsigned char)mean;o[1]=(unsigned char)(mean>>8);
        }
    }
}
}
