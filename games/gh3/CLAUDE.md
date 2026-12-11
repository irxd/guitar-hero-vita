# Guitar Hero III (PS2) for PS Vita

The rules of the repository's root `CLAUDE.md` apply; this adds what is GH3's own. Moved here from a
repository of its own (gh3-vita) on 2026-12-11; paths in this folder's docs (`engine/`, `vita/`,
`tools/ps2/`, `docs/`) are relative to `games/gh3/`.

A reimplementation of the PS2 version of GH3: gd04's engine (upstream's Xbox 360 GH3) on our own PS2
data layer, reading the player's own PS2 disc. The 360 data needs too much memory for the Vita (user's
decision, 2026-12-09).

- `engine/`: the game. `engine/src/` is ours and replaces gd04's files of the same name; `engine/shell/`
  holds modified copies and stubs (see `engine/cmake/gh3_shell_sources.cmake`).
- `vita/`: the Vita build (`vita/gd04/` replaces gd04 files, `vita/src/` is the platform layer).
- `tools/ps2/`: disc tools. `docs/port-plan.md`: plan, findings, status; `docs/ps2-*.md`: formats.
- Upstream's own docs: `upstream/gd-game-04/docs/FINDINGS.md`, `formats.md`, `flow.md`.
- Desktop builds: `tools/build-engine.sh` (ours), `tools/build-desktop.sh` (the reference, gd04 on the
  360 disc; FFmpeg needed or no song plays). Run as on the Vita: `GD04_GRAPHICS_BACKEND=local GD04_GLES=1`
  and every enhancement off (`tools/desktop-vita-settings.sh`).

## Reverse engineering

**Allowed for GH3; its raw output never goes in git** (the user, 2026-12-09).
- Allowed: working out the PS2 disc's data formats from the files, and studying the game's executable
  (Ghidra with an Emotion Engine / R5900 plugin, PCSX2's debugger) to learn rules and formats.
- Never in git: Ghidra projects and exports, disassembly or pasted pseudo-C, memory dumps, emulator
  save states. Keep them in the git-ignored `/ghidra/` or `/decomp/` (repository root) or the scratchpad.
- What we write down is our own description (format specs, rules, constants with their address
  as a reference, as upstream's `FINDINGS.md` does), and our code is written from it, not copied
  from decompiler output.
- Reuse what upstream has already documented for the 360 version before reverse engineering it again.
