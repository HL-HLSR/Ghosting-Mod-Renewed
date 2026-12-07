#pragma once
//=============================================================================
// gh_notice_logic - the pure half of the main-menu notice (gh_notice.cpp).
// No engine, no vgui, no Windows: tools\saveload_lab\notice_tests checks it
// with cl (build-notice-tests.cmd).
//
// The notice is the owner's message about the HLSR launcher, shown once per
// game start over the main menu until the player ticks "don't show again" and
// presses OK. This file decides:
//   - who never sees it: -ghrender (a launcher video export), a game the HLSR
//     launcher started (HLSR_PRESENCE_PIPE + a valid HLSR_PRESENCE_TOKEN, the
//     rule GhPresence_ReadEnvironment uses), a player who dismissed this id;
//   - how the dismissal file (cfg/gh_notice_seen.txt, one id per line) is read
//     and rewritten: a missing or broken file is "not dismissed";
//   - when at game start it opens (the menu up and settled, no level yet);
//   - which close dismisses it (OK with the box ticked, nothing else);
//   - how the text wraps, how the frame fits the screen, which links exist
//     and the command that opens one (explorer.exe, as the crash window does).
//=============================================================================
#include <string.h>
#include <wchar.h>

// The notice's id: a future notice with a new id shows again to everyone.
#define GH_NOTICE_ID				"hlsr-launcher-2026-11"
// The dismissal file, in the mod folder's DEFAULT_WRITE_PATH. Not a cvar:
// HLSR config builds overwrite config.cfg.
#define GH_NOTICE_SEEN_FILE			"cfg/gh_notice_seen.txt"
#define GH_NOTICE_SEEN_MAX_READ		16384	// bytes read from the file, at most
#define GH_NOTICE_SEEN_MAX_IDS		32		// ids kept when it is rewritten (the newest)
#define GH_NOTICE_ID_MAX			64		// characters in an id
#define GH_NOTICE_SEEN_HEADER		"// Ghosting Mod Renewed: notices the player chose not to see again, one id per line.\n"

// The links the game can open. Nothing else is ever opened. The notice's text holds the first
// GH_NOTICE_URL_COUNT of them; the repository is the main menu's (its Discord and GitHub marks).
#define GH_NOTICE_URL_HLSR_INDEX	0
#define GH_NOTICE_URL_DISCORD_INDEX	1
#define GH_NOTICE_URL_COUNT			2
#define GH_NOTICE_URL_GITHUB_INDEX	2

// Font sizes the fit chooses from (pixels, Tahoma).
#define GH_NOTICE_FONT_MIN			10
#define GH_NOTICE_FONT_MAX			28

inline const char* GhNotice_Url(int index) {
	switch (index) {
	case GH_NOTICE_URL_HLSR_INDEX: return "https://hlsr.pro";
	case GH_NOTICE_URL_DISCORD_INDEX: return "https://discord.com/invite/8Np6brWBuz";
	case GH_NOTICE_URL_GITHUB_INDEX: return "https://github.com/prolert/Ghosting-Mod-Renewed";
	default: return NULL;
	}
}

// ---- launched by the HLSR launcher ---------------------------------------------------------------------

// HLSR_PRESENCE_TOKEN as the launcher writes it: exactly 64 lowercase hex digits.
inline bool GhNotice_IsHlsrToken(const char* s) {
	if (!s) return false;
	int n = 0;
	for (; s[n]; ++n) {
		const char c = s[n];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
		if (n >= 64) return false;
	}
	return n == 64;
}

// pipe: HLSR_PRESENCE_PIPE, NULL when unset or longer than the caller's buffer.
inline bool GhNotice_LaunchedByHlsr(const char* pipe, const char* token) {
	return pipe && pipe[0] && GhNotice_IsHlsrToken(token);
}

// ---- who sees it ---------------------------------------------------------------------------------------

enum GhNoticeGate {
	GH_NOTICE_GATE_SHOW,
	GH_NOTICE_GATE_RENDER,		// -ghrender: a launcher video export, no UI at all
	GH_NOTICE_GATE_HLSR,		// the HLSR launcher started this game
	GH_NOTICE_GATE_DISMISSED	// this id is in the dismissal file
};

inline GhNoticeGate GhNotice_Gate(bool renderMode, bool launchedByHlsr, bool dismissed) {
	if (renderMode) return GH_NOTICE_GATE_RENDER;
	if (launchedByHlsr) return GH_NOTICE_GATE_HLSR;
	if (dismissed) return GH_NOTICE_GATE_DISMISSED;
	return GH_NOTICE_GATE_SHOW;
}

inline const char* GhNotice_GateName(GhNoticeGate gate) {
	switch (gate) {
	case GH_NOTICE_GATE_SHOW: return "shown";
	case GH_NOTICE_GATE_RENDER: return "-ghrender";
	case GH_NOTICE_GATE_HLSR: return "launched by the HLSR launcher";
	case GH_NOTICE_GATE_DISMISSED: return "dismissed earlier (" GH_NOTICE_SEEN_FILE ")";
	}
	return "?";
}

// ---- the dismissal file --------------------------------------------------------------------------------

inline bool GhNotice_IsIdChar(char c) {
	return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
}

inline bool GhNotice_IsValidId(const char* s, int len) {
	if (!s || len < 1 || len > GH_NOTICE_ID_MAX) return false;
	for (int i = 0; i < len; ++i)
		if (!GhNotice_IsIdChar(s[i])) return false;
	return true;
}

// The next id line of data[0, len) from *pos on: a line that, without the spaces, tabs and CR around it,
// is a valid id. Comments, blank lines and anything else are skipped. A UTF-8 BOM at the very start is
// skipped. False when there is none left.
inline bool GhNotice_NextId(const char* data, int len, int* pos, int* idStart, int* idLen) {
	if (!data || len <= 0) return false;
	int i = *pos;
	if (i == 0 && len >= 3 && (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB
		&& (unsigned char)data[2] == 0xBF)
		i = 3;
	while (i < len) {
		int end = i;
		while (end < len && data[end] != '\n') ++end;
		int a = i, b = end;
		while (a < b && (data[a] == ' ' || data[a] == '\t' || data[a] == '\r')) ++a;
		while (b > a && (data[b - 1] == ' ' || data[b - 1] == '\t' || data[b - 1] == '\r')) --b;
		i = end < len ? end + 1 : len;
		if (GhNotice_IsValidId(data + a, b - a)) {
			*pos = i;
			*idStart = a;
			*idLen = b - a;
			return true;
		}
	}
	*pos = len;
	return false;
}

inline bool GhNotice_SeenListsId(const char* data, int len, const char* id) {
	if (!id) return false;
	const int want = (int)strlen(id);
	int pos = 0, start = 0, n = 0;
	while (GhNotice_NextId(data, len, &pos, &start, &n))
		if (n == want && memcmp(data + start, id, n) == 0) return true;
	return false;
}

// The file's new text: the header, the old file's ids (each once, the newest GH_NOTICE_SEEN_MAX_IDS - 1,
// in their order, without id), then id. Returns its length (out terminated), or -1 (out empty) when id is
// not a valid id or out is too small.
inline int GhNotice_BuildSeen(const char* old, int oldLen, const char* id, char* out, int outSize) {
	if (out && outSize > 0) out[0] = 0;
	if (!out || outSize <= 0 || !id) return -1;
	const int idLen = (int)strlen(id);
	if (!GhNotice_IsValidId(id, idLen)) return -1;

	// The old ids, each once, without id.
	int starts[256], lens[256], count = 0;
	int pos = 0, s = 0, n = 0;
	while (GhNotice_NextId(old, oldLen, &pos, &s, &n)) {
		if (n == idLen && memcmp(old + s, id, n) == 0) continue;
		bool dup = false;
		for (int k = 0; k < count && !dup; ++k)
			dup = lens[k] == n && memcmp(old + starts[k], old + s, n) == 0;
		if (dup) continue;
		if (count == 256) {				// keep the newest 256 while reading
			memmove(starts, starts + 1, sizeof(starts) - sizeof(starts[0]));
			memmove(lens, lens + 1, sizeof(lens) - sizeof(lens[0]));
			--count;
		}
		starts[count] = s;
		lens[count] = n;
		++count;
	}
	const int first = count > GH_NOTICE_SEEN_MAX_IDS - 1 ? count - (GH_NOTICE_SEEN_MAX_IDS - 1) : 0;

	int used = 0;
	const int headerLen = (int)strlen(GH_NOTICE_SEEN_HEADER);
	int total = headerLen + idLen + 1;
	for (int k = first; k < count; ++k) total += lens[k] + 1;
	if (total >= outSize) return -1;
	memcpy(out + used, GH_NOTICE_SEEN_HEADER, headerLen);
	used += headerLen;
	for (int k = first; k < count; ++k) {
		memcpy(out + used, old + starts[k], lens[k]);
		used += lens[k];
		out[used++] = '\n';
	}
	memcpy(out + used, id, idLen);
	used += idLen;
	out[used++] = '\n';
	out[used] = 0;
	return used;
}

// ---- language ------------------------------------------------------------------------------------------

// uiLanguage: what engine->GetUILanguage gives ("russian", "english", ...). Russian only for "russian".
inline bool GhNotice_IsRussianUi(const char* uiLanguage) {
	if (!uiLanguage) return false;
	const char* want = "russian";
	int i = 0;
	for (; want[i]; ++i) {
		char c = uiLanguage[i];
		if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
		if (c != want[i]) return false;
	}
	return uiLanguage[i] == 0;
}

// ---- when at game start it opens -----------------------------------------------------------------------

enum GhNoticeStep {
	GH_NOTICE_STEP_WAIT,	// not yet
	GH_NOTICE_STEP_OPEN,	// open it now (returned once)
	GH_NOTICE_STEP_MISSED,	// a level or a demo came first: not this game start (returned once)
	GH_NOTICE_STEP_DONE		// decided already
};

// One game start. menuReady: the main menu is up (GameUI visible, nothing loading, no level; a menu
// background map is not a level). levelOrDemo: a real level is loaded or a demo plays. It opens after
// the menu has been ready for settle seconds without a break, and never once a level or demo came first.
struct GhNoticeStart {
	int state;				// 0 waiting, 1 decided
	double readySince;		// < 0: the menu is not ready
	GhNoticeStart() : state(0), readySince(-1.0) {}
	GhNoticeStep Step(bool menuReady, bool levelOrDemo, double now, double settle) {
		if (state) return GH_NOTICE_STEP_DONE;
		if (levelOrDemo) { state = 1; return GH_NOTICE_STEP_MISSED; }
		if (!menuReady) { readySince = -1.0; return GH_NOTICE_STEP_WAIT; }
		if (readySince < 0.0) readySince = now;
		if (now - readySince + 1e-9 < settle) return GH_NOTICE_STEP_WAIT;
		state = 1;
		return GH_NOTICE_STEP_OPEN;
	}
};

// ---- closing -------------------------------------------------------------------------------------------

enum GhNoticeClose {
	GH_NOTICE_CLOSE_OK,		// the OK button (or Enter on it)
	GH_NOTICE_CLOSE_X,		// the window's X (or Esc where vgui lets it close a modal frame): as OK without the tick
	GH_NOTICE_CLOSE_LEVEL	// a level or demo started under it (console, lab automation): not dismissed
};

inline bool GhNotice_ShouldSave(GhNoticeClose how, bool ticked) {
	return how == GH_NOTICE_CLOSE_OK && ticked;
}

inline const char* GhNotice_CloseName(GhNoticeClose how) {
	switch (how) {
	case GH_NOTICE_CLOSE_OK: return "OK";
	case GH_NOTICE_CLOSE_X: return "the window's X";
	case GH_NOTICE_CLOSE_LEVEL: return "a level or demo started";
	}
	return "?";
}

// ---- text: UTF-8 and CRC32 (the dev log line proves which text is compiled in) -------------------------

// UTF-8 of text[0, len) (UTF-16 code units; the notice's texts are all in the BMP). Returns the byte count
// (out terminated) or -1 when out is too small.
inline int GhNotice_Utf8(const wchar_t* text, int len, char* out, int outSize) {
	int used = 0;
	for (int i = 0; i < len; ++i) {
		const unsigned int c = (unsigned int)text[i];
		const int need = c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
		if (used + need >= outSize) { if (outSize > 0) out[0] = 0; return -1; }
		if (need == 1) {
			out[used++] = (char)c;
		} else if (need == 2) {
			out[used++] = (char)(0xC0 | (c >> 6));
			out[used++] = (char)(0x80 | (c & 0x3F));
		} else {
			out[used++] = (char)(0xE0 | (c >> 12));
			out[used++] = (char)(0x80 | ((c >> 6) & 0x3F));
			out[used++] = (char)(0x80 | (c & 0x3F));
		}
	}
	if (used >= outSize) { if (outSize > 0) out[0] = 0; return -1; }
	out[used] = 0;
	return used;
}

// CRC-32 (IEEE, reflected 0xEDB88320, as zlib.crc32).
inline unsigned int GhNotice_Crc32Update(unsigned int crc, const unsigned char* data, int len) {
	for (int i = 0; i < len; ++i) {
		crc ^= data[i];
		for (int k = 0; k < 8; ++k)
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
	}
	return crc;
}

inline unsigned int GhNotice_Crc32(const unsigned char* data, int len) {
	return ~GhNotice_Crc32Update(0xFFFFFFFFu, data, len);
}

// CRC-32 of the UTF-8 of a wide string (BMP), without a buffer: what the game reads back from its own
// controls is checked against the owner's text byte for byte. 0 for NULL or "".
inline unsigned int GhNotice_WideCrc(const wchar_t* text) {
	if (!text || !text[0]) return 0u;
	unsigned int crc = 0xFFFFFFFFu;
	for (const wchar_t* p = text; *p; ++p) {
		char u8[4];
		const int n = GhNotice_Utf8(p, 1, u8, (int)sizeof(u8));
		if (n > 0) crc = GhNotice_Crc32Update(crc, (const unsigned char*)u8, n);
	}
	return ~crc;
}

// ---- the RU / EN switch (top right of the frame, above the text) -------------------------------------------

#define GH_NOTICE_SWITCH_RU_LABEL	L"RU"
#define GH_NOTICE_SWITCH_EN_LABEL	L"EN"

enum GhNoticeSwitchItem {
	GH_NOTICE_SWITCH_NONE = -1,
	GH_NOTICE_SWITCH_RU = 0,
	GH_NOTICE_SWITCH_EN = 1
};

// "RU" (wideRu pixels), a gap, then "EN" (wideEn), left to right.
inline int GhNotice_SwitchWidth(int wideRu, int gap, int wideEn) {
	return wideRu + gap + wideEn;
}

// Which item a click at x (from the switch's left edge) is on: each owns its text and half the gap.
inline GhNoticeSwitchItem GhNotice_SwitchHit(int x, int wideRu, int gap, int wideEn) {
	if (x < 0 || x >= GhNotice_SwitchWidth(wideRu, gap, wideEn)) return GH_NOTICE_SWITCH_NONE;
	return x < wideRu + gap / 2 ? GH_NOTICE_SWITCH_RU : GH_NOTICE_SWITCH_EN;
}

inline bool GhNotice_SwitchIsRussian(GhNoticeSwitchItem item) {
	return item == GH_NOTICE_SWITCH_RU;
}

// ---- wrapping --------------------------------------------------------------------------------------------

struct GhNoticeLine { int start, end; };	// [start, end) of the text: no '\n', no spaces at either end of a wrap
typedef int (*GhNoticeCharWidthFn)(void* ctx, wchar_t ch);

inline int GhNotice_TextWidth(const wchar_t* text, int from, int to, GhNoticeCharWidthFn width, void* ctx) {
	int w = 0;
	for (int i = from; i < to; ++i) w += width(ctx, text[i]);
	return w;
}

// Greedy word wrap of text[0, len) into lines no wider than maxWidth: '\n' ends a line (an empty line is
// a line), a line breaks at its last space that fits, a word wider than a line is cut. Spaces at a break
// and at a line's end are left out. Returns the number of lines; fills out[0, min(count, maxLines)).
inline int GhNotice_Wrap(const wchar_t* text, int len, int maxWidth, GhNoticeCharWidthFn width, void* ctx,
	GhNoticeLine* out, int maxLines) {
	int count = 0;
	int p = 0;
	while (p < len) {
		int q = p;
		while (q < len && text[q] != L'\n') ++q;		// the paragraph is [p, q)
		int s = p;
		bool emitted = false;
		while (s < q || !emitted) {
			int w = 0, i = s, lastSpace = -1;
			while (i < q) {
				const int cw = width(ctx, text[i]);
				if (w + cw > maxWidth && i > s) break;
				if (text[i] == L' ') lastSpace = i;
				w += cw;
				++i;
			}
			int e = i, next = i;
			if (i < q) {								// broke before the paragraph's end
				if (text[i] == L' ') {
					e = i;
				} else if (lastSpace > s) {
					e = lastSpace;
					next = lastSpace + 1;
				}
			}
			while (e > s && text[e - 1] == L' ') --e;
			while (next < q && text[next] == L' ') ++next;
			if (out && count < maxLines) { out[count].start = s; out[count].end = e; }
			++count;
			emitted = true;
			s = next;
		}
		p = q + 1;										// past the '\n'
		if (q < len && p == len) {						// a trailing '\n' ends with an empty line
			if (out && count < maxLines) { out[count].start = len; out[count].end = len; }
			++count;
		}
	}
	return count;
}

// ---- links -------------------------------------------------------------------------------------------------

struct GhNoticeLink { int start, end, url; };	// text[start, end) is GhNotice_Url(url), exactly

// The known URLs in text[0, len): each "https://..." up to whitespace that is exactly one of them.
inline int GhNotice_FindLinks(const wchar_t* text, int len, GhNoticeLink* out, int maxLinks) {
	int count = 0;
	for (int i = 0; i + 8 <= len && count < maxLinks; ++i) {
		if (wcsncmp(text + i, L"https://", 8) != 0) continue;
		int end = i;
		while (end < len && text[end] != L' ' && text[end] != L'\n' && text[end] != L'\t' && text[end] != L'\r') ++end;
		for (int u = 0; u < GH_NOTICE_URL_COUNT; ++u) {
			const char* url = GhNotice_Url(u);
			const int n = (int)strlen(url);
			bool same = n == end - i;
			for (int k = 0; same && k < n; ++k) same = text[i + k] == (wchar_t)url[k];
			if (same) {
				out[count].start = i;
				out[count].end = end;
				out[count].url = u;
				++count;
				break;
			}
		}
		i = end - 1;
	}
	return count;
}

// "<windowsDir>\explorer.exe" "<url>" for CreateProcessW (explorer hands a URL to the default browser),
// the crash window's way (gh_crash_text.h, GhCrash_BuildDiscordCommand). url is an index into the list
// above, never text from anywhere else. False, and out empty, when windowsDir is not absolute or holds a
// '"', the index is unknown, or the command does not fit in outChars (terminator included).
inline bool GhNotice_BuildOpenCommand(const wchar_t* windowsDir, int url, wchar_t* out, int outChars) {
	if (!out || outChars <= 0) return false;
	out[0] = 0;
	const char* u = GhNotice_Url(url);
	if (!u || !windowsDir) return false;
	const bool drive = ((windowsDir[0] >= L'A' && windowsDir[0] <= L'Z') || (windowsDir[0] >= L'a' && windowsDir[0] <= L'z'))
		&& windowsDir[1] == L':' && windowsDir[2] == L'\\';
	const bool unc = windowsDir[0] == L'\\' && windowsDir[1] == L'\\';
	if (!drive && !unc) return false;
	const int dirLen = (int)wcslen(windowsDir);
	for (int i = 0; i < dirLen; ++i)
		if (windowsDir[i] == L'"') return false;
	const wchar_t* sep = windowsDir[dirLen - 1] == L'\\' ? L"" : L"\\";
	const int urlLen = (int)strlen(u);
	const int total = 1 + dirLen + (int)wcslen(sep) + (int)wcslen(L"explorer.exe\" \"") + urlLen + 1;
	if (total >= outChars) return false;
	int used = 0;
	out[used++] = L'"';
	for (int i = 0; i < dirLen; ++i) out[used++] = windowsDir[i];
	for (const wchar_t* s = sep; *s; ++s) out[used++] = *s;
	for (const wchar_t* s = L"explorer.exe\" \""; *s; ++s) out[used++] = *s;
	for (int i = 0; i < urlLen; ++i) out[used++] = (wchar_t)u[i];
	out[used++] = L'"';
	out[used] = 0;
	return true;
}

// ---- fitting the screen -------------------------------------------------------------------------------------

// For one font size: the line height and how many lines the text wraps into at textWide pixels. The game
// measures both languages and gives the larger count: the RU / EN switch swaps the text inside one frame.
typedef void (*GhNoticeMeasureFn)(void* ctx, int fontTall, int textWide, int* lineHeight, int* lines);

struct GhNoticeLayout {
	int fontTall;		// the font size asked for (Tahoma, pixels)
	int margin;			// the frame keeps this far from every screen edge
	int pad;			// client area edge to the switch row, the text's sides and the button row
	int switchTall;		// the RU / EN switch's row, right-aligned, above the text
	int switchGap;		// switch row to the text
	int gap;			// text to the button row
	int rowTall;		// the checkbox / OK row
	int textWide, textTall, lines;
	int frameWide, frameTall;
	bool fits;			// the whole text is inside the frame and the frame on screen
};

// The frame around the text for a screen of screenWide x screenTall: the frame's own edges take chromeWide
// across and chromeTall down (title bar and borders: Frame::GetClientArea). Inside: the switch row, the
// text, the checkbox / OK row. The font starts at a size that grows with the screen height and shrinks
// until everything fits; the text column is about 40 font heights wide (shorter on a narrow screen).
// Below the smallest font the frame is clamped to the screen and fits is false.
inline GhNoticeLayout GhNotice_Fit(int screenWide, int screenTall, int chromeWide, int chromeTall,
	GhNoticeMeasureFn measure, void* ctx) {
	GhNoticeLayout lay;
	memset(&lay, 0, sizeof(lay));
	int start = screenTall / 50;
	if (start < 13) start = 13;
	if (start > GH_NOTICE_FONT_MAX) start = GH_NOTICE_FONT_MAX;
	lay.margin = screenTall / 60 > 8 ? screenTall / 60 : 8;
	const int maxWide = screenWide - 2 * lay.margin, maxTall = screenTall - 2 * lay.margin;
	for (int tall = start; tall >= GH_NOTICE_FONT_MIN; --tall) {
		lay.fontTall = tall;
		lay.pad = tall > 12 ? tall : 12;
		lay.gap = tall * 3 / 4 > 6 ? tall * 3 / 4 : 6;
		lay.rowTall = tall + 14;
		lay.switchTall = tall + 6;
		lay.switchGap = tall / 3 > 4 ? tall / 3 : 4;
		int textWide = tall * 40;
		const int room = maxWide - chromeWide - 2 * lay.pad;
		if (textWide > room) textWide = room;
		if (textWide < 1) textWide = 1;
		int lineHeight = 0, lines = 0;
		measure(ctx, tall, textWide, &lineHeight, &lines);
		lay.textWide = textWide;
		lay.lines = lines;
		lay.textTall = lines * lineHeight;
		lay.frameWide = chromeWide + lay.pad + textWide + lay.pad;
		lay.frameTall = chromeTall + lay.pad + lay.switchTall + lay.switchGap + lay.textTall + lay.gap + lay.rowTall + lay.pad;
		if (lay.frameTall <= maxTall && lay.frameWide <= maxWide) {
			lay.fits = true;
			return lay;
		}
	}
	lay.fits = false;
	if (lay.frameWide > screenWide) lay.frameWide = screenWide;
	if (lay.frameTall > screenTall) lay.frameTall = screenTall;
	return lay;
}
