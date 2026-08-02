#include "cbase.h"
#include "hudelement.h"
#include "hud_numericdisplay.h"
#include "hud_macros.h"
#include "iclientmode.h"
#include "gh_hud_color.h"
#include "view.h"

using namespace vgui;

#include <vgui_controls/Panel.h>
#include <vgui_controls/Frame.h>
#include <vgui/IScheme.h>
#include <vgui/ISurface.h>
#include <vgui/ILocalize.h>
#include <vgui_controls/AnimationController.h>

#include "vgui_helpers.h"

#define BUFSIZE (sizeof("00:00:00.0000")+1)

static ConVar bla_timer("gh_timer", "1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Turn the timer display on/off");

static ConVar timer_mode("gh_timer_mode", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE | FCVAR_REPLICATED,
	"Set what type of timer you want.\n0 = Generic Timer (no splits)\n1 = Splits by Chapter\n2 = Splits by Level");

// Позиция таймера, как в BunnymodXT: якорь долей экрана плюс смещение в
// пикселях. Якорь 0 0 — левый верх, 1 1 — правый низ, 0.5 0 — центр сверху.
// Плашка при этом прижимается к краю, а не уезжает за него: доля считается от
// свободного места (ширина экрана минус ширина плашки).
//
// Значение по умолчанию "-1 -1" означает «якорь выключен, позиция берётся из
// HudLayout.res». Так у тех, кто эти команды не трогал, ничего не сдвинется.
static ConVar timer_anchor("gh_timer_anchor", "-1 -1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Timer position as a fraction of the screen: \"x y\".\n"
	"0 0 = top left, 1 1 = bottom right, 0.5 0 = top center.\n"
	"\"-1 -1\" keeps the position from HudLayout.res.");

static ConVar timer_offset("gh_timer_offset", "0 0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Pixel offset from gh_timer_anchor: \"x y\". Ignored while the anchor is \"-1 -1\".");

// Сброс позиции одной командой.
//
// Revert() возвращает конвару его собственное значение по умолчанию, поэтому
// умолчания не продублированы здесь строками: поменяется объявление выше —
// команда поедет за ним сама.
CON_COMMAND(gh_timer_pos_reset, "Reset gh_timer_anchor and gh_timer_offset back to the position from HudLayout.res.")
{
	timer_anchor.Revert();
	timer_offset.Revert();

	Msg("gh_timer: position reset (gh_timer_anchor \"%s\", gh_timer_offset \"%s\")\n",
		timer_anchor.GetString(), timer_offset.GetString());
}

// Разбор пары чисел из строки конвара: "0.5 1", "0.5,1", "  0.5   1  ".
//
// Свой разбор, а не sscanf: он у MSVC тянет за собой предупреждение о
// небезопасной функции, а sscanf_s ломает сборку не-Windows конфигураций.
// Возвращает false на мусоре, и тогда вызывающий просто ничего не двигает.
static bool GhParseTwoFloats(const char* pszValue, float& x, float& y)
{
	if (!pszValue)
		return false;

	const char* p = pszValue;
	while (*p == ' ' || *p == '\t')
		++p;

	char* pEnd = NULL;
	x = (float)strtod(p, &pEnd);
	if (pEnd == p)
		return false;

	p = pEnd;
	while (*p == ' ' || *p == '\t' || *p == ',')
		++p;

	const char* pSecond = p;
	y = (float)strtod(p, &pEnd);
	if (pEnd == pSecond)
		return false;

	return true;
}

class CHudTimer : public CHudElement, public Panel
{
	DECLARE_CLASS_SIMPLE(CHudTimer, Panel);

public:
	CHudTimer(const char* pElementName);
	virtual void Init();
	virtual void VidInit()
	{

		/*const char* charray[68] = {
			"d1_trainstation_01",
			"d1_trainstation_02",
			"d1_trainstation_03",
			"d1_trainstation_04",
			"d1_trainstation_05",
			"d1_trainstation_06",
			"d1_canals_01",
			"d1_canals_01a",
			"d1_canals_02",
			"d1_canals_03",
			"d1_canals_05",
			"d1_canals_06",
			"d1_canals_07",
			"d1_canals_08",
			"d1_canals_09",
			"d1_canals_10",
			"d1_canals_11",
			"d1_canals_12",
			"d1_canals_13",
			"d1_eli_01",
			"d1_eli_02",
			"d1_town_01",
			"d1_town_01a",
			"d1_town_02",
			"d1_town_02a",
			"d1_town_03",
			"d1_town_04",
			"d1_town_05",
			"d2_coast_01",
			"d2_coast_03",
			"d2_coast_04",
			"d2_coast_05",
			"d2_coast_07",
			"d2_coast_08",
			"d2_coast_09",
			"d2_coast_10",
			"d2_coast_11",
			"d2_coast_12",
			"d2_prison_01",
			"d2_prison_02",
			"d2_prison_03",
			"d2_prison_04",
			"d2_prison_05",
			"d2_prison_06",
			"d2_prison_07",
			"d2_prison_08",
			"d3_c17_01",
			"d3_c17_02",
			"d3_c17_03",
			"d3_c17_04",
			"d3_c17_05",
			"d3_c17_06a",
			"d3_c17_06b",
			"d3_c17_07",
			"d3_c17_08",
			"d3_c17_09",
			"d3_c17_10a",
			"d3_c17_10b",
			"d3_c17_11",
			"d3_c17_12",
			"d3_c17_12b",
			"d3_c17_13",
			"d3_citadel_01",
			"d3_citadel_02",
			"d3_citadel_03",
			"d3_citadel_04",
			"d3_citadel_05",
			"d3_breen_01"
		};*/
		//Reset();
	}
	virtual void Reset();
	virtual bool ShouldDraw()
	{
		return bla_timer.GetBool() && CHudElement::ShouldDraw();
	}
	void MsgFunc_BlaTimer_TimeToBeat(bf_read& msg);
	void MsgFunc_BlaTimer_Time(bf_read& msg);
	void MsgFunc_BlaTimer_StateChange(bf_read& msg);

	//int getPos(const char*);

	virtual void ApplySchemeSettings(vgui::IScheme* pScheme);
	virtual void Paint();

private:
	// Двигает панель по gh_timer_anchor и gh_timer_offset.
	//
	// Координаты content* — панельные: содержимое рисуется со сдвигом внутри
	// панели, а якорь должен приводить в заданную точку экрана именно видимую
	// плашку, а не невидимый угол панели.
	void ApplyPositionConVars(int contentX, int contentY, int contentW, int contentH);

	int initialTall;
	vgui::HFont m_hTimerFont;	// proportional -> same relative size on 1080p/1440p/4K
	float m_flSecondsRecord;
	float m_flSecondsTime;
	float totalTicks;
	// Paint-time extrapolation: the server composes BlaTimer_Time one server
	// frame before it is drawn here, so the raw value lags "now" by ~10-20ms
	// (visible next to LiveSplit in gh_timer_mirror mode). While the clock is
	// advancing, Paint() adds the message age to land on the current value.
	bool m_bTimeAdvancing;
	double m_dTimeRecvStamp;
	// Источник последнего полученного значения. Сервер помечает каждое
	// сообщение BlaTimer_Time: 1 — время пришло из LiveSplit, 0 — своё.
	// По этому признаку рисуется подпись над таймером, поэтому она не может
	// соврать: пропал LiveSplit — сервер шлёт 0, подпись исчезает сама.
	bool m_bMirroringLiveSplit;
	vgui::HFont m_hMirrorFont;
	int m_nLabelReserve;	// высота полосы под подпись, резервируется всегда
	int m_nLabelPadY;
	// Позиция, которую дал HudLayout.res. Запоминается на каждом применении
	// схемы, до того как якорь успел что-либо сдвинуть, и по ней таймер
	// возвращается на место, когда якорь выключают.
	int m_nLayoutPosX;
	int m_nLayoutPosY;
	wchar_t m_pwCurrentTime[BUFSIZE];
	char m_pszString[BUFSIZE];
	CUtlMap<const char*, float> map;

protected:
	CPanelAnimationVar(float, m_flBlur, "Blur", "0");
	CPanelAnimationVar(Color, m_TextColor, "TextColor", "FgColor");
	CPanelAnimationVar(Color, m_Ammo2Color, "Ammo2Color", "FgColor");

	CPanelAnimationVar(HFont, m_hNumberFont, "NumberFont", "HudNumbers");
	CPanelAnimationVar(HFont, m_hNumberGlowFont, "NumberGlowFont",
		"HudNumbersGlow");
	CPanelAnimationVar(HFont, m_hSmallNumberFont, "SmallNumberFont",
		"HudNumbersSmall");
	CPanelAnimationVar(HFont, m_hTextFont, "TextFont", "Default");

	CPanelAnimationVarAliasType(float, text_xpos, "text_xpos", "8",
		"proportional_float");
	CPanelAnimationVarAliasType(float, text_ypos, "text_ypos", "20",
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit_xpos, "digit_xpos", "50",
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit_ypos, "digit_ypos", "2",
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit2_xpos, "digit2_xpos", "98",
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit2_ypos, "digit2_ypos", "16",
		"proportional_float");
};

DECLARE_HUDELEMENT(CHudTimer);
DECLARE_HUD_MESSAGE(CHudTimer, BlaTimer_TimeToBeat);
DECLARE_HUD_MESSAGE(CHudTimer, BlaTimer_Time);
DECLARE_HUD_MESSAGE(CHudTimer, BlaTimer_StateChange);

CHudTimer::CHudTimer(const char* pElementName) :
	CHudElement(pElementName), Panel(NULL, "HudTimer")
{
	SetParent(g_pClientMode->GetViewport());
}

void CHudTimer::Init()
{
	HOOK_HUD_MESSAGE(CHudTimer, BlaTimer_TimeToBeat);
	HOOK_HUD_MESSAGE(CHudTimer, BlaTimer_Time);
	HOOK_HUD_MESSAGE(CHudTimer, BlaTimer_StateChange);
	initialTall = 48;
	m_hTimerFont = 0;
	m_hMirrorFont = 0;
	m_nLabelReserve = 0;
	m_nLabelPadY = 0;
	m_bTimeAdvancing = false;
	m_bMirroringLiveSplit = false;
	m_dTimeRecvStamp = 0.0;
	m_nLayoutPosX = 0;
	m_nLayoutPosY = 0;
	//Reset();
}

// Use a PROPORTIONAL font so the timer keeps the same relative size across
// resolutions. Non-proportional scheme fonts pick a fixed pixel tier, which is
// why the timer looked fine on 1080p but tiny on 1440p/4K.
void CHudTimer::ApplySchemeSettings(vgui::IScheme* pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
	// Dedicated bigger proportional timer font (ClientScheme.res). Falls back to
	// the old Default font, then the layout's TextFont, if it isn't present.
	m_hTimerFont = pScheme->GetFont("GhostTimerFont", true /*proportional*/);
	if (!m_hTimerFont)
		m_hTimerFont = pScheme->GetFont("Default", true /*proportional*/);
	if (!m_hTimerFont)
		m_hTimerFont = m_hTextFont;

	// Мелкий шрифт для подписи над таймером. Пропорциональный — по той же
	// причине, что и основной: иначе на 1440p и 4K подпись уезжает в пиксель.
	m_hMirrorFont = pScheme->GetFont("DefaultVerySmall", true /*proportional*/);
	if (!m_hMirrorFont)
		m_hMirrorFont = pScheme->GetFont("DefaultSmall", true /*proportional*/);
	if (!m_hMirrorFont)
		m_hMirrorFont = pScheme->GetFont("Default", true /*proportional*/);
	if (!m_hMirrorFont)
		m_hMirrorFont = m_hTextFont;

	// Место под подпись резервируется всегда, даже когда её не рисуют.
	//
	// Иначе таймер прыгал бы вверх-вниз каждый раз, когда LiveSplit
	// подключается или отваливается. Резерв — высота строки плюс её отступы,
	// это порядка десятка пикселей: таймер стоит чуть ниже прежнего, но
	// стоит неподвижно.
	int lw = 0, lh = 0;
	surface()->GetTextSize(m_hMirrorFont, L"LiveSplit:", lw, lh);
	m_nLabelPadY = lh / 6;
	m_nLabelReserve = lh + m_nLabelPadY * 2 + 2;

	// В HudLayout.res этой панели нет, поэтому границы у неё маленькие и всё,
	// что выходит за них, обрезается — из-за этого подпись и не влезла.
	// Задаём их явно, с запасом под подпись сверху и плашку таймера снизу.
	int x = 0, y = 0, wide = 0, tall = 0;
	GetBounds(x, y, wide, tall);
	int need = m_nLabelReserve + (int)text_ypos + surface()->GetFontTall(m_hTimerFont) * 2;
	if (tall < need || wide < 320)
		SetBounds(x, y, wide < 320 ? 320 : wide, need);

	// Сюда мы попадаем сразу после того, как базовый класс разложил xpos/ypos
	// из HudLayout.res, и до первого кадра, в котором якорь может подвинуть
	// панель. Значит здесь и только здесь позиция ещё «родная».
	m_nLayoutPosX = x;
	m_nLayoutPosY = y;
}

void CHudTimer::Reset()
{
	m_flSecondsTime = 0.0f;
	totalTicks = 0;
}

/*int CHudTimer::getPos(const char* map) {
	switch (timer_mode.GetInt())
	{
	case 0://generic timer



		break;
	case 1://splits by chapter



		break;
	case 2://splits by level


		break;

	default:
		return 0;
	}
}*/

void CHudTimer::MsgFunc_BlaTimer_TimeToBeat(bf_read& msg)
{
	m_flSecondsRecord = msg.ReadFloat();
	DevMsg("CHudTimer: map record is %03d:%02d.%03d\n",
		(int)(m_flSecondsRecord / 60), ((int)m_flSecondsRecord) % 60,
		(int)((m_flSecondsRecord - (int)m_flSecondsRecord) * 1000));
}

void CHudTimer::MsgFunc_BlaTimer_Time(bf_read& msg)
{
	float newTicks = msg.ReadFloat();
	m_bTimeAdvancing = (newTicks > totalTicks);
	totalTicks = newTicks;
	m_dTimeRecvStamp = Plat_FloatTime();

	// Признак источника дописан после float. Старый сервер его не шлёт, и
	// тогда ReadByte() упрётся в конец сообщения — проверка IsOverflowed()
	// оставляет прежнее поведение вместо мусора на экране.
	int nSource = msg.ReadByte();
	m_bMirroringLiveSplit = !msg.IsOverflowed() && nSource == 1;
}

void CHudTimer::MsgFunc_BlaTimer_StateChange(bf_read& msg)
{
	bool started = msg.ReadOneBit();
	C_BasePlayer* pPlayer = C_BasePlayer::GetLocalPlayer();
	if (!pPlayer)
		return;
	DevMsg("TODO: run fancy effects for state `%s'\n",
		started ? "started" : "stopped");
	if (started)
	{
		//VGUI_ANIMATE("TimerStart");
		pPlayer->EmitSound("blamod.StartTimer");
	}
	else // stopped
	{
		// Compare times.
		//VGUI_ANIMATE("TimerStop");
		pPlayer->EmitSound("blamod.StopTimer");
	}
}

void CHudTimer::Paint(void)
{
	// While advancing, add the message age so the drawn value matches "now"
	// (kills the one-server-frame lag vs LiveSplit in mirror mode). Messages
	// stop during loads - the age cap freezes the display instead of creeping.
	float flExtrap = 0.0f;
	double dAge = Plat_FloatTime() - m_dTimeRecvStamp;
	if (m_bTimeAdvancing && dAge >= 0.0 && dAge < 0.25)
		flExtrap = (float)dAge;

	m_flSecondsTime = totalTicks * 0.010 + flExtrap;
	int hours = (int)(m_flSecondsTime / 3600.0f);
	int minutes = (int)(((m_flSecondsTime / 3600.0f) - hours) * 60.0f);
	int seconds = (int)(((((m_flSecondsTime / 3600.0f) - hours) * 60.0f) - minutes) * 60.0f);
	// Milliseconds as a real 3-digit value (000-999), not the old 4-digit
	// ten-thousandths. 7ms -> "007", 45ms -> "045", 123ms -> "123".
	int millis = (int)(((((((m_flSecondsTime / 3600.0f) - hours) * 60.0f) - minutes) * 60.0f) - seconds) * 1000.0f);
	if (millis > 999) millis = 999;

	Q_snprintf(m_pszString, sizeof(m_pszString), "%02d:%02d:%02d.%03d",
		hours,//hours
		minutes, //minutes
		seconds,//seconds
		millis);//millis

	g_pVGuiLocalize->ConvertANSIToUnicode(
		m_pszString, m_pwCurrentTime, sizeof(m_pwCurrentTime));

	// Draw the current time with the proportional timer font.
	// (The old code passed GetFontTall(...) - an int - into DrawSetTextFont,
	// which expects an HFont handle, so a bogus font got selected and its size
	// varied wildly with resolution. That was the "tiny timer on 2K" bug.)
	HFont font = m_hTimerFont ? m_hTimerFont : m_hTextFont;

	// Translucent black rounded box sized to the text, exactly like the
	// gh_speedmeter plate. DrawBox is the same routine the speedometer's
	// PaintBackgroundType 2 uses (rounded corner textures + fill), so the two
	// HUD plates look identical. Corner textures are loaded for every Panel via
	// ApplySchemeSettings, so this works without any HudLayout background.
	int tw, th;
	surface()->GetTextSize(font, m_pwCurrentTime, tw, th);
	int padX = th / 2;
	int padY = th / 4;

	// Верх плашки таймера опущен на зарезервированную полосу: над ней живёт
	// подпись источника. Резерв постоянный, поэтому таймер не двигается,
	// когда LiveSplit подключается или отваливается.
	int x0 = (int)text_xpos - padX;
	int y0 = (int)text_ypos - padY + m_nLabelReserve;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	int boxW = tw + padX * 2;
	int boxH = th + padY * 2;

	// Габариты видимой части. От них считается gh_timer_anchor: якорь обязан
	// приводить к краю экрана саму плашку, а не панель, которая заметно шире.
	int contentX = x0;
	int contentY = y0;
	int contentW = boxW;
	int contentH = boxH;

	// Подпись источника. Рисуется только когда время действительно пришло из
	// LiveSplit, то есть при gh_timer_mirror 1 и живом соединении. При
	// gh_timer_mirror 0 сервер всегда шлёт 0, и подписи нет.
	if (m_bMirroringLiveSplit)
	{
		static const wchar_t* const pwMirrorLabel = L"LiveSplit:";
		HFont small = m_hMirrorFont ? m_hMirrorFont : font;

		int lw = 0, lh = 0;
		surface()->GetTextSize(small, pwMirrorLabel, lw, lh);

		int labelPadX = padX;	// левый край совпадает с плашкой таймера
		int labelBoxH = lh + m_nLabelPadY * 2;
		int labelBoxY = y0 - labelBoxH - 2;
		if (labelBoxY < 0) labelBoxY = 0;
		int labelBoxW = lw + labelPadX * 2;

		DrawBox(x0, labelBoxY, labelBoxW, labelBoxH, Color(0, 0, 0, 170), 1.0f);

		surface()->DrawSetTextFont(small);
		surface()->DrawSetTextColor(GH_GetHudColor(GetFgColor()));
		surface()->DrawSetTextPos(x0 + labelPadX, labelBoxY + m_nLabelPadY);
		surface()->DrawPrintText(pwMirrorLabel, wcslen(pwMirrorLabel));

		// Подпись стоит над плашкой, значит видимый прямоугольник начинается
		// с неё и захватывает промежуток между ними.
		contentY = labelBoxY;
		contentH = (y0 + boxH) - labelBoxY;
		if (labelBoxW > contentW)
			contentW = labelBoxW;
	}

	DrawBox(x0, y0, boxW, boxH, Color(0, 0, 0, 170), 1.0f);

	surface()->DrawSetTextFont(font);
	surface()->DrawSetTextColor(GH_GetHudColor(GetFgColor()));
	surface()->DrawSetTextPos(text_xpos, y0 + padY);
	surface()->DrawPrintText(m_pwCurrentTime, wcslen(m_pwCurrentTime));

	// Позиция применяется здесь, а не в ApplySchemeSettings: размер плашки
	// зависит от текста и от того, показана ли подпись LiveSplit, а знать это
	// заранее нельзя. Новая позиция вступает в силу со следующего кадра, на
	// глаз это незаметно.
	ApplyPositionConVars(contentX, contentY, contentW, contentH);
}

void CHudTimer::ApplyPositionConVars(int contentX, int contentY, int contentW, int contentH)
{
	// Якорь выключен или в конваре мусор: возвращаем панель туда, где её
	// поставил HudLayout.res. Именно это делает gh_timer_pos_reset рабочей
	// командой: без возврата таймер так и остался бы там, куда его увёл
	// последний якорь.
	float ax = -1.0f, ay = -1.0f;
	if (!GhParseTwoFloats(timer_anchor.GetString(), ax, ay) || ax < 0.0f || ay < 0.0f)
	{
		SetPos(m_nLayoutPosX, m_nLayoutPosY);
		return;
	}

	ax = clamp(ax, 0.0f, 1.0f);
	ay = clamp(ay, 0.0f, 1.0f);

	float ox = 0.0f, oy = 0.0f;
	if (!GhParseTwoFloats(timer_offset.GetString(), ox, oy))
	{
		ox = 0.0f;
		oy = 0.0f;
	}

	const int screenW = ScreenWidth();
	const int screenH = ScreenHeight();

	// Доля считается от свободного места, а не от всего экрана: поэтому при
	// якоре 1 1 правый нижний угол плашки садится на угол экрана, а не за него.
	int wantX = (int)(ax * (float)(screenW - contentW) + ox);
	int wantY = (int)(ay * (float)(screenH - contentH) + oy);

	// contentX и contentY — это сдвиг содержимого внутри панели, поэтому саму
	// панель надо поставить на столько же левее и выше.
	SetPos(wantX - contentX, wantY - contentY);
}