/* SPDX-License-Identifier: MIT */
/* Minimal headless OpenGL ES 2.0 probe for the UML guest.
 * Creates a surfaceless EGL display (Mesa's virtio-gpu driver), draws a red
 * triangle on a blue clear colour into a pbuffer and reads the pixels back.
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *egl_error(void) {
    EGLint e = eglGetError();
    switch (e) {
    case EGL_SUCCESS: return "EGL_SUCCESS";
    case EGL_NOT_INITIALIZED: return "EGL_NOT_INITIALIZED";
    case EGL_BAD_ACCESS: return "EGL_BAD_ACCESS";
    case EGL_BAD_ALLOC: return "EGL_BAD_ALLOC";
    case EGL_BAD_ATTRIBUTE: return "EGL_BAD_ATTRIBUTE";
    case EGL_BAD_CONFIG: return "EGL_BAD_CONFIG";
    case EGL_BAD_CONTEXT: return "EGL_BAD_CONTEXT";
    case EGL_BAD_CURRENT_SURFACE: return "EGL_BAD_CURRENT_SURFACE";
    case EGL_BAD_DISPLAY: return "EGL_BAD_DISPLAY";
    case EGL_BAD_MATCH: return "EGL_BAD_MATCH";
    case EGL_BAD_NATIVE_PIXMAP: return "EGL_BAD_NATIVE_PIXMAP";
    case EGL_BAD_NATIVE_WINDOW: return "EGL_BAD_NATIVE_WINDOW";
    case EGL_BAD_PARAMETER: return "EGL_BAD_PARAMETER";
    case EGL_BAD_SURFACE: return "EGL_BAD_SURFACE";
    case EGL_CONTEXT_LOST: return "EGL_CONTEXT_LOST";
    default: return "EGL_UNKNOWN";
    }
}

static GLuint compile(GLenum type, const char *source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        printf("GLES_PROBE_SHADER_ERROR=%s\n", log);
        return 0;
    }
    return shader;
}

int main(void) {
    printf("=== gles_probe ===\n");
    PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay display = EGL_NO_DISPLAY;
    if (get_platform_display)
        display = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (display == EGL_NO_DISPLAY)
        display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    printf("EGL_PLATFORM_USED=%s\n", get_platform_display ? "surfaceless" : "default");
    if (display == EGL_NO_DISPLAY) {
        printf("GLES_PROBE_EGL_DISPLAY_ERROR=%s\n", egl_error());
        printf("GLES_PROBE_OK=0\n");
        return 1;
    }
    EGLint major = 0, minor = 0;
    if (!eglInitialize(display, &major, &minor)) {
        printf("GLES_PROBE_EGL_INIT_ERROR=%s\n", egl_error());
        printf("GLES_PROBE_OK=0\n");
        return 1;
    }
    printf("EGL_VERSION=%d.%d\n", major, minor);
    printf("EGL_VENDOR=%s\n", eglQueryString(display, EGL_VENDOR));
    printf("EGL_CLIENT_APIS=%s\n", eglQueryString(display, EGL_CLIENT_APIS));
    printf("EGL_EXTENSIONS=%s\n", eglQueryString(display, EGL_EXTENSIONS));
    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        printf("GLES_PROBE_BIND_API_ERROR=%s\n", egl_error());
        printf("GLES_PROBE_OK=0\n");
        return 1;
    }
    const EGLint config_attributes[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig config;
    EGLint count = 0;
    if (!eglChooseConfig(display, config_attributes, &config, 1, &count) || count < 1) {
        printf("GLES_PROBE_CHOOSE_CONFIG_ERROR=%s\n", egl_error());
        printf("GLES_PROBE_OK=0\n");
        return 1;
    }
    const EGLint surface_attributes[] = {EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attributes);
    if (surface == EGL_NO_SURFACE) {
        printf("GLES_PROBE_PBUFFER_ERROR=%s\n", egl_error());
        printf("GLES_PROBE_OK=0\n");
        return 1;
    }
    const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
    if (context == EGL_NO_CONTEXT) {
        printf("GLES_PROBE_CONTEXT_ERROR=%s\n", egl_error());
        printf("GLES_PROBE_OK=0\n");
        return 1;
    }
    if (!eglMakeCurrent(display, surface, surface, context)) {
        printf("GLES_PROBE_MAKE_CURRENT_ERROR=%s\n", egl_error());
        printf("GLES_PROBE_OK=0\n");
        return 1;
    }
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    printf("GL_VENDOR=%s\n", (const char *)glGetString(GL_VENDOR));
    printf("GL_RENDERER=%s\n", renderer);
    printf("GL_RENDERER_IS_VIRGL=%d\n", renderer && strstr(renderer, "virgl") != NULL);
    printf("GL_VERSION=%s\n", (const char *)glGetString(GL_VERSION));
    printf("GL_SHADING_LANGUAGE_VERSION=%s\n", (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));

    static const char vertex_source[] =
        "attribute vec2 position;\n"
        "void main() { gl_Position = vec4(position, 0.0, 1.0); }\n";
    static const char fragment_source[] =
        "precision mediump float;\n"
        "void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }\n";
    GLuint vertex = compile(GL_VERTEX_SHADER, vertex_source);
    GLuint fragment = compile(GL_FRAGMENT_SHADER, fragment_source);
    if (!vertex || !fragment) { printf("GLES_PROBE_OK=0\n"); return 1; }
    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glBindAttribLocation(program, 0, "position");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[1024];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        printf("GLES_PROBE_LINK_ERROR=%s\n", log);
        printf("GLES_PROBE_OK=0\n");
        return 1;
    }
    /* A small centred triangle: the centre is red, (1,1) stays the blue clear. */
    static const GLfloat vertices[] = {-0.5f, -0.5f, 0.5f, -0.5f, 0.0f, 0.5f};
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glViewport(0, 0, 64, 64);
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (const void *)0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glFinish();
    GLenum gl_error = glGetError();
    printf("GL_ERROR=0x%04x\n", gl_error);
    unsigned char center[4] = {0, 0, 0, 0};
    unsigned char corner[4] = {0, 0, 0, 0};
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center);
    glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
    printf("PIXEL_CENTER_RGBA=%u,%u,%u,%u\n", center[0], center[1], center[2], center[3]);
    printf("PIXEL_CORNER_RGBA=%u,%u,%u,%u\n", corner[0], corner[1], corner[2], corner[3]);
    int ok = center[0] > 200 && center[1] < 40 && center[2] < 40 &&
             corner[0] < 40 && corner[1] < 40 && corner[2] > 200;
    printf("GLES_PROBE_OK=%d\n", ok);
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglDestroySurface(display, surface);
    eglTerminate(display);
    return ok ? 0 : 1;
}
