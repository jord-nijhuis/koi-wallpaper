#include "koi.h"
#include "koi_render.h"
#include <EGL/eglext.h>
#include <dlfcn.h>
#include <errno.h>
#include <png.h>
#include <stdlib.h>
#include <string.h>

#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_RENDERER 0x1F01

int canvas_w, canvas_h;
float aspect = 1.f;
bool full_damage = true;
static EGLDisplay ed;
static EGLConfig config;
static EGLContext context;
static PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC swap_damage;
static KoiGL gl_table;
static KoiRender *renderer;

static void *resolve_gl(const char *name) {
    void *p = (void *)eglGetProcAddress(name);
    if (!p)
        p = dlsym(RTLD_DEFAULT, name);
    if (!p) {
        fprintf(stderr, "koi: missing OpenGL 3.3 function %s\n", name);
        exit(1);
    }
    return p;
}
#define LOAD_GL(name) gl_table.name = (typeof(gl_table.name))resolve_gl(#name)
static void load_gl(void) {
    LOAD_GL(glActiveTexture);
    LOAD_GL(glAttachShader);
    LOAD_GL(glBindFramebuffer);
    LOAD_GL(glBindTexture);
    LOAD_GL(glBindVertexArray);
    LOAD_GL(glCheckFramebufferStatus);
    LOAD_GL(glClear);
    LOAD_GL(glClearColor);
    LOAD_GL(glCompileShader);
    LOAD_GL(glCreateProgram);
    LOAD_GL(glCreateShader);
    LOAD_GL(glDeleteProgram);
    LOAD_GL(glDeleteFramebuffers);
    LOAD_GL(glDeleteShader);
    LOAD_GL(glDeleteTextures);
    LOAD_GL(glDeleteVertexArrays);
    LOAD_GL(glDisable);
    LOAD_GL(glDrawArrays);
    LOAD_GL(glDrawBuffers);
    LOAD_GL(glFramebufferTexture2D);
    LOAD_GL(glGenFramebuffers);
    LOAD_GL(glGenTextures);
    LOAD_GL(glGenVertexArrays);
    LOAD_GL(glGetError);
    LOAD_GL(glGetProgramInfoLog);
    LOAD_GL(glGetProgramiv);
    LOAD_GL(glGetShaderInfoLog);
    LOAD_GL(glGetShaderiv);
    LOAD_GL(glGetString);
    LOAD_GL(glGetUniformLocation);
    LOAD_GL(glLinkProgram);
    LOAD_GL(glPixelStorei);
    LOAD_GL(glReadPixels);
    LOAD_GL(glShaderSource);
    LOAD_GL(glTexImage2D);
    LOAD_GL(glTexParameteri);
    LOAD_GL(glTexSubImage2D);
    LOAD_GL(glUniform1f);
    LOAD_GL(glUniform1i);
    LOAD_GL(glUniform2f);
    LOAD_GL(glUniform2fv);
    LOAD_GL(glUniform3f);
    LOAD_GL(glUniform4f);
    LOAD_GL(glUniform4fv);
    LOAD_GL(glUseProgram);
    LOAD_GL(glViewport);
}

bool koi_renderer_ready(void) {
    return context != EGL_NO_CONTEXT;
}
bool koi_renderer_make_screen_surface(struct Screen *s) {
    if (!display || !context || !s->active || !s->egl_win)
        return true;
    if (s->egl_surf)
        return true;
    s->egl_surf = eglCreatePlatformWindowSurface(ed, config, s->egl_win, NULL);
    return s->egl_surf != EGL_NO_SURFACE;
}
void koi_renderer_make_current_fallback(void) {
    if (!context || !display)
        return;
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].active && screens[i].egl_surf) {
            eglMakeCurrent(ed, screens[i].egl_surf, screens[i].egl_surf, context);
            return;
        }
}
void koi_renderer_release_screen(struct Screen *s) {
    if (!s->egl_surf)
        return;
    if (eglGetCurrentSurface(EGL_DRAW) == s->egl_surf ||
        eglGetCurrentSurface(EGL_READ) == s->egl_surf)
        eglMakeCurrent(ed, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
    eglDestroySurface(ed, s->egl_surf);
    s->egl_surf = EGL_NO_SURFACE;
}

void koi_renderer_start(void) {
    aspect = (float)canvas_w / (float)canvas_h;
    koi_core_set_aspect(aspect);
    ed = eglGetPlatformDisplay(display ? EGL_PLATFORM_WAYLAND_KHR : EGL_PLATFORM_SURFACELESS_MESA,
                               display, NULL);
    if (!eglInitialize(ed, NULL, NULL))
        koi_die("EGL initialization failed.");
    if (!eglBindAPI(EGL_OPENGL_API))
        koi_die("OpenGL 3.3 Core required.");
    EGLint props[] = {EGL_SURFACE_TYPE,
                      display ? EGL_WINDOW_BIT : EGL_PBUFFER_BIT,
                      EGL_RENDERABLE_TYPE,
                      EGL_OPENGL_BIT,
                      EGL_RED_SIZE,
                      8,
                      EGL_GREEN_SIZE,
                      8,
                      EGL_BLUE_SIZE,
                      8,
                      EGL_NONE};
    EGLint count = 0;
    if (!eglChooseConfig(ed, props, &config, 1, &count) || count != 1)
        koi_die("OpenGL 3.3 Core required.");
    EGLint ctx[] = {EGL_CONTEXT_MAJOR_VERSION,
                    3,
                    EGL_CONTEXT_MINOR_VERSION,
                    3,
                    EGL_CONTEXT_OPENGL_PROFILE_MASK,
                    EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                    EGL_NONE};
    context = eglCreateContext(ed, config, EGL_NO_CONTEXT, ctx);
    if (!context)
        koi_die("OpenGL 3.3 Core required.");
    if (display) {
        EGLSurface first = EGL_NO_SURFACE;
        for (int i = 0; i < MAX_OUTPUTS; i++) {
            struct Screen *s = &screens[i];
            if (!s->active)
                continue;
            if (!koi_renderer_make_screen_surface(s))
                koi_die("Failed to create EGL surface.");
            if (first == EGL_NO_SURFACE)
                first = s->egl_surf;
        }
        if (first == EGL_NO_SURFACE || !eglMakeCurrent(ed, first, first, context))
            koi_die("Failed to create EGL surface.");
        eglSwapInterval(ed, 0);
        const char *extensions = eglQueryString(ed, EGL_EXTENSIONS);
        if (extensions && strstr(extensions, "EGL_KHR_swap_buffers_with_damage"))
            swap_damage = (PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC)
                eglGetProcAddress("eglSwapBuffersWithDamageKHR");
    } else {
        EGLint bounds[] = {EGL_WIDTH, canvas_w, EGL_HEIGHT, canvas_h, EGL_NONE};
        EGLSurface pbuffer = eglCreatePbufferSurface(ed, config, bounds);
        if (!pbuffer || !eglMakeCurrent(ed, pbuffer, pbuffer, context))
            koi_die("Failed to create EGL surface.");
        screens[0] = (struct Screen){.egl_surf = pbuffer,
                                     .active = true,
                                     .log_w = canvas_w,
                                     .log_h = canvas_h,
                                     .native_w = canvas_w,
                                     .native_h = canvas_h,
                                     .configured = true,
                                     .ready = true,
                                     .swap = false};
        screen_count = 1;
    }
    load_gl();
    fprintf(stderr, "Renderer: %s\n", (const char *)gl_table.glGetString(GL_RENDERER));
    renderer = koi_render_create(&gl_table, (int)koi_options.seed);
    if (!renderer)
        koi_die("GPU initialization failed.");
    if (koi_render_error(renderer)[0])
        koi_die(koi_render_error(renderer));
    koi_core_init(koi_options.seed);
    koi_renderer_configure_grid();
    if (gl_table.glGetError())
        koi_die("GPU initialization failed.");
}

void koi_renderer_configure_grid(void) {
    aspect = (float)canvas_w / (float)canvas_h;
    koi_core_set_aspect(aspect);
    if (!renderer)
        return;
    if (!koi_render_configure(renderer, canvas_w, canvas_h, canvas_h, koi_options.grid_cap, aspect, false))
        koi_die(koi_render_error(renderer));
    if (koi_options.stats) {
        int cw = 0, ch = 0;
        koi_render_grid(renderer, &cw, &ch);
        fprintf(stderr, "Pond %dx%d, grid %dx%d, %d surface(s)\n", canvas_w, canvas_h, cw, ch,
                screen_count);
    }
}

void koi_renderer_paint(void) {
    KoiFrame frame = koi_core_frame();
    float warmth, night;
    koi_lighting_rgb(&warmth, &night);
    koi_render_simulation(renderer, &frame, warmth, night);
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        struct Screen *s = &screens[i];
        if (!s->active || !s->egl_surf)
            continue;
        if (display)
            eglMakeCurrent(ed, s->egl_surf, s->egl_surf, context);
        KoiPresent present = {.fbo = 0,
                              .fw = s->native_w,
                              .fh = s->native_h,
                              .vx = 0,
                              .vy = 0,
                              .vw = s->native_w,
                              .vh = s->native_h,
                              .logical_w = (float)s->log_w,
                              .logical_h = (float)s->log_h,
                              .offset_x = (float)s->off_x,
                              .offset_y = (float)s->off_y};
        koi_render_present(renderer, &present);
        if (s->swap) {
            if (full_damage || !swap_damage)
                eglSwapBuffers(ed, s->egl_surf);
            else {
                EGLint rects[4] = {0, 0, s->native_w, s->native_h};
                if (!swap_damage(ed, s->egl_surf, rects, 1))
                    koi_die("Failed to present the frame.");
            }
        }
    }
    full_damage = false;
}

void koi_renderer_snapshot(const char *path, double seconds) {
    canvas_w = koi_options.desktop_snapshot ? koi_options.width : koi_options.size;
    canvas_h = koi_options.desktop_snapshot ? koi_options.height : koi_options.size;
    koi_core_set_margin(0, 0);
    koi_renderer_start();
    koi_core_advance(seconds);
    koi_renderer_paint();
    unsigned char *rgba = malloc((size_t)canvas_w * canvas_h * 4);
    if (!rgba)
        koi_die("Cannot allocate PNG buffer.");
    gl_table.glReadPixels(0, 0, canvas_w, canvas_h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (gl_table.glGetError())
        koi_die("Image readback failed.");
    png_image png = {.version = PNG_IMAGE_VERSION,
                     .format = PNG_FORMAT_RGBA,
                     .width = canvas_w,
                     .height = canvas_h};
    if (!png_image_write_to_file(&png, path, 0, rgba, -canvas_w * 4, NULL))
        koi_die(png.message);
    free(rgba);
}

void koi_renderer_shutdown(void) {
    if (renderer) {
        koi_render_destroy(renderer);
        renderer = NULL;
    }
    eglMakeCurrent(ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].egl_surf)
            eglDestroySurface(ed, screens[i].egl_surf);
    eglDestroyContext(ed, context);
    eglTerminate(ed);
    context = EGL_NO_CONTEXT;
    ed = EGL_NO_DISPLAY;
}
