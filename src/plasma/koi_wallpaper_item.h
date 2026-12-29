#pragma once
#include <QColor>
#include <QElapsedTimer>
#include <QPointF>
#include <QPointer>
#include <QQuickFramebufferObject>
#include <QRect>

class KoiWallpaperItem : public QQuickFramebufferObject {
    Q_OBJECT
    Q_PROPERTY(int grid READ grid WRITE setGrid NOTIFY gridChanged)
    Q_PROPERTY(int fps READ fps WRITE setFps NOTIFY fpsChanged)
    Q_PROPERTY(uint seed READ seed WRITE setSeed NOTIFY seedChanged)
    Q_PROPERTY(bool cursorEnabled READ cursorEnabled WRITE setCursorEnabled NOTIFY cursorEnabledChanged)
    Q_PROPERTY(bool squareOnly READ squareOnly WRITE setSquareOnly NOTIFY squareOnlyChanged)
    Q_PROPERTY(int squareSize READ squareSize WRITE setSquareSize NOTIFY squareSizeChanged)
    Q_PROPERTY(QColor squareBackground READ squareBackground WRITE setSquareBackground NOTIFY squareBackgroundChanged)
public:
    explicit KoiWallpaperItem(QQuickItem *parent = nullptr);
    Renderer *createRenderer() const override;

    int grid() const { return m_grid; }
    int fps() const { return m_fps; }
    uint seed() const { return m_seed; }
    bool cursorEnabled() const { return m_cursorEnabled; }
    bool squareOnly() const { return m_squareOnly; }
    int squareSize() const { return m_squareSize; }
    QColor squareBackground() const { return m_squareBackground; }
    void setGrid(int v);
    void setFps(int v);
    void setSeed(uint v);
    void setCursorEnabled(bool v);
    void setSquareOnly(bool v);
    void setSquareSize(int v);
    void setSquareBackground(const QColor &v);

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
    void squareOnlyChanged();
    void squareSizeChanged();
    void squareBackgroundChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void componentComplete() override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    bool pondPoint(qreal x, qreal y, float *px, float *py) const;
    void feedAt(qreal x, qreal y);
    void cancelClick();
    bool backgroundPress() const;
    int m_grid = 128;
    int m_fps = 30;
    uint m_seed = 0;
    bool m_cursorEnabled = true;
    bool m_clickPending = false;
    bool m_clickChecked = false;
    bool m_clickAllowed = false;
    bool m_clickReleased = false;
    int m_clickSerial = 0;
    QPointF m_pressPos, m_releasePos;
    qreal m_releaseTravel = 0;
    qint64 m_releaseElapsed = 0;
    QElapsedTimer m_clickClock;
    bool m_squareOnly = false;
    int m_squareSize = 480;
    QColor m_squareBackground = Qt::black;
    QRect m_screenRect;
    QPointer<QQuickWindow> m_window;
};
