#!/usr/bin/env bash
# Copies Clone Hero song folders to the Vita's ux0:data/ghvita/songs/ over
# vitacompanion's FTP server (port 1337, see tools/vita-loop.sh).
#
# Each argument is one song folder (it holds song.ini: uploaded as
# songs/<its name>/), one .sng package (uploaded as songs/<its name>), or a
# folder of song / pack folders and .sng files (its tree is kept: a pack folder
# becomes a folder in the Custom Songs overlay). Warns about song folders the
# port skips: no notes file, no .ogg / .opus / .mp3 / .wav audio. Original
# background videos (video.*: large, and the Vita plays only the formatter's
# video_vita.mp4) are left out. Song files never go in git.
#
# Usage (from PowerShell):
#   wsl -d Ubuntu -u root -- env VITA_IP=192.168.1.50 bash /mnt/d/Personal/guitar-hero-vita/games/gh1/tools/push-songs.sh \
#       "/mnt/c/Users/me/Downloads/Some Song" "/mnt/c/Users/me/Downloads/ch packs"
set -euo pipefail

[ $# -gt 0 ] || { echo "usage: VITA_IP=<ip> push-songs.sh <song folder or folder of songs>..." >&2; exit 2; }
IP="${VITA_IP:?set VITA_IP to the Vita IP address (Settings > Network > Wi-Fi)}"
FTP="ftp://$IP:${VITA_FTP_PORT:-1337}"
DEST="ux0:/data/ghvita/songs"

curl -s --connect-timeout 5 --ftp-method nocwd --list-only "$FTP/ux0:/data/" -o /dev/null ||
    { echo "no FTP answer at $FTP: is vitacompanion running on the Vita?" >&2; exit 1; }

check_songs() {  # $1: a folder; reports each song.ini folder under it
    local ini dir
    while IFS= read -r ini; do
        dir="$(dirname "$ini")"
        if ! ls "$dir" | grep -qiE '^notes\.(chart|mid)$'; then echo "   skip (no notes.chart / notes.mid): $dir"; continue; fi
        if ! ls "$dir" | grep -qiE '\.(ogg|opus|mp3|wav)$'; then echo "   skip (no .ogg / .opus / .mp3 / .wav audio): $dir"; continue; fi
        echo "   ok: $dir"
    done < <(find "$1" -iname song.ini)
    find "$1" -iname '*.sng' | sed 's|^|   ok (.sng package): |'
    find "$1" -iname 'video.*' | sed 's|^|   left out (original video; the Vita plays video_vita.mp4 from the song formatter, docs/formatter/): |'
}

urlpath() {  # percent-encodes a remote path for curl's URL (song folders have spaces, brackets...)
    local LC_ALL=C s="$1" out="" c i  # bytes: UTF-8 names encode byte by byte
    for ((i = 0; i < ${#s}; i++)); do
        c="${s:i:1}"
        case "$c" in [a-zA-Z0-9/._~:-]) out+="$c" ;; *) out+="$(printf '%%%02X' "'$c")" ;; esac
    done
    printf '%s' "$out"
}

upload_tree() {  # $1: local folder, $2: remote folder (made, with every subfolder)
    local d f n=0
    curl -s -Q "MKD $2" "$FTP/" -o /dev/null || true
    while IFS= read -r d; do curl -s -Q "MKD $2/${d#./}" "$FTP/" -o /dev/null || true; done < <(cd "$1" && find . -mindepth 1 -type d | sort)
    while IFS= read -r f; do
        curl -sS --ftp-method nocwd -T "$1/${f#./}" "$FTP/$(urlpath "$2/${f#./}")"
        n=$((n + 1))
    done < <(cd "$1" && find . -type f ! -iname 'video.*' | sort)
    echo "   uploaded $n file(s) to $2"
}

curl -s -Q "MKD $DEST" "$FTP/" -o /dev/null || true
for src in "$@"; do
    src="${src%/}"
    if [ -f "$src" ] && [[ "${src,,}" == *.sng ]]; then
        echo "== $src"
        curl -sS --ftp-method nocwd -T "$src" "$FTP/$(urlpath "$DEST/$(basename "$src")")"
        echo "   uploaded to $DEST/$(basename "$src")"
        continue
    fi
    [ -d "$src" ] || { echo "not a folder or .sng: $src" >&2; exit 2; }
    echo "== $src"
    check_songs "$src"
    if ls "$src" | grep -qix 'song.ini'; then
        upload_tree "$src" "$DEST/$(basename "$src")"
    else
        upload_tree "$src" "$DEST"
    fi
done
echo "restart the game to see them in Custom Songs (Triangle on the quick play song list)"
