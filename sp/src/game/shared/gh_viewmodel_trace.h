#ifndef GH_VIEWMODEL_TRACE_H
#define GH_VIEWMODEL_TRACE_H
#ifdef CLIENT_DLL
// Opt-in developer build only; release call sites compile to no-ops.
#if defined(GH_DEVELOPER_VIEWMODEL_TRACE)
bool GhViewModelTraceActive( int slot, const void *owner );
void GhViewModelTraceRecord( const char *stage, int entity, const void *identity,
	unsigned flags, const float *values, int count );
#else
inline bool GhViewModelTraceActive( int, const void * ) { return false; }
inline void GhViewModelTraceRecord( const char *, int, const void *, unsigned, const float *, int ) {}
#endif
#endif
#endif
