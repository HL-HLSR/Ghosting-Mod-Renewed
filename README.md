<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/assets/logo-white.png">
  <img src=".github/assets/logo-black.png" width="640" alt="Ghosting Mod: Renewed logo">
</picture>

<br>

**Race your own ghosts through Half-Life 2. The speedrun mod of HL1 Movement Fun%.**

[![release](https://img.shields.io/github/v/release/ScriptedSnark/source-sdk-2013?label=release&color=7c3aed)](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)
[![downloads](https://img.shields.io/github/downloads/ScriptedSnark/source-sdk-2013/total?label=downloads&color=7c3aed)](https://github.com/ScriptedSnark/source-sdk-2013/releases)
[![engine](https://img.shields.io/badge/engine-Source%20SDK%202013-ea580c)](https://github.com/ValveSoftware/source-sdk-2013)
[![platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-0078d4)](#installation)
[![language](https://img.shields.io/badge/C%2B%2B-VS2013-00599c)](#building)
[![license](https://img.shields.io/badge/license-Source%201%20SDK-7c3aed)](LICENSE)

### [Download the latest release](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)

One archive for the `ghostingmod` folder. Or install it through the [HLSR launcher](https://github.com/HL-HLSR/HLSR-Releases), which keeps it up to date.

Speedrun builds are released in [ScriptedSnark/source-sdk-2013](https://github.com/ScriptedSnark/source-sdk-2013/releases), because the auto-updater built into the game takes updates from there. Full releases come out here, in this repository.

[About](#about) • [Features](#features) • [Installation](#installation) • [Online play](#online-play) • [Building](#building) • [Credits](#credits) • [License](#license)

<sub>Русская версия: [README.ru.md](README.ru.md)</sub>

</div>

## About

Ghosting Mod: Renewed is a fork of the original [Ghosting Mod](https://github.com/HL2-Ghosting-Team/src) by Gocnak and the
HL2 Ghosting Team, rebuilt on Source SDK 2013 Singleplayer.

It is the main mod for the **HL1 Movement Fun%** speedrun category: Half-Life 2 played with Half-Life 1 style movement.
Every run leaves a ghost behind, so the next attempt races the last one. On a ghost server, other runners race you live.

## Features

**Ghosts**
Every run is recorded to a `.run` file. Load any run and its ghost moves through the level next to you, with its own
name, color and trail, so you see exactly where time was won or lost.

**Online ghosts and races**
Join a ghost server to see other runners live, chat with them, start a race from the lobby and leave sprays. The
in-game server browser keeps Favorites, History and LAN servers, shows each server's name, players and ping, and
connects with a double-click.

**HL1 movement**
Half-Life 1 style movement out of the box. The `-truehl1` launch option switches to exact GoldSrc movement, camera and
view-model bob for those who want the original feel.

**Speedrun timer**
An in-game timer built for runs, with load-removed time and a link to LiveSplit.

**Demos**
Segmented demo recording that keeps going through saves, loads and restarts, playback with a timer overlay, and
`-ghrender` to render a whole run as video for the launcher.

**Fast saves and loads**
Shorter load times on save loads and map changes, without touching the game's look.

**Quality of life**
Configurable crosshair, speedometer and keystroke HUD, Twitch stream chat with 7TV emotes through the launcher, and a
crash window that packs the log and the memory dump into one archive.

## Installation

1. Download `gh2013_hl1mov_*.7z` from the [latest release](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest).
2. Extract it into the `ghostingmod` folder of your installation and replace the files.
3. Start the game. The standalone package checks for new releases on every launch (`update.bat`).

With the [HLSR launcher](https://github.com/HL-HLSR/HLSR-Releases) there is nothing to extract: install Ghosting from
the launcher and it updates itself.

## Online play

Ghosts of other players come from a ghost server. Host your own with
[Ghosting Server](https://github.com/HL-HLSR/Ghosting-Server): Node.js, one UDP port, a Windows start script and a
Linux service.

In game: **Main menu > Find servers > Add server**, enter `IP:port` and double-click the server. While connected,
**Disconnect** and **Start race** appear under the main menu. The console works too:

```
gh_online_ip 1.2.3.4
gh_online_port 22228
gh_online_connect
```

## Building

Needs Windows and **Visual Studio 2013** (MSBuild 12.0, v120 toolset).

```bat
cd sp\src
creategameprojects.bat
```

Open `sp\src\games.sln` and build **Release | Win32**, or build one project from the command line:

```bat
MSBuild game\client\client_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32
MSBuild game\server\server_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32
```

The `client_episodic` and `server_episodic` projects build the Episode One and Two variant. Copy the resulting
`client.dll` and `server.dll` into the mod's `bin` folder.

### Linux (native game)

Needs 32-bit GCC (multilib, `gcc -m32`) and `vpc_linux` from `sp/src/devtools/bin`.

```bash
linux/build_linux.sh                                   # client.so, server.so, libtogl.so (Vulkan via DXVK)
INSTALL_DIR=/path/to/ghosting-renewed-linux linux/build_linux.sh   # and install them
linux/tests/run_tests.sh                               # platform code tests (-m32 and -m64)
```

`ghosting_verify.so` (the run verification module) is built in its own repository (`linux/build_linux.sh`) and goes
beside `client.so` and `server.so`, as `ghosting_verify.dll` does on Windows.

On Linux, as on Windows, a run starts only while LiveSplit with SourceSplit is attached to the game: the native
[LiveSplit for Linux](https://github.com/kanoyo-git/LiveSplitLinux), whose SourceSplit announces itself to the game
through the exported `GhostingLiveSplitAttach` block (`sp/src/game/shared/gh_livesplit_attach.h`). LiveSplit opens
its `CoreFxPipe_LiveSplit` pipe by itself; the in-game timer takes LiveSplit's time through it (`gh_timer_mirror`).

After a crash the Linux game, as on Windows, writes `ghosting_crash-<time>-<pid>.txt` and a `.zip` into the mod folder
and shows a window with the file and an Open folder button (zenity, kdialog or xmessage). The system's core dump
(`coredumpctl`) takes the minidump's place; Steam's crash handler (breakpad) runs after the mod's report, as on Windows.

## Credits

- **Gocnak** and the HL2 Ghosting Team (YaLTeR, Margen67, natehak, Trek32): the original
  [Ghosting Mod](https://github.com/HL2-Ghosting-Team/src).
- **ScriptedSnark**: the Source SDK 2013 version of Ghosting Mod this fork grew from.
- **Prolert**: Ghosting Mod: Renewed.
- **Valve**: Source SDK 2013.
- **Bunnymod XT** by YaLTeR: the crosshair settings and the launcher status idea, see
  [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

## License

Source SDK 2013 is licensed under the Source 1 SDK License: [LICENSE](LICENSE) and
[thirdpartylegalnotices.txt](thirdpartylegalnotices.txt). The mod and its source may be distributed free of charge
only. Third-party code and ideas are listed in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

Half-Life, Half-Life 2, Steam and Source are trademarks of Valve Corporation. Ghosting Mod: Renewed is an independent
community project and is not affiliated with or endorsed by Valve.
