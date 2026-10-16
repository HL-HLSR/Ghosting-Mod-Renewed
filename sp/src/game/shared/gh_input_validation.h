#pragma once

#include <stddef.h>
#include <string.h>

// Shared by file playback and UDP reception. Inputs must be validated before
// they reach the engine, even when a relay already checked them.
namespace GhInput {
// Bit tests, not comparisons: the game DLLs build with /fp:fast, where the
// compiler may fold `x != x` to false and need not order NaN comparisons.
inline unsigned int FloatBits(float value) {
    unsigned int bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}
inline bool IsNaN(float value) {
    const unsigned int bits = FloatBits(value);
    return (bits & 0x7F800000u) == 0x7F800000u && (bits & 0x007FFFFFu) != 0;
}
inline bool SaneNumber(float value, float limit = 1000000.0f) {
    if ((FloatBits(value) & 0x7F800000u) == 0x7F800000u) return false; // NaN or infinity
    return value >= -limit && value <= limit;
}
inline bool SafeIdentifier(const char* text, size_t maxLength) {
    if (!text || !text[0] || strlen(text) > maxLength || strstr(text, "..")) return false;
    for (const char* p = text; *p; ++p) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.')) return false;
    }
    return true;
}
inline bool SafeModelPath(const char* text) {
    if (!text || !text[0]) return true; // not holding a prop
    const size_t length = strlen(text);
    if (length < 12 || length > 63 || strncmp(text, "models/", 7) ||
        strcmp(text + length - 4, ".mdl") || strstr(text, "..") || strstr(text, "//")) return false;
    for (const char* p = text; *p; ++p) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.' || *p == '/')) return false;
    }
    return true;
}
// Canonical form of a held prop's model name, for the recorder, the online
// sender and both readers alike: leading "./" dropped, '\' -> '/', lower
// case - all spellings the engine accepts for the same file ("models\Gibs\..."
// from propdata gibs, "./models/props_C17/..." in ep2_outland_09) - then
// SafeModelPath. Returns false with `out` empty when the result is unsafe or
// would not fit: a name cut short loses its ".mdl" and is useless anyway.
// The model lookups downstream (Q_stricmp, FileExists, PrecacheModel) are
// case-insensitive, so lower case changes nothing there - and it is what
// older readers, whose SafeModelPath wants a lower-case "models/", accept.
inline bool NormalizeModelPath(const char* in, char* out, size_t outSize) {
    if (!out || !outSize) return false;
    out[0] = 0;
    if (!in) return false;
    while (in[0] == '.' && (in[1] == '/' || in[1] == '\\')) in += 2;
    size_t n = 0;
    for (; in[n]; ++n) {
        if (n + 1 >= outSize) { out[0] = 0; return false; } // would truncate
        char c = in[n];
        if (c == '\\') c = '/';
        else if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[n] = c;
    }
    out[n] = 0;
    if (!SafeModelPath(out)) { out[0] = 0; return false; }
    return true;
}
}
