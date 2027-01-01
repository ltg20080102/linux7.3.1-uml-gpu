#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Build the guest EGL/GLES2 probe for the glibc ARM64 rootfs.  This is a test
# program, not part of the host helper; it is linked dynamically against the
# guest's Mesa libEGL/libGLESv2 and the host's aarch64 cross compiler.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
GUEST_ROOT=${GUEST_ROOT:-$ROOT/../rootfs/armbian/root}
CROSS_CC=${CROSS_CC:-aarch64-linux-gnu-gcc}
OUT=${OUT:-$ROOT/build/artifacts}

die() { echo "build-gles-probe: $*" >&2; exit 1; }
command -v "$CROSS_CC" >/dev/null ||
    die "cross compiler not found: $CROSS_CC"

LIBDIR=$GUEST_ROOT/usr/lib/aarch64-linux-gnu
for f in libEGL.so.1 libGLESv2.so.2; do
    [ -e "$LIBDIR/$f" ] || die "missing guest library: $LIBDIR/$f (set GUEST_ROOT)"
done

mkdir -p "$OUT"
"$CROSS_CC" -O2 -Wall -Wextra -DEGL_NO_X11 \
    -o "$OUT/gles_probe" "$ROOT/guest/gles_probe.c" \
    "$LIBDIR/libEGL.so.1" "$LIBDIR/libGLESv2.so.2" \
    -Wl,-rpath-link,"$LIBDIR"
sha256sum "$OUT/gles_probe"
