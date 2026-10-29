#pragma once
#include <stdint.h>
#include "sgt_trace_api.h"

#ifdef SGT_INTEGRATION_BUILD
uint32_t GhOptimizeTrace_Begin(const char* name,const char* detail,const char* file,unsigned line,unsigned flags=0);
void GhOptimizeTrace_End(uint32_t token);
void GhOptimizeTrace_Mark(const char* name,const char* detail);
bool GhOptimizeTrace_Enabled();
void GhOptimizeTrace_Frame(unsigned flags,const char* map,int tick);
#else
inline uint32_t GhOptimizeTrace_Begin(const char*,const char*,const char*,unsigned,unsigned=0){return 0;}
inline void GhOptimizeTrace_End(uint32_t){}
inline void GhOptimizeTrace_Mark(const char*,const char*){}
inline bool GhOptimizeTrace_Enabled(){return false;}
inline void GhOptimizeTrace_Frame(unsigned,const char*,int){}
#endif

class CGhHitchScope {
public:
    CGhHitchScope(const char* name,const char* detail,const char* file,unsigned line,unsigned flags=0)
        :m_token(GhOptimizeTrace_Begin(name,detail,file,line,flags)){}
    // A token from GhOptimizeTrace_Begin, or 0 for "not traced" (GH_HITCH_*SCOPE).
    explicit CGhHitchScope(uint32_t token):m_token(token){}
    ~CGhHitchScope(){if(m_token)GhOptimizeTrace_End(m_token);}
private:
    uint32_t m_token;
    CGhHitchScope(const CGhHitchScope&);
    CGhHitchScope& operator=(const CGhHitchScope&);
};
#define GH_TRACE_JOIN_INNER(a,b) a##b
#define GH_TRACE_JOIN(a,b) GH_TRACE_JOIN_INNER(a,b)
// The scope's arguments are evaluated only while tracing is on: the detail is
// often a per-call lookup (GetClassname() in SetupBones and NPCThink is a
// class-map search and a copy into a static buffer) on a hot path.
#define GH_HITCH_SCOPE_FLAGS(name,detail,flags) CGhHitchScope GH_TRACE_JOIN(ghTraceScope_,__LINE__)( \
    GhOptimizeTrace_Enabled() ? GhOptimizeTrace_Begin((name),(detail),__FILE__,__LINE__,(flags)) : (uint32_t)0)
#define GH_HITCH_SCOPE(name,detail) GH_HITCH_SCOPE_FLAGS(name,detail,0)
#define GH_HITCH_DEEP_SCOPE(name,detail) GH_HITCH_SCOPE_FLAGS(name,detail,SGT_TRACE_DEEP|SGT_TRACE_AGGREGATE)
