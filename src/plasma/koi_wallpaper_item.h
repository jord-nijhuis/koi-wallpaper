#pragma once
#include <QPointer>
#include <QQuickFramebufferObject>
#include <QRect>

class KoiWallpaperItem : public QQuickFramebufferObject {
    Q_OBJECT
    Q_PROPERTY(int grid READ grid WRITE setGrid NOTIFY gridChanged)
    Q_PROPERTY(int fps READ fps WRITE setFps NOTIFY fpsChanged)
    Q_PROPERTY(uint seed READ seed WRITE setSeed NOTIFY seedChanged)
    Q_PROPERTY(bool cursorEnabled READ cursorEnabled WRITE setCursorEnabled NOTIFY cursorEnabledChanged)
public:
    explicit KoiWallpaperItem(QQuickItem *parent = nullptr);
    Renderer *createRenderer() const override;

    int grid() const { return m_grid; }
    int fps() const { return m_fps; }
    uint seed() const { return m_seed; }
    bool cursorEnabled() const { return m_cursorEnabled; }
    void setGrid(int v);
    void setFps(int v);
    void setSeed(uint v);
    void setCursorEnabled(bool v);

    QRect screenRect() const;
    Q_INVOKABLE void cursorMove(qreal x, qreal y);
    Q_INVOKABLE void cursorLeave();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void refreshScreen();

Q_SIGNALS:
    void gridChanged();
    void fpsChanged();
    void seedChanged();
    void cursorEnabledChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void componentComplete() override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    int m_grid = 128;
    int m_fps = 30;
    uint m_seed = 0;
    bool m_cursorEnabled = true;
    QRect m_screenRect;
    QPointer<QQuickWindow> m_window;
};
