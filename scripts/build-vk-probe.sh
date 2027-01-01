#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Build the guest Vulkan device-enumeration probe for the glibc ARM64 rootfs.
# It links to the guest's libvulkan loader; the ICD is selected at run time.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
GUEST_ROOT=${GUEST_ROOT:-$ROOT/../rootfs/armbian/root}
CROSS_CC=${CROSS_CC:-aarch64-linux-gnu-gcc}
OUT=${OUT:-$ROOT/build/artifacts}

die() { echo "build-vk-probe: $*" >&2; exit 1; }
command -v "$CROSS_CC" >/dev/null ||
    die "cross compiler not found: $CROSS_CC"

LIBDIR=$GUEST_ROOT/usr/lib/aarch64-linux-gnu
[ -e "$LIBDIR/libvulkan.so.1" ] ||
    die "missing guest Vulkan loader: $LIBDIR/libvulkan.so.1 (set GUEST_ROOT)"

mkdir -p "$OUT"
"$CROSS_CC" -O2 -Wall -Wextra -o "$OUT/vk_probe" "$ROOT/guest/vk_probe.c" \
    "$LIBDIR/libvulkan.so.1" -Wl,-rpath-link,"$LIBDIR"
sha256sum "$OUT/vk_probe"
