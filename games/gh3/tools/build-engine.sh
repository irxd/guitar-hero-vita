#!/bin/bash
# Builds engine/ (GH3 PS2 reimplementation, desktop) for Linux inside WSL.
#
# Usage (from Windows):
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/games/gh3/tools/build-engine.sh [ninja targets...]
# Output: /root/build/gh3ps2/ (gh3ps2 = the game; one executable per src/tests/*.cpp).
set -euo pipefail

SRC="${SRC:-/mnt/d/Personal/guitar-hero-vita/games/gh3/engine}"
OUT="${OUT:-/root/build/gh3ps2}"

for p in libsdl3-dev cmake ninja-build g++; do
    dpkg -s "$p" >/dev/null 2>&1 || { echo "missing package $p (tools/build-desktop.sh installs it)"; exit 1; }
done

[ -f "$OUT/build.ninja" ] || cmake -S "$SRC" -B "$OUT" -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C "$OUT" "$@"
