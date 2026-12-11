# GH3 PS2 models

Our description of the venue geometry on the GH3 PS2 disc (`SLUS_216.72`), worked out from the data.
Reader: `engine/src/data/ps2_geom.cpp`; check tool: `tools/ps2/geom.py`. Checked on the ten zones' files:
every packet parses to its end and every textured mesh finds its texture. Textures: `docs/ps2-textures.md`.
Characters: `engine/src/data/ps2_skin.cpp` (`.skin`), `anim.cpp` (`.ske`, `.ska`); every file of the disc parses.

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

## Crowd

Each venue has one leaf (flag 0x8000, leaf word 0x50000000, object `Z_..._Crowd_Billboard_..`) with the whole crowd,
20 to 495 cards that face the camera. Its packet starts with the word 0x60000000:

- +0x10: f32 origin[3], scale; +0x20: u32s, the low byte the number of colours; +0x30: where the texture words are;
- +0x40, VIF codes up to STCYCL 1,1: UNPACK V3-8, the colours (128 = 1.0); then batches: V3-32 x1 (half width x 506,
  half height x 440, count), V3-16 unsigned positions (origin + value x scale: the card's centre [I]), V4-8 four colour
  numbers a card (two top, two bottom corners [I]);
- a V4-32 x1 between batches holds a TEX0: the next batch shows the next dancer (a 128 x 256 viewport each).

The dancers are `<zone>_crowd_models` as on the 360 (`create_crowd_models`): skins in the zone pak (pak name = qbkey of
`models\Real_Crowd\X.skin`), hands and animations in loose files (`models/real_crowd`, `anims/crowd`). The geometry
has no mesh with the placeholder textures (`tex\zones\Demo\tw_billboard0N.png`) the scripts name.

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

**Characters** (0x154A00-0x154DF4): the group's ambient part (before the average is added) x
LightShow_CharacterAmbientWeight, plus its four brightest Dir and Spot lights, each along its direction (N.L; a spot
too), times LightShow_CharacterLightWeights by rank, clamped to 255. The VU program was not read: N.L and the plain sum [I].

## Skins

`.skin`: u32 1, mesh count, material count, file size - 0x10; a sphere at 0x10; at 0x20 a key and the mesh count.

- Materials, 0x40 bytes each from 0x28: flags, key, ALPHA low / high, ...; +0x20 the texture's key in the pak's `.stex`; a group.
- Meshes, 0x50 bytes each at 0x30 + 0x40 x materials: +8 the material's key, +12 the packet's file offset, +0x30 a sphere.

A packet: the DMA tag, a DIRECT with the GS registers (ALPHA, TEST, CLAMP, TEX0), then batches ending in MSCNT:

- the header list (V4-8, V3-8 or V2-8): groups of vertices `{3 x count, matrix places...}` (three-bone ones first,
  then two, then one; **the vertices come in the reverse order of the groups**), `{x, 0}`, matrix loads
  `{place, 1 + 3 x bone}` (they stay for the next batches), `{header length, flag}`;
- V3-16 positions / 4096; V3-8 normals / 127; V4-16 `u, v` / 4096 and two strip places: bits 0-9 the VU address, 10-14 a
  weight / 32, 15: no triangle ends there. The same place twice: the first word's bit 15 counts. Third weight = 1 - the others;
- the tail, V4-16 pairs: the strip's GIF tag `{count | 0x8000, address}` and copies `{from, to}` of places, also from the batch before.

There are no vertex colours.

## Skeletons and animation

`.ske` is the 360's, little-endian, in `zones/global` (25). `.ska`: u32 0x28, u32 flags, f32 duration, u8 0, u8 bones, u16
rotation keys, u16 translation keys, u16 0, 5 x -1, u32 rotation bytes, u32 translation bytes; at 0x30 a u16 of
rotation bytes per bone, then of translation bytes per bone; with flag 0x80000 a bone mask; the keys.

- Rotation key: u16 w (0x8000: the quaternion's w is negative [I]; 0x4000: short). Long: time in the low 14 bits, 3 x
  s16 / 32768. Short: time in the low 11 bits; with none of 0x3800 set one byte picks x, y, z from `anims/standardkeyq.bin`
  (256 x 4 s16), else each set bit (0x2000 x, 0x1000 y, 0x800 z) is a byte picking the table's 4th s16, the others s16.
  Flag 0x100: the time is a u16 before the key.
- Translation key: u8 (0x40: time in the low 6 bits, else a u16 time follows), 3 x s16 / 256, from the bind translation.
- Flag 0x200: a difference clip.

A song's guitarist uses `pak/models/full_anims/<name>_full/<name>_full_anims.pak` (the small `*_anims.pak` holds
the menus' 13). `perm_anims.pak` is empty, there are no `.rag` files, and the fret hand's `..._fret_*_d` clips are not on the disc.
