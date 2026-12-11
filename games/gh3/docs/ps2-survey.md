# GH3 PS2 disc survey (2026-12-09)

The user's disc: *Guitar Hero III: Legends of Rock (USA)*, PS2, `SLUS_216.72`, NTSC v1.00, ISO9660 volume
`GH3C`, 4.33 GB, 707 files. Compared with the Xbox 360 disc that upstream's gd-game-04 reads.
C = checked in the bytes or by a parser, G = guess. Tools: `tools/ps2/` (see its README).

## Summary

**The game itself (scripts, rules, songs, charts, career) is the 360 game with small PS2 changes. The audio
and movies use formats the Vita already handles cheaply. Only textures, models and animation are new PS2
formats.**

| Data | PS2 | Reuse of upstream gd04 / gd-engine-core |
|---|---|---|
| Archive | `DATAP.HED` index + `DATAP.WAD` data (+ `.HDP` lookup tables), 5,978 files, uncompressed (C) | new, trivial (done in `extract_wad.py`) |
| Paks (`.pak.ps2`, 884) | the 360 pak layout, little-endian, optional 160-byte path after an entry (C) | small change |
| QB data (1,439 files) | decodes fully with a byte-order patch: 21,035 sections, 6,341 scripts, 0 unread bytes (C) | small change |
| QScript bytecode | upstream tokenizes 6,311 of 6,341 as is; the rest differ in one opcode (0x4C has no operand) (C) | almost as is |
| Charts (`songs\<id>.pak.ps2` → `.mid.qb`, pak type `.mqb`) | **423,237 notes, identical to the 360 on all 90 charts** (C) | small change |
| Song list, career / bonus / co-op tiers | identical to the 360: 89 songs, same order (C) | as is |
| Song audio (`MUSIC/*.IMF`, 89) | "MSVp" container, PS-ADPCM, 6 mono channels at 33,075 Hz: guitar L/R, song L/R, rhythm L/R; 0x20000-byte interleave (C) | new, simple; PS-ADPCM as in gd01 |
| Previews (`*.ISF`, 73 in MUSIC) | the same container, stereo (C) | new, same reader |
| Practice speeds (`MUSIC/{125,150,200}/*.MSV`, 453) | guitar and rhythm stems pre-slowed 1.25x / 1.5x / 2x, mono 11,025 Hz (C format, G purpose) | same reader |
| Other streams (`STREAMS/`, 45) | encore crowd audio per venue, venue and boss intros, menu music (22,050 Hz), boss win/lose clips (C format, G purpose) | same reader |
| Sound effects (`SOUNDS/SFX.WAD`) | 642 standard "VAGp" PS-ADPCM sounds, mostly mono 11,025 Hz (C) | new, trivial |
| Movies (`MOVIES/*.PSS`, 25) | MPEG-2 640x448 29.97 fps + PS-ADPCM audio (C video, G audio codec) | **GH Vita's NEON MPEG-2 decoder** (gd01) |
| Textures (`.img.ps2` 927, `.tex.ps2`, `.stex`) | GS formats: 8-bit palettised (723 with 32-bit palette, 109 with 16-bit), 4-bit (82), true colour (13); GS swizzling G | **new** |
| Models (`.skin.ps2` 262, `.geom`, `.mdl`) | VU1 packet data (VIF UNPACK / MSCAL) (C signatures) | **new** |
| Animation (`.ska.ps2` 3,463, `.ske.ps2` 25) | new headers, probably the same Neversoft scheme little-endian (G) | **new**, maybe close |
| Venue scenes, collision, Havok | no `.scn`, `.col`, `.hkc` or `.rag` on PS2 (C) | the PS2 builds venues differently: to study |

File names in `MUSIC/` are upstream's QB key (crc32, no final XOR) of the lower-cased song id
(e.g. `SlowRide` → `FC3DB2E8`); every file there resolves (C).

## Differences from the 360 version found so far

- **Content:** the same 89 songs and career tiers (C). The 360 has 4 extra audio entries (Unchained,
  plus 3 test tracks). Secret characters: PS2 has Slash, Morello, Satan, **Fowlvis** (Elroy Budvis, G) and
  **Robot** (Metalhead, G); the 360 has Ripper (God of Rock) instead of the last two. **Bret Michaels is
  on PS2** (model, strings, cheat) (C), so the earlier "not listed" reading of Wikipedia was wrong.
- **Scripts:** 445 QB files exist on both discs; 125 are identical, and 4,879 of 7,772 shared globals are
  identical. Most differences: narrow strings instead of wide strings, debug text removed, and PS2 tuning
  (e.g. `guitar_tweaks` has 10 extra gem and highway scale keys). 14 files are PS2-only (e.g. `ps2_trcs`,
  `sfxheader`, the Elroy and Robot guitar animations) (C).
- **Charts:** identical notes; `<song>_performance` (camera / band events) differs on about 30 songs (C).
- **Audio quality:** 33 kHz ADPCM against the 360's 44.1 kHz XMA; the stems are the same three pairs.
- **Movies:** 25 small MPEG-2 movies against the 360's 49 Bink movies. PS2-only: Budcat logo,
  DEFAULT. 360-only: GH3 intro, video-shoot venue movies, battle win/loss, several menu backgrounds.
- **Online and DLC:** none on PS2 (Wikipedia). There's no DLC scan to stub out either.
- **Executable:** MIPS R5900 ELF, 2.18 MB code + 36 KB VU microcode, 3.2 MB in memory, **stripped** (no
  symbols). It names its data files (`%sP.WAD`, `%sP%s.HDP`) and has a debug memory map (`.script_heap`
  and others).

## What this means for the Vita

- **Memory:** the PS2 game ran in 32 MB of RAM plus 4 MB of video memory. Even with textures expanded to
  RGBA8 on the Vita, the data is a small fraction of the 360's footprint.
- **CPU:** song audio is 6 x 33 kHz PS-ADPCM, about 200k samples a second: well under 2% of one A9 core,
  plus resampling. No FFmpeg. Movies are the same kind of MPEG-2 that GH Vita already plays at 30 fps.
- **Most of the work:** a PS2 asset layer (textures, meshes, skinning, animation, venue layout) and a
  renderer for it. The game logic can come from gd04 (rules in its `FINDINGS.md`, its QB interpreter and
  natives), adapted to the PS2 scripts.

## Open questions

- The exact GS texture layout (swizzle, CLUT order) and the mesh / skin packet format: next study items.
- How the PS2 builds venues without `.scn` files (`.geom` / `.mdl` plus scripts? zone paks).
- 58 headerless sounds listed by `global_sfx_addresses_ps2` that are not in `SFX.WAD` or `DATAP`.
- Whether the PSS audio is really PS-ADPCM with a 0x20 interleave (header value only, not decoded).
- Timing constants that differ on the PS2 (gd04 documents 360-specific offsets such as -66 ms).
