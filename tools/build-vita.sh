#!/usr/bin/env bash
# Builds one game (games/<game>/) for PS Vita inside WSL (VitaSDK from
# tools/setup-vitasdk.sh). Output: $OUT/<program>.vpk and eboot.bin, OUT being
# /root/build/vita/<game> (the VPK is also copied to build-out/ in the repo).
#
# Usage (from PowerShell):
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/tools/build-vita.sh <game> [extra ninja args, e.g. -k 0]
# <game>: gh1, gh3 (a folder of games/). CMAKE_EXTRA (environment): one more
# CMake option (tools/build-launcher.sh).
set -euo pipefail

export VITASDK="${VITASDK:-/usr/local/vitasdk}"
export PATH="$VITASDK/bin:$PATH"
REPO="$(cd "$(dirname "$0")/.." && pwd)"
GAME="${1:-}"
[ -n "$GAME" ] && [ -f "$REPO/games/$GAME/game.conf" ] || { echo "usage: $0 <game> [ninja args]; games: $(cd "$REPO/games" && ls -d */ | tr -d / | xargs)" >&2; exit 2; }
shift
. "$REPO/games/$GAME/game.conf"
export OUT="${OUT:-/root/build/vita/$GAME}"
mkdir -p "$OUT"

# Our upstream patches (games/*/patches/), idempotent. SKIP_PATCHES=1 builds
# the upstream tree as it is, for throwaway profiling edits not (yet) in a
# patch; never for a build that is shipped.
if [ "${SKIP_PATCHES:-0}" = 1 ]; then
    echo "=== SKIP_PATCHES=1: building upstream/ as it is (not for release)"
else
    bash "$REPO/tools/apply-patches.sh"
fi
if [ -f "$REPO/games/$GAME/pre-build.sh" ]; then bash "$REPO/games/$GAME/pre-build.sh"; fi

# Our vitaGL build (tools/build-vitagl.sh) when it exists; VITAGL_DIR= (empty)
# links the SDK's.
VITAGL_DIR="${VITAGL_DIR-/root/build/vitagl}"
[ -f "$VITAGL_DIR/libvitaGL.a" ] || VITAGL_DIR=""
# Our fixed-point libopus (tools/build-opus.sh) when it exists; OPUS_DIR=
# (empty) uses the SDK's floating-point one.
OPUS_DIR="${OPUS_DIR-/root/build/opus-fixed}"
[ -f "$OPUS_DIR/lib/libopus.a" ] || OPUS_DIR=""

cmake -S "$REPO/games/$GAME/vita" -B "$OUT" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release --no-warn-unused-cli \
    -DVITAGL_DIR="$VITAGL_DIR" -DOPUS_DIR="$OPUS_DIR" ${CMAKE_EXTRA:+"$CMAKE_EXTRA"}
cmake --build "$OUT" -- "$@"

if [ -z "${CMAKE_EXTRA:-}" ] && [ -f "$OUT/$PROGRAM.vpk" ]; then
    mkdir -p "$REPO/build-out"
    cp "$OUT/$PROGRAM.vpk" "$REPO/build-out/"
    ls -la "$REPO/build-out/$PROGRAM.vpk"
fi
