# CLAUDE.md: gd04 PS Vita port

## What this repo is

A workspace for porting **gd-game-04** from Guitar Dream Engine (GDE) to the PS Vita as a
homebrew VPK. gd-game-04 is a clean-room C++20 / SDL3 / OpenGL reimplementation of
**Guitar Hero III: Legends of Rock (Xbox 360, 2007)**. It loads the player's **own** Xbox 360 disc
image at run time.

**Direction change (2026-12-09):** the 360 data needs too much memory for the Vita, so the user
chose a **reimplementation of the PS2 version of GH3**, reading the player's own PS2 disc and reusing
what GDE's gd04 has learned about the game. Disc survey done: `docs/ps2-survey.md`; PS2 tools in
`tools/ps2/`; the PS2 disc is `dump/Guitar Hero III - Legends of Rock (USA).iso`, extracted data in
`extracted/ps2/` (git-ignored). Phases P0–P5 are in `docs/port-plan.md`.
Sections below that describe the gd04 port still apply to the 360 research and are updated as the
PS2 plan forms.

- Sister project: `D:\Personal\guitar-hero-vita` (gd01 → Vita, released v0.3.0). Its `vita/`
  platform layer, patches, tools and `docs/port-plan.md` hardware log are the starting point
  here. Read its port plan before solving a problem it has already solved (shader rewrite,
  vitaGL null programs, movie worker, draw-call cost, thread pinning).
- Upstream: https://github.com/mbracali/prj-gd-engine, cloned into `upstream/` (git-ignored,
  its own history). The pinned commit is in `docs/port-plan.md`.
- Upstream's gd04 docs: `upstream/gd-game-04/agents/CONTEXT.md` (build, tests),
  `docs/FINDINGS.md`, `docs/formats.md`, `docs/flow.md`.
- Plan, findings and status: `docs/port-plan.md`. **Read it before working, and update it at the
  end of each task.** Feasibility study: `docs/feasibility.md`.
- Nothing is pushed, posted or opened upstream by an agent unless the user asks for that specific action.
- `CHANGES.md` must list every patch: add a dated row in the same commit that adds or changes a
  patch in `patches/` (start it with the first patch).

## Hard rules

1. **No game data in git, ever.** That covers ISOs, rips, `.xex`, `.pak.xen`/`.pab.xen`/`.fsb.xen`/
   `.bik.xen`, decoded textures and audio, and screenshots containing game art. The user's disc image
   lives in `dump/`, which is git-ignored.
2. **Reverse engineering is allowed in this project; its raw output never goes in git** (rule changed
   by the user on 2026-12-09 for the GH3 PS2 reimplementation; the sister project keeps its no-RE rule).
   - Allowed: working out the PS2 disc's data formats from the files, and studying the game's executable
     (Ghidra with an Emotion Engine / R5900 plugin, PCSX2's debugger) to learn rules and formats.
   - Never in git: Ghidra projects and exports, disassembly or pasted pseudo-C, memory dumps, emulator
     save states. Keep them in a git-ignored folder (`/ghidra/`, `/decomp/`) or the scratchpad.
   - What we write down is our own description (format specs, rules, constants with their address
     as a reference, as upstream's `FINDINGS.md` does), and our code is written from it, not copied
     from decompiler output.
   - Reuse what upstream has already documented for the 360 version before reverse engineering it again.
3. **Do not edit `upstream/gd-game-04/` in place as our source of truth** (upstream marks it frozen):
   - Vita-only code lives in our `vita/` folder (CMake project, platform layer, GL shim, stubs). It
     compiles the upstream sources from `upstream/gd-game-04/engine/src` and `upstream/gd-engine-core`.
   - Upstream sources we *must* change are kept as small, reviewable patches in `patches/`
     (`NNNN-short-name.patch`, applied by a script). Prefer `#if defined(__vita__)` guards that leave
     other platforms byte-identical.
4. **License obligations** (PolyForm Noncommercial 1.0.0 + upstream `LICENSE-ADDITIONAL-TERMS.md`):
   - Keep the attribution line "Based on Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine"
     in the README, in release notes, and on the in-game credits/about screen.
   - Never sell the port, paywall it or add ads.
   - Every distributed build ships with its full source. Every changed upstream file gets
     `// Modified by <name> on <date>: <what>` at the top. Root `CHANGES.md` lists the changes.
   - New source files carry the upstream SPDX header:
     `// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms`
     `// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.`
5. **Branding:** LiveArea / bubble art must be our own. No Guitar Hero logos or game art.
6. **Upstream conventions apply to anything we send upstream:** commits signed off (`git commit -s`),
   no AI co-author lines, match their style, no compiler warnings, `python3 .github/scripts/repo_guard.py`
   with 0 problems. This repo's own commits use semantic messages (`feat:`, `fix:`, `docs:`,
   `chore:`, `perf:`) and the normal session attribution.

## Target

| | |
|---|---|
| Console | PS Vita / PS TV, hacked (HENkaku/h-encore/Ensō), with `libshacccg.suprx` installed |
| CPU / GPU | 4x Cortex-A9 @ up to 444 MHz (3 usable) / SGX543MP4+ via sceGxm |
| RAM budget | about 256–365 MB main RAM for homebrew, plus 128 MB CDRAM. **Memory is this port's main risk** (see the plan) |
| Screen | 960x544 |
| Toolchain | VitaSDK (arm-vita-eabi), CMake, SDL3 (Vita port), vitaGL, FFmpeg (XMA + Bink decoders only) |
| Data path | `ux0:data/gh3vita/` (disc image, saves, config, shader cache, log) [name not final] |
| Output | Standalone `eboot.bin` in a VPK. No launcher, no `dlopen`. |
| Disc | Xbox 360 GH3, title ID `415607F7`. Upstream tested USA Rev 1 (XEX v4, media 43048167); the user's dump is the original release (XEX v2, media 2C5FAD73) and passes every desktop test |

## Dev environment (this PC: Windows 11)

- WSL2 Ubuntu with VitaSDK at `/usr/local/vitasdk`, vitaGL and opus builds in `/root/build/`
  (set up for gd01; scripts in the sister repo's `tools/`).
- Our engine: `tools/build-engine.sh` → `/root/build/gh3ps2/` (see `engine/README.md`).
- Desktop reference build: `tools/build-desktop.sh` → `/root/build/gd04-linux/gd04` (with FFmpeg:
  without it no song plays, it quits after ~1.5 s with "no XMA decoder").
- Ubuntu's `timeout` here (uutils) rejects a command whose first argument starts with `--`: wrap the
  command in `bash -c "..."` or a script.
- Desktop runs as on the Vita: `GD04_GRAPHICS_BACKEND=local GD04_GLES=1` and an `enhanced.json` with
  every enhancement off (`tools/desktop-vita-settings.sh`). The desktop default is Vulkan plus PC
  enhancements, which uses ~4 GB.
- Testing: desktop (WSL) first, then hardware. Fps and memory gates count only on real hardware.
  Vita3K is not used for GL-heavy runs (gd01 lesson).
- Device tooling as in gd01: `vita-loop.sh` pattern (upload, run, pull log), psp2-tooling for
  core dumps (`parse-core.sh`).

## Working style

- Small steps, each verified: build, then desktop run with Vita-like settings, then hardware.
- Log every stub and unsupported path loudly. Don't hide failures.
- Prefer behaviour identical to upstream. Vita-only deviations (no post-FX, no shadows, lower texture
  detail, movies converted on PC) must be explicit, labelled and listed in `docs/port-plan.md`.
- When a fact about VitaSDK, vitaGL, FFmpeg-on-Vita or SDL3-Vita is unverified, mark it **[verify]**.
- Game-art screenshots may be viewed for checks, never written outside the scratchpad or `/root/build`.
