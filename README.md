# linux7.3.1-uml-gpu

Android host-side **VirGL / OpenGL ES** and **Venus / Vulkan** bridge for a UML
guest's virtio-gpu, with build and device-test tooling for LinuxOnAndroid.

## Current status (2027-01-01)

| Area | Status |
| --- | --- |
| Host helper, GLES/VirGL | **Verified** end-to-end; the final Venus-enabled helper was re-tested in GLES mode. |
| Host helper, Venus/Vulkan | **Implemented and starts**: virglrenderer 1.3.0 built with `-Dvenus=true -Dvulkan-dload=true`; render server, Venus capset id 4, blob/UUID/context-init features and per-context fences are in place. |
| Guest Vulkan, baseline kernel | **Blocked by the UML kernel**, not by the helper or host Vulkan. `vkCreateInstance=0`; `vkEnumeratePhysicalDevices=-3`; `MESA-VIRTIO: one of required kernel params (4 or 9) is missing`; no physical device. |
| Guest Vulkan, host-visible kernel branch | **Verified headless**: `[drm] features: ... +host_visible`, `VIRTGPU_PARAM_HOST_VISIBLE=1`, a Venus physical device (`Virtio-GPU Venus (Adreno (TM) 840)`, API 1.4.295), successful `vkCreateDevice`, compute pipeline, queue submission and a checked readback (`VK_COMPUTE_MISMATCHES=0`). Requires the `um-arm64-host-visible` kernel branch and `UML_GPU_HOST_VISIBLE=1`. |
| Guest physmem -> host dmabuf | Not used by the host-visible path; the old sealed-memfd/GUEST_VRAM workaround remains blocked and was not pursued. |
| Host Vulkan | Adreno 840, Vulkan 1.4.295. Has dma-buf, `VK_EXT_queue_family_foreign`, AHB, external-fd/fence/semaphore; lacks `VK_EXT_image_drm_format_modifier` and `VK_EXT_external_memory_host`. |
| Display / GUI | **Verified** with the VT=y kernel branch (`um-arm64-gui-display`) and the helper's virtual screen: KMS connector `Virtual-1` connected at 480x800, EDID, `/dev/fb0`, scanout frames; LightDM starts Xorg modesetting and autologins into XFCE. The guest X screenshot and the host scanout frame differ in 2.5% of pixels. See [Display and GUI](#display-and-gui). |
| Input | **Not implemented**: `VIRTIO_INPUT` is off and the helper has no input path. |

The helper now negotiates:

```text
[drm] features: +virgl -edid +resource_blob -host_visible
[drm] features: +context_init -blob_alignment
[drm] number of cap sets: 3
[drm] cap set 0: id 1, max-version 1, max-size 308
[drm] cap set 1: id 2, max-version 2, max-size 1408
[drm] cap set 2: id 4, max-version 0, max-size 160
```

The `-host_visible` line above is the baseline kernel's output. It is a UML
transport limitation: `arch/um/drivers/virtio_uml.c` had no `get_shm_region`
callback, while the guest Mesa Venus driver requires
`DRM_VIRTGPU_PARAM_HOST_VISIBLE` or `DRM_VIRTGPU_PARAM_GUEST_VRAM`. The kernel
branch `um-arm64-host-visible` adds the standard host-visible shared memory
region and the mapping path described in
[Host-visible Venus](#host-visible-venus); the helper must be started with
`UML_GPU_HOST_VISIBLE=1` to advertise it. The baseline kernel and helper
combinations still show `-host_visible`; see
[Guest Venus blockers](#guest-venus-blockers) for the historical evidence.

## Tested configuration

| Item | Value |
| --- | --- |
| Phone | Xiaomi `2605EPN8EC` (`byron`), Android 17, arm64-v8a, Adreno 840, rooted |
| Host kernel | 6.12.69-android16-6-g43b5ab7e247d-abogki561813157-4k |
| ADB | serial `595c95a1` (Windows `adb.exe` 1.0.41 / 35.0.0) |
| Host helper | Android bionic, NDK r30, clang 21.0.0, `ANDROID_API=29` |
| Guest kernel | `build/gpu-artifacts-vtoff/linux-bionic`, SHA256 `851f7d4ff9d54cc2c6fea8766d729dd20c8096f4a6fd5511f12fae5a2e8d70fb` |
| Host-visible guest kernel | branch `um-arm64-host-visible`; `build/gpu-artifacts-hostvisible/linux-bionic`, SHA256 `ca79fbd1b68bda01c54a3cc42ee73b973db872b8be61939d84d5f8d8250b5d93` |
| Host-visible helper/probes | `build/host-visible/artifacts/` (gpu_device `b22d3915...`, vk_compute_probe `e9f32753...`) |
| Guest rootfs | device-side test copy `/data/local/tmp/armbian.ext4`, Armbian 26.11.11 XFCE (Mesa 27), mounted **read-only** |
| Boot | `mem=512M ncpus=4 seccomp=on`, `/um-init`, hostfs session, no Xorg/systemd |
| Host UDMABUF | `/dev/udmabuf` 10:258, `size_limit_mb=64`, `list_limit=1024`, shell `ulimit -l=64` |

The device test rootfs and the host workspace's canonical
`rootfs/armbian/armbian.ext4` are not modified. No host apt/apt-get was used.
The baseline phase changed no kernel source or existing kernel artifact. The
host-visible work is on separate kernel/helper branches and separate build
directories, so the baseline artifacts above remain untouched.

## Provenance and licenses

| Component | Pin | License / status |
| --- | --- | --- |
| abhishek-raj/uml-android GPU helper | commit `cdcdfc9ecf186b6cae02a4975e429781590bc15d` | No top-level LICENSE file; README names GPL-2.0-only for kernel/stub, and `uml_mailbox.h` is GPL-2.0-only. Helper files have no explicit SPDX header. The helper is fetched and a **local** `patches/uml-android-venus.patch` is applied. See `THIRD_PARTY_LICENSES.md`. |
| virglrenderer | 1.3.0, commit `ca50e008863837e094747a69974dde3ae148aeaa` | MIT. Built with EGL + Venus + Vulkan-dload; also builds `virgl_render_server`. |
| libepoxy | 1.5.10 | MIT (static subproject). |
| Meson | 1.13.1 | Apache-2.0 (build tool only). |
| Android NDK | r30 | Android NDK license (build tool only). |
| Guest kernel | Linux 7.3.1 `a047b53f9200` | GPL-2.0-only with Linux syscall exception (separate repository). |
| Khronos Vulkan headers | host/NDK | Used to compile probes; headers are not copied into this repository. |

Original scripts and probes are MIT-licensed (`LICENSE`). Third-party
components retain their own terms. At the pinned upstream commit, the helper's
license is not explicitly stated; clarify with the upstream author before
redistributing compiled helper binaries. The local helper patch's new code is
MIT-licensed over that upstream base.

## Repository layout

```text
scripts/
  versions.env                  pinned commits and hashes
  fetch-deps.sh                 fetch/verify upstream; no apt/pip/venv
  build-android.sh              NDK build: helper + Venus lib + render server
  build-gles-probe.sh           cross-compile guest EGL/GLES probe
  build-vk-probe.sh             cross-compile guest Vulkan probe
  build-vk-compute-probe.sh     cross-compile guest Vulkan compute probe
  build-host-vulkan-probe.sh    NDK host Vulkan extension probe
  build-udmabuf-probe.sh        NDK host UDMABUF positive control
  build-host-caps-probe.sh      NDK host EGL/Vulkan/AHB/dma-buf runtime probe
  build-prime-probe.sh          cross-compile guest DRM/PRIME/syncobj probe
  run-device-virgl-test.sh      ADB device test; --venus for the Venus path
  device/
    run-gpu.sh                  device helper + UML launcher (Venus mode aware)
    session-init.sh             guest hostfs session (GLES + optional Vulkan)
guest/
  gles_probe.c                  surfaceless EGL/GLES2 pixel-readback probe
  vk_probe.c                    guest Vulkan instance/device probe
  vk_compute_probe.c            guest Vulkan compute + blob-map readback probe
  prime_probe.c                 guest DRM/PRIME/syncobj probe
  compute_simple.comp           compute shader source
  vk_compute_probe.spv.inc      embedded SPIR-V generated from the shader
patches/
  virglrenderer-android-egl.patch   upstream virglrenderer Android patch
  uml-android-venus.patch           local helper Venus/blob/fence patch
  uml-android-host-visible.patch    local helper host-visible fd handoff patch
host/
  vulkan_probe.c                host Adreno extension enumeration
  udmabuf_probe.c               host sealed-memfd UDMABUF positive control
  caps_probe.c                  host EGL/Vulkan/AHB/dma-buf runtime probe
THIRD_PARTY_LICENSES.md
LICENSE
```

Generated files, binaries and fetched source trees are under `build/` and are
git-ignored. Device logs referenced below are under `build/`.

## Build

Requirements on the build host: Android NDK r30 (or `NDK=...`), `python3`, `git`,
`curl`, `ninja`, `patch`, `tar`, `bash`. For the glibc guest probes also
`aarch64-linux-gnu-gcc` and an Armbian rootfs tree (`GUEST_ROOT=...`, default
`../rootfs/armbian/root`). No host apt, pip or Python venv is used; Meson is
fetched as a pinned wheel and run with `PYTHONPATH`.

```sh
cd uml-gpu
./scripts/build-android.sh
./scripts/build-gles-probe.sh
./scripts/build-vk-probe.sh
./scripts/build-vk-compute-probe.sh
./scripts/build-host-vulkan-probe.sh
./scripts/build-udmabuf-probe.sh
./scripts/build-host-caps-probe.sh
./scripts/build-prime-probe.sh
```

`build-android.sh` fetches the pinned sources, applies the patches (the
upstream virglrenderer patch and the local Venus, host-visible and virtual-screen
helper patches), configures
virglrenderer with:

```text
-Dplatforms=egl -Dvenus=true -Dvulkan-dload=true -Dbuildtype=release
-Dcheck-gl-errors=false -Dc_link_args=-Wl,-z,max-page-size=16384
```

and builds `src/libvirglrenderer.so` plus `server/virgl_render_server`, then
compiles the patched helper. Venus/Vulkan is loaded at runtime via
`dlopen("libvulkan.so.1")`/`libvulkan.so`; no `libvulkan` NEEDED entry is added.

The host-visible helper is built by the same script with
`UML_GPU_HOST_VISIBLE=1` at run time. To keep the baseline artifacts untouched,
the host-visible build used an independent work directory:

```sh
cd uml-gpu
mkdir -p build/host-visible
cp -a build/upstream build/host-visible/
cp -a build/tools build/host-visible/
cp -a build/downloads build/host-visible/
SKIP_FETCH=1 WORK="$PWD/build/host-visible" JOBS=4 ./scripts/build-android.sh
OUT="$PWD/build/host-visible/artifacts" ./scripts/build-gles-probe.sh
OUT="$PWD/build/host-visible/artifacts" ./scripts/build-vk-probe.sh
OUT="$PWD/build/host-visible/artifacts" ./scripts/build-vk-compute-probe.sh
```

The GUI helper (virtual scanout) is built the same way in its own work
directory; it adds `UML_GPU_VIRTUAL_SCREEN`/`UML_GPU_SCREEN_DUMP` to the helper:

```sh
cd uml-gpu
mkdir -p build/gui
cp -a build/host-visible/upstream build/host-visible/tools build/host-visible/downloads build/gui/
SKIP_FETCH=1 WORK="$PWD/build/gui" JOBS=4 ./scripts/build-android.sh
```

### Artifacts

Baseline artifacts are under `build/artifacts/` (not committed):

| Artifact | Size | SHA256 |
| --- | ---: | --- |
| `gpu_device` | 30,360 B | `511485b659e72d76793a9f9524bdf4bc4c95f104f3e18467834f595d43130a3a` |
| `libvirglrenderer.so` | 4,050,208 B | `5489b7c2cc12520a17884c3b4f6af7432777e63f6d513438bbc716d1a4e91ad6` |
| `virgl_render_server` | 2,429,624 B | `ef9d8dcd16b4f22706847e454cfc28a7caa69608a2d7cdfbdee0befc699ceb75` |
| `gles_probe` | 72,360 B | `fece52513f8adf621f3c432e3119a10d187226858182603cd1b44e5fc73356e0` |
| `vk_probe` | 71,144 B | `a9fcbc08fd29580f6348eb04792a08eca0cfbe802a293c2074fe7c466836b7e6` |
| `udmabuf_probe` | 8,384 B | `3ca6ca47c14b0679768a0e6702958055f735657121d522ec6ef7c2f2ff8d6936` |
| `host_vulkan_probe` | 11,728 B | `bc6a6bd82ac3a8e7e460b074fbb7b9aebc8fa103cc32a1a52930278309fe5f4f` |

`build/artifacts/MANIFEST.txt` records the NDK, commits, flags, the patch
hashes and the three host-helper hashes; `SHA256SUMS` mirrors them. The helper
library's ELF dependencies remain `libm.so`, `libdl.so`, `libc.so`; the render
server has no libvirglrenderer NEEDED (it carries the renderer code) and needs
`RENDER_SERVER_EXEC_PATH`.

The host-visible build is in `build/host-visible/artifacts/` and its manifest
adds `host_visible_patch` and the runtime variables. Its hashes are:

| Artifact | Size | SHA256 |
| --- | ---: | --- |
| `gpu_device` | 34,328 B | `b22d39150dfe80ba0f4bbbda9efedae0298fc5925410a85d6649ef9858d7c294` |
| `libvirglrenderer.so` | 4,050,208 B | `5489b7c2cc12520a17884c3b4f6af7432777e63f6d513438bbc716d1a4e91ad6` |
| `virgl_render_server` | 2,429,624 B | `ef9d8dcd16b4f22706847e454cfc28a7caa69608a2d7cdfbdee0befc699ceb75` |
| `vk_compute_probe` | 73,304 B | `e9f327530b2abd6c7fc23121b048130e6535bea7da863e7148657ce204edf028` |

`libvirglrenderer.so` and `virgl_render_server` are byte-identical to the
baseline; only the helper (and the new compute probe) changed.

The GUI build (`build/gui/artifacts/`, virtual screen patch) is:

| Artifact | Size | SHA256 |
| --- | ---: | --- |
| `gpu_device` | 36,568 B | `b54f60780b96fff3032278558971acae9b4d2d480d0720d2eb69a9b0b93f410f` |
| `libvirglrenderer.so` | 4,050,208 B | `5489b7c2cc12520a17884c3b4f6af7432777e63f6d513438bbc716d1a4e91ad6` |
| `virgl_render_server` | 2,429,624 B | `ef9d8dcd16b4f22706847e454cfc28a7caa69608a2d7cdfbdee0befc699ceb75` |

Two consecutive builds from the pinned upstream with `SKIP_FETCH=1` produced
the same `gpu_device` hash. The helper manifest adds
`virtual_screen_patch=patches/uml-android-virtual-screen.patch` (SHA256
`fd12bed784c7a6a187c2b45b1acf5000ec080728bbbecbd4236d3196fa4b1fba`) and the
`UML_GPU_VIRTUAL_SCREEN` / `UML_GPU_SCREEN_DUMP` runtime variables.

## Helper interface and Venus mode

```text
gpu_device LIBRARY SOCKET [SCREEN READY]
```

- `LIBRARY`: path to `libvirglrenderer.so`.
- `SOCKET`: vhost-user Unix socket that UML connects to.
- `SCREEN READY`: optional Android shared-memory screen fd and frame eventfd
  (upstream app's 5-argument screen mode). This path is untouched; the ADB
  tests use the opt-in virtual screen below instead.
- `UML_GPU_VIRTUAL_SCREEN=1` (3-argument mode): the helper creates and maps its
  own `UML_VIDEO_SIZE` mailbox (a memfd) and frame eventfd, so scanouts,
  EDID, `SET_SCANOUT` and `RESOURCE_FLUSH` work without the Android app. The
  default 3-argument headless behaviour is unchanged when unset.
- `UML_GPU_SCREEN_DUMP=<path>`: write every changed shown frame as a P6 PPM to
  `<path>.<slot>` (a 32-slot ring) for frame evidence; also works with the
  5-argument screen. Works with the unchanged 3-argument headless mode when
  unset.
- Without `UML_GPU_VENUS`, the helper preserves the original GLES/VirGL feature
  set (VIRGL, VIRGL2 capsets, legacy fences).
- With `UML_GPU_VENUS=1`, it enables `VIRGL_RENDERER_VENUS`,
  `VIRGL_RENDERER_RENDER_SERVER`, `VIRGL_RENDERER_THREAD_SYNC` and
  `VIRGL_RENDERER_ASYNC_FENCE_CB`; advertises
  `VIRTIO_GPU_F_RESOURCE_UUID`, `VIRTIO_GPU_F_RESOURCE_BLOB` and
  `VIRTIO_GPU_F_CONTEXT_INIT`; adds Venus capset id 4; handles blob
  create/map/unmap, resource UUID and `context_init`; and uses per-context
  timeline fences when the guest sets `VIRTIO_GPU_FLAG_INFO_RING_IDX`.
  It does **not** advertise `VIRTIO_GPU_F_BLOB_ALIGNMENT`.
- The render server binary must sit next to `libvirglrenderer.so`; the helper
  derives `RENDER_SERVER_EXEC_PATH` from its library argument if the environment
  does not set one. The helper cleans up the render server on exit.
- `UML_GPU_UDMABUF_TEST=1` is an opt-in diagnostic: at `SET_MEM_TABLE` it calls
  `UDMABUF_CREATE` and `UDMABUF_CREATE_LIST` on each received memory fd and
  prints the result.
- Headless 3-argument mode uses Android's default EGL display + surfaceless
  EGL/GLES. The renderer's Venus backend uses the Android Vulkan loader/ICD.
- Full device tests ran as root. The earlier GLES phase also verified startup
  as uid 2000; Venus mode as uid 2000 was not retested.

### Start order and kernel parameter

Start the helper first, wait for the socket, then boot UML with
`virtio_uml.device=<socket>:16` (virtio id 16 = `VIRTIO_ID_GPU`). The device
runner implements this. Example (Venus mode):

```sh
cd /data/local/tmp/uml-gpu
UML_GPU_VENUS=1 RENDER_SERVER_EXEC_PATH=./virgl-test/virgl_render_server \
    setsid ./virgl-test/gpu_device ./virgl-test/libvirglrenderer.so \
    ./virgl-test/gpu.sock > virgl-test/helper.log 2>&1 </dev/null &
# wait for ./virgl-test/gpu.sock
./linux-bionic mem=512M ncpus=4 seccomp=on panic=-1 \
    con=null con0=null,fd:1 console=tty0 init=/um-init \
    ubd0=/data/local/tmp/armbian.ext4 root=/dev/ubda ro \
    neoproot_session=/data/local/tmp/uml-gpu/session uml_gpu_venus=1 \
    virtio_uml.device=/data/local/tmp/uml-gpu/virgl-test/gpu.sock:16
```

`neoproot_session` is the existing `/um-init` hostfs-session hook; the rootfs is
mounted read-only. The guest unbinds `virtio0` from `virtio_gpu` before
poweroff to work around the 7.3.1 DRM double-unplug panic described below.

## Host-visible Venus

This is the standard virtio-gpu **`VIRTIO_GPU_F_HOST_VISIBLE`** path (shared
memory region shmid 1), with no guest Mesa shim, no guest-vram and no UDMABUF.
It needs the kernel branch `um-arm64-host-visible` (based on `a047b53`) and the
helper started with:

```sh
UML_GPU_VENUS=1 UML_GPU_HOST_VISIBLE=1 \
    UML_GPU_HOST_VISIBLE_MB=1024 RENDER_SERVER_EXEC_PATH=... \
    gpu_device LIBRARY SOCKET
```

`UML_GPU_HOST_VISIBLE_MB` is optional (default 1024); the region is only an
address window, not preallocated host memory.

Flow:

1. The guest transport sends `VHOST_USER_GET_SHMEM_CONFIG` (vhost-user request
   44, negotiated with `VHOST_USER_PROTOCOL_F_SHMEM` = 20). The helper replies
   with `nregions=2`, `memory_sizes[0]=0`, `memory_sizes[1]=hostmem_size`.
   `virtio_uml` caches the sizes and implements
   `virtio_config_ops.get_shm_region`; `virtio_gpu` calls
   `virtio_get_shm_region(..., VIRTIO_GPU_SHM_ID_HOST_VISIBLE)`, sets
   `has_host_visible`, initialises `drm_mm`, and prints
   `[drm] Host memory window: ...` and `+host_visible`.
2. UML has no PCI BAR. The transport chooses the guest-physical window itself:
   `ALIGN(physmem_size, 1 GiB) + 1 GiB`, then `shmid * 4 GiB`. The region is
   backed only when the backend maps blob fds into it; before that, access is
   invalid.
3. `RESOURCE_CREATE_BLOB` records the blob size. On `RESOURCE_MAP_BLOB` the
   helper exports the blob fd with
   `virgl_renderer_resource_export_blob`, then sends `SLAVE_SHMEM_MAP` (payload
   `VhostUserMMap`, standard SHMEM layout) with the fd over the existing
   vhost-user slave-request socket pair (`SCM_RIGHTS`). The guest transport
   records `[window + shm_offset, +len) -> fd/fd_offset` in
   `arch/um/kernel/physmem.c`. The helper waits for the guest ack before
   completing `RESOURCE_MAP_BLOB`, so the mapping always exists before the
   guest can mmap.
4. Guest userspace mmap of the blob goes through
   `virtio_gpu_vram_mmap` -> `io_remap_pfn_range`. On return to userspace,
   UML's stub TLB sync calls `phys_mapping(phys)`, gets the registered blob fd,
   and maps it at the user address with the existing guest-PTE-to-host-mmap
   mechanism. The host GPU's dma-buf or shm pages are therefore mapped
   directly into the guest process; no copy and no new page-table mechanism.
5. `RESOURCE_UNMAP_BLOB` / `RESOURCE_UNREF` send `SLAVE_SHMEM_UNMAP`; the guest
   drops the mapping and closes the fd. Device teardown drops all mappings
   owned by the transport.

`VIRGL_RENDERER_USE_EXTERNAL_BLOB` is set in host-visible mode. For
virglrenderer 1.3.0 this flag affects vrend only (Venus already exports
dma-buf/shm fds), but the multi-process blob recommendation calls for it.
`VIRTIO_GPU_F_BLOB_ALIGNMENT` stays unadvertised: the kernel returns `-ENOENT`
for `VIRTGPU_PARAM_BLOB_ALIGNMENT` (observed errno 2) and Mesa falls back to
alignment 1. Only `DMABUF` and `SHM` blob fds are accepted; an `OPAQUE` fd is
rejected with `HOST_VISIBLE_BLOB_FD_UNSUPPORTED=1` (not observed on Adreno
840).

Protocol differences from the upstream vhost-user proposal: the
`GET_SHMEM_CONFIG` request and `VhostUserMMap` payload follow it, but
`SHMEM_MAP`/`SHMEM_UNMAP` travel on virtio-uml's slave-request socket pair
(slave request ids 5 and 6) instead of the main vhost-user socket. The main
socket is synchronous and already has an interrupt-driven backend-to-frontend
channel here. Only this UML-aware helper negotiates that feature; a generic
upstream backend that advertised `VHOST_USER_PROTOCOL_F_SHMEM` would not yet be
compatible with this transport.

Final test command and evidence are in
[Host-visible verification](#host-visible-verification). The design and the
feature-gap audit are also written in the main workspace's
`docs/virtio-uml-host-visible.md` (untracked; integration belongs to the lead).

## Display and GUI

The ADB-only display path needs no Android app:

- **Helper virtual screen.** Start the helper with
  `UML_GPU_VIRTUAL_SCREEN=1` in 3-argument mode. It creates a memfd of
  `UML_VIDEO_SIZE` (`4096 + 3 * 480*800*4` bytes), maps it as the mailbox and
  creates the frame eventfd. `GET_CONFIG.num_scanouts` becomes 1 and
  `GET_EDID`, `SET_SCANOUT` and `RESOURCE_FLUSH` become available;
  `show()` transfers the shown resource into the mailbox and, with
  `UML_GPU_SCREEN_DUMP`, writes the frame as PPM. The Android 5-argument
  `SCREEN READY` path is unchanged.
- **Kernel VT coexistence.** The `um-arm64-gui-display` branch (based on the
  host-visible `um-arm64` HEAD) has one commit: with `CONFIG_VT=y` the UML
  stdio console registers a dynamically allocated major and the `umltty0..15`
  device names, while the VT keeps tty major 4 and `/dev/tty0..63`. Without
  `CONFIG_VT` the historical major 4 and `/dev/tty0..15` names are unchanged,
  so the VT=n host-visible baseline is not affected. The VT=y kernel is built
  from the page4k + smp + gpu fragments plus
  `config/um-arm64-gpu-vt.config` (EXPERT, VT, VT_CONSOLE off). The kernel
  console is still called `tty0` and continues on fd:1.
- **Guest runtime.** The test rootfs copy is mounted read-only. The session
  makes `/var/log` a tmpfs (Xorg insists on opening its log there before
  parsing `-logfile`), starts a system D-Bus, and runs LightDM with a
  configuration in `/tmp`: autologin the `uml` user into `xfce`, run/state
  under `/tmp`, system-dir Xauthority, and a session wrapper that moves HOME
  and the XDG directories to the tmpfs. `startxfce4` therefore finds
  writable state although the image is read-only. A manual
  `Xorg :0 -novtswitch -sharevts -ac` + `startxfce4` fallback exists for
  diagnosis, but `--gui` only passes when the LightDM path itself succeeds.
- **LightDM fix found by testing.** LightDM's Xorg failed with return 1 before
  starting: `/var/log/Xorg.0.log` is on the read-only image. Mounting a tmpfs
  on `/var/log` and passing `xserver-command=X -core -logfile
  /tmp/lightdm-log/Xorg-ldm.log` fixed it; the logs are pulled back as
  `lightdm.log`, `lightdm-x0.log` and `Xorg-ldm.log`.
- **Evidence.** The host helper's PPM ring is converted to `screen.png`; the
  guest also writes an independent `xfce4-screenshooter` screenshot
  (`xfce-shot.png`), and the runner compares the two. In the final run the
  best scanout frame has 2470 colours and differs from the guest screenshot in
  9423 of 384000 pixels (2.5%): XFCE top panel with clock, desktop icons, a
  bottom panel/dock and an XFCE PolicyKit Agent window. `xrandr` reports
  `Virtual-1 connected 480x800`, D-Bus/systemd are not used for session
  management, and `xfce4-panel`, `xfwm4`, `xfce4-session` and `xfdesktop` are
  running under LightDM.

## Device verification

```sh
cd uml-gpu
ADB="/mnt/d/bootloaderbreak/极光の粗粮17MAX一键解锁bl/adb.exe" \
    ./scripts/run-device-virgl-test.sh --venus --udmabuf-test \
    --logdir "$PWD/build/device-test-venus"
```

The script pushes the helper, library, render server, kernel and probes, boots
the device test rootfs read-only, pulls logs and checks markers. In Venus mode
it reports `RESULT=BLOCKED` (exit 2) when the guest Venus driver reports the
missing kernel parameter; it reports `PASS` when a guest Venus device appears.
With `--host-visible` (and the host-visible kernel) the missing-parameter
outcome is a failure, not `BLOCKED`, because the host-visible region is required
to be present.

### GLES regression (final helper, Venus mode disabled)

```text
RESULT=PASS   (paths under build/device-test/)
GL_RENDERER=virgl (Adreno (TM) 840)
GLES_PROBE_OK=1
PIXEL_CENTER_RGBA=255,0,0,255
PIXEL_CORNER_RGBA=0,0,255,255
```

The full check list includes 4 CPUs, stdio console, read-only rootfs, both
`/dev/dri` nodes, clean UML exit, no panic and no leftover helper.

### Venus mode (official run, final helper)

The helper starts, spawns the render server, and reports:

```text
Venus enabled, render server /data/local/tmp/uml-gpu/virgl-test/virgl_render_server
GPU ready
UDMABUF_TEST_BEGIN=1
UDMABUF_FD_0_PATH=/data/local/tmp/#919964 (deleted)
UDMABUF_FD_0_CREATE=-1 errno=77 (File descriptor in bad state)
UDMABUF_FD_0_CREATE_LIST=-1 errno=77 (File descriptor in bad state)
UDMABUF_TEST_END=1
```

The kernel negotiates `+resource_blob +context_init -host_visible
-blob_alignment` and discovers Venus capset id 4; the GLES probe in the same
boot still passes. The guest Vulkan result is:

```text
VK_CREATE_INSTANCE=0
VK_ENUMERATE_PHYSICAL_DEVICES=-3
VK_PHYSICAL_DEVICE_COUNT=0
MESA-VIRTIO: debug: using DRM device /dev/dri/renderD128
MESA-VIRTIO: debug: one of required kernel params (4 or 9) is missing
[Vulkan Loader] ERROR: setup_loader_term_phys_devs: Failed to detect any valid GPUs
vulkaninfo --summary: ERROR at vulkaninfo.h:249: vkEnumeratePhysicalDevices failed with ERROR_INITIALIZATION_FAILED
```

The guest session still completes, `UMARM_BOOT_OK` appears, 4 CPUs and console
are normal, no panic occurs, and the helper/render server exit cleanly.
`build/device-test-venus/` contains `boot-gpu.out`, `session.log`,
`vk_probe.out/err`, `vulkaninfo.out/err`, `helper.log`, `runner.log`,
`inputs.txt` and the artifact manifest. The earlier GLES-phase logs are kept
under `build/device-test-virgl-dfa8fc4/`.

### GUI / display verification

```sh
cd uml-gpu
ART="$PWD/build/gui/artifacts" \
ADB="/mnt/d/bootloaderbreak/极光の粗粮17MAX一键解锁bl/adb.exe" \
  ./scripts/run-device-virgl-test.sh --gui \
  --kernel "$PWD/../build/gui-artifacts/linux-bionic" \
  --dir /data/local/tmp/uml-gpu-gui \
  --logdir "$PWD/build/device-test-gui-6" --timeout 330
```

`--gui` implies `--host-visible --virtual-screen`: the helper dumps the scanout
PPM ring, the guest runs the KMS/Xorg/LightDM/XFCE path and the runner pulls
`screen.ppm.*`, `screen.png`, `xfce-shot.png`, `Xorg-ldm.log`, `lightdm.log`,
`xorg.out`, `xfce.out`, `Xorg.log` and the guest `session.log`/`dmesg`.
The final run was `RESULT=PASS`; it also re-ran the host-visible compute and
GLES checks in the same boot.

### P0 dma-buf/AHB probes (opt-in)

The P0 results and exact evidence are in
[`docs/p0-dmabuf-probe-results.md`](../docs/p0-dmabuf-probe-results.md).

```sh
cd uml-gpu
./scripts/build-host-caps-probe.sh   # build/p0-host-probe/caps_probe
./scripts/build-prime-probe.sh       # build/p0-probes/prime_probe

# Combined run: --prime-probe adds the guest DRM/PRIME/syncobj probe and
# --gui-vkcube runs vkcube --wsi xcb inside the real Xorg/XFCE session as uml.
ART="$PWD/build/gui/artifacts" \
ADB="/mnt/d/bootloaderbreak/极光の粗粮17MAX一键解锁bl/adb.exe" \
  ./scripts/run-device-virgl-test.sh --gui --prime-probe --gui-vkcube \
  --kernel "$PWD/../build/gui-artifacts/linux-bionic" \
  --dir /data/local/tmp/uml-gpu-gui-p0 \
  --logdir "$PWD/build/device-test-p0" --timeout 420
```

Both options are off by default and add checks only when enabled. The
`--gui-vkcube` test uses test-only udev-equivalent `/dev/dri` permissions
(`card0` group video, `renderD128` group render, mode 660) because the
`/um-init` test session has no udev; the rootfs is read-only and unchanged.

### Host-visible verification

```sh
cd uml-gpu
ART="$PWD/build/host-visible/artifacts" \
ADB="/mnt/d/bootloaderbreak/极光の粗粮17MAX一键解锁bl/adb.exe" \
    ./scripts/run-device-virgl-test.sh --host-visible \
    --kernel ../build/gpu-artifacts-hostvisible/linux-bionic \
    --dir /data/local/tmp/uml-gpu-hv \
    --logdir "$PWD/build/device-test-hostvisible"
```

`--host-visible` implies `--venus`, pushes `vk_compute_probe`, starts the helper
with the host-visible region, and adds the host-visible markers to the checks.
Final result: `RESULT=PASS` (all checks). Runner output:
`build/host-visible-final.log`; device logs: `build/device-test-hostvisible/`
(`runner.log`, `boot-gpu.out`, `helper.log`, `session.log`, `vk_probe.out/err`,
`vk_compute_probe.out/err`, `vulkaninfo.out/err`, `inputs.txt`).

```text
[drm] Host memory window: 0x180000000 +0x40000000
[drm] features: +virgl -edid +resource_blob +host_visible
...
Host-visible region enabled, size 1073741824
SLAVE_REQ_CHANNEL_READY=1
HOST_VISIBLE_MAP=1 resource=11 offset=1183744 size=16384 fd_type=1
HOST_VISIBLE_MAP=1 resource=13 offset=1216512 size=8388608 fd_type=3
...
VK_COMPUTE_PARAM_HOST_VISIBLE=1
VK_COMPUTE_DEVICE_NAME=Virtio-GPU Venus (Adreno (TM) 840)
VK_COMPUTE_CREATE_DEVICE=0
VK_COMPUTE_CREATE_PIPELINE=0
VK_COMPUTE_QUEUE_SUBMIT=0
VK_COMPUTE_WAIT_FENCE=0
VK_COMPUTE_SAMPLE_OUTPUT=16
VK_COMPUTE_MISMATCHES=0
VK_COMPUTE_OK=1
```

Both fd types appeared: SHM (`fd_type=3`, e.g. the 1 MiB and 8 MiB Venus
resources) and dma-buf (`fd_type=1`, the two 16 KiB host-visible buffers of the
compute probe). The probe maps both buffers through the window, writes the
input through one, dispatches the compute shader, waits on a fence and reads
the result through the other. The same boot's GLES probe also passes. A
non-Venus GLES run with the new kernel and helper passed as well:
`build/host-visible-gles-final.log` and
`build/device-test-hostvisible-gles/`. 4 CPUs, stdio console, read-only rootfs,
clean UML exit, no panic, the virtio-gpu unbind workaround and no leftover
helper/render server are all part of the passing checks.

### Host-side diagnostics

- Adreno Vulkan extension probe: `build/venus-evidence/host-vulkan-extensions.log`
  (source `host/vulkan_probe.c`). Device: `Adreno (TM) 840`, API 1.4.295.
  Present: `VK_EXT_external_memory_dma_buf`, `VK_EXT_queue_family_foreign`,
  `VK_ANDROID_external_memory_android_hardware_buffer`,
  `VK_KHR_external_memory_fd`, external semaphore/fence fd, timeline semaphore.
  Absent: `VK_EXT_image_drm_format_modifier`, `VK_EXT_external_memory_host`.
  External buffer properties: OPAQUE_FD features `0x7`; DMA_BUF features `0x6`
  with `exportFrom=0x200` and `compatible=0x200`; AHARDWAREBUFFER features `0x6`.
- UDMABUF positive control: `build/venus-evidence/udmabuf-positive.log` —
  sealed memfd (`F_SEAL_SHRINK`, no `F_SEAL_WRITE`) `UDMABUF_CREATE=5` and
  `UDMABUF_CREATE_LIST=5` succeed.
- UDMABUF parameters: `build/venus-evidence/udmabuf-parameters.log` —
  `size_limit_mb=64`, `list_limit=1024`, shell `ulimit -l=64`. Large blobs will
  need this limit checked; root may need to raise it or split blobs.
- Device handoff check: `build/venus-evidence/device-handoff-check.txt` —
  no leftover `gpu_device`, `virgl_render_server` or `linux-bionic` process.

## Guest Venus blockers

### 1. UML has no host-visible shared-memory region (resolved on the host-visible kernel branch)

**Resolved for the headless Venus path** by the `um-arm64-host-visible` kernel
branch plus this helper's `UML_GPU_HOST_VISIBLE=1`: the guest now reports
`+host_visible` and `VIRTGPU_PARAM_HOST_VISIBLE=1`, and the compute probe passes
(see [Host-visible Venus](#host-visible-venus)). The text below records the
baseline evidence; a kernel without that branch is still blocked.

The guest Mesa 27 Venus driver requires `DRM_VIRTGPU_PARAM_HOST_VISIBLE` or
`DRM_VIRTGPU_PARAM_GUEST_VRAM`. The kernel's `has_host_visible` is set only by
`virtio_get_shm_region()`, which needs `get_shm_region` in the virtio transport;
`arch/um/drivers/virtio_uml.c`'s `virtio_uml_config_ops` does not implement it,
so the value is always 0. The mainline guest kernel's blob validation also
rejects `VIRTGPU_BLOB_MEM_GUEST_VRAM` (4). The guest Mesa log proves this path:

```text
MESA-VIRTIO: debug: one of required kernel params (4 or 9) is missing
```

The helper cannot create the missing transport capability. Host-side AHB,
host Turnip or helper blob support cannot fix this gate; it needs a different
guest transport/kernel capability (or the guest-memory workaround below).

### 2. UML physmem is not a sealed memfd

- Host `/dev/udmabuf` exists and works with a sealed memfd: `UDMABUF_CREATE=5`,
  `UDMABUF_CREATE_LIST=5`.
- The real UML physmem fd (received by the helper via vhost-user) is a tmpfs
  file, e.g. `/data/local/tmp/#919964 (deleted)`. Both ioctls fail with
  `errno=77 (EBADFD)`.
- `arch/um/os-Linux/mem.c` builds this via `create_tmp_file()` ->
  `make_tempfile("/vm_file-XXXXXX")`, not a memfd.

**Minimal kernel direction (not implemented here):** make the UML host-side
physmem a `memfd_create(MFD_CLOEXEC | MFD_ALLOW_SEALING)` file, sized as before,
then add `F_ADD_SEALS(F_SEAL_SHRINK)` (not `F_SEAL_WRITE`), keeping exec-close.
Build it as an independent experimental kernel; do not overwrite the current
baseline. After that, the helper needs to create the guest blob's dmabuf with
`UDMABUF_CREATE_LIST` and import it with
`virgl_renderer_resource_import_blob(blob_mem=GUEST_VRAM, fd_type=DMABUF)`.

### 3. Host Adreno extension gaps

Adreno has dma-buf, AHB and `VK_EXT_queue_family_foreign`, but no
`VK_EXT_image_drm_format_modifier` or `VK_EXT_external_memory_host`. The init
failure above is **not** caused by these gaps; don't attribute the missing
device to `VK_EXT_image_drm_format_modifier`. The image-modifier gap matters to
the later image/dma-buf scanout path. Appine's AHB-over-dma-buf decoder targets
a host without dma-buf at all and its guest uses a custom Rust DRM kernel with
host-visible blobs; it is not a drop-in solution here. Host Turnip would supply
the missing image modifier, but it does not address the UML host-visible /
sealed-memfd prerequisite and would require a separate bionic Mesa build. Neither
was implemented in this round.

### 4. Planned guest-memory workaround (not started; superseded)

This was the sealed-memfd/guest-vram plan from the previous phase. The
2027-01-01 decision chose the standard host-visible path instead; the plan
below is kept only as historical context and was not implemented.

Pending the experimental sealed-memfd kernel, verify the new physmem fd works
with UDMABUF, then:

1. Guest temporary LD_PRELOAD shim for DRM ioctls:
   `VIRTGPU_GETPARAM` parameter 9 (GUEST_VRAM) returns nonzero; and
   `VIRTGPU_RESOURCE_CREATE_BLOB` rewrites `blob_mem` 4 (GUEST_VRAM) to 1
   (GUEST), and HOST3D (2) with `blob_id=0` to GUEST (1). No Mesa rebuild
   initially and no canonical-rootfs change.
2. Host helper: map guest blob memory entries to the UML memfd offsets, create a
   dmabuf with `UDMABUF_CREATE_LIST`, and call
   `virgl_renderer_resource_import_blob` with GUEST_VRAM/DMABUF. This code is
   not in the helper yet.
3. Do not advertise `VIRTIO_GPU_F_BLOB_ALIGNMENT`; the shim's param 9 result
   would otherwise collide with Mesa's GUEST_VRAM fallback.
4. Then validate `vkCreateInstance`/`vkCreateDevice`, follow with a draw or
   compute and readback, keeping the unbind shutdown workaround and checking
   no helper/render-server leftovers.

## Known issues and limits

### 7.3.1 poweroff double-unplug

Without the guest unbind workaround, `virtio_gpu_shutdown()` and
`virtio_gpu_remove()` both call `drm_dev_unplug()`; the second call panics in
`drm_client_sysrq_unregister()` (LIST_POISON). The tested session unbinds
`virtio0` before poweroff; the final logs show no panic. This is unchanged from
the VirGL phase; no kernel source was modified.

### Display, input and remaining Venus work

Scanout, EDID, KMS, `/dev/fb0`, Xorg modesetting and LightDM-autologin-XFCE are
now verified (see [Display and GUI](#display-and-gui)). On the host-visible
kernel branch guest Venus reaches `vkCreateDevice`, a compute pipeline, a
fenced queue submission and a checked readback. Still untested or
unimplemented:

- input (`VIRTIO_INPUT` off, no helper input path); the X session has no
  keyboard/pointer devices;
- WSI/`vkcube --wsi display` with a real scanout; dma-buf/PRIME zero-copy
  presentation; the host lacks `VK_EXT_image_drm_format_modifier` and guest
  Venus does not expose it (nor AHB);
- the guest virtio-gpu supports DRM timeline syncobj, but this round only
  explicitly checked a fence, not a timeline semaphore path;
- host Turnip, AHB emulation, `virgl_renderer_resource_import_blob` and
  UDMABUF-based host memory import were not needed and remain pending;
- Android app integration: the 5-argument screen path is untouched but not
  tested over ADB; app/SELinux permissions, AHardwareBuffer screen creation and
  a generic vhost-user hostmem backend remain pending.

`UML_GPU_UDMABUF_TEST` is diagnostic only and is not part of the host-visible
path.

### Host-visible implementation limits

- The transport supports shmids 0..3 and picks the guest window address itself;
  `phys_mapping_add()` covers only guest physical ranges backed by fds.
- The host-visible window is not RAM: guest user access works through UML's
  stub mmap, but guest kernel direct-map access to that window is not provided.
- Blob mappings are ordered by a synchronous slave-request ack (5 s timeout)
  from the helper. A guest that cannot service the slave request stall can
  block command processing; this was not observed.
- Only `DMABUF` and `SHM` fds are accepted. Opaque fds are rejected.
- Guest pgprot caching hints (`map_info`) do not change how the host maps the
  dma-buf/shm; observed host-visible memory was coherent.
- `VIRTIO_GPU_F_BLOB_ALIGNMENT` remains unadvertised.
- `SHMEM_MAP`/`SHMEM_UNMAP` travel on the slave-request channel, so the helper
  is UML-specific. A future standard vhost-user-gpu hostmem backend would need
  main-socket (or equivalent) support in virtio-uml.
