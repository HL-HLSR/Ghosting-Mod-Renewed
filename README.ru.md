<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/assets/logo-white.png">
  <img src=".github/assets/logo-black.png" width="640" alt="Логотип Ghosting Mod: Renewed">
</picture>

<br>

**Гоняйся со своими призраками по Half-Life 2. Мод для спидрана HL1 Movement Fun%.**

[![release](https://img.shields.io/github/v/release/ScriptedSnark/source-sdk-2013?label=release&color=7c3aed)](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)
[![downloads](https://img.shields.io/github/downloads/ScriptedSnark/source-sdk-2013/total?label=downloads&color=7c3aed)](https://github.com/ScriptedSnark/source-sdk-2013/releases)
[![engine](https://img.shields.io/badge/engine-Source%20SDK%202013-ea580c)](https://github.com/ValveSoftware/source-sdk-2013)
[![platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-0078d4)](#установка)
[![language](https://img.shields.io/badge/C%2B%2B-VS2013-00599c)](#сборка)
[![license](https://img.shields.io/badge/license-Source%201%20SDK-7c3aed)](LICENSE)

### [Скачать последний релиз](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)

Один архив для папки `ghostingmod`. Или установка через [лаунчер HLSR](https://github.com/HL-HLSR/HLSR-Releases): он сам обновляет мод.

Сборки для спидрана выходят в [ScriptedSnark/source-sdk-2013](https://github.com/ScriptedSnark/source-sdk-2013/releases): встроенный в игру автообновлятор берёт обновления оттуда. Полные релизы выходят здесь, в этом репозитории.

[О моде](#о-моде) • [Возможности](#возможности) • [Установка](#установка) • [Онлайн](#онлайн) • [Сборка](#сборка) • [Авторы](#авторы) • [Лицензия](#лицензия)

<sub>English: [README.md](README.md)</sub>

</div>

## О моде

Ghosting Mod: Renewed — форк оригинального [Ghosting Mod](https://github.com/HL2-Ghosting-Team/src) от Gocnak и
HL2 Ghosting Team, пересобранный на Source SDK 2013 Singleplayer.

Это основной мод для спидран-категории **HL1 Movement Fun%**: Half-Life 2 с движением в стиле Half-Life 1. Каждый ран
оставляет призрака, и следующая попытка гонится с прошлой. На сервере призраков с тобой вживую бегут другие игроки.

## Возможности

**Призраки**
Каждый ран записывается в файл `.run`. Загрузи любой ран, и его призрак побежит по уровню рядом с тобой, со своим
ником, цветом и шлейфом: сразу видно, где время выиграно, а где потеряно.

**Онлайн-призраки и гонки**
На сервере призраков видно других игроков вживую, есть чат, гонки из лобби и спреи. Встроенный список серверов хранит
избранное, историю и серверы локальной сети, показывает название, игроков и пинг и подключает двойным кликом.

**HL1-движение**
Движение в стиле Half-Life 1 сразу из коробки. Параметр запуска `-truehl1` включает точное движение GoldSrc, камеру и
покачивание оружия как в оригинале.

**Таймер для спидрана**
Внутриигровой таймер для ранов, время без загрузок и связь с LiveSplit.

**Демо**
Запись демо по сегментам, которая не прерывается на сохранениях, загрузках и рестартах, воспроизведение с таймером
и `-ghrender` для рендера всего рана в видео для лаунчера.

**Быстрые сохранения и загрузки**
Загрузки сохранений и смена карт быстрее, картинка игры не меняется.

**Удобства**
Настраиваемый прицел, спидометр и HUD нажатий клавиш, чат Twitch-стрима с эмоутами 7TV через лаунчер и окно краша,
которое собирает лог и дамп памяти в один архив.

## Установка

1. Скачай `gh2013_hl1mov_*.7z` из [последнего релиза](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest).
2. Распакуй в папку `ghostingmod` своей установки с заменой файлов.
3. Запусти игру. Отдельный пакет проверяет новые релизы при каждом запуске (`update.bat`).

С [лаунчером HLSR](https://github.com/HL-HLSR/HLSR-Releases) ничего распаковывать не нужно: установи Ghosting из
лаунчера, обновления придут сами.

## Онлайн

Призраки других игроков приходят с сервера призраков. Свой сервер можно поднять с помощью
[Ghosting Server](https://github.com/HL-HLSR/Ghosting-Server): Node.js, один UDP-порт, скрипт запуска для Windows и
служба для Linux.

В игре: **Главное меню > Найти серверы > Добавить сервер**, введи `IP:порт` и дважды щёлкни по серверу. Пока ты
подключён, под меню есть кнопки **Отключиться** и **Начать гонку**. Через консоль тоже можно:

```
gh_online_ip 1.2.3.4
gh_online_port 22228
gh_online_connect
```

## Сборка

Нужны Windows и **Visual Studio 2013** (MSBuild 12.0, набор инструментов v120).

```bat
cd sp\src
creategameprojects.bat
```

Открой `sp\src\games.sln` и собери **Release | Win32** или собери один проект из командной строки:

```bat
MSBuild game\client\client_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32
MSBuild game\server\server_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32
```

Проекты `client_episodic` и `server_episodic` собирают вариант для эпизодов. Готовые `client.dll` и `server.dll`
положи в папку `bin` мода.

### Linux (нативная игра)

Нужны 32-битный GCC (multilib, `gcc -m32`) и `vpc_linux` из `sp/src/devtools/bin`.

```bash
linux/build_linux.sh                                  # client.so, server.so, libtogl.so (Vulkan через DXVK)
INSTALL_DIR=/путь/к/ghosting-renewed-linux linux/build_linux.sh   # и установить
linux/tests/run_tests.sh                              # тесты платформенного кода (-m32 и -m64)
```

`ghosting_verify.so` (модуль проверки ранов) собирается в своём репозитории (`linux/build_linux.sh`) и кладётся рядом
с `client.so` и `server.so`, как `ghosting_verify.dll` на Windows.

На Linux ран начинается, как и на Windows, только когда к игре подключён LiveSplit с SourceSplit: нативный
[LiveSplit для Linux](https://github.com/kanoyo-git/LiveSplitLinux), чей SourceSplit сообщает игре о подключении
через экспортируемый блок `GhostingLiveSplitAttach` (`sp/src/game/shared/gh_livesplit_attach.h`). LiveSplit сам
открывает канал `CoreFxPipe_LiveSplit`, через который игровой таймер берёт время LiveSplit (`gh_timer_mirror`).

После краша игра на Linux, как и на Windows, пишет `ghosting_crash-<время>-<pid>.txt` и `.zip` в папку мода и
показывает окно с файлом и кнопкой «Open folder» (zenity, kdialog или xmessage). Вместо минидампа остаётся core dump
системы (`coredumpctl`); краш-обработчик Steam (breakpad) срабатывает после отчёта мода, как на Windows.

## Авторы

- **Gocnak** и HL2 Ghosting Team (YaLTeR, Margen67, natehak, Trek32): оригинальный
  [Ghosting Mod](https://github.com/HL2-Ghosting-Team/src).
- **ScriptedSnark**: версия Ghosting Mod на Source SDK 2013, из которой вырос этот форк.
- **Prolert**: Ghosting Mod: Renewed.
- **Valve**: Source SDK 2013.
- **Bunnymod XT** от YaLTeR: настройки прицела и идея статуса для лаунчера, см.
  [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

## Лицензия

Source SDK 2013 распространяется по лицензии Source 1 SDK: [LICENSE](LICENSE) и
[thirdpartylegalnotices.txt](thirdpartylegalnotices.txt). Мод и его исходный код можно распространять только бесплатно.
Сторонний код и идеи перечислены в [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

Half-Life, Half-Life 2, Steam и Source — товарные знаки Valve Corporation. Ghosting Mod: Renewed — независимый проект
сообщества, не связанный с Valve и не одобренный ею.
