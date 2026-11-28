// Compatibility shim replacing 2012 libtcmalloc_minimal.so.4:
// 1) Defers malloc/free/aligned_alloc to modern glibc so hl2_linux, Vulkan drivers,
//    SDL3, and DXVK-Native share a single consistent heap allocator (prevents
//    tcmalloc aborting on aligned_alloc pointers freed via free()).
// 2) Prevents modern Steam's steamclient.so from clobbering LC_ALL="en_US.UTF-8"
//    with "C" via setenv(), which otherwise causes libgtk/libcef to switch the
//    process locale to "C" and triggers 2014 engine.so's modal SetLocale warning.

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

typedef int (*setenv_fn)(const char *, const char *, int);

int setenv(const char *name, const char *value, int overwrite) {
    static setenv_fn real_setenv = NULL;
    if (!real_setenv) {
        real_setenv = (setenv_fn)dlsym(RTLD_NEXT, "setenv");
    }
    if (name && value && strcmp(name, "LC_ALL") == 0 && strcmp(value, "C") == 0) {
        const char *cur = getenv("LC_ALL");
        if (cur && strcmp(cur, "en_US.UTF-8") == 0) {
            return 0;
        }
    }
    return real_setenv ? real_setenv(name, value, overwrite) : -1;
}
