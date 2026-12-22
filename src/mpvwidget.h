#pragma once
#include <QWidget>
#include <QImage>
#include <QString>
#include <atomic>
struct mpv_handle;
struct mpv_render_context;

// libmpv software-render widget: frames rendered into a QImage and painted.
// No OpenGL context games (the GL render path stalled on real hardware and
// under Xvfb: loadfile never completed). At preview sizes the CPU cost is
// small, and vaapi-copy already puts decoded frames in system memory.
class MpvWidget : public QWidget {
    Q_OBJECT
public:
    explicit MpvWidget(QWidget *parent = nullptr);
    ~MpvWidget() override;
    void playFile(const QString &path);
    void stop();
    void seekRelative(double seconds);
    void seekFraction(double frac); // 0..1
    void setSpeed(double speed);
    void togglePause();
    void setMuted(bool muted);
    bool muted() const { return m_muted; }
    double position() const { return m_pos; }
    double duration() const { return m_dur; }
    bool paused() const { return m_paused; }
    void setZoomPan(double zoom, QPoint pan) { m_zoom = zoom; m_pan = pan; update(); }
    void setTransform(bool flipH, bool flipV, int rot90, bool invert) {
        m_flipH = flipH; m_flipV = flipV; m_rot = rot90; m_invert = invert;
        update();
    }
signals:
    void positionChanged(double pos, double dur);
    void videoSizeChanged(int w, int h);
protected:
    void paintEvent(QPaintEvent *) override;
private:
    static void onMpvEvents(void *ctx);
    static void onMpvUpdate(void *ctx);
    void handleEvents();
    void renderFrame();
    mpv_handle *m_mpv = nullptr;
    mpv_render_context *m_render = nullptr;
    QImage m_frame;
    double m_pos = 0, m_dur = 0;
    bool m_paused = false;
    bool m_muted = true;
    int m_vw = 0, m_vh = 0;
    QString m_currentPath;
    bool m_hwFallbackTried = false;
    bool m_flipH = false, m_flipV = false, m_invert = false;
    int m_rot = 0;
    double m_zoom = 1.0;
    QPoint m_pan;
    std::atomic<bool> m_renderQueued{false};
};
