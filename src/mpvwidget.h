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
    // tile: multi-focus grid cell. Cheap decode profile (1 thread,
    // small demuxer, optional non-ref frame skip) -- parallelism
    // comes from many tiles, not threads inside each.
    explicit MpvWidget(QWidget *parent = nullptr, bool tile = false,
                       int decodeMode = 1); // 1 fast, 2 balanced, 3 full
    ~MpvWidget() override;
    void playFile(const QString &path, QSize hint = QSize());
    // Learned video dims per path: hwdec gate needs dims BEFORE load.
    static QString libmpvPath(); // dlopened libmpv actually in use
    static QSize knownDims(const QString &path);
    static void rememberDims(const QString &path, QSize d);
    // SW render target: unrotated dims, capped, even (chroma-subsampled
    // scaler crop rects round up past odd targets -> mp_image_crop assert).
    static QSize renderSizeFor(QSize widget, int rot90,
                               QSize video = QSize(),
                               int maxEdge = 1280) {
        QSize s = (rot90 % 2) ? QSize(widget.height(), widget.width())
                              : widget;
        // Fit the video aspect inside the widget: rendering the full
        // widget rect baked letterbox bars in, then paint cropped and
        // scaled a second time. Aspect-fit = one scale, fewer pixels.
        if (!video.isEmpty())
            s = video.scaled(s, Qt::KeepAspectRatio);
        if (qMax(s.width(), s.height()) > maxEdge)
            s = s.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio);
        return QSize(qMax(2, s.width() & ~1), qMax(2, s.height() & ~1));
    }
    // R9/UVD VAAPI coded-size window; outside it hw setup fails.
    static bool hwSizeOk(int w, int h) {
        return w >= 64 && w <= 2048 && h >= 64 && h <= 1152;
    }
    QSize videoSize() const { return QSize(m_vw, m_vh); }
    bool hasFrame() const { return m_frameReady && !m_frame.isNull(); }
    QImage currentFrame() const { return m_frame.copy(); }
    void stop();
    void clearFrame() { m_frame = QImage(); m_frameReady = false; update(); }
    void seekRelative(double seconds);
    void seekFraction(double frac); // 0..1
    void setSpeed(double speed);
    // Tile render budget: cap frame rate (staggered by phase so
    // tiles don't all render on the same tick) and long edge.
    void setTileRenderCap(int fps, int maxEdge, int phaseMs) {
        m_tileFps = fps; m_renderCapEdge = qMax(64, maxEdge);
        if (m_nextRenderMs == 0 && phaseMs > 0)
            m_nextRenderMs = phaseMs; // relative, see renderFrame
    }
    void togglePause();
    void setPaused(bool paused);
    // keepAudio: load the track even while muted (audio files:
    // aid=no meant nothing played at all).
    void setMuted(bool muted, bool keepAudio = false);
    bool muted() const { return m_muted; }
    double position() const { return m_pos; }
    double duration() const { return m_dur; }
    QString mediaInfo() const { return m_mediaInfo; } // codec/format/fps/bitrate, cached
    bool paused() const { return m_paused; }
    void setZoomPan(double zoom, QPoint pan) { m_zoom = zoom; m_pan = pan; update(); }
    void setTransform(bool flipH, bool flipV, int rot90, bool invert) {
        m_flipH = flipH; m_flipV = flipV; m_rot = rot90; m_invert = invert;
        update();
    }
signals:
    void positionChanged(double pos, double dur);
    void videoSizeChanged(int w, int h);
    void playbackFailed(); // decode error after software retry
    void frameReady(); // first frame of current file rendered
    void mediaInfoChanged();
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
    QString m_mediaInfo;
    bool m_hwFallbackTried = false;
    bool m_hwdecOn = false;
    bool m_frameReady = false;
    bool m_flipH = false, m_flipV = false, m_invert = false;
    int m_rot = 0;
    double m_zoom = 1.0;
    QPoint m_pan;
    std::atomic<bool> m_renderQueued{false};
    bool m_tile = false;
    int m_tileFps = 0;
    int m_renderCapEdge = 1280;
    qint64 m_nextRenderMs = 0;
    // PHOTON_DEBUG frame stats: render+paint cost vs frame interval.
    qint64 m_statLastNs = 0, m_statRenderNs = 0, m_statPaintNs = 0;
    qint64 m_statIntervalNs = 0, m_statMaxIntervalNs = 0;
    int m_statFrames = 0;
};
