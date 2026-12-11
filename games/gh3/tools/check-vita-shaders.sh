#!/usr/bin/env bash
# Desktop check of the Vita build's shader conversion (vita/src/shader_convert.cpp): gd04's shader stages
# (raw strings in its render sources) converted to GLSL ES 1.00, then validated with glslangValidator.
#
# Usage (from Windows):
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/games/gh3/tools/check-vita-shaders.sh [gd04 source files...]
# Default files: the shaders the PS2 menus and highway use, and the others gd04 makes at start-up.
set -uo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
UP="$REPO/../../upstream/gd-game-04/engine/src"
OUT="${OUT:-/root/build/vita-shader-check}"
BIN="$OUT/shader_convert_check"

command -v glslangValidator >/dev/null || { echo "glslangValidator missing (apt-get install glslang-tools)" >&2; exit 2; }
rm -rf "$OUT/stages"; mkdir -p "$OUT/stages"
g++ -std=c++20 -O1 -Wall -Wextra -I"$REPO/vita/src" -I"$REPO/../../shared/vita" "$REPO/vita/tests/shader_convert_check.cpp" \
    "$REPO/vita/src/shader_convert.cpp" "$REPO/../../shared/vita/glsl_es100.cpp" -o "$BIN" || exit 1

if [ $# -eq 0 ]; then
    set -- "$UP/render/renderer.cpp" "$UP/render/screen_fx.cpp" "$UP/render/particles.cpp" "$UP/render/band_view.cpp" \
           "$UP/render/venue_view.cpp" "$UP/render/enhanced_fx.cpp" "$UP/render/enhanced_lights.cpp"
fi
"$BIN" "$OUT/stages" "$@" || exit 1

pass=0 fail=0
for f in "$OUT"/stages/*.vert "$OUT"/stages/*.frag; do
    [ -f "$f" ] || continue
    if glslangValidator "$f" >"$f.log" 2>&1; then
        pass=$((pass + 1))
    else
        echo "=== INVALID $(basename "$f")"; sed 's/^/  /' "$f.log"; fail=$((fail + 1))
    fi
done
echo "=== $pass valid GLSL ES 1.00, $fail invalid (outputs in $OUT/stages)"
[ "$fail" -eq 0 ]
