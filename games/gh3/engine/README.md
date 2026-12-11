# engine: GH3 PS2 reimplementation

Desktop build first (Linux in WSL); the PS Vita build comes in Phase P3 (`docs/port-plan.md`).
Reads the player's own GH3 PS2 disc (`SLUS_216.72`) at run time; contains no game data.

## Build and run

```sh
# from Windows
wsl -d Ubuntu -u root -- bash /mnt/d/Personal/gh3-vita/tools/build-engine.sh
# in WSL (WSLg opens the window)
/root/build/gh3ps2/gh3ps2 "/mnt/d/Personal/gh3-vita/dump/Guitar Hero III - Legends of Rock (USA).iso"
```

| Command | What it checks |
|---|---|
| `gh3ps2 <disc> --selftest [--difficulty N]` | autoplays all 89 charts headless (no audio, simulated 60 fps); exit 0 when every note is hit |
| `gh3ps2 <disc> --song <id> --autoplay --quit-at-end` | one song in real time with its audio (headless: `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy`) |
| `formattest <disc>` | every pak and QB file decodes, every chart loads (423,237 notes), song list and tuning load |
| `audiotest <disc> <id> [--wav f] [--stems f] [--seconds N] [--preview] [--start MS]` | MSVp decode, mix, clock, pause and seek |

Development variables: `GH3_STATS=1` (fps every 5 s), `GH3_LOG_MISSES=1` (each miss with its timing),
`GH3_SCREENSHOT=<f.bmp>` + `GH3_SCREENSHOT_AT=<ms>`.

Controls: frets `1`-`5` (or `F1`-`F5`, or `A S J K L`), strum `Enter` / `Up` / `Down`, Star Power `Space`,
pause `Esc` (then `Q` quits the song). Gamepad: A B Y X LB = frets, D-pad up/down strums, Back = Star Power,
Start = pause.

## Layout

| Folder | What | Owner of the code |
|---|---|---|
| `src/data` | PS2 disc (ISO9660 + `DATAP.HED/WAD`), PS2 pak, PS2 QB | ours (pak/qb from gd04, modified) |
| `src/script` | `globals.cpp`: loads `pak/qb.pak.ps2` | gd04, modified |
| `src/game` | `chart.cpp`: `songs/<id>.pak.ps2`, `.mqb` member | gd04, modified |
| `src/audio` | MSVp / PS-ADPCM streaming, mixing, song clock (`SongAudio`) | ours |
| `src/app` | song list, song session (gd04's `Match`), highway and HUD, controls | ours |
| `src/tests` | `formattest`, `audiotest` (one executable each) | ours |
| upstream (unchanged) | `data/qbkey`, `script/pc_strings`, `game/{note_track,player,match,tuning,song_db}` | gd04 |

Our include folder comes before upstream's, so `data/disc.h` is ours while `data/qb.h`, `data/pak.h`,
`game/chart.h`, `script/globals.h` are gd04's headers implemented by our `.cpp` files.

## gh3shell: gd04's whole engine on the PS2 data (Phase P2)

```bash
cmake -S engine -B /root/build/gh3shell -G Ninja -DGH3_SHELL=ON && ninja -C /root/build/gh3shell
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy GD04_GRAPHICS_BACKEND=local GD04_GLES=1 GD04_SKIP_MOVIES=1 \
  GD04_FLOWLOG=1 /root/build/gh3shell/gh3shell --walktest boot "<PS2 disc .iso>"
```

The target compiles gd04's own source list, which it reads from gd04's CMakeLists. Some files are swapped:

- A file in `src/` with the same path as a gd04 file replaces it (`data/texture.cpp`, `script/bytecode.cpp`, ...).
- `shell/gd04/<path>` holds modified copies only the shell uses (`tests/walk.cpp`: the PS2 boot).
- `shell/ps2_natives.cpp` adds the PS2 scripts' natives (gd04's `addFlowNatives` is renamed and wrapped).
- `shell/shell_stubs.cpp` provides an empty icon (gd04's icon is gd04's branding).
- gd04 files that would see upstream's `data/disc.h` through the same-folder include lookup are compiled
  from a verbatim copy in the build tree (CMake lists them).

`gd-engine-core` and `rtmidi` come from `upstream/`, as in gd04's own build.

The selection lives in `cmake/gh3_shell_sources.cmake`, shared with the Vita build.

## Vita build (Phase P3)

`vita/CMakeLists.txt` compiles the same sources for the Vita, with Vita overrides in `vita/gd04/<path>`
taking precedence (render device, stubs) and the platform layer in `vita/src/`.

```bash
wsl -d Ubuntu -u root -- bash /mnt/d/Personal/gh3-vita/tools/build-vita.sh          # → /root/build/gh3vita/gh3vita.vpk
wsl -d Ubuntu -u root -- bash /mnt/d/Personal/gh3-vita/tools/check-vita-shaders.sh  # shader conversion, on desktop
wsl -d Ubuntu -u root -- env VITA_IP=<ip> bash /mnt/d/Personal/gh3-vita/tools/vita-loop.sh --install
```

On the Vita, the PS2 disc `.iso` goes in `ux0:data/gh3vita/`; the log is `ux0:data/gh3vita/gh3vita.log`.

Based on Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine.
