#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Guest-side VirGL/GLES probe, plus an optional Vulkan/Venus probe when the
# kernel command line has uml_gpu_venus=1.  It is run by the rootfs /um-init
# through its existing neoproot hostfs session mechanism
# (neoproot_session=<host directory>).  The rootfs image is mounted read-only
# and is not modified; logs go to the hostfs session directory.
OUT=/run/neoproot
exec >"$OUT/session.log" 2>&1
set -u

PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export PATH
export HOME=/tmp
export XDG_CACHE_HOME=/tmp/.cache
export MESA_SHADER_CACHE_DISABLE=true

# /um-init only mounts /run on tmpfs.  The image is read-only, so give Mesa and
# the probe a writable /tmp and /dev/shm.
mkdir -p /tmp /dev/shm 2>/dev/null
mount -t tmpfs tmpfs /tmp 2>/dev/null || true
mount -t tmpfs tmpfs /dev/shm 2>/dev/null || true
mkdir -p /tmp/.cache /dev/dri 2>/dev/null

echo "GUEST_VIRGL_SESSION_BEGIN=1"
echo "TMP_FSTYPE=$(awk '$2=="/tmp"{print $3}' /proc/mounts)"
echo "GUEST_CMDLINE=$(cat /proc/cmdline)"
echo "GUEST_UNAME=$(uname -a)"
echo "GUEST_CPUS=$(nproc 2>/dev/null || echo unknown)"
echo "CPUINFO_PROCESSORS=$(grep -c '^processor' /proc/cpuinfo 2>/dev/null || true)"
echo "GUEST_ONLINE_CPUS=$(cat /sys/devices/system/cpu/online 2>/dev/null || echo unknown)"
venus=0
for arg in $(cat /proc/cmdline); do
    [ "$arg" = "uml_gpu_venus=1" ] && venus=1
done
echo "VENUS_GUEST_WANTED=$venus"

echo "--- dmesg (virtio/drm/gpu/console)"
dmesg >"$OUT/dmesg.txt" 2>&1 || true
grep -Ei 'virtio|drm|virgl|gpu|Console initialized|Initialized stdio|panic|BUG:|Oops|Call Trace' \
    "$OUT/dmesg.txt" >"$OUT/dmesg-key.txt" 2>&1 || true
cat "$OUT/dmesg-key.txt"

echo "--- /dev/dri"
ls -la /dev/dri 2>&1
card0=0
render=0
[ -c /dev/dri/card0 ] && card0=1
[ -c /dev/dri/renderD128 ] && render=1
echo "DRM_CARD0_NODE=$card0"
echo "DRM_RENDERD128_NODE=$render"
echo "--- /sys/class/drm"
ls -la /sys/class/drm 2>&1
echo "--- /sys/bus/virtio/devices"
ls -la /sys/bus/virtio/devices 2>&1
if [ -e /sys/bus/virtio/drivers/virtio_gpu/virtio0 ]; then
    echo "VIRTIO_GPU_BOUND=1"
else
    echo "VIRTIO_GPU_BOUND=0"
fi

echo "--- other device nodes"
for n in /dev/udmabuf /dev/dma_heap/system /dev/fb0 /dev/tty0; do
    ls -l "$n" 2>&1
done

echo "--- guest packages"
for p in libegl-mesa0 libgl1-mesa-dri libgles2 libvulkan1 mesa-vulkan-drivers; do
    dpkg-query -W -f='${Package}=${Version}\n' "$p" 2>/dev/null ||
        echo "$p=absent"
done

echo "--- GLES probe"
probe=0
if [ -f "$OUT/gles_probe" ]; then
    cp "$OUT/gles_probe" /tmp/gles_probe
    chmod 755 /tmp/gles_probe
    /tmp/gles_probe >"$OUT/gles.out" 2>&1
    rc=$?
    cat "$OUT/gles.out"
    echo "GLES_RUN_RC=$rc"
    if [ "$rc" = 0 ] &&
        grep -q '^GLES_PROBE_OK=1$' "$OUT/gles.out" &&
        grep -q '^GL_RENDERER_IS_VIRGL=1$' "$OUT/gles.out"; then
        probe=1
    fi
else
    echo "MISSING=$OUT/gles_probe"
fi
echo "GUEST_VIRGL_PROBE_OK=$probe"

echo "--- Vulkan / Venus probe"
if [ "$venus" = 1 ]; then
    export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/virtio_icd.json
    export VK_DRIVER_FILES=$VK_ICD_FILENAMES
    export VN_DEBUG=init,result,wsi
    export MESA_LOG=file
    export MESA_LOG_LEVEL=debug
    export VK_LOADER_DEBUG=error,warn
    vk_device=0
    if [ -f "$OUT/vk_probe" ]; then
        cp "$OUT/vk_probe" /tmp/vk_probe
        chmod 755 /tmp/vk_probe
        /tmp/vk_probe >"$OUT/vk_probe.out" 2>"$OUT/vk_probe.err"
        echo "VK_PROBE_RC=$?"
        cat "$OUT/vk_probe.out"
        echo "--- vk_probe ICD/loader key lines"
        grep -E 'MESA-VIRTIO|required kernel param|Failed to detect|ERROR|VK_DEVICE|VK_PHYSICAL' \
            "$OUT/vk_probe.err" | head -40
        grep -q '^VK_PROBE_HAS_DEVICE=1$' "$OUT/vk_probe.out" && vk_device=1
    else
        echo "MISSING=$OUT/vk_probe"
    fi
    echo "GUEST_VENUS_VK_DEVICE=$vk_device"
    if [ -x /usr/bin/vulkaninfo ]; then
        /usr/bin/vulkaninfo --summary >"$OUT/vulkaninfo.out" 2>"$OUT/vulkaninfo.err"
        echo "VULKANINFO_RC=$?"
        head -40 "$OUT/vulkaninfo.out"
        echo "--- vulkaninfo key lines"
        grep -E 'MESA-VIRTIO|required kernel param|Failed to detect|ERROR|GPU[0-9]|driverName|deviceName' \
            "$OUT/vulkaninfo.err" "$OUT/vulkaninfo.out" 2>/dev/null | head -40
    fi
    if [ -f "$OUT/vk_compute_probe" ]; then
        cp "$OUT/vk_compute_probe" /tmp/vk_compute_probe
        chmod 755 /tmp/vk_compute_probe
        /tmp/vk_compute_probe >"$OUT/vk_compute_probe.out" 2>"$OUT/vk_compute_probe.err"
        echo "VK_COMPUTE_RC=$?"
        cat "$OUT/vk_compute_probe.out"
        echo "--- vk_compute_probe key lines"
        grep -E 'MESA-VIRTIO|HOST_VISIBLE|required kernel param|ERROR|Failed|VK_COMPUTE_DEVICE|VK_COMPUTE_OK|VK_COMPUTE_MISMATCHES' \
            "$OUT/vk_compute_probe.err" | head -60
    fi
else
    echo "VENUS_GUEST_TEST=skipped"
fi

# Optional vkcube present-path test.  The rootfs already ships vulkan-tools;
# this never installs anything.  The WSI is selected on the kernel command
# line (uml_gpu_vkcube=<wayland|xcb|xlib|display>) because vkcube only links
# the xcb/xlib/wayland/display backends and has no --headless mode.
vkcube=0
vkcube_wsi=
for arg in $(cat /proc/cmdline); do
    case "$arg" in
        uml_gpu_vkcube=*)
            vkcube=1
            vkcube_wsi=${arg#uml_gpu_vkcube=}
            ;;
    esac
done
echo "VKCUBE_GUEST_WANTED=$vkcube"
if [ "$vkcube" = 1 ]; then
    echo "VKCUBE_WSI=$vkcube_wsi"
    if [ -x /usr/bin/vkcube ]; then
        echo "VKCUBE_BIN=/usr/bin/vkcube"
        /usr/bin/vkcube --help >"$OUT/vkcube-help.out" 2>&1 || true
        echo "--- vkcube --help"
        cat "$OUT/vkcube-help.out"
        export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/virtio_icd.json
        export VK_DRIVER_FILES=$VK_ICD_FILENAMES
        export XDG_RUNTIME_DIR=/tmp
        export XDG_CACHE_HOME=/tmp/.cache
        # Xvfb is not installed in the rootfs; the runner can push a matching
        # Ubuntu xvfb binary into the hostfs session directory.  It uses the
        # rootfs's already-installed xserver-xorg-core modules and needs no
        # VT or DRM display.  Only xcb/xlib need an X display.
        xvfb=0
        if [ -f "$OUT/Xvfb" ] &&
            { [ "$vkcube_wsi" = "xcb" ] || [ "$vkcube_wsi" = "xlib" ]; }; then
            cp "$OUT/Xvfb" /tmp/Xvfb
            chmod 755 /tmp/Xvfb
            mkdir -p /tmp/.X11-unix 2>/dev/null
            chmod 1777 /tmp/.X11-unix 2>/dev/null
            /tmp/Xvfb :99 -screen 0 1024x768x24 -ac -nolisten tcp \
                >"$OUT/xvfb.out" 2>&1 &
            xvfb_pid=$!
            xvfb=1
            i=0
            while [ ! -S /tmp/.X11-unix/X99 ] && [ "$i" -lt 50 ]; do
                sleep 0.1
                i=$((i + 1))
            done
            if [ -S /tmp/.X11-unix/X99 ]; then
                export DISPLAY=:99
                echo "XVFB_READY=1"
            else
                echo "XVFB_READY=0"
            fi
        fi
        timeout 30 /usr/bin/vkcube --wsi "$vkcube_wsi" --c 10 --suppress_popups \
            >"$OUT/vkcube.out" 2>"$OUT/vkcube.err"
        rc=$?
        echo "VKCUBE_RC=$rc"
        echo "--- vkcube stdout"
        cat "$OUT/vkcube.out"
        echo "--- vkcube stderr"
        cat "$OUT/vkcube.err"
        if [ "$xvfb" = 1 ]; then
            kill "$xvfb_pid" 2>/dev/null || true
            wait "$xvfb_pid" 2>/dev/null || true
            echo "--- xvfb output"
            cat "$OUT/xvfb.out"
        fi
    else
        echo "VKCUBE_MISSING=1"
    fi
fi

# 7.3.1 unregisters the virtio-gpu DRM device twice: once from
# virtio_gpu_shutdown() during device_shutdown, then again from
# virtio_gpu_remove() when UML tears its platform drivers down.  The second
# drm_dev_unplug() panics in drm_client_sysrq_unregister() with
# CONFIG_MAGIC_SYSRQ=y (the list is already LIST_POISON).  Unbinding first
# leaves no shutdown callback for device_shutdown() to call.  The
# uml_gpu_keep_bound=1 kernel argument skips the workaround so the kernel bug
# can be reproduced.
keep_bound=0
for arg in $(cat /proc/cmdline); do
    [ "$arg" = "uml_gpu_keep_bound=1" ] && keep_bound=1
done
if [ "$keep_bound" = 1 ]; then
    echo "UNBIND_VIRTIO_GPU=skipped"
else
    unbound=0
    for v in /sys/bus/virtio/devices/*; do
        [ -e "$v/driver" ] || continue
        d=$(basename "$(readlink -f "$v/driver")")
        if [ "$d" = "virtio_gpu" ]; then
            name=$(basename "$v")
            echo "$name" > /sys/bus/virtio/drivers/virtio_gpu/unbind
            echo "unbind=$name rc=$?"
            unbound=1
        fi
    done
    echo "UNBIND_VIRTIO_GPU=$unbound"
fi
echo "--- /dev/dri after probe"
ls -l /dev/dri 2>&1
echo "GUEST_VIRGL_SESSION_END=1"
exit 0
