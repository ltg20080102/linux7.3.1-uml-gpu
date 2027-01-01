# linux7.3.1-uml-gpu

Android host-side **VirGL / OpenGL ES** helper for UML's virtio-gpu, together
with the build and device-test tooling used by LinuxOnAndroid.

**Status (2027-01-01): headless VirGL works on the phone's Adreno GPU.** A UML
guest (VT=n GPU kernel, 4 vCPU) sees `/dev/dri/card0` and
`/dev/dri/renderD128`, runs a surfaceless EGL/GLES2 program through Mesa's
virtio-gpu driver, and reports:

```text
GL_RENDERER=virgl (Adreno (TM) 840)
GL_VERSION=OpenGL ES 3.2 Mesa 27.0.0~git202610251245.e737139f66-2+armbian2~resolute
GLES_PROBE_OK=1
PIXEL_CENTER_RGBA=255,0,0,255
PIXEL_CORNER_RGBA=0,0,255,255
```

Venus/Vulkan and display/input are **not** implemented or tested in this round.
See [Known issues and limits](#known-issues-and-limits).

## Tested configuration

| Item | Value |
| --- | --- |
| Phone | Xiaomi `2605EPN8EC` (`byron`), Android 17, arm64-v8a, Adreno 840, rooted |
| ADB | serial `595c95a1` (Windows `adb.exe` 1.0.41 / 35.0.0) |
| Host GPU helper | Android bionic, NDK r30, clang 21.0.0, `ANDROID_API=29` |
| Guest kernel | `build/gpu-artifacts-vtoff/linux-bionic`, SHA256 `851f7d4ff9d54cc2c6fea8766d729dd20c8096f4a6fd5511f12fae5a2e8d70fb` |
| Kernel features | Linux 7.3.1, 4 KiB page, SMP, VT=n, DRM/virtio-gpu KMS, UDMABUF, dma-buf heaps, HOSTFS, UML_NET_VECTOR |
| Guest rootfs | device-side test copy `/data/local/tmp/armbian.ext4`, Armbian 26.11.11 XFCE (Mesa 27), mounted **read-only** |
| Boot | `mem=512M ncpus=4 seccomp=on`, `/um-init`, hostfs session, no Xorg/systemd |

The host workspace's canonical `rootfs/armbian/armbian.ext4` was not modified
or pushed. The device test copy was booted read-only and was not written by
the guest. No host apt/apt-get, pip or kernel-source change was used.

## Provenance and licenses

| Component | Pin | License / status |
| --- | --- | --- |
| abhishek-raj/uml-android GPU helper | commit `cdcdfc9ecf186b6cae02a4975e429781590bc15d` | No top-level LICENSE file; README names GPL-2.0-only for kernel/stub, and `uml_mailbox.h` is GPL-2.0-only. The GPU helper files have no explicit SPDX header. Source is fetched, not copied into this repo. See `THIRD_PARTY_LICENSES.md`. |
| virglrenderer | 1.3.0, commit `ca50e008863837e094747a69974dde3ae148aeaa` | MIT |
| libepoxy | 1.5.10 | MIT |
| Meson | 1.13.1 | Apache-2.0 (build tool only) |
| Android NDK | r30 | Android NDK license (build tool only) |
| Guest kernel | Linux 7.3.1 `a047b53f9200` | GPL-2.0-only with Linux syscall exception (separate repository) |

The helper source is used verbatim from the pinned upstream commit. Only the
upstream Android virglrenderer patch is copied into this repository
(`patches/virglrenderer-android-egl.patch`) so the patch is explicit and
hash-checked. `scripts/fetch-deps.sh` verifies the upstream files against the
hashes in `scripts/versions.env`.

Original scripts and the guest probe in this repository are MIT-licensed
(`LICENSE`). Third-party components retain their own terms.

## Repository layout

```text
scripts/
  versions.env              pinned commits, source hashes, download URLs
  fetch-deps.sh             git/curl fetches into build/, no apt/pip/venv
  build-android.sh          NDK build: libvirglrenderer.so + gpu_device
  build-gles-probe.sh       cross-compile the guest GLES probe
  run-device-virgl-test.sh  ADB push, boot, log pull and marker checks
  device/
    session-init.sh         guest /um-init hostfs session probe
    run-gpu.sh              device-side helper + UML launcher
guest/
  gles_probe.c              surfaceless EGL/GLES2 pixel-readback probe
patches/
  virglrenderer-android-egl.patch   verbatim upstream helper patch
  README.md                 provenance and application order
THIRD_PARTY_LICENSES.md
LICENSE
```

Generated files live under `build/` and are git-ignored. Binaries, fetched
source trees and rootfs images are never committed.

## Build

Requirements on the build host:

* Android NDK r30 at `/home/ltg/android/ndk/android-ndk-r30` (or set `NDK=...`);
  the script finds the clang runtime under `lib/clang/21/`.
* `python3`, `git`, `curl`, `ninja`, `patch`, `tar`, `bash`.
* For the guest probe only: `aarch64-linux-gnu-gcc` with host EGL/GLES2
  headers and an Armbian rootfs tree (`GUEST_ROOT=...`, default
  `../rootfs/armbian/root`).

No host apt, apt-get, pip or Python venv is used. Meson 1.13.1 is fetched as a
wheel, unpacked under `build/tools/meson`, and executed with `PYTHONPATH`.
The script verifies the libepoxy tarball, Meson wheel, upstream source files
and patch with SHA256.

```sh
cd uml-gpu
./scripts/build-android.sh
./scripts/build-gles-probe.sh
```

The build script fetches the pinned trees, applies
`patches/virglrenderer-android-egl.patch` once to virglrenderer, configures it
with `-Dplatforms=egl -Dbuildtype=release -Dcheck-gl-errors=false
-Dc_link_args=-Wl,-z,max-page-size=16384` (Venus remains disabled), builds
`src/libvirglrenderer.so`, strips it, and compiles `gpu_device.c` unchanged
with the NDK's clang.

Useful environment overrides: `NDK`, `JOBS`, `WORK`, `SKIP_FETCH=1` (reuse a
completed fetch), `GUEST_ROOT`, `CROSS_CC`, `OUT`.

### Artifacts

| Artifact | Size | SHA256 |
| --- | ---: | --- |
| `build/artifacts/gpu_device` | 25,000 B | `5481a3c917bbbae7eeee1cdd663c2df7f291db058c91a64ad4e762d0a09e7eee` |
| `build/artifacts/libvirglrenderer.so` | 1,716,456 B | `aed04cfb37881e597c21195e7a4bce77136e80ba290c0b9f939d8dda062f92fa` |
| `build/artifacts/gles_probe` | 72,360 B | `fece52513f8adf621f3c432e3119a10d187226858182603cd1b44e5fc73356e0` |

`build/artifacts/MANIFEST.txt` records the NDK, commits, flags and hashes;
`build/artifacts/SHA256SUMS` holds the two host-helper hashes. The helper
artifacts are ELF64 AArch64 for Android; the probe is ELF64 AArch64 for glibc
(`/lib/ld-linux-aarch64.so.1`).

`libvirglrenderer.so` needs only `libm.so`, `libdl.so` and `libc.so` at the ELF
level. EGL and GLES are loaded at runtime from the Android platform (the
helper uses the default EGL display, surfaceless EGL and GLES). `gpu_device`
also needs Android's linker and system libraries. Neither binary is static.

## Helper interface and runtime requirements

```text
gpu_device LIBRARY SOCKET [SCREEN READY]
```

* `LIBRARY` — path to `libvirglrenderer.so`.
* `SOCKET` — vhost-user Unix socket path that UML will connect to.
* `SCREEN READY` — optional Android shared-memory screen fd and frame eventfd.
  The upstream Android app uses this 5-argument mode. **This round used only the
  3-argument headless mode**; it exposes no scanouts, no EDID and no KMS
  outputs (`[drm] KMS disabled`).
* It prints `GPU ready` once the listener is published, accepts one UML
  connection, and exits when that connection closes. Errors are printed as
  `FAIL: ...`.
* It runs on the phone's EGL/GLES driver. Our full test ran it as root; startup
  was also verified as uid 2000 (`su shell` on this KernelSU device). There is
  no root-specific API in the helper. The Android app/zygote SELinux domain was
  not re-tested in this round.
* The socket directory must be writable by the helper, and UML must be able to
  reach the socket. On this device `/dev/kgsl-3d0` and the host GPU DRM nodes
  are accessible for EGL.

### Start order and kernel parameter

Start the helper **first** and wait for the socket, then boot UML with:

```text
virtio_uml.device=/data/local/tmp/uml-gpu/virgl-test/gpu.sock:16
```

The format is `virtio_uml.device=<socket>:<virtio_id>[:<platform_id>]`;
virtio id `16` is `VIRTIO_ID_GPU`. The kernel registers `virtio-uml.0`, the
`virtio_gpu` driver initializes, and the guest gets `card0`/`renderD128`. If
the helper is not listening, UML cannot connect to the device.

The device-side runner implements this order:

```sh
cd /data/local/tmp/uml-gpu
setsid ./virgl-test/gpu_device ./virgl-test/libvirglrenderer.so \
    ./virgl-test/gpu.sock > virgl-test/helper.log 2>&1 </dev/null &
# wait until ./virgl-test/gpu.sock exists
./linux-bionic mem=512M ncpus=4 seccomp=on panic=-1 \
    con=null con0=null,fd:1 console=tty0 init=/um-init \
    ubd0=/data/local/tmp/armbian.ext4 root=/dev/ubda ro \
    neoproot_session=/data/local/tmp/uml-gpu/session \
    virtio_uml.device=/data/local/tmp/uml-gpu/virgl-test/gpu.sock:16
```

`neoproot_session` is the existing `/um-init` hostfs-session hook: it mounts
the host directory at `/run/neoproot` and runs its `init.sh` as the guest test.
It lets us run the test without changing the rootfs image.

## Device verification

```sh
cd uml-gpu
ADB="/mnt/d/bootloaderbreak/极光の粗粮17MAX一键解锁bl/adb.exe" \
    ./scripts/run-device-virgl-test.sh
```

The script checks device root access, pushes the helper, library, kernel, probe
and scripts, mounts the device rootfs **read-only**, runs the helper and UML,
pulls the logs, and verifies all markers. Logs from the final run:

* `build/device-test/runner.log` — helper/guest run output.
* `build/device-test/boot-gpu.out` — full guest console (kernel + session).
* `build/device-test/session.log` — guest DRM/CPU/package/probe results.
* `build/device-test/gles.out` — EGL/GLES output and pixel readback.
* `build/device-test/helper.log` — host helper output.
* `build/device-test/inputs.txt` — kernel/artifact hashes.
* `build/device-test/artifacts-MANIFEST.txt` — build manifest.

The final run produced:

```text
Registering device virtio-uml.0 id=16 at /data/local/tmp/uml-gpu/virgl-test/gpu.sock
[drm] features: +virgl -edid -resource_blob -host_visible
[drm] features: -context_init -blob_alignment
[drm] KMS disabled
[drm] Initialized virtio_gpu 0.1.0 for virtio-uml.0 on minor 0
Initialized stdio console driver
Console initialized on /dev/tty0
smp: Brought up 1 node, 4 CPUs
UM_COMMAND_EXIT=0
UMARM_BOOT_OK
reboot: Power down
```

Guest session evidence:

```text
GUEST_CPUS=4
CPUINFO_PROCESSORS=4
GUEST_ONLINE_CPUS=0-3
DRM_CARD0_NODE=1
DRM_RENDERD128_NODE=1
VIRTIO_GPU_BOUND=1
GL_RENDERER=virgl (Adreno (TM) 840)
GL_RENDERER_IS_VIRGL=1
GL_ERROR=0x0000
PIXEL_CENTER_RGBA=255,0,0,255
PIXEL_CORNER_RGBA=0,0,255,255
GLES_PROBE_OK=1
GUEST_VIRGL_PROBE_OK=1
UNBIND_VIRTIO_GPU=1
```

The runner checks the absence of `Kernel panic`, `BUG:` and `Oops`, the 4-vCPU
boot, both `/dev/dri` nodes, the console markers, the read-only root mount,
VirGL renderer, GLES success and both pixels. The final invocation returned
`RESULT=PASS` (23 checks, no failures) and left no helper process behind.

The same script with `--keep-bound --logdir build/device-test-keep-bound`
reproduces the kernel shutdown defect below; it expects the panic and does not
treat it as a pass for a normal boot.

## Known issues and limits

### 1. 7.3.1 shutdown panic without the guest unbind workaround

The guest runs the GLES test, completes `/um-init`, prints `UMARM_BOOT_OK` and
powers off. Without a workaround the kernel then panics:

```text
Kernel panic - not syncing: Kernel mode fault at addr 0x108, ip 0x6032e384
pc : drm_client_sysrq_unregister+0x34/0xdc
...
virtio_gpu_remove+0x20/0x58
virtio_uml_remove+0x10/0x18
```

Root cause: `virtio_gpu_shutdown()` (called during `device_shutdown`) and
`virtio_gpu_remove()` (called when UML tears down its platform drivers) each
call `drm_dev_unplug()`. The second `drm_dev_unregister()` calls
`drm_client_sysrq_unregister()` after the DRM client list was already deleted
and poisoned (`LIST_POISON`, `0x100`); with `CONFIG_MAGIC_SYSRQ=y` this faults.
It is a 7.3.1 kernel/virtio-gpu teardown issue, not a host-helper failure.

The test workaround is in `scripts/device/session-init.sh`: the guest unbinds
`virtio0` from `virtio_gpu` before poweroff. That leaves no driver shutdown
callback, so only one DRM unregister occurs. The full test then powers off
cleanly with no panic. This modifies no kernel source and no kernel artifact.

Possible follow-up fixes for the kernel team (not applied here): guard
`virtio_gpu_remove()` against a device already unplugged by shutdown, make
`virtio_gpu_shutdown()` idempotent, or revisit UML's driver teardown ordering.
Disabling `CONFIG_MAGIC_SYSRQ` would hide this particular crash but the double
unplug would still be semantically wrong.

### 2. No display / scanout yet

Headless mode supplies no scanouts; `[drm] KMS disabled`, `/dev/fb0` is absent,
and `/sys/class/graphics` is empty. There is no Xorg, LightDM or XFCE in this
round. The 5-argument screen mode (Android shared mailbox + frame eventfd) and
a display path remain future work.

### 3. Venus / Vulkan not built or tested

virglrenderer is configured with `-Dplatforms=egl` and no Venus. The guest sees
`+virgl` with `-resource_blob -host_visible` and no `context_init`; no Vulkan
Venus/Zink-over-Venus test was attempted. The current route remains GLES/VirGL
first, as required for this round.

### 4. Other context/feature gaps

* Full verification ran as root in an ADB shell; uid 2000 startup was checked,
  but an Android app/zygote context was not.
* The guest test is a minimal pbuffer EGL/GLES2 probe, not glmark2.
* `/dev/udmabuf` and `/dev/dma_heap/system` exist but were not exercised; no
  dma-buf or scanout path is verified.
* The probe is built for the glibc Armbian rootfs; it is not a generic guest
  binary.
