# Patches

## `virglrenderer-android-egl.patch`

Verbatim copy of `android/virgl.patch` from
[abhishek-raj/uml-android](https://github.com/abhishek-raj/uml-android) at
commit `cdcdfc9ecf186b6cae02a4975e429781590bc15d`, SHA256
`e48a5d2e8939953911c1756301b71cf61a9dd53ffc1ccbd9ee4d535e5140a27b`.

`scripts/fetch-deps.sh` verifies that the fetched upstream file has the same
hash as this copy. `scripts/build-android.sh` applies it once with `patch -p1`
to virglrenderer commit `ca50e008863837e094747a69974dde3ae148aeaa` (1.3.0).

It links libepoxy as a static subproject, uses Android's default EGL display
without GBM, disables the Adreno dual-source-blend and implicit-MSAA features,
and enables integer shader inputs for GLES. The upstream patch is unchanged
locally. See `THIRD_PARTY_LICENSES.md` for the upstream licensing status of the
helper files.

## `uml-android-venus.patch`

Local patch against `android/gpu_device.c` and `android/virgl.h` from the same
upstream commit `cdcdfc9ecf186b6cae02a4975e429781590bc15d`, SHA256
`a6b948fb8eb7d097460d008ef570e4f0269d0c0b9f09741de54c2e119dd89fbb`.

`scripts/fetch-deps.sh` verifies this hash and the pinned upstream file hashes.
`scripts/build-android.sh` copies the three needed upstream files into a build
directory and applies this patch with `patch -p1`; the fetched upstream tree
stays pristine.

The patch adds:

- `UML_GPU_VENUS=1`: enables `VIRGL_RENDERER_VENUS`,
  `VIRGL_RENDERER_RENDER_SERVER`, `VIRGL_RENDERER_THREAD_SYNC` and
  `VIRGL_RENDERER_ASYNC_FENCE_CB`;
- negotiation of `VIRTIO_GPU_F_RESOURCE_UUID`, `VIRTIO_GPU_F_RESOURCE_BLOB` and
  `VIRTIO_GPU_F_CONTEXT_INIT`, and the Venus capset id 4;
- blob create/map/unmap, UUID assignment, `context_init` context creation, and
  blob memory used for Venus;
- per-context timeline fences for commands with
  `VIRTIO_GPU_FLAG_INFO_RING_IDX` (and legacy ctx0 fences otherwise), with an
  async-safe callback queue;
- render server path handling and cleanup, plus the opt-in
  `UML_GPU_UDMABUF_TEST=1` diagnostic for the received vhost-user memory fds.

`VIRTIO_GPU_F_BLOB_ALIGNMENT` is deliberately not advertised. The host helper
does not yet implement `virgl_renderer_resource_import_blob`; that path is
pending the sealed-memfd physmem kernel. The patch's new code is MIT-licensed;
the base upstream files retain the licensing ambiguity noted in
`THIRD_PARTY_LICENSES.md`.

## `uml-android-host-visible.patch`

Local patch applied after the Venus patch, against the resulting
`android/gpu_device.c` and `android/virgl.h`, SHA256
`f359765656fb7b9dfe72965563be5c48621cbf962c06b7125b2d3c8bdcc8440c`.

`UML_GPU_HOST_VISIBLE=1` (with `UML_GPU_VENUS=1`) adds:

- `VHOST_USER_PROTOCOL_F_SLAVE_REQ` and `VHOST_USER_PROTOCOL_F_SHMEM` to the
  advertised protocol features and answers `VHOST_USER_GET_SHMEM_CONFIG`
  (request 44) with one region at shmid 1
  (`VIRTIO_GPU_SHM_ID_HOST_VISIBLE`); size is
  `UML_GPU_HOST_VISIBLE_MB` (default 1024);
- `SET_SLAVE_REQ_FD` handling and a slave-request sender that passes a blob fd
  with `SLAVE_SHMEM_MAP` (slave request 5, `VhostUserMMap` payload,
  `MESSAGE_NEED_REPLY`) and asks the guest to drop it with
  `SLAVE_SHMEM_UNMAP` (slave request 6);
- blob bookkeeping from `RESOURCE_CREATE_BLOB`; on `RESOURCE_MAP_BLOB` it
  exports the blob with `virgl_renderer_resource_export_blob` and hands a
  `DMABUF` or `SHM` fd to the guest instead of mapping it locally; an `OPAQUE`
  fd is rejected;
- `VIRGL_RENDERER_USE_EXTERNAL_BLOB` in host-visible mode.

The helper waits for the guest's ack before completing `RESOURCE_MAP_BLOB`,
which orders the guest-side mapping registration before the guest can mmap.
The matching guest changes live in the `um-arm64-host-visible` kernel branch
(`virtio_uml` shared-memory region, slave-request fd handling and a
phys-mapping registry in `arch/um/kernel/physmem.c`).

## `uml-android-virtual-screen.patch`

Local patch applied after the host-visible patch, against the resulting
`android/gpu_device.c`, SHA256
`5d171ac37114c26fd9afb353a1d85aca7a07bcae7cc6563e8f640775f56df9b4`.

It adds two opt-in variables that leave the 3-argument headless helper and the
5-argument Android app screen unchanged:

- `UML_GPU_VIRTUAL_SCREEN=1`: in 3-argument mode the helper creates its own
  `UML_VIDEO_SIZE` mailbox (a memfd, mapped as `screen`) and a frame eventfd, so
  `GET_CONFIG.num_scanouts` becomes 1, `GET_EDID`/`SET_SCANOUT`/`RESOURCE_FLUSH`
  are enabled and an ADB-only test has a scanout without the Android app.  The
  existing 5-argument `gpu_device LIBRARY SOCKET SCREEN_FD READY_FD` path is
  untouched.
- `UML_GPU_SCREEN_DUMP=<path>`: after every shown frame, atomically write the
  composed 480x800 mailbox frame as a binary PPM (P6, RGB) to `<path>`, for
  frame evidence pulled over ADB.  It also works with the 5-argument screen.
  Errors are printed as `SCREEN_DUMP_FAILED=...`; the frame count is printed on
  exit as `SCREEN_DUMP_FRAMES=<n>`.

The helper still passes every guest command through the standard
host-visible/Venus code; only the source of the scanout mailbox and the PPM
dump are new.
