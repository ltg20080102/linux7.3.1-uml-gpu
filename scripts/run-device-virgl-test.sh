#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Host-side runner for the Android VirGL helper on a rooted ARM64 phone.
# It only uses ADB: pushes the prebuilt helper/library, the VT=n GPU UML
# kernel, the guest GLES probe and the hostfs session scripts; boots the
# device-side test rootfs read-only; pulls the logs; and checks the markers.
#
# The device rootfs image is a test copy (default /data/local/tmp/armbian.ext4).
# This script never pushes or modifies a rootfs image.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
ADB=${ADB:-adb}
SERIAL=${ANDROID_SERIAL:-}
ART=$ROOT/build/artifacts
KERNEL=${UML_KERNEL:-$ROOT/../build/gpu-artifacts-vtoff/linux-bionic}
DEVICE_DIR=/data/local/tmp/uml-gpu
DEVICE_ROOTFS=/data/local/tmp/armbian.ext4
LOGDIR=$ROOT/build/device-test
TIMEOUT=200
KEEP_BOUND=0

die() { echo "run-device-virgl-test: $*" >&2; exit 1; }

usage() {
    sed -n '2,/^set -euo/p' "$0" | sed 's/^# \{0,1\}//; /^set -euo/d'
}

while [ $# -gt 0 ]; do
    case "$1" in
        --adb) ADB=${2:?}; shift 2 ;;
        --serial) SERIAL=${2:?}; shift 2 ;;
        --kernel) KERNEL=${2:?}; shift 2 ;;
        --rootfs) DEVICE_ROOTFS=${2:?}; shift 2 ;;
        --dir) DEVICE_DIR=${2:?}; shift 2 ;;
        --logdir) LOGDIR=${2:?}; shift 2 ;;
        --timeout) TIMEOUT=${2:?}; shift 2 ;;
        --keep-bound) KEEP_BOUND=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (try --help)" ;;
    esac
done

ADB_ARGS=()
if [ -n "$SERIAL" ]; then
    ADB_ARGS=(-s "$SERIAL")
fi
adb() { "$ADB" "${ADB_ARGS[@]}" "$@"; }

command -v "$ADB" >/dev/null || die "ADB not found: $ADB"
for file in "$ART/gpu_device" "$ART/libvirglrenderer.so" "$ART/gles_probe" \
    "$KERNEL"; do
    [ -f "$file" ] ||
        die "missing $file (run scripts/build-android.sh and scripts/build-gles-probe.sh)"
done
command -v sha256sum >/dev/null || die "sha256sum is required"

adb get-state >/dev/null 2>&1 || die "ADB device is not available"
uid=$(adb shell id -u | tr -d '\r')
[ "$uid" = 0 ] ||
    die "adb shell is uid $uid; this test expects a rooted device (adb root / KernelSU)"
adb shell "[ -f '$DEVICE_ROOTFS' ]" ||
    die "missing device rootfs: $DEVICE_ROOTFS"

mkdir -p "$LOGDIR"
rm -f "$LOGDIR"/*.log "$LOGDIR"/*.txt "$LOGDIR"/*.out

{
    echo "tested_utc=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "device_dir=$DEVICE_DIR"
    echo "device_rootfs=$DEVICE_ROOTFS"
    echo "kernel=$KERNEL"
    sha256sum "$KERNEL"
    sha256sum "$ART/gpu_device" "$ART/libvirglrenderer.so" "$ART/gles_probe"
} > "$LOGDIR/inputs.txt"
[ -f "$ART/MANIFEST.txt" ] && cp "$ART/MANIFEST.txt" "$LOGDIR/artifacts-MANIFEST.txt"
adb shell 'getprop ro.product.model; getprop ro.build.version.release; getprop ro.build.version.sdk' \
    | tr -d '\r' > "$LOGDIR/device-info.txt" 2>/dev/null || true

adb shell "mkdir -p '$DEVICE_DIR/session' '$DEVICE_DIR/virgl-test' '$DEVICE_DIR/uml'" \
    >/dev/null
adb shell "chmod 777 '$DEVICE_DIR' '$DEVICE_DIR/session' '$DEVICE_DIR/virgl-test'" \
    >/dev/null

push_verified() {
    local local_file=$1 remote=$2 mode=$3
    adb push "$local_file" "$remote" >/dev/null
    adb shell "chmod '$mode' '$remote'" >/dev/null
    local h_local h_remote
    h_local=$(sha256sum "$local_file" | awk '{print $1}')
    h_remote=$(adb shell "sha256sum '$remote'" | tr -d '\r' | awk '{print $1}')
    [ "$h_local" = "$h_remote" ] ||
        die "hash mismatch after push: $remote ($h_local != $h_remote)"
    echo "pushed $remote sha256=$h_local"
}

push_verified "$KERNEL" "$DEVICE_DIR/linux-bionic" 755
push_verified "$ART/gpu_device" "$DEVICE_DIR/virgl-test/gpu_device" 755
push_verified "$ART/libvirglrenderer.so" "$DEVICE_DIR/virgl-test/libvirglrenderer.so" 644
push_verified "$ART/gles_probe" "$DEVICE_DIR/session/gles_probe" 755
push_verified "$ROOT/scripts/device/session-init.sh" "$DEVICE_DIR/session/init.sh" 755
push_verified "$ROOT/scripts/device/run-gpu.sh" "$DEVICE_DIR/run-gpu.sh" 755

adb shell "rm -f '$DEVICE_DIR/session/session.log' '$DEVICE_DIR/session/gles.out' \
    '$DEVICE_DIR/session/dmesg.txt' '$DEVICE_DIR/session/dmesg-key.txt' \
    '$DEVICE_DIR/boot-gpu.out' '$DEVICE_DIR/virgl-test/helper.log'" >/dev/null

extra_env=
if [ "$KEEP_BOUND" = 1 ]; then
    extra_env="UMLGPU_EXTRA_ARGS='uml_gpu_keep_bound=1'"
    echo "keep-bound mode: guest will not unbind virtio-gpu before poweroff;"
    echo "the 7.3.1 DRM double-unregister panic is expected at shutdown."
fi

echo "=== device run ==="
adb shell "UMLGPU_ROOTFS='$DEVICE_ROOTFS' UMLGPU_KERNEL='$DEVICE_DIR/linux-bionic' \
    UMLGPU_TIMEOUT='$TIMEOUT' $extra_env '$DEVICE_DIR/run-gpu.sh'" 2>&1 |
    tee "$LOGDIR/runner.log" || true

pull_file() {
    local remote=$1 local=$2
    adb exec-out cat "$remote" > "$local" 2>/dev/null ||
        adb shell "cat '$remote'" > "$local" 2>/dev/null || true
    if [ -f "$local" ]; then
        tr -d '\r' < "$local" > "$local.tmp"
        mv "$local.tmp" "$local"
    fi
}

pull_file "$DEVICE_DIR/boot-gpu.out" "$LOGDIR/boot-gpu.out"
pull_file "$DEVICE_DIR/virgl-test/helper.log" "$LOGDIR/helper.log"
pull_file "$DEVICE_DIR/session/session.log" "$LOGDIR/session.log"
pull_file "$DEVICE_DIR/session/gles.out" "$LOGDIR/gles.out"
pull_file "$DEVICE_DIR/session/dmesg-key.txt" "$LOGDIR/dmesg-key.txt"
pull_file "$DEVICE_DIR/session/dmesg.txt" "$LOGDIR/dmesg.txt"

failures=0
pass() { echo "PASS: $*"; }
fail() { echo "FAIL: $*"; failures=$((failures + 1)); }

need() {
    local file=$1 pattern=$2 label=$3
    if [ -f "$file" ] && grep -qF -- "$pattern" "$file"; then
        pass "$label"
    else
        fail "$label (missing '$pattern' in $(basename "$file"))"
    fi
}
forbid() {
    local file=$1 pattern=$2 label=$3
    if [ ! -f "$file" ] || grep -Eq -- "$pattern" "$file"; then
        fail "$label (found /$pattern/ in $(basename "$file"))"
    else
        pass "$label"
    fi
}

echo
echo "=== checks ==="
need "$LOGDIR/helper.log" "GPU ready" "host helper reached GPU ready"
need "$LOGDIR/runner.log" "HELPER_STILL_RUNNING=0" "helper exited after UML disconnected"
need "$LOGDIR/boot-gpu.out" "Registering device virtio-uml.0 id=16" \
    "UML registered virtio device id 16"
need "$LOGDIR/boot-gpu.out" "[drm] Initialized virtio_gpu" \
    "guest virtio_gpu DRM initialized"
need "$LOGDIR/boot-gpu.out" "[drm] features: +virgl" \
    "guest virtio-gpu advertises +virgl"
need "$LOGDIR/boot-gpu.out" "Initialized stdio console driver" \
    "guest stdio console initialized"
need "$LOGDIR/boot-gpu.out" "Console initialized on /dev/tty0" \
    "guest console initialized on /dev/tty0"
need "$LOGDIR/boot-gpu.out" "smp: Brought up 1 node, 4 CPUs" \
    "guest brought up 4 CPUs"
need "$LOGDIR/boot-gpu.out" "UMARM_BOOT_OK" "guest session completed"
need "$LOGDIR/boot-gpu.out" "ro with ordered data mode" \
    "guest rootfs mounted read-only"
need "$LOGDIR/session.log" "DRM_CARD0_NODE=1" "guest /dev/dri/card0 exists"
need "$LOGDIR/session.log" "DRM_RENDERD128_NODE=1" "guest /dev/dri/renderD128 exists"
need "$LOGDIR/session.log" "GUEST_CPUS=4" "guest nproc reports 4"
need "$LOGDIR/session.log" "GUEST_VIRGL_PROBE_OK=1" "guest VirGL probe passed"
need "$LOGDIR/gles.out" "GL_RENDERER=virgl (Adreno (TM) 840)" \
    "GL_RENDERER reports virgl on Adreno 840"
need "$LOGDIR/gles.out" "GL_RENDERER_IS_VIRGL=1" "renderer is VirGL"
need "$LOGDIR/gles.out" "GLES_PROBE_OK=1" "GLES draw and pixel readback passed"
need "$LOGDIR/gles.out" "PIXEL_CENTER_RGBA=255,0,0,255" "centre pixel is red"
need "$LOGDIR/gles.out" "PIXEL_CORNER_RGBA=0,0,255,255" "corner pixel is blue"

if [ "$KEEP_BOUND" = 1 ]; then
    need "$LOGDIR/boot-gpu.out" "Kernel panic - not syncing" \
        "expected poweroff panic reproduced (--keep-bound)"
    need "$LOGDIR/session.log" "UNBIND_VIRTIO_GPU=skipped" \
        "guest skipped the unbind workaround"
else
    forbid "$LOGDIR/boot-gpu.out" "Kernel panic|BUG:|Oops" \
        "guest log has no panic/BUG/Oops"
    need "$LOGDIR/runner.log" "UML_EXIT=0" "UML exited cleanly"
    need "$LOGDIR/session.log" "UNBIND_VIRTIO_GPU=1" \
        "guest unbound virtio-gpu before poweroff"
fi

left=$(adb shell 'ps -A 2>/dev/null | grep gpu_device | grep -v grep || true' |
    tr -d '\r')
if [ -n "$left" ]; then
    fail "leftover gpu_device process on device"
    echo "$left" > "$LOGDIR/leftover-gpu_device.txt"
else
    pass "no leftover gpu_device process"
fi

echo
echo "logs: $LOGDIR"
if [ "$failures" -eq 0 ]; then
    echo "RESULT=PASS"
    exit 0
fi
echo "RESULT=FAIL failures=$failures"
exit 1
