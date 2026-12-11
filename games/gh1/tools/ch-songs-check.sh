#!/usr/bin/env bash
# Builds and runs vita/tests/ch_songs_check.cpp on the desktop: the Clone Hero
# song reader (vita/src/ch_songs.cpp, song_files.cpp) against synthetic charts,
# folders and .sng packages.
#
# Usage (from PowerShell; song folders or .sng files are optional, decoded a few seconds each):
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/games/gh1/tools/ch-songs-check.sh ["/mnt/c/.../Some Song" ...]
set -euo pipefail

REPO="$(cd "$(dirname "$0")/../../.." && pwd)"
GAME="$REPO/games/gh1"
SRC="$REPO/upstream/gd-game-01/engine/src"
STB="$REPO/upstream/gd-engine-core/gh2/src/third_party/stb_vorbis"
DR="$GAME/vita/third_party/dr_libs"
OUT="${OUT:-/root/build/ch-songs-check}"
mkdir -p "$OUT"
if ! dpkg -s libopusfile-dev >/dev/null 2>&1; then
    apt-get update -qq >/dev/null
    DEBIAN_FRONTEND=noninteractive apt-get install -y -qq libopusfile-dev >/dev/null
fi
rm -rf "$OUT/songs"

gcc -c -O2 -w "$STB/stb_vorbis.c" -o "$OUT/stb_vorbis.o"
gcc -c -O2 -w -I"$DR" "$GAME/vita/src/dr_libs_impl.c" -o "$OUT/dr_libs.o"
g++ -std=c++20 -O1 -Wall -Wextra -I"$GAME/vita/src" -I"$SRC" -I"$STB" -I"$DR" $(pkg-config --cflags sdl3 opusfile) \
    "$GAME/vita/tests/ch_songs_check.cpp" "$GAME/vita/src/ch_songs.cpp" "$GAME/vita/src/song_files.cpp" "$SRC/data/midi.cpp" \
    "$SRC/game/chart.cpp" "$OUT/stb_vorbis.o" "$OUT/dr_libs.o" $(pkg-config --libs sdl3 opusfile) -o "$OUT/ch_songs_check"
# Optional: real song folders (never copied into the repo) to decode a few seconds of.
"$OUT/ch_songs_check" "$OUT/songs" "${@}"
