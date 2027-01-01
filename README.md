# linux7.3.1-uml-gpu

Android host-side **VirGL / OpenGL ES** and **Venus / Vulkan** bridge for a UML
guest's virtio-gpu, with build and device-test tooling for LinuxOnAndroid.

## Current status (2027-01-01)

| Area | Status |
| --- | --- |
| Host helper, GLES/VirGL | **Verified** end-to-end; the final Venus-enabled helper was re-tested in GLES mode. |
| Host helper, Venus/Vulkan | **Implemented and starts**: virglrenderer 1.3.0 built with `-Dvenus=true -Dvulkan-dload=true`; render server, Venus capset id 4, blob/UUID/context-init features and per-context fences are in place. |
| Guest Vulkan | **Blocked by the UML kernel**, not by the helper or host Vulkan. `vkCreateInstance=0`; `vkEnumeratePhysicalDevices=-3`; `MESA-VIRTIO: one of required kernel params (4 or 9) is missing`; no physical device. |
| Guest physmem -> host dmabuf | **Blocked**: host `/dev/udmabuf` and sealed memfds work, but UML physmem is a tmpfs file, so `UDMABUF_CREATE` / `UDMABUF_CREATE_LIST` fail with `EBADFD` (77). |
| Host Vulkan | Adreno 840, Vulkan 1.4.295. Has dma-buf, `VK_EXT_queue_family_foreign`, AHB, external-fd/fence/semaphore; lacks `VK_EXT_image_drm_format_modifier` and `VK_EXT_external_memory_host`. |
| Display / GUI / input | Not implemented or tested. |

The helper now negotiates:

```text
[drm] features: +virgl -edid +resource_blob -host_visible
[drm] features: +context_init -blob_alignment
[drm] number of cap sets: 3
[drm] cap set 0: id 1, max-version 1, max-size 308
[drm] cap set 1: id 2, max-version 2, max-size 1408
[drm] cap set 2: id 4, max-version 0, max-size 160
```

`-host_visible` is a UML transport limitation, not a helper feature that can be
patched out: `arch/um/drivers/virtio_uml.c` has no `get_shm_region` callback.
The guest Mesa Venus driver requires `DRM_VIRTGPU_PARAM_HOST_VISIBLE` or
`DRM_VIRTGPU_PARAM_GUEST_VRAM`; this kernel has neither. See
[Guest Venus blockers](#guest-venus-blockers) for the detailed evidence.

## Tested configuration

| Item | Value |
| --- | --- |
| Phone | Xiaomi `2605EPN8EC` (`byron`), Android 17, arm64-v8a, Adreno 840, rooted |
| Host kernel | 6.12.69-android16-6-g43b5ab7e247d-abogki561813157-4k |
| ADB | serial `595c95a1` (Windows `adb.exe` 1.0.41 / 35.0.0) |
| Host helper | Android bionic, NDK r30, clang 21.0.0, `ANDROID_API=29` |
| Guest kernel | `build/gpu-artifacts-vtoff/linux-bionic`, SHA256 `851f7d4ff9d54cc2c6fea8766d729dd20c8096f4a6fd5511f12fae5a2e8d70fb` |
| Guest rootfs | device-side test copy `/data/local/tmp/armbian.ext4`, Armbian 26.11.11 XFCE (Mesa 27), mounted **read-only** |
| Boot | `mem=512M ncpus=4 seccomp=on`, `/um-init`, hostfs session, no Xorg/systemd |
| Host UDMABUF | `/dev/udmabuf` 10:258, `size_limit_mb=64`, `list_limit=1024`, shell `ulimit -l=64` |

The device test rootfs and the host workspace's canonical
`rootfs/armbian/armbian.ext4` are not modified. No host apt/apt-get was used.
No kernel source or existing kernel artifact was changed in this phase.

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
  build-host-vulkan-probe.sh    NDK host Vulkan extension probe
  build-udmabuf-probe.sh        NDK host UDMABUF positive control
  run-device-virgl-test.sh      ADB device test; --venus for the Venus path
  device/
    run-gpu.sh                  device helper + UML launcher (Venus mode aware)
    session-init.sh             guest hostfs session (GLES + optional Vulkan)
guest/
  gles_probe.c                  surfaceless EGL/GLES2 pixel-readback probe
  vk_probe.c                    guest Vulkan instance/device probe
patches/
  virglrenderer-android-egl.patch   upstream virglrenderer Android patch
  uml-android-venus.patch           local helper Venus/blob/fence patch
host/
  vulkan_probe.c                host Adreno extension enumeration
  udmabuf_probe.c               host sealed-memfd UDMABUF positive control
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
./scripts/build-host-vulkan-probe.sh
./scripts/build-udmabuf-probe.sh
```

`build-android.sh` fetches the pinned sources, applies the two patches (the
upstream virglrenderer patch and the local helper patch), configures
virglrenderer with:

```text
-Dplatforms=egl -Dvenus=true -Dvulkan-dload=true -Dbuildtype=release
-Dcheck-gl-errors=false -Dc_link_args=-Wl,-z,max-page-size=16384
```

and builds `src/libvirglrenderer.so` plus `server/virgl_render_server`, then
compiles the patched helper. Venus/Vulkan is loaded at runtime via
`dlopen("libvulkan.so.1")`/`libvulkan.so`; no `libvulkan` NEEDED entry is added.

### Artifacts

All are under `build/artifacts/` (not committed):

| Artifact | Size | SHA256 |
| --- | ---: | --- |
| `gpu_device` | 30,360 B | `511485b659e72d76793a9f9524bdf4bc4c95f104f3e18467834f595d43130a3a` |
| `libvirglrenderer.so` | 4,050,208 B | `5489b7c2cc12520a17884c3b4f6af7432777e63f6d513438bbc716d1a4e91ad6` |
| `virgl_render_server` | 2,429,624 B | `ef9d8dcd16b4f22706847e454cfc28a7caa69608a2d7cdfbdee0befc699ceb75` |
| `gles_probe` | 72,360 B | `fece52513f8adf621f3c432e3119a10d187226858182603cd1b44e5fc73356e0` |
| `vk_probe` | 71,144 B | `a9fcbc08fd29580f6348eb04792a08eca0cfbe802a293c2074fe7c466836b7e6` |
| `udmabuf_probe` | 8,384 B | `3ca6ca47c14b0679768a0e6702958055f735657121d522ec6ef7c2f2ff8d6936` |
| `host_vulkan_probe` | 11,728 B | `bc6a6bd82ac3a8e7e460b074fbb7b9aebc8fa103cc32a1a52930278309fe5f4f` |

`build/artifacts/MANIFEST.txt` records the NDK, commits, flags, both patch
hashes and the three host-helper hashes; `SHA256SUMS` mirrors them. The helper
library's ELF dependencies remain `libm.so`, `libdl.so`, `libc.so`; the render
server has no libvirglrenderer NEEDED (it carries the renderer code) and needs
`RENDER_SERVER_EXEC_PATH`.

## Helper interface and Venus mode

```text
gpu_device LIBRARY SOCKET [SCREEN READY]
```

- `LIBRARY`: path to `libvirglrenderer.so`.
- `SOCKET`: vhost-user Unix socket that UML connects to.
- `SCREEN READY`: optional Android shared-memory screen fd and frame eventfd
  (upstream app's 5-argument screen mode). Only the 3-argument headless mode
  was tested; no scanouts, no EDID, `[drm] KMS disabled`, no `/dev/fb0`.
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
missing kernel parameter; it will report `PASS` if a guest Venus device appears.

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

### 1. UML has no host-visible shared-memory region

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

### 4. Planned guest-memory workaround (not started)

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

### Display, input and guest Venus

Headless only; no scanouts, no `/dev/fb0`, no Xorg/LightDM/XFCE. Venus guest
Vulkan has not reached `vkCreateDevice` or a draw/compute result because of the
kernel gates above. Host Turnip, AHB emulation, `virgl_renderer_resource_import_blob`,
UDMABUF-based host memory import and the guest LD_PRELOAD shim remain pending.
`UML_GPU_UDMABUF_TEST` is diagnostic only.
