#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build the Android host Vulkan extension probe used to check the Venus backend.
set -euo pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
NDK=${NDK:-${ANDROID_NDK_ROOT:-/home/ltg/android/ndk/android-ndk-r30}}
TOOLCHAIN=$NDK/toolchains/llvm/prebuilt/linux-x86_64
OUT=${OUT:-$ROOT/build/artifacts}
die() { echo "build-host-vulkan-probe: $*" >&2; exit 1; }
[ -x "$TOOLCHAIN/bin/clang" ] || die "NDK clang not found; set NDK"
CLANG_RUNTIME=$(find "$TOOLCHAIN/lib/clang" -maxdepth 4 -type d \
    -path '*/lib/linux/aarch64' | sort | tail -n 1)
[ -n "$CLANG_RUNTIME" ] || die "no aarch64 clang runtime"
mkdir -p "$OUT"
"$TOOLCHAIN/bin/clang" --target=aarch64-linux-android29 \
    --sysroot="$TOOLCHAIN/sysroot" -L"$CLANG_RUNTIME" \
    -O2 -Wall -Wextra -Werror -fPIE -pie \
    -o "$OUT/host_vulkan_probe" "$ROOT/host/vulkan_probe.c" -lvulkan
sha256sum "$OUT/host_vulkan_probe"
