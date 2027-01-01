#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Cross-build the guest DRM/PRIME/syncobj probe for the glibc ARM64 rootfs.
# It uses the kernel UAPI headers directly; the rootfs needs no dev packages.
set -euo pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
KERNEL_UAPI=${KERNEL_UAPI:-$ROOT/../linux-um-arm64/include/uapi}
CROSS_CC=${CROSS_CC:-aarch64-linux-gnu-gcc}
OUT=${OUT:-$ROOT/build/p0-probes}
die() { echo "build-prime-probe: $*" >&2; exit 1; }
command -v "$CROSS_CC" >/dev/null || die "cross compiler not found: $CROSS_CC"
[ -d "$KERNEL_UAPI/drm" ] || die "kernel UAPI headers missing: $KERNEL_UAPI"
mkdir -p "$OUT"
"$CROSS_CC" -O2 -Wall -Wextra -Werror -D__user= -D__EXPORTED_HEADERS__ -I"$KERNEL_UAPI" \
    -o "$OUT/prime_probe" "$ROOT/guest/prime_probe.c"
sha256sum "$OUT/prime_probe"
