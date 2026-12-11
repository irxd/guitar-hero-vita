# CLAUDE.md: Guitar Hero games on the PS Vita

## What this repo is

PS Vita homebrew ports of Guitar Hero games, built on Guitar Dream Engine (GDE), a clean-room C++20 /
SDL3 / OpenGL reimplementation. Each game loads the player's **own** disc image at run time. The goal
for v1.0.0 is one package with a launcher for every game ([docs/roadmap.md](docs/roadmap.md)).

| Game | Folder | Upstream | State |
|---|---|---|---|
| Guitar Hero (PS2) | `games/gh1/` | gd-game-01 | released (GH Vita) |
| Guitar Hero III (PS2) | `games/gh3/` | gd-game-04, our own PS2 data layer | in progress, not released |

- **Layout, and how to add a game: [games/README.md](games/README.md).**
- **Before working on a game, read its `CLAUDE.md` (if it has one) and its `docs/port-plan.md`; update
  the plan at the end of each task.** Work on the launcher or several games goes in `docs/roadmap.md`.
- Upstream: https://github.com/mbracali/prj-gd-engine, cloned once into `upstream/` (git-ignored, its
  own history), at the commit in `upstream.commit`. All games build from that commit.
- Nothing is pushed, posted or opened upstream by an agent unless the user asks for that specific action.
- `CHANGES.md` must list every patch: add a dated row in the same commit that adds or changes one.

## Hard rules

1. **No game data in git, ever.** That covers ISOs, rips (`extracted/`), any file of a disc, decoded
   textures and audio, and screenshots containing game art. Disc images go in `original_isos/`
   (GH1's directly in it, other games' in `original_isos/<game>/`), which is git-ignored.
2. **Reverse engineering is decided per game, by the user; its raw output never goes in git**
   (Ghidra projects and exports, disassembly, pasted pseudo-C, memory dumps, save states).
   - GH1: not allowed. We port GDE's code.
   - GH3: allowed (user, 2026-12-09); details in `games/gh3/CLAUDE.md`.
   - Any new game: ask the user first. Never carry one game's permission over to another.
3. **Do not edit `upstream/` as our source of truth** (upstream marks its games frozen):
   - Vita-only code lives in `games/<game>/vita/`, or in `shared/vita/` when games share it. It
     compiles the upstream sources from `upstream/`.
   - Upstream sources we *must* change are kept as small, reviewable patches in
     `games/<game>/patches/` (`NNNN-short-name.patch`, applied by `tools/apply-patches.sh`). A game's
     patches touch only its own `upstream/gd-game-NN/`: `gd-engine-core` is shared, so a change there
     has to be checked on every game. Prefer `#if defined(__vita__)` guards that leave other
     platforms byte-identical.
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
6. **Upstream conventions apply to anything we send upstream:** commits signed off
   (`git commit -s`), no AI co-author lines, match their style, no compiler warnings, and run
   `python3 .github/scripts/repo_guard.py` with 0 problems. This repo's own commits follow
   the normal session attribution.

## Target

| | |
|---|---|
| Console | PS Vita / PS TV, hacked (HENkaku/h-encore/Ensō), with `libshacccg.suprx` installed |
| CPU / GPU | 4x Cortex-A9 @ up to 444 MHz (3 usable) / SGX543MP4+ via sceGxm |
| RAM budget | Homebrew gets roughly 256–365 MB main RAM, plus 128 MB CDRAM for video |
| Screen | 960x544 |
| Toolchain | VitaSDK (arm-vita-eabi), CMake, SDL3 (Vita port), vitaGL |
| Data path | `ux0:data/<DATA>/`, from each game's `game.conf` (ISO, saves, config, shader cache) |
| Output | A program per game, in its own VPK, and all of them in the launcher's |

## Dev environment (this PC: Windows 11)

- WSL2 Ubuntu with VitaSDK at `/usr/local/vitasdk`; vitaGL and opus builds in `/root/build/`.
- Build: `tools/build-vita.sh <game>` → `/root/build/vita/<game>/`; `tools/build-launcher.sh` →
  `/root/build/vita/launcher/launcher.vpk`. Run on the Vita: `tools/vita-loop.sh --game <game>`.
- Desktop first where a game has a desktop build, then hardware. Fps and memory gates count only on
  real hardware. Core dumps: `tools/parse-core.sh`.
- Ubuntu's `timeout` here (uutils) rejects a command whose first argument starts with `--`: wrap the
  command in `bash -c "..."` or a script.

## Working style

- Small steps, each verified: build, then desktop, then hardware.
- After a change to `shared/`, `tools/` or `upstream.commit`: build every game.
- Log every stub and unsupported path loudly (upstream lesson L1). Don't hide failures.
- Prefer behaviour identical to upstream. Vita-only deviations must be explicit, labelled and listed
  in the game's `docs/port-plan.md`.
- When a fact about VitaSDK, vitaGL or SDL3-Vita is unverified, mark it **[verify]** in the docs.
- Game-art screenshots may be viewed for checks, never written outside the scratchpad, `agents/scratch/`
  or `/root/build`.
