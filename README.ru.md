<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://github.com/prolert/Ghosting-Mod-Renewed/raw/renewed/.github/assets/logo-white.png">
  <img src="https://github.com/prolert/Ghosting-Mod-Renewed/raw/renewed/.github/assets/logo-black.png" width="640" alt="Логотип Ghosting Mod: Renewed">
</picture>

<br>

**Гоняйся со своими призраками по Half-Life 2. Мод для спидрана HL1 Movement Fun%.**

[![release](https://img.shields.io/github/v/release/ScriptedSnark/source-sdk-2013?label=release&color=7c3aed)](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)
[![downloads](https://img.shields.io/github/downloads/ScriptedSnark/source-sdk-2013/total?label=downloads&color=7c3aed)](https://github.com/ScriptedSnark/source-sdk-2013/releases)
[![engine](https://img.shields.io/badge/engine-Source%20SDK%202013-ea580c)](https://github.com/ValveSoftware/source-sdk-2013)
[![platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-0078d4)](#️установка)
[![language](https://img.shields.io/badge/C%2B%2B-VS2013-00599c)](#️сборка)
[![license](https://img.shields.io/badge/license-Source%201%20SDK-7c3aed)](LICENSE)

### [Скачать последний релиз](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)

Один архив для папки `ghostingmod`. Или установка через [лаунчер HLSR](https://github.com/HL-HLSR/HLSR-Releases): он сам обновляет мод.

Сборки для спидрана выходят в [ScriptedSnark/source-sdk-2013](https://github.com/ScriptedSnark/source-sdk-2013/releases): встроенный в игру автообновлятор берёт обновления оттуда. Полные релизы выходят здесь, в этом репозитории.

[Установка](#️установка) • [Возможности](#ℹ️что-умеет-мод) • [Онлайн](#онлайн) • [Сборка](#️сборка) • [Вопросы](#️частые-вопросы-и-проблемы) • [Лицензия](#️лицензия) • [Авторы](#благодарность-участникам-проекта)

<sub>English: [README.md](README.md)</sub>

</div>

> [!IMPORTANT]
> Для ранов в таблицу нужна официальная сборка. Модуль проверки ранов (`ghosting_verify`) закрыт, в этом репозитории его нет. Он есть только в официальных сборках.
>
> #### Игра, собранная из этих исходников, запускается, пишет призраков и ходит в онлайн, но архив рана не собирает, и отправить такой ран нельзя.

> [!WARNING]
>
> ### LIVESPLIT
> Ран начинается, только когда к игре подключён [LiveSplit](https://livesplit.org) с компонентом [SourceSplit](https://github.com/thisis2838/SourceSplit).  
> Без него таймер не стартует, а консоль пишет, чего не хватает. На Linux нужен [LiveSplit для Linux](https://github.com/kanoyo-git/LiveSplitLinux).

## ⚙️Установка

1. Выбери способ установки
    * **Лаунчер HLSR** - установи Ghosting из [лаунчера](https://github.com/HL-HLSR/HLSR-Releases). Он сам скачает игру и будет её обновлять, распаковывать ничего не надо
    * **Архив** - скачай `gh2013_hl1mov_*.7z` со [страницы последнего релиза](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)

2. Если взял архив, распакуй его в папку `ghostingmod` своей установки с заменой файлов

3. Запусти LiveSplit и добавь в раскладку компонент SourceSplit

4. Запусти игру
    * Версия из архива проверяет новые релизы при каждом запуске (**`update.bat`**)
    * Сборки для спидрана выходят в [ScriptedSnark/source-sdk-2013](https://github.com/ScriptedSnark/source-sdk-2013/releases): встроенный в игру автообновлятор берёт обновления оттуда. Полные релизы выходят здесь, в этом репозитории

## ℹ️Что умеет мод

Ghosting Mod: Renewed - форк оригинального [Ghosting Mod](https://github.com/HL2-Ghosting-Team/src) от Gocnak и HL2 Ghosting Team, пересобранный на Source SDK 2013 Singleplayer. Это основной мод категории **HL1 Movement Fun%**: Half-Life 2 с движением в стиле Half-Life 1.

- **Призраки** - каждый ран записывается в файл `.run`

  Загрузи любой ран, и его призрак побежит по уровню рядом с тобой, со своим ником, цветом и шлейфом. **Сразу видно, где время выиграно, а где потеряно**

- **Онлайн-призраки и гонки** - другие ранеры вживую, на сервере призраков:
  - <ins>**`Найти серверы`** - встроенный список серверов: избранное, история и локальная сеть, у каждого сервера название, игроки и пинг. Подключение двойным кликом</ins>
  - **`Начать гонку`** - запускает гонку из лобби. Кнопка есть в меню игры, пока ты подключён к серверу
  - **`Отключиться`** - выход с сервера
  - Чат с другими ранерами и спреи

- **HL1-движение** - движение в стиле Half-Life 1 сразу из коробки
  - **`-truehl1`** - параметр запуска: точное движение GoldSrc, камера и покачивание оружия как в оригинале

- **Таймер для спидрана** - внутриигровой таймер, время без загрузок и связь с LiveSplit
  - **`gh_chapter <1-14>`** - ран одной главы (отдельного уровня) вместо всей игры

- **Демки** - запись по сегментам, которая не прерывается на сохранениях, загрузках и рестартах
  - **`gh_playdemo <имя>`** - проигрывает ран с таймером на экране
  - **`-ghrender`** - рендерит весь ран в видео для лаунчера

- **Быстрые сохранения и загрузки** - сейвы и смена карт грузятся быстрее. Картинка игры не меняется

- **Удобства** - настраиваемые прицел и спидометр, HUD нажатий клавиш и полоса стрейфа для тренировки (во время записи рана скрыты), чат Twitch-стрима с эмоутами 7TV через лаунчер и окно краша, которое собирает лог и дамп памяти в один архив

## 🌐Онлайн

Призраки других игроков приходят с сервера призраков. Свой сервер поднимается с помощью [Ghosting Server](https://github.com/HL-HLSR/Ghosting-Server): Node.js, один UDP-порт, скрипт запуска для Windows и служба для Linux.

В игре: **Главное меню > Найти серверы > Добавить сервер**, введи `IP:порт` и дважды щёлкни по серверу. Через консоль тоже можно:

```
gh_online_ip 1.2.3.4
gh_online_port 22228
gh_online_connect
```

## 🛠️Сборка

### Windows

Нужна **Visual Studio 2013** (MSBuild 12.0, набор инструментов v120).

```bat
cd sp\src
creategameprojects.bat
```

Открой `sp\src\games.sln` и собери **Release | Win32** или собери один проект из командной строки:

```bat
MSBuild game\client\client_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32
MSBuild game\server\server_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32
```

Проекты `client_episodic` и `server_episodic` собирают вариант для эпизодов. Готовые `client.dll` и `server.dll` положи в папку `bin` мода.

### Linux (нативная игра)

Нужны 32-битный GCC (multilib, `gcc -m32`) и `vpc_linux` из `sp/src/devtools/bin`.

```bash
linux/build_linux.sh                                  # client.so, server.so, libtogl.so (Vulkan через DXVK)
INSTALL_DIR=/путь/к/ghosting-renewed-linux linux/build_linux.sh   # и установить
linux/tests/run_tests.sh                              # тесты платформенного кода (-m32 и -m64)
```

`ghosting_verify.so`, модуля проверки ранов, в этом репозитории нет. В официальной сборке он лежит рядом с `client.so` и `server.so`, как `ghosting_verify.dll` на Windows.

SourceSplit из LiveSplit для Linux сообщает игре о подключении через экспортируемый блок `GhostingLiveSplitAttach` (`sp/src/game/shared/gh_livesplit_attach.h`). LiveSplit сам открывает канал `CoreFxPipe_LiveSplit`, через него игровой таймер берёт время LiveSplit (`gh_timer_mirror`).

## ☑️Частые вопросы и проблемы

### Ран не начинается

- LiveSplit должен быть запущен, SourceSplit должен стоять в его раскладке и успеть подключиться к игре
- Консоль пишет, чего из трёх не хватает: `LiveSplit is not running`, `SourceSplit is not installed` или `SourceSplit is not attached`

### Где мои раны и архив для отправки?

- Призраки лежат в `ghostingmod/runs` (файлы `.run`)
- Демки лежат в `ghostingmod/demos`. Архив рана (`.zip`) там же, а если ран записан без демок, то в `ghostingmod/runs`
- Загружай `.zip` таким, каким его сделала игра. Переименованный, распакованный или изменённый архив проверку не пройдёт

### Можно отправить ран со своей сборки?

> [!IMPORTANT]
> **Нет.** Модуль проверки есть только в официальных сборках, поэтому своя сборка архив рана не собирает.
> Своя сборка годится для разработки, тренировок и призраков.

### Игра вылетела

- Окно краша показывает, где лежит отчёт. В папке мода появляются `ghosting_crash-<время>-<pid>.txt` и `.zip` с логом и дампом памяти (на Linux вместо дампа остаётся core dump системы)
- В текстовом логе ник, Steam ID и строки чата скрыты
- Приложи `.txt` к [issue](https://github.com/prolert/Ghosting-Mod-Renewed/issues). Дамп памяти - это сырая память процесса игры, поэтому `.zip` присылай, только если попросят

### Как поднять свой сервер призраков?

- Возьми [Ghosting Server](https://github.com/HL-HLSR/Ghosting-Server) и следуй его README

### Не нашёл свою проблему

- Создай issue [тут](https://github.com/prolert/Ghosting-Mod-Renewed/issues) или спроси в [Discord](https://discord.com/invite/8Np6brWBuz)

## 🗒️Как помочь

Исправления и улучшения приветствуются. Сначала прочитай [CONTRIBUTING.md](CONTRIBUTING.md). Если нашёл способ подделать ран или обойти проверку, **не** пиши об этом в открытый issue: порядок описан в [SECURITY.md](SECURITY.md).

## ⚖️Лицензия

Source SDK 2013 распространяется по лицензии Source 1 SDK: [LICENSE](LICENSE) и [thirdpartylegalnotices.txt](thirdpartylegalnotices.txt). Мод и его исходники можно распространять только бесплатно. Сторонний код и идеи перечислены в [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

Half-Life, Half-Life 2, Steam и Source - товарные знаки Valve Corporation. Ghosting Mod: Renewed - независимый проект сообщества, не связан с Valve и не одобрен ею.

## 🩷Благодарность участникам проекта

[![Contributors](https://contrib.rocks/image?repo=prolert/Ghosting-Mod-Renewed)](https://github.com/prolert/Ghosting-Mod-Renewed/graphs/contributors)

- **Gocnak** и HL2 Ghosting Team (YaLTeR, Margen67, natehak, Trek32): оригинальный [Ghosting Mod](https://github.com/HL2-Ghosting-Team/src)
- **ScriptedSnark**: версия Ghosting Mod на Source SDK 2013, из которой вырос этот форк
- **Prolert**: Ghosting Mod: Renewed
- **Kanoyo**: версия для Linux и [LiveSplit для Linux](https://github.com/kanoyo-git/LiveSplitLinux)
- **Valve**: Source SDK 2013

💖 Отдельное спасибо [YaLTeR](https://github.com/YaLTeR) за [Bunnymod XT](https://github.com/YaLTeR/BunnymodXT): настройки прицела и идея статуса для лаунчера, см. [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)
