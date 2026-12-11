#!/bin/bash
# Writes gd04's enhanced.json (save folder of the desktop build) with Vita-like settings:
# GL ("local") backend and every PC enhancement off, GH3's own bloom and particles kept.
# The old file is kept as enhanced.json.bak.
#
# Usage: wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/games/gh3/tools/desktop-vita-settings.sh
set -euo pipefail

P="${HOME}/.local/share/gd-engine/gd04"
mkdir -p "$P"
[ -f "$P/enhanced.json" ] && cp "$P/enhanced.json" "$P/enhanced.json.bak"
cat > "$P/enhanced.json" <<'J'
{"version":4,"settings":{"graphics_backend":"local","sharp_ui":"off","sharpening":"off","antialiasing":"none","ai_upscaling":"none",
"bokeh":"none","particles":"original","bloom":"original","cinematic_color":"off","film_grain":"none","chromatic":"none","ssao":"none",
"star_blur":"none","shadows_all":"off","more_lights":"none","light_dust":"none","color_grade":"off","self_shadow":"original"}}
J
echo "wrote $P/enhanced.json"
