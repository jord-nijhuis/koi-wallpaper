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
#include <fcntl.h>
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
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-egl.h>
#ifdef HAVE_DBUS
#include <dbus/dbus.h>
#endif
#ifdef HAVE_X11
#include <X11/Xlib.h>
#endif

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
static bool debug;
#define DBG(...)                                                                                   \
    do {                                                                                           \
        if (debug)                                                                                 \
            fprintf(stderr, "koi: " __VA_ARGS__);                                                 \
    } while (0)
static PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC swap_damage;
static bool desktop_snapshot;
static bool square_only, stats, cursor_enabled = true;
static const char *target_output;
static volatile sig_atomic_t stopped;
static void stop(int sig) {
    (void)sig;
    stopped = 1;
}
static void catch_stop(void) {
    struct sigaction action = {.sa_handler = stop};
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0; // Let signals interrupt poll()/ppoll() for a prompt exit.
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
}
static _Noreturn void die(const char *s) {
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

#ifdef HAVE_DBUS
// KDE's Night Light computes sunrise and sunset from the location configured
// in System Settings (or fixed times) and publishes the transition timestamps
// on the session bus. KWin starts the evening transition at sunset and ends
// the morning transition at sunrise, so the two transition endpoints give us
// the exact local times without network access or spawning a helper process.
static bool kde_sun_times(float *rise, float *set) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    DBusMessage *call = dbus_message_new_method_call(
        "org.kde.KWin.NightLight", "/org/kde/KWin/NightLight",
        "org.freedesktop.DBus.Properties", "GetAll");
    const char *iface = "org.kde.KWin.NightLight";
    dbus_message_append_args(call, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, call, 500, &err);
    dbus_message_unref(call);
    if (!reply) {
        dbus_error_free(&err);
        return false;
    }
    dbus_bool_t enabled = false, daylight = false;
    dbus_uint64_t prev_t = 0, next_t = 0;
    dbus_uint32_t prev_d = 0, next_d = 0;
    bool has_prev = false, has_next = false;
    DBusMessageIter top, entry, dict, val;
    if (dbus_message_iter_init(reply, &top) &&
        dbus_message_iter_get_arg_type(&top) == DBUS_TYPE_ARRAY) {
        dbus_message_iter_recurse(&top, &entry);
        while (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_DICT_ENTRY) {
            dbus_message_iter_recurse(&entry, &dict);
            const char *key = NULL;
            dbus_message_iter_get_basic(&dict, &key);
            dbus_message_iter_next(&dict);
            dbus_message_iter_recurse(&dict, &val);
            int type = dbus_message_iter_get_arg_type(&val);
            if (key && type == DBUS_TYPE_BOOLEAN) {
                dbus_bool_t b;
                dbus_message_iter_get_basic(&val, &b);
                if (!strcmp(key, "enabled"))
                    enabled = b;
                else if (!strcmp(key, "daylight"))
                    daylight = b;
            } else if (key && type == DBUS_TYPE_UINT64) {
                dbus_uint64_t v;
                dbus_message_iter_get_basic(&val, &v);
                if (!strcmp(key, "previousTransitionDateTime")) {
                    prev_t = v;
                    has_prev = true;
                } else if (!strcmp(key, "scheduledTransitionDateTime")) {
                    next_t = v;
                    has_next = true;
                }
            } else if (key && type == DBUS_TYPE_UINT32) {
                dbus_uint32_t v;
                dbus_message_iter_get_basic(&val, &v);
                if (!strcmp(key, "previousTransitionDuration"))
                    prev_d = v;
                else if (!strcmp(key, "scheduledTransitionDuration"))
                    next_d = v;
            }
            dbus_message_iter_next(&entry);
        }
    }
    dbus_message_unref(reply);
    if (!enabled || !has_prev || !has_next)
        return false;
    // Transition durations are in milliseconds.
    dbus_uint64_t sunrise = daylight ? prev_t + prev_d / 1000 : next_t + next_d / 1000;
    dbus_uint64_t sunset = daylight ? next_t : prev_t;
    time_t r = (time_t)sunrise, s = (time_t)sunset;
    struct tm rt, st;
    if (!localtime_r(&r, &rt) || !localtime_r(&s, &st))
        return false;
    *rise = rt.tm_hour + rt.tm_min / 60.f + rt.tm_sec / 3600.f;
    *set = st.tm_hour + st.tm_min / 60.f + st.tm_sec / 3600.f;
    return true;
}
#endif

// The wall clock drives only the palette. Motion uses monotonic time so
// sleeping, waking and changing time zones cannot advance the fish.
static void palette(float hour, float rise, float set, float *warmth, float *night) {
    struct Knot {
        float h, warmth, night;
    } k[6] = {
        {rise - 3.f, 0.f, 1.f},   {rise - .5f, .55f, .12f}, {rise + 1.5f, 0.f, 0.f},
        {set - 1.5f, 0.f, 0.f},   {set + .3f, 1.f, 0.f},    {set + 2.f, 0.f, 1.f},
    };
    for (int i = 0; i < 6; i++)
        k[i].h = fmodf(k[i].h + 24.f, 24.f);
    for (int i = 1; i < 6; i++) {
        struct Knot v = k[i];
        int j = i - 1;
        while (j >= 0 && k[j].h > v.h) {
            k[j + 1] = k[j];
            j--;
        }
        k[j + 1] = v;
    }
    for (int i = 0; i < 6; i++) {
        int next = (i + 1) % 6;
        float h0 = k[i].h, h1 = k[next].h + (next == 0 ? 24.f : 0.f);
        float h = hour < h0 ? hour + 24.f : hour;
        if (h >= h0 && h < h1) {
            float u = (h - h0) / (h1 - h0);
            u = u * u * (3 - 2 * u);
            *warmth = (1 - u) * k[i].warmth + u * k[next].warmth;
            *night = (1 - u) * k[i].night + u * k[next].night;
            return;
        }
    }
    *warmth = 0.f;
    *night = 1.f;
}
static void update_lighting(void) {
    static time_t last = (time_t)-1;
    time_t stamp = time(NULL);
    if (stamp == last)
        return;
    last = stamp;
    static time_t sun_last;
    static float sun_rise = -1.f, sun_set = -1.f;
    if (stamp - sun_last >= 60) {
        sun_last = stamp;
        sun_rise = sun_set = -1.f;
#ifdef HAVE_DBUS
        if (kde_sun_times(&sun_rise, &sun_set) && stats) {
            static bool reported;
            if (!reported) {
                fprintf(stderr, "KDE daylight: sunrise %.2f, sunset %.2f (local hours)\n", sun_rise,
                        sun_set);
                reported = true;
            }
        }
#endif
    }
    const struct tm *local = localtime(&stamp);
    if (!local)
        return;
    float hour = local->tm_hour + local->tm_min / 60.f + local->tm_sec / 3600.f;
    float warmth, night;
    // Fixed times are a fallback when KDE's Night Light is unavailable.
    palette(hour, sun_rise >= 0.f ? sun_rise : 6.5f, sun_set >= 0.f ? sun_set : 17.5f, &warmth,
            &night);
    glUniform2f(lighting_loc, warmth, night);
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

static int active_screens(void);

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
                cells_h, active_screens());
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
    bool active;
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
    struct wl_callback *frame_cb;
    EGLSurface egl_surf;
    int scale;
    int log_w, log_h, native_w, native_h;
    int off_x, off_y; // Position within the shared canvas, in logical px.
    bool active, configured, ready, swap;
};
static struct Screen screens[MAX_OUTPUTS];

static int active_screens(void) {
    int n = 0;
    for (int i = 0; i < MAX_OUTPUTS; i++)
        n += screens[i].active;
    return n;
}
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
        if (output_geometry(screens[i].info, &x, &y, &w, &h)) {
            screens[i].off_x = x - minx;
            screens[i].off_y = y - miny;
        } else {
            screens[i].off_x = screens[i].off_y = 0;
        }
    }
    return changed;
}

#ifdef HAVE_DBUS
// KWin does not forward pointer motion to XWayland unless an X11 window is
// under the cursor, so XQueryPointer returns a stale position on a Wayland
// desktop. Ask a tiny KWin script for workspace.cursorPos instead. The script
// calls back to a helper child process, which keeps the latest logical cursor
// position in shared memory even while the renderer is paused.
typedef struct {
    volatile int stop;
    volatile uint32_t seq;
    volatile int32_t x, y, active;
} CursorShared;
static CursorShared *kwin_cursor;
static pid_t kwin_cursor_pid = -1;
static bool kwin_tried;
static void cursor_published(CursorShared *sh, int x, int y, int active) {
    sh->seq = sh->seq + 1;
    __sync_synchronize();
    sh->x = x;
    sh->y = y;
    sh->active = active;
    __sync_synchronize();
    sh->seq = sh->seq + 1;
}
static DBusHandlerResult cursor_message(DBusConnection *conn, DBusMessage *message, void *data) {
    if (!dbus_message_is_method_call(message, "org.koi.Cursor", "Update"))
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_int32_t x, y, active;
    if (dbus_message_get_args(message, NULL, DBUS_TYPE_INT32, &x, DBUS_TYPE_INT32, &y,
                              DBUS_TYPE_INT32, &active, DBUS_TYPE_INVALID))
        cursor_published(data, x, y, active);
    if (!dbus_message_get_no_reply(message)) {
        DBusMessage *reply = dbus_message_new_method_return(message);
        if (reply) {
            dbus_connection_send(conn, reply, NULL);
            dbus_message_unref(reply);
        }
    }
    return DBUS_HANDLER_RESULT_HANDLED;
}
static const DBusObjectPathVTable cursor_vtable = {.message_function = cursor_message};
static DBusMessage *kwin_script_call(DBusConnection *conn, const char *method, const char *path,
                                     const char *plugin) {
    DBusMessage *message = dbus_message_new_method_call(
        "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", method);
    if (!message)
        return NULL;
    if (path) {
        if (!dbus_message_append_args(message, DBUS_TYPE_STRING, &path, DBUS_TYPE_STRING, &plugin,
                                      DBUS_TYPE_INVALID)) {
            dbus_message_unref(message);
            return NULL;
        }
    } else if (plugin && !dbus_message_append_args(message, DBUS_TYPE_STRING, &plugin,
                                                   DBUS_TYPE_INVALID)) {
        dbus_message_unref(message);
        return NULL;
    }
    DBusError error;
    dbus_error_init(&error);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, message, 400, &error);
    dbus_message_unref(message);
    if (dbus_error_is_set(&error)) {
        DBG("cursor: KWin D-Bus error: %s\n", error.message);
        dbus_error_free(&error);
        return NULL;
    }
    if (reply && dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_ERROR) {
        DBG("cursor: KWin %s failed: %s\n", method, dbus_message_get_error_name(reply));
        dbus_message_unref(reply);
        return NULL;
    }
    return reply;
}
static void kwin_cursor_helper(CursorShared *sh, int notify, pid_t parent) {
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGHUP, SIG_DFL);
    DBusConnection *conn = NULL;
    bool loaded = false;
    char script_path[PATH_MAX] = "";
    const char *plugin = "koi-cursor";
    const char *stage = "connect";
    DBusError error;
    dbus_error_init(&error);
    conn = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
    if (!conn) {
        dbus_error_free(&error);
        goto fail;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    stage = "find KWin";
    dbus_bool_t has_kwin = dbus_bus_name_has_owner(conn, "org.kde.KWin", &error);
    if (dbus_error_is_set(&error))
        dbus_error_free(&error);
    if (!has_kwin)
        goto fail;
    stage = "unload stale script";
    DBusMessage *reply = kwin_script_call(conn, "unloadScript", NULL, plugin);
    if (reply)
        dbus_message_unref(reply);
    stage = "register object";
    if (!dbus_connection_register_object_path(conn, "/Cursor", &cursor_vtable, sh))
        goto fail;
    const char *unique = dbus_bus_get_unique_name(conn);
    if (!unique)
        goto fail;
    stage = "write script";
    const char *dir = getenv("XDG_RUNTIME_DIR");
    if (!dir || !*dir)
        dir = "/tmp";
    if (snprintf(script_path, sizeof script_path, "%s/koi-cursor-XXXXXX.js", dir) >=
        (int)sizeof script_path)
        goto fail;
    int fd = mkstemps(script_path, 3);
    if (fd < 0) {
        DBG("cursor: mkstemp %s failed: %s\n", script_path, strerror(errno));
        script_path[0] = 0;
        goto fail;
    }
    char script[1024];
    int len = snprintf(
        script, sizeof script,
        "var koiLastX = -1, koiLastY = -1, koiLastActive = -1;\n"
        "function koiOverWindow(p) {\n"
        "    var w = workspace.windowAt(p);\n"
        "    if (!w) return false;\n"
        "    var key = String(w);\n"
        "    var list = workspace.windowList();\n"
        "    for (var i = 0; i < list.length; i++) {\n"
        "        if (String(list[i]) !== key) continue;\n"
        "        var win = list[i];\n"
        "        if (win.desktopWindow) return false;\n"
        "        if (win.resourceClass === \"koi\" && win.layer === 1) return false;\n"
        "        return true;\n"
        "    }\n"
        "    return false;\n"
        "}\n"
        "function koiSend() {\n"
        "    var p = workspace.cursorPos;\n"
        "    var active = koiOverWindow(p) ? 0 : 1;\n"
        "    if (p.x === koiLastX && p.y === koiLastY && active === koiLastActive) return;\n"
        "    koiLastX = p.x; koiLastY = p.y; koiLastActive = active;\n"
        "    callDBus(\"%s\", \"/Cursor\", \"org.koi.Cursor\", \"Update\", p.x, p.y, active);\n"
        "}\n"
        "var koiTimer = new QTimer();\n"
        "koiTimer.interval = 33;\n"
        "koiTimer.repeat = true;\n"
        "koiTimer.timeout.connect(koiSend);\n"
        "koiSend();\n"
        "koiTimer.start();\n",
        unique);
    bool written = len > 0 && len < (int)sizeof script;
    for (int off = 0; written && off < len;) {
        ssize_t n = write(fd, script + off, (size_t)(len - off));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            written = false;
        else
            off += (int)n;
    }
    close(fd);
    if (!written) {
        DBG("cursor: script write failed (len %d, errno %d)\n", len, errno);
        unlink(script_path);
        script_path[0] = 0;
        goto fail;
    }
    stage = "load script";
    reply = kwin_script_call(conn, "loadScript", script_path, plugin);
    if (!reply)
        goto fail;
    dbus_message_unref(reply);
    loaded = true;
    stage = "start script";
    reply = kwin_script_call(conn, "start", NULL, NULL);
    if (reply)
        dbus_message_unref(reply);
    unlink(script_path);
    script_path[0] = 0;
    char ok = 1;
    ssize_t notified = write(notify, &ok, 1);
    (void)notified;
    close(notify);
    notify = -1;
    while (!sh->stop && getppid() == parent) {
        if (!dbus_connection_read_write_dispatch(conn, 100))
            break;
    }
    if (loaded) {
        reply = kwin_script_call(conn, "unloadScript", NULL, plugin);
        if (reply)
            dbus_message_unref(reply);
    }
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
    _exit(0);
fail:
    DBG("cursor: KDE helper failed at %s\n", stage);
    if (notify >= 0) {
        char fail_mark = 0;
        ssize_t ignored = write(notify, &fail_mark, 1);
        (void)ignored;
        close(notify);
    }
    if (script_path[0])
        unlink(script_path);
    if (conn) {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
    }
    _exit(1);
}
static bool init_kwin_cursor(void) {
    CursorShared *sh =
        mmap(NULL, sizeof *sh, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (sh == MAP_FAILED)
        return false;
    memset(sh, 0, sizeof *sh);
    int fds[2];
    if (pipe(fds) < 0) {
        munmap(sh, sizeof *sh);
        return false;
    }
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        munmap(sh, sizeof *sh);
        return false;
    }
    if (pid == 0) {
        close(fds[0]);
        kwin_cursor_helper(sh, fds[1], parent);
    }
    close(fds[1]);
    char ready = 0;
    ssize_t n;
    do {
        n = read(fds[0], &ready, 1);
    } while (n < 0 && errno == EINTR);
    close(fds[0]);
    if (n == 1 && ready == 1) {
        kwin_cursor = sh;
        kwin_cursor_pid = pid;
        DBG("cursor: reading KDE KWin pointer\n");
        return true;
    }
    int status;
    waitpid(pid, &status, 0);
    munmap(sh, sizeof *sh);
    return false;
}
static void stop_kwin_cursor(void) {
    if (!kwin_cursor)
        return;
    kwin_cursor->stop = 1;
    if (kwin_cursor_pid > 0) {
        int status;
        bool reaped = false;
        for (int i = 0; i < 50; i++) {
            pid_t r = waitpid(kwin_cursor_pid, &status, WNOHANG);
            if (r == kwin_cursor_pid || (r < 0 && errno == ECHILD)) {
                reaped = true;
                break;
            }
            struct timespec pause = {0, 10000000};
            nanosleep(&pause, NULL);
        }
        if (!reaped) {
            kill(kwin_cursor_pid, SIGTERM);
            waitpid(kwin_cursor_pid, &status, 0);
        }
    }
    munmap(kwin_cursor, sizeof *kwin_cursor);
    kwin_cursor = NULL;
    kwin_cursor_pid = -1;
}
#endif
#ifdef HAVE_X11
// XWayland fallback for compositors that forward pointer motion to the root
// window. XQueryPointer is read-only: no grab, no cursor change, no input
// interception.
static Display *x11_display;
static Window x11_root;
static double x11_retry;
#endif
static bool init_cursor(void) {
    if (!cursor_enabled)
        return false;
    const char *env = getenv("KOI_CURSOR");
    if (env && !strcmp(env, "0"))
        return false;
#ifdef HAVE_DBUS
    if (!kwin_tried) {
        kwin_tried = true;
        if (init_kwin_cursor())
            return true;
    }
#endif
#ifdef HAVE_X11
    x11_display = XOpenDisplay(NULL);
    if (!x11_display) {
        x11_retry = now() + 5;
        DBG("cursor: no X11 display, retrying\n");
        return false;
    }
    x11_root = DefaultRootWindow(x11_display);
    DBG("cursor: reading X11 pointer\n");
    return true;
#else
    return false;
#endif
}
static void poll_cursor(void) {
    if (!cursor_enabled || canvas_w <= 0 || canvas_h <= 0)
        return;
    static unsigned last_ripples;
    float xmin = .5f - .5f * aspect, xmax = .5f + .5f * aspect;
#ifdef HAVE_DBUS
    if (kwin_cursor) {
        uint32_t before = kwin_cursor->seq;
        __sync_synchronize();
        int kx = kwin_cursor->x, ky = kwin_cursor->y, over_pond = kwin_cursor->active;
        __sync_synchronize();
        if (before == 0 || (before & 1) || before != kwin_cursor->seq)
            return;
        float lx = (float)(kx - (layout_min_x == INT_MAX ? 0 : layout_min_x));
        float ly = (float)(ky - (layout_min_y == INT_MAX ? 0 : layout_min_y));
        if (square_only) {
            int minx = INT_MAX, miny = INT_MAX, maxx = INT_MIN, maxy = INT_MIN;
            for (int i = 0; i < MAX_OUTPUTS; i++) {
                if (!screens[i].active)
                    continue;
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
            if (maxx > minx && maxy > miny) {
                lx = (kx - minx) * (float)canvas_w / (float)(maxx - minx);
                ly = (ky - miny) * (float)canvas_h / (float)(maxy - miny);
            }
        }
        float px = xmin + lx / canvas_h, py = ly / canvas_h;
        pointer.target = (Point){px, py};
        pointer.active =
            over_pond && px >= xmin && px <= xmax && py >= 0.f && py <= 1.f ? 1.f : 0.f;
        if (pointer.ripples != last_ripples) {
            DBG("cursor ripple at %.3f,%.3f (total %u)\n", px, py, pointer.ripples);
            last_ripples = pointer.ripples;
        }
        return;
    }
#endif
#ifdef HAVE_X11
    if (!x11_display) {
        if (now() >= x11_retry && init_cursor())
            x11_retry = now() + 5;
        return;
    }
    Window root, child;
    int rx, ry, wx, wy;
    unsigned int mask;
    if (!XQueryPointer(x11_display, x11_root, &root, &child, &rx, &ry, &wx, &wy, &mask)) {
        pointer.active = 0;
        return;
    }
    int sw = DisplayWidth(x11_display, 0), sh = DisplayHeight(x11_display, 0);
    if (sw <= 0 || sh <= 0)
        return;
    float cx = (float)rx * canvas_w / sw, cy = (float)ry * canvas_h / sh;
    float px = xmin + cx / canvas_h, py = cy / canvas_h;
    pointer.target = (Point){px, py};
    pointer.active = px >= xmin && px <= xmax && py >= 0.f && py <= 1.f ? 1.f : 0.f;
    if (pointer.ripples != last_ripples) {
        DBG("cursor ripple at %.3f,%.3f (total %u)\n", px, py, pointer.ripples);
        last_ripples = pointer.ripples;
    }
#endif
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
        EGLSurface first = EGL_NO_SURFACE;
        for (int i = 0; i < MAX_OUTPUTS; i++) {
            struct Screen *s = &screens[i];
            if (!s->active)
                continue;
            s->egl_surf = eglCreatePlatformWindowSurface(ed, config, s->egl_win, NULL);
            if (!s->egl_surf)
                die("Failed to create EGL surface.");
            if (first == EGL_NO_SURFACE)
                first = s->egl_surf;
        }
        if (first == EGL_NO_SURFACE || !eglMakeCurrent(ed, first, first, context))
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
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        struct Screen *s = &screens[i];
        if (!s->active || !s->egl_surf)
            continue;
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
static struct wl_registry *registry;
static void preferred_scale(void *data, struct wp_fractional_scale_v1 *object, uint32_t value) {
    struct Screen *s = data;
    (void)object;
    if (value > 0) {
        DBG("scale %s: %u\n", s->info->name, value);
        s->scale = (int)value;
    }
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
    if (!target_output)
        return true;
    char *end;
    unsigned long idx = strtoul(target_output, &end, 10);
    if (end != target_output && !*end)
        return (unsigned)(o - outputs) == idx;
    return !strcasecmp(o->name, target_output) ||
           (o->description[0] && strstr(o->description, target_output));
}
static void native_target(struct Screen *s);
static void ensure_egl(struct Screen *s);
static void resize_canvas(void);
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
        if (context)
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
    if (s->egl_surf) {
        if (eglGetCurrentSurface(EGL_DRAW) == s->egl_surf ||
            eglGetCurrentSurface(EGL_READ) == s->egl_surf)
            eglMakeCurrent(ed, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
        eglDestroySurface(ed, s->egl_surf);
        s->egl_surf = EGL_NO_SURFACE;
    }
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
    // Keep the GL context bound to a valid surface for configure_grid()/paint().
    if (context && display) {
        for (int i = 0; i < MAX_OUTPUTS; i++)
            if (screens[i].active && screens[i].egl_surf) {
                eglMakeCurrent(ed, screens[i].egl_surf, screens[i].egl_surf, context);
                break;
            }
    }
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
    if (square_only) {
        zwlr_layer_surface_v1_set_size(s->layer, size, size);
    } else {
        zwlr_layer_surface_v1_set_anchor(s->layer, 15);
        zwlr_layer_surface_v1_set_size(s->layer, 0, 0);
    }
    s->view = wp_viewporter_get_viewport(porter, s->surf);
    wl_surface_commit(s->surf);
    DBG("created screen %s (%d active)\n", o->name, screen_count);
    if (context) {
        // A newly advertised output has no mode/logical size yet; the EGL
        // window is created once its first configure arrives with dimensions.
        ensure_egl(s);
        resize_canvas();
    }
}

static void connect_desktop(bool report) {
    display = wl_display_connect(NULL);
    if (!display)
        die("Cannot connect to Wayland. Run Koi from a terminal inside your Wayland session.");
    // Keep the registry alive so output hot-plug / disable / enable events keep
    // arriving; destroying it unregisters the client from all globals.
    registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    if (wl_display_roundtrip(display) < 0 || wl_display_roundtrip(display) < 0)
        die("Cannot read the Wayland registry.");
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
            output_geometry(&outputs[i], &x, &y, &w, &h);
            printf("  %d: %s (%s) %dx%d+%d+%d\n", i, outputs[i].name, outputs[i].description, w, h,
                   x, y);
        }
        wl_registry_destroy(registry);
        registry = NULL;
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
// An output that appeared at runtime needs its EGL window once it has a size.
static void ensure_egl(struct Screen *s) {
    if (!display || !context || !s->active || s->egl_win)
        return;
    native_target(s);
    if (s->native_w <= 0 || s->native_h <= 0)
        return;
    s->egl_win = wl_egl_window_create(s->surf, s->native_w, s->native_h);
    s->egl_surf = eglCreatePlatformWindowSurface(ed, config, s->egl_win, NULL);
    if (!s->egl_surf)
        die("Failed to create EGL surface.");
    full_damage = true;
}
// Output layout or buffer size changed; refresh simulation grid and viewports.
static void resize_canvas(void) {
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].active) {
            native_target(&screens[i]);
            ensure_egl(&screens[i]);
        }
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
            if (outputs[i].active && matches_target(&outputs[i]))
                found = true;
        if (!found) {
            fprintf(stderr, "koi: Available outputs:\n");
            for (int i = 0; i < output_count; i++)
                if (outputs[i].active)
                    fprintf(stderr, "  %d: %s (%s)\n", i, outputs[i].name, outputs[i].description);
            die("Requested output not found.");
        }
    }
    for (int i = 0; i < output_count; i++) {
        struct Output *o = &outputs[i];
        if (!o->active)
            continue;
        int x, y, w, h;
        if (!square_only && !output_geometry(o, &x, &y, &w, &h))
            continue;
        create_screen(o);
    }
    if (!active_screens())
        die("No usable Wayland outputs found.");
    while (!stopped) {
        bool all = true;
        for (int i = 0; i < MAX_OUTPUTS; i++)
            if (screens[i].active && !screens[i].configured)
                all = false;
        if (all)
            break;
        if (wl_display_dispatch(display) < 0)
            die("Layer configuration failed.");
    }
    // Set the simulation's aspect before the first advance() call.
    if (!compute_layout() && canvas_h <= 0)
        die("Cannot determine output geometry.");
    aspect = (float)canvas_w / (float)canvas_h;
    set_aspect(aspect);
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        struct Screen *s = &screens[i];
        if (!s->active)
            continue;
        native_target(s);
        s->egl_win = wl_egl_window_create(s->surf, s->native_w, s->native_h);
    }
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].active)
            return screens[i].egl_win;
    die("No usable Wayland outputs found.");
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
static void run(struct wl_egl_window *window) {
    (void)window;
    double last = now(), due = last, last_ready = last;
    double start = last;
    clock_t cpu = clock();
    unsigned long frames = 0;
    struct pollfd fd = {.fd = wl_display_get_fd(display), .events = POLLIN};
    while (!stopped) {
        if (wl_display_dispatch_pending(display) < 0)
            break;
        double t = now();
        if (screen_count > 0 && all_ready())
            last_ready = t;
        if (screen_count > 0 && all_ready() && t >= due) {
            // Register callbacks before the commits in paint(), otherwise the
            // compositor has no frame to acknowledge and would stall.
            for (int i = 0; i < MAX_OUTPUTS; i++)
                if (screens[i].active)
                    request_frame(&screens[i]);
            // Freeze the simulation while frame callbacks are suspended.
            poll_cursor();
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
        if (screen_count > 0 && all_configured() && !all_ready() && t - last_ready >= 1.0) {
            // A suspend/resume or DPMS cycle can drop pending frame
            // callbacks. Re-present without advancing the simulation to kick
            // the compositor into sending a fresh callback.
            DBG("frame callback timed out, re-presenting\n");
            full_damage = true;
            for (int i = 0; i < MAX_OUTPUTS; i++)
                if (screens[i].active)
                    request_frame(&screens[i]);
            paint();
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
        else if (!strcmp(argv[i], "--no-cursor"))
            cursor_enabled = false;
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
                 "  --no-cursor          Disable cursor ripples and fish curiosity\n"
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
    debug = getenv("KOI_DEBUG") != NULL;
    fprintf(stderr, "Seed %u, %d fps\n", seed, fps);
    if (image) {
        snapshot(image, seconds);
    } else {
        catch_stop();
        init_cursor();
        open_desktop();
        start_gpu();
        run(NULL);
    }
    eglMakeCurrent(ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].egl_surf)
            eglDestroySurface(ed, screens[i].egl_surf);
    eglDestroyContext(ed, context);
    eglTerminate(ed);
    for (int i = 0; i < MAX_OUTPUTS; i++)
        if (screens[i].egl_win)
            wl_egl_window_destroy(screens[i].egl_win);
    if (registry)
        wl_registry_destroy(registry);
    if (display)
        wl_display_disconnect(display);
#ifdef HAVE_DBUS
    stop_kwin_cursor();
#endif
#ifdef HAVE_X11
    if (x11_display)
        XCloseDisplay(x11_display);
#endif
    return 0;
}
