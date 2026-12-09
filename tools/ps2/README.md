# tools/ps2: GH3 PS2 disc tools

Python survey tools from the 2026-12-09 disc survey (`docs/ps2-survey.md`). Run with `python -I`.
They read the user's own disc image from `dump/` and write only into `extracted/` (git-ignored).
Several import upstream's gd04 Python tools from `upstream/gd-game-04/tools` (loaded, never modified).

| Script | What it does |
|---|---|
| `isolist.py <iso> [path]` | lists an ISO9660 image (size, LBA, path), or prints one text file |
| `iso.py` | module: reads disc files by path (`$GH3_PS2_ISO` or the image in `dump/`) |
| `extract_wad.py <iso> <out>` | extracts all 5,978 `DATAP.WAD` members by their `DATAP.HED` paths (uses `hed.py`) |
| `hed.py`, `hdp.py` | `DATAP.HED` index and `DATAPD/DATAPF.HDP` lookup table readers |
| `ps2lib.py` | PS2 pak reader; loads a little-endian patched copy of upstream `qb.py` in memory |
| `pakcheck.py <datap dir>` | decodes every pak and QB file (expect: `qb files 1439 ... bad 0`) |
| `scriptcheck.py`, `qbcompare.py` | QScript tokenizing; PS2 vs 360 QB comparison |
| `chart_compare.py <ps2 datap> <360 root> [song]` | PS2 vs 360 charts (expect equal note totals) |
| `songs_compare.py` | song list and tier comparison |
| `x360_pick.py <iso> <out> <regex>` | extracts selected files from the 360 disc |
| `names_ps2.py` | builds a key→name table from the PS2 debug pak (output stays in `extracted/`, not git) |
| `msv.py <isopath> <outdir> [seconds]` | MSVp (IMF / ISF / MSV) reader and PS-ADPCM decoder to WAV |
| `pss.py`, `survey_hdr.py`, `hashtry.py` | movie survey, audio header survey, song-id → file-hash matching |
| `sfxwad.py` | splits `SOUNDS/SFX.WAD` into VAGp sounds |
| `imgscan.py`, `vifscan.py` | texture header and mesh packet signature surveys |

These are survey quality: written quickly by agents, checked by re-running the key results. Expect to
rewrite them as C++ readers.
