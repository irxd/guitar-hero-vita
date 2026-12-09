# GH3 Vita port: feasibility study (2026-12-09)

Short answer: **feasible, but a bigger job than gd01, with two risks to clear first: the renderer's
GL 3 features and memory.** Same approach as `guitar-hero-vita`: port Guitar Dream Engine's
reimplementation and load the player's own disc. No reverse engineering of our own.

## What exists upstream

- **gd-game-04** in prj-gd-engine reimplements *Guitar Hero III: Legends of Rock*.
  At our pinned commit `f0ff8d17` (2026-11-30): version **1.1.10**, `ready_to_play: true`,
  `completeness: 0.87`. (Its README still says "0.0.1, not ready": that is stale.)
- Covers career, quick play, co-op, face-off, pro face-off, battles and bosses, the Vault and store,
  cheats, saves, Custom Songs from other discs. Guitar full, bass partial; no drums or vocals (GH3 has none).
- About 61k lines (gd04 + `gd-engine-core/gh3`), against about 44k for gd01.
- Desktop-tested on Linux and Wine; Android built but "not run on a device" (GD04-028).
- License and rules are the same as gd01 (PolyForm NC + additional terms, frozen game folder,
  patches in `patches/`).

## Update, 2026-12-09: desktop check on the user's disc

The user's dump is the **original release** (XEX v2, media ID `2C5FAD73`), not upstream's Rev 1.
On it the desktop gd04 passes the format test, compiles all 427 GLES shader programs and plays a song
with the full venue. DLC is not needed (gd04 doesn't load it). The details, the memory table and the
phase plan are in `docs/port-plan.md`.

## Disc source: Xbox 360 only

- gd04 reads the **Xbox 360** disc (XDVDFS, USA Rev 1, title ID `415607F7`). No PS2, PS3, Wii or PC.
- Player impact: ripping a 360 disc needs a flashed drive or a modded 360. That is much harder than a
  PS2 rip, so many of the players asking will not have a usable dump.
- The image is a dual-layer DVD (several GB) **[verify size]**. Better to let players extract
  only the files the game needs, or to read the image straight from `ux0:`/`uma0:`.
- PC GH3 supports none of this. Its files are also `.pak.xen`, but the audio is different
  (encrypted MP3 in FSB, not XMA). Adding it would be new format work upstream, not a port task.

## Subsystems, ranked by risk

| Area | What gd04 does | Vita problem | Fix | Risk |
|---|---|---|---|---|
| **Textures** | BC1/BC3 uploaded compressed when the GPU has S3TC; **BC5 decoded to RGBA8** without RGTC; RGBA8 for all small 2D textures only with "Sharper Text & Sprites" (corrected 2026-12-09: the first draft said every texture was decoded) | BC5 costs 4x on the Vita (no RGTC). Venue lightmaps are 2048² DXT1 (2 MB each) | vitaGL S3TC **[verify]**; convert BC5 to a smaller format; drop the top mip level on large textures | Medium |
| **Memory** | Built for a 512 MB console (360) | Desktop peak RSS with Vita-like settings: **523 MB without a venue, 960–1,008 MB with one** (upper bound: llvmpipe holds textures and shaders in RAM). Vita homebrew has about 256–365 MB plus 128 MB CDRAM | Get a real breakdown first (port-plan Phase 0), then trim: lower texture detail, no shadows, crowd off, assets loaded on demand | **High**, the main risk |
| **GL 3 features** | UBOs (`glUniformBlockBinding`), `glMapBufferRange`, `glFenceSync`, `glBlitFramebuffer`; a GLES path exists (`GD04_GLES=1`) | vitaGL is ES 2-level: UBO support is doubtful **[verify]**. gd01 already showed vitaGL returns *null programs* for ES 3.00 shaders | Extend gd01's `glsl_es100.cpp` rewrite: turn UBO blocks into plain uniforms, with a `glBindBufferBase` shim that uploads them. Map/fence go to `glBufferSubData` / no-op | **High**, most of the work |
| **Shaders** | GH3's own Xenos materials translated to GLSL at runtime (`xenos_glsl.cpp`), cascade shadows, DOF, bloom | **427 programs** (measured; gd01 had 19), 3 material templates not translated at all, made at runtime and therefore hard to check offline; libshacccg already crashed on gd01 edge cases | Dump every generated shader on desktop (gd01's `dump-shaders.sh` method), check as ES 1.00, then trim: no shadows or post-FX on Vita | Medium-High |
| **Song audio** | XMA in FSB3, decoded with **FFmpeg** (libavcodec) | Needs FFmpeg cross-built for VitaSDK (vdpm has an ffmpeg package **[verify version / xma decoder enabled]**). CPU cost on the A9 for 3 stereo streams **[measure]** | Build with only the xma1/xma2 decoders. Fallback: a PC converter (like the gd01 song formatter) that turns streams into Opus/Vorbis | Medium |
| **Movies** | Bink 1 (`DATA/MOVIES/BIK/*.bik.xen`), FFmpeg's decoder | Software Bink on a 444 MHz A9 at 360-era resolution will probably miss 30 fps (gd01's PS2 MPEG-2 needed NEON and a second core) | Pre-convert to H.264 with the PC formatter and play on the Vita's hardware decoder (already done for `video_vita.mp4`), or skip movies | Medium, has a fallback |
| **CPU** | QScript interpreter, band, crowd, Havok-style accessory physics, particles, light show | gd01 is already CPU-bound (10-12 ms on the venue draw alone). GH3 scenes are heavier | Aim for **30 FPS first**. Reuse gd01's "Light" mode ideas (crowd off, no light FX, no accessory physics) | Medium |
| Input, saves, UI, platform | SDL3 like gd01 | Same as gd01 | Reuse `vita/` platform layer, button layouts, touchpad, ds34vita | Low |

## What carries over from guitar-hero-vita

Most of `vita/` should carry over: CMake, the SDL3/vitaGL shim, the shader rewrite, the movie worker
pattern, thread pinning, the perf counters, the `vita-loop.sh` hardware loop, the release script,
the LiveArea pipeline, the Clone Hero song import (upstream gd04 has its own Custom Songs, so check
which one to keep) and the song formatter site.

## Suggested gate plan (each a go / no-go)

1. **Desktop audit** (1-2 days): build gd04 on WSL with `GD04_GLES=1`, dump every runtime shader, log
   peak RAM and texture memory in 2-3 venues. *Gate:* texture memory after compressed upload
   fits in ~150 MB.
2. **Vita boot to menu** (about 1 week): FFmpeg (xma only) built, UBO shim, compressed textures.
   *Gate:* reaches the main menu on hardware with music.
3. **One song in one venue at 30 FPS**: *Gate:* no crash, 30 FPS average with the crowd off.
   If this fails, a **Notes-Only** release (highway, HUD, audio, no venue) is still a usable product.
4. Career, modes, movies, polish, release.

Rough size: gd01 took about four weeks from workspace to v0.3.0. Expect gd04 to take **1.5-2x that**,
mostly renderer and memory work.

## Open questions for the user

- ~~Do you have a GH3 Xbox 360 disc image?~~ Yes: `dump/`, original release, works on desktop.
- Should we tell the players asking that the port will need a **360 rip**? This may cut demand
  a lot, and is worth saying early.
- Ask the maintainer on the existing thread whether gd04 plans PS3/PC disc support or a GLES2
  path. Either would change the plan.
