#!/usr/bin/env bash
# Copies Clone Hero song folders to the Vita's ux0:data/ghvita/songs/ over
# vitacompanion's FTP server (port 1337, see tools/vita-loop.sh), keeping the
# folder tree (a pack folder becomes a folder in the Custom Songs overlay).
# Warns about songs the port skips: no song.ini / notes file, no .ogg audio
# (.opus / .mp3 are not read yet), .sng packages. Song files never go in git.
#
# Usage (from PowerShell; the folder holds song folders or pack folders):
#   wsl -d Ubuntu -u root -- env VITA_IP=192.168.1.50 bash /mnt/d/Personal/guitar-hero-vita/tools/push-songs.sh "/mnt/c/Users/me/Downloads/ch songs"
set -euo pipefail

SRC="${1:?usage: VITA_IP=<ip> push-songs.sh <folder of song folders>}"
IP="${VITA_IP:?set VITA_IP to the Vita's address (Settings > Network > Wi-Fi)}"
FTP="ftp://$IP:${VITA_FTP_PORT:-1337}"
DEST="ux0:/data/ghvita/songs"
[ -d "$SRC" ] || { echo "not a folder: $SRC" >&2; exit 2; }

curl -s --connect-timeout 5 --ftp-method nocwd --list-only "$FTP/ux0:/data/" -o /dev/null ||
    { echo "no FTP answer at $FTP: is vitacompanion running on the Vita?" >&2; exit 1; }

echo "== checking songs in $SRC"
ok=0
while IFS= read -r ini; do
    dir="$(dirname "$ini")"
    name="${dir#"$SRC"}"
    if ! ls "$dir" | grep -qiE '^notes\.(chart|mid)$'; then echo "   skip (no notes.chart / notes.mid): $name"; continue; fi
    if ! ls "$dir" | grep -qiE '\.ogg$'; then echo "   skip (no .ogg audio; .opus / .mp3 not read yet): $name"; continue; fi
    ok=$((ok + 1))
done < <(find "$SRC" -iname song.ini)
find "$SRC" -iname '*.sng' | sed 's|^|   skip (.sng package, not read yet): |'
echo "   $ok song(s) the port can play"

echo "== uploading to $DEST"
curl -s -Q "MKD $DEST" "$FTP/" -o /dev/null || true
(cd "$SRC" && find . -mindepth 1 -type d | sort) | while IFS= read -r d; do
    curl -s -Q "MKD $DEST/${d#./}" "$FTP/" -o /dev/null || true
done
n=0
while IFS= read -r f; do
    curl -sS --ftp-method nocwd -T "$SRC/${f#./}" "$FTP/$DEST/${f#./}"
    n=$((n + 1))
done < <(cd "$SRC" && find . -type f ! -iname '*.sng' | sort)
echo "   uploaded $n file(s); restart the game to see them in Custom Songs"
