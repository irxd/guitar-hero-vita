#!/usr/bin/env bash
# Builds and runs vita/tests/ch_songs_check.cpp on the desktop: the Clone Hero
# song reader (vita/src/ch_songs.cpp) against synthetic charts and folders.
#
# Usage (from PowerShell; song folders are optional, decoded a few seconds each):
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/tools/ch-songs-check.sh ["/mnt/c/.../Some Song" ...]
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$REPO/upstream/gd-game-01/engine/src"
STB="$REPO/upstream/gd-engine-core/gh2/src/third_party/stb_vorbis"
OUT="${OUT:-/root/build/ch-songs-check}"
mkdir -p "$OUT"
if ! dpkg -s libopusfile-dev >/dev/null 2>&1; then
    apt-get update -qq >/dev/null
    DEBIAN_FRONTEND=noninteractive apt-get install -y -qq libopusfile-dev >/dev/null
fi
rm -rf "$OUT/songs"

gcc -c -O2 -w "$STB/stb_vorbis.c" -o "$OUT/stb_vorbis.o"
g++ -std=c++20 -O1 -Wall -Wextra -I"$REPO/vita/src" -I"$SRC" -I"$STB" $(pkg-config --cflags sdl3 opusfile) \
    "$REPO/vita/tests/ch_songs_check.cpp" "$REPO/vita/src/ch_songs.cpp" "$SRC/data/midi.cpp" "$SRC/game/chart.cpp" \
    "$OUT/stb_vorbis.o" $(pkg-config --libs sdl3 opusfile) -o "$OUT/ch_songs_check"
# Optional: real song folders (never copied into the repo) to decode a few seconds of.
"$OUT/ch_songs_check" "$OUT/songs" "${@}"
