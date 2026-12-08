#!/usr/bin/env bash
# Builds our own libopus for the Vita: fixed-point, with libopus's ARM
# assembly and NEON intrinsics. Output: $OUT/lib/libopus.a + $OUT/include/opus/.
# tools/build-vita.sh links it when it exists (else the SDK's libopus.a).
#
# Why: vdpm's libopus is the floating-point build. Clone Hero songs are mostly
# Opus, and the float decoder took ~76 ms per second of audio on the Vita's
# A9 (~7.5% of a core on the audio thread). libopus's ARMv7 optimizations
# (EDSP / NEON assembly, NEON intrinsics) are for its fixed-point build.
# opusfile (vdpm) is unchanged: it calls the same API.
#
# Source: Xiph's release tarball, checked against Xiph's SHA256SUMS.txt.
# License: BSD-3-Clause (COPYING in the tarball); the source release ships
# the tarball (tools/release-vita.sh).
#
# Usage (from PowerShell):
#   wsl -d Ubuntu -u root -- bash /mnt/d/Personal/guitar-hero-vita/tools/build-opus.sh
set -euo pipefail

export VITASDK="${VITASDK:-/usr/local/vitasdk}"
export PATH="$VITASDK/bin:$PATH"
VERSION=1.5.2
SHA256=65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1
TARBALL="${TARBALL:-/root/build/opus-$VERSION.tar.gz}"
SRC="/root/build/opus-$VERSION"
OUT="${OUT:-/root/build/opus-fixed}"

[ -f "$TARBALL" ] || curl -sfL "https://downloads.xiph.org/releases/opus/opus-$VERSION.tar.gz" -o "$TARBALL"
echo "$SHA256  $TARBALL" | sha256sum -c --quiet
rm -rf "$SRC" "$OUT"
tar -xzf "$TARBALL" -C "$(dirname "$SRC")"
cd "$SRC"
# No runtime CPU detection on the Vita (it has no /proc/cpuinfo): NEON is
# always there, so it is presumed (-mfpu=neon is the toolchain default).
./configure --host=arm-vita-eabi --prefix="$OUT" --enable-static --disable-shared     --enable-fixed-point --disable-rtcd --disable-doc --disable-extra-programs     CFLAGS="-O2 -ffunction-sections -fdata-sections" >/tmp/opus-configure.log
grep -E "Fixed point|Intrinsics|Assembly|Run-time CPU" /tmp/opus-configure.log | sed 's/^/  /' || true
make -j"$(nproc)" >/tmp/opus-make.log
make install >/dev/null
# The one assembly object carries a .note.GNU-stack section (arm2gnu.pl adds
# it), no other object of the build does (the Vita's GCC emits none): one
# note makes ld check every object for it and warn about the toolchain's
# crtn.o. Taken out, the link is as with the SDK's libopus.
(cd "$SRC" && arm-vita-eabi-ar x "$OUT/lib/libopus.a" celt_pitch_xcorr_arm-gnu.o &&
    arm-vita-eabi-objcopy --remove-section .note.GNU-stack celt_pitch_xcorr_arm-gnu.o &&
    arm-vita-eabi-ar r "$OUT/lib/libopus.a" celt_pitch_xcorr_arm-gnu.o)
ls -la "$OUT/lib/libopus.a"
