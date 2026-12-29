#include "koi.h"
#include <string.h>
#include <time.h>
#ifdef HAVE_DBUS
#include <dbus/dbus.h>
#endif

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
void koi_lighting_rgb(float *warmth_out, float *night_out) {
    static time_t last = (time_t)-1;
    static float cached_warmth, cached_night;
    time_t stamp = time(NULL);
    if (stamp == last) {
        *warmth_out = cached_warmth;
        *night_out = cached_night;
        return;
    }
    last = stamp;
    static time_t sun_last;
    static float sun_rise = -1.f, sun_set = -1.f;
    if (stamp - sun_last >= 60) {
        sun_last = stamp;
        sun_rise = sun_set = -1.f;
#ifdef HAVE_DBUS
        if (kde_sun_times(&sun_rise, &sun_set) && koi_options.stats) {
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
    if (!local) {
        *warmth_out = cached_warmth;
        *night_out = cached_night;
        return;
    }
    float hour = local->tm_hour + local->tm_min / 60.f + local->tm_sec / 3600.f;
    // Fixed times are a fallback when KDE's Night Light is unavailable.
    koi_core_palette(hour, sun_rise >= 0.f ? sun_rise : 6.5f, sun_set >= 0.f ? sun_set : 17.5f,
                     &cached_warmth, &cached_night);
    *warmth_out = cached_warmth;
    *night_out = cached_night;
}
