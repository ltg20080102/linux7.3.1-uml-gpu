#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Fetch the pinned upstream sources and build tools used by build-android.sh.
# Nothing is installed system-wide: git/curl fetch into build/ and the Meson
# wheel is unpacked and run with PYTHONPATH, so no pip, venv or apt is needed.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
# shellcheck source=versions.env
source "$ROOT/scripts/versions.env"

WORK=${WORK:-$ROOT/build}
DOWNLOADS=${DOWNLOADS:-$WORK/downloads}
UPSTREAM=${UPSTREAM:-$WORK/upstream}
TOOLS=${TOOLS:-$WORK/tools}

die() { echo "fetch-deps: $*" >&2; exit 1; }

command -v git >/dev/null || die "git is required"
command -v curl >/dev/null || die "curl is required"
command -v python3 >/dev/null || die "python3 is required"

mkdir -p "$DOWNLOADS" "$UPSTREAM" "$TOOLS"

sha256_check() {
    local expected=$1 path=$2
    local actual
    actual=$(sha256sum "$path" | awk '{print $1}')
    [ "$actual" = "$expected" ] ||
        die "sha256 mismatch for $path: expected $expected, got $actual"
    echo "verified $path sha256=$actual"
}

fetch_file() {
    local name=$1 expected=$2 url=$3
    local path=$DOWNLOADS/$name
    if [ ! -f "$path" ] || ! printf '%s  %s\n' "$expected" "$path" |
        sha256sum -c --status 2>/dev/null; then
        echo "fetching $url"
        curl -fsSL --retry 3 --max-time 300 -o "$path.part" "$url"
        printf '%s  %s\n' "$expected" "$path.part" | sha256sum -c -
        mv -f "$path.part" "$path"
    fi
    sha256_check "$expected" "$path"
}

fetch_commit() {
    local name=$1 url=$2 commit=$3
    local dir=$UPSTREAM/$name
    if [ ! -d "$dir/.git" ]; then
        mkdir -p "$dir"
        git init -q "$dir"
        git -C "$dir" remote add origin "$url"
    fi
    if ! git -C "$dir" cat-file -e "$commit^{commit}" 2>/dev/null; then
        echo "fetching $url @ $commit"
        git -C "$dir" fetch -q --depth 1 origin "$commit" ||
            git -C "$dir" fetch -q origin
    fi
    git -C "$dir" -c advice.detachedHead=false checkout -q --detach "$commit"
    local got
    got=$(git -C "$dir" rev-parse HEAD)
    [ "$got" = "$commit" ] ||
        die "$name is at $got, expected $commit"
    echo "verified $name commit=$got"
}

fetch_commit uml-android "$UML_ANDROID_REPOSITORY" "$UML_ANDROID_COMMIT"
sha256_check "$UML_ANDROID_GPU_DEVICE_SHA256" \
    "$UPSTREAM/uml-android/android/gpu_device.c"
sha256_check "$UML_ANDROID_VIRGL_H_SHA256" \
    "$UPSTREAM/uml-android/android/virgl.h"
sha256_check "$UML_ANDROID_MAILBOX_H_SHA256" \
    "$UPSTREAM/uml-android/android/uml_mailbox.h"
sha256_check "$UML_ANDROID_VIRGL_PATCH_SHA256" \
    "$UPSTREAM/uml-android/android/virgl.patch"
sha256_check "$UML_ANDROID_VIRGL_PATCH_SHA256" \
    "$ROOT/patches/virglrenderer-android-egl.patch"
sha256_check "$UML_ANDROID_HELPER_PATCH_SHA256" \
    "$ROOT/patches/uml-android-venus.patch"
sha256_check "$UML_ANDROID_HOST_VISIBLE_PATCH_SHA256" \
    "$ROOT/patches/uml-android-host-visible.patch"
sha256_check "$UML_ANDROID_VIRTUAL_SCREEN_PATCH_SHA256" \
    "$ROOT/patches/uml-android-virtual-screen.patch"

fetch_commit virglrenderer "$VIRGLRENDERER_REPOSITORY" "$VIRGLRENDERER_COMMIT"

fetch_file "libepoxy-$LIBEPOXY_VERSION.tar.gz" "$LIBEPOXY_SHA256" "$LIBEPOXY_URL"
fetch_file "meson-$MESON_VERSION-py3-none-any.whl" "$MESON_SHA256" "$MESON_URL"

rm -rf "$TOOLS/meson"
mkdir -p "$TOOLS/meson"
python3 -m zipfile -e \
    "$DOWNLOADS/meson-$MESON_VERSION-py3-none-any.whl" "$TOOLS/meson"
PYTHONPATH="$TOOLS/meson" python3 -m mesonbuild.mesonmain --version

echo "dependencies ready in $WORK"
