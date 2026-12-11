#!/usr/bin/env bash
# Builds gh3vita (the GH3 PS2 reimplementation for PS Vita, vita/) inside WSL with the VitaSDK.
# Output: $OUT/gh3vita.vpk (and eboot.bin).
#
# Usage (from Windows):
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/gh3-vita/tools/build-vita.sh [extra ninja args, e.g. -k 0]
set -euo pipefail

export VITASDK="${VITASDK:-/usr/local/vitasdk}"
export PATH="$VITASDK/bin:$PATH"
REPO="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${OUT:-/root/build/gh3vita}"
# The sister project's vitaGL build (tools/build-vitagl.sh there) when it exists; VITAGL_DIR= (empty)
# links the SDK's.
VITAGL_DIR="${VITAGL_DIR-/root/build/vitagl}"
[ -f "$VITAGL_DIR/libvitaGL.a" ] || VITAGL_DIR=""

[ -f "$OUT/build.ninja" ] || cmake -S "$REPO/vita" -B "$OUT" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DGH3_VITAGL_DIR="$VITAGL_DIR"
cmake --build "$OUT" -- "$@" || { echo "build failed" >&2; exit 1; }
ls -la "$OUT/gh3vita.vpk" 2>/dev/null || true
