<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://github.com/prolert/Ghosting-Mod-Renewed/raw/renewed/.github/assets/logo-white.png">
  <img src="https://github.com/prolert/Ghosting-Mod-Renewed/raw/renewed/.github/assets/logo-black.png" width="640" alt="Ghosting Mod: Renewed logo">
</picture>

<br>

**Race your own ghosts through Half-Life 2. The speedrun mod of HL1 Movement Fun%.**

[![release](https://img.shields.io/github/v/release/ScriptedSnark/source-sdk-2013?label=release&color=7c3aed)](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)
[![downloads](https://img.shields.io/github/downloads/ScriptedSnark/source-sdk-2013/total?label=downloads&color=7c3aed)](https://github.com/ScriptedSnark/source-sdk-2013/releases)
[![engine](https://img.shields.io/badge/engine-Source%20SDK%202013-ea580c)](https://github.com/ValveSoftware/source-sdk-2013)
[![platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-0078d4)](#️installation)
[![language](https://img.shields.io/badge/C%2B%2B-VS2013-00599c)](#️building)
[![license](https://img.shields.io/badge/license-Source%201%20SDK-7c3aed)](LICENSE)

### [Download the latest release](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)

One archive for the `ghostingmod` folder. Or install it through the [HLSR launcher](https://github.com/HL-HLSR/HLSR-Releases), which keeps it up to date.

Speedrun builds are released in [ScriptedSnark/source-sdk-2013](https://github.com/ScriptedSnark/source-sdk-2013/releases), because the auto-updater built into the game takes updates from there. Full releases come out here, in this repository.

[Installation](#️installation) • [Features](#ℹ️what-the-mod-does) • [Online play](#online-play) • [Building](#️building) • [FAQ](#️common-questions-and-problems) • [License](#️license) • [Credits](#thanks-to-the-contributors)

<sub>Русская версия: [README.ru.md](README.ru.md)</sub>

</div>

> [!IMPORTANT]
> Runs for the leaderboard need an official build. The run verification module (`ghosting_verify`) is closed and is not in this repository. It ships only with official builds.
>
> #### A game built from this source plays, records ghosts and goes online, but it makes no run archive, so its runs can't be submitted.

> [!WARNING]
>
> ### LIVESPLIT
> A run starts only while [LiveSplit](https://livesplit.org) with the [SourceSplit](https://github.com/thisis2838/SourceSplit) component is attached to the game.  
> Without it the timer does not start, and the console says what is missing. On Linux, use [LiveSplit for Linux](https://github.com/kanoyo-git/LiveSplitLinux).

## ⚙️Installation

1. Pick a way to install
    * **HLSR launcher** - install Ghosting from the [launcher](https://github.com/HL-HLSR/HLSR-Releases). It downloads the game and keeps it up to date, nothing to unpack
    * **Archive** - download `gh2013_hl1mov_*.7z` from the [latest release page](https://github.com/ScriptedSnark/source-sdk-2013/releases/latest)

2. If you took the archive, extract it into the `ghostingmod` folder of your installation and replace the files

3. Start LiveSplit and add the SourceSplit component to its layout

4. Start the game
    * The archive version checks for new releases on every launch (**`update.bat`**)
    * Speedrun builds are released in [ScriptedSnark/source-sdk-2013](https://github.com/ScriptedSnark/source-sdk-2013/releases), because the auto-updater built into the game takes updates from there. Full releases come out here, in this repository

## ℹ️What the mod does

Ghosting Mod: Renewed is a fork of the original [Ghosting Mod](https://github.com/HL2-Ghosting-Team/src) by Gocnak and the HL2 Ghosting Team, rebuilt on Source SDK 2013 Singleplayer. It is the main mod for the **HL1 Movement Fun%** category: Half-Life 2 played with Half-Life 1 style movement.

- **Ghosts** - every run is recorded to a `.run` file

  Load any run and its ghost moves through the level next to you, with its own name, color and trail. **You see exactly where time was won or lost**

- **Online ghosts and races** - other runners, live, on a ghost server:
  - <ins>**`Find Servers`** - the in-game server browser: Favorites, History and LAN, with each server's name, players and ping. A double-click connects</ins>
  - **`Start Race`** - starts a race from the lobby. The button is in the game menu while you are connected to a server
  - **`Disconnect`** - leaves the server
  - Chat with other runners and sprays

- **HL1 movement** - Half-Life 1 style movement out of the box
  - **`-truehl1`** - launch option for exact GoldSrc movement, camera and view-model bob

- **Speedrun timer** - an in-game timer with load-removed time, linked to LiveSplit
  - **`gh_chapter <1-14>`** - a run of one chapter (an individual level) instead of the full game

- **Demos** - segmented recording that keeps going through saves, loads and restarts
  - **`gh_playdemo <name>`** - plays a run back with a timer overlay
  - **`-ghrender`** - renders a whole run as video for the launcher

- **Fast saves and loads** - shorter load times on save loads and map changes. The game's look does not change

- **Quality of life** - configurable crosshair and speedometer, keystroke HUD and strafe bar for practice (both hidden while a run is recorded), Twitch stream chat with 7TV emotes through the launcher, and a crash window that packs the log and the memory dump into one archive

## 🌐Online play

Ghosts of other players come from a ghost server. Host your own with [Ghosting Server](https://github.com/HL-HLSR/Ghosting-Server): Node.js, one UDP port, a Windows start script and a Linux service.

In game: **Main menu > Find Servers > Add server**, enter `IP:port` and double-click the server. The console works too:

```
gh_online_ip 1.2.3.4
gh_online_port 22228
gh_online_connect
```

## 🛠️Building

### Windows

Needs **Visual Studio 2013** (MSBuild 12.0, v120 toolset).

```bat
cd sp\src
creategameprojects.bat
```

Open `sp\src\games.sln` and build **Release | Win32**, or build one project from the command line:

```bat
MSBuild game\client\client_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32
MSBuild game\server\server_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32
```

The `client_episodic` and `server_episodic` projects build the Episode One and Two variant. Copy the resulting `client.dll` and `server.dll` into the mod's `bin` folder.

### Linux (native game)

Needs 32-bit GCC (multilib, `gcc -m32`) and `vpc_linux` from `sp/src/devtools/bin`.

```bash
linux/build_linux.sh                                   # client.so, server.so, libtogl.so (Vulkan via DXVK)
INSTALL_DIR=/path/to/ghosting-renewed-linux linux/build_linux.sh   # and install them
linux/tests/run_tests.sh                               # platform code tests (-m32 and -m64)
```

`ghosting_verify.so`, the run verification module, is not part of this repository. In an official build it sits beside `client.so` and `server.so`, as `ghosting_verify.dll` does on Windows.

SourceSplit in LiveSplit for Linux announces itself to the game through the exported `GhostingLiveSplitAttach` block (`sp/src/game/shared/gh_livesplit_attach.h`). LiveSplit opens its `CoreFxPipe_LiveSplit` pipe by itself, and the in-game timer takes LiveSplit's time through it (`gh_timer_mirror`).

## ☑️Common questions and problems

### A run does not start

- LiveSplit must be running, SourceSplit must be in its layout, and SourceSplit must have hooked the game
- The console says which of the three is missing: `LiveSplit is not running`, `SourceSplit is not installed` or `SourceSplit is not attached`

### Where are my runs and the archive for a submission?

- Ghosts are in `ghostingmod/runs` (`.run` files)
- Demos are in `ghostingmod/demos`. The run archive (`.zip`) is there too, or in `ghostingmod/runs` if the run was recorded without demos
- Upload the `.zip` exactly as the game made it. A renamed, unpacked or edited archive can't be verified

### Can I submit a run made on my own build?

> [!IMPORTANT]
> **No.** The verification module ships only with official builds, so a self-built game makes no run archive.
> Your own build is for development, practice and ghosts.

### The game crashed

- A crash window shows where the report is. The mod folder gets `ghosting_crash-<time>-<pid>.txt` and a `.zip` with the log and the memory dump (on Linux the system's core dump takes the dump's place)
- The text log masks your player name, Steam ID and chat lines
- Attach the `.txt` to an [issue](https://github.com/prolert/Ghosting-Mod-Renewed/issues). The memory dump is raw memory of the game process, so share the `.zip` only when asked

### How do I host a ghost server?

- Take [Ghosting Server](https://github.com/HL-HLSR/Ghosting-Server) and follow its README

### Didn't find your problem

- Create an issue [here](https://github.com/prolert/Ghosting-Mod-Renewed/issues) or ask in [Discord](https://discord.com/invite/8Np6brWBuz)

## 🗒️Contributing

Bug fixes and improvements are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) first. For a way to fake a run or to break verification, do **not** open a public issue: see [SECURITY.md](SECURITY.md).

## ⚖️License

Source SDK 2013 is licensed under the Source 1 SDK License: [LICENSE](LICENSE) and [thirdpartylegalnotices.txt](thirdpartylegalnotices.txt). The mod and its source may be distributed free of charge only. Third-party code and ideas are listed in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

Half-Life, Half-Life 2, Steam and Source are trademarks of Valve Corporation. Ghosting Mod: Renewed is an independent community project and is not affiliated with or endorsed by Valve.

## 🩷Thanks to the contributors

[![Contributors](https://contrib.rocks/image?repo=prolert/Ghosting-Mod-Renewed)](https://github.com/prolert/Ghosting-Mod-Renewed/graphs/contributors)

- **Gocnak** and the HL2 Ghosting Team (YaLTeR, Margen67, natehak, Trek32): the original [Ghosting Mod](https://github.com/HL2-Ghosting-Team/src)
- **ScriptedSnark**: the Source SDK 2013 version of Ghosting Mod this fork grew from
- **Prolert**: Ghosting Mod: Renewed
- **Kanoyo**: the Linux version and [LiveSplit for Linux](https://github.com/kanoyo-git/LiveSplitLinux)
- **Valve**: Source SDK 2013

💖 Special thanks to [YaLTeR](https://github.com/YaLTeR) for [Bunnymod XT](https://github.com/YaLTeR/BunnymodXT): the crosshair settings and the launcher status idea, see [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)
