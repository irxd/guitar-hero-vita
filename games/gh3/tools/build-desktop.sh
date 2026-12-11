#!/bin/bash
# Builds the unmodified upstream gd04 for Linux x86_64 inside WSL, with FFmpeg (needed for any song:
# GH3's audio is XMA), as the behaviour / memory reference for the Vita port.
#
# Usage (from Windows):
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/games/gh3/tools/build-desktop.sh
set -euo pipefail

SRC="${SRC:-/mnt/d/Personal/guitar-hero-vita/upstream/gd-game-04/engine}"
OUT="${OUT:-/root/build/gd04-linux}"

need=()
for p in libsdl3-dev libgl-dev libegl-dev libasound2-dev libavcodec-dev libavformat-dev libavutil-dev \
         libswresample-dev libswscale-dev cmake ninja-build g++ pkg-config; do
    dpkg -s "$p" >/dev/null 2>&1 || need+=("$p")
done
if [ ${#need[@]} -gt 0 ]; then
    echo "=== Installing: ${need[*]}"
    DEBIAN_FRONTEND=noninteractive apt-get install -y -qq "${need[@]}" >/dev/null
fi

# GD04_RUNTIME_SPIRV OFF: no glslang download; the Vita uses the GL ("local") backend anyway.
cmake -S "$SRC" -B "$OUT" -G Ninja -DCMAKE_BUILD_TYPE=Release -DGD04_VIDEO=ON -DGD04_RUNTIME_SPIRV=OFF
ninja -C "$OUT" gd04
ls -la "$OUT/gd04"
