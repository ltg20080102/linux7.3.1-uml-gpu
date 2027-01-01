/* SPDX-License-Identifier: MIT */
/*
 * Guest-side DRM/PRIME/syncobj probe for the virtio-gpu test guest.
 *
 * It uses raw DRM ioctls against /dev/dri/card0 and /dev/dri/renderD128, so
 * the read-only rootfs needs no development packages.  The probe records the
 * exact ioctl return/errno for each step; it never guesses about support.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <drm/drm.h>
#include <drm/virtgpu_drm.h>
#include <linux/dma-buf.h>

/* virtio-gpu exposes these through the virgl format namespace. */
#define PROBE_FORMAT_R8G8B8A8_UNORM 67
#define PROBE_VIRGL_BIND_RENDER_TARGET (1u << 1)
#define PROBE_VIRGL_BIND_SAMPLER_VIEW (1u << 3)

static int card = -1;
static int render = -1;

static void section(const char *name) {
    printf("\n== %s ==\n", name);
    fflush(stdout);
}

static void open_nodes(void) {
    section("DRM nodes");
    card = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    printf("OPEN /dev/dri/card0 fd=%d errno=%d(%s)\n", card,
           card < 0 ? errno : 0, card < 0 ? strerror(errno) : "ok");
    render = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    printf("OPEN /dev/dri/renderD128 fd=%d errno=%d(%s)\n", render,
           render < 0 ? errno : 0, render < 0 ? strerror(errno) : "ok");
    printf("PROBE_UID=%u\n", (unsigned)getuid());
}

static void show_fdinfo(const char *label, int fd) {
    char path[64], buf[1024];
    snprintf(path, sizeof(path), "/proc/self/fdinfo/%d", fd);
    int f = open(path, O_RDONLY | O_CLOEXEC);
    if (f < 0) {
        printf("FDINFO %s open_errno=%d\n", label, errno);
        return;
    }
    ssize_t n = read(f, buf, sizeof(buf) - 1);
    close(f);
    if (n < 0) n = 0;
    buf[n] = '\0';
    for (ssize_t i = 0; i < n; ++i)
        if (buf[i] == '\n') buf[i] = '|';
    printf("FDINFO %s %s\n", label, buf);
}

static void drm_info(void) {
    section("DRM version/capabilities");
    char name[64] = {0}, date[64] = {0}, desc[256] = {0};
    struct drm_version ver;
    memset(&ver, 0, sizeof(ver));
    ver.name_len = sizeof(name);
    ver.name = name;
    ver.date_len = sizeof(date);
    ver.date = date;
    ver.desc_len = sizeof(desc);
    ver.desc = desc;
    errno = 0;
    int r = ioctl(card, DRM_IOCTL_VERSION, &ver);
    printf("DRM_VERSION rc=%d errno=%d major=%d minor=%d patch=%d name=%s "
           "date=%s desc=%s\n",
           r, r ? errno : 0, ver.version_major, ver.version_minor,
           ver.version_patchlevel, name, date, desc);

    const struct {
        const char *name;
        uint64_t cap;
    } caps[] = {
        {"DUMB_BUFFER", DRM_CAP_DUMB_BUFFER},
        {"PRIME", DRM_CAP_PRIME},
        {"SYNCOBJ", DRM_CAP_SYNCOBJ},
        {"SYNCOBJ_TIMELINE", DRM_CAP_SYNCOBJ_TIMELINE},
    };
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); ++i) {
        struct drm_get_cap cap = {.capability = caps[i].cap};
        errno = 0;
        r = ioctl(card, DRM_IOCTL_GET_CAP, &cap);
        printf("DRM_CAP %s rc=%d errno=%d value=0x%llx\n", caps[i].name, r,
               r ? errno : 0, (unsigned long long)cap.value);
    }
}

static void virtgpu_params(void) {
    section("virtio-gpu parameters/capsets");
    static const struct {
        const char *name;
        uint64_t param;
    } params[] = {
        {"3D_FEATURES", VIRTGPU_PARAM_3D_FEATURES},
        {"CAPSET_QUERY_FIX", VIRTGPU_PARAM_CAPSET_QUERY_FIX},
        {"RESOURCE_BLOB", VIRTGPU_PARAM_RESOURCE_BLOB},
        {"HOST_VISIBLE", VIRTGPU_PARAM_HOST_VISIBLE},
        {"CROSS_DEVICE", VIRTGPU_PARAM_CROSS_DEVICE},
        {"CONTEXT_INIT", VIRTGPU_PARAM_CONTEXT_INIT},
        {"SUPPORTED_CAPSET_IDs", VIRTGPU_PARAM_SUPPORTED_CAPSET_IDs},
        {"EXPLICIT_DEBUG_NAME", VIRTGPU_PARAM_EXPLICIT_DEBUG_NAME},
        {"BLOB_ALIGNMENT", VIRTGPU_PARAM_BLOB_ALIGNMENT},
    };
    for (size_t i = 0; i < sizeof(params) / sizeof(params[0]); ++i) {
        uint64_t value = 0;
        struct drm_virtgpu_getparam gp = {
            .param = params[i].param,
            .value = (uint64_t)(uintptr_t)&value,
        };
        errno = 0;
        int r = ioctl(card, DRM_IOCTL_VIRTGPU_GETPARAM, &gp);
        printf("VIRTGPU_PARAM %s rc=%d errno=%d value=0x%llx\n", params[i].name,
               r, r ? errno : 0, (unsigned long long)value);
    }

    unsigned char caps[8192];
    for (uint32_t id = 1; id <= 7; ++id) {
        memset(caps, 0, sizeof(caps));
        struct drm_virtgpu_get_caps gc = {
            .cap_set_id = id,
            .cap_set_ver = 0,
            .addr = (uint64_t)(uintptr_t)caps,
            .size = sizeof(caps),
        };
        errno = 0;
        int r = ioctl(card, DRM_IOCTL_VIRTGPU_GET_CAPS, &gc);
        printf("VIRTGPU_CAPS id=%u rc=%d errno=%d ver=%u size=%u\n", id, r,
               r ? errno : 0, gc.cap_set_ver, gc.size);
    }
}

static uint32_t pattern_for(unsigned int i) {
    return 0x10203040u + i * 0x01010101u;
}

static void prime_export_import(const char *label, uint32_t handle,
                                struct drm_prime_handle *exported,
                                struct drm_prime_handle *imported) {
    memset(exported, 0, sizeof(*exported));
    memset(imported, 0, sizeof(*imported));
    exported->handle = handle;
    exported->flags = DRM_CLOEXEC | DRM_RDWR;
    exported->fd = -1;
    errno = 0;
    int r = ioctl(card, DRM_IOCTL_PRIME_HANDLE_TO_FD, exported);
    printf("PRIME_EXPORT %s handle=%u rc=%d errno=%d fd=%d\n", label, handle, r,
           r ? errno : 0, exported->fd);
    if (r || exported->fd < 0) return;

    struct stat st;
    if (fstat(exported->fd, &st) == 0)
        printf("PRIME_FSTAT %s mode=0%o size=%lld\n", label, st.st_mode,
               (long long)st.st_size);
    else
        printf("PRIME_FSTAT %s rc=-1 errno=%d\n", label, errno);
    show_fdinfo(label, exported->fd);

    struct dma_buf_sync sync = {.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW};
    errno = 0;
    r = ioctl(exported->fd, DMA_BUF_IOCTL_SYNC, &sync);
    printf("DMA_BUF_SYNC_START %s rc=%d errno=%d\n", label, r,
           r ? errno : 0);
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW;
    errno = 0;
    r = ioctl(exported->fd, DMA_BUF_IOCTL_SYNC, &sync);
    printf("DMA_BUF_SYNC_END %s rc=%d errno=%d\n", label, r, r ? errno : 0);

    int dupfd = dup(exported->fd);
    imported->fd = dupfd;
    imported->flags = DRM_CLOEXEC | DRM_RDWR;
    errno = 0;
    r = dupfd < 0 ? -1 : ioctl(card, DRM_IOCTL_PRIME_FD_TO_HANDLE, imported);
    printf("PRIME_IMPORT %s rc=%d errno=%d handle=%u same_as_exported=%d\n",
           label, r, r ? errno : 0, imported->handle,
           imported->handle == handle);
    if (dupfd >= 0) close(dupfd);
    imported->fd = -1;
}

static void close_gem(uint32_t handle) {
    if (handle == 0) return;
    struct drm_gem_close close = {.handle = handle};
    int r = ioctl(card, DRM_IOCTL_GEM_CLOSE, &close);
    printf("GEM_CLOSE handle=%u rc=%d errno=%d\n", handle, r, r ? errno : 0);
}

static void test_dumb_prime(void) {
    section("GEM dumb -> PRIME -> import");
    struct drm_mode_create_dumb dumb = {
        .height = 64,
        .width = 64,
        .bpp = 32,
    };
    errno = 0;
    int r = ioctl(card, DRM_IOCTL_MODE_CREATE_DUMB, &dumb);
    printf("DUMB_CREATE rc=%d errno=%d handle=%u pitch=%u size=%llu\n", r,
           r ? errno : 0, dumb.handle, dumb.pitch,
           (unsigned long long)dumb.size);
    if (r) return;

    struct drm_mode_map_dumb map = {.handle = dumb.handle};
    errno = 0;
    r = ioctl(card, DRM_IOCTL_MODE_MAP_DUMB, &map);
    printf("DUMB_MAP rc=%d errno=%d offset=%llu\n", r, r ? errno : 0,
           (unsigned long long)map.offset);
    void *p = MAP_FAILED;
    if (!r)
        p = mmap(NULL, dumb.size, PROT_READ | PROT_WRITE, MAP_SHARED, card,
                 map.offset);
    printf("DUMB_MMAP ptr=%p errno=%d\n", p, p == MAP_FAILED ? errno : 0);
    if (p == MAP_FAILED) {
        close_gem(dumb.handle);
        return;
    }
    uint32_t *words = p;
    for (unsigned int i = 0; i < dumb.size / 4; ++i) words[i] = pattern_for(i);

    struct drm_prime_handle exported, imported;
    prime_export_import("dumb", dumb.handle, &exported, &imported);

    if (imported.handle != 0) {
        struct drm_mode_map_dumb imap = {.handle = imported.handle};
        errno = 0;
        r = ioctl(card, DRM_IOCTL_MODE_MAP_DUMB, &imap);
        printf("PRIME_IMPORT_MAP rc=%d errno=%d offset=%llu\n", r,
               r ? errno : 0, (unsigned long long)imap.offset);
        void *ip = MAP_FAILED;
        if (!r)
            ip = mmap(NULL, dumb.size, PROT_READ | PROT_WRITE, MAP_SHARED, card,
                      imap.offset);
        printf("PRIME_IMPORT_MMAP ptr=%p errno=%d\n", ip,
               ip == MAP_FAILED ? errno : 0);
        if (ip != MAP_FAILED) {
            uint32_t *iw = ip;
            unsigned int mismatches = 0;
            for (unsigned int i = 0; i < dumb.size / 4; ++i)
                if (iw[i] != pattern_for(i)) ++mismatches;
            printf("PRIME_IMPORT_READBACK_WORDS=%u mismatches=%u first=0x%08x "
                   "expected=0x%08x\n",
                   (unsigned int)(dumb.size / 4), mismatches, iw[0],
                   pattern_for(0));
            /* Write through the imported mapping and read through the
             * original mapping to prove the buffer is shared. */
            iw[1] = 0xCAFEBABEu;
            printf("PRIME_IMPORT_SHARED_WRITE original_word1=0x%08x "
                   "expected=0xcafebabe\n",
                   words[1]);
            munmap(ip, dumb.size);
        }
        if (imported.handle != dumb.handle) close_gem(imported.handle);
    }
    if (exported.fd >= 0) close(exported.fd);
    munmap(p, dumb.size);
    struct drm_mode_destroy_dumb destroy = {.handle = dumb.handle};
    errno = 0;
    r = ioctl(card, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
    printf("DUMB_DESTROY handle=%u rc=%d errno=%d\n", dumb.handle, r,
           r ? errno : 0);
}

static void test_virgl_resource_prime(void) {
    section("virtio-gpu 3D resource -> PRIME -> import");
    struct drm_virtgpu_resource_create rc = {
        .target = 2, /* PIPE_TEXTURE_2D */
        .format = PROBE_FORMAT_R8G8B8A8_UNORM,
        .bind = PROBE_VIRGL_BIND_RENDER_TARGET | PROBE_VIRGL_BIND_SAMPLER_VIEW,
        .width = 64,
        .height = 64,
        .depth = 1,
        .array_size = 1,
        .last_level = 0,
        .nr_samples = 0,
        .flags = 0,
    };
    errno = 0;
    int r = ioctl(card, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE, &rc);
    printf("VIRGL_RESOURCE_CREATE rc=%d errno=%d bo_handle=%u res_handle=%u "
           "size=%u stride=%u\n",
           r, r ? errno : 0, rc.bo_handle, rc.res_handle, rc.size, rc.stride);
    if (r) return;
    struct drm_virtgpu_resource_info ri = {.bo_handle = rc.bo_handle};
    errno = 0;
    r = ioctl(card, DRM_IOCTL_VIRTGPU_RESOURCE_INFO, &ri);
    printf("VIRGL_RESOURCE_INFO rc=%d errno=%d bo_handle=%u res_handle=%u "
           "size=%u blob_mem=%u\n",
           r, r ? errno : 0, ri.bo_handle, ri.res_handle, ri.size, ri.blob_mem);

    struct drm_prime_handle exported, imported;
    prime_export_import("virgl_resource", rc.bo_handle, &exported, &imported);
    if (imported.handle != 0 && imported.handle != rc.bo_handle)
        close_gem(imported.handle);
    if (exported.fd >= 0) close(exported.fd);
    close_gem(rc.bo_handle);
}

static void test_host3d_blob_prime(const char *label, uint32_t blob_mem,
                                   uint32_t blob_flags, uint64_t blob_id) {
    section(label);
    struct drm_virtgpu_resource_create_blob blob = {
        .blob_mem = blob_mem,
        .blob_flags = blob_flags,
        .size = 4096,
        .blob_id = blob_id,
    };
    errno = 0;
    int r = ioctl(card, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &blob);
    printf("BLOB_CREATE %s blob_mem=0x%x flags=0x%x blob_id=0x%llx rc=%d "
           "errno=%d bo_handle=%u res_handle=%u\n",
           label, blob_mem, blob_flags, (unsigned long long)blob_id, r,
           r ? errno : 0, blob.bo_handle, blob.res_handle);
    if (r) return;
    struct drm_virtgpu_resource_info ri = {.bo_handle = blob.bo_handle};
    errno = 0;
    r = ioctl(card, DRM_IOCTL_VIRTGPU_RESOURCE_INFO, &ri);
    printf("BLOB_INFO %s rc=%d errno=%d bo_handle=%u res_handle=%u size=%u "
           "blob_mem=%u\n",
           label, r, r ? errno : 0, ri.bo_handle, ri.res_handle, ri.size,
           ri.blob_mem);

    struct drm_prime_handle exported, imported;
    prime_export_import(label, blob.bo_handle, &exported, &imported);
    if (imported.handle != 0 && imported.handle != blob.bo_handle)
        close_gem(imported.handle);
    if (exported.fd >= 0) close(exported.fd);

    /* Try the virtgpu mmap path.  It only succeeds for mappable resources;
     * an error is a valid boundary result, not a test failure. */
    struct drm_virtgpu_map vm = {.handle = blob.bo_handle};
    errno = 0;
    r = ioctl(card, DRM_IOCTL_VIRTGPU_MAP, &vm);
    printf("BLOB_VIRTGPU_MAP %s rc=%d errno=%d offset=%llu\n", label, r,
           r ? errno : 0, (unsigned long long)vm.offset);
    if (!r) {
        void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, card,
                       vm.offset);
        printf("BLOB_MMAP %s ptr=%p errno=%d\n", label, p,
               p == MAP_FAILED ? errno : 0);
        if (p != MAP_FAILED) {
            printf("BLOB_MMAP_READ %s first=0x%08x\n", label, *(uint32_t *)p);
            munmap(p, 4096);
        }
    }
    close_gem(blob.bo_handle);
}

static void test_syncobj(void) {
    section("DRM syncobj");
    struct drm_syncobj_create cs = {0};
    errno = 0;
    int r = ioctl(card, DRM_IOCTL_SYNCOBJ_CREATE, &cs);
    printf("SYNCOBJ_CREATE rc=%d errno=%d handle=%u\n", r, r ? errno : 0,
           cs.handle);
    if (r) return;

    /* Plain handle->fd export (the form used for Vulkan external syncobj). */
    struct drm_syncobj_handle h2f = {
        .handle = cs.handle,
        .flags = 0,
        .fd = -1,
    };
    errno = 0;
    r = ioctl(card, DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD, &h2f);
    printf("SYNCOBJ_EXPORT_FD rc=%d errno=%d fd=%d\n", r, r ? errno : 0,
           h2f.fd);
    if (!r && h2f.fd >= 0) {
        struct drm_syncobj_handle f2h = {
            .fd = dup(h2f.fd),
            .flags = 0,
        };
        errno = 0;
        int ir = ioctl(card, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &f2h);
        printf("SYNCOBJ_IMPORT_FD rc=%d errno=%d handle=%u\n", ir,
               ir ? errno : 0, f2h.handle);
        if (!ir) {
            uint32_t handles[1] = {cs.handle};
            struct drm_syncobj_array signal = {
                .handles = (uint64_t)(uintptr_t)handles,
                .count_handles = 1,
            };
            errno = 0;
            int sr = ioctl(card, DRM_IOCTL_SYNCOBJ_SIGNAL, &signal);
            printf("SYNCOBJ_SIGNAL rc=%d errno=%d\n", sr, sr ? errno : 0);
            struct drm_syncobj_wait w = {
                .handles = (uint64_t)(uintptr_t)handles,
                .timeout_nsec = 1000000000LL,
                .count_handles = 1,
                .flags = 0,
            };
            errno = 0;
            int wr = ioctl(card, DRM_IOCTL_SYNCOBJ_WAIT, &w);
            printf("SYNCOBJ_WAIT rc=%d errno=%d first_signaled=%u\n", wr,
                   wr ? errno : 0, w.first_signaled);
            struct drm_syncobj_destroy ds = {.handle = f2h.handle};
            ioctl(card, DRM_IOCTL_SYNCOBJ_DESTROY, &ds);
        }
        if (f2h.fd >= 0) close(f2h.fd);
        close(h2f.fd);
    }

    /* Signaled syncobj -> sync_file export, then import and wait. */
    struct drm_syncobj_create ss = {.flags = DRM_SYNCOBJ_CREATE_SIGNALED};
    errno = 0;
    r = ioctl(card, DRM_IOCTL_SYNCOBJ_CREATE, &ss);
    printf("SYNCOBJ_CREATE_SIGNALED rc=%d errno=%d handle=%u\n", r,
           r ? errno : 0, ss.handle);
    if (!r) {
        struct drm_syncobj_handle sync = {
            .handle = ss.handle,
            .flags = DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE,
            .fd = -1,
        };
        errno = 0;
        r = ioctl(card, DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD, &sync);
        printf("SYNCOBJ_EXPORT_SYNC_FILE rc=%d errno=%d fd=%d\n", r,
               r ? errno : 0, sync.fd);
        if (!r && sync.fd >= 0) {
            /* IMPORT_SYNC_FILE sets the fence of an existing syncobj; create
             * the target handle first. */
            struct drm_syncobj_create target = {0};
            errno = 0;
            int cr = ioctl(card, DRM_IOCTL_SYNCOBJ_CREATE, &target);
            printf("SYNCOBJ_IMPORT_TARGET_CREATE rc=%d errno=%d handle=%u\n", cr,
                   cr ? errno : 0, target.handle);
            if (!cr) {
                int dupfd = dup(sync.fd);
                struct drm_syncobj_handle imp = {
                    .handle = target.handle,
                    .fd = dupfd,
                    .flags = DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE,
                };
                errno = 0;
                int ir = ioctl(card, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &imp);
                printf("SYNCOBJ_IMPORT_SYNC_FILE rc=%d errno=%d handle=%u\n", ir,
                       ir ? errno : 0, imp.handle);
                if (dupfd >= 0) close(dupfd);
                if (!ir) {
                    uint32_t handles[1] = {target.handle};
                    struct drm_syncobj_wait w = {
                        .handles = (uint64_t)(uintptr_t)handles,
                        .timeout_nsec = 1000000000LL,
                        .count_handles = 1,
                    };
                    errno = 0;
                    int wr = ioctl(card, DRM_IOCTL_SYNCOBJ_WAIT, &w);
                    printf("SYNCOBJ_IMPORTED_WAIT rc=%d errno=%d\n", wr,
                           wr ? errno : 0);
                }
                struct drm_syncobj_destroy ds = {.handle = target.handle};
                ioctl(card, DRM_IOCTL_SYNCOBJ_DESTROY, &ds);
            }
            close(sync.fd);
        }
        struct drm_syncobj_destroy ds = {.handle = ss.handle};
        ioctl(card, DRM_IOCTL_SYNCOBJ_DESTROY, &ds);
    }

    /* Timeline signalling: the object is a regular syncobj; timeline support
     * is expressed by the timeline ioctls and the SYNCOBJ_TIMELINE cap. */
    struct drm_syncobj_create ts = {0};
    errno = 0;
    r = ioctl(card, DRM_IOCTL_SYNCOBJ_CREATE, &ts);
    printf("SYNCOBJ_TIMELINE_CREATE rc=%d errno=%d handle=%u\n", r,
           r ? errno : 0, ts.handle);
    uint32_t thandles[1] = {ts.handle};
    uint64_t tpoints[1] = {1};
    struct drm_syncobj_timeline_array ta = {
        .handles = (uint64_t)(uintptr_t)thandles,
        .points = (uint64_t)(uintptr_t)tpoints,
        .count_handles = 1,
    };
    errno = 0;
    r = ioctl(card, DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL, &ta);
    printf("SYNCOBJ_TIMELINE_SIGNAL rc=%d errno=%d point=1\n", r,
           r ? errno : 0);
    if (!r) {
        struct drm_syncobj_timeline_wait tw = {
            .handles = (uint64_t)(uintptr_t)thandles,
            .points = (uint64_t)(uintptr_t)tpoints,
            .timeout_nsec = 1000000000LL,
            .count_handles = 1,
            .flags = 0,
        };
        errno = 0;
        r = ioctl(card, DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT, &tw);
        printf("SYNCOBJ_TIMELINE_WAIT rc=%d errno=%d first_signaled=%u\n", r,
               r ? errno : 0, tw.first_signaled);
    }
    struct drm_syncobj_destroy ds = {.handle = ts.handle};
    ioctl(card, DRM_IOCTL_SYNCOBJ_DESTROY, &ds);
    struct drm_syncobj_destroy cds = {.handle = cs.handle};
    ioctl(card, DRM_IOCTL_SYNCOBJ_DESTROY, &cds);
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("PRIME_PROBE_BEGIN=1\n");
    struct utsname uts;
    if (uname(&uts) == 0)
        printf("PRIME_PROBE_UNAME=%s %s %s %s\n", uts.sysname, uts.release,
               uts.version, uts.machine);
    open_nodes();
    if (card < 0) {
        printf("PRIME_PROBE_NO_CARD=1\n");
        printf("PRIME_PROBE_END=1\n");
        return 1;
    }
    drm_info();
    virtgpu_params();
    test_dumb_prime();
    test_virgl_resource_prime();
    /* Host3d blob: no cross-device flag, then with cross-device; the latter
     * needs the host to expose the cross-device UUID capability. */
    test_host3d_blob_prime("blob_host3d", VIRTGPU_BLOB_MEM_HOST3D, 0, 0);
    test_host3d_blob_prime("blob_host3d_cross",
                           VIRTGPU_BLOB_MEM_HOST3D,
                           VIRTGPU_BLOB_FLAG_USE_CROSS_DEVICE, 0);
    test_host3d_blob_prime("blob_host3d_guest_mappable",
                           VIRTGPU_BLOB_MEM_HOST3D_GUEST,
                           VIRTGPU_BLOB_FLAG_USE_MAPPABLE, 0);
    test_syncobj();
    if (render >= 0) {
        uint64_t value = 0;
        struct drm_virtgpu_getparam gp = {
            .param = VIRTGPU_PARAM_3D_FEATURES,
            .value = (uint64_t)(uintptr_t)&value,
        };
        errno = 0;
        int r = ioctl(render, DRM_IOCTL_VIRTGPU_GETPARAM, &gp);
        printf("RENDER_GETPARAM 3D_FEATURES rc=%d errno=%d value=0x%llx\n", r,
               r ? errno : 0, (unsigned long long)value);
    }
    printf("PRIME_PROBE_END=1\n");
    return 0;
}
