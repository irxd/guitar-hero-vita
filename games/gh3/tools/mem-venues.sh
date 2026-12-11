#!/bin/bash
# Peak memory (max RSS) of the desktop gd04 playing one song per venue, headless, with Vita-like
# settings (run tools/desktop-vita-settings.sh first). Software GL (llvmpipe) keeps textures and
# compiled shaders in process memory, so these numbers are an upper bound for the Vita, not its figure.
# The wall time proves the song ran (a build without FFmpeg quits after ~1.5 s).
#
# Usage: wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/games/gh3/tools/mem-venues.sh "<disc.iso>" [song] [seconds]
set -uo pipefail

ISO="${1:?disc image path}"
SONG="${2:-slowride}"
SECS="${3:-100}"
B="${B:-/root/build/gd04-linux/gd04}"
OUT="${OUT:-/root/build/mem}"
mkdir -p "$OUT"

for V in none z_dive z_party z_prison z_artdeco z_hell; do
    if [ "$V" = none ]; then EXTRA="GD04_NO_VENUE=1"; else EXTRA="GD04_VENUE=$V"; fi
    # uutils timeout rejects a command whose first argument starts with "--": wrap in bash -c.
    env $EXTRA GD04_STATS=1 GD04_GRAPHICS_BACKEND=local GD04_GLES=1 GD04_SKIP_MOVIES=1 \
        SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy \
        /usr/bin/time -v -o "$OUT/$V.time" timeout "$SECS" bash -c "\"$B\" --song \"$SONG\" --autoplay --no-fail \"$ISO\"" \
        > "$OUT/$V.log" 2>&1
    rss=$(( $(grep "Maximum resident" "$OUT/$V.time" | awk '{print $NF}') / 1024 ))
    wall=$(grep "Elapsed" "$OUT/$V.time" | awk '{print $NF}')
    printf "%-10s maxRSS=%5d MB  wall=%s\n" "$V" "$rss" "$wall"
done
