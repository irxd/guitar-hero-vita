# GH3 PS2 textures

Our description of the texture formats on the GH3 PS2 disc (`SLUS_216.72`), worked out from the data
(no executable study was needed). Decoder: `engine/src/data/texture.cpp` (implements gd04's
`data/texture.h`); check tool: `texdump` (`engine/src/tests/texdump.cpp`).
C = checked over every file on the disc by `texdump`, I = inferred.

## Where textures are

| Container | Count | Format |
|---|---|---|
| loose `*.img.ps2` (`images/...`) | 927 | `.img` v4 |
| `.img` members of paks (type key `.img`) | 2,132 | `.img` v4. 1,526 are in `pak/flow_state/<state>/<state>.pak.ps2` (menu art per flow state); others in `pak/guitar_hud/*`, `pak/loading_screen`, `pak/oogame`, `pak/album_covers`, model and zone paks |
| `.pimg` members | 36 | `.img` v4 (same layout; in the `*_anims` paks) |
| loose `*.tex.ps2` (`models/...`, 388 files) | 1,067 textures | dictionary v6 |
| `.tex` members (24) | 752 textures | dictionary v6 (zones' venue textures, guitars) |
| `.stex` members (326) | 908 textures | dictionary v6, same layout as `.tex` (character / instrument skins) |

Total: 3,833 containers, 5,822 textures, all decoded (C). Fonts are not here: they are `.fnc`
members with their own LZSS-packed page (see `engine/src/data/font.cpp`).

**What a loader needs (gd04's texture cache reads 360 data today):** PS2 paks give `.img` entries no
name key (short and full name are 0, no path string), so an `.img` must be keyed by its header's
name key (below). `.tex` / `.stex` members hold whole dictionaries: call `decodeTexDict` and key
each texture by its record key, as for the 360 `.tex`. gd04's 360 scene path (`0xFAAABACA` header)
does not apply to PS2 `.skin` / `.geom` / `.mdl` (Phase P4); a `.tex` member must not be passed to
`decodeImg` ("short .img").

## GS background

Texels are GS formats: PSMCT32 (RGBA, alpha 0x80 = opaque), PSMCT16 (5:5:5:1), PSMT8 and PSMT4
(indexed). The GS register TEX0 describes a texture: TBP (buffer address, 256-byte blocks), TBW (buffer
width / 64), PSM, TW/TH (log2 size), CBP / CPSM / CSM / CSA (CLUT). Upload packets are GIF A+D writes
of BITBLTBUF (DBP, DBW, DPSM), TRXPOS, TRXREG (width, height) and TRXDIR, then an IMAGE tag and the data.

## `.img` v4 (`.img`, `.pimg`, `.img.ps2`)

All little-endian.

| Offset | Meaning |
|---|---|
| 0x00 | u32 version, 4 |
| 0x04 | u32 name key = qbkey(`"<name>.img.ps2"`) (C: resolves for every loose file and every pak `.img`, e.g. `pill_128.img.ps2`) |
| 0x08 | u32 0x400 or 0 (I: flags) |
| 0x14 | u32 offset of the texel upload packet |
| 0x18 | u32 offset of the CLUT upload packet (0x60) |
| 0x1C | u32 texel bytes |
| 0x20 | u32 CLUT bytes (0 for true colour) |
| 0x24 | u32 end of the texel data; 0x28 u32 file size |
| 0x30 | u64 GS TEX0 |
| 0x38 | u64 0x61 (I) |
| 0x48 | u16 width, u16 height: the picture's own size (TEX0's is the power of two above it, e.g. 14x14 in 16x16, 217x391 in 256x512) |
| 0x4C | u16 texel bytes / 256; 0x4E u16 4 (palettised) or 0 |
| 0x50 | two u16 GS addresses (I) |

Each packet is 0x60 bytes (A+D tag, BITBLTBUF, TRXPOS, TRXREG, TRXDIR, IMAGE tag) followed by the data.
For big textures the IMAGE tag's 15-bit count is 0 or wraps; the data simply follows (C).

Every `.img` uploads texels and CLUT **in their own format** at TEX0's addresses, so the data is
linear, row by row, with no swizzle (C: BITBLTBUF DPSM = TEX0 PSM in all 3,095). 4-bit texels: low
nibble first. The decoder crops to the 0x48 size.

**Rows are stored bottom row first** (C: the GH3 logo `logo_gh3_lor_256`, its "TM", the legal screens
and `menu_main_illustrations` read upside down otherwise; TRXPOS's direction bits are 0 in every file
and no header field marks it). The decoder flips them so the top row comes first, as gd04 expects.
The menus' symmetric pieces (gems, frames, pills) hid this until the main menu's backdrop was drawn.

Exception (C, 9 files: `gh2image`, `gh3image1p/2p`, `boot_legal*`): full-screen 640x480 / 640x448
8-bit pictures whose TEX0 and TRXREG say 512x256 but whose data is the header's full size; they are
read linearly at the header's size.

Formats (C): T8 with CT32 CLUT 2,490 (loose 723), T8 with CT16 CLUT 334, T4 with CT32 CLUT 241,
T4 with CT16 CLUT 7, CT32 18, CT16 5 (the PAL loading screens `palimages/*/loadscrn`).

## CLUT

CSM1 everywhere (C). The CLUT is uploaded as a 16x16 (T8) or 8x2 (T4) rectangle of CT32 or CT16.
For 256 entries the GS reads it in column order, so entry `i` is at
`x = (i & 7) | ((i & 0x10) >> 1)`, `y = ((i >> 5) << 1) | ((i >> 3) & 1)`, i.e. entries 8-15 and
16-23 of every 32 swap places relative to the file order. For 16 entries it is `x = i & 7`, `y = i >> 3`
(linear). CSA is 0 in every texture.

Alpha: CT32 alpha 0x80 = opaque; the decoder maps `a >= 0x80 ? 255 : a * 255 / 128`.
16-bit colours: every CT16 CLUT entry on the disc has bit 15 set and every direct CT16 texel has it
clear (loading screens), so both are decoded opaque (C data; the game's TEXA register not read: I).

## Dictionaries v6 (`.tex`, `.stex`, `.tex.ps2`)

| Offset | Meaning |
|---|---|
| 0x00 | u16 version 6, u16 group count G |
| 0x04 | u32 texture count N |
| 0x08 | u32 offset of the DMA chain |
| 0x0C | u32 offset of the data area (all data offsets below count from here) |
| 0x10 | G groups of 0x50 bytes: +0x04 f32 (I), +0x08 group key, +0x30 GS addresses (I), +0x3C texture count, +0x40 first texture index, +0x48 0xC000 (I) |
| 0x10 + G·0x50 | N texture records of 0x40 bytes |

A group is a set of textures the game uploads to VRAM together (each group's chain ends with a DMA RET
and a TEXFLUSH; textures of different groups reuse the same VRAM) (I from the addresses).

Texture record:

| Offset | Meaning |
|---|---|
| +0x00 | u32 texture key (the name checksum a material would use; names not resolved yet) |
| +0x04 | u32 group key |
| +0x08 | u32 mip count - 1 (0..5) |
| +0x0C | u32 flags (I) |
| +0x10 | u64 TEX0 |
| +0x18 | u64 MIPTBP1 (TBP/TBW of levels 1-3), +0x20 u64 MIPTBP2 (levels 4-6) |
| +0x28 | u32 texel offset, +0x2C u32 texel bytes (all levels) |
| +0x30 | u32 CLUT offset, +0x34 u32 CLUT bytes (0: true colour) |
| +0x38 | u32 offset from the chain start to the level-0 IMAGE tag (I: patched at run time) |
| +0x3C | u32 flags (I) |

DMA chain: per upload, a CNT tag (VIF NOP + DIRECT) carrying the A+D packet and IMAGE tag, then a
REF tag (VIF DIRECT) whose address is `0xEB000000 | data offset | 0xA` (C: every REF) pointing at the
data. Levels come largest first, each with its own BITBLTBUF.

### Swizzle

Many dictionary textures are **pre-swizzled**: texels are uploaded in a different GS format than
the texture is read in (2,261 textures, C), the usual PS2 trick for faster transfers:

- T8 uploaded as CT32 (W/2 x H/2) and T4 as CT32 (W/2 x H/4) for large levels;
- T4 as CT16 (W/2 x H/2) for others, often smaller levels;
- the smallest levels (8x8) uploaded directly as T8 / T4.

The decoder doesn't special-case these. It replays every upload of a texture into a model of the GS's
4 MB local memory using the GS page / block / column layouts of the upload format, then reads each
level back in TEX0's format at TBP / MIPTBP addresses. That handles any pairing (checked by eye:
T8 as CT32, T4 as CT32, T4 as CT16, mips; and numerically: 235 mip levels against box-downscaled
level 0, median difference 2.8/255).

Formats (C, all three containers): T8/CT32 uploaded as CT32 1,050, T8/CT32 direct 223, T8/CT16 as
CT32 574, T8/CT16 direct 241, T4/CT32 as CT32 432, T4/CT32 as CT16 155, T4/CT16 as CT32 37, T4/CT16
as CT16 13, T4/CT16 direct 1, CT16 1. 814 textures have mips (2-6 levels).

## Keys for lookups

- `.img`: `Texture::key` = header 0x04 = qbkey(`"<name>.img.ps2"`). Scripts name a texture by
  qbkey(`"<name>"`) (e.g. `texture = pill_128`). qbkey is a CRC-32 with no final XOR, so the image key
  is the script key with the CRC continued over the eight bytes `.img.ps2`. No name table needed (C:
  `pill_128` 0x78E291E1 → 0x21984C93).
- Pak `.img` members are also named by the pak's **loader script**: a `.sqb` member whose script runs
  `LoadAsset {'images\menuscreens\main_menu\menu_main_bg.img' desc = GH3_Main_Menu_BG}` per image
  (C: 573 of 884 paks have one). The menus ask for the `desc` name. 2,130 images are named so, 879 of
  them with a name other than the file's (`GH3_Main_Menu_BG`, `main_menu_illustrations` for
  `menu_main_illustrations`). `data/pak.cpp` gives such an entry its file's key as the full name and
  the desc's as the short name; the texture cache registers both. The same scripts load the
  guitarist and venue `.tex` / `.skin` / `.ske` (Phase P4).
- `.tex` / `.stex`: `Texture::key` = record key (as gd04's 360 `.tex`).
- `.stex` is model-only (C): its 908 textures are in model paks (guitars 566, basses 93, guitarists
  85, microphones, drums, band) and next to `.mdl` models in the zones and `pak/oogame`. None of
  their 354 record keys matches a name in the PS2 names table (the scripts' and data's strings), so
  no 2D element can ask for one; only a model's material can (Phase P4). gd04's texture cache
  skips `.stex` members, so they cost nothing until then.

## Models' use of dictionaries

A mesh names its texture by group and TEX0, not by record key (`docs/ps2-models.md`). The rows are in file
order for the models' UVs (pictures look upside down when dumped, right in the venues): no flip.

Fixed 2026-12-10: two rows of the GS 8-bit column layout were wrong in our table, which put small notches in
every T8 texture uploaded as CT32. Earlier "checked by eye" notes on those predate it.

## Open questions

- Meaning of the group f32, the record flags at +0x0C / +0x3C, `.img` 0x08 / 0x40 / 0x44 / 0x50.
- TEXA (16-bit alpha) and TEX1 / CLAMP settings used at draw time (filtering, LOD), not in the files.
- Whether the 640-wide pictures are drawn in two strips by the game (their TEX0 is 512x256).
