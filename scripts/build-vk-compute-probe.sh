#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Build the guest Vulkan compute probe for the glibc ARM64 rootfs.  The
# SPIR-V is embedded from guest/vk_compute_probe.spv.inc; it is linked to the
# guest's libvulkan loader and the ICD is selected at run time.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
GUEST_ROOT=${GUEST_ROOT:-$ROOT/../rootfs/armbian/root}
CROSS_CC=${CROSS_CC:-aarch64-linux-gnu-gcc}
OUT=${OUT:-$ROOT/build/artifacts}

die() { echo "build-vk-compute-probe: $*" >&2; exit 1; }
command -v "$CROSS_CC" >/dev/null ||
    die "cross compiler not found: $CROSS_CC"

LIBDIR=$GUEST_ROOT/usr/lib/aarch64-linux-gnu
[ -e "$LIBDIR/libvulkan.so.1" ] ||
    die "missing guest Vulkan loader: $LIBDIR/libvulkan.so.1 (set GUEST_ROOT)"

mkdir -p "$OUT"
"$CROSS_CC" -O2 -Wall -Wextra -I"$ROOT/guest" \
    -o "$OUT/vk_compute_probe" "$ROOT/guest/vk_compute_probe.c" \
    "$LIBDIR/libvulkan.so.1" -Wl,-rpath-link,"$LIBDIR"
sha256sum "$OUT/vk_compute_probe"
