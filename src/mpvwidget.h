#pragma once
#include <QOpenGLWidget>
#include <QString>
struct mpv_handle;
struct mpv_render_context;

// Minimal libmpv render-API widget: hardware decode when available,
// no audio track by default (cheaper, exact seeks), precise scrubbing.
class MpvWidget : public QOpenGLWidget {
    Q_OBJECT
public:
    explicit MpvWidget(QWidget *parent = nullptr);
    ~MpvWidget() override;
    void playFile(const QString &path);
    void stop();
    void seekRelative(double seconds);
    void seekFraction(double frac); // 0..1
    void togglePause();
    void setMuted(bool muted);
    bool muted() const { return m_muted; }
    double position() const { return m_pos; }
    double duration() const { return m_dur; }
    bool paused() const { return m_paused; }
signals:
    void positionChanged(double pos, double dur);
    void videoSizeChanged(int w, int h);
protected:
    void initializeGL() override;
    void paintGL() override;
private:
    static void onMpvEvents(void *ctx);
    static void onMpvUpdate(void *ctx);
    void handleEvents();
    mpv_handle *m_mpv = nullptr;
    mpv_render_context *m_render = nullptr;
    double m_pos = 0, m_dur = 0;
    bool m_paused = false;
    bool m_muted = true;
    int m_vw = 0, m_vh = 0;
};
