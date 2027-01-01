#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Host-side runner for the Android VirGL/Venus helper on a rooted ARM64 phone.
# It only uses ADB: pushes the prebuilt helper/library (and, with --venus, the
# render server and guest Vulkan probe), the VT=n GPU UML kernel, the guest
# probes and the hostfs session scripts; boots the device-side test rootfs
# read-only; pulls the logs; and checks the markers.
#
# Options:
#   --venus          start the helper with UML_GPU_VENUS=1 and check guest
#                    Vulkan.  A guest that reports the missing host-visible
#                    kernel parameter yields RESULT=BLOCKED (exit 2).
#   --host-visible   additionally start with UML_GPU_HOST_VISIBLE=1 (implies
#                    --venus), push vk_compute_probe and require a guest
#                    host-visible blob compute result.  No longer BLOCKED.
#   --host-visible-mb MB  host-visible region size (default 1024).
#   --udmabuf-test   pass UML_GPU_UDMABUF_TEST=1 to the helper diagnostic.
#   --vkcube         run the rootfs /usr/bin/vkcube after the Vulkan probes;
#                    defaults to --wsi display (VK_KHR_display).  The rootfs
#                    must already ship vulkan-tools; nothing is installed.
#   --vkcube-wsi WSI  vkcube --wsi value (display, wayland, xcb, xlib).
#   --xvfb BIN       push a local Xvfb binary into the guest session directory;
#                    for --vkcube-wsi xcb/xlib the guest starts it on :99.
#   --virtual-screen 3-argument helper mode creates its own 480x800 scanout
#                    mailbox (UML_GPU_VIRTUAL_SCREEN=1); required for --gui.
#   --screen-dump PATH  helper writes each shown frame as a PPM to PATH
#                    (UML_GPU_SCREEN_DUMP); pulled back to the log directory.
#   --gui            run the KMS/Xorg/LightDM/XFCE path in the guest session
#                    (needs --host-visible --virtual-screen and a VT=y kernel).
#                    The host helper dumps the scanout frame as a PPM.
#   --prime-probe    push and run the guest DRM/PRIME/syncobj probe
#                    (default binary: build/p0-probes/prime_probe).  The
#                    probe result is diagnostic and does not change the
#                    existing checks.
#   --prime-probe-bin PATH  guest prime_probe binary to push.
#   --gui-vkcube     run vkcube --wsi xcb inside the real Xorg/XFCE session
#                    (implies --gui).  The default WSI is xcb.
#   --gui-vkcube-wsi WSI  real-Xorg vkcube WSI (xcb, xlib, ...); implies
#                    --gui and --gui-vkcube.
#   --keep-bound     skip the guest unbind shutdown workaround (panic test).
#
# The device rootfs image is a test copy (default /data/local/tmp/armbian.ext4).
# This script never pushes or modifies a rootfs image.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
ADB=${ADB:-adb}
SERIAL=${ANDROID_SERIAL:-}
ART=${ART:-$ROOT/build/artifacts}
KERNEL=${UML_KERNEL:-$ROOT/../build/gpu-artifacts-vtoff/linux-bionic}
DEVICE_DIR=/data/local/tmp/uml-gpu
DEVICE_ROOTFS=/data/local/tmp/armbian.ext4
LOGDIR=$ROOT/build/device-test
TIMEOUT=200
KEEP_BOUND=0
VENUS=0
UDMABUF_TEST=0
HOST_VISIBLE=0
HOST_VISIBLE_MB=${HOST_VISIBLE_MB:-1024}
VKCUBE_WSI=
XVFB_BIN=
VIRTUAL_SCREEN=0
SCREEN_DUMP=
GUI=0
PRIME_PROBE=0
PRIME_PROBE_BIN=${PRIME_PROBE_BIN:-$ROOT/build/p0-probes/prime_probe}
GUI_VKCUBE=0
GUI_VKCUBE_WSI=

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
        --venus) VENUS=1; shift ;;
        --host-visible) HOST_VISIBLE=1; shift ;;
        --host-visible-mb) HOST_VISIBLE_MB=${2:?}; shift 2 ;;
        --udmabuf-test) UDMABUF_TEST=1; shift ;;
        --vkcube) VKCUBE_WSI=${VKCUBE_WSI:-display}; shift ;;
        --vkcube-wsi) VKCUBE_WSI=${2:?}; shift 2 ;;
        --xvfb) XVFB_BIN=${2:?}; shift 2 ;;
        --virtual-screen) VIRTUAL_SCREEN=1; shift ;;
        --screen-dump) SCREEN_DUMP=${2:?}; shift 2 ;;
        --gui) GUI=1; shift ;;
        --prime-probe) PRIME_PROBE=1; shift ;;
        --prime-probe-bin) PRIME_PROBE_BIN=${2:?}; shift 2 ;;
        --gui-vkcube) GUI_VKCUBE=1; GUI_VKCUBE_WSI=${GUI_VKCUBE_WSI:-xcb}; shift ;;
        --gui-vkcube-wsi) GUI_VKCUBE=1; GUI_VKCUBE_WSI=${2:?}; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (try --help)" ;;
    esac
done
if [ "$HOST_VISIBLE" = 1 ]; then
    VENUS=1
fi
if [ "$GUI_VKCUBE" = 1 ]; then
    [ -n "$GUI_VKCUBE_WSI" ] || GUI_VKCUBE_WSI=xcb
    GUI=1
fi
if [ "$GUI" = 1 ]; then
    HOST_VISIBLE=1
    VENUS=1
    VIRTUAL_SCREEN=1
    [ -n "$SCREEN_DUMP" ] || SCREEN_DUMP="$DEVICE_DIR/screen.ppm"
fi

ADB_ARGS=()
if [ -n "$SERIAL" ]; then
    ADB_ARGS=(-s "$SERIAL")
fi
adb() { "$ADB" "${ADB_ARGS[@]}" "$@"; }

command -v "$ADB" >/dev/null || die "ADB not found: $ADB"
extra_artifacts=()
if [ "$VENUS" = 1 ]; then
    extra_artifacts=("$ART/vk_probe" "$ART/virgl_render_server")
fi
if [ "$HOST_VISIBLE" = 1 ]; then
    extra_artifacts+=("$ART/vk_compute_probe")
fi
if [ -n "$XVFB_BIN" ]; then
    [ -f "$XVFB_BIN" ] || die "missing Xvfb binary: $XVFB_BIN"
fi
if [ "$PRIME_PROBE" = 1 ]; then
    [ -f "$PRIME_PROBE_BIN" ] ||
        die "missing prime probe binary: $PRIME_PROBE_BIN (run scripts/build-prime-probe.sh)"
fi
for file in "$ART/gpu_device" "$ART/libvirglrenderer.so" "$ART/gles_probe" \
    "$KERNEL" "${extra_artifacts[@]}"; do
    [ -f "$file" ] ||
        die "missing $file (run scripts/build-android.sh, build-gles-probe.sh and build-vk-probe.sh)"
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
    [ -f "$ART/vk_probe" ] && sha256sum "$ART/vk_probe"
    [ -f "$ART/virgl_render_server" ] && sha256sum "$ART/virgl_render_server"
    [ -f "$ART/vk_compute_probe" ] && sha256sum "$ART/vk_compute_probe"
    if [ "$PRIME_PROBE" = 1 ]; then sha256sum "$PRIME_PROBE_BIN"; fi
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
if [ -n "$XVFB_BIN" ]; then
    push_verified "$XVFB_BIN" "$DEVICE_DIR/session/Xvfb" 755
fi
if [ "$VENUS" = 1 ]; then
    push_verified "$ART/vk_probe" "$DEVICE_DIR/session/vk_probe" 755
    push_verified "$ART/virgl_render_server" \
        "$DEVICE_DIR/virgl-test/virgl_render_server" 755
fi
if [ "$HOST_VISIBLE" = 1 ]; then
    push_verified "$ART/vk_compute_probe" \
        "$DEVICE_DIR/session/vk_compute_probe" 755
fi
if [ "$PRIME_PROBE" = 1 ]; then
    push_verified "$PRIME_PROBE_BIN" "$DEVICE_DIR/session/prime_probe" 755
fi

adb shell "rm -f '$DEVICE_DIR/session/session.log' '$DEVICE_DIR/session/gles.out' \
    '$DEVICE_DIR/session/dmesg.txt' '$DEVICE_DIR/session/dmesg-key.txt' \
    '$DEVICE_DIR/session/vk_probe.out' '$DEVICE_DIR/session/vk_probe.err' \
    '$DEVICE_DIR/session/vulkaninfo.out' '$DEVICE_DIR/session/vulkaninfo.err' \
    '$DEVICE_DIR/session/vk_compute_probe.out' '$DEVICE_DIR/session/vk_compute_probe.err' \
    '$DEVICE_DIR/session/vkcube.out' '$DEVICE_DIR/session/vkcube.err' \
    '$DEVICE_DIR/session/vkcube-help.out' \
    '$DEVICE_DIR/session/prime_probe.out' '$DEVICE_DIR/session/prime_probe.err' \
    '$DEVICE_DIR/session/gui-vkcube.out' '$DEVICE_DIR/session/gui-vkcube.err' \
    '$DEVICE_DIR/session/xvfb.out' \
    '$DEVICE_DIR/session/Xorg.log' '$DEVICE_DIR/session/xorg.out' \
    '$DEVICE_DIR/session/xfce.out' '$DEVICE_DIR/session/lightdm.log' \
    '$DEVICE_DIR/session/lightdm-log.txt' '$DEVICE_DIR/session/lightdm-config' \
    '$DEVICE_DIR/session/xfce-shot.png' '$DEVICE_DIR/session/xfce-shot.err' \
    '$DEVICE_DIR/session/lightdm-x0.log' '$DEVICE_DIR/session/Xorg-ldm.log' \
    '$DEVICE_DIR/session/dbus.out' \
    '$DEVICE_DIR/screen.ppm' '$DEVICE_DIR/screen.ppm.tmp' \
    '$DEVICE_DIR'/screen.ppm.[0-9]* \
    '$DEVICE_DIR/boot-gpu.out' '$DEVICE_DIR/virgl-test/helper.log'" >/dev/null

extra_env="UMLGPU_VENUS='$VENUS'"
if [ "$KEEP_BOUND" = 1 ]; then
    extra_env="$extra_env UMLGPU_EXTRA_ARGS='uml_gpu_keep_bound=1'"
    echo "keep-bound mode: guest will not unbind virtio-gpu before poweroff;"
    echo "the 7.3.1 DRM double-unregister panic is expected at shutdown."
fi
if [ "$UDMABUF_TEST" = 1 ]; then
    extra_env="$extra_env UMLGPU_UDMABUF_TEST='1'"
fi
if [ "$HOST_VISIBLE" = 1 ]; then
    extra_env="$extra_env UMLGPU_HOST_VISIBLE='1' UMLGPU_HOST_VISIBLE_MB='$HOST_VISIBLE_MB'"
fi
if [ -n "$VKCUBE_WSI" ]; then
    extra_env="$extra_env UMLGPU_VKCUBE='$VKCUBE_WSI'"
fi
if [ "$VIRTUAL_SCREEN" = 1 ]; then
    extra_env="$extra_env UMLGPU_VIRTUAL_SCREEN='1'"
fi
if [ -n "$SCREEN_DUMP" ]; then
    extra_env="$extra_env UMLGPU_SCREEN_DUMP='$SCREEN_DUMP'"
fi
if [ "$GUI" = 1 ]; then
    extra_env="$extra_env UMLGPU_GUI='1'"
fi
if [ "$PRIME_PROBE" = 1 ]; then
    extra_env="$extra_env UMLGPU_PRIME_PROBE='1'"
fi
if [ "$GUI_VKCUBE" = 1 ]; then
    extra_env="$extra_env UMLGPU_GUI_VKCUBE='$GUI_VKCUBE_WSI'"
fi

echo "=== device run ==="
adb shell "UMLGPU_DIR='$DEVICE_DIR' UMLGPU_ROOTFS='$DEVICE_ROOTFS' \
    UMLGPU_KERNEL='$DEVICE_DIR/linux-bionic' \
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

# Binary files (PPM frames, PNG screenshots) must not have CR bytes stripped.
pull_bin() {
    local remote=$1 local=$2
    adb exec-out cat "$remote" > "$local" 2>/dev/null ||
        adb shell "cat '$remote'" > "$local" 2>/dev/null || true
}

pull_file "$DEVICE_DIR/boot-gpu.out" "$LOGDIR/boot-gpu.out"
pull_file "$DEVICE_DIR/virgl-test/helper.log" "$LOGDIR/helper.log"
pull_file "$DEVICE_DIR/session/session.log" "$LOGDIR/session.log"
pull_file "$DEVICE_DIR/session/gles.out" "$LOGDIR/gles.out"
pull_file "$DEVICE_DIR/session/dmesg-key.txt" "$LOGDIR/dmesg-key.txt"
pull_file "$DEVICE_DIR/session/dmesg.txt" "$LOGDIR/dmesg.txt"
pull_file "$DEVICE_DIR/session/vk_probe.out" "$LOGDIR/vk_probe.out"
pull_file "$DEVICE_DIR/session/vk_probe.err" "$LOGDIR/vk_probe.err"
pull_file "$DEVICE_DIR/session/vulkaninfo.out" "$LOGDIR/vulkaninfo.out"
pull_file "$DEVICE_DIR/session/vulkaninfo.err" "$LOGDIR/vulkaninfo.err"
pull_file "$DEVICE_DIR/session/vk_compute_probe.out" "$LOGDIR/vk_compute_probe.out"
pull_file "$DEVICE_DIR/session/vk_compute_probe.err" "$LOGDIR/vk_compute_probe.err"
pull_file "$DEVICE_DIR/session/vkcube.out" "$LOGDIR/vkcube.out"
pull_file "$DEVICE_DIR/session/vkcube.err" "$LOGDIR/vkcube.err"
pull_file "$DEVICE_DIR/session/vkcube-help.out" "$LOGDIR/vkcube-help.out"
pull_file "$DEVICE_DIR/session/prime_probe.out" "$LOGDIR/prime_probe.out"
pull_file "$DEVICE_DIR/session/prime_probe.err" "$LOGDIR/prime_probe.err"
pull_file "$DEVICE_DIR/session/gui-vkcube.out" "$LOGDIR/gui-vkcube.out"
pull_file "$DEVICE_DIR/session/gui-vkcube.err" "$LOGDIR/gui-vkcube.err"
pull_file "$DEVICE_DIR/session/xvfb.out" "$LOGDIR/xvfb.out"
pull_file "$DEVICE_DIR/session/Xorg.log" "$LOGDIR/Xorg.log"
pull_file "$DEVICE_DIR/session/xorg.out" "$LOGDIR/xorg.out"
pull_file "$DEVICE_DIR/session/xfce.out" "$LOGDIR/xfce.out"
pull_file "$DEVICE_DIR/session/lightdm.log" "$LOGDIR/lightdm.log"
pull_file "$DEVICE_DIR/session/lightdm-log.txt" "$LOGDIR/lightdm-log.txt"
pull_file "$DEVICE_DIR/session/lightdm-x0.log" "$LOGDIR/lightdm-x0.log"
pull_file "$DEVICE_DIR/session/Xorg-ldm.log" "$LOGDIR/Xorg-ldm.log"
pull_file "$DEVICE_DIR/session/lightdm-config" "$LOGDIR/lightdm-config"
pull_bin "$DEVICE_DIR/session/xfce-shot.png" "$LOGDIR/xfce-shot.png"
pull_file "$DEVICE_DIR/session/xfce-shot.err" "$LOGDIR/xfce-shot.err"
pull_file "$DEVICE_DIR/session/dbus.out" "$LOGDIR/dbus.out"
if [ "$VIRTUAL_SCREEN" = 1 ]; then
    # The helper keeps a ring of changed scanout frames as PPM files.
    dump_ring=$(adb shell "ls '$DEVICE_DIR'/screen.ppm.[0-9]* 2>/dev/null || true" |
        tr -d '\r')
    for remote in $dump_ring; do
        pull_bin "$remote" "$LOGDIR/$(basename "$remote")"
    done
fi

if [ "$GUI" = 1 ]; then
    # Build a PNG evidence image and a contact sheet from the PPM ring.  This
    # is optional: the PPM frames remain the raw evidence when PIL is absent.
    python3 - "$LOGDIR" <<'PY' || true
import glob, os, sys
try:
    from PIL import Image
except Exception:
    raise SystemExit(0)
logdir = sys.argv[1]
files = sorted(glob.glob(os.path.join(logdir, "screen.ppm.[0-9]*")))
frames = []
for path in files:
    try:
        im = Image.open(path).convert("RGB")
    except Exception:
        continue
    colors = len(im.getcolors(maxcolors=1 << 20) or [])
    frames.append((colors, path, im))
if not frames:
    raise SystemExit(0)
frames.sort(key=lambda item: (-item[0], item[1]))
best_colors, best_path, best = frames[0]
best.save(os.path.join(logdir, "screen.png"))
with open(os.path.join(logdir, "screen-frames.txt"), "w") as out:
    out.write("frame_count=%d best=%s colors=%d\n" %
              (len(frames), os.path.basename(best_path), best_colors))
    for colors, path, _ in frames:
        out.write("%s colors=%d\n" % (os.path.basename(path), colors))
if len(frames) > 1:
    cols = min(4, len(frames))
    rows = (len(frames) + cols - 1) // cols
    tw, th = 240, 400
    sheet = Image.new("RGB", (cols * tw, rows * th), (32, 32, 32))
    for index, (_, _, im) in enumerate(frames[:cols * rows]):
        sheet.paste(im.resize((tw - 4, th - 4)), ((index % cols) * tw + 2,
                                                  (index // cols) * th + 2))
    sheet.save(os.path.join(logdir, "screen-contact-sheet.png"))
shot = os.path.join(logdir, "xfce-shot.png")
if os.path.exists(shot):
    a = Image.open(shot).convert("RGB").resize((480, 800))
    b = best.resize((480, 800))
    ap, bp = a.load(), b.load()
    diff = 0
    total = 480 * 800
    for y in range(800):
        for x in range(480):
            pa, pb = ap[x, y], bp[x, y]
            if abs(pa[0] - pb[0]) + abs(pa[1] - pb[1]) + abs(pa[2] - pb[2]) > 48:
                diff += 1
    with open(os.path.join(logdir, "screen-compare.txt"), "w") as out:
        out.write("guest_screenshot=%s scanout_frame=%s\n" %
                  (os.path.basename(shot), os.path.basename(best_path)))
        out.write("pixels_differing_gt48=%d of %d (%.1f%%)\n" %
                  (diff, total, 100.0 * diff / total))
PY
fi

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
need "$LOGDIR/runner.log" "RENDER_SERVER_LEFTOVER=0" "render server cleaned up"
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

venus_blocked=0
if [ "$VENUS" = 1 ]; then
    need "$LOGDIR/helper.log" "Venus enabled" "helper started in Venus mode"
    need "$LOGDIR/boot-gpu.out" "+resource_blob" \
        "kernel negotiated VIRTIO_GPU_F_RESOURCE_BLOB"
    need "$LOGDIR/boot-gpu.out" "+context_init" \
        "kernel negotiated VIRTIO_GPU_F_CONTEXT_INIT"
    need "$LOGDIR/boot-gpu.out" "cap set 2: id 4" \
        "kernel discovered Venus capset id 4"
    need "$LOGDIR/session.log" "VENUS_GUEST_WANTED=1" \
        "guest session ran the Venus probe"
    need "$LOGDIR/session.log" "VK_PROBE_BEGIN=1" "guest Vulkan probe started"
    if grep -q '^GUEST_VENUS_VK_DEVICE=1$' "$LOGDIR/session.log"; then
        pass "guest Vulkan enumerated a physical device"
        need "$LOGDIR/vk_probe.out" "VK_PROBE_HAS_DEVICE=1" \
            "vk_probe reports a physical device"
        if grep -q '^VK_DEVICE_0_NAME=.*Venus' "$LOGDIR/vk_probe.out"; then
            pass "guest Vulkan device name identifies Venus"
        else
            fail "guest Vulkan device name does not identify Venus"
        fi
    elif grep -qF 'one of required kernel params (4 or 9) is missing' \
        "$LOGDIR/session.log"; then
        if [ "$HOST_VISIBLE" = 1 ]; then
            fail "guest still blocked on the host-visible/guest-VRAM kernel parameter"
        else
            pass "guest Venus reported the missing host-visible/guest-VRAM kernel parameter"
            if grep -qF -- "-host_visible" "$LOGDIR/boot-gpu.out"; then
                pass "kernel still reports host_visible unavailable"
            else
                fail "guest blocked but kernel no longer reports -host_visible"
            fi
            venus_blocked=1
        fi
    else
        fail "guest Vulkan produced no device and no recognized host-visible diagnostic"
    fi
    if [ "$HOST_VISIBLE" = 1 ]; then
        need "$LOGDIR/helper.log" "Host-visible region enabled" \
            "helper enabled the host-visible region"
        need "$LOGDIR/helper.log" "SLAVE_REQ_CHANNEL_READY=1" \
            "guest opened the vhost-user slave request channel"
        need "$LOGDIR/boot-gpu.out" "+host_visible" \
            "guest virtio-gpu reports +host_visible"
        need "$LOGDIR/session.log" "VK_COMPUTE_BEGIN=1" \
            "guest Vulkan compute probe started"
        need "$LOGDIR/session.log" "VK_COMPUTE_PARAM_RESOURCE_BLOB=1" \
            "guest VIRTGPU_PARAM_RESOURCE_BLOB is 1"
        need "$LOGDIR/session.log" "VK_COMPUTE_PARAM_HOST_VISIBLE=1" \
            "guest VIRTGPU_PARAM_HOST_VISIBLE is 1"
        if grep -Eq '^VK_COMPUTE_DEVICE_NAME=.*Venus' "$LOGDIR/session.log"; then
            pass "guest compute probe chose a Venus device"
        else
            fail "guest compute probe did not choose a Venus device"
        fi
        need "$LOGDIR/session.log" "VK_COMPUTE_CREATE_DEVICE=0" \
            "guest vkCreateDevice succeeded"
        need "$LOGDIR/session.log" "VK_COMPUTE_CREATE_PIPELINE=0" \
            "guest compute pipeline creation succeeded"
        need "$LOGDIR/session.log" "VK_COMPUTE_QUEUE_SUBMIT=0" \
            "guest queue submission succeeded"
        need "$LOGDIR/session.log" "VK_COMPUTE_WAIT_FENCE=0" \
            "guest fence wait succeeded"
        need "$LOGDIR/session.log" "VK_COMPUTE_FENCE=0" \
            "guest compute fence completed"
        need "$LOGDIR/session.log" "VK_COMPUTE_MISMATCHES=0" \
            "guest compute result matched all elements"
        need "$LOGDIR/session.log" "VK_COMPUTE_SAMPLE_OUTPUT=16" \
            "guest compute sample output is 16"
        need "$LOGDIR/session.log" "VK_COMPUTE_OK=1" \
            "guest compute probe passed"
        need "$LOGDIR/helper.log" "HOST_VISIBLE_MAP=1" \
            "helper handed a blob fd to the guest"
        forbid "$LOGDIR/helper.log" "HOST_VISIBLE_.*FAILED|SLAVE_REPLY" \
            "helper reported no host-visible mapping failure"
    fi
    if [ "$UDMABUF_TEST" = 1 ]; then
        need "$LOGDIR/helper.log" "UDMABUF_TEST_BEGIN=1" \
            "host helper ran the UDMABUF diagnostic on guest memory"
    fi
fi
if [ -n "$VKCUBE_WSI" ]; then
    need "$LOGDIR/session.log" "VKCUBE_GUEST_WANTED=1" \
        "guest session ran vkcube"
    need "$LOGDIR/session.log" "VKCUBE_BIN=/usr/bin/vkcube" \
        "rootfs ships /usr/bin/vkcube"
    if grep -q '^VKCUBE_RC=0$' "$LOGDIR/session.log"; then
        pass "guest vkcube (--wsi $VKCUBE_WSI) exited 0"
    else
        fail "guest vkcube (--wsi $VKCUBE_WSI) did not exit 0"
    fi
    if [ -n "$XVFB_BIN" ] &&
        { [ "$VKCUBE_WSI" = "xcb" ] || [ "$VKCUBE_WSI" = "xlib" ]; }; then
        need "$LOGDIR/session.log" "XVFB_READY=1" "guest Xvfb started"
    fi
fi

if [ "$PRIME_PROBE" = 1 ]; then
    need "$LOGDIR/session.log" "PRIME_PROBE_GUEST_WANTED=1" \
        "guest session ran the PRIME probe"
    need "$LOGDIR/prime_probe.out" "PRIME_PROBE_BEGIN=1" \
        "guest PRIME probe started"
    need "$LOGDIR/prime_probe.out" "PRIME_PROBE_END=1" \
        "guest PRIME probe completed"
    if grep -q '^PRIME_PROBE_RC=' "$LOGDIR/session.log"; then
        pass "guest PRIME probe returned a status ($(grep '^PRIME_PROBE_RC=' "$LOGDIR/session.log" | tail -1))"
    else
        fail "guest PRIME probe did not report PRIME_PROBE_RC"
    fi
fi

if [ "$GUI_VKCUBE" = 1 ]; then
    need "$LOGDIR/session.log" "GUI_VKCUBE_GUEST_WANTED=1" \
        "guest session ran real-Xorg vkcube"
    need "$LOGDIR/session.log" "GUI_VKCUBE_WSI=$GUI_VKCUBE_WSI" \
        "guest real-Xorg vkcube selected --wsi $GUI_VKCUBE_WSI"
    if grep -q '^GUI_VKCUBE_RC=' "$LOGDIR/session.log"; then
        pass "real-Xorg vkcube attempt completed ($(grep '^GUI_VKCUBE_RC=' "$LOGDIR/session.log" | tail -1))"
    else
        fail "real-Xorg vkcube did not run (no GUI_VKCUBE_RC)"
    fi
fi

if [ "$GUI" = 1 ]; then
    need "$LOGDIR/helper.log" "Virtual screen enabled" \
        "host helper created the virtual scanout"
    need "$LOGDIR/helper.log" "Screen dump enabled" \
        "host helper dumps scanout frames"
    need "$LOGDIR/boot-gpu.out" "number of scanouts: 1" \
        "guest sees one scanout"
    need "$LOGDIR/boot-gpu.out" "+edid" "guest negotiated EDID"
    need "$LOGDIR/session.log" "CONNECTOR=card0-Virtual-1 status=connected" \
        "guest KMS connector is connected"
    need "$LOGDIR/session.log" "KMS_CONNECTOR_READY=1" \
        "guest KMS connector is ready with card0 and fb0"
    need "$LOGDIR/session.log" "FB0_READY=1" "guest has /dev/fb0"
    need "$LOGDIR/session.log" "XFCE_READY=1" \
        "guest XFCE session, panel and window manager are running"
    need "$LOGDIR/session.log" "GUI_PROC=xfce4-panel" "xfce4-panel is running"
    need "$LOGDIR/session.log" "GUI_PROC=xfwm4" "xfwm4 is running"
    need "$LOGDIR/session.log" "XORG_STOPPED=1" "Xorg stopped before poweroff"
    need "$LOGDIR/session.log" "LIGHTDM_XFCE_READY=1" \
        "LightDM started Xorg and the autologin XFCE session"
    need "$LOGDIR/session.log" "LIGHTDM_OK=1" "LightDM path succeeded (not the fallback)"
    need "$LOGDIR/session.log" "GUI_PROC=lightdm" "lightdm is running"
    need "$LOGDIR/lightdm.log" "Launching X Server" "lightdm started the X server"
    need "$LOGDIR/lightdm.log" "Started with service 'lightdm-autologin'" \
        "lightdm started the autologin PAM session"
    need "$LOGDIR/Xorg-ldm.log" "Output Virtual-1 connected" \
        "LightDM's Xorg reached the virtio-gpu modesetting output"
    need "$LOGDIR/Xorg-ldm.log" "using initial mode 480x800" \
        "LightDM's Xorg set the 480x800 mode"
    if grep -q '^LIGHTDM_OK=1$' "$LOGDIR/session.log"; then
        pass "Xorg modesetting :0 was started by LightDM (no manual fallback)"
    else
        fail "LightDM path failed; the manual Xorg fallback was used"
        need "$LOGDIR/session.log" "XORG_READY=1" "manual fallback Xorg socket appeared"
        need "$LOGDIR/Xorg.log" "Output Virtual-1 connected" \
            "manual fallback Xorg reached the modesetting output"
        need "$LOGDIR/Xorg.log" "using initial mode 480x800" \
            "manual fallback Xorg set the 480x800 mode"
    fi
    need "$LOGDIR/session.log" "xrandr" "guest xrandr probe ran"
    if [ -f "$LOGDIR/xfce-shot.png" ]; then
        pass "guest X screenshot captured (xfce-shot.png)"
    else
        fail "guest X screenshot missing"
    fi
    if [ -f "$LOGDIR/screen-compare.txt" ]; then
        pass "guest X screenshot and host scanout frame compared"
        sed -n '1,3p' "$LOGDIR/screen-compare.txt"
    fi
    if [ -f "$LOGDIR/screen-frames.txt" ]; then
        colors=$(sed -n '1s/.*colors=//p' "$LOGDIR/screen-frames.txt")
        if [ -n "$colors" ] && [ "$colors" -gt 2 ] 2>/dev/null; then
            pass "scanout frame is non-monochrome ($colors colours)"
        else
            fail "scanout frame is monochrome or missing (colours=${colors:-none})"
        fi
        if [ -f "$LOGDIR/screen.png" ]; then
            pass "scanout evidence PNG built ($LOGDIR/screen.png)"
        fi
    else
        fail "no scanout PPM frames were pulled back from the device"
    fi
fi

left=$(adb shell 'ps -A 2>/dev/null | grep -E "gpu_device|virgl_render_server" |
    grep -v grep || true' | tr -d '\r')
if [ -n "$left" ]; then
    fail "leftover gpu_device or render server process on device"
    echo "$left" > "$LOGDIR/leftover-gpu-processes.txt"
else
    pass "no leftover gpu_device or render server process"
fi

echo
echo "logs: $LOGDIR"
if [ "$failures" -ne 0 ]; then
    echo "RESULT=FAIL failures=$failures"
    exit 1
fi
if [ "$VENUS" = 1 ] && [ "$venus_blocked" = 1 ]; then
    echo "RESULT=BLOCKED venus guest: UML kernel has no host-visible shared-memory region"
    exit 2
fi
echo "RESULT=PASS"
exit 0
