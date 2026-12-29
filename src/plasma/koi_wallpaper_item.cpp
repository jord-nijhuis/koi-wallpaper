#include "koi_wallpaper_item.h"
#include "koi_core.h"
#include "koi_render.h"

#include <QByteArray>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QColor>
#include <QDateTime>
#include <QDebug>
#include <QEvent>
#include <QHoverEvent>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMutex>
#include <QMutexLocker>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLVersionFunctionsFactory>
#include <QRandomGenerator>
#include <QScreen>
#include <QTimer>
#include <QQuickWindow>
#include <QVariant>
#include <QWindow>
#include <cmath>
#include <cstring>
#include <ctime>

struct Layout {
    int x = 0, y = 0, w = 1, h = 1;
    float aspect = 1.f;
};

static QMutex g_lock;
static Layout g_layout;
static bool g_engine_started;
static uint g_seed;
static qint64 g_last_ns;
static QElapsedTimer g_clock;
static KoiWallpaperItem *g_cursor_source;
static bool g_square_only;
static bool g_pending_reset;
static float g_square_margin_x, g_square_margin_y;
static float g_sun_rise = -1.f, g_sun_set = -1.f;
static time_t g_sun_last;

static void update_layout_locked() {
    int minx = INT_MAX, miny = INT_MAX, maxx = INT_MIN, maxy = INT_MIN;
    const auto screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        const QRect r = screen->geometry();
        if (r.x() < minx)
            minx = r.x();
        if (r.y() < miny)
            miny = r.y();
        if (r.x() + r.width() > maxx)
            maxx = r.x() + r.width();
        if (r.y() + r.height() > maxy)
            maxy = r.y() + r.height();
    }
    if (maxx <= minx || maxy <= miny)
        return;
    Layout next{minx, miny, maxx - minx, maxy - miny, (float)(maxx - minx) / (maxy - miny)};
    if (next.x == g_layout.x && next.y == g_layout.y && next.w == g_layout.w &&
        next.h == g_layout.h)
        return;
    g_layout = next;
    if (g_engine_started && !g_square_only)
        koi_core_set_aspect(g_layout.aspect);
}

static void update_square_margin_locked(int square_size) {
    float mx = 0.f, my = 0.f;
    const auto screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        const QRect r = screen->geometry();
        const int side = qMin(square_size, qMin(r.width(), r.height()));
        if (side <= 0)
            continue;
        mx = fmaxf(mx, (r.width() - side) * .5f / (float)side);
        my = fmaxf(my, (r.height() - side) * .5f / (float)side);
    }
    g_square_margin_x = mx;
    g_square_margin_y = my;
}

static QOpenGLFunctions_3_3_Core *GLF = nullptr;

static void wActiveTexture(KoiGLenum a) { GLF->glActiveTexture(a); }
static void wAttachShader(KoiGLuint a, KoiGLuint b) { GLF->glAttachShader(a, b); }
static void wBindFramebuffer(KoiGLenum a, KoiGLuint b) { GLF->glBindFramebuffer(a, b); }
static void wBindTexture(KoiGLenum a, KoiGLuint b) { GLF->glBindTexture(a, b); }
static void wBindVertexArray(KoiGLuint a) { GLF->glBindVertexArray(a); }
static KoiGLenum wCheckFramebufferStatus(KoiGLenum a) { return GLF->glCheckFramebufferStatus(a); }
static void wClear(KoiGLbitfield a) { GLF->glClear(a); }
static void wClearColor(KoiGLfloat r, KoiGLfloat g, KoiGLfloat b, KoiGLfloat a) {
    GLF->glClearColor(r, g, b, a);
}
static void wCompileShader(KoiGLuint a) { GLF->glCompileShader(a); }
static KoiGLuint wCreateProgram() { return GLF->glCreateProgram(); }
static KoiGLuint wCreateShader(KoiGLenum a) { return GLF->glCreateShader(a); }
static void wDeleteProgram(KoiGLuint a) { GLF->glDeleteProgram(a); }
static void wDeleteFramebuffers(KoiGLsizei n, const KoiGLuint *a) {
    GLF->glDeleteFramebuffers(n, a);
}
static void wDeleteShader(KoiGLuint a) { GLF->glDeleteShader(a); }
static void wDeleteTextures(KoiGLsizei n, const KoiGLuint *a) { GLF->glDeleteTextures(n, a); }
static void wDeleteVertexArrays(KoiGLsizei n, const KoiGLuint *a) {
    GLF->glDeleteVertexArrays(n, a);
}
static void wDisable(KoiGLenum a) { GLF->glDisable(a); }
static void wDrawArrays(KoiGLenum a, KoiGLint b, KoiGLsizei c) { GLF->glDrawArrays(a, b, c); }
static void wDrawBuffers(KoiGLsizei n, const KoiGLenum *a) { GLF->glDrawBuffers(n, a); }
static void wFramebufferTexture2D(KoiGLenum a, KoiGLenum b, KoiGLenum c, KoiGLuint d,
                                  KoiGLint e) {
    GLF->glFramebufferTexture2D(a, b, c, d, e);
}
static void wGenFramebuffers(KoiGLsizei n, KoiGLuint *a) { GLF->glGenFramebuffers(n, a); }
static void wGenTextures(KoiGLsizei n, KoiGLuint *a) { GLF->glGenTextures(n, a); }
static void wGenVertexArrays(KoiGLsizei n, KoiGLuint *a) { GLF->glGenVertexArrays(n, a); }
static KoiGLenum wGetError() { return GLF->glGetError(); }
static void wGetProgramInfoLog(KoiGLuint a, KoiGLsizei b, KoiGLsizei *c, KoiGLchar *d) {
    GLF->glGetProgramInfoLog(a, b, c, d);
}
static void wGetProgramiv(KoiGLuint a, KoiGLenum b, KoiGLint *c) { GLF->glGetProgramiv(a, b, c); }
static void wGetShaderInfoLog(KoiGLuint a, KoiGLsizei b, KoiGLsizei *c, KoiGLchar *d) {
    GLF->glGetShaderInfoLog(a, b, c, d);
}
static void wGetShaderiv(KoiGLuint a, KoiGLenum b, KoiGLint *c) { GLF->glGetShaderiv(a, b, c); }
static const KoiGLubyte *wGetString(KoiGLenum a) { return GLF->glGetString(a); }
static KoiGLint wGetUniformLocation(KoiGLuint a, const KoiGLchar *b) {
    return GLF->glGetUniformLocation(a, b);
}
static void wLinkProgram(KoiGLuint a) { GLF->glLinkProgram(a); }
static void wPixelStorei(KoiGLenum a, KoiGLint b) { GLF->glPixelStorei(a, b); }
static void wReadPixels(KoiGLint a, KoiGLint b, KoiGLsizei c, KoiGLsizei d, KoiGLenum e,
                        KoiGLenum f, void *g) {
    GLF->glReadPixels(a, b, c, d, e, f, g);
}
static void wShaderSource(KoiGLuint a, KoiGLsizei b, const KoiGLchar *const *c,
                          const KoiGLint *d) {
    GLF->glShaderSource(a, b, c, d);
}
static void wTexImage2D(KoiGLenum a, KoiGLint b, KoiGLint c, KoiGLsizei d, KoiGLsizei e,
                        KoiGLint f, KoiGLenum g, KoiGLenum h, const void *i) {
    GLF->glTexImage2D(a, b, c, d, e, f, g, h, i);
}
static void wTexParameteri(KoiGLenum a, KoiGLenum b, KoiGLint c) { GLF->glTexParameteri(a, b, c); }
static void wTexSubImage2D(KoiGLenum a, KoiGLint b, KoiGLint c, KoiGLint d, KoiGLsizei e,
                           KoiGLsizei f, KoiGLenum g, KoiGLenum h, const void *i) {
    GLF->glTexSubImage2D(a, b, c, d, e, f, g, h, i);
}
static void wUniform1f(KoiGLint a, KoiGLfloat b) { GLF->glUniform1f(a, b); }
static void wUniform1i(KoiGLint a, KoiGLint b) { GLF->glUniform1i(a, b); }
static void wUniform2f(KoiGLint a, KoiGLfloat b, KoiGLfloat c) { GLF->glUniform2f(a, b, c); }
static void wUniform2fv(KoiGLint a, KoiGLsizei b, const KoiGLfloat *c) {
    GLF->glUniform2fv(a, b, c);
}
static void wUniform3f(KoiGLint a, KoiGLfloat b, KoiGLfloat c, KoiGLfloat d) {
    GLF->glUniform3f(a, b, c, d);
}
static void wUniform4f(KoiGLint a, KoiGLfloat b, KoiGLfloat c, KoiGLfloat d, KoiGLfloat e) {
    GLF->glUniform4f(a, b, c, d, e);
}
static void wUniform4fv(KoiGLint a, KoiGLsizei b, const KoiGLfloat *c) {
    GLF->glUniform4fv(a, b, c);
}
static void wUseProgram(KoiGLuint a) { GLF->glUseProgram(a); }
static void wViewport(KoiGLint a, KoiGLint b, KoiGLsizei c, KoiGLsizei d) {
    GLF->glViewport(a, b, c, d);
}

static KoiGL g_gl_table;
static bool g_gl_table_ready;
static void init_gl_table() {
    if (g_gl_table_ready)
        return;
    g_gl_table = (KoiGL){
        .glActiveTexture = wActiveTexture,
        .glAttachShader = wAttachShader,
        .glBindFramebuffer = wBindFramebuffer,
        .glBindTexture = wBindTexture,
        .glBindVertexArray = wBindVertexArray,
        .glCheckFramebufferStatus = wCheckFramebufferStatus,
        .glClear = wClear,
        .glClearColor = wClearColor,
        .glCompileShader = wCompileShader,
        .glCreateProgram = wCreateProgram,
        .glCreateShader = wCreateShader,
        .glDeleteProgram = wDeleteProgram,
        .glDeleteFramebuffers = wDeleteFramebuffers,
        .glDeleteShader = wDeleteShader,
        .glDeleteTextures = wDeleteTextures,
        .glDeleteVertexArrays = wDeleteVertexArrays,
        .glDisable = wDisable,
        .glDrawArrays = wDrawArrays,
        .glDrawBuffers = wDrawBuffers,
        .glFramebufferTexture2D = wFramebufferTexture2D,
        .glGenFramebuffers = wGenFramebuffers,
        .glGenTextures = wGenTextures,
        .glGenVertexArrays = wGenVertexArrays,
        .glGetError = wGetError,
        .glGetProgramInfoLog = wGetProgramInfoLog,
        .glGetProgramiv = wGetProgramiv,
        .glGetShaderInfoLog = wGetShaderInfoLog,
        .glGetShaderiv = wGetShaderiv,
        .glGetString = wGetString,
        .glGetUniformLocation = wGetUniformLocation,
        .glLinkProgram = wLinkProgram,
        .glPixelStorei = wPixelStorei,
        .glReadPixels = wReadPixels,
        .glShaderSource = wShaderSource,
        .glTexImage2D = wTexImage2D,
        .glTexParameteri = wTexParameteri,
        .glTexSubImage2D = wTexSubImage2D,
        .glUniform1f = wUniform1f,
        .glUniform1i = wUniform1i,
        .glUniform2f = wUniform2f,
        .glUniform2fv = wUniform2fv,
        .glUniform3f = wUniform3f,
        .glUniform4f = wUniform4f,
        .glUniform4fv = wUniform4fv,
        .glUseProgram = wUseProgram,
        .glViewport = wViewport,
    };
    g_gl_table_ready = true;
}
static void scene_lighting(float *warmth, float *night) {
    static time_t last = (time_t)-1;
    static float cached_warmth, cached_night;
    const time_t stamp = time(NULL);
    if (stamp != last) {
        last = stamp;
        const struct tm *local = localtime(&stamp);
        if (!local)
            return;
        const float hour = local->tm_hour + local->tm_min / 60.f + local->tm_sec / 3600.f;
        koi_core_palette(hour, g_sun_rise >= 0.f ? g_sun_rise : 6.5f,
                         g_sun_set >= 0.f ? g_sun_set : 17.5f, &cached_warmth, &cached_night);
    }
    *warmth = cached_warmth;
    *night = cached_night;
}

class KoiRenderer : public QQuickFramebufferObject::Renderer {
public:
    KoiRenderer() = default;
    ~KoiRenderer() override {
        if (m_render && m_fn && QOpenGLContext::currentContext()) {
            GLF = m_fn;
            koi_render_destroy(m_render);
        }
    }
    QOpenGLFramebufferObject *createFramebufferObject(const QSize &size) override {
        QOpenGLFramebufferObjectFormat format;
        format.setAttachment(QOpenGLFramebufferObject::NoAttachment);
        return new QOpenGLFramebufferObject(size, format);
    }
    void synchronize(QQuickFramebufferObject *object) override {
        auto *item = static_cast<KoiWallpaperItem *>(object);
        m_screen_rect = item->screenRect();
        m_max_grid = item->grid();
        m_seed = item->seed();
        m_square_only = item->squareOnly();
        m_square_size = item->squareSize();
        m_square_background = item->squareBackground();
        QMutexLocker lock(&g_lock);
        if (g_layout.w <= 1) {
            if (!m_screen_rect.isEmpty()) {
                g_layout = Layout{0, 0, m_screen_rect.width(), m_screen_rect.height(),
                                  (float)m_screen_rect.width() / m_screen_rect.height()};
            }
        }
        if (!g_engine_started) {
            g_engine_started = true;
            g_seed = m_seed ? m_seed : (uint)QRandomGenerator::global()->generate();
            g_square_only = m_square_only;
            koi_core_set_aspect(g_square_only ? 1.f : g_layout.aspect);
            koi_core_set_margin(g_square_only ? g_square_margin_x : 0.f,
                                g_square_only ? g_square_margin_y : 0.f);
            koi_core_init(g_seed);
            g_clock.start();
            g_last_ns = g_clock.nsecsElapsed();
            g_pending_reset = false;
        } else if (g_pending_reset) {
            g_pending_reset = false;
            g_square_only = m_square_only;
            koi_core_set_aspect(g_square_only ? 1.f : g_layout.aspect);
            koi_core_set_margin(g_square_only ? g_square_margin_x : 0.f,
                                g_square_only ? g_square_margin_y : 0.f);
            koi_core_init(g_seed);
            g_last_ns = g_clock.nsecsElapsed();
        }
        koi_core_set_margin(m_square_only ? g_square_margin_x : 0.f,
                            m_square_only ? g_square_margin_y : 0.f);
        m_layout = g_layout;
        m_seed = g_seed;
        const qint64 now = g_clock.nsecsElapsed();
        double dt = (now - g_last_ns) * 1e-9;
        g_last_ns = now;
        if (dt > 0) {
            if (dt > .10)
                dt = .10;
            koi_core_advance(dt);
        }
    }
    void render() override {
        QOpenGLContext *ctx = QOpenGLContext::currentContext();
        if (!ctx) {
            update();
            return;
        }
        if (!m_fn) {
            m_fn = QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_3_Core>(ctx);
            if (!m_fn) {
                qWarning("koi: OpenGL 3.3 core functions unavailable");
                return;
            }
            m_fn->initializeOpenGLFunctions();
        }
        GLF = m_fn;
        init_gl_table();
        if (!m_render) {
            m_render = koi_render_create(&g_gl_table, (int)m_seed);
            if (!m_render || koi_render_error(m_render)[0]) {
                qWarning("koi: renderer initialization failed: %s",
                         m_render ? koi_render_error(m_render) : "out of memory");
                return;
            }
        }
        const int fw = framebufferObject()->size().width();
        const int fh = framebufferObject()->size().height();
        const int side_log =
            m_square_only ? qMin(m_square_size, qMin(m_screen_rect.width(), m_screen_rect.height()))
                          : 0;
        const int sim_w = m_square_only ? m_screen_rect.width() : m_layout.w;
        const int sim_h = m_square_only ? m_screen_rect.height() : m_layout.h;
        const int pond_size = m_square_only ? side_log : m_layout.h;
        const float sim_aspect = m_square_only ? 1.f : m_layout.aspect;
        if (!koi_render_configure(m_render, sim_w, sim_h, pond_size, m_max_grid, sim_aspect,
                                  m_square_only)) {
            qWarning("koi: configure failed: %s", koi_render_error(m_render));
            return;
        }
        float warmth = 0, night = 0;
        {
            QMutexLocker lock(&g_lock);
            scene_lighting(&warmth, &night);
            KoiFrame frame = koi_core_frame();
            koi_render_simulation(m_render, &frame, warmth, night);
        }
        KoiPresent present = {};
        present.fbo = framebufferObject()->handle();
        present.fw = fw;
        present.fh = fh;
        if (m_square_only) {
            present.vx = 0;
            present.vy = 0;
            present.vw = fw;
            present.vh = fh;
            present.logical_w = (float)m_screen_rect.width();
            present.logical_h = (float)m_screen_rect.height();
            present.offset_x = 0.f;
            present.offset_y = 0.f;
            present.clear = true;
            present.clear_r = (float)m_square_background.redF();
            present.clear_g = (float)m_square_background.greenF();
            present.clear_b = (float)m_square_background.blueF();
            present.clear_a = 1.f;
        } else {
            present.vx = 0;
            present.vy = 0;
            present.vw = fw;
            present.vh = fh;
            present.logical_w = (float)m_screen_rect.width();
            present.logical_h = (float)m_screen_rect.height();
            present.offset_x = (float)(m_screen_rect.x() - m_layout.x);
            present.offset_y = (float)(m_screen_rect.y() - m_layout.y);
        }
        koi_render_present(m_render, &present);
    }

private:
    QOpenGLFunctions_3_3_Core *m_fn = nullptr;
    KoiRender *m_render = nullptr;
    Layout m_layout;
    QRect m_screen_rect;
    int m_max_grid = 128;
    uint m_seed = 0;
    bool m_square_only = false;
    int m_square_size = 480;
    QColor m_square_background = Qt::black;
};

static void refresh_sun_times() {
    const time_t stamp = time(NULL);
    if (stamp - g_sun_last < 60)
        return;
    g_sun_last = stamp;
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"), QStringLiteral("/org/kde/KWin/NightLight"),
        QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("GetAll"));
    msg << QStringLiteral("org.kde.KWin.NightLight");
    const QDBusMessage reply = QDBusConnection::sessionBus().call(msg, QDBus::Block, 500);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty())
        return;
    const QVariantMap props = reply.arguments().constFirst().value<QVariantMap>();
    if (!props.value(QStringLiteral("enabled")).toBool() ||
        !props.contains(QStringLiteral("previousTransitionDateTime")) ||
        !props.contains(QStringLiteral("scheduledTransitionDateTime")))
        return;
    const bool daylight = props.value(QStringLiteral("daylight")).toBool();
    const qulonglong prev_t = props.value(QStringLiteral("previousTransitionDateTime")).toULongLong();
    const qulonglong next_t = props.value(QStringLiteral("scheduledTransitionDateTime")).toULongLong();
    const qulonglong prev_d = props.value(QStringLiteral("previousTransitionDuration")).toULongLong();
    const qulonglong next_d = props.value(QStringLiteral("scheduledTransitionDuration")).toULongLong();
    const qulonglong sunrise = daylight ? prev_t + prev_d / 1000 : next_t + next_d / 1000;
    const qulonglong sunset = daylight ? next_t : prev_t;
    const QTime rt = QDateTime::fromSecsSinceEpoch((qint64)sunrise).time();
    const QTime st = QDateTime::fromSecsSinceEpoch((qint64)sunset).time();
    g_sun_rise = rt.hour() + rt.minute() / 60.f + rt.second() / 3600.f;
    g_sun_set = st.hour() + st.minute() / 60.f + st.second() / 3600.f;
}

KoiWallpaperItem::KoiWallpaperItem(QQuickItem *parent) : QQuickFramebufferObject(parent) {
    setFlag(ItemHasContents, true);
    setMirrorVertically(true);
    connect(this, &QQuickItem::windowChanged, this, [this](QQuickWindow *w) {
        if (m_window)
            m_window->removeEventFilter(this);
        m_window = w;
        if (w) {
            w->installEventFilter(this);
            connect(w, &QQuickWindow::screenChanged, this, &KoiWallpaperItem::refreshScreen,
                    Qt::UniqueConnection);
        }
        refreshScreen();
    });
    {
        QMutexLocker lock(&g_lock);
        refresh_sun_times();
    }
    auto *sun_timer = new QTimer(this);
    sun_timer->setInterval(60000);
    connect(sun_timer, &QTimer::timeout, this, [this] {
        QMutexLocker lock(&g_lock);
        refresh_sun_times();
    });
    sun_timer->start();
    refreshScreen();
}

QQuickFramebufferObject::Renderer *KoiWallpaperItem::createRenderer() const {
    return new KoiRenderer();
}
void KoiWallpaperItem::setGrid(int v) {
    v = v < 32 ? 32 : (v > 512 ? 512 : v);
    if (v == m_grid)
        return;
    m_grid = v;
    emit gridChanged();
}
void KoiWallpaperItem::setFps(int v) {
    v = v < 10 ? 10 : (v > 120 ? 120 : v);
    if (v == m_fps)
        return;
    m_fps = v;
    emit fpsChanged();
}
void KoiWallpaperItem::setSeed(uint v) {
    if (v == m_seed)
        return;
    m_seed = v;
    emit seedChanged();
}
void KoiWallpaperItem::setCursorEnabled(bool v) {
    if (v == m_cursorEnabled)
        return;
    m_cursorEnabled = v;
    if (!v) {
        cancelClick();
        cursorLeave();
    }
    emit cursorEnabledChanged();
}
void KoiWallpaperItem::setSquareOnly(bool v) {
    if (v == m_squareOnly)
        return;
    m_squareOnly = v;
    {
        QMutexLocker lock(&g_lock);
        g_square_only = v;
        if (g_engine_started)
            g_pending_reset = true;
    }
    emit squareOnlyChanged();
    update();
}
void KoiWallpaperItem::setSquareSize(int v) {
    v = v < 120 ? 120 : (v > 2160 ? 2160 : v);
    if (v == m_squareSize)
        return;
    m_squareSize = v;
    {
        QMutexLocker lock(&g_lock);
        update_square_margin_locked(v);
        if (g_engine_started)
            g_pending_reset = true;
    }
    emit squareSizeChanged();
    update();
}
void KoiWallpaperItem::setSquareBackground(const QColor &v) {
    if (v == m_squareBackground)
        return;
    m_squareBackground = v;
    emit squareBackgroundChanged();
    update();
}
QRect KoiWallpaperItem::screenRect() const {
    QMutexLocker lock(&g_lock);
    return m_screenRect;
}
void KoiWallpaperItem::refreshScreen() {
    QMutexLocker lock(&g_lock);
    update_layout_locked();
    update_square_margin_locked(m_squareSize);
    QScreen *screen = window() && window()->screen() ? window()->screen()
                                                     : QGuiApplication::primaryScreen();
    if (screen) {
        const QRect g = screen->geometry();
        const int w = width() > 0 ? qRound(width()) : g.width();
        const int h = height() > 0 ? qRound(height()) : g.height();
        m_screenRect = QRect(g.x(), g.y(), w, h);
    }
}
void KoiWallpaperItem::componentComplete() {
    QQuickFramebufferObject::componentComplete();
    refreshScreen();
}
void KoiWallpaperItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickFramebufferObject::geometryChange(newGeometry, oldGeometry);
    refreshScreen();
}
void KoiWallpaperItem::refresh() {
    update();
}
void KoiWallpaperItem::cancelClick() {
    m_clickPending = false;
    m_clickChecked = false;
    m_clickAllowed = false;
    m_clickReleased = false;
    m_clickSerial++;
}
bool KoiWallpaperItem::backgroundPress() const {
    if (!m_window)
        return false;
    QQuickItem *grabber = m_window->mouseGrabberItem();
    if (!grabber)
        return true;
    for (QQuickItem *item = grabber; item; item = item->parentItem())
        if (item == this)
            return true;
    // Plasma's desktop icon view exposes the item under the press here.
    // Anything other than empty background means the click belongs to an icon.
    const QVariant hovered = grabber->property("hoveredItem");
    if (hovered.isValid())
        return hovered.value<QQuickItem *>() == nullptr;
    // A full-window grabber is the containment's background/focus handler.
    // Icons and widgets grab through smaller delegates and stay excluded.
    const QRectF bounds =
        grabber->mapRectToScene(QRectF(0, 0, grabber->width(), grabber->height()));
    return bounds.width() >= m_window->width() - .5 && bounds.height() >= m_window->height() - .5;
}
bool KoiWallpaperItem::eventFilter(QObject *watched, QEvent *event) {
    if (watched != m_window)
        return QQuickFramebufferObject::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick: {
        cancelClick();
        if (!m_cursorEnabled)
            break;
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::LeftButton || mouse->modifiers() != Qt::NoModifier)
            break;
        m_clickPending = true;
        m_clickChecked = false;
        m_clickAllowed = false;
        m_clickReleased = false;
        m_pressPos = mouse->position();
        m_clickClock.start();
        const int serial = m_clickSerial;
        // Inspect the grab after Qt has delivered the press to the desktop
        // items. The press itself is never consumed by this observer. A very
        // fast release may already have arrived by the time this runs.
        QTimer::singleShot(0, this, [this, serial] {
            if (!m_clickPending || serial != m_clickSerial)
                return;
            m_clickChecked = true;
            m_clickAllowed = backgroundPress();
            if (m_clickReleased) {
                const bool allowed = m_clickAllowed && m_cursorEnabled;
                const QPointF release = m_releasePos;
                const qreal travel = m_releaseTravel;
                const qint64 elapsed = m_releaseElapsed;
                cancelClick();
                if (allowed && travel <= 7 && elapsed <= 500)
                    feedAt(release.x(), release.y());
            }
        });
        break;
    }
    case QEvent::MouseButtonRelease: {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::LeftButton || !m_clickPending || m_clickReleased)
            break;
        m_releasePos = mouse->position();
        const QPointF delta = m_releasePos - m_pressPos;
        m_releaseTravel = std::abs(delta.x()) + std::abs(delta.y());
        m_releaseElapsed = m_clickClock.elapsed();
        m_clickReleased = true;
        if (!m_clickChecked)
            break;
        const bool allowed = m_clickAllowed && m_cursorEnabled;
        const QPointF release = m_releasePos;
        const qreal travel = m_releaseTravel;
        const qint64 elapsed = m_releaseElapsed;
        cancelClick();
        if (allowed && travel <= 7 && elapsed <= 500)
            feedAt(release.x(), release.y());
        break;
    }
    case QEvent::HoverMove:
    case QEvent::MouseMove: {
        QPointF pos;
        if (event->type() == QEvent::HoverMove)
            pos = static_cast<QHoverEvent *>(event)->position();
        else
            pos = static_cast<QMouseEvent *>(event)->position();
        if (event->type() == QEvent::MouseMove && m_clickPending && !m_clickReleased &&
            (static_cast<QMouseEvent *>(event)->buttons() & Qt::LeftButton)) {
            const QPointF delta = pos - m_pressPos;
            if (std::abs(delta.x()) + std::abs(delta.y()) > 7)
                cancelClick();
        }
        if (m_cursorEnabled)
            cursorMove(pos.x(), pos.y());
        break;
    }
    case QEvent::HoverLeave:
    case QEvent::Leave:
        if (!m_clickReleased)
            cancelClick();
        cursorLeave();
        break;
    default:
        break;
    }
    return QQuickFramebufferObject::eventFilter(watched, event);
}
bool KoiWallpaperItem::pondPoint(qreal x, qreal y, float *px, float *py) const {
    const QPointF global = m_screenRect.topLeft() + QPointF(x, y);
    if (m_squareOnly) {
        const int side = qMin(m_squareSize, qMin(m_screenRect.width(), m_screenRect.height()));
        const float left = m_screenRect.x() + (m_screenRect.width() - side) * .5f;
        const float top = m_screenRect.y() + (m_screenRect.height() - side) * .5f;
        *px = (float)(global.x() - left) / side;
        *py = (float)(global.y() - top) / side;
        return *px >= 0.f && *px <= 1.f && *py >= 0.f && *py <= 1.f;
    }
    const float xmin = .5f - .5f * g_layout.aspect, xmax = .5f + .5f * g_layout.aspect;
    *px = xmin + (float)(global.x() - g_layout.x) / (float)g_layout.h;
    *py = (float)(global.y() - g_layout.y) / (float)g_layout.h;
    return *px >= xmin && *px <= xmax && *py >= 0.f && *py <= 1.f;
}
void KoiWallpaperItem::feedAt(qreal x, qreal y) {
    if (!m_cursorEnabled)
        return;
    refreshScreen();
    QMutexLocker lock(&g_lock);
    if (!g_engine_started)
        return;
    float px, py;
    if (pondPoint(x, y, &px, &py))
        koi_core_feed(px, py);
}
void KoiWallpaperItem::cursorMove(qreal x, qreal y) {
    if (!m_cursorEnabled)
        return;
    refreshScreen();
    QMutexLocker lock(&g_lock);
    float px, py;
    const bool inside = pondPoint(x, y, &px, &py);
    g_cursor_source = this;
    koi_core_cursor_set(px, py, inside);
}
void KoiWallpaperItem::cursorLeave() {
    QMutexLocker lock(&g_lock);
    if (g_cursor_source != this)
        return;
    g_cursor_source = nullptr;
    koi_core_cursor_set(0.f, 0.f, 0);
}
