#!/usr/bin/env bash
# Release build of GH Vita (the GH1 package; the launcher package has none yet): a clean VPK build plus the full source it was
# built from, in dist/ghvita-v<version>/:
#   ghvita-v<version>.vpk             the game (no game data: players bring their own disc image)
#   ghvita-v<version>-source.tar.gz   our tree (git HEAD), upstream gd-game-01 + gd-engine-core at the
#                                     pinned commit with games/gh1/patches/ applied, the generated SPIR-V headers,
#                                     and vitaGL's source at the commit we link (LGPL-3.0, static)
#   RELEASE_NOTES.md                  docs/releases/v<version>.md
#   SHA256SUMS
#
# The license (PolyForm Noncommercial + upstream's additional terms) requires
# the full source with every distributed build, and vitaGL's LGPL requires
# that the game can be relinked against a changed vitaGL: the source archive
# covers both.
#
# Usage (from PowerShell):
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/tools/release-vita.sh [--allow-dirty]
# --allow-dirty: build from uncommitted changes (a test of the script, not a
# release: the folder gets a -dirty suffix).
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
UP="$REPO/upstream"
VITAGL_SRC="${VITAGL_SRC:-/root/build/vitagl-src}"
OUT="${OUT:-/root/build/ghvita-release}"
DESKTOP="${DESKTOP:-/root/build/gd01-linux}"
DIRTY=0
[ "${1:-}" = "--allow-dirty" ] && DIRTY=1

die() { echo "release: $*" >&2; exit 1; }

VERSION="$(grep -oP '^project\(ghvita VERSION \K[0-9.]+' "$REPO/games/gh1/vita/CMakeLists.txt")" || die "no version in games/gh1/vita/CMakeLists.txt"
TITLE_ID="$(grep -oP '^set\(VITA_TITLEID\s+"\K[A-Z0-9]{9}' "$REPO/games/gh1/vita/CMakeLists.txt")" || die "no title id in games/gh1/vita/CMakeLists.txt"
PIN="$(grep -oE '^[0-9a-f]{40}' "$REPO/upstream.commit")" || die "no upstream commit in upstream.commit"
VITAGL_COMMIT="$(grep -oP 'VITAGL_COMMIT:-\K[0-9a-f]+' "$REPO/tools/build-vitagl.sh")" || die "no vitaGL commit in tools/build-vitagl.sh"
NOTES="$REPO/docs/releases/v$VERSION.md"
NAME="ghvita-v$VERSION"

echo "=== GH Vita $VERSION ($TITLE_ID), upstream $PIN, vitaGL $VITAGL_COMMIT"

# --- checks
[ "${SKIP_PATCHES:-0}" = 1 ] && die "SKIP_PATCHES=1 is never for a release"
[ -f "$NOTES" ] || die "missing release notes $NOTES"
grep -q "Based on Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine" "$NOTES" || die "release notes lack the attribution line"
[ "$(git -C "$UP" rev-parse HEAD)" = "$PIN" ] || die "upstream/ is not at the pinned commit $PIN"
[ "$(git -C "$VITAGL_SRC" rev-parse --short=7 HEAD)" = "${VITAGL_COMMIT:0:7}" ] || die "$VITAGL_SRC is not at vitaGL $VITAGL_COMMIT (run tools/build-vitagl.sh)"
if [ -n "$(git -C "$REPO" status --porcelain)" ]; then
    [ "$DIRTY" = 1 ] || die "uncommitted changes in the repo (commit them, or --allow-dirty for a test)"
    NAME="$NAME-dirty"
fi
COMMIT="$(git -C "$REPO" rev-parse --short HEAD)"

# --- clean build (the patch stack is applied and checked by build-vita.sh)
rm -rf "$OUT"
OUT="$OUT" DESKTOP="$DESKTOP" bash "$REPO/tools/build-vita.sh" gh1
[ -f "$OUT/ghvita.vpk" ] || die "no VPK built"

DIST="$REPO/dist/$NAME"
rm -rf "$DIST"
mkdir -p "$DIST"
cp "$OUT/ghvita.vpk" "$DIST/$NAME.vpk"
cp "$NOTES" "$DIST/RELEASE_NOTES.md"

# --- source archive
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
SRC="$STAGE/$NAME-source"
mkdir -p "$SRC"
if [ "$DIRTY" = 1 ]; then  # the working files, as built
    git -C "$REPO" ls-files -z --cached --others --exclude-standard | (cd "$REPO" && xargs -0 cp --parents -t "$SRC" 2>/dev/null || true)
else
    git -C "$REPO" archive HEAD | tar -x -C "$SRC"
fi
# Upstream as built: the pinned commit's engine, core and licenses, with our patches applied.
mkdir -p "$SRC/upstream"
git -C "$UP" archive "$PIN" -- gd-game-01 gd-engine-core LICENSE LICENSE-ADDITIONAL-TERMS.md README.md | tar -x -C "$SRC/upstream"
for p in "$REPO"/games/gh1/patches/[0-9][0-9][0-9][0-9]-*.patch; do
    (cd "$SRC/upstream" && git apply -p1 "$p") || die "patch $(basename "$p") does not apply to the archive"
done
cat > "$SRC/upstream/SOURCE-RELEASE.txt" <<EOF
prj-gd-engine (https://github.com/mbracali/prj-gd-engine) at $PIN:
gd-game-01, gd-engine-core and the licenses only, with every patch in ../games/gh1/patches/
already applied (the files this release was built from). tools/apply-patches.sh
sees this file and leaves the tree as it is.
EOF
# The SPIR-V headers the Vita build takes from the desktop build (games/gh1/pre-build.sh).
mkdir -p "$SRC/games/gh1/vita/gen"
for h in core_renderer_spirv.h core_post_fx_hdr_spirv.h; do cp "$OUT/gen/$h" "$SRC/games/gh1/vita/gen/"; done
# vitaGL as linked (LGPL-3.0), built by tools/build-vitagl.sh with its flags.
mkdir -p "$SRC/third_party/vitaGL"
git -C "$VITAGL_SRC" archive HEAD -- Makefile source COPYING COPYING.LESSER README.md | tar -x -C "$SRC/third_party/vitaGL"  # no samples
# libopus as linked (BSD-3-Clause): Xiph's release tarball, built by tools/build-opus.sh.
mkdir -p "$SRC/third_party/opus"
OPUS_TARBALL="${OPUS_TARBALL:-/root/build/opus-1.5.2.tar.gz}"
[ -f "$OPUS_TARBALL" ] || die "no $OPUS_TARBALL: run tools/build-opus.sh first"
cp "$OPUS_TARBALL" "$SRC/third_party/opus/"
cat > "$SRC/BUILD-FROM-SOURCE.txt" <<EOF
GH Vita $VERSION, source of the release build (repo commit $COMMIT).
Based on Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine

Needs VitaSDK (tools/setup-vitasdk.sh, Ubuntu or WSL2) and CMake.
  1. vitaGL:  SRC=\$PWD/third_party/vitaGL bash tools/build-vitagl.sh
     (or any vitaGL: the build links /root/build/vitagl/libvitaGL.a when it exists, else the SDK's)
  2. libopus: TARBALL=\$PWD/third_party/opus/opus-1.5.2.tar.gz bash tools/build-opus.sh
     (fixed-point with ARM assembly; without it the build links the SDK's libopus)
  3. game:    DESKTOP=\$PWD/games/gh1/vita bash tools/build-vita.sh gh1
     (the SPIR-V headers are in games/gh1/vita/gen/, so no desktop build is needed)
The VPK is written to /root/build/vita/gh1/ghvita.vpk and build-out/.
Licenses: LICENSE and LICENSE-ADDITIONAL-TERMS.md (GDE, PolyForm Noncommercial 1.0.0 plus terms),
third_party/vitaGL/COPYING.LESSER (LGPL-3.0), libopus: COPYING in its tarball (BSD-3-Clause);
dr_mp3 / dr_wav and minimp4 in games/gh1/vita/third_party (public domain / MIT-0, CC0).
CHANGES.md lists every change to upstream files.
EOF
tar -C "$STAGE" -czf "$DIST/$NAME-source.tar.gz" "$NAME-source"

(cd "$DIST" && sha256sum "$NAME.vpk" "$NAME-source.tar.gz" > SHA256SUMS)
echo "=== $DIST"
ls -la "$DIST"
cat "$DIST/SHA256SUMS"
