#include "mpvwidget.h"
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <QMetaObject>
#include <QOpenGLContext>
#include <cstring>

static void *getProcAddress(void *, const char *name) {
    // QOpenGLContext::getProcAddress via current context
    auto *ctx = QOpenGLContext::currentContext();
    if (!ctx) return nullptr;
    return reinterpret_cast<void *>(ctx->getProcAddress(QByteArray(name)));
}

MpvWidget::MpvWidget(QWidget *parent) : QOpenGLWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    m_mpv = mpv_create();
    if (!m_mpv) return;
    mpv_set_option_string(m_mpv, "vo", "libmpv");
    mpv_set_option_string(m_mpv, "hwdec", "auto-safe");
    mpv_set_option_string(m_mpv, "aid", "no");          // audio-less hover: exact seeks, no sync cost
    mpv_set_option_string(m_mpv, "mute", "yes");
    mpv_set_option_string(m_mpv, "loop-file", "inf");
    mpv_set_option_string(m_mpv, "keep-open", "yes");
    mpv_set_option_string(m_mpv, "cache", "yes");
    mpv_set_option_string(m_mpv, "demuxer-max-bytes", "64MiB");
    mpv_set_option_string(m_mpv, "vd-lavc-threads", "4");
    mpv_set_option_string(m_mpv, "osd-level", "0");
    mpv_set_option_string(m_mpv, "input-default-bindings", "no");
    mpv_set_option_string(m_mpv, "config", "no");
    if (mpv_initialize(m_mpv) < 0) { mpv_destroy(m_mpv); m_mpv = nullptr; return; }
    mpv_observe_property(m_mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 0, "dwidth", MPV_FORMAT_INT64);
    mpv_observe_property(m_mpv, 0, "dheight", MPV_FORMAT_INT64);
    mpv_set_wakeup_callback(m_mpv, &MpvWidget::onMpvEvents, this);
}

MpvWidget::~MpvWidget() {
    if (m_render) {
        makeCurrent();
        mpv_render_context_free(m_render);
        doneCurrent();
    }
    if (m_mpv) mpv_terminate_destroy(m_mpv);
}

void MpvWidget::onMpvEvents(void *ctx) {
    auto *self = static_cast<MpvWidget *>(ctx);
    QMetaObject::invokeMethod(self, [self] { self->handleEvents(); }, Qt::QueuedConnection);
}
void MpvWidget::onMpvUpdate(void *ctx) {
    auto *self = static_cast<MpvWidget *>(ctx);
    QMetaObject::invokeMethod(self, [self] { self->update(); }, Qt::QueuedConnection);
}

void MpvWidget::handleEvents() {
    if (!m_mpv) return;
    while (true) {
        mpv_event *ev = mpv_wait_event(m_mpv, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE) break;
        if (ev->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto *prop = static_cast<mpv_event_property *>(ev->data);
            if (!prop->data) continue;
            if (!strcmp(prop->name, "time-pos")) m_pos = *static_cast<double *>(prop->data);
            else if (!strcmp(prop->name, "duration")) m_dur = *static_cast<double *>(prop->data);
            else if (!strcmp(prop->name, "pause")) m_paused = *static_cast<int *>(prop->data) != 0;
            else if (!strcmp(prop->name, "dwidth")) { m_vw = int(*static_cast<int64_t *>(prop->data)); emit videoSizeChanged(m_vw, m_vh); }
            else if (!strcmp(prop->name, "dheight")) { m_vh = int(*static_cast<int64_t *>(prop->data)); emit videoSizeChanged(m_vw, m_vh); }
            emit positionChanged(m_pos, m_dur);
        }
    }
}

void MpvWidget::initializeGL() {
    if (!m_mpv || m_render) return;
    mpv_opengl_init_params glInit{getProcAddress, nullptr};
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInit},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    if (mpv_render_context_create(&m_render, m_mpv, params) < 0) { m_render = nullptr; return; }
    mpv_render_context_set_update_callback(m_render, &MpvWidget::onMpvUpdate, this);
}

void MpvWidget::paintGL() {
    if (!m_render) { glClearColor(0.05f, 0.05f, 0.07f, 1); glClear(GL_COLOR_BUFFER_BIT); return; }
    int fbo = int(defaultFramebufferObject());
    mpv_opengl_fbo fboParam{fbo, width() * int(devicePixelRatio()), height() * int(devicePixelRatio()), 0};
    int flip = 1;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_OPENGL_FBO, &fboParam},
        {MPV_RENDER_PARAM_FLIP_Y, &flip},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    mpv_render_context_render(m_render, params);
}

void MpvWidget::playFile(const QString &path) {
    if (!m_mpv) return;
    m_pos = 0; m_dur = 0; m_paused = false;
    QByteArray p = path.toUtf8();
    const char *args[] = {"loadfile", p.constData(), nullptr};
    mpv_command_async(m_mpv, 0, args);
    const char *play[] = {"set", "pause", "no", nullptr};
    mpv_command_async(m_mpv, 0, play);
}
void MpvWidget::stop() {
    if (!m_mpv) return;
    const char *args[] = {"stop", nullptr};
    mpv_command_async(m_mpv, 0, args);
}
void MpvWidget::seekRelative(double s) {
    if (!m_mpv) return;
    QByteArray v = QByteArray::number(s);
    const char *args[] = {"seek", v.constData(), "relative+exact", nullptr};
    mpv_command_async(m_mpv, 0, args);
}
void MpvWidget::seekFraction(double frac) {
    if (!m_mpv || m_dur <= 0) return;
    QByteArray v = QByteArray::number(frac * 100.0);
    const char *args[] = {"seek", v.constData(), "absolute-percent+exact", nullptr};
    mpv_command_async(m_mpv, 0, args);
}
void MpvWidget::togglePause() {
    if (!m_mpv) return;
    const char *args[] = {"cycle", "pause", nullptr};
    mpv_command_async(m_mpv, 0, args);
}
void MpvWidget::setMuted(bool muted) {
    m_muted = muted;
    if (!m_mpv) return;
    // Unmuting needs an audio track selected; aid=no removed it entirely.
    mpv_set_property_string(m_mpv, "aid", muted ? "no" : "auto");
    mpv_set_property_string(m_mpv, "mute", muted ? "yes" : "no");
}
#include "mpvwidget.moc"
