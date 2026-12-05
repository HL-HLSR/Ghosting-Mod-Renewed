# Contributing

Thanks for wanting to help. This is a speedrun mod, so a change that looks small can decide whether a run counts. A few rules keep that safe.

## Before you start

- **A bug**: open an [issue](https://github.com/prolert/Ghosting-Mod-Renewed/issues) with the bug form, or send a pull request if the fix is clear.
- **A new feature, or anything that touches movement, the timer, run recording, demos or LiveSplit**: open an issue first and wait for an answer. These parts decide whether a run is fair, so they change only after a discussion.
- **A way to fake a run or to break verification**: do not open a public issue. See [SECURITY.md](SECURITY.md).

## Building

Windows needs Visual Studio 2013, Linux needs 32-bit GCC. The commands are in the [README](README.md#%EF%B8%8Fbuilding).

A game built from this source has no run verification module, so it makes no run archive. That is enough to develop and test, but not to submit runs.

## Rules for a pull request

- One change per pull request.
- Commit messages are in English, in the form `area: what was done`:
  ```
  demos: the player no longer glides out of 0,0,0 at the start of a segment
  servers: a favorite added from another tab gets a fresh query
  ```
  The body says why the change was needed and how it was checked.
- Follow the style of the code around your change (tabs, Valve naming). Do not reformat files you did not need to touch, least of all the stock Source SDK ones.
- Do not commit build output: `.dll`, `.so`, `.pdb`, `.vcxproj`, `.sln`. `.gitignore` already covers them.
- The UTF-16 localization files `sp/game/*/resource/gh_vgui_*.txt` must stay UTF-16. Check that your editor did not convert them.
- Say in the pull request how you checked the change in game. If you touched the Linux platform code, run `linux/tests/run_tests.sh`.

## License of your contribution

The mod is built on Source SDK 2013 and is distributed under the [Source 1 SDK License](LICENSE). By sending a pull request you agree that your code is distributed under the same terms. Do not add code whose license does not allow that, and list any third-party code you bring in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).
