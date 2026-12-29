#include "koi_wallpaper_item.h"
#include "koi_core.h"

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
#include <QWindow>
#include <cmath>
#include <cstring>
#include <ctime>

static const char vertex_src[] = "#version 300 es\n"
                                 "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
                                 "gl_Position=vec4(p*2.-1.,0.,1.);}";
static const char sim_src[] = {
#include "pond.inc"
    0};
static const char draw_src[] = {
#include "dots.inc"
    0};

static QOpenGLFunctions_3_3_Core *GLF = nullptr;
#define glActiveTexture GLF->glActiveTexture
#define glAttachShader GLF->glAttachShader
#define glBindFramebuffer GLF->glBindFramebuffer
#define glBindTexture GLF->glBindTexture
#define glBindVertexArray GLF->glBindVertexArray
#define glCheckFramebufferStatus GLF->glCheckFramebufferStatus
#define glClear GLF->glClear
#define glClearColor GLF->glClearColor
#define glCompileShader GLF->glCompileShader
#define glCreateProgram GLF->glCreateProgram
#define glCreateShader GLF->glCreateShader
#define glDeleteShader GLF->glDeleteShader
#define glDeleteTextures GLF->glDeleteTextures
#define glDisable GLF->glDisable
#define glDrawArrays GLF->glDrawArrays
#define glDrawBuffers GLF->glDrawBuffers
#define glFramebufferTexture2D GLF->glFramebufferTexture2D
#define glGenFramebuffers GLF->glGenFramebuffers
#define glGenTextures GLF->glGenTextures
#define glGenVertexArrays GLF->glGenVertexArrays
#define glGetProgramInfoLog GLF->glGetProgramInfoLog
#define glGetProgramiv GLF->glGetProgramiv
#define glGetShaderInfoLog GLF->glGetShaderInfoLog
#define glGetShaderiv GLF->glGetShaderiv
#define glGetString GLF->glGetString
#define glGetUniformLocation GLF->glGetUniformLocation
#define glLinkProgram GLF->glLinkProgram
#define glPixelStorei GLF->glPixelStorei
#define glShaderSource GLF->glShaderSource
#define glTexImage2D GLF->glTexImage2D
#define glTexParameteri GLF->glTexParameteri
#define glTexStorage2D GLF->glTexStorage2D
#define glTexSubImage2D GLF->glTexSubImage2D
#define glUniform1f GLF->glUniform1f
#define glUniform1i GLF->glUniform1i
#define glUniform2f GLF->glUniform2f
#define glUniform2fv GLF->glUniform2fv
#define glUniform3f GLF->glUniform3f
#define glUniform4fv GLF->glUniform4fv
#define glUseProgram GLF->glUseProgram
#define glViewport GLF->glViewport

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

struct KoiGpu {
    QOpenGLFunctions_3_3_Core *fn = nullptr;
    GLuint sim = 0, draw = 0, target = 0, layers[2] = {0, 0}, noise = 0, water_tex = 0, vao = 0;
    GLint t_loc = 0, lighting_loc = 0, joint_loc = 0, traits_loc = 0, dragon_loc = 0,
          visitors_loc = 0, aspect_loc = 0, canvas_loc = 0, origin_loc = 0, pitch_loc = 0,
          pads_loc = 0, lotus_loc = 0;
    int cells_w = 0, cells_h = 0, grid = 0, water_w = 0;
    float last_aspect = 0;
    bool ready = false;

    GLuint compile_shader(GLenum type, const char *source) {
        QByteArray ba(source);
        const QByteArray version(reinterpret_cast<const char *>(glGetString(GL_VERSION)));
        if (!version.contains("OpenGL ES")) {
            int nl = ba.indexOf('\n');
            if (nl >= 0)
                ba.replace(0, nl, "#version 330 core");
        }
        GLuint shader = glCreateShader(type);
        const char *ptr = ba.constData();
        GLint len = ba.size();
        glShaderSource(shader, 1, &ptr, &len);
        glCompileShader(shader);
        GLint ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096];
            glGetShaderInfoLog(shader, sizeof log, nullptr, log);
            qWarning("koi: shader compile failed: %s", log);
        }
        return shader;
    }
    GLuint make_program(const char *fragment) {
        GLuint p = glCreateProgram();
        GLuint v = compile_shader(GL_VERTEX_SHADER, vertex_src);
        GLuint f = compile_shader(GL_FRAGMENT_SHADER, fragment);
        glAttachShader(p, v);
        glAttachShader(p, f);
        glLinkProgram(p);
        glDeleteShader(v);
        glDeleteShader(f);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[4096];
            glGetProgramInfoLog(p, sizeof log, nullptr, log);
            qWarning("koi: shader link failed: %s", log);
        }
        return p;
    }
    void init(int noise_seed) {
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        sim = make_program(sim_src);
        draw = make_program(draw_src);
        glUseProgram(sim);
        glUniform1i(glGetUniformLocation(sim, "field"), 1);
        glUniform1i(glGetUniformLocation(sim, "heights"), 4);
        t_loc = glGetUniformLocation(sim, "time");
        lighting_loc = glGetUniformLocation(sim, "lighting");
        joint_loc = glGetUniformLocation(sim, "spine[0]");
        traits_loc = glGetUniformLocation(sim, "traits[0]");
        dragon_loc = glGetUniformLocation(sim, "dragon");
        visitors_loc = glGetUniformLocation(sim, "visitors");
        aspect_loc = glGetUniformLocation(sim, "aspect");
        pads_loc = glGetUniformLocation(sim, "pads[0]");
        lotus_loc = glGetUniformLocation(sim, "lotusPos[0]");
        glGenFramebuffers(1, &target);
        glUseProgram(draw);
        glUniform1i(glGetUniformLocation(draw, "colors"), 2);
        glUniform1i(glGetUniformLocation(draw, "marks"), 3);
        canvas_loc = glGetUniformLocation(draw, "canvas");
        origin_loc = glGetUniformLocation(draw, "origin");
        pitch_loc = glGetUniformLocation(draw, "pitch");
        uint32_t noise_data[256 * 256];
        uint32_t state = noise_seed ? noise_seed : 1;
        for (int i = 0; i < 256 * 256; i++) {
            state += 0x9e3779b9u;
            uint32_t v = state;
            v = (v ^ (v >> 16)) * 0x7feb352du;
            v = (v ^ (v >> 15)) * 0x846ca68bu;
            noise_data[i] = v ^ (v >> 16);
        }
        glActiveTexture(GL_TEXTURE1);
        glGenTextures(1, &noise);
        glBindTexture(GL_TEXTURE_2D, noise);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     noise_data);
        ready = true;
    }
    void configure(int canvas_w, int canvas_h, float aspect, int max_grid) {
        int g = canvas_h / 4 < max_grid ? canvas_h / 4 : max_grid;
        if (g < 1)
            g = 1;
        float cell_pitch = (float)canvas_h / g;
        int cw = (int)ceilf((float)canvas_w / cell_pitch);
        if (cw == cells_w && g == cells_h && aspect == last_aspect)
            return;
        bool first = cells_w == 0;
        cells_h = g;
        cells_w = cw;
        grid = g;
        last_aspect = aspect;
        glUseProgram(sim);
        glUniform2f(glGetUniformLocation(sim, "origin"), (cells_w - grid) * .5f, 0.f);
        glUniform1f(glGetUniformLocation(sim, "resolution"), (float)grid);
        glUniform1f(aspect_loc, aspect);
        glBindFramebuffer(GL_FRAMEBUFFER, target);
        if (!first)
            glDeleteTextures(2, layers);
        const GLenum attachments[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
        for (int i = 0; i < 2; i++) {
            glActiveTexture(GL_TEXTURE2 + i);
            glGenTextures(1, &layers[i]);
            glBindTexture(GL_TEXTURE_2D, layers[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cells_w, cells_h, 0, GL_RGBA,
                         GL_UNSIGNED_BYTE, nullptr);
            glFramebufferTexture2D(GL_FRAMEBUFFER, attachments[i], GL_TEXTURE_2D, layers[i], 0);
        }
        glDrawBuffers(2, attachments);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            qWarning("koi: invalid simulation framebuffer");
    }
    void ensure_water(int wx) {
        if (water_tex && wx == water_w)
            return;
        if (water_tex)
            glDeleteTextures(1, &water_tex);
        glActiveTexture(GL_TEXTURE4);
        glGenTextures(1, &water_tex);
        glBindTexture(GL_TEXTURE_2D, water_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, wx, KOI_WATER, 0, GL_RED, GL_FLOAT, nullptr);
        water_w = wx;
    }
    void lighting(float rise, float set) {
        static time_t last = (time_t)-1;
        time_t stamp = time(NULL);
        if (stamp == last)
            return;
        last = stamp;
        const struct tm *local = localtime(&stamp);
        if (!local)
            return;
        float hour = local->tm_hour + local->tm_min / 60.f + local->tm_sec / 3600.f;
        float warmth, night;
        koi_core_palette(hour, rise >= 0.f ? rise : 6.5f, set >= 0.f ? set : 17.5f, &warmth,
                         &night);
        glUniform2f(lighting_loc, warmth, night);
    }
    void render(const Layout &layout, const QRect &screen_rect, const QSize &fbo_size,
                const KoiFrame &frame, int max_grid, bool square_only, int square_size,
                const QColor &background) {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        const int side_log =
            square_only ? qMin(square_size, qMin(screen_rect.width(), screen_rect.height())) : 0;
        if (square_only)
            configure(side_log, side_log, 1.f, max_grid);
        else
            configure(layout.w, layout.h, layout.aspect, max_grid);
        ensure_water(frame.water_x);
        glBindVertexArray(vao);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, noise);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, layers[0]);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, layers[1]);
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, water_tex);
        glUseProgram(sim);
        lighting(g_sun_rise, g_sun_set);
        glUniform1f(t_loc, (float)frame.elapsed);
        glUniform4fv(pads_loc, KOI_PADS, frame.pad_pose);
        glUniform2fv(lotus_loc, 3, frame.lotus);
        glUniform4fv(joint_loc, KOI_FISH * (KOI_BONES + 1), frame.joints);
        glUniform4fv(traits_loc, KOI_FISH, frame.traits);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, frame.water_stride);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame.water_x, frame.water_height, GL_RED,
                        GL_FLOAT, frame.water_pixels);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glUniform4fv(dragon_loc, 1, frame.dragon);
        glUniform1i(visitors_loc, frame.visitors);
        glBindFramebuffer(GL_FRAMEBUFFER, target);
        glViewport(0, 0, cells_w, cells_h);
        glDrawArrays(GL_TRIANGLES, 0, 3);

        glUseProgram(draw);
        glBindFramebuffer(GL_FRAMEBUFFER, out_fbo);
        const int fw = fbo_size.width(), fh = fbo_size.height();
        if (square_only) {
            glViewport(0, 0, fw, fh);
            glClearColor((float)background.redF(), (float)background.greenF(),
                         (float)background.blueF(), 1.f);
            glClear(GL_COLOR_BUFFER_BIT);
            const float scale_x = (float)fw / (float)screen_rect.width();
            const float scale_y = (float)fh / (float)screen_rect.height();
            int sqw = qRound(side_log * scale_x), sqh = qRound(side_log * scale_y);
            if (sqw < 1)
                sqw = 1;
            if (sqh < 1)
                sqh = 1;
            const int x0 = (fw - sqw) / 2, y0 = (fh - sqh) / 2;
            glViewport(x0, y0, sqw, sqh);
            float cell_pitch = (float)side_log / grid;
            glUniform3f(canvas_loc, (float)(y0 + sqh), (float)x0, 0.f);
            glUniform2f(origin_loc, 0.f, 0.f);
            glUniform2f(pitch_loc, (float)sqw * cell_pitch / (float)side_log,
                        (float)sqh * cell_pitch / (float)side_log);
        } else {
            glViewport(0, 0, fw, fh);
            float cell_pitch = (float)layout.h / grid;
            glUniform3f(canvas_loc, (float)fh, 0.f, 0.f);
            glUniform2f(origin_loc, (float)(screen_rect.x() - layout.x) / cell_pitch,
                        (float)(screen_rect.y() - layout.y) / cell_pitch);
            glUniform2f(pitch_loc, (float)fw * cell_pitch / (float)screen_rect.width(),
                        (float)fh * cell_pitch / (float)screen_rect.height());
        }
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    GLuint out_fbo = 0;
};

class KoiRenderer : public QQuickFramebufferObject::Renderer {
public:
    KoiRenderer() = default;
    ~KoiRenderer() override { delete m_gpu; }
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
            koi_core_set_margin(0.f, 0.f);
            koi_core_init(g_seed);
            g_clock.start();
            g_last_ns = g_clock.nsecsElapsed();
            g_pending_reset = false;
        } else if (g_pending_reset) {
            g_pending_reset = false;
            g_square_only = m_square_only;
            koi_core_set_aspect(g_square_only ? 1.f : g_layout.aspect);
            koi_core_set_margin(0.f, 0.f);
            koi_core_init(g_seed);
            g_last_ns = g_clock.nsecsElapsed();
        }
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
        if (!m_gpu) {
            m_gpu = new KoiGpu;
            m_gpu->fn = QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_3_Core>(ctx);
            if (!m_gpu->fn) {
                qWarning("koi: OpenGL 3.3 core functions unavailable");
                return;
            }
            m_gpu->fn->initializeOpenGLFunctions();
            GLF = m_gpu->fn;
            m_gpu->init(m_seed);
        }
        GLF = m_gpu->fn;
        m_gpu->out_fbo = framebufferObject()->handle();
        KoiFrame frame;
        {
            QMutexLocker lock(&g_lock);
            frame = koi_core_frame();
            m_gpu->render(m_layout, m_screen_rect, framebufferObject()->size(), frame,
                          m_max_grid, m_square_only, m_square_size, m_square_background);
        }
    }

private:
    KoiGpu *m_gpu = nullptr;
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
    if (!v)
        cursorLeave();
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
bool KoiWallpaperItem::eventFilter(QObject *watched, QEvent *event) {
    if (watched != m_window)
        return QQuickFramebufferObject::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::HoverMove:
    case QEvent::MouseMove: {
        if (!m_cursorEnabled)
            break;
        QPointF pos;
        if (event->type() == QEvent::HoverMove)
            pos = static_cast<QHoverEvent *>(event)->position();
        else
            pos = static_cast<QMouseEvent *>(event)->position();
        cursorMove(pos.x(), pos.y());
        break;
    }
    case QEvent::HoverLeave:
    case QEvent::Leave:
        cursorLeave();
        break;
    default:
        break;
    }
    return QQuickFramebufferObject::eventFilter(watched, event);
}
void KoiWallpaperItem::cursorMove(qreal x, qreal y) {
    if (!m_cursorEnabled)
        return;
    refreshScreen();
    QMutexLocker lock(&g_lock);
    QPointF global = m_screenRect.topLeft() + QPointF(x, y);
    float px, py;
    bool inside;
    if (m_squareOnly) {
        const int side = qMin(m_squareSize, qMin(m_screenRect.width(), m_screenRect.height()));
        const float left = m_screenRect.x() + (m_screenRect.width() - side) * .5f;
        const float top = m_screenRect.y() + (m_screenRect.height() - side) * .5f;
        px = (float)(global.x() - left) / side;
        py = (float)(global.y() - top) / side;
        inside = px >= 0.f && px <= 1.f && py >= 0.f && py <= 1.f;
    } else {
        float xmin = .5f - .5f * g_layout.aspect, xmax = .5f + .5f * g_layout.aspect;
        px = xmin + (float)(global.x() - g_layout.x) / (float)g_layout.h;
        py = (float)(global.y() - g_layout.y) / (float)g_layout.h;
        inside = px >= xmin && px <= xmax && py >= 0.f && py <= 1.f;
    }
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
