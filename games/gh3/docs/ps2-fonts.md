# GH3 PS2 fonts (.fnc)

Our description of the PS2 font format, worked out from the disc's data (2026-12-09). Reader:
`engine/src/data/font.cpp` (implements gd04's `data/font.h`); check: `fontdump <disc> <out dir>`.
C = checked on all 5 fonts, I = inference.

## Where they are and how the game names them

- All five fonts are members of `zones/global/global.pak.ps2` (+ `.pab.ps2`), pak type `.fnc`. No other
  pak holds a font, and there are no loose `fonts/*.fnt` files on the disc (C). (The executable
  still has a `fonts/%s.fnt.%s` path format and the strings "Compressed Font" / `.fnc.ps2`.)
- A font's pak entry sets only `pakName` (`fullName` and `name` are 0, no path) (C). Its key is the font's
  own name:

| Font | Key | Glyphs | Page | Line height | Space | Member bytes (decompressed) |
|---|---|---|---|---|---|---|
| `text_a4` | 0x35c0114b | 151 | 256x512 | 40 | 13 | 28,508 (134,224) |
| `fontgrid_title_gh3` | 0xe7acce1a | 152 | 256x512 | 42 | 11 | 40,708 (134,224) |
| `num_a7` | 0x2706e673 | 10 (digits) | 256x32 | 31 | 21 | 2,065 (9,936) |
| `num_a9` | 0xc0becb74 | 10 (digits) | 256x32 | 33 | 24 | 6,382 (9,936) |
| `buttonsps2` | 0x7d70c638 | 24 (button map only) | 256x256 | 48 | 45 | 18,524 (67,408) |

- Scripts (C, `zones/global/global_scripts.qb`, `scripts/guitar/guitar.qb`): `load_fonts` on PS2 runs
  `LoadAsset 'fonts\buttons\buttonsps2.fnc'` and `LoadAsset 'fonts\fontgrid_{title_A1,text_A4,numeral_A7,numeral_A9}.fnc'`
  (source file names; the debug pak lists them under the same keys as above). `guitar_startup` then
  calls `AllocateDecompressedFontBuffers`, loads `zones/global/global.pak`, and
  `DecompressFonts {buttonsps2 fontgrid_text_a4 fontgrid_numeral_a7 fontgrid_numeral_a9}`, sets
  `buttons_font = 'ButtonsPS2'` and calls `SetFontProperties` for `text_A1`, `text_a3`..`text_a11_Large`,
  `fontgrid_title_gh3`, as on the 360.
- Global `missing_font = $fontgrid_text_a4`. The scripts ask for fonts the PS2 disc does not have:
  `text_a1` (26 uses), `text_a3`, `text_a5`, `text_a6`, `text_a10_large`, `text_a11`, `dialog`, `small`,
  `debug`. I: they fall back to `missing_font`, i.e. `text_a4`.
- Button glyphs: the help bar (`add_user_control_helper`) writes `\b4`..`\b8` (frets), `\ba` (start)
  and `\bb` (strum bar) in `gh3_button_font`, which the PS2's `guitar_menu.qb` still sets to the 360's
  `buttonsxenon` (C). The PS2 has only `buttonsps2`; its button map matches those codes (C: drawn in
  the quick-play walk). The port's pak reader gives `buttonsps2` the second name `buttonsxenon`, the
  name gd04 draws `\b` glyphs from, as it gives `text_a4` the name `text_a1`.

## Layout

A member is a u32 LE decompressed size followed by LZSS data: 4 KiB ring buffer of zeros, first write at
0xFEE, one flag byte per 8 items (LSB first; 1 = literal byte, 0 = 2-byte match with offset
`b0 | (b1 & 0xF0) << 4` into the ring and length `(b1 & 0x0F) + 3`). Each font decompresses to exactly its
stated size and uses every input byte (C).

Decompressed font, little-endian. "px16" = 1/16 pixel (GS fixed point).

| Offset | Type | Meaning |
|---|---|---|
| 0x000 | u32 | line height, px16 |
| 0x004 | s32 | baseline from the line top, px16 (0 in `fontgrid_title_gh3`) |
| 0x008 | u32 | 0 |
| 0x00C | u32 | 0x1A0 = glyph table offset |
| 0x010 | u8[256] | char map: Latin-1 code to glyph index. 0 means glyph 0 or unmapped (ambiguous, as on the 360) |
| 0x110 | u8[32] | button map (`\b` / `\s` glyphs); only `buttonsps2` sets it (23 entries plus entry 0 = glyph 0) |
| 0x130 | u64 | GS TEX0 of the page: PSMT8, TW/TH = page size, TCC 1 |
| 0x140 | u32 x4 | image upload packet offset; bytes from it to the end of the file; image BITBLTBUF data offset (packet + 0x10); CLUT BITBLTBUF data offset |
| 0x150 | u16 | CLUT base pointer (GS blocks, just after the page) |
| 0x152 | u16 x2 | 4, 4 in every font (I: unknown) |
| 0x158 | u32 | space width, 16.16 fixed (I: the value reads as whole pixels; spacing looks right) |
| 0x1A0 | 10 bytes each | glyphs: u16 u0, v0, u1, v1 (px16, at texel centres: 1.5, 28.5, ...), s16 ascent above the baseline (px16) |
| next 16 | GIF | A+D (BITBLTBUF, TRXPOS, TRXREG, TRXDIR) + IMAGE: the page, 8-bit indices, row-linear |
| then | GIF | the same for the CLUT: 16x16 PSMCT32, CSM1 entry order, alpha 0x80 = opaque; ends the file |

Glyph count = highest index in either map + 1; zeros pad the table up to the first packet (C).

Drawing (what our reader gives gd04): glyph box = (u0, v0)-(u1, v1) on the page; width = u1 - u0 is
also the advance (glyphs are packed edge to edge; the sample lines space correctly with it); height =
v1 - v0; top of the glyph = line top + baseline - ascent. In gd04's terms: `vShift` = line height -
baseline (rounded), `Glyph::baseline` = height - ascent (+ the rounding rest), `bearing`, `tracking`,
`xOffset`, `advanceAdjust` = 0. Only codes 0-255 map; every other UTF-16 unit gets glyph 0.

## Differences from the 360 `.fnt`

- LZSS-compressed in the pak; decompressed at start-up by script (`DecompressFonts`).
- Little-endian; integer metrics in 1/16 pixel instead of floats; texel coordinates instead of 0..1.
- An 8-bit char map of 256 entries (Latin-1) instead of a u16 map of 65,536; u8 button map.
- A 10-byte glyph (box + ascent) instead of 36 bytes; no per-glyph x offset or advance adjust, no
  header bearing / tracking, no next-font link.
- The page is an embedded GS upload (8-bit palettised) instead of an embedded Xenos `.img`.
- Fewer fonts: 5 instead of 16; the PS2 has its own `buttonsps2`.

## Open questions

- `fontgrid_title_gh3` has baseline 0 and negative ascents (-15 to -8 px), so its glyphs are drawn
  15 px below the line top and reach 4 px below the line box. Check against the game (PCSX2) whether the
  PS2 title text sits that low or whether the game positions it differently.
- The fields at 0x152/0x154 (4, 4) and the exact use of the space width (whole pixels or fractional).
- Whether `fontgrid_title_gh3` is decompressed on demand: `DecompressFonts` does not list it.
- The fallback for missing fonts (`missing_font`) is read from the scripts, not seen at run time.
- Bearing / tracking: the 360's `fontgrid_title_gh3` has -2 / -2; the PS2 has no such fields. The
  sample lines look right with 0.
