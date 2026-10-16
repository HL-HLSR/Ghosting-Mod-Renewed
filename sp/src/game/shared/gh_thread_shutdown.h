#pragma once
#include "tier0/threadtools.h"

#ifdef WIN32
#include <windows.h>
#endif

// A worker handle proves termination even if shutdown happens before its first
// instruction. Cancel blocking pipe/file I/O rather than unloading its code.
inline void GhJoinWorker(ThreadHandle_t& thread, bool cancelIo = false) {
    if (!thread) return;
#ifdef WIN32
    typedef BOOL (WINAPI *CancelIoFn)(HANDLE);
    CancelIoFn cancel = cancelIo ? (CancelIoFn)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "CancelSynchronousIo") : NULL;
    if (cancel) {
        while (!ThreadJoin(thread, 50)) cancel((HANDLE)thread);
    } else
#else
    (void)cancelIo;
#endif
    {
        ThreadJoin(thread);
    }
    ReleaseThreadHandle(thread);
    thread = NULL;
}
