#ifndef GH_MEMORY_JOURNAL_H
#define GH_MEMORY_JOURNAL_H
// The pure part of the memory journal (CrashHandler.cpp): one sample a little after each level is in
// game (process private bytes, free address space, the engine's data cache, loaded textures, material
// count), a ring of the latest samples plus the session's first one, and the text the crash log, the
// end of a run, gh_memory and the low-memory console warning print. A 32-bit game has 4 GB of address
// space at most; a player's run crashed in materialsystem.dll with 146 MB of it left after 4 hours
// (2026-11-06), and the log could not say what had grown. No windows.h, no Source headers, no heap:
// the crash path prints the ring. Tested by tools/saveload_lab/memory_journal_tests.cpp.
#include "gh_crash_text.h"   // GhCrashWriter

#define GH_MEM_RING 48                    // samples the crash log and gh_memory list
#define GH_MEM_MAP_LEN 32
#define GH_MEM_UNKNOWN (-1)               // a counter the game could not give
#define GH_MEM_WARN_FREE_MB_DEFAULT 600   // gh_memory_warn_mb's default
#define GH_MEM_RESTART_FREE_MB 1024       // the end of a run advises a restart below this much free space
#define GH_MEM_CRASH_LOW_FREE_MB 400      // the crash summary calls out of memory likely below this
#define GH_MEM_SMALL_GROWTH_MB 100        // growth under this is not explained

// How the level of a sample began (gpGlobals->eLoadType), or the end of a run.
enum GhMemKind { GH_MEM_NEW_MAP = 'N', GH_MEM_LOAD = 'L', GH_MEM_TRANSITION = 'T', GH_MEM_RUN_END = 'E' };

struct GhMemSample {
    unsigned seq;              // 1 = the session's first sample
    unsigned seconds;          // since server.dll started
    char kind;                 // GhMemKind
    char map[GH_MEM_MAP_LEN];
    unsigned privateMB;        // process private bytes
    unsigned freeMB;           // free (unreserved) address space
    unsigned totalMB;          // the address space (2048, or 4096 with the large-address flag)
    int cacheMB;               // the engine's data cache (models, sounds), GH_MEM_UNKNOWN if not known
    int textureMB;             // textures the material system has loaded, GH_MEM_UNKNOWN if not known
    int materials;             // materials the material system knows, GH_MEM_UNKNOWN if not known
};

// Static storage (zero-initialised); Add runs on the main thread, the crash path only reads.
struct GhMemJournal {
    GhMemSample first;
    GhMemSample ring[GH_MEM_RING];
    unsigned total;            // samples added this session
    void Add(const GhMemSample& in) {
        GhMemSample s = in;
        s.seq = total + 1;
        if (total == 0) first = s;
        ring[total % GH_MEM_RING] = s;
        ++total;
    }
    int Count() const { return total < GH_MEM_RING ? (int)total : GH_MEM_RING; }
    // i = 0 is the oldest sample still in the ring.
    const GhMemSample& At(int i) const {
        const unsigned start = total < GH_MEM_RING ? 0u : total % GH_MEM_RING;
        return ring[(start + (unsigned)i) % GH_MEM_RING];
    }
    const GhMemSample* Last() const { return total ? &ring[(total - 1) % GH_MEM_RING] : NULL; }
    const GhMemSample* First() const { return total ? &first : NULL; }
};

// map into a sample (cut to fit, always terminated).
inline void GhMem_SetMap(GhMemSample& s, const char* map) {
    int i = 0;
    if (map) for (; map[i] && i < GH_MEM_MAP_LEN - 1; ++i) s.map[i] = map[i];
    s.map[i] = 0;
}

inline const char* GhMem_KindName(char kind) {
    switch (kind) {
    case GH_MEM_NEW_MAP: return "new map";
    case GH_MEM_LOAD: return "load";
    case GH_MEM_TRANSITION: return "level change";
    case GH_MEM_RUN_END: return "run end";
    default: return "sample";
    }
}

inline void GhMem_Signed(GhCrashWriter& w, int v) {
    if (v < 0) { w.Put('-'); w.Dec((unsigned)(-v)); }
    else { w.Put('+'); w.Dec((unsigned)v); }
}

// "1:02:03"
inline void GhMem_Clock(GhCrashWriter& w, unsigned seconds) {
    w.Dec(seconds / 3600u);
    w.Put(':');
    const unsigned m = (seconds / 60u) % 60u, s = seconds % 60u;
    w.Put((char)('0' + m / 10u)); w.Put((char)('0' + m % 10u));
    w.Put(':');
    w.Put((char)('0' + s / 10u)); w.Put((char)('0' + s % 10u));
}

// "#12 0:41:05 load d2_coast_09: private 2950 MB, free 210 of 4096 MB, cache 120 MB, textures 640 MB,
// materials 2100" (counters the game could not give are left out).
inline int GhMem_SampleLine(const GhMemSample& s, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    w.Put('#'); w.Dec(s.seq); w.Put(' ');
    GhMem_Clock(w, s.seconds);
    w.Put(' '); w.Puts(GhMem_KindName(s.kind));
    w.Put(' '); w.Puts(s.map[0] ? s.map : "(no map)");
    w.Puts(": private "); w.Dec(s.privateMB);
    w.Puts(" MB, free "); w.Dec(s.freeMB); w.Puts(" of "); w.Dec(s.totalMB); w.Puts(" MB");
    if (s.cacheMB >= 0) { w.Puts(", cache "); w.Dec((unsigned)s.cacheMB); w.Puts(" MB"); }
    if (s.textureMB >= 0) { w.Puts(", textures "); w.Dec((unsigned)s.textureMB); w.Puts(" MB"); }
    if (s.materials >= 0) { w.Puts(", materials "); w.Dec((unsigned)s.materials); }
    return w.Done();
}

// "since #1 (0:00:12 d1_trainstation_01): private +2100 MB, free -2200 MB, cache +20 MB, textures +150 MB,
// materials +500" (a counter appears when both samples have it).
inline int GhMem_GrowthLine(const GhMemSample& a, const GhMemSample& b, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    w.Puts("since #"); w.Dec(a.seq); w.Puts(" ("); GhMem_Clock(w, a.seconds);
    w.Put(' '); w.Puts(a.map[0] ? a.map : "(no map)");
    w.Puts("): private "); GhMem_Signed(w, (int)b.privateMB - (int)a.privateMB);
    w.Puts(" MB, free "); GhMem_Signed(w, (int)b.freeMB - (int)a.freeMB); w.Puts(" MB");
    if (a.cacheMB >= 0 && b.cacheMB >= 0) { w.Puts(", cache "); GhMem_Signed(w, b.cacheMB - a.cacheMB); w.Puts(" MB"); }
    if (a.textureMB >= 0 && b.textureMB >= 0) { w.Puts(", textures "); GhMem_Signed(w, b.textureMB - a.textureMB); w.Puts(" MB"); }
    if (a.materials >= 0 && b.materials >= 0) { w.Puts(", materials "); GhMem_Signed(w, b.materials - a.materials); }
    return w.Done();
}

// Which part grew most between a and b, in one sentence. The parts the game can name are the data
// cache and the loaded textures; the rest of the private bytes is what the engine, the mod or an
// add-on keeps or lost, which nothing but a restart gives back.
inline int GhMem_CauseLine(const GhMemSample& a, const GhMemSample& b, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    const int grew = (int)b.privateMB - (int)a.privateMB;
    if (grew < GH_MEM_SMALL_GROWTH_MB) {
        w.Puts("the game's memory grew by less than "); w.Dec(GH_MEM_SMALL_GROWTH_MB);
        w.Puts(" MB since the first level: nothing to explain");
        return w.Done();
    }
    const bool cacheKnown = a.cacheMB >= 0 && b.cacheMB >= 0, texKnown = a.textureMB >= 0 && b.textureMB >= 0;
    const int cache = cacheKnown ? b.cacheMB - a.cacheMB : 0;
    const int tex = texKnown ? b.textureMB - a.textureMB : 0;
    const int rest = grew - cache - tex;
    w.Puts("most of the growth (");
    if (tex >= cache && tex >= rest && texKnown) {
        GhMem_Signed(w, tex); w.Puts(" of "); GhMem_Signed(w, grew);
        w.Puts(" MB) is textures the material system has loaded");
    } else if (cache >= rest && cacheKnown) {
        GhMem_Signed(w, cache); w.Puts(" of "); GhMem_Signed(w, grew);
        w.Puts(" MB) is the engine's data cache (models, sounds)");
    } else {
        GhMem_Signed(w, rest); w.Puts(" of "); GhMem_Signed(w, grew);
        w.Puts(" MB) is outside ");
        if (cacheKnown && texKnown) w.Puts("the data cache and the loaded textures");
        else if (cacheKnown) w.Puts("the data cache (texture memory not known)");
        else if (texKnown) w.Puts("the loaded textures (data cache not known)");
        else w.Puts("what the game can count (no cache or texture counters)");
        w.Puts(": memory the engine, the mod or an add-on keeps or has lost; only a game restart frees it");
    }
    return w.Done();
}

// The crash section's counters at the crash, against the last sample (NULL = none): "at the crash: private
// 2907 MB, free 123 of 4095 MB (since the last sample: private +2578 MB, free -2596 MB; that growth came after
// the last sample, so the samples cannot say what it was)".
inline int GhMem_AtCrashLine(const GhMemSample* last, unsigned privateMB, unsigned freeMB, unsigned totalMB,
                             char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    w.Puts("at the crash: private "); w.Dec(privateMB); w.Puts(" MB, free "); w.Dec(freeMB);
    w.Puts(" of "); w.Dec(totalMB); w.Puts(" MB");
    if (last) {
        const int grew = (int)privateMB - (int)last->privateMB;
        w.Puts(" (since the last sample: private "); GhMem_Signed(w, grew);
        w.Puts(" MB, free "); GhMem_Signed(w, (int)freeMB - (int)last->freeMB); w.Puts(" MB");
        if (grew >= GH_MEM_SMALL_GROWTH_MB)
            w.Puts("; that growth came after the last sample, so the samples cannot say what it was");
        w.Put(')');
    }
    return w.Done();
}

// The console warning while memory is low; warnMB <= 0 turns it off.
inline bool GhMem_ShouldWarn(const GhMemSample& s, int warnMB) {
    return warnMB > 0 && s.freeMB < (unsigned)warnMB;
}

inline int GhMem_WarningLine(const GhMemSample& s, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    w.Puts("Ghosting: the game is low on memory: "); w.Dec(s.freeMB); w.Puts(" MB of ");
    w.Dec(s.totalMB); w.Puts(" MB address space left (the game uses "); w.Dec(s.privateMB);
    w.Puts(" MB). Save and restart the game, or it may crash. gh_memory shows more, gh_memory_warn_mb 0 turns this off.");
    return w.Done();
}

// The end of a run: line 0 the totals, line 1 the cause, line 2 the restart advice (only below
// GH_MEM_RESTART_FREE_MB free). Returns 0 for a line that is not printed.
inline int GhMem_RunEndLine(int line, const GhMemSample& a, const GhMemSample& b, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    if (line == 0) {
        w.Puts("Memory at the end of the run: the game uses "); w.Dec(b.privateMB);
        w.Puts(" MB ("); w.Dec(a.privateMB); w.Puts(" MB at the first level), ");
        w.Dec(b.freeMB); w.Puts(" MB of "); w.Dec(b.totalMB); w.Puts(" MB address space free.");
        return w.Done();
    }
    if (line == 1) {
        char cause[256];
        GhMem_CauseLine(a, b, cause, sizeof(cause));
        w.Puts("Memory: "); w.Puts(cause); w.Put('.');
        return w.Done();
    }
    if (line == 2 && b.freeMB < GH_MEM_RESTART_FREE_MB) {
        w.Puts("Restart the game before the next run: less than "); w.Dec(GH_MEM_RESTART_FREE_MB);
        w.Puts(" MB of address space is free.");
        return w.Done();
    }
    return 0;
}

// The crash summary's memory line: "memory: 146 MB of 4095 MB address space free, private 3030 MB - out
// of memory is likely (under 400 MB free); a 1048576-byte allocation had failed". failedBytes 0 = none
// reported.
inline int GhMem_CrashSummaryLine(unsigned freeMB, unsigned totalMB, unsigned privateMB, unsigned failedBytes,
                                  char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    w.Puts("memory: "); w.Dec(freeMB); w.Puts(" MB of "); w.Dec(totalMB); w.Puts(" MB address space free, private ");
    w.Dec(privateMB); w.Puts(" MB");
    if (freeMB < GH_MEM_CRASH_LOW_FREE_MB) {
        w.Puts(" - out of memory is likely (under "); w.Dec(GH_MEM_CRASH_LOW_FREE_MB); w.Puts(" MB free)");
    }
    if (failedBytes) { w.Puts("; a "); w.Dec(failedBytes); w.Puts("-byte allocation had failed"); }
    return w.Done();
}

#endif // GH_MEMORY_JOURNAL_H
