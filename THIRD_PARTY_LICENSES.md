# Third-party components and licenses

This repository contains build/run scripts, guest probes, host probes, a
verbatim copy of one upstream virglrenderer patch, and a local patch against
the pinned upstream helper. It does **not** contain the upstream helper source
tree, virglrenderer, libepoxy, Meson or the Android NDK.
`scripts/fetch-deps.sh` fetches the pinned revisions into the git-ignored
`build/` directory at build time.

Original files in this repository are MIT-licensed (see `LICENSE`). The
third-party component below retains its own terms; the repository MIT license
does not replace or override it.

| Component | Pinned revision | License | How it is used here |
| --- | --- | --- | --- |
| abhishek-raj/uml-android | `cdcdfc9ecf186b6cae02a4975e429781590bc15d` | **No top-level LICENSE file**; README states the kernel/stub are GPL-2.0-only (Linux syscall exception) and Haven's passt patches are GPL-2.0. `android/uml_mailbox.h` carries `SPDX-License-Identifier: GPL-2.0-only`. The GPU helper files used here (`android/gpu_device.c`, `android/virgl.h`, `android/virgl.patch`, `build-virgl.sh`, `toolchain.sh`) have no explicit SPDX or copyright header. | Helper source and its Android virglrenderer patch are fetched at the pinned commit. The upstream virglrenderer patch and the local helper patch (`patches/uml-android-venus.patch`) are copied with provenance. No compiled helper is committed. |
| virglrenderer (Mesa project) | 1.3.0, commit `ca50e008863837e094747a69974dde3ae148aeaa` | MIT (`COPYING` in the source tree) | Fetched at build time; patched with the pinned Android EGL patch and built with Venus (`-Dvenus=true -Dvulkan-dload=true`). Both `libvirglrenderer.so` and `virgl_render_server` are built locally and not committed. The build copies `COPYING` to `build/artifacts/licenses/COPYING-virglrenderer`. |
| libepoxy | 1.5.10 | MIT | Fetched as a tarball, extracted into the virglrenderer `subprojects/libepoxy` directory, linked statically. The build copies its `COPYING` to `build/artifacts/licenses/COPYING-libepoxy`. |
| Meson | 1.13.1 (Python wheel) | Apache-2.0 | Build tool only. Fetched, unpacked and run with `PYTHONPATH`; not linked into or shipped with the helper. |
| Android NDK r30 | Clang 21.0.0 | Android NDK license | Build tool only; not redistributed. |
| Linux/UML kernel | 7.3.1 `a047b53f9200` (VT=n GPU build) | GPL-2.0-only with Linux syscall exception | Guest kernel; built and kept in the main workspace, not in this repository. |

The original source in `guest/`, `host/` and `scripts/` is MIT-licensed
(`LICENSE`). The compiled probes are not committed. `guest/vk_probe.c` and
`host/vulkan_probe.c` compile against Vulkan headers supplied by the host build
environment; those Khronos headers are not copied into this repository.

## abhishek-raj/uml-android licensing note

At the pinned commit the repository has no `LICENSE` or `COPYING` file. Its
README only names GPL-2.0 for the kernel/stub and Haven's passt patches. The
GPU helper and `android/virgl.patch` do not state a license. They are used here
as a pinned upstream dependency at the project lead's request, with full
attribution and file hashes. **Clarify the helper's license with the upstream
author before redistributing compiled helper binaries.** The helper source is
not copied into this repository. The local helper patch in
`patches/uml-android-venus.patch` adds functionality under the project's MIT
license; its base remains the pinned upstream source under the licensing status
described above.
