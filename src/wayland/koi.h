#pragma once
#include "koi_core.h"
#include <EGL/egl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <wayland-client.h>
#include <wayland-egl.h>

enum { SCALE_UNIT = 120, MAX_OUTPUTS = 16 };
enum { FISH = KOI_FISH, BONES = KOI_BONES, PADS = KOI_PADS, WATER = KOI_WATER, STRIDE = KOI_STRIDE };

typedef struct {
    int size;
    int fps;
    int grid_cap;
    int width;
    int height;
    uint32_t seed;
    double seconds;
    const char *target_output;
    const char *image;
    bool square_only;
    bool stats;
    bool cursor_enabled;
    bool desktop_snapshot;
    bool debug;
    bool check;
} KoiOptions;

typedef enum { KOI_PARSE_OK, KOI_PARSE_EXIT_OK, KOI_PARSE_ERROR } KoiParseResult;

struct zwlr_layer_surface_v1;
struct wp_viewport;
struct wp_fractional_scale_v1;
struct zxdg_output_v1;

struct Output {
    struct wl_output *wl;
    uint32_t reg_name;
    char name[64];
    char description[256];
    int32_t gx, gy, gw, gh; // wl_output.geometry (fallback)
    int32_t lx, ly, lw, lh; // zxdg_output_v1 logical geometry
    bool has_logical;
    int mode_w, mode_h, integer_scale;
    bool active;
    struct zxdg_output_v1 *xdg;
};

struct Screen {
    struct Output *info;
    struct wl_surface *surf;
    struct zwlr_layer_surface_v1 *layer;
    struct wp_viewport *view;
    struct wp_fractional_scale_v1 *frac;
    struct wl_callback *frame_cb;
    struct wl_egl_window *egl_win;
    EGLSurface egl_surf;
    int scale;
    int log_w, log_h, native_w, native_h;
    int off_x, off_y; // Position within the shared canvas, in logical px.
    bool active, configured, ready, swap;
};

extern KoiOptions koi_options;
extern volatile sig_atomic_t stopped;

// Shared runtime state.
extern int canvas_w, canvas_h;
extern float aspect;
extern bool full_damage;
extern struct Output outputs[MAX_OUTPUTS];
extern int output_count;
extern struct Screen screens[MAX_OUTPUTS];
extern int screen_count;
extern int layout_min_x, layout_min_y;
extern struct wl_display *display;

#define DBG(...)                                                                                   \
    do {                                                                                           \
        if (koi_options.debug)                                                                     \
            fprintf(stderr, "koi: " __VA_ARGS__);                                                 \
    } while (0)

_Noreturn void koi_die(const char *s);
double koi_now(void);
void koi_catch_stop(void);

KoiParseResult koi_parse_options(int argc, char **argv);
void koi_print_help(FILE *out);

void koi_lighting_rgb(float *warmth, float *night);

void koi_cursor_init(void);
void koi_cursor_poll(void);
void koi_cursor_shutdown(void);

bool koi_output_geometry(const struct Output *o, int *x, int *y, int *w, int *h);
void koi_connect_desktop(bool report);
void koi_open_desktop(void);
void koi_resize_canvas(void);
void koi_run(void);
void koi_desktop_shutdown(void);

void koi_renderer_start(void);
void koi_renderer_configure_grid(void);
void koi_renderer_paint(void);
void koi_renderer_snapshot(const char *path, double seconds);
void koi_renderer_shutdown(void);
bool koi_renderer_make_screen_surface(struct Screen *s);
void koi_renderer_release_screen(struct Screen *s);
void koi_renderer_make_current_fallback(void);
bool koi_renderer_ready(void);
