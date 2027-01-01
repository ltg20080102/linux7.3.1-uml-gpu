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

# Optional guest DRM/PRIME/syncobj probe.  Enabled with the kernel argument
# uml_gpu_prime_probe=1; the runner only adds it for --prime-probe.  This is
# diagnostic: unsupported DRM operations are reported, not treated as a
# failure of the existing GUI path.
prime=0
for arg in $(cat /proc/cmdline); do
    [ "$arg" = "uml_gpu_prime_probe=1" ] && prime=1
done
echo "PRIME_PROBE_GUEST_WANTED=$prime"
if [ "$prime" = 1 ]; then
    if [ -f "$OUT/prime_probe" ]; then
        cp "$OUT/prime_probe" /tmp/prime_probe
        chmod 755 /tmp/prime_probe
        /tmp/prime_probe >"$OUT/prime_probe.out" 2>"$OUT/prime_probe.err"
        rc=$?
        echo "PRIME_PROBE_RC=$rc"
        if grep -q '^PRIME_PROBE_BEGIN=1$' "$OUT/prime_probe.out"; then
            echo "PRIME_PROBE_RUN=1"
        else
            echo "PRIME_PROBE_RUN=0"
        fi
        echo "--- prime_probe stdout"
        cat "$OUT/prime_probe.out"
        echo "--- prime_probe stderr"
        cat "$OUT/prime_probe.err"
    else
        echo "PRIME_PROBE_MISSING=1"
    fi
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

# --- GUI/KMS test --------------------------------------------------------
# The kernel argument uml_gpu_gui=1 requests the display path: the host helper
# was started with UML_GPU_VIRTUAL_SCREEN=1 (so GET_CONFIG.num_scanouts=1 and
# an EDID exists).  Check the KMS state, start Xorg on the modesetting driver
# (no VT switching, the VT is only used to open the DRM device), then run the
# rootfs XFCE session as the unprivileged uml user.  The picture the guest
# scans out is written as a PPM by the host helper (UML_GPU_SCREEN_DUMP) and
# pulled by the host runner.  Nothing is installed and the rootfs stays
# read-only: all writable state lives in the tmpfs /tmp.
gui=0
gui_vkcube=0
gui_vkcube_wsi=
for arg in $(cat /proc/cmdline); do
    [ "$arg" = "uml_gpu_gui=1" ] && gui=1
    case "$arg" in
        uml_gpu_gui_vkcube=*)
            gui_vkcube=1
            gui_vkcube_wsi=${arg#uml_gpu_gui_vkcube=}
            ;;
    esac
done
echo "GUI_GUEST_WANTED=$gui"
echo "GUI_VKCUBE_GUEST_WANTED=$gui_vkcube"
wait_proc() {
    want=$1
    for p in /proc/[0-9]*; do
        [ -r "$p/comm" ] || continue
        [ "$(cat "$p/comm" 2>/dev/null)" = "$want" ] && return 0
    done
    return 1
}
if [ "$gui" = 1 ]; then
    echo "--- KMS / fbdev state"
    ls -l /dev/dri /dev/fb0 /dev/tty0 /dev/tty1 /dev/tty2 /dev/tty7 2>&1
    ls -l /sys/class/graphics 2>&1
    echo "--- /sys/class/drm connectors"
    for c in /sys/class/drm/card*-*; do
        [ -d "$c" ] || continue
        echo "CONNECTOR=$(basename "$c") status=$(cat "$c/status" 2>/dev/null) enabled=$(cat "$c/enabled" 2>/dev/null) modes=$(tr '\n' ' ' <"$c/modes" 2>/dev/null)"
    done
    kms=0
    if [ -c /dev/dri/card0 ] && [ -c /dev/fb0 ]; then
        for c in /sys/class/drm/card*-*; do
            [ -d "$c" ] || continue
            [ "$(cat "$c/status" 2>/dev/null)" = "connected" ] && kms=1
        done
    fi
    echo "KMS_CONNECTOR_READY=$kms"
    echo "FB0_READY=$([ -c /dev/fb0 ] && echo 1 || echo 0)"

    mkdir -p /tmp/.X11-unix 2>/dev/null
    chmod 1777 /tmp/.X11-unix 2>/dev/null
    rm -f /tmp/.X11-unix/X0 2>/dev/null
    mkdir -p /tmp/home-uml /tmp/run-uml /tmp/cache-uml /tmp/xfce-config 2>/dev/null
    chown 1000:1000 /tmp/home-uml /tmp/run-uml /tmp/cache-uml 2>/dev/null
    chmod 700 /tmp/run-uml 2>/dev/null

    # Writable per-user state: the rootfs is read-only, so HOME and all XDG
    # directories live in the tmpfs.
    mkdir -p /tmp/home-uml/.config /tmp/home-uml/.local/share /tmp/run-uml \
        /tmp/cache-uml 2>/dev/null
    chown -R 1000:1000 /tmp/home-uml /tmp/run-uml /tmp/cache-uml 2>/dev/null
    chmod 700 /tmp/run-uml 2>/dev/null
    user_env="HOME=/tmp/home-uml DISPLAY=:0 XDG_RUNTIME_DIR=/tmp/run-uml \
XDG_CACHE_HOME=/tmp/cache-uml XDG_CONFIG_HOME=/tmp/home-uml/.config \
XDG_DATA_HOME=/tmp/home-uml/.local/share XDG_SESSION_TYPE=x11 \
MESA_SHADER_CACHE_DISABLE=true"

    # The image is read-only, but Xorg insists on writing /var/log/Xorg.0.log
    # before it parses any command line log option.  Give /var/log a tmpfs so
    # both the manual Xorg and the one LightDM starts can write their logs.
    mount -t tmpfs tmpfs /var/log 2>/dev/null || true
    echo "VAR_LOG_FSTYPE=$(awk '$2=="/var/log"{print $3}' /proc/mounts)"

    # LightDM and Xorg look for the system bus; start our own (no systemd).
    mkdir -p /run/dbus 2>/dev/null
    dbus-daemon --system --fork >"$OUT/dbus.out" 2>&1
    echo "SYSTEM_DBUS_READY=$([ -S /run/dbus/system_bus_socket ] && echo 1 || echo 0)"

    # Probe the X session: outputs, windows and clients, as the uml user.
    x_probe() {
        echo "--- xrandr"
        runuser -u uml -- env $user_env xrandr --current 2>&1 | head -20
        echo "--- xwininfo tree"
        runuser -u uml -- env $user_env xwininfo -root -tree 2>&1 | head -80
        echo "--- xlsclients"
        runuser -u uml -- env $user_env xlsclients 2>&1 | head -20
        echo "--- wm / desktop properties"
        runuser -u uml -- env $user_env xprop -root _NET_SUPPORTING_WM_CHECK \
            _NET_WM_NAME _NET_CLIENT_LIST 2>&1 | head -20
    }

    # LightDM config, autologin into the rootfs xfce session.  All writable
    # state (run/log/cache, Xauthority) is redirected to the tmpfs; the
    # session wrapper gives the unprivileged user writable HOME/XDG dirs.
    mkdir -p /tmp/lightdm-run /tmp/lightdm-log /tmp/lightdm-cache
    chmod 755 /tmp/lightdm-run
    cat >/tmp/lightdm.conf <<'LDM'
[LightDM]
run-directory=/tmp/lightdm-run
log-directory=/tmp/lightdm-log
cache-directory=/tmp/lightdm-cache
user-authority-in-system-dir=true
sessions-directory=/usr/share/xsessions
[Seat:*]
type=local
user-session=xfce
autologin-user=uml
autologin-user-timeout=0
autologin-session=xfce
session-wrapper=/tmp/lightdm-session
xserver-command=X -core -logfile /tmp/lightdm-log/Xorg-ldm.log
LDM
    cat >/tmp/lightdm-session <<'LDS'
#!/bin/sh
export HOME=/tmp/home-uml
export XDG_RUNTIME_DIR=/tmp/run-uml
export XDG_CACHE_HOME=/tmp/cache-uml
export XDG_CONFIG_HOME=/tmp/home-uml/.config
export XDG_DATA_HOME=/tmp/home-uml/.local/share
export XDG_SESSION_TYPE=x11
export MESA_SHADER_CACHE_DISABLE=true
exec /usr/sbin/lightdm-session "$@"
LDS
    chmod 755 /tmp/lightdm-session
    rm -f /tmp/.X11-unix/X0 /tmp/lightdm-run/.X0-lock 2>/dev/null
    cp /tmp/lightdm.conf "$OUT/lightdm-config" 2>/dev/null || true

    lightdm_ready=0
    /usr/sbin/lightdm --config=/tmp/lightdm.conf --debug \
        >"$OUT/lightdm.log" 2>&1 &
    lightdm_pid=$!
    i=0
    while [ "$i" -lt 450 ]; do
        wait_proc xfce4-session && wait_proc xfce4-panel && { lightdm_ready=1; break; }
        kill -0 "$lightdm_pid" 2>/dev/null || break
        sleep 0.2
        i=$((i + 1))
    done
    echo "LIGHTDM_XFCE_READY=$lightdm_ready"
    cp /tmp/lightdm-log/lightdm.log "$OUT/lightdm-log.txt" 2>/dev/null || true
    # The X server started by LightDM logs here; its exit reason is essential.
    cp /tmp/lightdm-log/x-0.log "$OUT/lightdm-x0.log" 2>/dev/null || true

    xorg_ready=0
    xfce_ready=0
    xorg_pid=
    if [ "$lightdm_ready" != 1 ]; then
        echo "LIGHTDM_OK=0"
        echo "--- lightdm log tail"
        tail -60 /tmp/lightdm-log/lightdm.log 2>/dev/null
        echo "--- lightdm X server log (x-0.log)"
        cat /tmp/lightdm-log/x-0.log 2>/dev/null | tail -80
        echo "--- lightdm Xorg log (Xorg-ldm.log)"
        cat /tmp/lightdm-log/Xorg-ldm.log 2>/dev/null | tail -80
        # Stop the failed LightDM and whatever X server it started, so the
        # manual fallback can bind display :0.
        pkill -TERM -x lightdm 2>/dev/null || true
        sleep 1
        pkill -KILL -x lightdm 2>/dev/null || true
        pkill -TERM -x Xorg 2>/dev/null || true
        pkill -TERM -x xfce4-session 2>/dev/null || true
        pkill -TERM -x xfwm4 2>/dev/null || true
        pkill -TERM -x xfce4-panel 2>/dev/null || true
        i=0
        while wait_proc Xorg && [ "$i" -lt 25 ]; do sleep 0.2; i=$((i + 1)); done
        pkill -KILL -x Xorg 2>/dev/null || true
        rm -f /tmp/.X11-unix/X0 /tmp/lightdm-run/.X0-lock 2>/dev/null

        echo "LIGHTDM_FALLBACK=manual Xorg + startxfce4"
        Xorg :0 -novtswitch -sharevts -ac -nolisten tcp -logfile /tmp/Xorg.log \
            >"$OUT/xorg.out" 2>&1 &
        xorg_pid=$!
        i=0
        while [ "$i" -lt 600 ]; do
            [ -S /tmp/.X11-unix/X0 ] && { xorg_ready=1; break; }
            kill -0 "$xorg_pid" 2>/dev/null || break
            sleep 0.2
            i=$((i + 1))
        done
        echo "XORG_READY=$xorg_ready"
        echo "XORG_PID_ALIVE=$([ -d "/proc/$xorg_pid" ] && echo 1 || echo 0)"
        cp /tmp/Xorg.log "$OUT/Xorg.log" 2>/dev/null || true
        grep -Ei 'modesetting|virtio|card0|EE|WW|Fatal|error|Screen 0|Output' \
            /tmp/Xorg.log 2>/dev/null | head -80
        if [ "$xorg_ready" = 1 ]; then
            runuser -u uml -- env $user_env /usr/bin/startxfce4 \
                >"$OUT/xfce.out" 2>&1 &
            i=0
            while [ "$i" -lt 300 ]; do
                wait_proc xfce4-session && wait_proc xfce4-panel && { xfce_ready=1; break; }
                sleep 0.2
                i=$((i + 1))
            done
            echo "XFCE_READY=$xfce_ready"
        fi
    else
        echo "LIGHTDM_OK=1"
        xorg_ready=1
        xfce_ready=1
        Xorg_LOG=/tmp/lightdm-log/lightdm.log
    fi

    if [ "$xfce_ready" = 1 ]; then
        # Let the panel and window manager paint their first frames before the
        # diagnostics and the guest screenshot, so the PPM ring captures them.
        sleep 8
        echo "--- GUI processes"
        for p in /proc/[0-9]*; do
            [ -r "$p/comm" ] || continue
            case "$(cat "$p/comm" 2>/dev/null)" in
                Xorg|lightdm|xfce4-session|xfce4-panel|xfwm4|xfdesktop|xfce4-notifyd|dbus-daemon)
                    echo "GUI_PROC=$(cat "$p/comm" 2>/dev/null) pid=${p##*/}"
                    ;;
            esac
        done
        x_probe
        # Independent guest-side screenshot through the X server, to compare
        # with the scanout PPM dumped by the host helper.
        runuser -u uml -- env $user_env xfce4-screenshooter -f -s /tmp/xfce-shot.png \
            >"$OUT/xfce-shot.err" 2>&1
        echo "SCREENSHOOTER_RC=$?"
        cp /tmp/xfce-shot.png "$OUT/xfce-shot.png" 2>/dev/null || true
        ls -l /tmp/xfce-shot.png 2>/dev/null
        echo "--- xfce output"
        head -40 "$OUT/xfce.out" 2>/dev/null
        # Xorg keeps writing after the X socket appears; refresh both logs now
        # that the session has fully started.
        cp /tmp/Xorg.log "$OUT/Xorg.log" 2>/dev/null || true
        cp /tmp/lightdm-log/x-0.log "$OUT/lightdm-x0.log" 2>/dev/null || true
        cp /tmp/lightdm-log/Xorg-ldm.log "$OUT/Xorg-ldm.log" 2>/dev/null || true
        cp /tmp/lightdm-log/lightdm.log "$OUT/lightdm-log.txt" 2>/dev/null || true
        echo "--- session processes"
        ps -ef 2>/dev/null | grep -E 'Xorg|xfce|lightdm|dbus' | grep -v grep | head -30
        # Real Xorg/XFCE vkcube WSI test.  This deliberately runs inside the
        # LightDM/Xorg session as the uml user; it is not the Xvfb/headless
        # vkcube path above.  A non-zero rc is a diagnostic result (for
        # example DRI3 or modifier negotiation), not an existing GUI check.
        if [ "$gui_vkcube" = 1 ]; then
            echo "GUI_VKCUBE_WSI=$gui_vkcube_wsi"
            if [ -x /usr/bin/vkcube ]; then
                echo "GUI_VKCUBE_ID_UML=$(runuser -u uml -- id 2>&1 | tr '\n' ' ')"
                echo "--- DRM node permissions before real-Xorg vkcube"
                ls -l /dev/dri/card0 /dev/dri/renderD128 2>&1
                # This harness boots with /um-init and no udev, so the kernel
                # creates /dev/dri/* as root:root 0600.  The rootfs udev rules
                # would give card0 group video and renderD128 group render
                # (mode 0660).  Emulate that for the test only so the uml user
                # can reach the Vulkan/WSI path; nothing on the rootfs changes.
                if runuser -u uml -- sh -c 'exec 3<>/dev/dri/renderD128' 2>/dev/null; then
                    echo "GUI_VKCUBE_DRM_ACCESS_BEFORE=ok"
                else
                    echo "GUI_VKCUBE_DRM_ACCESS_BEFORE=denied"
                    chgrp video /dev/dri/card0 2>/dev/null || true
                    chmod 660 /dev/dri/card0 2>/dev/null || true
                    chgrp render /dev/dri/renderD128 2>/dev/null || true
                    chmod 660 /dev/dri/renderD128 2>/dev/null || true
                    echo "GUI_VKCUBE_DRM_ACCESS_TEST_FIX=1"
                    if runuser -u uml -- sh -c 'exec 3<>/dev/dri/renderD128' 2>/dev/null; then
                        echo "GUI_VKCUBE_DRM_ACCESS_AFTER=ok"
                    else
                        echo "GUI_VKCUBE_DRM_ACCESS_AFTER=denied"
                    fi
                fi
                echo "--- DRM node permissions after real-Xorg vkcube fix"
                ls -l /dev/dri/card0 /dev/dri/renderD128 2>&1
                runuser -u uml -- env $user_env \
                    VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/virtio_icd.json \
                    VK_DRIVER_FILES=/usr/share/vulkan/icd.d/virtio_icd.json \
                    timeout 30 /usr/bin/vkcube --wsi "$gui_vkcube_wsi" \
                    --c 10 --suppress_popups \
                    >"$OUT/gui-vkcube.out" 2>"$OUT/gui-vkcube.err"
                rc=$?
                echo "GUI_VKCUBE_RUN=1"
                echo "GUI_VKCUBE_RC=$rc"
                echo "--- real Xorg vkcube stdout"
                cat "$OUT/gui-vkcube.out"
                echo "--- real Xorg vkcube stderr"
                cat "$OUT/gui-vkcube.err"
            else
                echo "GUI_VKCUBE_MISSING=1"
            fi
        fi
        # Stop the session and the X server cleanly.
        pkill -TERM -x xfce4-session 2>/dev/null || true
        pkill -TERM -x xfwm4 2>/dev/null || true
        pkill -TERM -x xfce4-panel 2>/dev/null || true
        sleep 1
        if [ "$lightdm_ready" = 1 ]; then
            pkill -TERM -x lightdm 2>/dev/null || true
            i=0
            while kill -0 "$lightdm_pid" 2>/dev/null && [ "$i" -lt 25 ]; do
                sleep 0.2
                i=$((i + 1))
            done
            pkill -KILL -x lightdm 2>/dev/null || true
        fi
        if [ -n "$xorg_pid" ]; then
            kill -TERM "$xorg_pid" 2>/dev/null || true
        else
            pkill -TERM -x Xorg 2>/dev/null || true
        fi
        i=0
        while wait_proc Xorg && [ "$i" -lt 25 ]; do
            sleep 0.2
            i=$((i + 1))
        done
        pkill -KILL -x Xorg 2>/dev/null || true
        pkill -KILL -x xfce4-session 2>/dev/null || true
        pkill -KILL -x xfwm4 2>/dev/null || true
        pkill -KILL -x xfce4-panel 2>/dev/null || true
        echo "XORG_STOPPED=1"
        echo "SESSION_STOPPED=1"
    else
        echo "--- Xorg log tail"
        tail -60 /tmp/Xorg.log 2>/dev/null
        echo "--- xorg.out"
        head -40 "$OUT/xorg.out" 2>/dev/null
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
