#include "koi.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef HAVE_DBUS
#include <dbus/dbus.h>
#endif
#ifdef HAVE_X11
#include <X11/Xlib.h>
#endif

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
static void stop_kwin_cursor_impl(void) {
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
static bool init_kwin_fallback(void) {
    if (!koi_options.cursor_enabled)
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
        x11_retry = koi_now() + 5;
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
static void poll_cursor_impl(void) {
    if (!koi_options.cursor_enabled || canvas_w <= 0 || canvas_h <= 0)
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
        if (koi_options.square_only) {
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
            if (maxx > minx && maxy > miny) {
                lx = (kx - minx) * (float)canvas_w / (float)(maxx - minx);
                ly = (ky - miny) * (float)canvas_h / (float)(maxy - miny);
            }
        }
        float px = xmin + lx / canvas_h, py = ly / canvas_h;
        koi_core_cursor_set(px, py,
                            over_pond && px >= xmin && px <= xmax && py >= 0.f && py <= 1.f);
        unsigned ripples = koi_core_cursor_ripples();
        if (ripples != last_ripples) {
            DBG("cursor ripple at %.3f,%.3f (total %u)\n", px, py, ripples);
            last_ripples = ripples;
        }
        return;
    }
#endif
#ifdef HAVE_X11
    if (!x11_display) {
        if (koi_now() >= x11_retry && init_kwin_fallback())
            x11_retry = koi_now() + 5;
        return;
    }
    Window root, child;
    int rx, ry, wx, wy;
    unsigned int mask;
    if (!XQueryPointer(x11_display, x11_root, &root, &child, &rx, &ry, &wx, &wy, &mask)) {
        koi_core_cursor_set(0, 0, 0);
        return;
    }
    int sw = DisplayWidth(x11_display, 0), sh = DisplayHeight(x11_display, 0);
    if (sw <= 0 || sh <= 0)
        return;
    float cx = (float)rx * canvas_w / sw, cy = (float)ry * canvas_h / sh;
    float px = xmin + cx / canvas_h, py = cy / canvas_h;
    koi_core_cursor_set(px, py, px >= xmin && px <= xmax && py >= 0.f && py <= 1.f);
    unsigned ripples = koi_core_cursor_ripples();
    if (ripples != last_ripples) {
        DBG("cursor ripple at %.3f,%.3f (total %u)\n", px, py, ripples);
        last_ripples = ripples;
    }
#endif
}


void koi_cursor_init(void) { init_kwin_fallback(); }
void koi_cursor_poll(void) { poll_cursor_impl(); }
void koi_cursor_shutdown(void) {
#ifdef HAVE_DBUS
    stop_kwin_cursor_impl();
#endif
#ifdef HAVE_X11
    if (x11_display) {
        XCloseDisplay(x11_display);
        x11_display = NULL;
    }
#endif
}
