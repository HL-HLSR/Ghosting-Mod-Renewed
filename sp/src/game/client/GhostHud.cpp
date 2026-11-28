#include "cbase.h"
#include "hudelement.h"
#include "hud_numericdisplay.h"
#include "hud_macros.h"
#include "iclientmode.h"
#include "view.h"
#include "filesystem.h"
#include "c_baseplayer.h"
#include "c_ghost_animating.h"
#include "ghost_weapons.h"
#include "gh_hud_color.h"
#include "gh_goldsrc_tag.h"
#include "cdll_util.h"

using namespace vgui;

#include <vgui_controls/Panel.h>
#include <vgui_controls/Frame.h>
#include <vgui/IScheme.h>
#include <vgui/ISurface.h>
#include <vgui/ILocalize.h>
#include <vgui_controls/AnimationController.h>

#include "vgui_helpers.h"

static ConVar gh_hud("gh_hud", "1",
					 FCVAR_CLIENTDLL | FCVAR_ARCHIVE, 
					 "Turn the Ghosts display on/off.");

static ConVar gh_hud_custom("gh_hud_custom", "0",
									   FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
									   "Turns on HudLayout.res options for GhostHud." );

// Race status codes (must match the host/server.dll: packet type 10 / GhostRaceStatus).
enum { RS_NONE = 0, RS_READY = 1, RS_LOADING = 2, RS_INRACE = 3, RS_DONE = 4 };

static const char* RaceStatusText(int s)
{
	switch (s)
	{
	case RS_READY:   return "READY";
	case RS_LOADING: return "LOADING...";
	case RS_INRACE:  return "IN RACE";
	case RS_DONE:    return "DONE";
	default:         return "";
	}
}

class GhostHud : public CHudElement, public Panel {

	DECLARE_CLASS_SIMPLE(GhostHud, Panel);

public:
	GhostHud(const char *pElementName);
	virtual void Init();
	virtual bool ShouldDraw()
	{
		// Only show the panel (and its transparent background box) when there is
		// actual content: a playing ghost (gh_play) or players on the online
		// server. With an empty list the old code still drew the empty rectangle.
		return gh_hud.GetBool() && ghosts.Count() > 0 && CHudElement::ShouldDraw();
	}
	// The HUD outlives map loads, disconnects and demo playback, and a row whose
	// RemoveGhost could not be delivered (no player, signon window) would stay
	// forever. Start every level empty: server.dll re-sends every live row once
	// the client is back in game (GhostOnlineEngine::resyncClientHud). This also
	// drops rows a demo replayed.
	virtual void LevelShutdown() { ghosts.RemoveAll(); }
	void MsgFunc_GhostHud_AddGhost(bf_read &msg);
	void MsgFunc_GhostHud_RemoveGhost(bf_read &msg);
	void MsgFunc_GhostHud_UpdateGhost(bf_read &msg);
	void MsgFunc_GhostRaceStatus(bf_read &msg);
	void MsgFunc_GhostForceMap(bf_read &msg);
	void MsgFunc_GhostPlaySound(bf_read &msg);
	void MsgFunc_GhostSpectate(bf_read &msg);

	virtual void ApplySchemeSettings(IScheme *pScheme);
	virtual void OnThink();
	virtual void Paint();

	// True while any tracked player carries a race status/runner flag.
	bool RaceActive();

private:
	struct RowPrep {
		int ghostIdx;
		wchar_t name[64];
		bool sameMap;
		wchar_t arrow;
		wchar_t mid[48];	// distance ("42m") when on the same map, else the map name
		wchar_t status[64];	// fits "SPECTATING <name>"
	};
	struct LayoutMetrics {
		int nRows;
		int fontTall;
		int rowStep;
		int padY;
		int col1;
		int col2;
		int col3;
		int arrowW;
		int smallGap;
		int wantWide;
		int wantTall;
		bool bRace;
	};
	bool ComputeLayout(RowPrep *rows, int maxRows, LayoutMetrics &out);

	int initialTall;
	struct GhostData {
		size_t runPtr;
		char name[32];
		char map[32];
		int step;
		float flYawDelta;
		float flDistance;
		int raceStatus;   // RS_* code
		bool isRunner;    // true = participating in the current race
		char spectating[32];  // name of the ghost this player is spectating ("" = none)
	};
	CUtlVector<GhostData> ghosts;

protected:
	CPanelAnimationVar(float, m_flBlur, "Blur", "0");
	CPanelAnimationVar(Color, m_TextColor, "TextColor", "FgColor");
	CPanelAnimationVar(Color, m_Ammo2Color, "Ammo2Color", "FgColor");

	CPanelAnimationVar(HFont, m_hNumberFont, "NumberFont", "HudNumbers");
	CPanelAnimationVar(HFont, m_hNumberGlowFont, "NumberGlowFont", 
		"HudNumbersGlow");
	CPanelAnimationVar(HFont, m_hSmallNumberFont, "SmallNumberFont", 
		"HudNumbersSmall");
	CPanelAnimationVar(HFont, m_hTextFont, "TextFont", "GhostHudFont");

	CPanelAnimationVar(Color, m_GhostNameColor, "GhostNameColor", "FgColor");
	CPanelAnimationVar(Color, m_GhostDirColor, "GhostDirColor", "255 255 255 150");
	CPanelAnimationVar(Color, m_GhostDistColor, "GhostDistColor", "255 255 255 150");
	CPanelAnimationVar(Color, m_GhostMapColor, "GhostMapColor", "255 255 255 150");

	CPanelAnimationVarAliasType(float, text_xpos, "text_xpos", "8", 
		"proportional_float");
	CPanelAnimationVarAliasType(float, text_ypos, "text_ypos", "20", 
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit_xpos, "digit_xpos", "50", 
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit_ypos, "digit_ypos", "2", 
		"proportional_float");

};

DECLARE_HUDELEMENT(GhostHud);
DECLARE_HUD_MESSAGE(GhostHud, GhostHud_AddGhost);
DECLARE_HUD_MESSAGE(GhostHud, GhostHud_RemoveGhost);
DECLARE_HUD_MESSAGE(GhostHud, GhostHud_UpdateGhost);
DECLARE_HUD_MESSAGE(GhostHud, GhostRaceStatus);
DECLARE_HUD_MESSAGE(GhostHud, GhostForceMap);
DECLARE_HUD_MESSAGE(GhostHud, GhostPlaySound);
DECLARE_HUD_MESSAGE(GhostHud, GhostSpectate);

GhostHud::GhostHud(const char *pElementName) :
	CHudElement(pElementName), Panel(NULL, "GhostHud")
{
	SetParent(g_pClientMode->GetViewport());
}

void GhostHud::Init()
{
	HOOK_HUD_MESSAGE(GhostHud, GhostHud_AddGhost);
	HOOK_HUD_MESSAGE(GhostHud, GhostHud_RemoveGhost);
	HOOK_HUD_MESSAGE(GhostHud, GhostHud_UpdateGhost);
	HOOK_HUD_MESSAGE(GhostHud, GhostRaceStatus);
	HOOK_HUD_MESSAGE(GhostHud, GhostForceMap);
	HOOK_HUD_MESSAGE(GhostHud, GhostPlaySound);
	HOOK_HUD_MESSAGE(GhostHud, GhostSpectate);
	initialTall = 48;
}

void GhostHud::ApplySchemeSettings(IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
	if (!m_hTextFont || surface()->GetFontTall(m_hTextFont) <= 0)
		m_hTextFont = pScheme->GetFont("GhostHudFont", true);
	if (!m_hTextFont || surface()->GetFontTall(m_hTextFont) <= 0)
		m_hTextFont = pScheme->GetFont("Default", true);
}

// Race: the host tells us to load the shared start save so everyone begins from
// the exact same point. Sanitize to a bare token (no spaces/semicolons) so the
// console command can't be injected into.
void GhostHud::MsgFunc_GhostForceMap(bf_read &msg)
{
	char savename[64];
	msg.ReadString(savename, sizeof(savename));

	// A .dem replays the race control messages it recorded. Running `load` from
	// playback would end the demo (or a gh_playdemo playlist) and drop the
	// viewer into their own save.
	if (engine->IsPlayingDemo())
		return;

	char clean[64];
	int w = 0;
	for (int r = 0; savename[r] && w < (int)sizeof(clean) - 1; r++)
	{
		char c = savename[r];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')
			clean[w++] = c;
	}
	clean[w] = '\0';
	if (!clean[0])
		return;

	// The race requires a save with this name; warn if it's missing (the host also
	// announces the requirement). Best-effort - we still attempt the load.
	char savePath[128];
	Q_snprintf(savePath, sizeof(savePath), "SAVE/%s.sav", clean);
	if (filesystem && !filesystem->FileExists(savePath, "MOD"))
		Warning("[Race] Save '%s' not found - you need a save named '%s' to race!\n", clean, clean);

	char cmd[96];
	Q_snprintf(cmd, sizeof(cmd), "load %s\n", clean);
	engine->ClientCmd_Unrestricted(cmd);
}

// Race: the host asks us to play a 2D sound (countdown three/two/one, race hint).
// The path is relative to the sound/ folder. Sanitize to a safe filename path so
// nothing weird can be piped through, then play it non-positionally.
void GhostHud::MsgFunc_GhostPlaySound(bf_read &msg)
{
	char path[128];
	msg.ReadString(path, sizeof(path));

	char clean[128];
	int w = 0;
	for (int r = 0; path[r] && w < (int)sizeof(clean) - 1; r++)
	{
		char c = path[r];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
			|| c == '_' || c == '/' || c == '.' || c == '-')
			clean[w++] = c;
	}
	clean[w] = '\0';
	if (!clean[0])
		return;

	surface()->PlaySound(clean);
}

// Race status for an online player: run pointer + status + isRunner. Keyed by
// the run pointer like every other table message. Matching by name picked the
// first row with that nick, which could be an offline gh_play replay of the
// same player (or "bob" for "Bob", whom the server treats as someone else).
void GhostHud::MsgFunc_GhostRaceStatus(bf_read &msg)
{
	size_t ptr = (size_t)msg.ReadLong();
	int status = msg.ReadByte();
	bool isRunner = (msg.ReadByte() != 0);

	int size = ghosts.Count();
	for (int i = 0; i < size; i++)
	{
		if (ghosts[i].runPtr == ptr)
		{
			ghosts[i].raceStatus = status;
			ghosts[i].isRunner = isRunner;
			break;
		}
	}
}

// A player's spectate status: run pointer of the spectator + the name of the
// ghost they watch ("" clears it). Keyed by run pointer like race status.
void GhostHud::MsgFunc_GhostSpectate(bf_read &msg)
{
	size_t ptr = (size_t)msg.ReadLong();
	char target[32];
	msg.ReadString(target, sizeof(target));

	int size = ghosts.Count();
	for (int i = 0; i < size; i++)
	{
		if (ghosts[i].runPtr == ptr)
		{
			Q_strncpy(ghosts[i].spectating, target, sizeof(ghosts[i].spectating));
			break;
		}
	}
}

bool GhostHud::RaceActive()
{
	int size = ghosts.Count();
	for (int i = 0; i < size; i++)
		if (ghosts[i].isRunner || ghosts[i].raceStatus != RS_NONE)
			return true;
	return false;
}

// gh_serverlist.cpp: the game menu's Start race joins a race someone else set
// up (/ready) instead of asking for a second one (/race), which the host refuses.
bool GhostHud_RaceActive()
{
	GhostHud *pHud = GET_HUDELEMENT(GhostHud);
	return pHud && pHud->RaceActive();
}


void GhostHud::MsgFunc_GhostHud_RemoveGhost(bf_read &msg)  {
	size_t ptr = msg.ReadLong();

	int size = ghosts.Count();
	for (int i = 0; i < size; i++)
		if (ghosts[i].runPtr == ptr) {
			ghosts.Remove(i);
			break;
		}
}

void splitByDelimiter(const char* toSplit, const char* delim, CUtlVector<const char*> &toCopyInto) {
	char toBeSplit[1000];
	strcpy(toBeSplit, toSplit);
	char* parts[100] = {0};
	unsigned int index = 0;
	parts[index] = strtok(toBeSplit, delim);
	while(parts[index] != 0)
	{
		toCopyInto.AddToTail(parts[index]);
		++index;
		parts[index] = strtok(0, delim);
	}  
}

void GhostHud::MsgFunc_GhostHud_AddGhost(bf_read &msg) {
	struct GhostData gd;
	memset(&gd, 0, sizeof(gd));

	gd.runPtr = msg.ReadLong();
	msg.ReadString(gd.name, sizeof(gd.name));
	msg.ReadString(gd.map, sizeof(gd.map));

	// The same key again is the server's post-load resync, or a new run that
	// got the address of one whose RemoveGhost never arrived. Either way the
	// row is replaced: a duplicate would shadow the live one, since Update and
	// Remove only ever reach the first match.
	for (int i = 0; i < ghosts.Count(); i++)
	{
		if (ghosts[i].runPtr == gd.runPtr)
		{
			ghosts[i] = gd;
			return;
		}
	}
	ghosts.AddToTail(gd);
}

void GhostHud::MsgFunc_GhostHud_UpdateGhost(bf_read &msg) {
	//TODO update map and step (maybe calculate time)

	size_t ptr = msg.ReadLong();
	int size = ghosts.Count();
	for (int i = 0; i < size; i++ ) {
		GhostData &gh = ghosts[i];

		if (gh.runPtr == ptr) {
			gh.step = msg.ReadLong();
			msg.ReadString(gh.map, sizeof(gh.map));
			gh.flYawDelta = msg.ReadFloat();
			gh.flDistance = msg.ReadFloat();
			break;
		}
	}
}

template<class T, size_t nSize>
void EllipsString(T(&newString)[nSize], char *pszString, int nMaxLen, bool bBack = false)
{
	int nStrLen = strlen(pszString);

	memset(newString, NULL, nSize);

	if (nMaxLen > nStrLen)
	{
		size_t copyLen = (size_t)nStrLen < nSize ? (size_t)nStrLen : nSize;
		memcpy(newString, pszString, copyLen);
		return;
	}

	char pszNewString[256];
	memset(pszNewString, NULL, sizeof(pszNewString));

	if (bBack)
	{
		memset(pszNewString, '.', 3);

		for (int i = nStrLen - nMaxLen, i2 = 0; i < nStrLen; i++, i2++)
			pszNewString[i2 + 3] = pszString[i];
	}
	else
		for (int i = 0; i < nStrLen; i++)
			if (i >= nMaxLen && i < nMaxLen + 3)
				pszNewString[i] = '.';
			else if (i < nMaxLen)
				pszNewString[i] = pszString[i];
			else
				pszNewString[i] = NULL;

	size_t copyLen = sizeof(pszNewString) < nSize ? sizeof(pszNewString) : nSize;
	memcpy(newString, pszNewString, copyLen);
}

// Nicks arrive as UTF-8 while the cut counts BYTES (so do the buffers on the
// other side), and ConvertANSIToUnicode turns a half letter into a '?'. Call
// this on a string that was just cut: it drops the last character only when
// that character is incomplete. The old version dropped any final multi-byte
// character, so every short Cyrillic nick lost its last letter. Continuation
// bytes are 10xxxxxx and a UTF-8 sequence is at most four bytes, so the walk
// back is at most three steps.
static void TrimToCharBoundary(char* pszText)
{
	const int nLen = Q_strlen(pszText);
	int nStart = nLen;
	while (nStart > 0 && nLen - nStart < 3 && ((unsigned char)pszText[nStart - 1] & 0xC0) == 0x80)
		nStart--;
	if (nStart == 0)
	{
		pszText[0] = '\0';	// nothing but stray continuation bytes
		return;
	}

	// The byte before the continuations leads the last character; it says how
	// long that character has to be.
	const unsigned char lead = (unsigned char)pszText[nStart - 1];
	int nNeed;
	if (lead < 0x80)		nNeed = 1;
	else if (lead >= 0xF0)	nNeed = 4;
	else if (lead >= 0xE0)	nNeed = 3;
	else if (lead >= 0xC0)	nNeed = 2;
	else					nNeed = 0;	// a fourth continuation byte: no character at all
	const int nHave = nLen - (nStart - 1);

	if (nNeed == 1)
		pszText[nStart] = '\0';			// ASCII, then strays (if any): drop the strays
	else if (nHave != nNeed)
		pszText[nStart - 1] = '\0';		// cut short (or malformed): drop the whole sequence
	// else the last character is complete - keep it
}

// Truncate a UTF-8 string to at most nMaxChars Unicode codepoints and append
// "..." if it was shortened. Counting codepoints instead of raw bytes keeps
// Cyrillic and Latin nicknames at the same visual budget (12 bytes used to
// cut Cyrillic names to only 6 letters).
static void TruncateUtf8ByChars(char* pszText, int nMaxChars, int nBufSize)
{
	int nChars = 0;
	int nCutByte = -1;
	for (int i = 0; pszText[i] != '\0'; i++)
	{
		if (((unsigned char)pszText[i] & 0xC0) != 0x80)
		{
			if (nChars == nMaxChars)
			{
				nCutByte = i;
				break;
			}
			nChars++;
		}
	}
	if (nCutByte >= 0)
	{
		pszText[nCutByte] = '\0';
		TrimToCharBoundary(pszText);
		Q_strncat(pszText, "...", nBufSize, COPY_ALL_CHARACTERS);
	}
}

template<class T, size_t nSize>
void GetCurrentMap(T(&mapName)[nSize])
{
	memset(mapName, 0, nSize);
	const char *pszLevel = engine->GetLevelName();
	if (!pszLevel || Q_strlen(pszLevel) <= 9)
		return;
	Q_strncpy(mapName, pszLevel + 5, nSize);

	int nStrLen = strlen(mapName);
	if (nStrLen > 4)
		mapName[nStrLen - 4] = '\0';
}

bool GhostHud::ComputeLayout(RowPrep *rows, int maxRows, LayoutMetrics &out)
{
	const int size = ghosts.Count();
	if (size <= 0 || !m_hTextFont)
		return false;

	out.bRace = RaceActive();

	// Draw order: during a race put runners first (top of the list), spectators after.
	CUtlVector<int> order;
	if (out.bRace) {
		for (int i = 0; i < size; i++) if (ghosts[i].isRunner) order.AddToTail(i);
		for (int i = 0; i < size; i++) if (!ghosts[i].isRunner) order.AddToTail(i);
	} else {
		for (int i = 0; i < size; i++) order.AddToTail(i);
	}

	// Columns: [name] [arrow + distance | map] [race status]. We MEASURE the widest
	// entry in each column and space both columns and rows from the active font's
	// real pixel metrics, so nicknames never overlap or clip at any resolution.
	const int nMaxNameChars = 18, nMaxMapLength = 16;
	const int fontTall = MAX(1, surface()->GetFontTall(m_hTextFont));
	const int rowGap = MAX(2, fontTall / 5);
	const int rowStep = fontTall + rowGap;
	const int padX = MAX((int)text_xpos, MAX(6, fontTall / 2));
	const int padY = MAX((int)text_ypos, MAX(4, fontTall / 3));
	const int colGap = MAX(fontTall, 12);
	const int smallGap = MAX(3, fontTall / 3);

	static const wchar_t s_Arrows[4] = { L'↑', L'↓', L'←', L'→' };
	int arrowW = 0;
	for (int a = 0; a < 4; a++)
	{
		int aw = surface()->GetCharacterWidth(m_hTextFont, (int)s_Arrows[a]);
		if (aw > arrowW) arrowW = aw;
	}
	if (arrowW < 6) arrowW = fontTall;

	int nRows = order.Count();
	if (nRows > maxRows) nRows = maxRows;

	char szCurMap[128];
	GetCurrentMap(szCurMap);

	int nameMaxW = 0, midMaxW = 0, statusMaxW = 0, w, h;
	for (int oi = 0; oi < nRows; oi++) {
		int i = order[oi];
		RowPrep& rp = rows[oi];
		rp.ghostIdx = i;

		char el[256];
		Q_strncpy(el, ghosts[i].name, sizeof(el));
		// A -truehl1 runner's name ends in the [GoldSrc] tag, and the tag is what
		// the list is there to show: cut with the rest, "ScriptedSnark [GoldSrc]"
		// lost it entirely. Set it aside, cap the name by UTF-8 characters, then
		// re-attach the tag whole.
		char szTag[16];
		szTag[0] = '\0';
		const int nTagLen = (int)sizeof(GH_GOLDSRC_TAG) - 1;
		const int nFullLen = Q_strlen(el);
		if (nFullLen > nTagLen && Q_strcmp(el + nFullLen - nTagLen, GH_GOLDSRC_TAG) == 0) {
			Q_strncpy(szTag, el + nFullLen - nTagLen, sizeof(szTag));
			el[nFullLen - nTagLen] = '\0';
		}
		TruncateUtf8ByChars(el, nMaxNameChars, sizeof(el));
		Q_strncat(el, szTag, sizeof(el), COPY_ALL_CHARACTERS);
		g_pVGuiLocalize->ConvertANSIToUnicode(el, rp.name, sizeof(rp.name));

		rp.sameMap = (szCurMap[0] != '\0' && Q_strcmp(szCurMap, ghosts[i].map) == 0);
		rp.arrow = L'?';
		rp.mid[0] = 0;
		if (rp.sameMap) {
			float flAdy = ghosts[i].flYawDelta;
			if ((flAdy >= 0 && flAdy <= 50) || (flAdy <= 0 && flAdy >= -50))       rp.arrow = L'↑';
			else if ((flAdy >= 130 && flAdy <= 180) || (flAdy <= -130 && flAdy >= -180)) rp.arrow = L'↓';
			else if (flAdy < 0)                                                    rp.arrow = L'←';
			else if (flAdy > 0)                                                    rp.arrow = L'→';
			V_snwprintf(rp.mid, ARRAYSIZE(rp.mid), L"%im", (int)(ghosts[i].flDistance * 0.019f));
		} else {
			char mapEl[256];
			EllipsString(mapEl, ghosts[i].map, nMaxMapLength, true);
			g_pVGuiLocalize->ConvertANSIToUnicode(mapEl, rp.mid, sizeof(rp.mid));
		}

		// Status column: race status, or "SPECTATING <name>" when this player is
		// watching a ghost (spectate takes precedence - it's the current activity).
		if (ghosts[i].spectating[0]) {
			char spec[64];
			Q_snprintf(spec, sizeof(spec), "SPECTATING %s", ghosts[i].spectating);
			g_pVGuiLocalize->ConvertANSIToUnicode(spec, rp.status, sizeof(rp.status));
		} else {
			g_pVGuiLocalize->ConvertANSIToUnicode(RaceStatusText(ghosts[i].raceStatus), rp.status, sizeof(rp.status));
		}

		surface()->GetTextSize(m_hTextFont, rp.name, w, h);
		if (w > nameMaxW) nameMaxW = w;
		surface()->GetTextSize(m_hTextFont, rp.mid, w, h);
		int mw = rp.sameMap ? (arrowW + smallGap + w) : w;
		if (mw > midMaxW) midMaxW = mw;
		if (rp.status[0]) {
			surface()->GetTextSize(m_hTextFont, rp.status, w, h);
			if (w > statusMaxW) statusMaxW = w;
		}
	}

	out.nRows = nRows;
	out.fontTall = fontTall;
	out.rowStep = rowStep;
	out.padY = padY;
	out.arrowW = arrowW;
	out.smallGap = smallGap;
	out.col1 = padX;
	out.col2 = out.col1 + nameMaxW + colGap;
	out.col3 = out.col2 + midMaxW + colGap;
	out.wantWide = (statusMaxW > 0 ? out.col3 + statusMaxW : out.col2 + midMaxW) + padX;
	const int contentTall = nRows * rowStep - rowGap;
	out.wantTall = padY + contentTall + padY;
	return true;
}

void GhostHud::OnThink()
{
	BaseClass::OnThink();
	if (gh_hud_custom.GetBool() || ghosts.Count() <= 0)
		return;

	static RowPrep rows[64];
	LayoutMetrics m;
	if (!ComputeLayout(rows, ARRAYSIZE(rows), m))
		return;

	if (GetWide() != m.wantWide || GetTall() != m.wantTall)
		SetSize(m.wantWide, m.wantTall);
}

void GhostHud::Paint(void) {
	if (ghosts.Count() <= 0 || !m_hTextFont)
		return;

	surface()->DrawSetTextFont(m_hTextFont);
	surface()->DrawSetTextColor(GetFgColor());

	static RowPrep rows[64];
	LayoutMetrics m;
	if (!ComputeLayout(rows, ARRAYSIZE(rows), m))
		return;

	if (!gh_hud_custom.GetBool() && (GetWide() != m.wantWide || GetTall() != m.wantTall))
		SetSize(m.wantWide, m.wantTall);

	int yPos = m.padY;
	for (int oi = 0; oi < m.nRows; oi++) {
		RowPrep& rp = rows[oi];
		int i = rp.ghostIdx;

		// Spectators are dimmed while a race is running; everyone else is opaque.
		int alpha = (m.bRace && !ghosts[i].isRunner) ? 70 : 255;
		Color cName(m_GhostNameColor.r(), m_GhostNameColor.g(), m_GhostNameColor.b(), alpha);
		Color cDir (m_GhostDirColor.r(),  m_GhostDirColor.g(),  m_GhostDirColor.b(),  (alpha * m_GhostDirColor.a()) / 255);
		Color cDist(m_GhostDistColor.r(), m_GhostDistColor.g(), m_GhostDistColor.b(), (alpha * m_GhostDistColor.a()) / 255);
		Color cMap (m_GhostMapColor.r(),  m_GhostMapColor.g(),  m_GhostMapColor.b(),  (alpha * m_GhostMapColor.a()) / 255);

		surface()->DrawSetTextColor(cName);
		surface()->DrawSetTextPos(m.col1, yPos);
		surface()->DrawPrintText(rp.name, wcslen(rp.name));

		if (rp.sameMap) {
			surface()->DrawSetTextColor(cDir);
			surface()->DrawSetTextPos(m.col2, yPos);
			surface()->DrawUnicodeChar(rp.arrow);
			surface()->DrawSetTextColor(cDist);
			surface()->DrawSetTextPos(m.col2 + m.arrowW + m.smallGap, yPos);
			surface()->DrawPrintText(rp.mid, wcslen(rp.mid));	// distance in meters
		} else {
			surface()->DrawSetTextColor(cMap);
			surface()->DrawSetTextPos(m.col2, yPos);
			surface()->DrawPrintText(rp.mid, wcslen(rp.mid));	// map name
		}

		if (rp.status[0]) {
			surface()->DrawSetTextColor(Color(255, 220, 70, alpha));
			surface()->DrawSetTextPos(m.col3, yPos);
			surface()->DrawPrintText(rp.status, wcslen(rp.status));
		}

		yPos += m.rowStep;
	}
}

//-----------------------------------------------------------------------------
// Full-screen "PAUSED BY SERVER" overlay for the race server pause. A separate
// HUD element so it can cover the whole screen (the ghost table is small).
//-----------------------------------------------------------------------------
class CHudServerPause : public CHudElement, public Panel
{
	DECLARE_CLASS_SIMPLE(CHudServerPause, Panel);

public:
	CHudServerPause(const char *pElementName);
	virtual void Init();
	virtual void ApplySchemeSettings(IScheme *pScheme);
	virtual bool ShouldDraw() { return m_bActive; }
	virtual void Paint();
	// The HUD survives map loads, demo stop and disconnect, and only a
	// GhostServerPause message used to clear this: a race restart (forced load
	// with no release) or a `stopdemo` mid-pause left the dim over a running
	// game. server.dll re-sends the overlay once we are back in game if the race
	// pause is really still on.
	virtual void LevelShutdown() { m_bActive = false; }

	void MsgFunc_GhostServerPause(bf_read &msg);

private:
	bool m_bActive;
	char m_szLabel[64];
	CPanelAnimationVar(HFont, m_hFont, "Font", "DefaultLarge");
};

DECLARE_HUDELEMENT(CHudServerPause);
DECLARE_HUD_MESSAGE(CHudServerPause, GhostServerPause);

CHudServerPause::CHudServerPause(const char *pElementName)
	: CHudElement(pElementName), Panel(NULL, "HudServerPause")
{
	SetParent(g_pClientMode->GetViewport());
	m_bActive = false;
	m_szLabel[0] = '\0';
	SetPaintBackgroundEnabled(false);
	SetZPos(200);	// above the rest of the HUD
}

void CHudServerPause::Init()
{
	HOOK_HUD_MESSAGE(CHudServerPause, GhostServerPause);
	m_bActive = false;
}

void CHudServerPause::ApplySchemeSettings(IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
	int w, h;
	surface()->GetScreenSize(w, h);
	SetBounds(0, 0, w, h);
}

void CHudServerPause::MsgFunc_GhostServerPause(bf_read &msg)
{
	m_bActive = (msg.ReadByte() != 0);
	msg.ReadString(m_szLabel, sizeof(m_szLabel));
	if (!m_szLabel[0])
		Q_strncpy(m_szLabel, "PAUSED BY SERVER", sizeof(m_szLabel));
	// Keep covering the whole (possibly resized) screen.
	int sw, sh;
	surface()->GetScreenSize(sw, sh);
	SetBounds(0, 0, sw, sh);
}

void CHudServerPause::Paint()
{
	int w, h;
	GetSize(w, h);

	// Translucent dim over the frozen game.
	surface()->DrawSetColor(Color(0, 0, 0, 140));
	surface()->DrawFilledRect(0, 0, w, h);

	wchar_t label[64];
	g_pVGuiLocalize->ConvertANSIToUnicode(m_szLabel, label, sizeof(label));

	surface()->DrawSetTextFont(m_hFont);
	int tw = 0, th = 0;
	surface()->GetTextSize(m_hFont, label, tw, th);
	surface()->DrawSetTextPos((w - tw) / 2, (h - th) / 2);
	surface()->DrawSetTextColor(Color(255, 220, 70, 255));
	surface()->DrawPrintText(label, wcslen(label));
}

//-----------------------------------------------------------------------------
// CSS/HL2DM-style spectator letterbox (like CSpectatorGUI): full-width
// translucent bars top and bottom, target name (+health) centered in the
// bottom bar, camera mode + weapon in the top bar, controls hint floating
// above the bottom bar - the classic "Press DUCK..." spot.
// Driven by the GhostSpecHud usermessage: active byte + target name + mode byte
// (1 = first person, 2 = third person, 3 = free camera).
//-----------------------------------------------------------------------------
class CHudGhostSpectate : public CHudElement, public Panel
{
	DECLARE_CLASS_SIMPLE(CHudGhostSpectate, Panel);

public:
	CHudGhostSpectate(const char *pElementName);
	virtual void Init();
	virtual void ApplySchemeSettings(IScheme *pScheme);
	virtual bool ShouldDraw() { return m_bActive && CHudElement::ShouldDraw(); }
	virtual void Paint();
	// The client HUD survives map changes: without this, following a ghost
	// across a level (or any transition) left stale bars on screen. The server
	// re-sends the real state once the client is back in-game.
	virtual void LevelShutdown() { m_bActive = false; }

	void MsgFunc_GhostSpecHud(bf_read &msg);

	// The stats element below keys off the same activation.
	bool IsSpectateActive() const { return m_bActive; }

private:
	int  TextWidth(vgui::HFont font, const wchar_t* text);
	void DrawText(vgui::HFont font, int x, int y, const Color& c, const wchar_t* text);

	bool m_bActive;
	char m_szName[64];
	int  m_iMode;
	vgui::HFont m_hFontBig;		// target name (proportional -> ok on any res)
	vgui::HFont m_hFontSmall;	// labels, mode, hint
};

static CHudGhostSpectate* g_pGhostSpectateHud = NULL;

DECLARE_HUDELEMENT(CHudGhostSpectate);
DECLARE_HUD_MESSAGE(CHudGhostSpectate, GhostSpecHud);

CHudGhostSpectate::CHudGhostSpectate(const char *pElementName)
	: CHudElement(pElementName), Panel(NULL, "HudGhostSpectate")
{
	SetParent(g_pClientMode->GetViewport());
	m_bActive = false;
	m_szName[0] = 0;
	m_iMode = 3;
	m_hFontBig = 0;
	m_hFontSmall = 0;
	SetPaintBackgroundEnabled(false);
	SetZPos(190);
	g_pGhostSpectateHud = this;
}

void CHudGhostSpectate::Init()
{
	HOOK_HUD_MESSAGE(CHudGhostSpectate, GhostSpecHud);
	m_bActive = false;
}

void CHudGhostSpectate::ApplySchemeSettings(IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
	m_hFontBig = pScheme->GetFont("DefaultLarge", true /*proportional*/);
	if (!m_hFontBig) m_hFontBig = pScheme->GetFont("Default", true);
	m_hFontSmall = pScheme->GetFont("Default", true);
	int w, h;
	surface()->GetScreenSize(w, h);
	SetBounds(0, 0, w, h);
}

void CHudGhostSpectate::MsgFunc_GhostSpecHud(bf_read &msg)
{
	m_bActive = (msg.ReadByte() != 0);
	msg.ReadString(m_szName, sizeof(m_szName));
	m_iMode = msg.ReadByte();
	int sw, sh;
	surface()->GetScreenSize(sw, sh);
	SetBounds(0, 0, sw, sh);
}

int CHudGhostSpectate::TextWidth(vgui::HFont font, const wchar_t* text)
{
	int tw = 0, th = 0;
	surface()->GetTextSize(font, text, tw, th);
	return tw;
}

void CHudGhostSpectate::DrawText(vgui::HFont font, int x, int y, const Color& c, const wchar_t* text)
{
	surface()->DrawSetTextFont(font);
	surface()->DrawSetTextColor(c);
	surface()->DrawSetTextPos(x, y);
	surface()->DrawPrintText(text, wcslen(text));
}

void CHudGhostSpectate::Paint()
{
	if (!m_bActive)
		return;

	int w, h;
	GetSize(w, h);

	int bigTall = surface()->GetFontTall(m_hFontBig);
	int smallTall = surface()->GetFontTall(m_hFontSmall);
	int topH = MAX((int)(h * 0.065f), smallTall + smallTall / 2);
	int botH = MAX((int)(h * 0.085f), bigTall + bigTall / 2);
	int margin = MAX(w / 60, 12);

	// The letterbox bars.
	surface()->DrawSetColor(Color(0, 0, 0, 196));
	surface()->DrawFilledRect(0, 0, w, topH);
	surface()->DrawFilledRect(0, h - botH, w, h);

	Color gold(255, 220, 70, 255);
	Color grey(200, 200, 200, 255);

	const char* modeStr = (m_iMode == 1) ? "First Person"
	                    : (m_iMode == 2) ? "Third Person"
	                    :                  "Free Camera";

	// Target stats + weapon straight off the observed ghost entity. Armour, clip
	// and reserve have been on the wire since DT_GhostAnimating gained them; they
	// were simply never drawn. -1 means "unknown or not applicable" - an old .gho
	// from before the stat block, or a weapon with no clip - and every reader
	// below treats it as "say nothing" rather than "zero".
	int hp = -1, armor = -1, clip = -1, ammo = -1;
	const char* weapStr = "";
	if (C_BasePlayer* pl = C_BasePlayer::GetLocalPlayer())
	{
		if (C_GhostAnimating* gh = dynamic_cast<C_GhostAnimating*>(pl->GetObserverTarget()))
		{
			hp = gh->GetGhostHealth();
			armor = gh->GetGhostArmor();
			clip = gh->GetGhostClip();
			ammo = gh->GetGhostAmmo();
			weapStr = GhostWeapon_DisplayName(gh->GetGhostWeapon());
		}
	}

	wchar_t wbuf[160];
	char abuf[160];

	// --- Top bar: "SPECTATOR MODE" left, camera mode right ---
	int topTextY = (topH - smallTall) / 2;
	g_pVGuiLocalize->ConvertANSIToUnicode("SPECTATOR MODE", wbuf, sizeof(wbuf));
	DrawText(m_hFontSmall, margin, topTextY, grey, wbuf);
	g_pVGuiLocalize->ConvertANSIToUnicode(modeStr, wbuf, sizeof(wbuf));
	DrawText(m_hFontSmall, w - margin - TextWidth(m_hFontSmall, wbuf), topTextY, gold, wbuf);

	// --- Bottom bar: name (hp) (suit) centered, weapon + ammo right ---
	if (m_szName[0] && hp >= 0 && armor >= 0)
		Q_snprintf(abuf, sizeof(abuf), "%s (%d) (%d)", m_szName, hp, armor);
	else if (m_szName[0] && hp >= 0)
		Q_snprintf(abuf, sizeof(abuf), "%s (%d)", m_szName, hp);
	else if (m_szName[0])
		Q_snprintf(abuf, sizeof(abuf), "%s", m_szName);
	else
		Q_snprintf(abuf, sizeof(abuf), "Free Camera");
	g_pVGuiLocalize->ConvertANSIToUnicode(abuf, wbuf, sizeof(wbuf));
	int nameY = h - botH + (botH - bigTall) / 2;
	DrawText(m_hFontBig, (w - TextWidth(m_hFontBig, wbuf)) / 2, nameY, gold, wbuf);

	// Weapon name with the ghost's ammo after it. A melee weapon and the gravity
	// gun report -1 for both counters, so they keep showing just their name; a
	// weapon that feeds straight from reserve (no clip) shows the single number
	// it actually has.
	if (weapStr[0] && m_szName[0])
	{
		if (clip >= 0 && ammo >= 0)
			Q_snprintf(abuf, sizeof(abuf), "%s   %d / %d", weapStr, clip, ammo);
		else if (clip >= 0)
			Q_snprintf(abuf, sizeof(abuf), "%s   %d", weapStr, clip);
		else if (ammo >= 0)
			Q_snprintf(abuf, sizeof(abuf), "%s   %d", weapStr, ammo);
		else
			Q_snprintf(abuf, sizeof(abuf), "%s", weapStr);
		g_pVGuiLocalize->ConvertANSIToUnicode(abuf, wbuf, sizeof(wbuf));
		DrawText(m_hFontSmall, w - margin - TextWidth(m_hFontSmall, wbuf),
			h - botH + (botH - smallTall) / 2, grey, wbuf);
	}

	// --- Ghost UPS just above the name, first person only (it replaces the
	// player's own speedometer, which is hidden while spectating). Health and
	// suit are not repeated out here: they already ride along in brackets on the
	// name line, and two more numbers pinned to the screen edges read as a
	// second HUD rather than as part of this one.
	if (m_iMode == 1 && m_szName[0])
	{
		int rowY = h - botH - smallTall - smallTall / 4;

		float speed = 0.0f;
		if (C_BasePlayer* pl = C_BasePlayer::GetLocalPlayer())
		{
			if (C_GhostAnimating* gh = dynamic_cast<C_GhostAnimating*>(pl->GetObserverTarget()))
				speed = gh->GetGhostSpeed();
		}
		Q_snprintf(abuf, sizeof(abuf), "UPS: %d", (int)(speed + 0.5f));
		g_pVGuiLocalize->ConvertANSIToUnicode(abuf, wbuf, sizeof(wbuf));
		DrawText(m_hFontSmall, (w - TextWidth(m_hFontSmall, wbuf)) / 2,
			rowY, Color(255, 255, 255, 220), wbuf);
	}
}

// For other HUD elements (speedometer, run-complete box): true while the
// spectator letterbox is up. Everything keyed off this comes back by itself
// when spectate ends - including a plain `disconnect`, which clears m_bActive
// through LevelShutdown().
bool GhostSpec_ClientSpectating()
{
	return g_pGhostSpectateHud && g_pGhostSpectateHud->IsSpectateActive();
}

//-----------------------------------------------------------------------------
// Floating ghost names.
//
// The name over a ghost used to be a server-side debug overlay: EntityText(0,
// name, 0), re-issued every server tick at the middle of the collision box.
// That gave no font, no colour, no size, no toggle, and - because the position
// came from the server tick while the model on screen is interpolated between
// snapshots - a name that visibly trailed the ghost it belonged to, worst on
// online ghosts moving between packets. It is a client element now: it reads
// the name straight off the entity it is naming, so it can never drift from it.
//-----------------------------------------------------------------------------
static ConVar gh_ghost_names("gh_ghost_names", "1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw each ghost's name above it. 0 = no floating names.");

static ConVar gh_ghost_names_dist("gh_ghost_names_dist", "2000",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Distance in units past which a ghost's name stops being drawn, and the far end "
	"the gh_ghost_names_fade fade runs towards. 0 = draw at any distance, which also "
	"leaves nothing to fade towards and so switches the fade off.");

static ConVar gh_ghost_names_own_color("gh_ghost_names_own_color", "1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw every name in that ghost's own colour, so a name matches the body it "
	"belongs to. 0 = draw them all in the HUD colour.");

static ConVar gh_ghost_names_size("gh_ghost_names_size", "6",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Height of a ghost's name, in HudLayout units (640x480 space, so it scales with "
	"the resolution). Smaller than the HUD font on purpose: a name is there to tell "
	"ghosts apart at a glance, not to be read during a run.");

static ConVar gh_ghost_names_alpha("gh_ghost_names_alpha", "180",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Opacity of a ghost's name, 0-255. This is the opacity a name has right in front "
	"of you; the distance fade scales it down from here. 0 hides the names.");

static ConVar gh_ghost_names_fade("gh_ghost_names_fade", "1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Fade a name with distance: solid close up, more transparent the further the ghost "
	"is, gone at gh_ghost_names_dist. Needs gh_ghost_names_dist > 0 - without a far end "
	"there is nothing to fade towards. 0 holds every name at gh_ghost_names_alpha and "
	"keeps only the short fade before the cutoff, so names still do not pop.");

static ConVar gh_ghost_names_fade_start("gh_ghost_names_fade_start", "250",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Distance in units where the gh_ghost_names_fade fade begins. Nearer than this a "
	"name stays at full gh_ghost_names_alpha.");

//-----------------------------------------------------------------------------
// The face the names are drawn in.
//
// Built here rather than taken from the scheme for two reasons. The size has to
// answer to a cvar, and the scheme's "Default" carries "additive" "1" on its
// yres 1200+ step - which quietly cancels the dark pass drawn under each name,
// exactly where it is needed most, on a big display. A font of our own is not
// additive and is one size wherever it is asked for.
//
// vgui hands out CreateFont and nothing that destroys a font, so one handle is
// made per size and kept - otherwise typing a size into the console would leak a
// font per keystroke. A handle is never re-pointed at a NEW size once it has
// drawn: vguimatsurface caches rendered glyphs per (HFont, character) until a
// full font reset, so the letters already on screen kept their old bitmaps,
// stretched to the new size, next to freshly rendered ones (see GH_GetHudFont).
// The few sizes anyone tries keep the list tiny.
//-----------------------------------------------------------------------------
struct GhGhostNamesFont_t
{
	int			nTall;
	vgui::HFont	hFont;
	bool		bOk;
};

static vgui::HFont GhGhostNames_Font( vgui::Panel *pPanel, vgui::HFont fallback )
{
	static CUtlVector< GhGhostNamesFont_t > s_Fonts;

	if ( !vgui::surface() || !pPanel )
		return fallback;

	int nUnits = gh_ghost_names_size.GetInt();
	nUnits = clamp( nUnits, 1, 64 );

	int nTall = vgui::scheme()->GetProportionalScaledValueEx( pPanel->GetScheme(), nUnits );
	if ( nTall < 1 )
		nTall = 1;

	int nAt = -1;
	for ( int i = 0; i < s_Fonts.Count(); i++ )
	{
		if ( s_Fonts[i].nTall == nTall )
		{
			nAt = i;
			break;
		}
	}

	if ( nAt < 0 )
	{
		GhGhostNamesFont_t e;
		e.nTall = nTall;
		e.hFont = vgui::surface()->CreateFont();
		e.bOk = false;
		nAt = s_Fonts.AddToTail( e );
	}

	GhGhostNamesFont_t &e = s_Fonts[nAt];
	// Same size only: a new handle, one that failed (it never drew anything), or
	// one emptied by a resolution change's ResetFontCaches - none of them can
	// leave a stale glyph behind. A failure retries next frame, as before.
	if ( !e.bOk || vgui::surface()->GetFontTall( e.hFont ) <= 0 )
		e.bOk = vgui::surface()->SetFontGlyphSet( e.hFont, "Verdana", e.nTall, 700, 0, 0,
			vgui::ISurface::FONTFLAG_ANTIALIAS );

	return e.bOk ? e.hFont : fallback;
}

class CHudGhostNames : public CHudElement, public Panel
{
	DECLARE_CLASS_SIMPLE(CHudGhostNames, Panel);

public:
	CHudGhostNames(const char *pElementName);
	virtual void ApplySchemeSettings(IScheme *pScheme);
	virtual bool ShouldDraw() { return gh_ghost_names.GetBool() && CHudElement::ShouldDraw(); }
	virtual void Paint();

private:
	vgui::HFont m_hFont;
};

DECLARE_HUDELEMENT(CHudGhostNames);

CHudGhostNames::CHudGhostNames(const char *pElementName)
	: CHudElement(pElementName), Panel(NULL, "HudGhostNames")
{
	SetParent(g_pClientMode->GetViewport());
	SetPaintBackgroundEnabled(false);
	// Under the spectator letterbox (190) and the ghost table, over the world.
	SetZPos(120);
	m_hFont = 0;
}

void CHudGhostNames::ApplySchemeSettings(IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
	m_hFont = pScheme->GetFont("Default", true /*proportional*/);
	// Screen-space projection returns real pixels, so the panel has to cover the
	// whole screen for panel-local coordinates to mean the same thing.
	int w, h;
	surface()->GetScreenSize(w, h);
	SetBounds(0, 0, w, h);
}

void CHudGhostNames::Paint()
{
	const CUtlVector< C_GhostAnimating * > &ghosts = C_GhostAnimating::GhostList();
	if (ghosts.Count() == 0)
		return;

	// The render origin, not the player's eye: while spectating or in a free
	// camera the two are in different places, and distance should be measured
	// from where the picture is actually taken.
	const Vector vViewer = MainViewOrigin();
	const float flMaxDist = gh_ghost_names_dist.GetFloat();

	const int nBaseAlpha = clamp(gh_ghost_names_alpha.GetInt(), 0, 255);
	if (nBaseAlpha <= 0)
		return;		// names switched off by opacity alone

	const vgui::HFont hFont = GhGhostNames_Font(this, m_hFont);
	const int fontTall = surface()->GetFontTall(hFont);

	wchar_t wbuf[80];

	for (int i = 0; i < ghosts.Count(); i++)
	{
		C_GhostAnimating *gh = ghosts[i];
		if (!gh)
			continue;

		const char *pszLabel = gh->GetGhostLabel();
		if (!pszLabel || !pszLabel[0])
			continue;

		// Nothing to name: no snapshot yet, parked between maps, or we are
		// looking out of this very ghost's eyes - where the label would sit
		// inside the camera.
		if (gh->IsDormant() || gh->IsEffectActive(EF_NODRAW) || gh->IsLocalPlayerWatchingInEye())
			continue;

		const float flDist = vViewer.DistTo(gh->GetAbsOrigin());
		if (flMaxDist > 0.0f && flDist > flMaxDist)
			continue;

		// A hand above the head. The old overlay sat at the middle of the
		// collision box, i.e. chest height, which read as a label on the torso.
		int sx = 0, sy = 0;
		if (!GetVectorInScreenSpace(gh->EyePosition() + Vector(0, 0, 12), sx, sy))
			continue;	// behind the camera

		// How solid this one name is: the cvar opacity, scaled by distance.
		//
		// Two fades, and the difference is deliberate. gh_ghost_names_fade 1 runs
		// the whole way from gh_ghost_names_fade_start to the cutoff, so a ghost
		// far up the corridor is a hint rather than a label. With it off only the
		// last quarter fades - that one is not a style, it is what stops a name
		// from blinking out of existence the moment it crosses the cutoff.
		float flFrac = 1.0f;
		if (flMaxDist > 0.0f)
		{
			const bool bLongFade = gh_ghost_names_fade.GetBool();
			const float flFrom = bLongFade
				? MAX(0.0f, gh_ghost_names_fade_start.GetFloat())
				: flMaxDist * 0.75f;

			// A start at or past the cutoff would divide by zero (or by a negative,
			// which fades the wrong way); clamp the span instead of the setting, so
			// a silly value degrades to "fades right at the end" rather than to
			// garbage.
			if (flDist > flFrom)
				flFrac = 1.0f - (flDist - flFrom) / MAX(1.0f, flMaxDist - flFrom);
		}

		flFrac = clamp(flFrac, 0.0f, 1.0f);
		const int alpha = (int)(nBaseAlpha * flFrac + 0.5f);
		if (alpha <= 0)
			continue;

		Color c = GH_GetHudColor(Color(255, 220, 70, 255));
		if (gh_ghost_names_own_color.GetBool())
		{
			const color32 rc = gh->GetRenderColor();
			c = Color(rc.r, rc.g, rc.b, 255);
		}
		c[3] = alpha;

		g_pVGuiLocalize->ConvertANSIToUnicode(pszLabel, wbuf, sizeof(wbuf));
		int tw = 0, th = 0;
		surface()->GetTextSize(hFont, wbuf, tw, th);
		const int x = sx - tw / 2;
		const int y = sy - fontTall;

		// Dark pass underneath first: ghost colours are light by default and
		// disappear against concrete, snow and skybox without it.
		surface()->DrawSetTextFont(hFont);
		surface()->DrawSetTextColor(Color(0, 0, 0, (alpha * 180) / 255));
		surface()->DrawSetTextPos(x + 1, y + 1);
		surface()->DrawPrintText(wbuf, wcslen(wbuf));

		surface()->DrawSetTextColor(c);
		surface()->DrawSetTextPos(x, y);
		surface()->DrawPrintText(wbuf, wcslen(wbuf));
	}
}

