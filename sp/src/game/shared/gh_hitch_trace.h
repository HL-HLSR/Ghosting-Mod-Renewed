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
    ~CGhHitchScope(){if(m_token)GhOptimizeTrace_End(m_token);}
private:
    uint32_t m_token;
    CGhHitchScope(const CGhHitchScope&);
    CGhHitchScope& operator=(const CGhHitchScope&);
};
#define GH_TRACE_JOIN_INNER(a,b) a##b
#define GH_TRACE_JOIN(a,b) GH_TRACE_JOIN_INNER(a,b)
#define GH_HITCH_SCOPE(name,detail) CGhHitchScope GH_TRACE_JOIN(ghTraceScope_,__LINE__)(name,detail,__FILE__,__LINE__)
#define GH_HITCH_DEEP_SCOPE(name,detail) CGhHitchScope GH_TRACE_JOIN(ghTraceScope_,__LINE__)(name,detail,__FILE__,__LINE__,SGT_TRACE_DEEP|SGT_TRACE_AGGREGATE)
