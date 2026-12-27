// Native, click-through wallpaper. One shared pond spans every Wayland output.
#define _GNU_SOURCE
#include "fractional-scale.h"
#include "layer.h"
#include "viewporter.h"
#include "xdg-output.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <png.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <time.h>
#include <wayland-client.h>
#include <wayland-egl.h>

#ifndef KOI_GRID
#define KOI_GRID 160
#endif
enum { SCALE_UNIT = 120, MAX_OUTPUTS = 16 };
static int size = 480, fps = 60, grid_cap = KOI_GRID;
static int grid, cells_w, cells_h;
static int width, height;      // Snapshot dimensions.
static int canvas_w, canvas_h; // Logical px for the desktop, physical px for a snapshot.
static struct wl_display *display;
static float cell_pitch;       // Logical (or snapshot) px per simulation cell.
static bool full_damage = true;
static int screen_count;
static PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC swap_damage;
static bool desktop_snapshot;
static bool square_only, stats;
static const char *target_output;
static volatile sig_atomic_t stopped;
static void stop(int sig) {
    (void)sig;
    stopped = 1;
}
static void die(const char *s) {
    fprintf(stderr, "koi: %s\n", s);
    exit(1);
}
static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
static int native_size(int logical, int scr_scale) {
    return (logical * scr_scale + SCALE_UNIT / 2) / SCALE_UNIT;
}
#include "swim.h"

static const char vertex[] = "#version 300 es\n"
                             "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
                             "gl_Position=vec4(p*2.-1.,0.,1.);}";
static const char sim_src[] = {
#include "pond.inc"
    0};
static const char draw_src[] = {
#include "dots.inc"
    0};

static EGLDisplay ed;
static EGLConfig config;
static EGLContext context;
static GLuint sim, draw, layers[2], target;
static GLint t_loc, lighting_loc, joint_loc, traits_loc, dragon_loc, visitors_loc, aspect_loc;
static GLint canvas_loc, origin_loc, pitch_loc;

// The wall clock drives only the palette. Motion uses monotonic time so
// sleeping, waking and changing time zones cannot advance the fish.
static void update_lighting(void) {
    static time_t last = (time_t)-1;
    time_t stamp = time(NULL);
    if (stamp == last)
        return;
    const struct tm *local = localtime(&stamp);
    if (!local)
        return;
    last = stamp;
    float hour = local->tm_hour + local->tm_min / 60.f + local->tm_sec / 3600.f;
    static const struct {
        float hour, warmth, night;
    } sky[] = {
        {0, 0, 1},  {5, 0, 1},     {6.5f, .55f, .12f}, {10, 0, 0},
        {15, 0, 0}, {17.5f, 1, 0}, {19.5f, 0, 1},      {24, 0, 1},
    };
    for (size_t i = 1; i < sizeof sky / sizeof sky[0]; i++) {
        if (hour > sky[i].hour)
            continue;
        float u = (hour - sky[i - 1].hour) / (sky[i].hour - sky[i - 1].hour);
        u = u * u * (3 - 2 * u);
        glUniform2f(lighting_loc, (1 - u) * sky[i - 1].warmth + u * sky[i].warmth,
                    (1 - u) * sky[i - 1].night + u * sky[i].night);
        break;
    }
}

static GLuint compile(GLenum type, const char *src) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, NULL);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        die(log);
    }
    return shader;
}
static GLuint program(const char *fragment) {
    GLuint p = glCreateProgram();
    GLuint v = compile(GL_VERTEX_SHADER, vertex), f = compile(GL_FRAGMENT_SHADER, fragment);
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(p, sizeof log, NULL, log);
        die(log);
    }
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "field"), 1);
    return p;
}
static GLuint texture(int unit, int w, int h, const void *data, bool repeat) {
    GLuint tex;
    glActiveTexture(GL_TEXTURE0 + unit);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    GLenum wrap = repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
    return tex;
}

// One low-resolution simulation texture covers the entire multi-monitor
// canvas with uniform cell pitch. Every surface shows its own viewport into
// that same pond, so fish swim across monitor boundaries without a seam.
static void configure_grid(void) {
    grid = canvas_h / 4 < grid_cap ? canvas_h / 4 : grid_cap;
    if (!grid)
        die("Output too small.");
    cell_pitch = (float)canvas_h / grid;
    cells_h = grid;
    cells_w = (int)ceilf((float)canvas_w / cell_pitch);
    aspect = (float)canvas_w / (float)canvas_h;
    set_aspect(aspect);
    glUseProgram(sim);
    // Center the unit-square art in the wider rectangular pond.
    glUniform2f(glGetUniformLocation(sim, "origin"), (cells_w - grid) * .5f, 0.f);
    glUniform1f(glGetUniformLocation(sim, "resolution"), (float)grid);
    glUniform1f(aspect_loc, aspect);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glDeleteTextures(2, layers);
    const GLenum attachments[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    for (int i = 0; i < 2; i++) {
        layers[i] = texture(2 + i, cells_w, cells_h, NULL, false);
        glFramebufferTexture2D(GL_FRAMEBUFFER, attachments[i], GL_TEXTURE_2D, layers[i], 0);
    }
    glDrawBuffers(2, attachments);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        die("Invalid framebuffer.");
    if (stats)
        fprintf(stderr, "Pond %dx%d, grid %dx%d, %d surface(s)\n", canvas_w, canvas_h, cells_w,
                cells_h, screen_count);
}

struct Output {
    struct wl_output *wl;
    uint32_t reg_name;
    char name[64];
    char description[256];
    int32_t gx, gy, gw, gh; // wl_output.geometry (fallback)
    int32_t lx, ly, lw, lh; // zxdg_output_v1 logical geometry
    bool has_logical;
    int mode_w, mode_h, integer_scale;
    struct zxdg_output_v1 *xdg;
};
static struct Output outputs[MAX_OUTPUTS];
static int output_count;

struct Screen {
    struct Output *info;
    struct wl_surface *surf;
    struct zwlr_layer_surface_v1 *layer;
    struct wp_viewport *view;
    struct wp_fractional_scale_v1 *frac;
    struct wl_egl_window *egl_win;
    EGLSurface egl_surf;
    int scale;
    int log_w, log_h, native_w, native_h;
    int off_x, off_y; // Position within the shared canvas, in logical px.
    bool configured, ready, swap;
};
static struct Screen screens[MAX_OUTPUTS];
static int layout_min_x = INT_MAX, layout_min_y = INT_MAX;
static int layout_max_x = INT_MIN, layout_max_y = INT_MIN;

static bool output_geometry(const struct Output *o, int *x, int *y, int *w, int *h) {
    if (o->has_logical) {
        *x = o->lx;
        *y = o->ly;
        *w = o->lw;
        *h = o->lh;
    } else if (o->gw > 0 && o->gh > 0) {
        *x = o->gx;
        *y = o->gy;
        *w = o->gw;
        *h = o->gh;
    } else {
        return false;
    }
    return *w > 0 && *h > 0;
}
// Recompute the bounding box of all active outputs and each surface's offset.
// Returns true when the layout changed.
static bool compute_layout(void) {
    if (square_only) {
        canvas_w = canvas_h = size;
        for (int i = 0; i < screen_count; i++)
            screens[i].off_x = screens[i].off_y = 0;
        return false;
    }
    int minx = INT_MAX, miny = INT_MAX, maxx = INT_MIN, maxy = INT_MIN;
    for (int i = 0; i < screen_count; i++) {
        int x, y, w, h;
        if (!output_geometry(screens[i].info, &x, &y, &w, &h))
            continue;
        if (x < minx)
            minx = x;
        if (y < miny)
            miny = y;
        if (x + w > maxx)
            maxx = x + w;
        if (y + h > maxy)
            maxy = y + h;
    }
    if (maxx <= minx || maxy <= miny)
        die("Cannot determine output geometry.");
    bool changed = minx != layout_min_x || miny != layout_min_y || maxx != layout_max_x ||
                   maxy != layout_max_y;
    if (changed) {
        layout_min_x = minx;
        layout_min_y = miny;
        layout_max_x = maxx;
        layout_max_y = maxy;
        canvas_w = maxx - minx;
        canvas_h = maxy - miny;
    }
    for (int i = 0; i < screen_count; i++) {
        int x, y, w, h;
        if (output_geometry(screens[i].info, &x, &y, &w, &h)) {
            screens[i].off_x = x - minx;
            screens[i].off_y = y - miny;
        } else {
            screens[i].off_x = screens[i].off_y = 0;
        }
    }
    return changed;
}

static void start_gpu(void) {
    aspect = (float)canvas_w / (float)canvas_h;
    set_aspect(aspect);
    ed = eglGetPlatformDisplay(display ? EGL_PLATFORM_WAYLAND_KHR : EGL_PLATFORM_SURFACELESS_MESA,
                               display, NULL);
    if (!eglInitialize(ed, NULL, NULL))
        die("EGL initialization failed.");
    EGLint props[] = {EGL_SURFACE_TYPE,
                      display ? EGL_WINDOW_BIT : EGL_PBUFFER_BIT,
                      EGL_RENDERABLE_TYPE,
                      EGL_OPENGL_ES3_BIT,
                      EGL_RED_SIZE,
                      8,
                      EGL_GREEN_SIZE,
                      8,
                      EGL_BLUE_SIZE,
                      8,
                      EGL_NONE};
    EGLint count;
    if (!eglChooseConfig(ed, props, &config, 1, &count) || count != 1)
        die("OpenGL ES 3 required.");
    EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context = eglCreateContext(ed, config, EGL_NO_CONTEXT, ctx);
    if (display) {
        for (int i = 0; i < screen_count; i++) {
            struct Screen *s = &screens[i];
            s->egl_surf = eglCreatePlatformWindowSurface(ed, config, s->egl_win, NULL);
            if (!s->egl_surf)
                die("Failed to create EGL surface.");
        }
        if (!eglMakeCurrent(ed, screens[0].egl_surf, screens[0].egl_surf, context))
            die("Failed to create EGL surface.");
        eglSwapInterval(ed, 0);
        const char *extensions = eglQueryString(ed, EGL_EXTENSIONS);
        if (extensions && strstr(extensions, "EGL_KHR_swap_buffers_with_damage"))
            swap_damage = (PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC)
                eglGetProcAddress("eglSwapBuffersWithDamageKHR");
    } else {
        EGLint bounds[] = {EGL_WIDTH, canvas_w, EGL_HEIGHT, canvas_h, EGL_NONE};
        EGLSurface pbuffer = eglCreatePbufferSurface(ed, config, bounds);
        if (!pbuffer || !eglMakeCurrent(ed, pbuffer, pbuffer, context))
            die("Failed to create EGL surface.");
        screens[0] = (struct Screen){.egl_surf = pbuffer,
                                     .log_w = canvas_w,
                                     .log_h = canvas_h,
                                     .native_w = canvas_w,
                                     .native_h = canvas_h,
                                     .configured = true,
                                     .ready = true,
                                     .swap = false};
        screen_count = 1;
    }
    glClearColor(0, 0, 0, 1);
    fprintf(stderr, "Renderer: %s\n", glGetString(GL_RENDERER));
    glDisable(GL_DITHER);
    sim = program(sim_src);
    t_loc = glGetUniformLocation(sim, "time");
    lighting_loc = glGetUniformLocation(sim, "lighting");
    joint_loc = glGetUniformLocation(sim, "spine[0]");
    traits_loc = glGetUniformLocation(sim, "traits[0]");
    float drawn_pads[PADS][4];
    for (int i = 0; i < PADS; i++) {
        memcpy(drawn_pads[i], pads[i], sizeof pads[i]);
        drawn_pads[i][0] = sx(pads[i][0]);
    }
    glUniform4fv(glGetUniformLocation(sim, "pads[0]"), PADS, drawn_pads[0]);
    glUniform1i(glGetUniformLocation(sim, "heights"), 4);
    aspect_loc = glGetUniformLocation(sim, "aspect");
    GLuint water_texture;
    glActiveTexture(GL_TEXTURE4);
    glGenTextures(1, &water_texture);
    glBindTexture(GL_TEXTURE_2D, water_texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R16F, water_x, WATER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    dragon_loc = glGetUniformLocation(sim, "dragon");
    visitors_loc = glGetUniformLocation(sim, "visitors");
    draw = program(draw_src);
    glUniform1i(glGetUniformLocation(draw, "colors"), 2);
    glUniform1i(glGetUniformLocation(draw, "marks"), 3);
    canvas_loc = glGetUniformLocation(draw, "canvas");
    origin_loc = glGetUniformLocation(draw, "origin");
    pitch_loc = glGetUniformLocation(draw, "pitch");
    spawn();
    uint32_t motion_seed = seed;
    uint32_t noise[256 * 256];
    for (int i = 0; i < 256 * 256; i++)
        noise[i] = random32();
    seed = motion_seed;
    texture(1, 256, 256, noise, true);
    glGenFramebuffers(1, &target);
    configure_grid();
    if (glGetError())
        die("GPU initialization failed.");
}
static void paint(void) {
    int visitors = 0;
    for (int i = 0; i < FISH; i++)
        if (trips[i].active)
            visitors |= 1 << i;
    glUseProgram(sim);
    update_lighting();
    glUniform1f(t_loc, elapsed);
    glUniform4fv(joint_loc, FISH * (BONES + 1), joints[0][0]);
    glUniform4fv(traits_loc, FISH, traits[0]);
    // Skip the solver's mirrored border on the way to the GPU.
    glActiveTexture(GL_TEXTURE4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, STRIDE);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, water_x, WATER, GL_RED, GL_FLOAT,
                    &water[current][1][1]);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glUniform4fv(dragon_loc, 1, dragon);
    glUniform1i(visitors_loc, visitors);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glViewport(0, 0, cells_w, cells_h);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glUseProgram(draw);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    for (int i = 0; i < screen_count; i++) {
        struct Screen *s = &screens[i];
        if (display)
            eglMakeCurrent(ed, s->egl_surf, s->egl_surf, context);
        glViewport(0, 0, s->native_w, s->native_h);
        // Map this surface's native pixels into shared simulation-cell space.
        glUniform3f(canvas_loc, (float)s->native_h, 0.f, 0.f);
        glUniform2f(origin_loc, s->off_x / cell_pitch, s->off_y / cell_pitch);
        glUniform2f(pitch_loc, (float)s->native_w * cell_pitch / (float)s->log_w,
                    (float)s->native_h * cell_pitch / (float)s->log_h);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        if (s->swap) {
            if (full_damage || !swap_damage)
                eglSwapBuffers(ed, s->egl_surf);
            else {
                EGLint rects[4] = {0, 0, s->native_w, s->native_h};
                if (!swap_damage(ed, s->egl_surf, rects, 1))
                    die("Failed to present the frame.");
            }
        }
    }
    full_damage = false;
}
static void snapshot(const char *path, double seconds) {
    canvas_w = desktop_snapshot ? width : size;
    canvas_h = desktop_snapshot ? height : size;
    margin = (Point){0, 0};
    start_gpu();
    advance(seconds);
    paint();
    unsigned char *rgba = malloc((size_t)canvas_w * canvas_h * 4);
    if (!rgba)
        die("Cannot allocate PNG buffer.");
    glReadPixels(0, 0, canvas_w, canvas_h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (glGetError())
        die("Image readback failed.");
    png_image png = {.version = PNG_IMAGE_VERSION,
                     .format = PNG_FORMAT_RGBA,
                     .width = canvas_w,
                     .height = canvas_h};
    if (!png_image_write_to_file(&png, path, 0, rgba, -canvas_w * 4, NULL))
        die(png.message);
    free(rgba);
}

static struct wl_compositor *compositor;
static struct wp_viewporter *porter;
static struct wp_fractional_scale_manager_v1 *scale_manager;
static struct zxdg_output_manager_v1 *xdg_manager;
static void preferred_scale(void *data, struct wp_fractional_scale_v1 *object, uint32_t value) {
    struct Screen *s = data;
    (void)object;
    if (value > 0)
        s->scale = (int)value;
}
static const struct wp_fractional_scale_v1_listener scale_events = {preferred_scale};
static struct zwlr_layer_shell_v1 *shell;

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t w, int32_t h,
                         int32_t sub, const char *make, const char *model, int32_t tr) {
    struct Output *out = d;
    (void)o;
    (void)sub;
    (void)make;
    (void)model;
    (void)tr;
    out->gx = x;
    out->gy = y;
    out->gw = w;
    out->gh = h;
}
static void out_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) {
    struct Output *out = d;
    (void)o;
    (void)r;
    if (f & WL_OUTPUT_MODE_CURRENT) {
        out->mode_w = w;
        out->mode_h = h;
    }
}
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void out_scale(void *d, struct wl_output *o, int32_t f) {
    ((struct Output *)d)->integer_scale = f;
    (void)o;
}
static void out_name(void *d, struct wl_output *o, const char *name) {
    (void)o;
    snprintf(((struct Output *)d)->name, sizeof outputs[0].name, "%s", name ? name : "");
}
static void out_description(void *d, struct wl_output *o, const char *description) {
    (void)o;
    snprintf(((struct Output *)d)->description, sizeof outputs[0].description, "%s",
             description ? description : "");
}
static const struct wl_output_listener output_listener = {out_geometry, out_mode,     out_done,
                                                          out_scale,    out_name,     out_description};
static void xdg_position(void *d, struct zxdg_output_v1 *xdg, int32_t x, int32_t y) {
    struct Output *out = d;
    (void)xdg;
    out->lx = x;
    out->ly = y;
}
static void xdg_size(void *d, struct zxdg_output_v1 *xdg, int32_t w, int32_t h) {
    struct Output *out = d;
    (void)xdg;
    out->lw = w;
    out->lh = h;
    out->has_logical = w > 0 && h > 0;
}
static void xdg_done(void *d, struct zxdg_output_v1 *xdg) { (void)d; (void)xdg; }
static void xdg_name(void *d, struct zxdg_output_v1 *xdg, const char *name) {
    struct Output *out = d;
    (void)xdg;
    if (!out->name[0])
        snprintf(out->name, sizeof out->name, "%s", name ? name : "");
}
static void xdg_description(void *d, struct zxdg_output_v1 *xdg, const char *description) {
    struct Output *out = d;
    (void)xdg;
    if (!out->description[0])
        snprintf(out->description, sizeof out->description, "%s", description ? description : "");
}
static const struct zxdg_output_v1_listener xdg_listener = {xdg_position, xdg_size, xdg_done,
                                                            xdg_name, xdg_description};

static bool matches_target(const struct Output *o) {
    if (!target_output)
        return true;
    char *end;
    unsigned long idx = strtoul(target_output, &end, 10);
    if (end != target_output && !*end)
        return (unsigned)(o - outputs) == idx;
    return !strcasecmp(o->name, target_output) ||
           (o->description[0] && strstr(o->description, target_output));
}
static void global(void *data, struct wl_registry *reg, uint32_t name, const char *type,
                   uint32_t ver) {
    (void)data;
#define BIND(obj, iface)                                                                           \
    if (!strcmp(type, iface##_interface.name))                                                     \
    obj = wl_registry_bind(reg, name, &iface##_interface, 1)
    BIND(compositor, wl_compositor);
    BIND(porter, wp_viewporter);
    BIND(scale_manager, wp_fractional_scale_manager_v1);
    BIND(shell, zwlr_layer_shell_v1);
    BIND(xdg_manager, zxdg_output_manager_v1);
#undef BIND
    if (!strcmp(type, wl_output_interface.name) && output_count < MAX_OUTPUTS) {
        struct Output *o = &outputs[output_count++];
        memset(o, 0, sizeof *o);
        o->reg_name = name;
        o->wl = wl_registry_bind(reg, name, &wl_output_interface, ver > 4 ? 4 : ver);
        wl_output_add_listener(o->wl, &output_listener, o);
        if (xdg_manager && ver >= 3) {
            o->xdg = zxdg_output_manager_v1_get_xdg_output(xdg_manager, o->wl);
            zxdg_output_v1_add_listener(o->xdg, &xdg_listener, o);
        }
    }
}
static void removed(void *data, struct wl_registry *r, uint32_t name) {
    (void)data;
    (void)r;
    (void)name;
}
static const struct wl_registry_listener registry_listener = {global, removed};
static struct wl_surface *plane(void) {
    struct wl_surface *s = wl_compositor_create_surface(compositor);
    struct wl_region *region = wl_compositor_create_region(compositor);
    wl_surface_set_input_region(s, region);
    wl_region_add(region, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_set_opaque_region(s, region);
    wl_region_destroy(region);
    return s;
}
static void configure(void *data, struct zwlr_layer_surface_v1 *layer, uint32_t serial, uint32_t w,
                      uint32_t h) {
    struct Screen *s = data;
    zwlr_layer_surface_v1_ack_configure(layer, serial);
    if (!w || !h)
        die("No output dimensions received.");
    s->log_w = (int)w;
    s->log_h = (int)h;
    if (s->view)
        wp_viewport_set_destination(s->view, s->log_w, s->log_h);
    s->configured = true;
    s->ready = true;
    full_damage = true;
}
static void closed(void *data, struct zwlr_layer_surface_v1 *layer) {
    (void)data;
    (void)layer;
    stopped = 1;
}
static const struct zwlr_layer_surface_v1_listener layer_events = {configure, closed};
static void frame_done(void *data, struct wl_callback *cb, uint32_t time) {
    ((struct Screen *)data)->ready = true;
    (void)time;
    wl_callback_destroy(cb);
}
static const struct wl_callback_listener frame_listener = {frame_done};

static void connect_desktop(bool report) {
    display = wl_display_connect(NULL);
    if (!display)
        die("Cannot connect to Wayland. Run Koi from a terminal inside your Wayland session.");
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    if (wl_display_roundtrip(display) < 0 || wl_display_roundtrip(display) < 0)
        die("Cannot read the Wayland registry.");
    wl_registry_destroy(registry);
    if (report) {
        printf("wl_compositor                  %s\n", compositor ? "yes" : "missing");
        printf("zwlr_layer_shell_v1            %s\n", shell ? "yes" : "missing");
        printf("wp_viewporter                  %s\n", porter ? "yes" : "missing");
        printf("zxdg_output_manager_v1         %s (used for layout)\n",
               xdg_manager ? "yes" : "no");
        printf("wp_fractional_scale_manager_v1 %s (optional)\n", scale_manager ? "yes" : "no");
        printf("Outputs (%d):\n", output_count);
        for (int i = 0; i < output_count; i++) {
            int x = 0, y = 0, w = 0, h = 0;
            output_geometry(&outputs[i], &x, &y, &w, &h);
            printf("  %d: %s (%s) %dx%d+%d+%d\n", i, outputs[i].name, outputs[i].description, w, h,
                   x, y);
        }
    }
    if (!compositor)
        die("Missing Wayland interface wl_compositor.");
    if (!shell)
        die("This compositor does not advertise zwlr_layer_shell_v1.");
    if (!porter)
        die("This compositor does not advertise wp_viewporter.");
}

static void native_target(struct Screen *s) {
    struct Output *o = s->info;
    int w, h;
    if (o->mode_w > 0 && o->mode_h > 0) {
        w = o->mode_w;
        h = o->mode_h;
    } else {
        w = native_size(s->log_w, s->scale);
        h = native_size(s->log_h, s->scale);
    }
    if (w == s->native_w && h == s->native_h)
        return;
    s->native_w = w;
    s->native_h = h;
    full_damage = true;
    if (s->egl_win)
        wl_egl_window_resize(s->egl_win, w, h, 0, 0);
}
// Output layout or buffer size changed; refresh simulation grid and viewports.
static void resize_canvas(void) {
    for (int i = 0; i < screen_count; i++)
        native_target(&screens[i]);
    if (compute_layout()) {
        configure_grid();
        full_damage = true;
    }
}
static struct wl_egl_window *open_desktop(void) {
    connect_desktop(false);
    if (target_output) {
        bool found = false;
        for (int i = 0; i < output_count; i++)
            if (matches_target(&outputs[i]))
                found = true;
        if (!found) {
            fprintf(stderr, "koi: Available outputs:\n");
            for (int i = 0; i < output_count; i++)
                fprintf(stderr, "  %d: %s (%s)\n", i, outputs[i].name, outputs[i].description);
            die("Requested output not found.");
        }
    }
    for (int i = 0; i < output_count && screen_count < MAX_OUTPUTS; i++) {
        struct Output *o = &outputs[i];
        if (!matches_target(o) || !o->wl)
            continue;
        int x, y, w, h;
        if (!square_only && !output_geometry(o, &x, &y, &w, &h))
            continue;
        struct Screen *s = &screens[screen_count++];
        memset(s, 0, sizeof *s);
        s->info = o;
        s->scale = o->integer_scale > 0 ? o->integer_scale * SCALE_UNIT : SCALE_UNIT;
        s->swap = true;
        s->surf = plane();
        if (scale_manager) {
            struct wp_fractional_scale_v1 *fractional =
                wp_fractional_scale_manager_v1_get_fractional_scale(scale_manager, s->surf);
            wp_fractional_scale_v1_add_listener(fractional, &scale_events, s);
        }
        // Bottom layer is above the wallpaper and behind normal windows.
        s->layer = zwlr_layer_shell_v1_get_layer_surface(shell, s->surf, o->wl, 1, "koi-pond");
        zwlr_layer_surface_v1_add_listener(s->layer, &layer_events, s);
        zwlr_layer_surface_v1_set_exclusive_zone(s->layer, -1);
        if (square_only) {
            zwlr_layer_surface_v1_set_size(s->layer, size, size);
        } else {
            zwlr_layer_surface_v1_set_anchor(s->layer, 15);
            zwlr_layer_surface_v1_set_size(s->layer, 0, 0);
        }
        s->view = wp_viewporter_get_viewport(porter, s->surf);
        wl_surface_commit(s->surf);
    }
    if (!screen_count)
        die("No usable Wayland outputs found.");
    while (!stopped) {
        bool all = true;
        for (int i = 0; i < screen_count; i++)
            all &= screens[i].configured;
        if (all)
            break;
        if (wl_display_dispatch(display) < 0)
            die("Layer configuration failed.");
    }
    // Set the simulation's aspect before the first advance() call.
    compute_layout();
    aspect = (float)canvas_w / (float)canvas_h;
    set_aspect(aspect);
    for (int i = 0; i < screen_count; i++) {
        struct Screen *s = &screens[i];
        native_target(s);
        s->egl_win = wl_egl_window_create(s->surf, s->native_w, s->native_h);
    }
    return screens[0].egl_win;
}
static bool all_ready(void) {
    for (int i = 0; i < screen_count; i++)
        if (!screens[i].configured || !screens[i].ready)
            return false;
    return true;
}
static void run(struct wl_egl_window *window) {
    (void)window;
    double last = now(), due = last;
    double start = last;
    clock_t cpu = clock();
    unsigned long frames = 0;
    struct pollfd fd = {.fd = wl_display_get_fd(display), .events = POLLIN};
    while (!stopped) {
        if (wl_display_dispatch_pending(display) < 0)
            break;
        double t = now();
        if (all_ready() && t >= due) {
            // Register callbacks before the commits in paint(), otherwise the
            // compositor has no frame to acknowledge and would stall.
            for (int i = 0; i < screen_count; i++) {
                screens[i].ready = false;
                wl_callback_add_listener(wl_surface_frame(screens[i].surf), &frame_listener,
                                         &screens[i]);
            }
            // Freeze the simulation while frame callbacks are suspended.
            advance(fmin(t - last, .10));
            resize_canvas();
            paint();
            frames++;
            last = t;
            due += 1. / fps;
            if (due <= t)
                due = t + 1. / fps;
            continue;
        }
        if (wl_display_flush(display) < 0 && errno != EAGAIN)
            break;
        int timeout = all_ready() ? (int)ceil(1000. * (due - t)) : -1;
        int n = poll(&fd, 1, timeout);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 || (n > 0 && wl_display_dispatch(display) < 0))
            break;
    }
    if (stats && frames) {
        double wall = now() - start;
        fprintf(stderr, "%lu frames in %.2f s, %.1f fps, %.2f%% of one CPU core (client only)\n",
                frames, wall, frames / wall, 100. * (clock() - cpu) / CLOCKS_PER_SEC / wall);
    }
}
static unsigned number(char *s, unsigned min, unsigned max) {
    char *end;
    unsigned long v = strtoul(s, &end, 10);
    if (end == s || *end || v < min || v > max)
        die("Invalid numeric argument. See --help.");
    return v;
}
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--check")) {
        connect_desktop(true);
        wl_display_disconnect(display);
        puts("Required Wayland protocols available. Run koi to test rendering.");
        return 0;
    }
    const char *image = NULL;
    width = height = 720; // Default for snapshots without an explicit size.
    double seconds = 0;
    if (getrandom(&seed, sizeof seed, 0) != sizeof seed)
        seed = (uint32_t)time(NULL);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--square-only"))
            square_only = true;
        else if (!strcmp(argv[i], "--stats"))
            stats = true;
        else if (!strcmp(argv[i], "--size") && i + 1 < argc)
            size = number(argv[++i], 120, 2160);
        else if (!strcmp(argv[i], "--grid") && i + 1 < argc)
            grid_cap = number(argv[++i], 32, 512);
        else if (!strcmp(argv[i], "--output") && i + 1 < argc)
            target_output = argv[++i];
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc)
            fps = number(argv[++i], 10, 120);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc)
            seed = number(argv[++i], 0, UINT32_MAX);
        else if (!strcmp(argv[i], "--desktop") && i + 1 < argc) {
            char extra;
            if (sscanf(argv[++i], "%dx%d%c", &width, &height, &extra) != 2 || width < 120 ||
                height < 120 || width > 8192 || height > 8192)
                die("Use --desktop WIDTHxHEIGHT with --snapshot.");
            desktop_snapshot = true;
        } else if (!strcmp(argv[i], "--snapshot") && i + 1 < argc)
            image = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
            seconds = number(argv[++i], 0, 600);
        else {
            puts("Koi | Live Wayland wallpaper\n\n"
                 "  koi --check          Check Wayland protocols without opening a surface\n"
                 "  koi [options]        Start the wallpaper, press Ctrl+C to stop\n\n"
                 "  --size N             Square side for --square-only / snapshots, 120..2160\n"
                 "  --grid N             Max simulation cells along pond height, 32..512 (default 160)\n"
                 "  --output NAME        Restrict the pond to one output by name or index\n"
                 "  --fps N              Frame cap, 10..120 (default 60)\n"
                 "  --square-only        Keep the existing background around the pond\n"
                 "  --seed N             Repeat a swim pattern (default random)\n"
                 "  --stats              Report frame rate and client CPU use on exit\n\n"
                 "  --snapshot FILE      Save a PNG (default 720x720 physical pixels) and exit\n"
                 "  --seconds N          Simulate 0..600 seconds before the snapshot\n"
                 "  --desktop WxH        Include the surrounding canvas in the snapshot");
            return strcmp(argv[i], "--help") != 0;
        }
    }
    if (desktop_snapshot && !image)
        die("--desktop requires --snapshot.");
    if (seconds && !image)
        die("--seconds requires --snapshot.");
    fprintf(stderr, "Seed %u, %d fps\n", seed, fps);
    if (image) {
        snapshot(image, seconds);
    } else {
        signal(SIGTERM, stop);
        signal(SIGINT, stop);
        open_desktop();
        start_gpu();
        run(NULL);
    }
    eglMakeCurrent(ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    for (int i = 0; i < screen_count; i++)
        if (screens[i].egl_surf)
            eglDestroySurface(ed, screens[i].egl_surf);
    eglDestroyContext(ed, context);
    eglTerminate(ed);
    for (int i = 0; i < screen_count; i++)
        if (screens[i].egl_win)
            wl_egl_window_destroy(screens[i].egl_win);
    if (display)
        wl_display_disconnect(display);
    return 0;
}
