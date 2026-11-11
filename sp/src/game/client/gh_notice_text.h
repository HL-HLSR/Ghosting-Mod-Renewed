#pragma once
//=============================================================================
// gh_notice_text - the main-menu notice's words, as the owner wrote them
// (2026-11-11, with his corrections). Russian when the game's UI language is
// Russian, English otherwise (gh_notice.cpp).
//
// This file is saved as UTF-8 WITH a BOM: VS2013 then reads it as UTF-8 and
// the L"" literals are the right UTF-16 whatever the build machine's code
// page is. Keep the BOM when editing. notice_tests checks both texts against
// the CRC32 of the owner's UTF-8 (a changed letter fails the test), and the
// game's developer log line prints the CRC of the text it shows.
//=============================================================================
#include "gh_notice_logic.h"

static const wchar_t GH_NOTICE_TEXT_RU[] =
	L"Привет! На связи Prolert.\n"
	L"\n"
	L"Сейчас вы играете в автономную сборку, где все конфиги приходится настраивать вручную.\n"
	L"\n"
	L"Недавно я выпустил лаунчер HLSR. Он намного удобнее и даёт массу возможностей для настройки конфигов и приятных плюшек:\n"
	L"• свои профили;\n"
	L"• сборка конфигов;\n"
	L"• все части Half-Life.\n"
	L"\n"
	L"Я потратил на него кучу времени, поэтому буду рад вашему честному мнению.\n"
	L"Скачать можно на официальном сайте: https://hlsr.pro\n"
	L"\n"
	L"Автономная сборка по-прежнему будет поддерживаться, не беспокойтесь!\n"
	L"Приятных ранов <3\n"
	L"\n"
	L"Вопросы задавайте на моём Discord-сервере: https://discord.com/invite/8Np6brWBuz";

static const wchar_t GH_NOTICE_TEXT_EN[] =
	L"Hi! Prolert here.\n"
	L"\n"
	L"You are playing the standalone build, where every config has to be set up by hand.\n"
	L"\n"
	L"I recently released the HLSR launcher. It is far more convenient and gives you lots of ways to customise your configs, plus some nice extras:\n"
	L"• custom profiles;\n"
	L"• config builds;\n"
	L"• every Half-Life game.\n"
	L"\n"
	L"I spent a lot of time on it, so I would love your honest opinion.\n"
	L"Download it from the official site: https://hlsr.pro\n"
	L"\n"
	L"The standalone build will still be supported, don't worry!\n"
	L"Have good runs <3\n"
	L"\n"
	L"Questions? Ask on my Discord server: https://discord.com/invite/8Np6brWBuz";

#define GH_NOTICE_TITLE			L"Ghosting Mod Renewed"
#define GH_NOTICE_OK_LABEL		L"OK"

inline const wchar_t* GhNotice_Text(bool russian) {
	return russian ? GH_NOTICE_TEXT_RU : GH_NOTICE_TEXT_EN;
}

inline const wchar_t* GhNotice_DontShowLabel(bool russian) {
	return russian ? L"Больше не показывать" : L"Don't show again";
}

// "OK" in both languages (the owner's wording); the RU / EN switch still sets it with the rest.
inline const wchar_t* GhNotice_OkLabel(bool russian) {
	(void)russian;
	return GH_NOTICE_OK_LABEL;
}

// CRC32 of the text's UTF-8 (0 if it does not fit, which it does).
inline unsigned int GhNotice_TextCrc(bool russian) {
	char buf[2048];
	const wchar_t* text = GhNotice_Text(russian);
	const int n = GhNotice_Utf8(text, (int)wcslen(text), buf, (int)sizeof(buf));
	return n < 0 ? 0u : GhNotice_Crc32((const unsigned char*)buf, n);
}
