# GH3 PS2 models

Our description of the venue geometry on the GH3 PS2 disc (`SLUS_216.72`), worked out from the data.
Reader: `engine/src/data/ps2_geom.cpp`; check tool: `tools/ps2/geom.py`. Checked on the ten zones' files:
every packet parses to its end and every textured mesh finds its texture. Textures: `docs/ps2-textures.md`.
`.skin`, `.ske` and `.ska` (characters) are not described yet.

## Zone paks

`zones\<zone>\<zone>.pak.ps2` holds, in order: a small `.tex` + `.geom` pair (`<zone>_gfx`), the main pair
(about 2 MB + 0.4-0.75 MB), node arrays (`.nqb`), scripts (`.sqb`), cameras and snapshots (`.mqb`), and the
props' `.stex` + `.mdl` (light housings) and `.stex` + `.skin` (crowd). A `.geom` uses the `.tex` before it.

**Nodes.** Each object of a `.geom` has a node of the same name key (no exception in eight venues checked). On
the PS2 a geometry node holds only `name`, `pos`, `angles` and an unnamed key: the name of a struct in the same
file with the fields many nodes share (`class`, `type`, `CreatedAtStart`, `LightGroup`, ...).
`engine/src/data/venue.cpp` puts those fields into the node.

## `.geom` / `.mdl` file

Little-endian. u32 0x10, 0x10, 0, 0; then at 0x10 u32, the root node's offset. All offsets count from 0x10.

Node, 0x50 bytes (none = 0xFFFFFFFF):

| Offset | Meaning |
|---|---|
| 0x00 | f32 centre[3], radius, half extents[3] |
| 0x1C | u32 flags: 1 active, 2 leaf, 4 has children. Others seen on leaves, meaning unknown: 0x200, 0x8000 (with sprites), 0x80000, 0x200000, 0x400000 |
| 0x20 | u32 first child; on a leaf, its packet |
| 0x24 | u32 leaf word (unknown) |
| 0x28 | u32 next sibling |
| 0x2C | u32 texture group, counted from 1 |
| 0x30 | u32 name key |
| 0x3C | u32 colour, 0x80808080 |
| 0x48 | f32 draw distance (I) |

Root, then objects (named), then mesh leaves.

## Leaf packet

A DMA tag (size in 16-byte units in its low 16 bits), then from +8 VIF codes, in one or more batches:

1. UNPACK V4-32 ×1 (GIF tag), V3-32 ×n: GS registers (data low, data high, address): ALPHA_1 0x42, TEST_1 0x47,
   TEX0_1 0x06, TEX1_1 0x14, CLAMP_1 0x08, MIPTBP 0x34 / 0x36; 0x7F = none. **A later batch repeats only what
   changes: the rest, the texture too, stays.**
2. UNPACK V4-32 ×1: GIF tag (vertex count in the low 15 bits; a Gouraud triangle strip).
3. V2-32 UVs (int / 4096), absent when untextured; V3-16 normals (int / 32767), rare; V3-8 or V4-8 colours
   (128 = 1.0); V4-16 or V4-32 positions (x, y, z, w), then MSCAL.

- Position = leaf centre + int / 4096, in world space. w bit 15: no triangle ends at this vertex. w bit 5: unknown.
- Texture: the one of group (node's group - 1) whose record has the same TEX0.
- Pixel = texture × colour × 2 (as 0..255 values). Lighting is baked in the colours.
- ALPHA_1: 0x0A opaque, 0x44 blend, 0x48 add, 0x42 subtract, 0x49 brighten, with a fixed alpha in the high word
  for a few. TEST_1: bit 0 alpha test, bits 4-11 its reference; bits 17-18 = 1: no depth test.
- Batches with masked writes (UNPACK 0x74) are sprites whose corners the VU makes: not read yet (counted in
  the log: 26 batches in `z_party`, 4 in `z_wikker`).
