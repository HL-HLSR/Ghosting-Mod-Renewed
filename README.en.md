# Ghosting Mod: Renewed

A **Half-Life 2** (and episodes) speedrun mod on Source SDK 2013 Singleplayer: ghosts of your own and other
players' runs, online ghosts with chat and races, a timer, demos and fast saves/loads.

Русский: [README.md](README.md)

## Features

- **Ghosts.** Record a run to a `.run` file and play any runs back as ghosts next to the player.
- **Online.** Connect to a ghost server ([Ghosting Server](https://github.com/HL-HLSR/Ghosting-Server)): other
  players' ghosts in real time, chat, races, sprays. "Find servers" in the main menu.
- **Timer** with speedrun rules and a LiveSplit link.
- **Demos:** segmented recording, playback, run rendering for the launcher (`-ghrender`).
- **Fast saves and loads**, a crash window with a log.
- **`-truehl1`**: Half-Life 1 (GoldSrc) movement. Without the option, movement is unchanged.
- **HLSR** launcher integration: status, stream chat with emotes.

## Run verification

Run verification (anti-cheat) is not part of this repository. Official builds load a separate closed module,
`ghosting_verify.dll`. Without it the mod works fully, but runs are not verified.

## Building

Needs Windows and **Visual Studio 2013** (MSBuild 12.0, v120 toolset).

```bat
cd sp\src
creategameprojects.bat
```

Open `sp\src\games.sln` and build **Release | Win32**
(or `MSBuild client_hl2.vcxproj /p:Configuration=Release /p:Platform=Win32`, the same for `server_hl2`,
`client_episodic`, `server_episodic`). The resulting `client.dll` and `server.dll` go into the mod's `bin` folder.

## Credits and license

- Based on **Source SDK 2013** © Valve Corporation, Source 1 SDK License: [LICENSE](LICENSE),
  [thirdpartylegalnotices.txt](thirdpartylegalnotices.txt). Distribution is free of charge only.
- Original **Ghosting Mod** by ScriptedSnark.
- Third-party code and ideas: [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

Half-Life, Half-Life 2, Steam and Source are trademarks of Valve Corporation. This mod is an independent community
project and is not affiliated with Valve.
