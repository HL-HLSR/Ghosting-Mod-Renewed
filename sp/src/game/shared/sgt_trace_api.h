#ifndef SGT_TRACE_API_H
#define SGT_TRACE_API_H
#include <stdint.h>
#define SGT_TRACE_API_VERSION 1
#define SGT_TRACE_INTERFACE "SourceGhostingTrace001"
enum { SGT_TRACE_AGGREGATE=1, SGT_TRACE_DEEP=2 };
enum { SGT_TRACE_INGAME=1, SGT_TRACE_PAUSED=2, SGT_TRACE_DEMO=4,
       SGT_TRACE_LOADING=8, SGT_TRACE_FOREGROUND=16 };
typedef struct SGT_TraceAPI {
    uint32_t size,version;
    uint32_t (__cdecl *IsEnabled)();
    uint32_t (__cdecl *Begin)(uint32_t role,const char* name,const char* detail,const char* file,uint32_t line,uint32_t flags);
    void (__cdecl *End)(uint32_t token);
    void (__cdecl *Mark)(uint32_t role,const char* name,const char* detail);
    void (__cdecl *Frame)(uint32_t flags,const char* map,int32_t tick);
} SGT_TraceAPI;
#endif
