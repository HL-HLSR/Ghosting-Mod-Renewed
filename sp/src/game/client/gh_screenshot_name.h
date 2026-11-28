#pragma once
//=============================================================================
// gh_screenshot_name - the pure half of the F12 screenshot (gh_screenshot.cpp):
// the file name and the shutter click. No engine, no Windows:
// tools\screenshot\screenshot_name_tests.cpp checks it with cl.
//
// A name is <map>_<YYYY-MM-DD>_<HH-MM-SS> (local time), then _2, _3 ... when
// screenshots/<name>.jpg is taken. Only [A-Za-z0-9_-] ever reaches the name.
//=============================================================================
#include <math.h>
#include <string.h>

#define GH_SCREENSHOT_DIR			"screenshots"	// in the mod folder (DEFAULT_WRITE_PATH)
#define GH_SCREENSHOT_MAP_MAX		64				// characters of the map part, at most
#define GH_SCREENSHOT_NAME_MAX		128				// a name without folder and .jpg, terminator included
#define GH_SCREENSHOT_PATH_MAX		(GH_SCREENSHOT_NAME_MAX + 16)
#define GH_SCREENSHOT_MAX_INDEX		9999			// <base>_9999 is the last name tried
#define GH_SCREENSHOT_CLICK_RATE	44100
#define GH_SCREENSHOT_CLICK_SAMPLES	(GH_SCREENSHOT_CLICK_RATE * 120 / 1000)
#define GH_SCREENSHOT_CLICK_BYTES	(44 + 2 * GH_SCREENSHOT_CLICK_SAMPLES)

inline bool GhScreenshot_IsNameChar(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

// Appends s to out (*used characters so far). False, and out empty, when it does not fit.
inline bool GhScreenshot_Append(char* out, int outSize, int* used, const char* s) {
	const int n = (int)strlen(s);
	if (*used + n >= outSize) { out[0] = 0; return false; }
	memcpy(out + *used, s, n);
	*used += n;
	out[*used] = 0;
	return true;
}

// value (>= 0) in decimal, zero-padded to digits.
inline bool GhScreenshot_AppendNum(char* out, int outSize, int* used, int value, int digits) {
	char rev[12], s[12];
	int n = 0;
	unsigned int v = value < 0 ? 0u : (unsigned int)value;
	do { rev[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 10);
	while (n < digits && n < 10) rev[n++] = '0';
	for (int i = 0; i < n; ++i) s[i] = rev[n - 1 - i];
	s[n] = 0;
	return GhScreenshot_Append(out, outSize, used, s);
}

// The map part: levelName as engine->GetLevelName() gives it ("maps/d1_trainstation_01.bsp") without the
// folder and ".bsp", anything outside [A-Za-z0-9_-] as '_', at most GH_SCREENSHOT_MAP_MAX characters (and
// what fits in out). "menu" when not in a level or nothing is left.
inline void GhScreenshot_MapPart(const char* levelName, bool inLevel, char* out, int outSize) {
	if (!out || outSize <= 0) return;
	const char* s = inLevel && levelName ? levelName : "";
	int len = (int)strlen(s);
	if (len >= 5 && (memcmp(s, "maps/", 5) == 0 || memcmp(s, "maps\\", 5) == 0)) { s += 5; len -= 5; }
	if (len >= 4 && s[len - 4] == '.' && (s[len - 3] | 0x20) == 'b' && (s[len - 2] | 0x20) == 's'
		&& (s[len - 1] | 0x20) == 'p')
		len -= 4;
	if (len <= 0) { s = "menu"; len = 4; }
	int n = 0;
	for (; n < len && n < GH_SCREENSHOT_MAP_MAX && n < outSize - 1; ++n)
		out[n] = GhScreenshot_IsNameChar(s[n]) ? s[n] : '_';
	out[n] = 0;
}

// <map>_<YYYY-MM-DD>_<HH-MM-SS>. False, and out empty, when it does not fit.
inline bool GhScreenshot_BaseName(const char* map, int year, int month, int day, int hour, int minute, int second,
	char* out, int outSize) {
	if (!out || outSize <= 0) return false;
	out[0] = 0;
	int used = 0;
	return GhScreenshot_Append(out, outSize, &used, map ? map : "menu")
		&& GhScreenshot_Append(out, outSize, &used, "_") && GhScreenshot_AppendNum(out, outSize, &used, year, 4)
		&& GhScreenshot_Append(out, outSize, &used, "-") && GhScreenshot_AppendNum(out, outSize, &used, month, 2)
		&& GhScreenshot_Append(out, outSize, &used, "-") && GhScreenshot_AppendNum(out, outSize, &used, day, 2)
		&& GhScreenshot_Append(out, outSize, &used, "_") && GhScreenshot_AppendNum(out, outSize, &used, hour, 2)
		&& GhScreenshot_Append(out, outSize, &used, "-") && GhScreenshot_AppendNum(out, outSize, &used, minute, 2)
		&& GhScreenshot_Append(out, outSize, &used, "-") && GhScreenshot_AppendNum(out, outSize, &used, second, 2);
}

// screenshots/<name>.jpg: where the engine's "jpeg <name>" writes. False, and out empty, when it does not fit.
inline bool GhScreenshot_RelPath(const char* name, char* out, int outSize) {
	if (!out || outSize <= 0) return false;
	out[0] = 0;
	int used = 0;
	return name && GhScreenshot_Append(out, outSize, &used, GH_SCREENSHOT_DIR "/")
		&& GhScreenshot_Append(out, outSize, &used, name) && GhScreenshot_Append(out, outSize, &used, ".jpg");
}

// While a demo plays the engine's "jpeg" writes nothing, but "startmovie <dir>/<name>_ tga" does:
// frame >= 0 gives that movie's frame screenshots/<name>_NNNN.tga, frame < 0 the kept screenshots/<name>.tga.
inline bool GhScreenshot_TgaPath(const char* name, int frame, char* out, int outSize) {
	if (!out || outSize <= 0) return false;
	out[0] = 0;
	int used = 0;
	const bool ok = name && GhScreenshot_Append(out, outSize, &used, GH_SCREENSHOT_DIR "/")
		&& GhScreenshot_Append(out, outSize, &used, name)
		&& (frame < 0 || (GhScreenshot_Append(out, outSize, &used, "_") && GhScreenshot_AppendNum(out, outSize, &used, frame, 4)))
		&& GhScreenshot_Append(out, outSize, &used, ".tga");
	if (!ok) out[0] = 0;
	return ok;
}

typedef bool (*GhScreenshotExistsFn)(void* ctx, const char* relPath);

// The first free name from index firstIndex on: index 1 is base itself, index k >= 2 is base_k; free means
// exists(ctx, "screenshots/<name>.jpg") is false. *indexOut gets its index. False, and out empty, when every
// index up to GH_SCREENSHOT_MAX_INDEX is taken or a name does not fit.
inline bool GhScreenshot_UniqueName(const char* base, int firstIndex, GhScreenshotExistsFn exists, void* ctx,
	char* out, int outSize, int* indexOut) {
	if (!out || outSize <= 0) return false;
	out[0] = 0;
	if (!base || !exists) return false;
	for (int k = firstIndex < 1 ? 1 : firstIndex; k <= GH_SCREENSHOT_MAX_INDEX; ++k) {
		int used = 0;
		if (!GhScreenshot_Append(out, outSize, &used, base)) return false;
		if (k > 1 && !(GhScreenshot_Append(out, outSize, &used, "_") && GhScreenshot_AppendNum(out, outSize, &used, k, 1)))
			return false;
		char rel[GH_SCREENSHOT_PATH_MAX];
		if (!GhScreenshot_RelPath(out, rel, (int)sizeof(rel))) { out[0] = 0; return false; }
		if (!exists(ctx, rel)) {
			if (indexOut) *indexOut = k;
			return true;
		}
	}
	out[0] = 0;
	return false;
}

// ---- the shutter click -----------------------------------------------------------------------------------

inline void GhScreenshot_Put16(unsigned char* p, unsigned int v) {
	p[0] = (unsigned char)(v & 0xFF);
	p[1] = (unsigned char)((v >> 8) & 0xFF);
}

inline void GhScreenshot_Put32(unsigned char* p, unsigned int v) {
	GhScreenshot_Put16(p, v & 0xFFFF);
	GhScreenshot_Put16(p + 2, v >> 16);
}

// A camera-shutter click as a whole WAV file (44.1 kHz, 16-bit, mono, 120 ms) for PlaySound(SND_MEMORY):
// two quick decaying bursts of noise and tone, the noise from a fixed-seed LCG. Made at runtime so no sound
// file ships. False when out is smaller than GH_SCREENSHOT_CLICK_BYTES.
inline bool GhScreenshot_BuildClick(unsigned char* out, int outSize) {
	if (!out || outSize < GH_SCREENSHOT_CLICK_BYTES) return false;
	const unsigned int dataBytes = 2u * GH_SCREENSHOT_CLICK_SAMPLES;
	memcpy(out, "RIFF", 4);
	GhScreenshot_Put32(out + 4, 36u + dataBytes);
	memcpy(out + 8, "WAVEfmt ", 8);
	GhScreenshot_Put32(out + 16, 16);							// fmt chunk size
	GhScreenshot_Put16(out + 20, 1);							// PCM
	GhScreenshot_Put16(out + 22, 1);							// mono
	GhScreenshot_Put32(out + 24, GH_SCREENSHOT_CLICK_RATE);
	GhScreenshot_Put32(out + 28, GH_SCREENSHOT_CLICK_RATE * 2);	// bytes per second
	GhScreenshot_Put16(out + 32, 2);							// block align
	GhScreenshot_Put16(out + 34, 16);							// bits per sample
	memcpy(out + 36, "data", 4);
	GhScreenshot_Put32(out + 40, dataBytes);
	unsigned int seed = 0x6D2B79F5u;
	for (int i = 0; i < GH_SCREENSHOT_CLICK_SAMPLES; ++i) {
		const float t = (float)i / (float)GH_SCREENSHOT_CLICK_RATE;
		seed = seed * 1664525u + 1013904223u;
		const float noise = (float)(seed >> 16) / 32767.5f - 1.0f;
		float v = 0.0f;
		if (t < 0.040f)		// the first blade: short and bright
			v += expf(-t / 0.006f) * (0.7f * noise + 0.3f * sinf(6.2831853f * 2400.0f * t));
		const float t2 = t - 0.050f;
		if (t2 >= 0.0f)		// the second, 50 ms later: a little longer and lower
			v += 0.8f * expf(-t2 / 0.010f) * (0.6f * noise + 0.4f * sinf(6.2831853f * 1500.0f * t2));
		int s = (int)(v * 0.35f * 32767.0f);
		if (s > 32767) s = 32767;
		if (s < -32768) s = -32768;
		GhScreenshot_Put16(out + 44 + 2 * i, (unsigned int)s & 0xFFFFu);
	}
	return true;
}

// The picture taken while a demo plays waits for its movie's first frame (gh_screenshot.cpp). One client frame of
// that wait: the frame is on disk - END (our endmovie is due); the movie writer skips this frame (the console is
// open, a loading screen is drawn) - WAIT, and the frame is not counted; else, after limit counted frames, GIVE_UP.
enum { GH_SCREENSHOT_WAIT = 0, GH_SCREENSHOT_END = 1, GH_SCREENSHOT_GIVE_UP = 2 };
static inline int GhScreenshot_FirstFrameStep(int* frames, bool exists, bool skipped, int limit)
{
	if (exists)
		return GH_SCREENSHOT_END;
	if (skipped)
		return GH_SCREENSHOT_WAIT;
	return ++*frames >= limit ? GH_SCREENSHOT_GIVE_UP : GH_SCREENSHOT_WAIT;
}
