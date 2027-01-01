#!/system/bin/sh
# SPDX-License-Identifier: MIT
#
# Device-side VirGL/Venus runner.  Starts the headless virglrenderer helper,
# waits for its vhost-user socket, boots one UML guest with virtio-gpu, and
# collects the helper and guest logs.  UMLGPU_VENUS=1 enables the Venus mode
# (UML_GPU_VENUS=1 plus the render server).  It runs as the current ADB UID; our
# tests used root, but the helper itself also starts as uid 2000.
set -u

DIR=${UMLGPU_DIR:-/data/local/tmp/uml-gpu}
KERNEL=${UMLGPU_KERNEL:-$DIR/linux-bionic}
ROOTFS=${UMLGPU_ROOTFS:-/data/local/tmp/armbian.ext4}
SESSION=${UMLGPU_SESSION:-$DIR/session}
HELPER=${UMLGPU_HELPER:-$DIR/virgl-test/gpu_device}
LIBRARY=${UMLGPU_LIBRARY:-$DIR/virgl-test/libvirglrenderer.so}
SOCKET=${UMLGPU_SOCKET:-$DIR/virgl-test/gpu.sock}
HELPER_LOG=${UMLGPU_HELPER_LOG:-$DIR/virgl-test/helper.log}
PIDFILE=${UMLGPU_PIDFILE:-$DIR/virgl-test/helper.pid}
BOOT_LOG=${UMLGPU_BOOT_LOG:-$DIR/boot-gpu.out}
TIMEOUT=${UMLGPU_TIMEOUT:-200}
MEM=${UMLGPU_MEM:-512M}
NCPUS=${UMLGPU_NCPUS:-4}
SECCOMP=${UMLGPU_SECCOMP:-on}
EXTRA=${UMLGPU_EXTRA_ARGS:-}
VENUS=${UMLGPU_VENUS:-0}
RENDER_SERVER=${UMLGPU_RENDER_SERVER:-$DIR/virgl-test/virgl_render_server}
UDMABUF_TEST=${UMLGPU_UDMABUF_TEST:-0}
HOST_VISIBLE=${UMLGPU_HOST_VISIBLE:-0}
HOST_VISIBLE_MB=${UMLGPU_HOST_VISIBLE_MB:-1024}
VKCUBE=${UMLGPU_VKCUBE:-}
VIRTUAL_SCREEN=${UMLGPU_VIRTUAL_SCREEN:-0}
SCREEN_DUMP=${UMLGPU_SCREEN_DUMP:-}
GUI=${UMLGPU_GUI:-0}
PRIME_PROBE=${UMLGPU_PRIME_PROBE:-0}
GUI_VKCUBE=${UMLGPU_GUI_VKCUBE:-}

cd "$DIR" || exit 1
mkdir -p "$DIR/uml"
chmod 755 "$HELPER" "$KERNEL" "$SESSION/init.sh" "$SESSION/gles_probe" \
    "$DIR/run-gpu.sh" 2>/dev/null
chmod 755 "$RENDER_SERVER" 2>/dev/null
chmod 755 "$SESSION/vk_compute_probe" 2>/dev/null
chmod 755 "$SESSION/prime_probe" 2>/dev/null
chmod 644 "$LIBRARY" 2>/dev/null

# Reap a helper left by an earlier run of this test.
if [ -f "$PIDFILE" ]; then
    old=$(cat "$PIDFILE" 2>/dev/null)
    [ -n "$old" ] && kill "$old" 2>/dev/null
    rm -f "$PIDFILE"
fi
for p in /proc/[0-9]*; do
    cmd=$(tr '\0' ' ' <"$p/cmdline" 2>/dev/null) || continue
    case "$cmd" in
        *"$SOCKET"*) kill "${p##*/}" 2>/dev/null || true ;;
    esac
done
pkill -x virgl_render_server 2>/dev/null || true
sleep 1

if [ "$VENUS" = 1 ]; then
    [ -x "$RENDER_SERVER" ] || { echo "MISSING_RENDER_SERVER=$RENDER_SERVER"; exit 1; }
    export UML_GPU_VENUS=1
    export RENDER_SERVER_EXEC_PATH="$RENDER_SERVER"
    venus_arg=uml_gpu_venus=1
else
    unset UML_GPU_VENUS RENDER_SERVER_EXEC_PATH
    venus_arg=
fi
if [ "$UDMABUF_TEST" = 1 ]; then
    export UML_GPU_UDMABUF_TEST=1
else
    unset UML_GPU_UDMABUF_TEST
fi
if [ "$HOST_VISIBLE" = 1 ]; then
    export UML_GPU_HOST_VISIBLE=1
    export UML_GPU_HOST_VISIBLE_MB="$HOST_VISIBLE_MB"
else
    unset UML_GPU_HOST_VISIBLE UML_GPU_HOST_VISIBLE_MB
fi
if [ -n "$VKCUBE" ]; then
    vkcube_arg="uml_gpu_vkcube=$VKCUBE"
else
    vkcube_arg=
fi
if [ "$VIRTUAL_SCREEN" = 1 ]; then
    export UML_GPU_VIRTUAL_SCREEN=1
    if [ -n "$SCREEN_DUMP" ]; then
        export UML_GPU_SCREEN_DUMP="$SCREEN_DUMP"
    else
        unset UML_GPU_SCREEN_DUMP
    fi
else
    unset UML_GPU_VIRTUAL_SCREEN UML_GPU_SCREEN_DUMP
fi
if [ "$GUI" = 1 ]; then
    gui_arg=uml_gpu_gui=1
else
    gui_arg=
fi
if [ "$PRIME_PROBE" = 1 ]; then
    prime_arg=uml_gpu_prime_probe=1
else
    prime_arg=
fi
if [ -n "$GUI_VKCUBE" ]; then
    gui_vkcube_arg="uml_gpu_gui_vkcube=$GUI_VKCUBE"
else
    gui_vkcube_arg=
fi

rm -f "$SOCKET" "$SOCKET.new" "$HELPER_LOG" "$BOOT_LOG"
setsid "$HELPER" "$LIBRARY" "$SOCKET" >"$HELPER_LOG" 2>&1 </dev/null &
helper=$!
echo "$helper" >"$PIDFILE"
echo "HELPER_PID=$helper"

i=0
while [ ! -S "$SOCKET" ] && [ "$i" -lt 200 ]; do
    sleep 0.1
    i=$((i + 1))
done
echo "=== helper.log ==="
cat "$HELPER_LOG"
if [ ! -S "$SOCKET" ]; then
    echo "GPU_SOCKET_MISSING"
    kill "$helper" 2>/dev/null || true
    exit 1
fi

echo "=== boot UML with virtio-gpu ==="
# The rootfs is the device-side test copy and is mounted read-only in the
# guest; the session directory is mounted through hostfs and supplies init.sh.
# Extra arguments, e.g. uml_gpu_keep_bound=1, are word-split on purpose.
# shellcheck disable=SC2086
timeout "$TIMEOUT" "$KERNEL" "mem=$MEM" "ncpus=$NCPUS" "seccomp=$SECCOMP" \
    panic=-1 con=null con0=null,fd:1 console=tty0 init=/um-init \
    "ubd0=$ROOTFS" root=/dev/ubda ro \
    "neoproot_session=$SESSION" \
    "virtio_uml.device=$SOCKET:16" \
    $venus_arg $vkcube_arg $gui_arg $prime_arg $gui_vkcube_arg $EXTRA \
    >"$BOOT_LOG" 2>&1
rc=$?
echo "UML_EXIT=$rc"
echo "=== console tail ==="
tail -40 "$BOOT_LOG"

# The helper exits when UML closes the vhost-user connection.  Give it a
# moment; if it is still there, stop it so the next run does not inherit it.
i=0
while kill -0 "$helper" 2>/dev/null &&
    [ "$i" -lt 10 ]; do
    sleep 0.5
    i=$((i + 1))
done
if kill -0 "$helper" 2>/dev/null; then
    echo "HELPER_STILL_RUNNING=1"
    kill "$helper" 2>/dev/null || true
    sleep 1
    kill -9 "$helper" 2>/dev/null || true
else
    echo "HELPER_STILL_RUNNING=0"
fi
rm -f "$PIDFILE"
left=$(ps -A 2>/dev/null | grep virgl_render_server | grep -v grep || true)
if [ -n "$left" ]; then
    echo "RENDER_SERVER_LEFTOVER=1"
    echo "$left"
    pkill -x virgl_render_server 2>/dev/null || true
else
    echo "RENDER_SERVER_LEFTOVER=0"
fi
echo "=== helper.log ==="
cat "$HELPER_LOG"
exit "$rc"
