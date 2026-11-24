#pragma once
#include <limits.h>
#include <stdint.h>

namespace sgt { namespace demo_clock {
// Owned native demos follow the same host chronology as .run: genuine pauses
// remain stationary intervals instead of silently disappearing from playback.
class Projection {
    bool armed_,ready_,failed_;
    int native_,host_,start_,last_host_;
public:
    Projection():armed_(false),ready_(false),failed_(false),native_(0),host_(0),start_(0),last_host_(0) {}
    void Arm() { armed_=true;ready_=failed_=false; }
    void Disarm() { armed_=ready_=false; }
    bool Failed() const { return failed_; }
    bool Ready() const { return ready_; }
    int Read(int native_tick,int host_tick,int start_tick) {
        if(!armed_||failed_)return native_tick;
        if(host_tick<0||start_tick<0) {
            if(ready_)failed_=true;
            return native_tick; // signon must not establish an invented epoch
        }
        if(!ready_) {
            if(native_tick<0)return native_tick;
            native_=native_tick;host_=last_host_=host_tick;start_=start_tick;ready_=true;
            return native_tick;
        }
        if(host_tick<last_host_) { failed_=true;return native_tick; }
        if(start_tick!=start_) {
            // The engine can move its recording start again just after the
            // anchor while its own clock still reads the anchor value. That is
            // the same recording; a new record command calls Arm() anyway.
            if(native_tick!=native_) { failed_=true;return native_tick; }
            start_=start_tick;
            // Nothing stamped past the anchor yet: follow the engine exactly.
            // Otherwise keep the host anchor, so stamps never go backward.
            if(last_host_==host_) { host_=last_host_=host_tick;return native_tick; }
        }
        const int64_t projected=int64_t(native_)+int64_t(host_tick)-host_;
        if(projected<0||projected>INT_MAX) { failed_=true;return native_tick; }
        last_host_=host_tick;
        return int(projected);
    }
};
}}
