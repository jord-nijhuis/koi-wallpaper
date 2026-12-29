#include "koi.h"
#include "fractional-scale.h"
#include "layer.h"
#include "viewporter.h"
#include "xdg-output.h"
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

struct wl_display *display;
struct Output outputs[MAX_OUTPUTS];
int output_count;
struct Screen screens[MAX_OUTPUTS];
int screen_count;
int layout_min_x = INT_MAX, layout_min_y = INT_MAX;
static struct wl_compositor *compositor;
static struct wp_viewporter *porter;
static struct wp_fractional_scale_manager_v1 *scale_manager;
static struct zxdg_output_manager_v1 *xdg_manager;
static struct wl_registry *registry;
static struct zwlr_layer_shell_v1 *shell;
static int layout_max_x = INT_MIN, layout_max_y = INT_MIN;

static int active_screens(void) {
    int n = 0;
    for (int i = 0; i < MAX_OUTPUTS; i++)
        n += screens[i].active;
    return n;
}
static int native_size(int logical, int scr_scale) {
    return (logical * scr_scale + SCALE_UNIT / 2) / SCALE_UNIT;
}

bool koi_output_geometry(const struct Output *o, int *x, int *y, int *w, int *h) {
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
    if (koi_options.square_only) {
        canvas_w = canvas_h = koi_options.size;
        for (int i = 0; i < MAX_OUTPUTS; i++)
            if (screens[i].active)
                screens[i].off_x = screens[i].off_y = 0;
        return false;
    }
    int minx = INT_MAX, miny = INT_MAX, maxx = INT_MIN, maxy = INT_MIN;
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (!screens[i].active)
            continue;
        int x, y, w, h;
        if (!koi_output_geometry(screens[i].info, &x, &y, &w, &h))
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
        return false;
    bool changed = minx != layout_min_x || miny != layout_min_y || maxx != layout_max_x ||
                   maxy != layout_max_y;
    if (changed) {
        layout_min_x = minx;
        layout_min_y = miny;
        layout_max_x = maxx;
        layout_max_y = maxy;
        canvas_w = maxx - minx;
        canvas_h = maxy - miny;
        DBG("canvas %dx%d+%d,%d\n", canvas_w, canvas_h, minx, miny);
    }
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (!screens[i].active)
            continue;
        int x, y, w, h;
        if (koi_output_geometry(screens[i].info, &x, &y, &w, &h)) {
            screens[i].off_x = x - minx;
            screens[i].off_y = y - miny;
        } else {
            screens[i].off_x = screens[i].off_y = 0;
        }
    }
    return changed;
}

static void preferred_scale(void *data, struct wp_fractional_scale_v1 *object, uint32_t value) {
    struct Screen *s = data;
    (void)object;
    if (value > 0) {
        DBG("scale %s: %u\n", s->info->name, value);
        s->scale = (int)value;
    }
}
static const struct wp_fractional_scale_v1_listener scale_events = {preferred_scale};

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
    DBG("geometry %s: %dx%d+%d,%d\n", out->name, w, h, x, y);
}
static void out_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) {
    struct Output *out = d;
    (void)o;
    (void)r;
    if (f & WL_OUTPUT_MODE_CURRENT) {
        DBG("mode %s: %dx%d\n", out->name, w, h);
        out->mode_w = w;
        out->mode_h = h;
    }
}
static void out_done(void *d, struct wl_output *o) {
    (void)d;
    (void)o;
    DBG("output done\n");
}
static void out_scale(void *d, struct wl_output *o, int32_t f) {
    struct Output *out = d;
    (void)o;
    DBG("scale %s: %d\n", out->name, f);
    out->integer_scale = f;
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
    DBG("logical position %s: %d,%d\n", out->name, x, y);
}
static void xdg_size(void *d, struct zxdg_output_v1 *xdg, int32_t w, int32_t h) {
    struct Output *out = d;
    (void)xdg;
    out->lw = w;
    out->lh = h;
    out->has_logical = w > 0 && h > 0;
    DBG("logical size %s: %dx%d\n", out->name, w, h);
}
static void xdg_done(void *d, struct zxdg_output_v1 *xdg) {
    (void)d;
    (void)xdg;
    DBG("xdg done\n");
}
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
    if (!koi_options.target_output)
        return true;
    char *end;
    unsigned long idx = strtoul(koi_options.target_output, &end, 10);
    if (end != koi_options.target_output && !*end)
        return (unsigned)(o - outputs) == idx;
    return !strcasecmp(o->name, koi_options.target_output) ||
           (o->description[0] && strstr(o->description, koi_options.target_output));
}
static void native_target(struct Screen *s);
static void ensure_egl(struct Screen *s);
void koi_resize_canvas(void);
static void create_screen(struct Output *o);
static void destroy_screen(struct Screen *s);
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
    if (!strcmp(type, wl_output_interface.name)) {
        struct Output *o = NULL;
        for (int i = 0; i < output_count; i++)
            if (!outputs[i].active) {
                o = &outputs[i];
                break;
            }
        if (!o && output_count < MAX_OUTPUTS)
            o = &outputs[output_count++];
        if (!o) {
            DBG("output global %u ignored: too many outputs\n", name);
            return;
        }
        memset(o, 0, sizeof *o);
        o->active = true;
        o->reg_name = name;
        o->wl = wl_registry_bind(reg, name, &wl_output_interface, ver > 4 ? 4 : ver);
        wl_output_add_listener(o->wl, &output_listener, o);
        if (xdg_manager && ver >= 3) {
            o->xdg = zxdg_output_manager_v1_get_xdg_output(xdg_manager, o->wl);
            zxdg_output_v1_add_listener(o->xdg, &xdg_listener, o);
        }
        DBG("output global %u (%s), %d active\n", name, o->name, output_count);
        // Outputs that appear after startup (e.g. Sunshine re-enabling a
        // monitor) need a fresh layer surface on the shared pond.
        if (koi_renderer_ready())
            create_screen(o);
    }
}
static void removed(void *data, struct wl_registry *r, uint32_t name) {
    (void)data;
    (void)r;
    for (int i = 0; i < output_count; i++) {
        struct Output *o = &outputs[i];
        if (!o->active || o->reg_name != name)
            continue;
        DBG("output removed %u (%s)\n", name, o->name);
        for (int j = 0; j < MAX_OUTPUTS; j++)
            if (screens[j].active && screens[j].info == o)
                destroy_screen(&screens[j]);
        if (o->xdg) {
            zxdg_output_v1_destroy(o->xdg);
            o->xdg = NULL;
        }
        if (o->wl) {
            wl_output_destroy(o->wl);
            o->wl = NULL;
        }
        memset(o, 0, sizeof *o);
        full_damage = true;
        break;
    }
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
    DBG("configure %s: %ux%u\n", s->info->name, w, h);
    zwlr_layer_surface_v1_ack_configure(layer, serial);
    s->configured = true;
    if (!w || !h)
        return;
    s->log_w = (int)w;
    s->log_h = (int)h;
    if (s->view)
        wp_viewport_set_destination(s->view, s->log_w, s->log_h);
    ensure_egl(s);
    s->ready = true;
    full_damage = true;
}
static void closed(void *data, struct zwlr_layer_surface_v1 *layer) {
    (void)layer;
    DBG("layer closed %s\n", ((struct Screen *)data)->info->name);
    // One output going away must not tear down the pond on the other outputs.
    destroy_screen(data);
}
static const struct zwlr_layer_surface_v1_listener layer_events = {configure, closed};
static void frame_done(void *data, struct wl_callback *cb, uint32_t time) {
    struct Screen *s = data;
    if (s->frame_cb == cb) {
        s->frame_cb = NULL;
        s->ready = true;
    }
    (void)time;
    wl_callback_destroy(cb);
}
static const struct wl_callback_listener frame_listener = {frame_done};
static void request_frame(struct Screen *s) {
    if (s->frame_cb) {
        wl_callback_destroy(s->frame_cb);
        s->frame_cb = NULL;
    }
    s->frame_cb = wl_surface_frame(s->surf);
    wl_callback_add_listener(s->frame_cb, &frame_listener, s);
    s->ready = false;
}

// Release all Wayland and EGL resources for one output's surface. Called from
// zwlr_layer_surface_v1.closed or wl_registry.global_remove.
static void destroy_screen(struct Screen *s) {
    if (!s->active)
        return;
    DBG("destroy screen %s\n", s->info->name);
    s->active = false;
    screen_count--;
    koi_renderer_release_screen(s);
    if (s->egl_win) {
        wl_egl_window_destroy(s->egl_win);
        s->egl_win = NULL;
    }
    if (s->layer) {
        zwlr_layer_surface_v1_destroy(s->layer);
        s->layer = NULL;
    }
    if (s->frame_cb) {
        wl_callback_destroy(s->frame_cb);
        s->frame_cb = NULL;
    }
    if (s->view) {
        wp_viewport_destroy(s->view);
        s->view = NULL;
    }
    if (s->frac) {
        wp_fractional_scale_v1_destroy(s->frac);
        s->frac = NULL;
    }
    if (s->surf) {
        wl_surface_destroy(s->surf);
        s->surf = NULL;
    }
    memset(s, 0, sizeof *s);
    full_damage = true;
    koi_renderer_make_current_fallback();
    compute_layout();
}

static void create_screen(struct Output *o) {
    if (!o->active || !o->wl || !compositor || !shell || !porter || !matches_target(o))
        return;
    int slot = -1;
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (!screens[i].active) {
            slot = i;
            break;
        }
    if (slot < 0) {
        DBG("cannot create screen for %s: too many screens\n", o->name);
        return;
    }
    struct Screen *s = &screens[slot];
    memset(s, 0, sizeof *s);
    s->info = o;
    s->active = true;
    screen_count++;
    s->scale = o->integer_scale > 0 ? o->integer_scale * SCALE_UNIT : SCALE_UNIT;
    s->swap = true;
    s->surf = plane();
    if (scale_manager) {
        s->frac = wp_fractional_scale_manager_v1_get_fractional_scale(scale_manager, s->surf);
        wp_fractional_scale_v1_add_listener(s->frac, &scale_events, s);
    }
    // KWin maps the layer-shell scope "desktop" to a desktop window, so Show
    // Desktop (Meta+D) leaves the pond visible. Bottom layer stays above the
    // desktop background and behind normal windows.
    s->layer = zwlr_layer_shell_v1_get_layer_surface(shell, s->surf, o->wl, 1, "desktop");
    zwlr_layer_surface_v1_add_listener(s->layer, &layer_events, s);
    zwlr_layer_surface_v1_set_exclusive_zone(s->layer, -1);
    if (koi_options.square_only) {
        zwlr_layer_surface_v1_set_size(s->layer, koi_options.size, koi_options.size);
    } else {
        zwlr_layer_surface_v1_set_anchor(s->layer, 15);
        zwlr_layer_surface_v1_set_size(s->layer, 0, 0);
    }
    s->view = wp_viewporter_get_viewport(porter, s->surf);
    wl_surface_commit(s->surf);
    DBG("created screen %s (%d active)\n", o->name, screen_count);
    if (koi_renderer_ready()) {
        // A newly advertised output has no mode/logical size yet; the EGL
        // window is created once its first configure arrives with dimensions.
        ensure_egl(s);
        koi_resize_canvas();
    }
}

void koi_connect_desktop(bool report) {
    display = wl_display_connect(NULL);
    if (!display)
        koi_die("Cannot connect to Wayland. Run Koi from a terminal inside your Wayland session.");
    // Keep the registry alive so output hot-plug / disable / enable events keep
    // arriving; destroying it unregisters the client from all globals.
    registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    if (wl_display_roundtrip(display) < 0 || wl_display_roundtrip(display) < 0)
        koi_die("Cannot read the Wayland registry.");
    if (report) {
        printf("wl_compositor                  %s\n", compositor ? "yes" : "missing");
        printf("zwlr_layer_shell_v1            %s\n", shell ? "yes" : "missing");
        printf("wp_viewporter                  %s\n", porter ? "yes" : "missing");
        printf("zxdg_output_manager_v1         %s (used for layout)\n",
               xdg_manager ? "yes" : "no");
        printf("wp_fractional_scale_manager_v1 %s (optional)\n", scale_manager ? "yes" : "no");
#ifdef HAVE_DBUS
        puts("KDE sunrise/sunset via DBus    yes");
#else
        puts("KDE sunrise/sunset via DBus    no (dbus-1 missing at build time)");
#endif
#ifdef HAVE_DBUS
        puts("KDE cursor interaction         yes (KWin scripting, read-only)");
#elif defined(HAVE_X11)
        puts("X11 cursor interaction         yes (read-only fallback)");
#else
        puts("Cursor interaction             no (dbus-1/libX11 missing at build time)");
#endif
        int active = 0;
        for (int i = 0; i < output_count; i++)
            active += outputs[i].active;
        printf("Outputs (%d):\n", active);
        for (int i = 0; i < output_count; i++) {
            if (!outputs[i].active)
                continue;
            int x = 0, y = 0, w = 0, h = 0;
            koi_output_geometry(&outputs[i], &x, &y, &w, &h);
            printf("  %d: %s (%s) %dx%d+%d+%d\n", i, outputs[i].name, outputs[i].description, w, h,
                   x, y);
        }
        wl_registry_destroy(registry);
        registry = NULL;
    }
    if (!compositor)
        koi_die("Missing Wayland interface wl_compositor.");
    if (!shell)
        koi_die("This compositor does not advertise zwlr_layer_shell_v1.");
    if (!porter)
        koi_die("This compositor does not advertise wp_viewporter.");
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
// An output that appeared at runtime needs its EGL window once it has a size.
static void ensure_egl(struct Screen *s) {
    if (!display || !koi_renderer_ready() || !s->active || s->egl_win)
        return;
    native_target(s);
    if (s->native_w <= 0 || s->native_h <= 0)
        return;
    s->egl_win = wl_egl_window_create(s->surf, s->native_w, s->native_h);
    if (!koi_renderer_make_screen_surface(s))
        koi_die("Failed to create EGL surface.");
    full_damage = true;
}
// Output layout or buffer size changed; refresh simulation grid and viewports.
void koi_resize_canvas(void) {
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].active) {
            native_target(&screens[i]);
            ensure_egl(&screens[i]);
        }
    if (compute_layout()) {
        koi_renderer_configure_grid();
        full_damage = true;
    }
}
void koi_open_desktop(void) {
    koi_connect_desktop(false);
    if (koi_options.target_output) {
        bool found = false;
        for (int i = 0; i < output_count; i++)
            if (outputs[i].active && matches_target(&outputs[i]))
                found = true;
        if (!found) {
            fprintf(stderr, "koi: Available outputs:\n");
            for (int i = 0; i < output_count; i++)
                if (outputs[i].active)
                    fprintf(stderr, "  %d: %s (%s)\n", i, outputs[i].name, outputs[i].description);
            koi_die("Requested output not found.");
        }
    }
    for (int i = 0; i < output_count; i++) {
        struct Output *o = &outputs[i];
        if (!o->active)
            continue;
        int x, y, w, h;
        if (!koi_options.square_only && !koi_output_geometry(o, &x, &y, &w, &h))
            continue;
        create_screen(o);
    }
    if (!active_screens())
        koi_die("No usable Wayland outputs found.");
    while (!stopped) {
        bool all = true;
        for (int i = 0; i < MAX_OUTPUTS; i++)
            if (screens[i].active && !screens[i].configured)
                all = false;
        if (all)
            break;
        if (wl_display_dispatch(display) < 0)
            koi_die("Layer configuration failed.");
    }
    // Set the simulation's aspect before the first advance() call.
    if (!compute_layout() && canvas_h <= 0)
        koi_die("Cannot determine output geometry.");
    aspect = (float)canvas_w / (float)canvas_h;
    koi_core_set_aspect(aspect);
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        struct Screen *s = &screens[i];
        if (!s->active)
            continue;
        native_target(s);
        s->egl_win = wl_egl_window_create(s->surf, s->native_w, s->native_h);
    }
}
static bool all_configured(void) {
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].active && (!screens[i].configured || !screens[i].egl_surf))
            return false;
    return true;
}
static bool all_ready(void) {
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].active && (!screens[i].configured || !screens[i].ready ||
                                  !screens[i].egl_surf))
            return false;
    return true;
}
void koi_run(void) {
    double last = koi_now(), due = last, last_ready = last;
    double start = last;
    clock_t cpu = clock();
    unsigned long frames = 0;
    struct pollfd fd = {.fd = wl_display_get_fd(display), .events = POLLIN};
    while (!stopped) {
        if (wl_display_dispatch_pending(display) < 0)
            break;
        double t = koi_now();
        if (screen_count > 0 && all_ready())
            last_ready = t;
        if (screen_count > 0 && all_ready() && t >= due) {
            // Register callbacks before the commits in paint(), otherwise the
            // compositor has no frame to acknowledge and would stall.
            for (int i = 0; i < MAX_OUTPUTS; i++)
                if (screens[i].active)
                    request_frame(&screens[i]);
            // Freeze the simulation while frame callbacks are suspended.
            koi_cursor_poll();
            koi_core_advance(fmin(t - last, .10));
            koi_resize_canvas();
            koi_renderer_paint();
            frames++;
            last = t;
            due += 1. / koi_options.fps;
            if (due <= t)
                due = t + 1. / koi_options.fps;
            continue;
        }
        if (screen_count > 0 && all_configured() && !all_ready() && t - last_ready >= 1.0) {
            // A suspend/resume or DPMS cycle can drop pending frame
            // callbacks. Re-present without advancing the simulation to kick
            // the compositor into sending a fresh callback.
            DBG("frame callback timed out, re-presenting\n");
            full_damage = true;
            for (int i = 0; i < MAX_OUTPUTS; i++)
                if (screens[i].active)
                    request_frame(&screens[i]);
            koi_renderer_paint();
            frames++;
            last_ready = t;
            continue;
        }
        if (wl_display_flush(display) < 0 && errno != EAGAIN)
            break;
        int timeout = -1;
        if (screen_count > 0 && all_configured()) {
            if (all_ready()) {
                timeout = (int)ceil(1000. * (due - t));
            } else {
                double remaining = last_ready + 1.0 - t;
                timeout = remaining > 0 ? (int)ceil(1000. * remaining) : 1;
            }
        }
        int n = poll(&fd, 1, timeout);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 || (n > 0 && wl_display_dispatch(display) < 0))
            break;
    }
    if (koi_options.stats && frames) {
        double wall = koi_now() - start;
        fprintf(stderr, "%lu frames in %.2f s, %.1f fps, %.2f%% of one CPU core (client only)\n",
                frames, wall, frames / wall, 100. * (clock() - cpu) / CLOCKS_PER_SEC / wall);
    }
}

void koi_desktop_shutdown(void) {
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].egl_win) {
            wl_egl_window_destroy(screens[i].egl_win);
            screens[i].egl_win = NULL;
        }
    if (registry) {
        wl_registry_destroy(registry);
        registry = NULL;
    }
    if (display) {
        wl_display_disconnect(display);
        display = NULL;
    }
}
