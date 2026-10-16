#pragma once

#include <stddef.h>
#include <string.h>

// Shared by file playback and UDP reception. Inputs must be validated before
// they reach the engine, even when a relay already checked them.
namespace GhInput {
inline bool SaneNumber(float value, float limit = 1000000.0f) {
    return value >= -limit && value <= limit; // also rejects NaN and infinities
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
}
