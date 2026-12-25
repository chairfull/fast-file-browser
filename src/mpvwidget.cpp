#include "mpvwidget.h"
#include <mpv/client.h>
#include <mpv/render.h>
#include <QMetaObject>
#include <QPainter>
#include <QtGlobal>
#include <cstring>
#include <QSettings>
#include <cstdio>
#include <QHash>

MpvWidget::MpvWidget(QWidget *parent) : QWidget(parent) {
    // Not opaque: paint leaves the letterbox area unpainted so the focus
    // backdrop (or grid, in hover) shows there instead of black bars.
    m_mpv = mpv_create();
    if (!m_mpv) return;
    mpv_set_option_string(m_mpv, "vo", "libmpv");
    // vaapi-copy: hardware decode on AMD/Intel, frames in system memory.
    // Direct VAAPI->GL interop on old AMD (R9/UVD) is a black-frame source.
    mpv_set_option_string(m_mpv, "hwdec",
                          qEnvironmentVariable("PHOTON_HWDEC",
            QSettings("photon", "photon").value("hwdec", false).toBool()
                ? QString("vaapi-copy") : QString("no")).toUtf8().constData());
    // Only codecs the R9-era UVD actually decodes; VP9/AV1 go straight to
    // software instead of failing VAAPI setup first.
    mpv_set_option_string(m_mpv, "hwdec-codecs", "h264,mpeg2video,vc1");
    mpv_set_option_string(m_mpv, "aid", "no"); // audio-less hover: exact seeks
    mpv_set_option_string(m_mpv, "mute", "yes");
    mpv_set_option_string(m_mpv, "loop-file", "inf");
    mpv_set_option_string(m_mpv, "keep-open", "yes");
    mpv_set_option_string(m_mpv, "osd-level", "0");
    // Choppy on 2GHz CPU: drop frames rather than queue them, cheap
    // bilinear scaling (SW render scales on GUI thread), no dither.
    // Memory/thread caps: split view already duplicates entries/
    // thumbs per pane; uncapped decoder threads (all cores) + default
    // demuxer cache (~150MB) on top made big videos die in split
    // while playing fine unsplit. 2 decode threads, 32MB cache.
    mpv_set_option_string(m_mpv, "vd-lavc-threads", "2");
    mpv_set_option_string(m_mpv, "demuxer-max-bytes", "33554432");
    mpv_set_option_string(m_mpv, "demuxer-max-back-bytes", "8388608");
    mpv_set_option_string(m_mpv, "framedrop", "vo");
    mpv_set_option_string(m_mpv, "scale", "bilinear");
    mpv_set_option_string(m_mpv, "cscale", "bilinear");
    mpv_set_option_string(m_mpv, "dscale", "bilinear");
    mpv_set_option_string(m_mpv, "dither", "no");
    mpv_set_option_string(m_mpv, "correct-downscaling", "no");
    mpv_set_option_string(m_mpv, "input-default-bindings", "no");
    mpv_set_option_string(m_mpv, "config", "no");
    if (mpv_initialize(m_mpv) < 0) { mpv_destroy(m_mpv); m_mpv = nullptr; return; }
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_SW)},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    if (mpv_render_context_create(&m_render, m_mpv, params) < 0) {
        fprintf(stderr, "[mpv] render context create failed\n");
        m_render = nullptr;
        return;
    }
    mpv_render_context_set_update_callback(m_render, &MpvWidget::onMpvUpdate, this);
    mpv_observe_property(m_mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 0, "dwidth", MPV_FORMAT_INT64);
    mpv_observe_property(m_mpv, 0, "dheight", MPV_FORMAT_INT64);
    mpv_request_log_messages(m_mpv, "warn");
    mpv_set_wakeup_callback(m_mpv, &MpvWidget::onMpvEvents, this);
}

static QHash<QString, QSize> &dimsCache() {
    static QHash<QString, QSize> c; return c;
}
QSize MpvWidget::knownDims(const QString &path) { return dimsCache().value(path); }
void MpvWidget::rememberDims(const QString &path, QSize d) {
    if (d.isEmpty()) return;
    if (dimsCache().size() > 4096) dimsCache().clear();
    dimsCache()[path] = d;
}

MpvWidget::~MpvWidget() {
    if (m_render) mpv_render_context_free(m_render);
    if (m_mpv) mpv_terminate_destroy(m_mpv);
}

void MpvWidget::onMpvEvents(void *ctx) {
    auto *self = static_cast<MpvWidget *>(ctx);
    QMetaObject::invokeMethod(self, [self] { self->handleEvents(); }, Qt::QueuedConnection);
}
void MpvWidget::onMpvUpdate(void *ctx) {
    auto *self = static_cast<MpvWidget *>(ctx);
    // Coalesce: one queued render max. Uncoalesced, a busy GUI thread
    // accumulated stale frame renders and replayed them late (choppy).
    if (self->m_renderQueued.exchange(true)) return;
    QMetaObject::invokeMethod(self, [self] {
        self->m_renderQueued = false;
        self->renderFrame();
    }, Qt::QueuedConnection);
}

void MpvWidget::renderFrame() {
    if (!m_render || width() <= 0 || height() <= 0) return;
    if (!(mpv_render_context_update(m_render) & MPV_RENDER_UPDATE_FRAME)) return;
    // Render at unrotated dims; paint rotates. Rendering into the swapped
    // widget size would warp the aspect ratio. Capped at 1280 long edge
    // (mpv scales into this buffer on the GUI thread) and even-sized:
    // odd targets made mpv's scaler crop round past the frame
    // (mp_image_crop assert, 2026-12-24 hover crash).
    QSize renderSize = renderSizeFor(size(), m_rot);
    if (m_frame.size() != renderSize)
        m_frame = QImage(renderSize, QImage::Format_RGB32);
    int dims[2] = {renderSize.width(), renderSize.height()};
    size_t stride = size_t(m_frame.bytesPerLine());
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_SW_SIZE, dims},
        {MPV_RENDER_PARAM_SW_FORMAT, const_cast<char *>("bgr0")},
        {MPV_RENDER_PARAM_SW_STRIDE, &stride},
        {MPV_RENDER_PARAM_SW_POINTER, m_frame.bits()},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    mpv_render_context_render(m_render, params);
    if (!m_frameReady) { m_frameReady = true; emit frameReady(); }
    update();
}

void MpvWidget::paintEvent(QPaintEvent *) {
    QPainter p(this);
    // transparent: backdrop shows through
    if (m_frame.isNull()) return;
    QImage img = m_frame;
    if (m_invert) { img = img.copy(); img.invertPixels(); }
    p.translate(width() / 2.0 + m_pan.x(), height() / 2.0 + m_pan.y());
    p.scale(m_zoom, m_zoom);
    p.rotate(m_rot * 90);
    p.scale(m_flipH ? -1 : 1, m_flipV ? -1 : 1);
    // Frame is rendered at widget size; when rotated 90/270 the widget was
    // resized swapped, so draw into the swapped rect.
    QSize ds = (m_rot % 2) ? QSize(height(), width()) : size();
    // mpv bakes letterbox bars into the frame when widget and video aspects
    // differ. Crop just the bars out of the source and fit the real picture
    // inside the widget: no black bars, and no panscan crop of the picture
    // itself (a 9:16 video in a 16:9 window would lose ~68% of its height).
    QRectF src(0, 0, img.width(), img.height());
    QSizeF dest = ds;
    if (m_vw > 0 && m_vh > 0) {
        double va = double(m_vw) / m_vh;
        if (double(img.width()) / img.height() > va) {
            double w = img.height() * va;
            src = QRectF((img.width() - w) / 2, 0, w, img.height());
        } else {
            double h = img.width() / va;
            src = QRectF(0, (img.height() - h) / 2, img.width(), h);
        }
        if (double(ds.width()) / ds.height() > va)
            dest = QSizeF(ds.height() * va, ds.height());
        else
            dest = QSizeF(ds.width(), ds.width() / va);
    }
    p.drawImage(QRectF(-dest.width() / 2, -dest.height() / 2,
                       dest.width(), dest.height()), img, src);
}

void MpvWidget::handleEvents() {
    if (!m_mpv) return;
    while (true) {
        mpv_event *ev = mpv_wait_event(m_mpv, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE) break;
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
            fprintf(stderr, "[mpv] event %s\n", mpv_event_name(ev->event_id));
        if (ev->event_id == MPV_EVENT_LOG_MESSAGE) {
            auto *msg = static_cast<mpv_event_log_message *>(ev->data);
            fprintf(stderr, "[mpv/%s] %s", msg->prefix, msg->text);
        } else if (ev->event_id == MPV_EVENT_FILE_LOADED) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG")) fprintf(stderr, "[mpv] file loaded\n");
        } else if (ev->event_id == MPV_EVENT_END_FILE) {
            auto *end = static_cast<mpv_event_end_file *>(ev->data);
            if (end->reason == MPV_END_FILE_REASON_ERROR) {
                fprintf(stderr, "[mpv] playback error: %s\n", mpv_error_string(end->error));
                if (m_hwdecOn && !m_hwFallbackTried && !m_currentPath.isEmpty() &&
                    end->error != MPV_ERROR_UNKNOWN_FORMAT) {
                    // Retry same file software once. No async "stop"
                    // first: it raced the reload and killed playback.
                    m_hwFallbackTried = true;
                    m_hwdecOn = false;
                    fprintf(stderr, "[mpv] retrying with software decode\n");
                    mpv_set_property_string(m_mpv, "hwdec", "no");
                    playFile(m_currentPath);
                } else if (!m_currentPath.isEmpty()) {
                    emit playbackFailed(); // preview shows poster, stays up
                }
            }
        } else if (ev->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto *prop = static_cast<mpv_event_property *>(ev->data);
            if (!prop->data) continue;
            if (!strcmp(prop->name, "time-pos")) m_pos = *static_cast<double *>(prop->data);
            else if (!strcmp(prop->name, "duration")) m_dur = *static_cast<double *>(prop->data);
            else if (!strcmp(prop->name, "pause")) m_paused = *static_cast<int *>(prop->data) != 0;
            else if (!strcmp(prop->name, "dwidth") ||
                     !strcmp(prop->name, "dheight")) {
                // Only emit a matched pair: dwidth/dheight arrive as
                // separate events, and emitting new-width x stale-height
                // (previous file, rapid hover) resized the preview to a
                // bogus aspect and fed mpv a mismatched render target.
                if (prop->name[1] == 'w')
                    m_vw = int(*static_cast<int64_t *>(prop->data));
                else
                    m_vh = int(*static_cast<int64_t *>(prop->data));
                if (m_vw > 0 && m_vh > 0) {
                    if (!m_currentPath.isEmpty())
                        rememberDims(m_currentPath, QSize(m_vw, m_vh));
                    emit videoSizeChanged(m_vw, m_vh);
                    // Outside the VAAPI size window hw setup fails;
                    // switch this file to software decode once, stopping
                    // the failed load before reloading (reloading over a
                    // half-initialised hw decoder aborted in mpv).
                    if (!hwSizeOk(m_vw, m_vh) && m_hwdecOn &&
                        !m_hwFallbackTried && !m_currentPath.isEmpty()) {
                        m_hwFallbackTried = true;
                        m_hwdecOn = false;
                        mpv_set_property_string(m_mpv, "hwdec", "no");
                        playFile(m_currentPath); // no stop: raced reload
                    }
                }
            }
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[mpv] pos=%.2f dur=%.2f %dx%d\n", m_pos, m_dur, m_vw, m_vh);
            emit positionChanged(m_pos, m_dur);
        }
    }
}

void MpvWidget::playFile(const QString &path, QSize hint) {
    if (!m_mpv) return;
    if (path != m_currentPath) {
        m_hwFallbackTried = false;
        QString hw = qEnvironmentVariable("PHOTON_HWDEC",
            QSettings("photon", "photon").value("hwdec", false).toBool()
                ? QString("vaapi-copy") : QString("no"));
        // VAAPI window 2048x1152: tall video (720x1280, 1088x1936)
        // failed hw setup mid-load and playback died. Gate BEFORE
        // load on probed/cached dims; unknown dims = software this
        // load (dims learned from mpv for next time).
        QSize d = hint.isEmpty() ? knownDims(path) : hint;
        if (hw != "no" && (d.isEmpty() || !hwSizeOk(d.width(), d.height()))) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[mpv] hwdec off: dims %dx%d\n",
                        qMax(0, d.width()), qMax(0, d.height()));
            hw = "no";
        }
        m_hwdecOn = hw != "no";
        mpv_set_property_string(m_mpv, "hwdec", hw.toUtf8().constData());
    }
    // Never carry the previous file's dimensions into this load.
    m_vw = 0; m_vh = 0;
    m_pos = 0; m_dur = 0; m_paused = false; m_currentPath = path;
    m_frame = QImage(); m_frameReady = false;
    QByteArray p = path.toUtf8();
    const char *args[] = {"loadfile", p.constData(), nullptr};
    int rc = mpv_command_async(m_mpv, 0, args);
    if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
        fprintf(stderr, "[mpv] loadfile %s rc=%d\n", qPrintable(path), rc);
    const char *play[] = {"set", "pause", "no", nullptr};
    mpv_command_async(m_mpv, 0, play);
}
void MpvWidget::stop() {
    m_currentPath.clear(); m_frame = QImage(); m_frameReady = false;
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
    mpv_set_property_string(m_mpv, "aid", muted ? "no" : "auto");
    mpv_set_property_string(m_mpv, "mute", muted ? "yes" : "no");
}

void MpvWidget::setSpeed(double speed) {
    if (m_mpv) mpv_set_property(m_mpv, "speed", MPV_FORMAT_DOUBLE, &speed);
}
