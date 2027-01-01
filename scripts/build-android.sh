#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Build the headless Android virglrenderer + gpu_device helper with the NDK.
# Outputs (git-ignored):
#   build/artifacts/gpu_device
#   build/artifacts/libvirglrenderer.so
#   build/artifacts/include/...
#   build/artifacts/licenses/...
#   build/artifacts/MANIFEST.txt
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
# shellcheck source=versions.env
source "$ROOT/scripts/versions.env"

WORK=${WORK:-$ROOT/build}
ART=$WORK/artifacts
TOOLS=$WORK/tools
UPSTREAM=$WORK/upstream
DOWNLOADS=$WORK/downloads
BUILD=$WORK/build
HELPER_SRC=$BUILD/uml-android
JOBS=${JOBS:-4}

die() { echo "build-android: $*" >&2; exit 1; }

if [ "${SKIP_FETCH:-0}" = 1 ]; then
    [ -d "$UPSTREAM/uml-android/.git" ] && [ -d "$UPSTREAM/virglrenderer/.git" ] ||
        die "SKIP_FETCH=1 but the pinned sources are not present"
    [ -d "$TOOLS/meson/mesonbuild" ] ||
        die "SKIP_FETCH=1 but Meson is not unpacked"
else
    WORK="$WORK" "$ROOT/scripts/fetch-deps.sh"
fi

NDK=${NDK:-${ANDROID_NDK_ROOT:-/home/ltg/android/ndk/android-ndk-r30}}
TOOLCHAIN=$NDK/toolchains/llvm/prebuilt/linux-x86_64
command -v "$TOOLCHAIN/bin/clang" >/dev/null ||
    die "no clang in $TOOLCHAIN/bin; set NDK=/path/to/android-ndk-r30"
command -v ninja >/dev/null || die "ninja is required"
command -v patch >/dev/null || die "patch is required"

CLANG_RUNTIME=$(find "$TOOLCHAIN/lib/clang" -maxdepth 4 -type d \
    -path '*/lib/linux/aarch64' | sort | tail -n 1)
[ -n "$CLANG_RUNTIME" ] || die "no aarch64 clang runtime found under $TOOLCHAIN/lib/clang"

mkdir -p "$BUILD" "$ART/include" "$ART/licenses"
rm -rf "$BUILD/virgl-src" "$BUILD/virgl-build"
mkdir -p "$BUILD/virgl-src"

git -C "$UPSTREAM/virglrenderer" archive "$VIRGLRENDERER_COMMIT" |
    tar -x -C "$BUILD/virgl-src"
mkdir -p "$BUILD/virgl-src/subprojects/libepoxy"
tar -xzf "$DOWNLOADS/libepoxy-$LIBEPOXY_VERSION.tar.gz" --strip-components=1 \
    -C "$BUILD/virgl-src/subprojects/libepoxy"
patch --batch --forward -d "$BUILD/virgl-src" -p1 \
    < "$ROOT/patches/virglrenderer-android-egl.patch"

cat > "$BUILD/android.cross" <<EOF
[binaries]
c = ['clang', '--target=aarch64-linux-android${ANDROID_API}', '--sysroot=$TOOLCHAIN/sysroot',
     '--start-no-unused-arguments', '-L$CLANG_RUNTIME', '--end-no-unused-arguments']
ar = 'llvm-ar'
strip = 'llvm-strip'
pkg-config = 'false'
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
EOF

(
    export PATH="$TOOLCHAIN/bin:$PATH"
    export PYTHONPATH="$TOOLS/meson${PYTHONPATH:+:$PYTHONPATH}"
    export TMPDIR=${TMPDIR:-/tmp}
    if ! python3 -m mesonbuild.mesonmain setup \
        "$BUILD/virgl-build" "$BUILD/virgl-src" --cross-file "$BUILD/android.cross" \
        -Dplatforms=egl -Dvenus=true -Dvulkan-dload=true \
        -Dbuildtype=release -Dcheck-gl-errors=false \
        -Dc_link_args=-Wl,-z,max-page-size=16384 >"$BUILD/meson-setup.log" 2>&1; then
        tail -40 "$BUILD/meson-setup.log" >&2
        exit 1
    fi
    if ! ninja -C "$BUILD/virgl-build" -j"$JOBS" \
        src/libvirglrenderer.so server/virgl_render_server \
        >"$BUILD/ninja.log" 2>&1; then
        tail -60 "$BUILD/ninja.log" >&2
        exit 1
    fi
)

export PATH="$TOOLCHAIN/bin:$PATH"
llvm-strip --strip-unneeded -o "$ART/libvirglrenderer.so" \
    "$BUILD/virgl-build/src/libvirglrenderer.so"
llvm-strip --strip-unneeded -o "$ART/virgl_render_server" \
    "$BUILD/virgl-build/server/virgl_render_server"
cp "$BUILD/virgl-src/src/virglrenderer.h" \
    "$BUILD/virgl-build/src/virgl-version.h" "$ART/include/"

rm -rf "$HELPER_SRC"
mkdir -p "$HELPER_SRC/android"
cp "$UPSTREAM/uml-android/android/gpu_device.c" \
    "$UPSTREAM/uml-android/android/virgl.h" \
    "$UPSTREAM/uml-android/android/uml_mailbox.h" "$HELPER_SRC/android/"
patch --batch --forward -d "$HELPER_SRC" -p1 \
    < "$ROOT/patches/uml-android-venus.patch"
patch --batch --forward -d "$HELPER_SRC" -p1 \
    < "$ROOT/patches/uml-android-host-visible.patch"
patch --batch --forward -d "$HELPER_SRC" -p1 \
    < "$ROOT/patches/uml-android-virtual-screen.patch"

clang --target="aarch64-linux-android${ANDROID_API}" \
    --sysroot="$TOOLCHAIN/sysroot" -L"$CLANG_RUNTIME" \
    -fPIE -pie -O2 -Wall -Wextra -Werror -Wl,-z,max-page-size=16384 \
    -I"$ART/include" "$HELPER_SRC/android/gpu_device.c" \
    -o "$ART/gpu_device"

cp "$BUILD/virgl-src/COPYING" "$ART/licenses/COPYING-virglrenderer"
cp "$BUILD/virgl-src/subprojects/libepoxy/COPYING" "$ART/licenses/COPYING-libepoxy"

{
    echo "built_utc=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "ndk=$NDK"
    echo "ndk_clang=$("$TOOLCHAIN/bin/clang" --version | head -n 1)"
    echo "android_api=$ANDROID_API"
    echo "uml_android_commit=$UML_ANDROID_COMMIT"
    echo "virglrenderer_commit=$VIRGLRENDERER_COMMIT"
    echo "virglrenderer_version=$VIRGLRENDERER_VERSION"
    echo "virglrenderer_venus=true"
    echo "virglrenderer_vulkan_dload=true"
    echo "virglrenderer_render_server=virgl_render_server"
    echo "virgl_patch=patches/virglrenderer-android-egl.patch"
    echo "virgl_patch_sha256=$UML_ANDROID_VIRGL_PATCH_SHA256"
    echo "helper_patch=patches/uml-android-venus.patch"
    echo "helper_patch_sha256=$UML_ANDROID_HELPER_PATCH_SHA256"
    echo "host_visible_patch=patches/uml-android-host-visible.patch"
    echo "host_visible_patch_sha256=$UML_ANDROID_HOST_VISIBLE_PATCH_SHA256"
    echo "virtual_screen_patch=patches/uml-android-virtual-screen.patch"
    echo "virtual_screen_patch_sha256=$UML_ANDROID_VIRTUAL_SCREEN_PATCH_SHA256"
    echo "libepoxy_version=$LIBEPOXY_VERSION"
    echo "meson_version=$MESON_VERSION"
    echo "meson_url=$MESON_URL"
    echo "meson_sha256=$MESON_SHA256"
    echo "helper_arguments=headless: gpu_device LIBRARY SOCKET; UML_GPU_VENUS=1 enables Venus; UML_GPU_HOST_VISIBLE=1 adds the host-visible shared memory region; UML_GPU_VIRTUAL_SCREEN=1 creates a virtual scanout; 5-argument app screen remains supported"
    echo "helper_host_visible=UML_GPU_HOST_VISIBLE=1, UML_GPU_HOST_VISIBLE_MB (default 1024)"
    echo "helper_virtual_screen=UML_GPU_VIRTUAL_SCREEN=1 (3-argument mode), UML_GPU_SCREEN_DUMP=<path> writes P6 PPM"
    echo "virglrenderer_platforms=egl"
    echo "helper_runtime_env=UML_GPU_VENUS, RENDER_SERVER_EXEC_PATH, UML_GPU_HOST_VISIBLE, UML_GPU_HOST_VISIBLE_MB, UML_GPU_VIRTUAL_SCREEN, UML_GPU_SCREEN_DUMP"
    echo "files:"
    (cd "$ART" && sha256sum gpu_device libvirglrenderer.so virgl_render_server)
} > "$ART/MANIFEST.txt"
(cd "$ART" && sha256sum gpu_device libvirglrenderer.so virgl_render_server > SHA256SUMS)

echo "built:"
sed 's/^/  /' "$ART/SHA256SUMS"
echo "manifest: $ART/MANIFEST.txt"
