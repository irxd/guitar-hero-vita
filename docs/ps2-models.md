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

- Position = leaf centre + int / 4096, in world space; around the node (its `pos` and rotation) when the node's
  class is LevelObject. w bit 15: no triangle ends at this vertex. w bit 5: unknown.
- Texture: the one of group (node's group - 1) whose record has the same TEX0.
- Pixel = texture × colour × 2 (as 0..255 values). Lighting is baked in the colours.
- ALPHA_1: 0x0A opaque, 0x44 blend, 0x48 add, 0x42 subtract, 0x49 brighten, with a fixed alpha in the high word
  for a few. TEST_1: bit 0 alpha test, bits 4-11 its reference; bits 17-18 = 1: no depth test.
- Batches with masked writes (UNPACK 0x74) are sprites whose corners the VU makes: not read yet (counted in
  the log: 26 batches in `z_party`, 4 in `z_wikker`).

## Sprites

Leaf flag 0x8000: quads that face the camera. The batch's positions are a masked UNPACK (0x74): 4 float UV pairs,
4 RGBA colours, then 4 float vectors: the centre, the half width and height, two unused.

## Props

- A game object's `Model` is a path (`LightHousings\X\X.mdl`); the pak member's name key is qbkey of
  `models\` + that path. Its textures are the `.stex` right before it.
- Flag `IgnoreSnapshotPositions`: the housing keeps its node's position.
- Meshes with leaf flag 0x80000 are the flare (glow and beam planes), coloured by the light's VolumeColor (saturation
  0.6), alpha = clamp((VolumeDensity - 0.2) / 0.15) (program 0x1F5590).
- `Lightshow_ProjectorTargetNames` pairs a housing with an object of the geometry: the spot on the floor. It is moved to
  where the beam meets its height and coloured with ProjectorColor (program 0x1F4528).
- Particle textures: the zone pak's `.pimg` members, pakName = qbkey of the texture's name.

## Lighting

A venue's `<zone>_lightshow_mapping` and its scripts are in `.sqb` members, the snapshots in `.mqb`. Every node of
geometry has a `LightGroup`. Each frame the light manager (program 0x1549B8, 0x155310) makes one colour per group, and the
geometry's vertex colours are multiplied by it (0x1AA350; 128 = 1.0):

- ambient: LightShow_AmbientDefault + the first (brightest) Ambient light × LightShow_AmbientLightFactor, 0..128;
- plus the average of the group's lights, weighted by brightness (luma 0.299 / 0.587 / 0.114 × intensity ×
  `lightshow_customweights`), over the four brightest Dir and Spot lights. Spot lights and `lightshow_spotlights` take
  one of the four places but give no colour; Point lights are ignored;
- saturated: c' = L + (c - L) × LightShow_SectorColorSaturate, L = the colour's length as a vector;
- the sum clamped to 0..255. A group with no live lights is black.

Constants from `LightShow_TweakParams` (default; z_wikker and z_budokan have their own). A snapshot's r, g, b are halved
(0..127.5).
