# Ghosting Mod: Renewed

Мод для спидрана **Half-Life 2** (и эпизодов) на Source SDK 2013 Singleplayer: призраки своих и чужих ранов,
онлайн-призраки, чат и гонки, таймер, демо и быстрые сохранения/загрузки.

English: [README.en.md](README.en.md)

## Что умеет

- **Призраки.** Запись рана в файл `.run` и воспроизведение любых ранов призраками рядом с игроком.
- **Онлайн.** Подключение к серверу призраков ([Ghosting Server](https://github.com/HL-HLSR/Ghosting-Server)):
  призраки других игроков в реальном времени, чат, гонки, спреи. Окно «Найти серверы» в главном меню.
- **Таймер** по правилам спидрана, связь с LiveSplit.
- **Демо:** запись по сегментам, воспроизведение, рендер рана для лаунчера (`-ghrender`).
- **Быстрые сохранения и загрузки**, окно краша с логом.
- **`-truehl1`** — движение как в Half-Life 1 (GoldSrc). Без параметра движение не меняется.
- Интеграция с лаунчером **HLSR**: статус, чат стрима с эмоутами.

## Проверка ранов

Код проверки ранов (античит) в этот репозиторий не входит. Официальные сборки подключают отдельный закрытый модуль
`ghosting_verify.dll`. Без него мод работает полностью, но раны не считаются проверенными.

## Сборка

Нужны Windows и **Visual Studio 2013** (MSBuild 12.0, набор инструментов v120).

```bat
cd sp\src
creategameprojects.bat
```

Откройте `sp\src\games.sln` и соберите конфигурацию **Release | Win32**
(или `MSBuild client_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32`, так же для `server_hl2`,
`client_episodic`, `server_episodic`). Готовые `client.dll` и `server.dll` кладутся в `bin` папки мода.

## Благодарности и лицензия

- Основа — **Source SDK 2013** © Valve Corporation, лицензия Source 1 SDK: [LICENSE](LICENSE),
  [thirdpartylegalnotices.txt](thirdpartylegalnotices.txt). Распространение — только бесплатно.
- Оригинальный **Ghosting Mod** — ScriptedSnark.
- Сторонний код и идеи — [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

Half-Life, Half-Life 2, Steam и Source — товарные знаки Valve Corporation. Мод — независимый проект сообщества
и не связан с Valve.
