# Roadmap: the launcher and the games

Each game's own plan and findings: `games/<game>/docs/port-plan.md`.

## Roadmap to v1.0.0

Decided by the user (2026-12-11):
- v1.0.0 is a launcher for GH1, GH2, GH Encore and GH3, and each game can also play the other games' songs.
- **Games are supported in the order of their PS2 releases: GH1 (done), GH2, GH Encore, GH3.** GH3's port is already far along (`games/gh3/`); it is public as source, but no VPK of it is released before its turn.
- **Every release publishes a VPK of each supported game on its own, and the launcher's VPK with all of them.**
- The launcher lists only the games whose disc image is in their data folder on the Vita. It stays a plain text list for now; a polished one like a native game's comes later.
- **A way back to the launcher in each game's main menu**, preferably an added menu option (for example "Back to Launcher"), shown only when the game was started from the launcher: not in a game's own VPK. Until then, and as a shortcut after, L + R + Start + Select held a second.

Proposed versions:
- v0.3.3: patches 0079-0081 (GH1).
- v0.4.0: Clone Hero lyrics, search and sorting in Custom Songs, fallback video (GH1). Written and tested on the Vita 2026-12-11; waiting for the user's own check. (A player reports a library of 200+ songs works well, 2026-12-11.)
- v0.5.0: GH2, and the launcher's first release (GH1 and GH2), with the main menu's way back to it.
- v0.6.0: GH Encore.
- v0.7.0: GH3.
- v0.8.0: other games' songs in every game, Clone Hero songs and controller settings shared; the polished launcher; faster loading.
- v0.9.0: fixes and player testing only. v1.0.0: stable.

Open:
- GH2's base. Upstream's gd-game-02 reads the Xbox 360 disc, whose data was too big for the Vita in GH3. The PS2 GH2 disc needs a reader: start from gd-game-03 (GH Encore, PS2, a close relative of GH2) and see how far it gets. **[verify]**
- Reverse engineering for GH2 and GH Encore: the user decides before each (`CLAUDE.md`, hard rule 2).
- The launcher's final name and title ID. `tools/release-vita.sh` makes GH1's package only: it needs the other games, the launcher and gd-game-02/03/04's sources before v0.5.0.

## Log

- 2026-12-11: **Launcher test: works** (user: build the small test first). `launcher/` and `tools/build-launcher.sh`: one package (own title ID GHLT00001, 8.2 MB) with a small launcher (`eboot.bin`), GH1 (`gh1.bin`) and GH3 (`gh3.bin`, built from `D:\Personal\gh3-vita`, only read). The launcher starts a game with `sceAppMgrLoadExec`; `return_hook.c`, linked into each game with `--wrap=sceKernelExitProcess`, starts the launcher again when the game ends, or on L + R + Start + Select held a second. No game source changed.
  - Hardware: four rounds of GH1 and GH3, GH1 left in the middle of a song three times; no crash. Every start finds the same free memory (launcher 231 MB main, 112 MB CDRAM; GH1 127 / 112; GH3 125 / 112), and vitaGL's free memory in each game is the same as installed alone (GH1 83.2 / 69.7 MB, GH3 83.2 / 68.7), so nothing is lost by switching. I Love Rock and Roll 59.9 FPS each time. Both games' saves and settings unchanged.
  - Not tested: PS TV.
- 2026-12-11: **GH3 moved in, the repository reorganized for several games** (user). GH3's own repository (gh3-vita, `76cca61`) is now `games/gh3/`, GH1 is `games/gh1/`; layout and how to add a game in `games/README.md`. One `upstream/` at the commit in `upstream.commit`; `tools/build-vita.sh <game>`, `tools/vita-loop.sh --game <game>` and `tools/build-launcher.sh` read `games/<game>/game.conf`. The launcher's list is made from those files.
  - Checked: both games' `eboot.bin` byte for byte as before the move; GH3's desktop build, both games' shader checks and GH1's song check pass. Hardware: two rounds of launcher, GH1, launcher, GH3, each left in the middle of a song, then each game as its own app: no crash, GH1 59.9 FPS, saves and settings unchanged. A start file read while still being uploaded made the launcher miss one network start: fixed.
  - Releases: `tools/release-vita.sh` still makes the GH1 package only, its paths updated (first run for v0.3.3).
