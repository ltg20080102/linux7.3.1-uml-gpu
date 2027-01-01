/* SPDX-License-Identifier: MIT */
/*
 * Runtime host capability probe for the Android EGL/Vulkan/AHB/dma-buf path.
 *
 * This is a standalone diagnostic binary for the rooted shell.  It does not
 * touch the production helper, the App, the kernel or any device state.  It
 * deliberately runs real API calls instead of only printing extension names.
 */
#define _GNU_SOURCE
#define VK_USE_PLATFORM_ANDROID_KHR
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <vulkan/vulkan.h>
#include <android/hardware_buffer.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | \
     ((uint32_t)(d) << 24))
#define DRM_FORMAT_ABGR8888 FOURCC('A', 'B', '2', '4')

static void section(const char *name) {
    printf("\n== %s ==\n", name);
    fflush(stdout);
}

static int has_ext(const char *exts, const char *name) {
    size_t n = strlen(name);
    if (!exts) return 0;
    for (const char *p = exts; (p = strstr(p, name)); p += n) {
        if ((p == exts || p[-1] == ' ') && (p[n] == '\0' || p[n] == ' '))
            return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ EGL */

static EGLDisplay g_dpy = EGL_NO_DISPLAY;
static EGLContext g_ctx = EGL_NO_CONTEXT;
static EGLSurface g_surf = EGL_NO_SURFACE;
static int g_gles_version;
static const char *g_egl_exts;
static PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC p_get_client;
static PFNEGLCREATEIMAGEKHRPROC p_create_image;
static PFNEGLDESTROYIMAGEKHRPROC p_destroy_image;
static PFNEGLEXPORTDMABUFIMAGEQUERYMESAPROC p_export_query;
static PFNEGLEXPORTDMABUFIMAGEMESAPROC p_export_image;
static PFNEGLCREATESYNCKHRPROC p_create_sync;
static PFNEGLDESTROYSYNCKHRPROC p_destroy_sync;
static PFNEGLDUPNATIVEFENCEFDANDROIDPROC p_dup_native_fence;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC p_gl_image_target;

static const char *const wanted_egl_ext[] = {
    "EGL_EXT_image_dma_buf_import",
    "EGL_EXT_image_dma_buf_import_modifiers",
    "EGL_MESA_image_dma_buf_export",
    "EGL_ANDROID_image_native_buffer",
    "EGL_ANDROID_get_native_client_buffer",
    "EGL_ANDROID_native_fence_sync",
    "EGL_KHR_image_base",
    "EGL_KHR_gl_texture_2D_image",
    "EGL_EXT_gl_colorspace_bt2020_pq",
    "EGL_KHR_surfaceless_context",
    "EGL_KHR_fence_sync",
};

static int gles_setup(void) {
    section("EGL / GLES");
    g_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    printf("EGL_DEFAULT_DISPLAY=%p egl_get_error=0x%x\n", (void *)g_dpy,
           (unsigned)eglGetError());
    if (g_dpy == EGL_NO_DISPLAY) return 0;

    EGLint major = 0, minor = 0;
    EGLBoolean ok = eglInitialize(g_dpy, &major, &minor);
    printf("EGL_INITIALIZE=%d major=%d minor=%d egl_get_error=0x%x\n", ok,
           major, minor, (unsigned)eglGetError());
    if (!ok) return 0;

    const char *vendor = eglQueryString(g_dpy, EGL_VENDOR);
    const char *version = eglQueryString(g_dpy, EGL_VERSION);
    const char *client = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    g_egl_exts = eglQueryString(g_dpy, EGL_EXTENSIONS);
    printf("EGL_VENDOR=%s\n", vendor ? vendor : "(null)");
    printf("EGL_VERSION=%s\n", version ? version : "(null)");
    printf("EGL_CLIENT_EXTENSIONS=%s\n", client ? client : "(null)");
    printf("EGL_EXTENSIONS=%s\n", g_egl_exts ? g_egl_exts : "(null)");
    for (size_t i = 0; i < sizeof(wanted_egl_ext) / sizeof(wanted_egl_ext[0]);
         ++i)
        printf("EGL_EXT %s=%d\n", wanted_egl_ext[i],
               has_ext(g_egl_exts, wanted_egl_ext[i]));

    p_get_client = (PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)eglGetProcAddress(
        "eglGetNativeClientBufferANDROID");
    p_create_image =
        (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    p_destroy_image =
        (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    p_export_query = (PFNEGLEXPORTDMABUFIMAGEQUERYMESAPROC)eglGetProcAddress(
        "eglExportDMABUFImageQueryMESA");
    p_export_image = (PFNEGLEXPORTDMABUFIMAGEMESAPROC)eglGetProcAddress(
        "eglExportDMABUFImageMESA");
    p_create_sync =
        (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
    p_destroy_sync =
        (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
    p_dup_native_fence = (PFNEGLDUPNATIVEFENCEFDANDROIDPROC)eglGetProcAddress(
        "eglDupNativeFenceFDANDROID");
    p_gl_image_target = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)
        eglGetProcAddress("glEGLImageTargetTexture2DOES");
    printf("EGL_PROC getNativeClientBuffer=%p createImage=%p destroyImage=%p\n",
           (void *)p_get_client, (void *)p_create_image,
           (void *)p_destroy_image);
    printf("EGL_PROC exportQueryMESA=%p exportImageMESA=%p glImageTarget=%p\n",
           (void *)p_export_query, (void *)p_export_image,
           (void *)p_gl_image_target);
    printf("EGL_PROC createSync=%p destroySync=%p dupNativeFence=%p\n",
           (void *)p_create_sync, (void *)p_destroy_sync,
           (void *)p_dup_native_fence);

    EGLBoolean bind = eglBindAPI(EGL_OPENGL_ES_API);
    printf("EGL_BIND_OPENGL_ES_API=%d egl_get_error=0x%x\n", bind,
           (unsigned)eglGetError());

    for (int v = 3; v >= 2; --v) {
        EGLint cattr[] = {
            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
            EGL_RENDERABLE_TYPE,
            v == 3 ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_ES2_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
            EGL_ALPHA_SIZE, 8, EGL_NONE,
        };
        EGLConfig cfg = NULL;
        EGLint ncfg = 0;
        EGLBoolean choose = eglChooseConfig(g_dpy, cattr, &cfg, 1, &ncfg);
        printf("EGL_CHOOSE_CONFIG_ES%d choose=%d ncfg=%d config=%p "
               "egl_get_error=0x%x\n",
               v, choose, ncfg, (void *)cfg, (unsigned)eglGetError());
        if (!choose || ncfg < 1) continue;

        EGLint ctxattr[] = {EGL_CONTEXT_CLIENT_VERSION, v, EGL_NONE};
        EGLContext ctx =
            eglCreateContext(g_dpy, cfg, EGL_NO_CONTEXT, ctxattr);
        printf("EGL_CREATE_CONTEXT_ES%d=%p egl_get_error=0x%x\n", v,
               (void *)ctx, (unsigned)eglGetError());
        if (ctx == EGL_NO_CONTEXT) continue;

        EGLint pattr[] = {EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE};
        EGLSurface surf = eglCreatePbufferSurface(g_dpy, cfg, pattr);
        printf("EGL_CREATE_PBUFFER_ES%d=%p egl_get_error=0x%x\n", v,
               (void *)surf, (unsigned)eglGetError());
        if (surf == EGL_NO_SURFACE) {
            eglDestroyContext(g_dpy, ctx);
            continue;
        }
        EGLBoolean current = eglMakeCurrent(g_dpy, surf, surf, ctx);
        printf("EGL_MAKE_CURRENT_ES%d=%d egl_get_error=0x%x\n", v, current,
               (unsigned)eglGetError());
        if (!current) {
            eglDestroySurface(g_dpy, surf);
            eglDestroyContext(g_dpy, ctx);
            continue;
        }
        g_ctx = ctx;
        g_surf = surf;
        g_gles_version = v;
        const char *glver = (const char *)glGetString(GL_VERSION);
        const char *glren = (const char *)glGetString(GL_RENDERER);
        const char *glvendor = (const char *)glGetString(GL_VENDOR);
        const char *glexts = (const char *)glGetString(GL_EXTENSIONS);
        printf("GLES_CONTEXT_VERSION=%d\n", v);
        printf("GL_VERSION=%s\n", glver ? glver : "(null)");
        printf("GL_RENDERER=%s\n", glren ? glren : "(null)");
        printf("GL_VENDOR=%s\n", glvendor ? glvendor : "(null)");
        printf("GL_EXTENSIONS=%s\n", glexts ? glexts : "(null)");
        static const char *const wanted_gl_ext[] = {
            "GL_EXT_memory_object",
            "GL_EXT_memory_object_fd",
            "GL_EXT_semaphore",
            "GL_EXT_semaphore_fd",
            "GL_OES_EGL_image",
            "GL_EXT_EGL_image_storage",
            "GL_EXT_buffer_storage",
            "GL_EXT_external_buffer",
            "GL_KHR_debug",
        };
        for (size_t i = 0;
             i < sizeof(wanted_gl_ext) / sizeof(wanted_gl_ext[0]); ++i)
            printf("GL_EXT %s=%d\n", wanted_gl_ext[i],
                   has_ext(glexts, wanted_gl_ext[i]));
        break;
    }
    return g_ctx != EGL_NO_CONTEXT;
}

static AHardwareBuffer *alloc_ahb(const char *label, uint32_t width,
                                  uint32_t height, uint32_t format,
                                  uint64_t usage) {
    AHardwareBuffer_Desc desc = {
        .width = width,
        .height = height,
        .layers = 1,
        .format = format,
        .usage = usage,
    };
    int supported = AHardwareBuffer_isSupported(&desc);
    AHardwareBuffer *buf = NULL;
    int rc = AHardwareBuffer_allocate(&desc, &buf);
    printf("AHB_ALLOC %s width=%u height=%u format=0x%x usage=0x%llx "
           "is_supported=%d rc=%d",
           label, width, height, format, (unsigned long long)usage, supported,
           rc);
    if (rc) {
        printf(" errno=%d(%s)\n", -rc, strerror(-rc));
        return NULL;
    }
    AHardwareBuffer_Desc got;
    AHardwareBuffer_describe(buf, &got);
    printf(" handle=%p\n", (void *)buf);
    printf("AHB_DESC %s width=%u height=%u layers=%u format=0x%x usage=0x%llx "
           "stride=%u rfu0=%u\n",
           label, got.width, got.height, got.layers, got.format,
           (unsigned long long)got.usage, got.stride, got.rfu0);
    return buf;
}

static void ahb_cpu_read(const char *label, AHardwareBuffer *buf,
                         uint32_t x, uint32_t y, int cpu_readable) {
    if (!buf || !cpu_readable) return;
    void *mapped = NULL;
    int rc = AHardwareBuffer_lock(buf, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1,
                                  NULL, &mapped);
    printf("AHB_CPU %s lock_rc=%d", label, rc);
    if (rc) {
        printf(" errno=%d(%s)\n", -rc, strerror(-rc));
        return;
    }
    AHardwareBuffer_Desc d;
    AHardwareBuffer_describe(buf, &d);
    const uint8_t *px =
        (const uint8_t *)mapped + (size_t)y * d.stride * 4 + (size_t)x * 4;
    printf(" pixel(%u,%u)=0x%02x,0x%02x,0x%02x,0x%02x stride=%u\n", x, y, px[0],
           px[1], px[2], px[3], d.stride);
    AHardwareBuffer_unlock(buf, NULL);
}

static int egl_read_image_pixel(EGLImageKHR image, int width, int height,
                                uint8_t px[4], GLenum *status_out) {
    if (!p_gl_image_target) return 0;
    GLuint tex = 0, fbo = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    p_gl_image_target(GL_TEXTURE_2D, image);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           tex, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status_out) *status_out = status;
    int ok = 0;
    if (status == GL_FRAMEBUFFER_COMPLETE) {
        glReadPixels(width / 2, height / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        ok = 1;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    return ok;
}

static void egl_try_dmabuf_import(const char *label, int fd, uint32_t fourcc,
                                  int width, int height, int pitch,
                                  int offset, uint64_t modifier) {
    printf("EGL_DMABUF_IMPORT %s fd=%d fourcc=0x%x %dx%d pitch=%d offset=%d "
           "modifier=0x%llx\n",
           label, fd, fourcc, width, height, pitch, offset,
           (unsigned long long)modifier);
    if (!p_create_image || !has_ext(g_egl_exts, "EGL_EXT_image_dma_buf_import")) {
        printf("EGL_DMABUF_IMPORT %s result=SKIPPED (missing import API)\n",
               label);
        return;
    }
    int have_mod =
        has_ext(g_egl_exts, "EGL_EXT_image_dma_buf_import_modifiers");
    EGLint attrs[32];
    int n = 0;
    attrs[n++] = EGL_LINUX_DRM_FOURCC_EXT;
    attrs[n++] = (EGLint)fourcc;
    attrs[n++] = EGL_WIDTH;
    attrs[n++] = width;
    attrs[n++] = EGL_HEIGHT;
    attrs[n++] = height;
    attrs[n++] = EGL_DMA_BUF_PLANE0_FD_EXT;
    attrs[n++] = fd;
    attrs[n++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT;
    attrs[n++] = offset;
    attrs[n++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;
    attrs[n++] = pitch;
    if (have_mod) {
        attrs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT;
        attrs[n++] = (EGLint)(modifier & 0xffffffffu);
        attrs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT;
        attrs[n++] = (EGLint)(modifier >> 32);
    }
    attrs[n++] = EGL_NONE;
    EGLImageKHR img = p_create_image(g_dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT,
                                     NULL, attrs);
    EGLint err = eglGetError();
    printf("EGL_DMABUF_IMPORT %s create_result=%s error=0x%x modifiers=%d\n",
           label, img == EGL_NO_IMAGE_KHR ? "FAIL" : "OK", (unsigned)err,
           have_mod);
    if (img == EGL_NO_IMAGE_KHR) return;
    uint8_t px[4] = {0, 0, 0, 0};
    GLenum status = 0;
    int read = egl_read_image_pixel(img, width, height, px, &status);
    printf("EGL_DMABUF_IMPORT %s fbo_status=0x%x read_ok=%d pixel=0x%02x,0x%02x,"
           "0x%02x,0x%02x\n",
           label, (unsigned)status, read, px[0], px[1], px[2], px[3]);
    p_destroy_image(g_dpy, img);
}

static void ahb_egl_test(const char *label, AHardwareBuffer *buf,
                         int cpu_readable) {
    if (!buf) return;
    if (!p_get_client || !p_create_image) {
        printf("AHB_EGL %s result=SKIPPED (missing EGL native buffer import)\n",
               label);
        return;
    }
    EGLClientBuffer cb = p_get_client(buf);
    EGLint err = eglGetError();
    printf("AHB_EGL %s eglGetNativeClientBufferANDROID=%p error=0x%x\n", label,
           (void *)cb, (unsigned)err);
    if (!cb) return;
    EGLint attrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    EGLImageKHR img = p_create_image(g_dpy, EGL_NO_CONTEXT,
                                     EGL_NATIVE_BUFFER_ANDROID, cb, attrs);
    err = eglGetError();
    printf("AHB_EGL %s eglCreateImageKHR=%p error=0x%x\n", label, (void *)img,
           (unsigned)err);
    if (img == EGL_NO_IMAGE_KHR) return;
    if (p_gl_image_target) {
        GLuint tex = 0, fbo = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        p_gl_image_target(GL_TEXTURE_2D, img);
        GLenum glerr = glGetError();
        printf("AHB_EGL %s target_texture gl_error=0x%x\n", label,
               (unsigned)glerr);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, tex, 0);
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        printf("AHB_EGL %s fbo_status=0x%x\n", label, (unsigned)status);
        if (status == GL_FRAMEBUFFER_COMPLETE) {
            glViewport(0, 0, 64, 64);
            glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glFinish();
            uint8_t px[4] = {0, 0, 0, 0};
            glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            printf("AHB_EGL %s clear_readback=0x%02x,0x%02x,0x%02x,0x%02x "
                   "gl_error=0x%x\n",
                   label, px[0], px[1], px[2], px[3],
                   (unsigned)glGetError());
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &tex);
    }
    if (cpu_readable) ahb_cpu_read(label, buf, 0, 0, cpu_readable);
    p_destroy_image(g_dpy, img);
}

static void egl_native_fence_test(void) {
    section("EGL native fence");
    if (!has_ext(g_egl_exts, "EGL_ANDROID_native_fence_sync") ||
        !p_create_sync || !p_destroy_sync || !p_dup_native_fence) {
        printf("EGL_NATIVE_FENCE result=SKIPPED (missing API)\n");
        return;
    }
    EGLint attrs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID,
                      EGL_NO_NATIVE_FENCE_FD_ANDROID, EGL_NONE};
    EGLSyncKHR sync = p_create_sync(g_dpy, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
    EGLint err = eglGetError();
    printf("EGL_NATIVE_FENCE create_sync=%p error=0x%x\n", (void *)sync,
           (unsigned)err);
    if (sync == EGL_NO_SYNC_KHR) return;
    glFinish();
    int fd = p_dup_native_fence(g_dpy, sync);
    err = eglGetError();
    printf("EGL_NATIVE_FENCE dup_fd=%d error=0x%x\n", fd, (unsigned)err);
    if (fd >= 0) close(fd);
    p_destroy_sync(g_dpy, sync);
}

/*
 * Export a GL texture as a dma-buf through EGL_MESA_image_dma_buf_export.
 * When that works the returned fd is also imported again through
 * EGL_EXT_image_dma_buf_import to test both directions.
 */
static void egl_dmabuf_export_test(void) {
    section("EGL dma-buf export");
    GLuint tex = 0, fbo = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           tex, 0);
    printf("EGL_DMABUF_EXPORT fbo_status=0x%x\n",
           (unsigned)glCheckFramebufferStatus(GL_FRAMEBUFFER));
    glViewport(0, 0, 64, 64);
    glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glFinish();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (!has_ext(g_egl_exts, "EGL_MESA_image_dma_buf_export") ||
        !p_export_query || !p_export_image) {
        printf("EGL_DMABUF_EXPORT result=SKIPPED (MESA export API missing) "
               "ext=%d query=%p image=%p\n",
               has_ext(g_egl_exts, "EGL_MESA_image_dma_buf_export"),
               (void *)p_export_query, (void *)p_export_image);
    } else if (!has_ext(g_egl_exts, "EGL_KHR_gl_texture_2D_image")) {
        printf("EGL_DMABUF_EXPORT result=SKIPPED (no KHR_gl_texture_2d_image)\n");
    } else {
        EGLImageKHR img = p_create_image(
            g_dpy, g_ctx, EGL_GL_TEXTURE_2D_KHR,
            (EGLClientBuffer)(intptr_t)tex, NULL);
        EGLint err = eglGetError();
        printf("EGL_DMABUF_EXPORT create_image_from_texture=%p error=0x%x\n",
               (void *)img, (unsigned)err);
        if (img != EGL_NO_IMAGE_KHR) {
            int fourcc = 0, planes = 0;
            EGLuint64KHR modifier = 0;
            EGLBoolean q =
                p_export_query(g_dpy, img, &fourcc, &planes, &modifier);
            err = eglGetError();
            printf("EGL_DMABUF_EXPORT query=%d fourcc=0x%x planes=%d "
                   "modifier=0x%llx error=0x%x\n",
                   q, fourcc, planes, (unsigned long long)modifier,
                   (unsigned)err);
            if (q && planes > 0) {
                int fds[4] = {-1, -1, -1, -1};
                EGLint strides[4] = {0, 0, 0, 0};
                EGLint offsets[4] = {0, 0, 0, 0};
                EGLBoolean x = p_export_image(g_dpy, img, fds, strides, offsets);
                err = eglGetError();
                printf("EGL_DMABUF_EXPORT export=%d fd0=%d fd1=%d fd2=%d "
                       "stride0=%d offset0=%d error=0x%x\n",
                       x, fds[0], fds[1], fds[2], strides[0], offsets[0],
                       (unsigned)err);
                if (x && fds[0] >= 0) {
                    egl_try_dmabuf_import("mesa_export", fds[0],
                                          (uint32_t)fourcc, 64, 64, strides[0],
                                          offsets[0], modifier);
                    for (int i = 0; i < planes && i < 4; ++i)
                        if (fds[i] >= 0) close(fds[i]);
                }
            }
            p_destroy_image(g_dpy, img);
        }
    }
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
}

/* --------------------------------------------------------------- Vulkan */

static VkInstance g_inst;
static VkPhysicalDevice g_phys;
static VkDevice g_dev;
static VkQueue g_queue;
static uint32_t g_qfam;
static VkCommandPool g_cmd_pool;
static VkPhysicalDeviceMemoryProperties g_memprops;
static PFN_vkGetMemoryFdKHR p_get_memory_fd;
static PFN_vkGetSemaphoreFdKHR p_get_semaphore_fd;
static PFN_vkImportSemaphoreFdKHR p_import_semaphore_fd;
static PFN_vkGetFenceFdKHR p_get_fence_fd;
static PFN_vkImportFenceFdKHR p_import_fence_fd;
static PFN_vkSignalSemaphore p_signal_semaphore;
static PFN_vkWaitSemaphores p_wait_semaphores;
static PFN_vkGetSemaphoreCounterValue p_get_semaphore_counter;
static int g_ext_dma_buf;
static int g_ext_ahb;
static int g_ext_format_modifier;
static int g_ext_timeline;
static int g_ext_external_memory_fd;
static int g_ext_external_fence_fd;
static int g_ext_external_semaphore_fd;
static int g_timeline_feature;

static int find_mem_type(uint32_t bits, VkMemoryPropertyFlags required,
                         uint32_t *index) {
    for (uint32_t i = 0; i < g_memprops.memoryTypeCount; ++i) {
        if (!(bits & (1u << i))) continue;
        if ((g_memprops.memoryTypes[i].propertyFlags & required) == required) {
            *index = i;
            return 1;
        }
    }
    return 0;
}

static VkResult run_cmd_begin(VkCommandBuffer *cmd) {
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = g_cmd_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkResult r = vkAllocateCommandBuffers(g_dev, &ai, cmd);
    if (r != VK_SUCCESS) return r;
    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    r = vkBeginCommandBuffer(*cmd, &bi);
    if (r != VK_SUCCESS) {
        vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, cmd);
        return r;
    }
    return VK_SUCCESS;
}

static VkResult run_cmd_end(VkCommandBuffer cmd) {
    VkResult r = vkEndCommandBuffer(cmd);
    if (r != VK_SUCCESS) {
        vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, &cmd);
        return r;
    }
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    r = vkCreateFence(g_dev, &fi, NULL, &fence);
    if (r != VK_SUCCESS) {
        vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, &cmd);
        return r;
    }
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    r = vkQueueSubmit(g_queue, 1, &si, fence);
    VkResult wait = r;
    if (r == VK_SUCCESS)
        wait = vkWaitForFences(g_dev, 1, &fence, VK_TRUE, 5000000000ULL);
    vkDestroyFence(g_dev, fence, NULL);
    vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, &cmd);
    return wait;
}

static VkResult create_staging(VkDeviceSize size, VkBuffer *buf,
                               VkDeviceMemory *mem, void **map) {
    VkBufferCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkResult r = vkCreateBuffer(g_dev, &ci, NULL, buf);
    if (r != VK_SUCCESS) return r;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g_dev, *buf, &req);
    uint32_t idx = 0;
    if (!find_mem_type(req.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       &idx) &&
        !find_mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                       &idx))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkMemoryAllocateInfo mi = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = idx,
    };
    r = vkAllocateMemory(g_dev, &mi, NULL, mem);
    if (r != VK_SUCCESS) return r;
    r = vkBindBufferMemory(g_dev, *buf, *mem, 0);
    if (r != VK_SUCCESS) return r;
    return vkMapMemory(g_dev, *mem, 0, size, 0, map);
}

struct exported_buffer {
    VkBuffer buf;
    VkDeviceMemory mem;
    int fd;
};

static VkResult create_buffer_export_dmabuf(VkDeviceSize size,
                                            VkBufferUsageFlags usage,
                                            struct exported_buffer *out) {
    VkExternalMemoryBufferCreateInfo em = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkBufferCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext = &em,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkResult r = vkCreateBuffer(g_dev, &ci, NULL, &out->buf);
    if (r != VK_SUCCESS) return r;
    VkBufferMemoryRequirementsInfo2 ri = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
        .buffer = out->buf,
    };
    VkMemoryDedicatedRequirements dreq = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS,
    };
    VkMemoryRequirements2 req = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,
        .pNext = &dreq,
    };
    vkGetBufferMemoryRequirements2(g_dev, &ri, &req);
    printf("VK_BUFFER_EXPORT_REQ size=%llu align=%llu bits=0x%x "
           "dedicated=%d/%d\n",
           (unsigned long long)req.memoryRequirements.size,
           (unsigned long long)req.memoryRequirements.alignment,
           req.memoryRequirements.memoryTypeBits,
           dreq.requiresDedicatedAllocation, dreq.prefersDedicatedAllocation);
    uint32_t idx = 0;
    if (!find_mem_type(req.memoryRequirements.memoryTypeBits, 0, &idx))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkExportMemoryAllocateInfo ex = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkMemoryDedicatedAllocateInfo ded = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .buffer = out->buf,
    };
    VkMemoryAllocateInfo mi = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &ex,
        .allocationSize = req.memoryRequirements.size,
        .memoryTypeIndex = idx,
    };
    ex.pNext = &ded;
    r = vkAllocateMemory(g_dev, &mi, NULL, &out->mem);
    if (r != VK_SUCCESS) return r;
    r = vkBindBufferMemory(g_dev, out->buf, out->mem, 0);
    if (r != VK_SUCCESS) return r;
    VkMemoryGetFdInfoKHR gi = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
        .memory = out->mem,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    out->fd = -1;
    return p_get_memory_fd(g_dev, &gi, &out->fd);
}

static VkResult create_buffer_import_dmabuf(VkDeviceSize size,
                                            VkBufferUsageFlags usage, int fd,
                                            VkBuffer *buf,
                                            VkDeviceMemory *mem) {
    VkExternalMemoryBufferCreateInfo em = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkBufferCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext = &em,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkResult r = vkCreateBuffer(g_dev, &ci, NULL, buf);
    if (r != VK_SUCCESS) return r;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g_dev, *buf, &req);
    uint32_t idx = 0;
    if (!find_mem_type(req.memoryTypeBits, 0, &idx))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkImportMemoryFdInfoKHR imp = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
        .fd = dup(fd),
    };
    if (imp.fd < 0) return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkMemoryDedicatedAllocateInfo ded = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .buffer = *buf,
    };
    VkMemoryAllocateInfo mi = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &imp,
        .allocationSize = req.size,
        .memoryTypeIndex = idx,
    };
    imp.pNext = &ded;
    r = vkAllocateMemory(g_dev, &mi, NULL, mem);
    if (r != VK_SUCCESS) {
        close(imp.fd);
        return r;
    }
    return vkBindBufferMemory(g_dev, *buf, *mem, 0);
}

static void vk_setup_queue(void) {
    g_memprops = (VkPhysicalDeviceMemoryProperties){0};
    vkGetPhysicalDeviceMemoryProperties(g_phys, &g_memprops);
}

static int vk_setup(void) {
    section("Vulkan instance/device");
    uint32_t version = 0;
    vkEnumerateInstanceVersion(&version);
    printf("VK_INSTANCE_API=%u.%u.%u\n", VK_API_VERSION_MAJOR(version),
           VK_API_VERSION_MINOR(version), VK_API_VERSION_PATCH(version));

    uint32_t ninst = 0;
    vkEnumerateInstanceExtensionProperties(NULL, &ninst, NULL);
    VkExtensionProperties *iexts =
        calloc(ninst ? ninst : 1, sizeof(VkExtensionProperties));
    vkEnumerateInstanceExtensionProperties(NULL, &ninst, iexts);
    printf("VK_INSTANCE_EXTENSIONS=%u\n", ninst);
    const char *wanted_i[] = {
        "VK_KHR_get_physical_device_properties2",
        "VK_KHR_external_memory_capabilities",
        "VK_KHR_external_semaphore_capabilities",
        "VK_KHR_external_fence_capabilities",
        "VK_KHR_get_surface_capabilities2",
        "VK_EXT_debug_utils",
        "VK_KHR_surface",
        "VK_KHR_android_surface",
    };
    for (size_t i = 0; i < sizeof(wanted_i) / sizeof(wanted_i[0]); ++i) {
        int found = 0;
        for (uint32_t j = 0; j < ninst; ++j)
            if (strcmp(iexts[j].extensionName, wanted_i[i]) == 0) found = 1;
        printf("VK_INSTANCE_EXT %s=%d\n", wanted_i[i], found);
    }
    free(iexts);

    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "uml-gpu-host-caps-probe",
        .applicationVersion = 1,
        .apiVersion = VK_API_VERSION_1_1,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    VkResult r = vkCreateInstance(&ici, NULL, &g_inst);
    printf("VK_CREATE_INSTANCE=%d\n", r);
    if (r != VK_SUCCESS) return 0;

    uint32_t ndev = 0;
    vkEnumeratePhysicalDevices(g_inst, &ndev, NULL);
    printf("VK_PHYSICAL_DEVICES=%u\n", ndev);
    if (ndev == 0) return 0;
    VkPhysicalDevice *devs = calloc(ndev, sizeof(*devs));
    vkEnumeratePhysicalDevices(g_inst, &ndev, devs);
    for (uint32_t i = 0; i < ndev; ++i) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devs[i], &p);
        printf("VK_DEVICE_NAME[%u]=%s\n", i, p.deviceName);
        printf("VK_DEVICE_API[%u]=%u.%u.%u vendor=0x%04x device=0x%04x "
               "type=%d\n",
               i, VK_API_VERSION_MAJOR(p.apiVersion),
               VK_API_VERSION_MINOR(p.apiVersion),
               VK_API_VERSION_PATCH(p.apiVersion), p.vendorID, p.deviceID,
               p.deviceType);
    }
    g_phys = devs[0];
    free(devs);

    uint32_t ndext = 0;
    vkEnumerateDeviceExtensionProperties(g_phys, NULL, &ndext, NULL);
    VkExtensionProperties *dexts =
        calloc(ndext ? ndext : 1, sizeof(VkExtensionProperties));
    vkEnumerateDeviceExtensionProperties(g_phys, NULL, &ndext, dexts);
    printf("VK_DEVICE_EXTENSIONS=%u\n", ndext);
    static const char *const wanted_d[] = {
        "VK_KHR_external_memory",
        "VK_KHR_external_memory_fd",
        "VK_EXT_external_memory_dma_buf",
        "VK_EXT_external_memory_host",
        "VK_KHR_external_semaphore",
        "VK_KHR_external_semaphore_fd",
        "VK_KHR_external_fence",
        "VK_KHR_external_fence_fd",
        "VK_EXT_external_memory_dma_buf",
        "VK_ANDROID_external_memory_android_hardware_buffer",
        "VK_EXT_image_drm_format_modifier",
        "VK_EXT_queue_family_foreign",
        "VK_KHR_timeline_semaphore",
        "VK_KHR_dedicated_allocation",
        "VK_KHR_get_memory_requirements2",
        "VK_KHR_bind_memory2",
        "VK_KHR_image_format_list",
        "VK_KHR_sampler_ycbcr_conversion",
    };
    const char *enabled[32];
    uint32_t nenabled = 0;
    for (size_t i = 0; i < sizeof(wanted_d) / sizeof(wanted_d[0]); ++i) {
        int found = 0;
        for (uint32_t j = 0; j < ndext; ++j)
            if (strcmp(dexts[j].extensionName, wanted_d[i]) == 0) found = 1;
        printf("VK_DEVICE_EXT %s=%d\n", wanted_d[i], found);
        if (found && nenabled < sizeof(enabled) / sizeof(enabled[0])) {
            int dup = 0;
            for (uint32_t k = 0; k < nenabled; ++k)
                if (strcmp(enabled[k], wanted_d[i]) == 0) dup = 1;
            if (!dup) enabled[nenabled++] = wanted_d[i];
        }
        if (strcmp(wanted_d[i], "VK_EXT_external_memory_dma_buf") == 0)
            g_ext_dma_buf = found;
        if (strcmp(wanted_d[i],
                   "VK_ANDROID_external_memory_android_hardware_buffer") == 0)
            g_ext_ahb = found;
        if (strcmp(wanted_d[i], "VK_EXT_image_drm_format_modifier") == 0)
            g_ext_format_modifier = found;
        if (strcmp(wanted_d[i], "VK_KHR_timeline_semaphore") == 0)
            g_ext_timeline = found;
        if (strcmp(wanted_d[i], "VK_KHR_external_memory_fd") == 0)
            g_ext_external_memory_fd = found;
        if (strcmp(wanted_d[i], "VK_KHR_external_fence_fd") == 0)
            g_ext_external_fence_fd = found;
        if (strcmp(wanted_d[i], "VK_KHR_external_semaphore_fd") == 0)
            g_ext_external_semaphore_fd = found;
    }
    free(dexts);

    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nq, NULL);
    VkQueueFamilyProperties *qprops = calloc(nq ? nq : 1, sizeof(*qprops));
    vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nq, qprops);
    g_qfam = UINT32_MAX;
    for (uint32_t i = 0; i < nq; ++i) {
        printf("VK_QUEUE_FAMILY[%u] flags=0x%x count=%u\n", i, qprops[i].queueFlags,
               qprops[i].queueCount);
        if (g_qfam == UINT32_MAX && (qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            g_qfam = i;
    }
    free(qprops);
    if (g_qfam == UINT32_MAX) {
        printf("VK_NO_GRAPHICS_QUEUE=1\n");
        return 0;
    }
    printf("VK_USED_QUEUE_FAMILY=%u\n", g_qfam);

    VkPhysicalDeviceTimelineSemaphoreFeatures ts = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
    };
    VkPhysicalDeviceFeatures2 f2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &ts,
    };
    vkGetPhysicalDeviceFeatures2(g_phys, &f2);
    g_timeline_feature = ts.timelineSemaphore;
    printf("VK_FEATURE timelineSemaphore=%d\n", g_timeline_feature);

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = g_qfam,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = g_ext_timeline && g_timeline_feature ? &ts : NULL,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci,
        .enabledExtensionCount = nenabled,
        .ppEnabledExtensionNames = enabled,
    };
    r = vkCreateDevice(g_phys, &dci, NULL, &g_dev);
    printf("VK_CREATE_DEVICE result=%d enabled_extensions=%u\n", r, nenabled);
    if (r != VK_SUCCESS) return 0;
    vkGetDeviceQueue(g_dev, g_qfam, 0, &g_queue);

    VkCommandPoolCreateInfo cpi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = g_qfam,
    };
    r = vkCreateCommandPool(g_dev, &cpi, NULL, &g_cmd_pool);
    printf("VK_CREATE_COMMAND_POOL result=%d\n", r);
    if (r != VK_SUCCESS) return 0;

    p_get_memory_fd =
        (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(g_dev, "vkGetMemoryFdKHR");
    p_get_semaphore_fd = (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(
        g_dev, "vkGetSemaphoreFdKHR");
    p_import_semaphore_fd = (PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(
        g_dev, "vkImportSemaphoreFdKHR");
    p_get_fence_fd =
        (PFN_vkGetFenceFdKHR)vkGetDeviceProcAddr(g_dev, "vkGetFenceFdKHR");
    p_import_fence_fd = (PFN_vkImportFenceFdKHR)vkGetDeviceProcAddr(
        g_dev, "vkImportFenceFdKHR");
    p_signal_semaphore = (PFN_vkSignalSemaphore)vkGetDeviceProcAddr(
        g_dev, "vkSignalSemaphore");
    if (!p_signal_semaphore)
        p_signal_semaphore = (PFN_vkSignalSemaphore)vkGetDeviceProcAddr(
            g_dev, "vkSignalSemaphoreKHR");
    p_wait_semaphores =
        (PFN_vkWaitSemaphores)vkGetDeviceProcAddr(g_dev, "vkWaitSemaphores");
    if (!p_wait_semaphores)
        p_wait_semaphores = (PFN_vkWaitSemaphores)vkGetDeviceProcAddr(
            g_dev, "vkWaitSemaphoresKHR");
    p_get_semaphore_counter =
        (PFN_vkGetSemaphoreCounterValue)vkGetDeviceProcAddr(
            g_dev, "vkGetSemaphoreCounterValue");
    if (!p_get_semaphore_counter)
        p_get_semaphore_counter =
            (PFN_vkGetSemaphoreCounterValue)vkGetDeviceProcAddr(
                g_dev, "vkGetSemaphoreCounterValueKHR");
    printf("VK_PROC getMemoryFd=%p getSemaphoreFd=%p importSemaphoreFd=%p\n",
           (void *)p_get_memory_fd, (void *)p_get_semaphore_fd,
           (void *)p_import_semaphore_fd);
    printf("VK_PROC getFenceFd=%p importFenceFd=%p signal=%p wait=%p "
           "counter=%p\n",
           (void *)p_get_fence_fd, (void *)p_import_fence_fd,
           (void *)p_signal_semaphore, (void *)p_wait_semaphores,
           (void *)p_get_semaphore_counter);
    vk_setup_queue();
    return 1;
}

static void vk_external_props(void) {
    section("Vulkan external handle capabilities");
    const VkExternalMemoryHandleTypeFlagBits buf_types[] = {
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
    };
    const char *buf_names[] = {"OPAQUE_FD", "DMA_BUF", "AHARDWAREBUFFER"};
    for (size_t i = 0; i < sizeof(buf_types) / sizeof(buf_types[0]); ++i) {
        VkPhysicalDeviceExternalBufferInfo bi = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                     VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .handleType = buf_types[i],
        };
        VkExternalBufferProperties bp = {
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES,
        };
        vkGetPhysicalDeviceExternalBufferProperties(g_phys, &bi, &bp);
        printf("VK_EXT_BUFFER %s features=0x%x exportFrom=0x%x "
               "compatible=0x%x\n",
               buf_names[i],
               bp.externalMemoryProperties.externalMemoryFeatures,
               bp.externalMemoryProperties.exportFromImportedHandleTypes,
               bp.externalMemoryProperties.compatibleHandleTypes);
    }
    const VkExternalSemaphoreHandleTypeFlagBits sem_types[] = {
        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    const char *sem_names[] = {"OPAQUE_FD", "SYNC_FD"};
    for (size_t i = 0; i < sizeof(sem_types) / sizeof(sem_types[0]); ++i) {
        VkPhysicalDeviceExternalSemaphoreInfo ei = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
            .handleType = sem_types[i],
        };
        VkExternalSemaphoreProperties ep = {
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES,
        };
        vkGetPhysicalDeviceExternalSemaphoreProperties(g_phys, &ei, &ep);
        printf("VK_EXT_SEMAPHORE %s features=0x%x exportFrom=0x%x "
               "compatible=0x%x\n",
               sem_names[i], ep.externalSemaphoreFeatures,
               ep.exportFromImportedHandleTypes, ep.compatibleHandleTypes);
        VkSemaphoreTypeCreateInfo st = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
            .initialValue = 0,
        };
        VkPhysicalDeviceExternalSemaphoreInfo tsi = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
            .pNext = &st,
            .handleType = sem_types[i],
        };
        VkExternalSemaphoreProperties tep = {
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES,
        };
        vkGetPhysicalDeviceExternalSemaphoreProperties(g_phys, &tsi, &tep);
        printf("VK_EXT_SEMAPHORE TIMELINE %s features=0x%x exportFrom=0x%x "
               "compatible=0x%x\n",
               sem_names[i], tep.externalSemaphoreFeatures,
               tep.exportFromImportedHandleTypes, tep.compatibleHandleTypes);
    }
    const VkExternalFenceHandleTypeFlagBits fence_types[] = {
        VK_EXTERNAL_FENCE_HANDLE_TYPE_OPAQUE_FD_BIT,
        VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    const char *fence_names[] = {"OPAQUE_FD", "SYNC_FD"};
    for (size_t i = 0; i < sizeof(fence_types) / sizeof(fence_types[0]); ++i) {
        VkPhysicalDeviceExternalFenceInfo ei = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_FENCE_INFO,
            .handleType = fence_types[i],
        };
        VkExternalFenceProperties ep = {
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_FENCE_PROPERTIES,
        };
        vkGetPhysicalDeviceExternalFenceProperties(g_phys, &ei, &ep);
        printf("VK_EXT_FENCE %s features=0x%x exportFrom=0x%x "
               "compatible=0x%x\n",
               fence_names[i], ep.externalFenceFeatures,
               ep.exportFromImportedHandleTypes, ep.compatibleHandleTypes);
    }
}

static void vk_buffer_dmabuf_test(void) {
    section("Vulkan VkBuffer dma-buf export/import");
    if (!g_ext_dma_buf || !g_ext_external_memory_fd || !p_get_memory_fd) {
        printf("VK_BUFFER_DMABUF result=SKIPPED (dma_buf=%d external_memory_fd=%d "
               "proc=%p)\n",
               g_ext_dma_buf, g_ext_external_memory_fd,
               (void *)p_get_memory_fd);
        return;
    }
    const VkDeviceSize size = 64 * 64 * 4;
    const VkBufferUsageFlags usage =
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    struct exported_buffer ex;
    memset(&ex, 0, sizeof(ex));
    ex.fd = -1;
    VkResult r = create_buffer_export_dmabuf(size, usage, &ex);
    printf("VK_BUFFER_EXPORT_ALLOC_AND_FD result=%d fd=%d\n", r, ex.fd);
    if (r != VK_SUCCESS || ex.fd < 0) return;

    struct stat st;
    if (fstat(ex.fd, &st) == 0)
        printf("VK_BUFFER_DMABUF_FSTAT mode=0%o size=%lld\n", st.st_mode,
               (long long)st.st_size);

    VkBuffer bufB = VK_NULL_HANDLE;
    VkDeviceMemory memB = VK_NULL_HANDLE;
    r = create_buffer_import_dmabuf(size, usage, ex.fd, &bufB, &memB);
    printf("VK_BUFFER_IMPORT result=%d\n", r);
    if (r != VK_SUCCESS) {
        close(ex.fd);
        return;
    }

    VkBuffer stage = VK_NULL_HANDLE;
    VkDeviceMemory smem = VK_NULL_HANDLE;
    void *map = NULL;
    r = create_staging(size, &stage, &smem, &map);
    printf("VK_BUFFER_STAGING result=%d map=%p\n", r, map);
    if (r != VK_SUCCESS) return;

    VkCommandBuffer cmd;
    r = run_cmd_begin(&cmd);
    if (r != VK_SUCCESS) return;
    vkCmdFillBuffer(cmd, ex.buf, 0, size, 0xFF804020u);
    VkMemoryBarrier mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0,
                         NULL);
    VkBufferCopy region = {.srcOffset = 0, .dstOffset = 0, .size = size};
    vkCmdCopyBuffer(cmd, bufB, stage, 1, &region);
    VkResult wr = run_cmd_end(cmd);
    printf("VK_BUFFER_EXPORT_IMPORT_COPY result=%d\n", wr);
    if (wr == VK_SUCCESS) {
        uint32_t val = 0;
        memcpy(&val, map, sizeof(val));
        printf("VK_BUFFER_EXPORT_IMPORT_READBACK=0x%08x expected=0xff804020\n",
               val);
        printf("VK_BUFFER_EXPORT_IMPORT_PIXEL_A=0x%02x,0x%02x,0x%02x,0x%02x\n",
               ((uint8_t *)map)[0], ((uint8_t *)map)[1], ((uint8_t *)map)[2],
               ((uint8_t *)map)[3]);
    }
    if (g_ctx != EGL_NO_CONTEXT) {
        glFinish();
        egl_try_dmabuf_import("vk_buffer_export", ex.fd, DRM_FORMAT_ABGR8888,
                              64, 64, 64 * 4, 0, 0);
    }

    vkUnmapMemory(g_dev, smem);
    vkDestroyBuffer(g_dev, stage, NULL);
    vkFreeMemory(g_dev, smem, NULL);
    vkDestroyBuffer(g_dev, bufB, NULL);
    vkFreeMemory(g_dev, memB, NULL);
    close(ex.fd);
    vkDestroyBuffer(g_dev, ex.buf, NULL);
    vkFreeMemory(g_dev, ex.mem, NULL);
}

static void vk_image_dmabuf_test(void) {
    section("Vulkan VkImage dma-buf export");
    printf("VK_EXT_image_drm_format_modifier=%d\n", g_ext_format_modifier);
    if (!g_ext_dma_buf) {
        printf("VK_IMAGE_DMABUF result=SKIPPED (no external_memory_dma_buf)\n");
        return;
    }
    const VkFormat formats[] = {VK_FORMAT_R8G8B8A8_UNORM,
                                VK_FORMAT_B8G8R8A8_UNORM};
    const VkImageTiling tilings[] = {VK_IMAGE_TILING_OPTIMAL,
                                     VK_IMAGE_TILING_LINEAR};
    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    int created = 0;
    for (size_t fi = 0; fi < sizeof(formats) / sizeof(formats[0]); ++fi) {
        for (size_t ti = 0; ti < sizeof(tilings) / sizeof(tilings[0]); ++ti) {
            VkPhysicalDeviceExternalImageFormatInfo eifi = {
                .sType =
                    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
                .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
            };
            VkPhysicalDeviceImageFormatInfo2 ifi = {
                .sType =
                    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
                .pNext = &eifi,
                .format = formats[fi],
                .type = VK_IMAGE_TYPE_2D,
                .tiling = tilings[ti],
                .usage = usage,
            };
            VkExternalImageFormatProperties eifp = {
                .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
            };
            VkImageFormatProperties2 ifp = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
                .pNext = &eifp,
            };
            VkResult qr = vkGetPhysicalDeviceImageFormatProperties2(g_phys, &ifi,
                                                                    &ifp);
            printf("VK_IMAGE_FORMAT_QUERY format=%d tiling=%d result=%d "
                   "features=0x%x exportFrom=0x%x compatible=0x%x\n",
                   formats[fi], tilings[ti], qr,
                   eifp.externalMemoryProperties.externalMemoryFeatures,
                   eifp.externalMemoryProperties.exportFromImportedHandleTypes,
                   eifp.externalMemoryProperties.compatibleHandleTypes);
            if (qr != VK_SUCCESS) continue;
            if (!(eifp.externalMemoryProperties.externalMemoryFeatures &
                  VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)) {
                printf("VK_IMAGE_FORMAT_QUERY format=%d tiling=%d not "
                       "EXPORTABLE\n",
                       formats[fi], tilings[ti]);
                continue;
            }
            VkExternalMemoryImageCreateInfo em = {
                .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
                .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
            };
            VkImageCreateInfo ci = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                .pNext = &em,
                .imageType = VK_IMAGE_TYPE_2D,
                .format = formats[fi],
                .extent = {64, 64, 1},
                .mipLevels = 1,
                .arrayLayers = 1,
                .samples = VK_SAMPLE_COUNT_1_BIT,
                .tiling = tilings[ti],
                .usage = usage,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            };
            VkImage img = VK_NULL_HANDLE;
            VkResult ckr = vkCreateImage(g_dev, &ci, NULL, &img);
            printf("VK_IMAGE_EXPORT_CREATE format=%d tiling=%d result=%d\n",
                   formats[fi], tilings[ti], ckr);
            if (ckr != VK_SUCCESS) continue;
            VkImageMemoryRequirementsInfo2 ri = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
                .image = img,
            };
            VkMemoryDedicatedRequirements dreq = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS,
            };
            VkMemoryRequirements2 req = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,
                .pNext = &dreq,
            };
            vkGetImageMemoryRequirements2(g_dev, &ri, &req);
            printf("VK_IMAGE_EXPORT_REQ size=%llu bits=0x%x dedicated=%d/%d\n",
                   (unsigned long long)req.memoryRequirements.size,
                   req.memoryRequirements.memoryTypeBits,
                   dreq.requiresDedicatedAllocation,
                   dreq.prefersDedicatedAllocation);
            uint32_t idx = 0;
            if (!find_mem_type(req.memoryRequirements.memoryTypeBits, 0, &idx)) {
                printf("VK_IMAGE_EXPORT result=FAIL (no memory type)\n");
                vkDestroyImage(g_dev, img, NULL);
                continue;
            }
            VkExportMemoryAllocateInfo ex = {
                .sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
                .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
            };
            VkMemoryDedicatedAllocateInfo ded = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
                .image = img,
            };
            VkMemoryAllocateInfo mi = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .pNext = &ex,
                .allocationSize = req.memoryRequirements.size,
                .memoryTypeIndex = idx,
            };
            ex.pNext = &ded;
            VkDeviceMemory mem = VK_NULL_HANDLE;
            VkResult ar = vkAllocateMemory(g_dev, &mi, NULL, &mem);
            printf("VK_IMAGE_EXPORT_ALLOC result=%d\n", ar);
            if (ar != VK_SUCCESS) {
                vkDestroyImage(g_dev, img, NULL);
                continue;
            }
            VkResult br = vkBindImageMemory(g_dev, img, mem, 0);
            printf("VK_IMAGE_EXPORT_BIND result=%d\n", br);
            if (br == VK_SUCCESS) {
                VkMemoryGetFdInfoKHR gi = {
                    .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
                    .memory = mem,
                    .handleType =
                        VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
                };
                int fd = -1;
                VkResult fr = p_get_memory_fd(g_dev, &gi, &fd);
                printf("VK_IMAGE_DMABUF_FD format=%d tiling=%d result=%d fd=%d\n",
                       formats[fi], tilings[ti], fr, fd);
                if (fr == VK_SUCCESS && fd >= 0) close(fd);
                created = 1;
            }
            vkDestroyImage(g_dev, img, NULL);
            vkFreeMemory(g_dev, mem, NULL);
            if (created) return;
        }
    }
    if (!created)
        printf("VK_IMAGE_DMABUF result=FAIL (no exportable image created)\n");
}

static void vk_ahb_image_test(void) {
    section("Vulkan AHB -> VkImage");
    if (!g_ext_ahb) {
        printf("VK_AHB_IMAGE result=SKIPPED (extension missing)\n");
        return;
    }
    const uint64_t cpu_usage = AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
                               AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
    const uint64_t gpu_usage = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
                               AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
    AHardwareBuffer *ahb = alloc_ahb("vk_image", 64, 64,
                                     AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
                                     gpu_usage | cpu_usage);
    int cpu_readable = 1;
    if (!ahb) {
        cpu_readable = 0;
        ahb = alloc_ahb("vk_image_gpu_only", 64, 64,
                        AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, gpu_usage);
    }
    if (!ahb) return;
    VkAndroidHardwareBufferFormatPropertiesANDROID fmtp = {
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
    };
    VkAndroidHardwareBufferPropertiesANDROID props = {
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
        .pNext = &fmtp,
    };
    VkResult r = vkGetAndroidHardwareBufferPropertiesANDROID(g_dev, ahb, &props);
    printf("VK_AHB_IMAGE_PROPS result=%d alloc_size=%llu memory_type_bits=0x%x "
           "format=%d external_format=0x%llx format_features=0x%x\n",
           r, (unsigned long long)props.allocationSize, props.memoryTypeBits,
           fmtp.format, (unsigned long long)fmtp.externalFormat,
           (unsigned)fmtp.formatFeatures);
    if (r != VK_SUCCESS) return;

    VkExternalMemoryImageCreateInfo em = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
    };
    VkImageCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &em,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = {64, 64, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImage img = VK_NULL_HANDLE;
    r = vkCreateImage(g_dev, &ci, NULL, &img);
    printf("VK_AHB_IMAGE_CREATE result=%d\n", r);
    if (r != VK_SUCCESS) return;

    VkImageMemoryRequirementsInfo2 ri = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
        .image = img,
    };
    VkMemoryDedicatedRequirements dreq = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS,
    };
    VkMemoryRequirements2 req = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,
        .pNext = &dreq,
    };
    vkGetImageMemoryRequirements2(g_dev, &ri, &req);
    printf("VK_AHB_IMAGE_REQ size=%llu bits=0x%x dedicated=%d/%d\n",
           (unsigned long long)req.memoryRequirements.size,
           req.memoryRequirements.memoryTypeBits, dreq.requiresDedicatedAllocation,
           dreq.prefersDedicatedAllocation);
    uint32_t idx = 0;
    if (!find_mem_type(req.memoryRequirements.memoryTypeBits & props.memoryTypeBits,
                       0, &idx) &&
        !find_mem_type(props.memoryTypeBits, 0, &idx)) {
        printf("VK_AHB_IMAGE_ALLOC result=FAIL (no memory type)\n");
        return;
    }
    VkImportAndroidHardwareBufferInfoANDROID imp = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .buffer = ahb,
    };
    VkMemoryDedicatedAllocateInfo ded = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .image = img,
    };
    VkMemoryAllocateInfo mi = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &imp,
        .allocationSize = props.allocationSize,
        .memoryTypeIndex = idx,
    };
    imp.pNext = &ded;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    r = vkAllocateMemory(g_dev, &mi, NULL, &mem);
    printf("VK_AHB_IMAGE_ALLOC result=%d\n", r);
    if (r != VK_SUCCESS) return;
    r = vkBindImageMemory(g_dev, img, mem, 0);
    printf("VK_AHB_IMAGE_BIND result=%d\n", r);
    if (r != VK_SUCCESS) return;

    VkBuffer stage = VK_NULL_HANDLE;
    VkDeviceMemory smem = VK_NULL_HANDLE;
    void *map = NULL;
    r = create_staging(64 * 64 * 4, &stage, &smem, &map);
    if (r != VK_SUCCESS) {
        printf("VK_AHB_IMAGE_STAGING result=%d\n", r);
        return;
    }
    VkCommandBuffer cmd;
    r = run_cmd_begin(&cmd);
    if (r != VK_SUCCESS) return;
    VkImageSubresourceRange range = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img,
        .subresourceRange = range,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                         &b1);
    VkClearColorValue color = {.float32 = {0.25f, 0.5f, 0.75f, 1.0f}};
    vkCmdClearColorImage(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color,
                         1, &range);
    VkImageMemoryBarrier b2 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img,
        .subresourceRange = range,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                         &b2);
    VkBufferImageCopy region = {
        .bufferOffset = 0,
        .bufferRowLength = 0,
        .bufferImageHeight = 0,
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageOffset = {0, 0, 0},
        .imageExtent = {64, 64, 1},
    };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, stage,
                           1, &region);
    VkResult wr = run_cmd_end(cmd);
    printf("VK_AHB_IMAGE_CLEAR_COPY result=%d\n", wr);
    if (wr == VK_SUCCESS) {
        const uint8_t *p =
            (const uint8_t *)map + (32 * 64 + 32) * 4;
        printf("VK_AHB_IMAGE_GPU_CLEAR_READBACK=0x%02x,0x%02x,0x%02x,0x%02x "
               "expected=0x40,0x80,0xbf,0xff\n",
               p[0], p[1], p[2], p[3]);
    }
    ahb_cpu_read("vk_image", ahb, 32, 32, cpu_readable);

    vkUnmapMemory(g_dev, smem);
    vkDestroyBuffer(g_dev, stage, NULL);
    vkFreeMemory(g_dev, smem, NULL);
    vkDestroyImage(g_dev, img, NULL);
    vkFreeMemory(g_dev, mem, NULL);
    AHardwareBuffer_release(ahb);
}

static void vk_ahb_buffer_test(void) {
    section("Vulkan AHB -> VkBuffer");
    if (!g_ext_ahb) {
        printf("VK_AHB_BUFFER result=SKIPPED (extension missing)\n");
        return;
    }
    const VkDeviceSize size = 4096;
    AHardwareBuffer *ahb = alloc_ahb(
        "vk_buffer", (uint32_t)size, 1, AHARDWAREBUFFER_FORMAT_BLOB,
        AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER |
            AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
            AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN);
    if (!ahb) return;
    VkAndroidHardwareBufferPropertiesANDROID props = {
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
    };
    VkResult r = vkGetAndroidHardwareBufferPropertiesANDROID(g_dev, ahb, &props);
    printf("VK_AHB_BUFFER_PROPS result=%d alloc_size=%llu memory_type_bits=0x%x\n",
           r, (unsigned long long)props.allocationSize, props.memoryTypeBits);
    if (r != VK_SUCCESS) return;
    VkExternalMemoryBufferCreateInfo em = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
    };
    VkBufferCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext = &em,
        .size = size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                 VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkBuffer buf = VK_NULL_HANDLE;
    r = vkCreateBuffer(g_dev, &ci, NULL, &buf);
    printf("VK_AHB_BUFFER_CREATE result=%d\n", r);
    if (r != VK_SUCCESS) return;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g_dev, buf, &req);
    uint32_t idx = 0;
    if (!find_mem_type(req.memoryTypeBits & props.memoryTypeBits, 0, &idx) &&
        !find_mem_type(props.memoryTypeBits, 0, &idx)) {
        printf("VK_AHB_BUFFER_ALLOC result=FAIL (no memory type)\n");
        return;
    }
    VkImportAndroidHardwareBufferInfoANDROID imp = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .buffer = ahb,
    };
    VkMemoryDedicatedAllocateInfo ded = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .buffer = buf,
    };
    VkMemoryAllocateInfo mi = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &imp,
        .allocationSize = props.allocationSize,
        .memoryTypeIndex = idx,
    };
    imp.pNext = &ded;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    r = vkAllocateMemory(g_dev, &mi, NULL, &mem);
    printf("VK_AHB_BUFFER_ALLOC result=%d\n", r);
    if (r != VK_SUCCESS) return;
    r = vkBindBufferMemory(g_dev, buf, mem, 0);
    printf("VK_AHB_BUFFER_BIND result=%d\n", r);
    if (r != VK_SUCCESS) return;

    VkBuffer stage = VK_NULL_HANDLE;
    VkDeviceMemory smem = VK_NULL_HANDLE;
    void *map = NULL;
    r = create_staging(size, &stage, &smem, &map);
    if (r != VK_SUCCESS) {
        printf("VK_AHB_BUFFER_STAGING result=%d\n", r);
        return;
    }
    VkCommandBuffer cmd;
    r = run_cmd_begin(&cmd);
    if (r != VK_SUCCESS) return;
    vkCmdFillBuffer(cmd, buf, 0, size, 0xDEADBEEFu);
    VkMemoryBarrier mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0,
                         NULL);
    VkBufferCopy region = {.srcOffset = 0, .dstOffset = 0, .size = size};
    vkCmdCopyBuffer(cmd, buf, stage, 1, &region);
    VkResult wr = run_cmd_end(cmd);
    printf("VK_AHB_BUFFER_FILL_COPY result=%d\n", wr);
    if (wr == VK_SUCCESS) {
        uint32_t val = 0;
        memcpy(&val, map, sizeof(val));
        printf("VK_AHB_BUFFER_GPU_FILL_READBACK=0x%08x expected=0xdeadbeef\n",
               val);
    }
    ahb_cpu_read("vk_buffer", ahb, 0, 0, 1);

    vkUnmapMemory(g_dev, smem);
    vkDestroyBuffer(g_dev, stage, NULL);
    vkFreeMemory(g_dev, smem, NULL);
    vkDestroyBuffer(g_dev, buf, NULL);
    vkFreeMemory(g_dev, mem, NULL);
    AHardwareBuffer_release(ahb);
}

static VkResult submit_with_fence(VkCommandBuffer cmd, VkSemaphore wait_sem,
                                  VkSemaphore signal_sem, VkFence fence) {
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
        .waitSemaphoreCount = wait_sem ? 1 : 0,
        .pWaitSemaphores = wait_sem ? &wait_sem : NULL,
        .pWaitDstStageMask = wait_sem ? &stage : NULL,
        .signalSemaphoreCount = signal_sem ? 1 : 0,
        .pSignalSemaphores = signal_sem ? &signal_sem : NULL,
    };
    VkResult r = vkQueueSubmit(g_queue, 1, &si, fence);
    if (r != VK_SUCCESS) return r;
    return vkWaitForFences(g_dev, 1, &fence, VK_TRUE, 5000000000ULL);
}

static void vk_sync_test(void) {
    section("Vulkan external semaphore/fence runtime");
    if (!g_ext_external_semaphore_fd || !g_ext_external_fence_fd ||
        !p_get_semaphore_fd || !p_import_semaphore_fd || !p_get_fence_fd ||
        !p_import_fence_fd) {
        printf("VK_SYNC result=SKIPPED (sem_fd=%d fence_fd=%d procs=%p,%p,%p,%p)\n",
               g_ext_external_semaphore_fd, g_ext_external_fence_fd,
               (void *)p_get_semaphore_fd, (void *)p_import_semaphore_fd,
               (void *)p_get_fence_fd, (void *)p_import_fence_fd);
        return;
    }

    /* Binary semaphore: signal it on the queue, export the signaled state and
     * import it into a second semaphore that the next submit waits on. */
    VkExportSemaphoreCreateInfo sex = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
    };
    VkSemaphoreCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &sex,
    };
    VkSemaphore semA = VK_NULL_HANDLE, semB = VK_NULL_HANDLE;
    VkResult r = vkCreateSemaphore(g_dev, &sci, NULL, &semA);
    printf("VK_SEMAPHORE_BINARY_CREATE_A result=%d\n", r);
    if (r == VK_SUCCESS) {
        r = vkCreateSemaphore(g_dev, &sci, NULL, &semB);
        printf("VK_SEMAPHORE_BINARY_CREATE_B result=%d\n", r);
    }
    if (semA != VK_NULL_HANDLE && semB != VK_NULL_HANDLE) {
        VkCommandBuffer cmd;
        VkFence fence = VK_NULL_HANDLE;
        VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (run_cmd_begin(&cmd) == VK_SUCCESS &&
            vkEndCommandBuffer(cmd) == VK_SUCCESS &&
            vkCreateFence(g_dev, &fi, NULL, &fence) == VK_SUCCESS) {
            VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            VkSubmitInfo si = {
                .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .commandBufferCount = 1,
                .pCommandBuffers = &cmd,
                .pWaitDstStageMask = &stage,
                .signalSemaphoreCount = 1,
                .pSignalSemaphores = &semA,
            };
            r = vkQueueSubmit(g_queue, 1, &si, fence);
            VkResult wr = r;
            if (r == VK_SUCCESS)
                wr = vkWaitForFences(g_dev, 1, &fence, VK_TRUE, 5000000000ULL);
            printf("VK_SEMAPHORE_BINARY_SIGNAL_SUBMIT result=%d wait=%d\n", r,
                   wr);
            vkDestroyFence(g_dev, fence, NULL);
            vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, &cmd);
            VkSemaphoreGetFdInfoKHR gfi = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
                .semaphore = semA,
                .handleType =
                    VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
            };
            int fd = -1;
            VkResult fr = p_get_semaphore_fd(g_dev, &gfi, &fd);
            printf("VK_SEMAPHORE_BINARY_EXPORT result=%d fd=%d errno=%d\n", fr,
                   fd, errno);
            if (fr == VK_SUCCESS && fd >= 0) {
                VkImportSemaphoreFdInfoKHR ifi = {
                    .sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
                    .semaphore = semB,
                    .handleType =
                        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
                    .fd = fd,
                };
                VkResult ir = p_import_semaphore_fd(g_dev, &ifi);
                printf("VK_SEMAPHORE_BINARY_IMPORT result=%d\n", ir);
                if (ir == VK_SUCCESS) {
                    if (run_cmd_begin(&cmd) == VK_SUCCESS &&
                        vkEndCommandBuffer(cmd) == VK_SUCCESS &&
                        vkCreateFence(g_dev, &fi, NULL, &fence) ==
                            VK_SUCCESS) {
                        VkResult wr2 =
                            submit_with_fence(cmd, semB, VK_NULL_HANDLE, fence);
                        printf("VK_SEMAPHORE_BINARY_WAIT_SUBMIT result=%d\n",
                               wr2);
                        vkDestroyFence(g_dev, fence, NULL);
                        vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, &cmd);
                    }
                }
            }
        }
    }

    /* Timeline semaphore: ask for an exportable timeline semaphore, export it
     * to an opaque fd, import it into a second timeline semaphore and check
     * that a host signal of one is observed by a wait on the other. */
    printf("VK_TIMELINE_EXT=%d feature=%d signal_proc=%p wait_proc=%p\n",
           g_ext_timeline, g_timeline_feature, (void *)p_signal_semaphore,
           (void *)p_wait_semaphores);
    if (g_ext_timeline && g_timeline_feature && p_signal_semaphore &&
        p_wait_semaphores) {
        VkSemaphoreTypeCreateInfo tsi = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
            .initialValue = 0,
        };
        VkExportSemaphoreCreateInfo tex = {
            .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
            .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
        };
        VkSemaphoreCreateInfo tci = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = &tsi,
        };
        tsi.pNext = &tex;
        VkSemaphore tsemA = VK_NULL_HANDLE, tsemB = VK_NULL_HANDLE;
        r = vkCreateSemaphore(g_dev, &tci, NULL, &tsemA);
        printf("VK_TIMELINE_CREATE_A result=%d\n", r);
        if (r == VK_SUCCESS) {
            VkSemaphoreTypeCreateInfo tsiB = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
                .initialValue = 0,
            };
            VkSemaphoreCreateInfo tciB = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
                .pNext = &tsiB,
            };
            r = vkCreateSemaphore(g_dev, &tciB, NULL, &tsemB);
            printf("VK_TIMELINE_CREATE_B result=%d\n", r);
        }
        if (tsemA != VK_NULL_HANDLE && tsemB != VK_NULL_HANDLE) {
            VkSemaphoreGetFdInfoKHR gfi = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
                .semaphore = tsemA,
                .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
            };
            int fd = -1;
            VkResult fr = p_get_semaphore_fd(g_dev, &gfi, &fd);
            printf("VK_TIMELINE_EXPORT result=%d fd=%d errno=%d\n", fr, fd,
                   errno);
            if (fr == VK_SUCCESS && fd >= 0) {
                VkImportSemaphoreFdInfoKHR ifi = {
                    .sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
                    .semaphore = tsemB,
                    .handleType =
                        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
                    .fd = fd,
                };
                VkResult ir = p_import_semaphore_fd(g_dev, &ifi);
                printf("VK_TIMELINE_IMPORT result=%d\n", ir);
                if (ir == VK_SUCCESS) {
                    VkSemaphoreSignalInfo sig = {
                        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO,
                        .semaphore = tsemA,
                        .value = 7,
                    };
                    VkResult sr = p_signal_semaphore(g_dev, &sig);
                    uint64_t want = 7;
                    uint64_t got = 0;
                    VkSemaphoreWaitInfo wi = {
                        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
                        .semaphoreCount = 1,
                        .pSemaphores = &tsemB,
                        .pValues = &want,
                    };
                    VkResult wr = p_wait_semaphores(g_dev, &wi, 1000000000ULL);
                    if (p_get_semaphore_counter)
                        p_get_semaphore_counter(g_dev, tsemA, &got);
                    printf("VK_TIMELINE_SIGNAL result=%d WAIT result=%d "
                           "counterA=%llu\n",
                           sr, wr, (unsigned long long)got);
                }
            }
        }
    }

    /* The driver advertises SYNC_FD (not OPAQUE_FD) for semaphores, so also
     * test a signaled binary semaphore exported as a sync_file. */
    VkExportSemaphoreCreateInfo sexs = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkSemaphoreCreateInfo scis = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &sexs,
    };
    VkSemaphore semSA = VK_NULL_HANDLE, semSB = VK_NULL_HANDLE;
    r = vkCreateSemaphore(g_dev, &scis, NULL, &semSA);
    printf("VK_SEMAPHORE_SYNCFD_CREATE_A result=%d\n", r);
    if (r == VK_SUCCESS) {
        r = vkCreateSemaphore(g_dev, &scis, NULL, &semSB);
        printf("VK_SEMAPHORE_SYNCFD_CREATE_B result=%d\n", r);
    }
    if (semSA != VK_NULL_HANDLE && semSB != VK_NULL_HANDLE) {
        VkCommandBuffer cmd;
        VkFence fence = VK_NULL_HANDLE;
        VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (run_cmd_begin(&cmd) == VK_SUCCESS &&
            vkEndCommandBuffer(cmd) == VK_SUCCESS &&
            vkCreateFence(g_dev, &fi, NULL, &fence) == VK_SUCCESS) {
            VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            VkSubmitInfo si = {
                .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .commandBufferCount = 1,
                .pCommandBuffers = &cmd,
                .pWaitDstStageMask = &stage,
                .signalSemaphoreCount = 1,
                .pSignalSemaphores = &semSA,
            };
            VkResult sr = vkQueueSubmit(g_queue, 1, &si, fence);
            VkResult wr = sr;
            if (sr == VK_SUCCESS)
                wr = vkWaitForFences(g_dev, 1, &fence, VK_TRUE, 5000000000ULL);
            printf("VK_SEMAPHORE_SYNCFD_SIGNAL_SUBMIT result=%d wait=%d\n", sr,
                   wr);
            vkDestroyFence(g_dev, fence, NULL);
            vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, &cmd);
            VkSemaphoreGetFdInfoKHR gfi = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
                .semaphore = semSA,
                .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
            };
            int fd = -1;
            VkResult fr = p_get_semaphore_fd(g_dev, &gfi, &fd);
            printf("VK_SEMAPHORE_SYNCFD_EXPORT result=%d fd=%d errno=%d\n", fr,
                   fd, errno);
            if (fr == VK_SUCCESS && fd >= 0) {
                VkImportSemaphoreFdInfoKHR ifi = {
                    .sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
                    .semaphore = semSB,
                    .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
                    .fd = fd,
                };
                VkResult ir = p_import_semaphore_fd(g_dev, &ifi);
                printf("VK_SEMAPHORE_SYNCFD_IMPORT result=%d\n", ir);
                if (ir == VK_SUCCESS) {
                    if (run_cmd_begin(&cmd) == VK_SUCCESS &&
                        vkEndCommandBuffer(cmd) == VK_SUCCESS &&
                        vkCreateFence(g_dev, &fi, NULL, &fence) ==
                            VK_SUCCESS) {
                        VkResult wr2 =
                            submit_with_fence(cmd, semSB, VK_NULL_HANDLE, fence);
                        printf("VK_SEMAPHORE_SYNCFD_WAIT_SUBMIT result=%d\n",
                               wr2);
                        vkDestroyFence(g_dev, fence, NULL);
                        vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, &cmd);
                    }
                }
            }
        }
    }

    /* Fence: submit with a fence, export its signaled sync_file, import that
     * into a second fence and wait for it. */
    VkExportFenceCreateInfo fex = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_OPAQUE_FD_BIT,
    };
    VkFenceCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .pNext = &fex,
    };
    VkFence fA = VK_NULL_HANDLE, fB = VK_NULL_HANDLE;
    r = vkCreateFence(g_dev, &fci, NULL, &fA);
    printf("VK_FENCE_CREATE_A result=%d\n", r);
    if (r == VK_SUCCESS) {
        VkCommandBuffer cmd;
        if (run_cmd_begin(&cmd) == VK_SUCCESS &&
            vkEndCommandBuffer(cmd) == VK_SUCCESS) {
            VkSubmitInfo si = {
                .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .commandBufferCount = 1,
                .pCommandBuffers = &cmd,
            };
            VkResult sr = vkQueueSubmit(g_queue, 1, &si, fA);
            VkResult wr = sr;
            if (sr == VK_SUCCESS)
                wr = vkWaitForFences(g_dev, 1, &fA, VK_TRUE, 5000000000ULL);
            printf("VK_FENCE_SIGNAL_SUBMIT result=%d wait=%d\n", sr, wr);
            vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, &cmd);
        }
        VkFenceGetFdInfoKHR gfi = {
            .sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR,
            .fence = fA,
            .handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_OPAQUE_FD_BIT,
        };
        int fd = -1;
        VkResult fr = p_get_fence_fd(g_dev, &gfi, &fd);
        printf("VK_FENCE_EXPORT result=%d fd=%d errno=%d\n", fr, fd, errno);
        if (fr == VK_SUCCESS && fd >= 0) {
            VkFenceCreateInfo fiB = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            VkResult cr = vkCreateFence(g_dev, &fiB, NULL, &fB);
            printf("VK_FENCE_CREATE_B result=%d\n", cr);
            if (cr == VK_SUCCESS) {
                VkImportFenceFdInfoKHR ifi = {
                    .sType = VK_STRUCTURE_TYPE_IMPORT_FENCE_FD_INFO_KHR,
                    .fence = fB,
                    .handleType =
                        VK_EXTERNAL_FENCE_HANDLE_TYPE_OPAQUE_FD_BIT,
                    .fd = fd,
                };
                VkResult ir = p_import_fence_fd(g_dev, &ifi);
                printf("VK_FENCE_IMPORT result=%d\n", ir);
                VkResult wr = VK_ERROR_UNKNOWN;
                if (ir == VK_SUCCESS)
                    wr = vkWaitForFences(g_dev, 1, &fB, VK_TRUE, 1000000000ULL);
                printf("VK_FENCE_IMPORT_WAIT result=%d\n", wr);
            }
        }
    }

    /* Fence SYNC_FD: the advertised fence handle type. */
    VkExportFenceCreateInfo fexs = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkFenceCreateInfo fcis = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .pNext = &fexs,
    };
    VkFence fsA = VK_NULL_HANDLE, fsB = VK_NULL_HANDLE;
    r = vkCreateFence(g_dev, &fcis, NULL, &fsA);
    printf("VK_FENCE_SYNCFD_CREATE_A result=%d\n", r);
    if (r == VK_SUCCESS) {
        VkCommandBuffer cmd;
        if (run_cmd_begin(&cmd) == VK_SUCCESS &&
            vkEndCommandBuffer(cmd) == VK_SUCCESS) {
            VkSubmitInfo si = {
                .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .commandBufferCount = 1,
                .pCommandBuffers = &cmd,
            };
            VkResult sr = vkQueueSubmit(g_queue, 1, &si, fsA);
            VkResult wr = sr;
            if (sr == VK_SUCCESS)
                wr = vkWaitForFences(g_dev, 1, &fsA, VK_TRUE, 5000000000ULL);
            printf("VK_FENCE_SYNCFD_SIGNAL_SUBMIT result=%d wait=%d\n", sr, wr);
            vkFreeCommandBuffers(g_dev, g_cmd_pool, 1, &cmd);
        }
        VkFenceGetFdInfoKHR gfi = {
            .sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR,
            .fence = fsA,
            .handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        int fd = -1;
        VkResult fr = p_get_fence_fd(g_dev, &gfi, &fd);
        printf("VK_FENCE_SYNCFD_EXPORT result=%d fd=%d errno=%d\n", fr, fd,
               errno);
        if (fr == VK_SUCCESS && fd >= 0) {
            VkFenceCreateInfo fbi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            VkResult cr = vkCreateFence(g_dev, &fbi, NULL, &fsB);
            printf("VK_FENCE_SYNCFD_CREATE_B result=%d\n", cr);
            if (cr == VK_SUCCESS) {
                VkImportFenceFdInfoKHR ifi = {
                    .sType = VK_STRUCTURE_TYPE_IMPORT_FENCE_FD_INFO_KHR,
                    .fence = fsB,
                    .handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
                    .fd = fd,
                };
                VkResult ir = p_import_fence_fd(g_dev, &ifi);
                printf("VK_FENCE_SYNCFD_IMPORT result=%d\n", ir);
                VkResult wr = VK_ERROR_UNKNOWN;
                if (ir == VK_SUCCESS)
                    wr = vkWaitForFences(g_dev, 1, &fsB, VK_TRUE, 1000000000ULL);
                printf("VK_FENCE_SYNCFD_IMPORT_WAIT result=%d\n", wr);
            }
        }
    }
}

/* ------------------------------------------------------------- AHB IPC */

static void ahb_cross_process_test(void) {
    section("AHB cross-process (public NDK handle passing)");
    AHardwareBuffer *buf = alloc_ahb(
        "cross_process", 4096, 1, AHARDWAREBUFFER_FORMAT_BLOB,
        AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
            AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN);
    if (!buf) return;
    void *mapped = NULL;
    int rc = AHardwareBuffer_lock(buf, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1,
                                  NULL, &mapped);
    printf("AHB_XPROC_PARENT_LOCK rc=%d\n", rc);
    if (rc) return;
    ((uint32_t *)mapped)[0] = 0xA5A5C3C3u;
    AHardwareBuffer_unlock(buf, NULL);

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        printf("AHB_XPROC socketpair result=-1 errno=%d(%s)\n", errno,
               strerror(errno));
        AHardwareBuffer_release(buf);
        return;
    }
    pid_t pid = fork();
    if (pid < 0) {
        printf("AHB_XPROC fork result=-1 errno=%d(%s)\n", errno,
               strerror(errno));
        close(sv[0]);
        close(sv[1]);
        AHardwareBuffer_release(buf);
        return;
    }
    if (pid == 0) {
        close(sv[0]);
        AHardwareBuffer *recv = NULL;
        int rr = AHardwareBuffer_recvHandleFromUnixSocket(sv[1], &recv);
        printf("AHB_XPROC_CHILD_RECV rc=%d", rr);
        int exit_code = 1;
        if (rr == 0 && recv) {
            AHardwareBuffer_Desc d;
            AHardwareBuffer_describe(recv, &d);
            void *cm = NULL;
            int lr = AHardwareBuffer_lock(
                recv, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, NULL, &cm);
            uint32_t val = 0;
            if (lr == 0 && cm) val = ((uint32_t *)cm)[0];
            printf(" width=%u height=%u layers=%u format=0x%x usage=0x%llx "
                   "stride=%u lock_rc=%d value=0x%08x\n",
                   d.width, d.height, d.layers, d.format,
                   (unsigned long long)d.usage, d.stride, lr, val);
            if (lr == 0) AHardwareBuffer_unlock(recv, NULL);
            AHardwareBuffer_release(recv);
            exit_code = (val == 0xA5A5C3C3u) ? 0 : 3;
        } else {
            printf(" errno=%d(%s)\n", errno, strerror(errno));
        }
        fflush(stdout);
        _exit(exit_code);
    }
    close(sv[1]);
    int sr = AHardwareBuffer_sendHandleToUnixSocket(buf, sv[0]);
    printf("AHB_XPROC_PARENT_SEND rc=%d errno=%d(%s)\n", sr,
           sr ? errno : 0, sr ? strerror(errno) : "ok");
    int status = 0;
    waitpid(pid, &status, 0);
    printf("AHB_XPROC_CHILD_STATUS exited=%d exit_code=%d signaled=%d "
           "signal=%d\n",
           WIFEXITED(status), WIFEXITED(status) ? WEXITSTATUS(status) : -1,
           WIFSIGNALED(status), WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    close(sv[0]);
    AHardwareBuffer_release(buf);
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("CAPS_PROBE_BEGIN=1\n");
    printf("UID=%u EUID=%u GID=%u\n", (unsigned)getuid(), (unsigned)geteuid(),
           (unsigned)getgid());
    ahb_cross_process_test();
    int have_egl = gles_setup();

    if (have_egl) {
        section("AHB allocation and EGL import");
        const uint64_t gpu = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
                             AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
        const uint64_t cpu = AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
                             AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
        int cpu_readable;

        cpu_readable = 1;
        AHardwareBuffer *a = alloc_ahb(
            "gpu_only", 64, 64, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, gpu);
        ahb_egl_test("gpu_only", a, 0);
        if (a) AHardwareBuffer_release(a);

        AHardwareBuffer *b = alloc_ahb(
            "gpu_overlay", 64, 64, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
            gpu | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY);
        ahb_egl_test("gpu_overlay", b, 0);
        if (b) AHardwareBuffer_release(b);

        AHardwareBuffer *c = alloc_ahb(
            "gpu_cpu", 64, 64, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
            gpu | cpu);
        ahb_egl_test("gpu_cpu", c, cpu_readable);
        if (c) AHardwareBuffer_release(c);

        AHardwareBuffer *d = alloc_ahb(
            "cpu_only", 64, 64, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, cpu);
        ahb_egl_test("cpu_only", d, cpu_readable);
        if (d) AHardwareBuffer_release(d);

        egl_native_fence_test();
        egl_dmabuf_export_test();
    }

    int have_vk = vk_setup();
    if (have_vk) {
        vk_external_props();
        vk_buffer_dmabuf_test();
        vk_image_dmabuf_test();
        vk_ahb_image_test();
        vk_ahb_buffer_test();
        vk_sync_test();
    }
    printf("\nCAPS_PROBE_END=1\n");
    return 0;
}
