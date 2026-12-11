#!/usr/bin/env bash
# The launcher package: launcher/ as its eboot.bin, and every game in games/
# as a program of its own (<game>.bin), linked with launcher/return_hook.c.
# Its own title ID for now, so the installed games are untouched. Output:
# /root/build/vita/launcher/launcher.vpk.
#
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/tools/build-launcher.sh
set -euo pipefail
export VITASDK="${VITASDK:-/usr/local/vitasdk}"
export PATH="$VITASDK/bin:$PATH"
REPO="$(cd "$(dirname "$0")/.." && pwd)"
L="${OUT_LAUNCHER:-/root/build/vita/launcher}"
TITLE_ID=GHLT00001
SAMPLES="$VITASDK/share/gcc-arm-vita-eabi/samples/common"
CC=arm-vita-eabi-gcc
CFLAGS="-O2 -Wall -Wextra -Wl,-q"
mkdir -p "$L/pkg"

pack=()
: > "$L/games.h"   # the launcher's list: one entry per game
for conf in "$REPO"/games/*/game.conf; do
    game="$(basename "$(dirname "$conf")")"
    NAME="" DATA=""; . "$conf"
    echo "=== $game: $NAME"
    $CC $CFLAGS -DGAME_NAME="\"$game\"" -c "$REPO/launcher/return_hook.c" -o "$L/hook-$game.o"
    OUT="$L/$game" CMAKE_EXTRA="-DCMAKE_EXE_LINKER_FLAGS=-Wl,-z,nocopyreloc $L/hook-$game.o -Wl,--wrap=sceKernelExitProcess -lSceAppMgr_stub -lSceCtrl_stub" \
        bash "$REPO/tools/build-vita.sh" "$game"
    cp "$L/$game/eboot.bin" "$L/pkg/$game.bin"
    pack+=(-a "$L/pkg/$game.bin=$game.bin")
    printf '    {"%s", "%s", "app0:%s.bin", "ux0:data/%s"},\n' "$game" "$NAME" "$game" "$DATA" >> "$L/games.h"
done

$CC $CFLAGS -Wl,-z,nocopyreloc -I"$L" -I"$SAMPLES" "$REPO/launcher/main.c" "$SAMPLES/debugScreen.c" -o "$L/launcher" \
    -lSceDisplay_stub -lSceCtrl_stub -lSceAppMgr_stub
vita-elf-create "$L/launcher" "$L/launcher.velf"
vita-make-fself "$L/launcher.velf" "$L/pkg/eboot.bin"
vita-mksfoex -s APP_VER=00.01 -s TITLE_ID=$TITLE_ID -d ATTRIBUTE2=12 "GH Launcher test" "$L/param.sfo"
vita-pack-vpk -s "$L/param.sfo" -b "$L/pkg/eboot.bin" "${pack[@]}" \
    -a "$REPO/games/gh1/sce_sys/icon0.png=sce_sys/icon0.png" "$L/launcher.vpk"
ls -la "$L/launcher.vpk" "$L/pkg"
