# gd04 → PS Vita: port plan

Last updated: 2026-12-09

## Upstream pin

| | |
|---|---|
| Repo | https://github.com/mbracali/prj-gd-engine |
| Commit | `f0ff8d17912b7b5208ecf47e4a569b35aa6abcf2` (2026-11-30, "Merge pull request #159 from mbracali/feature/20261127-additive-music-menu-wave2"), the same pin as guitar-hero-vita |
| gd-game-04 version | 1.1.10, `ready_to_play: true`, `completeness: 0.87` (its README's "0.0.1, not ready" is stale) |
| Upstream Vita backlog | GDALL-024 is gd01 only; nothing for gd04 |

Re-clone: `git clone https://github.com/mbracali/prj-gd-engine.git upstream && git -C upstream checkout <commit>`

## The disc

- Xbox 360 GH3, `dump/Guitar Hero III - Legends of Rock (USA, Europe).iso` (7.8 GB, git-ignored).
- XGD2 game partition at `0xFD90000`, 679 entries, about 3.6 GB of files.
- `default.xex`: title ID `415607F7`, media ID **`2C5FAD73`, version 2** (the original release).
  Upstream tested USA Rev 1 (media `43048167`, version 4). gd04 reads only the data, not the XEX code,
  and this disc passes every desktop test below.
- **DLC:** not needed and not supported. gd04's DLC scan natives (`EnumContentFiles` and others)
  return false (`upstream/gd-game-04/docs/flow.md` §7). Extra songs come from Custom Songs (other discs)
  and, later, our Clone Hero import.

## Desktop baseline (WSL, 2026-12-09)

Build: `tools/build-desktop.sh` (FFmpeg 62.11 from Ubuntu; 0 errors, 4 warnings).

| Test | Result on the user's disc |
|---|---|
| `--formattest` | all files parse: 2,731 QB files (16,552 scripts), 396 `.tex`, 227 `.wav`, Havok 903 bodies |
| `--shadertest <disc>` with `GD04_GLES=1` | **427 shader programs** compile (gd01 had 19); 3 material templates "not translated (control flow not supported)" |
| Headless boot smoke run | 1,500 frames, no errors |
| Song (`--song slowride --autoplay`), Art Deco | full venue, band, crowd, highway and HUD (screenshot checked, not kept) |

### Memory (`tools/mem-venues.sh`, Vita-like settings, peak RSS, 100 s of *Slow Ride*)

| Run | Peak RSS |
|---|---|
| No venue (`GD04_NO_VENUE=1`) | 523 MB |
| z_dive | 997 MB |
| z_party | 966 MB |
| z_prison | 997 MB |
| z_artdeco | 1,008 MB |
| z_hell | 960 MB |

- These are **upper bounds**: llvmpipe keeps every texture and compiled shader in process memory,
  plus Mesa itself. On the Vita, textures go to CDRAM/GXM memory and shaders are smaller GXM programs.
- Even so, a venue adds about 450–480 MB over highway-only, and the highway-only run is 523 MB.
  The Vita has about 365 MB + 128 MB. **We need a real breakdown before any Vita work.**
- With the desktop defaults (Vulkan tried first, then GL; PC enhancements on), the same runs peak at
  ~4.2 GB: never measure with defaults.
- Pitfall: a build without FFmpeg quits every song after ~1.5 s ("no XMA decoder"); the first
  memory runs measured nothing because of it. `mem-venues.sh` prints the wall time to catch this.

### Code facts that change the plan

- **Textures:** BC1/BC3 are uploaded compressed when `GL_EXT_texture_compression_s3tc` is present
  (`render/gl_device.cpp:312,436`); vitaGL exposes it **[verify]**. BC5 (RGTC) is CPU-decoded to RGBA8
  when the GPU lacks RGTC, which the Vita does: 4x memory for those textures. RGBA8 decoding of
  *all* 2D textures up to 512 px happens only with Enhanced "Sharper Text & Sprites" (off on Vita).
  (The first feasibility draft said all textures were decoded: wrong.)
- **GL 3 features:** UBOs (`glUniformBlockBinding`, `gl_device.cpp:625`), `glMapBufferRange` (519),
  `glFenceSync` (1018), `glBlitFramebuffer`. vitaGL is ES 2-level **[verify UBO support]**.
- **Audio:** XMA (FSB3) through libavcodec (`audio/xma_decoder.cpp`, guarded by `GD04_VIDEO`).
- **Movies:** Bink 1 (`DATA/MOVIES/BIK/*.bik.xen`) through FFmpeg.
- **Size:** about 61k lines (gd04 + `gd-engine-core/gh3`), gd01 about 44k.

## Phases and gates

Each gate is a go / no-go. Measured numbers go in the log below.

### Phase 0: desktop audit (in progress)

- [x] Workspace, upstream clone at the pin, desktop build with FFmpeg
- [x] Format, shader and smoke tests on the user's disc
- [x] Peak RSS per venue (upper bound)
- [ ] **Memory breakdown**: log texture bytes by format (BC1/BC3/BC5/RGBA8) and by pak, mesh/vertex
      bytes, audio stream buffers, QB/script heap, per venue. Add a counter in `GlDevice::createTexture`
      and buffer creation (a desktop-only patch or `LD_PRELOAD` shim, as gd01's shader dump did)
- [ ] Heap-only figure without Mesa (heaptrack or malloc hooks) to separate game memory from the driver
- [ ] Dump all 427 shader programs as `GD04_GLES=1` sources; run gd01's ES 1.00 rewrite on them
      (`guitar-hero-vita/vita/src/glsl_es100.cpp`) and count failures by feature (UBO, texelFetch, MRT,
      loops, `flat`, shadow samplers)
- [ ] Measure XMA decode cost per song stream and Bink decode cost per frame on desktop (to scale for the A9)
- **Gate 0:** a credible path to under ~300 MB RAM + ~110 MB CDRAM for one venue (with texture
  downscaling / mip dropping / no shadows), and a shader rewrite path for the UBO shaders.

### Phase 1: Vita boot to the main menu

- `vita/` CMake project from gd01's; vitaGL shim; SDL3-Vita; FFmpeg for VitaSDK with only the xma1/xma2
  and bink decoders **[verify vdpm package or build our own]**
- UBO → uniforms shim; map/fence fallbacks; BC5 → a smaller format (two-channel or reconstructed)
- Disc reading from `ux0:` / `uma0:` (7.8 GB image: exFAT on SD2Vita **[verify Ensō + FAT32 4 GB limit
  on ux0 with the official memory card]**). Option: a PC tool that extracts only the files gd04 reads.
- **Gate 1:** boots to the main menu on hardware with music.

### Phase 2: one song, one venue

- Memory fixes from Phase 0, Light profile (crowd off, no shadows, no post-FX, no accessory physics)
- **Gate 2:** a full song in one venue on hardware, no crash, 30 FPS average. If venues cannot fit,
  fall back to a **Notes Only** release (highway, HUD, audio) and keep venues as a later goal.

### Phase 3: modes, movies, polish, release

- Career, co-op, face-off, battles and bosses; save data; Vita controls (gd01's layouts, rear touch,
  ds34vita); movies converted on PC to H.264 for the hardware decoder, or skipped
- LiveArea art (our own), release script, README with the 360-disc requirement up front

## Open questions

- The user's players: tell them early that a **360 disc dump** is required (no PS3/PS2/Wii/PC)?
- Ask the maintainer whether gd04 will support other disc versions or a GLES 2 path?
- Data folder name on the Vita (`gh3vita`?) and title ID for the VPK.

## Log

- 2026-12-09: Feasibility study (`docs/feasibility.md`). Workspace created, upstream cloned at the
  gd01 pin, desktop gd04 built (FFmpeg 62), all desktop tests pass on the user's original-release disc,
  peak-RSS upper bounds measured per venue (table above). Next: Phase 0 memory breakdown and shader dump.
