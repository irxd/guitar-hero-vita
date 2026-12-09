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

Based on Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine.
