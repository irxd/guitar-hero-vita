# The games

```
games/<game>/
  game.conf       name, title ID, program, data folder: read by the scripts in tools/
  pre-build.sh    optional, run before the build
  vita/           the Vita build: CMakeLists.txt and the platform layer (src/)
  patches/        changes to upstream/gd-game-NN/, if any
  sce_sys/        LiveArea art
  tools/          scripts only this game needs
  docs/           port-plan.md (plan, findings, status) and the game's other documents
shared/vita/      code more than one game compiles
launcher/         the launcher, and return_hook.c, which brings a game back to it
tools/            scripts for every game: build, launcher package, device loop, crash dumps, release
docs/             roadmap, release notes, the song formatter (GitHub Pages)
upstream/         Guitar Dream Engine at the commit in upstream.commit (git-ignored)
original_isos/    the user's disc images (git-ignored)
```

Each game is a program of its own, so a game has the Vita's whole memory, and one game's faults or
name clashes cannot reach another.

## Commands (WSL, from the repository)

| | |
|---|---|
| Build a game | `tools/build-vita.sh gh1` |
| Build the launcher with every game | `tools/build-launcher.sh` |
| Build, run on the Vita, fetch the logs | `VITA_IP=... tools/vita-loop.sh --game gh3 --build` |
| Apply the patches (the build does it) | `tools/apply-patches.sh` |

## Adding a game

1. `games/<game>/game.conf`: copy another game's; a new title ID and data folder.
2. `games/<game>/vita/CMakeLists.txt`: a target named as `PROGRAM`, making `eboot.bin` and
   `<PROGRAM>.vpk`. The repository is `../../..` from there. `VITAGL_DIR` and `OPUS_DIR` are passed in.
   Arguments for tests: read `ux0:data/<DATA>/args.txt`, as the other games' `vita_platform.cpp`.
3. `games/<game>/docs/port-plan.md`, and a row in the root `CLAUDE.md`. Ask the user about reverse
   engineering for that game (hard rule 2).
4. `tools/build-launcher.sh` then picks the game up on its own: every `game.conf` is in the launcher.

Code that a second game needs moves to `shared/vita/` at that point, not before.
