#include "mpvwidget.h"
#include <mpv/client.h>
#include <mpv/render.h>
#include <QMetaObject>
#include <QPainter>
#include <QElapsedTimer>
#include <QDateTime>
#include <QtGlobal>
#include <cstring>
#include <QSettings>
#include <cstdio>
#include <QHash>

#include <dlfcn.h>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
// dlopen libmpv: bundled Deckard-linked libmpv if present, else system.
// No link-time dependency, corrupt/absent bundle falls back cleanly.
struct MpvApi {
    decltype(&mpv_create) create; decltype(&mpv_destroy) destroy;
    decltype(&mpv_terminate_destroy) terminate_destroy;
    decltype(&mpv_initialize) initialize;
    decltype(&mpv_set_option_string) set_option_string;
    decltype(&mpv_set_property_string) set_property_string;
    decltype(&mpv_set_property) set_property;
    decltype(&mpv_get_property) get_property;
    decltype(&mpv_free) free;
    decltype(&mpv_command_async) command_async;
    decltype(&mpv_observe_property) observe_property;
    decltype(&mpv_request_log_messages) request_log_messages;
    decltype(&mpv_set_wakeup_callback) set_wakeup_callback;
    decltype(&mpv_wait_event) wait_event;
    decltype(&mpv_event_name) event_name;
    decltype(&mpv_error_string) error_string;
    decltype(&mpv_render_context_create) render_context_create;
    decltype(&mpv_render_context_free) render_context_free;
    decltype(&mpv_render_context_set_update_callback) render_context_set_update_callback;
    decltype(&mpv_render_context_update) render_context_update;
    decltype(&mpv_render_context_render) render_context_render;
};
static QString g_libmpvPath;
static const MpvApi *api() {
    static const MpvApi *a = []() -> const MpvApi* {
        QStringList cand;
        if (auto e=qEnvironmentVariable("PHOTON_LIBMPV"); !e.isEmpty()) cand<<e;
        cand << QCoreApplication::applicationDirPath()+"/deckard-ffmpeg/lib/libmpv.so"
             << QDir::homePath()+"/.local/share/photon/deckard-ffmpeg/lib/libmpv.so"
             << "libmpv.so.2" << "libmpv.so";
        for (const QString &c : cand) {
            if (c.contains('/') && !QFileInfo::exists(c)) continue;
            void *h = dlopen(c.toUtf8().constData(), RTLD_NOW|RTLD_LOCAL);
            if (!h) { if (qEnvironmentVariableIsSet("PHOTON_DEBUG")) fprintf(stderr,"[mpv] dlopen %s failed: %s\n",qPrintable(c),dlerror()); continue; }
            auto *api = new MpvApi();
            bool ok=true;
            auto sym=[&](const char*n,auto &fn){ fn=reinterpret_cast<std::decay_t<decltype(fn)>>(dlsym(h,n)); if(!fn) ok=false; };
            sym("mpv_create",api->create); sym("mpv_destroy",api->destroy);
            sym("mpv_terminate_destroy",api->terminate_destroy);
            sym("mpv_initialize",api->initialize);
            sym("mpv_set_option_string",api->set_option_string);
            sym("mpv_set_property_string",api->set_property_string);
            sym("mpv_set_property",api->set_property);
            sym("mpv_get_property",api->get_property);
            sym("mpv_free",api->free);
            sym("mpv_command_async",api->command_async);
            sym("mpv_observe_property",api->observe_property);
            sym("mpv_request_log_messages",api->request_log_messages);
            sym("mpv_set_wakeup_callback",api->set_wakeup_callback);
            sym("mpv_wait_event",api->wait_event);
            sym("mpv_event_name",api->event_name);
            sym("mpv_error_string",api->error_string);
            sym("mpv_render_context_create",api->render_context_create);
            sym("mpv_render_context_free",api->render_context_free);
            sym("mpv_render_context_set_update_callback",api->render_context_set_update_callback);
            sym("mpv_render_context_update",api->render_context_update);
            sym("mpv_render_context_render",api->render_context_render);
            if (!ok) { delete api; dlclose(h); continue; }
            g_libmpvPath=c;
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG")) fprintf(stderr,"[mpv] libmpv -> %s\n",qPrintable(c));
            return api;
        }
        return nullptr;
    }();
    return a;
}
QString MpvWidget::libmpvPath() { api(); return g_libmpvPath; }
static QHash<QString, QString> &mediaInfoCache() {
    static QHash<QString, QString> c; return c;
}

MpvWidget::MpvWidget(QWidget *parent, bool tile, int decodeMode)
    : QWidget(parent), m_tile(tile) {
    // Not opaque: paint leaves the letterbox area unpainted so the focus
    // backdrop (or grid, in hover) shows there instead of black bars.
    if (!api()) return;
    m_mpv = api()->create();
    if (!m_mpv) return;
    api()->set_option_string(m_mpv, "vo", "libmpv");
    // vaapi-copy: hardware decode on AMD/Intel, frames in system memory.
    // Direct VAAPI->GL interop on old AMD (R9/UVD) is a black-frame source.
    api()->set_option_string(m_mpv, "hwdec",
                          qEnvironmentVariable("PHOTON_HWDEC",
            QSettings("photon", "photon").value("hwdec", false).toBool()
                ? QString("vaapi-copy") : QString("no")).toUtf8().constData());
    // Only codecs the R9-era UVD actually decodes; VP9/AV1 go straight to
    // software instead of failing VAAPI setup first.
    api()->set_option_string(m_mpv, "hwdec-codecs", "h264,mpeg2video,vc1");
    api()->set_option_string(m_mpv, "aid", "no"); // audio-less hover: exact seeks
    api()->set_option_string(m_mpv, "mute", "yes");
    api()->set_option_string(m_mpv, "loop-file", "inf");
    api()->set_option_string(m_mpv, "keep-open", "yes");
    api()->set_option_string(m_mpv, "osd-level", "0");
    // Choppy on 2GHz CPU: drop frames rather than queue them, cheap
    // bilinear scaling (SW render scales on GUI thread), no dither.
    // Memory/thread caps: split view already duplicates entries/
    // thumbs per pane; uncapped decoder threads (all cores) + default
    // demuxer cache (~150MB) on top made big videos die in split
    // while playing fine unsplit. 4 decode threads (2 starved 1080p+
    // software decode on the 6-core FX-6300; browser uses HW decode),
    // 32MB cache.
    api()->set_option_string(m_mpv, "vd-lavc-threads", "4");
    api()->set_option_string(m_mpv, "demuxer-max-bytes", "16777216");
    api()->set_option_string(m_mpv, "demuxer-max-back-bytes", "4194304");
    api()->set_option_string(m_mpv, "framedrop", "vo");
    api()->set_option_string(m_mpv, "scale", "bilinear");
    api()->set_option_string(m_mpv, "cscale", "bilinear");
    api()->set_option_string(m_mpv, "dscale", "bilinear");
    api()->set_option_string(m_mpv, "dither", "no");
    api()->set_option_string(m_mpv, "correct-downscaling", "no");
    if (tile) {
        // Measured (720p24 h264, Deckard libavcodec): threads 4
        // vs 1 = same total CPU, so 4N threads only oversubscribe.
        // skiploopfilter -17% CPU, skipframe=nonref -45% (drops
        // B-frames nothing references; motion stays, at tile size
        // the deblock loss is invisible). fps/res caps alone save
        // ~nothing: decode dominates, they only cut GUI render.
        api()->set_option_string(m_mpv, "vd-lavc-threads", "1");
        api()->set_option_string(m_mpv, "demuxer-max-bytes", "8388608");
        api()->set_option_string(m_mpv, "demuxer-max-back-bytes", "2097152");
        api()->set_option_string(m_mpv, "framedrop", "decoder+vo");
        if (decodeMode < 3)
            api()->set_option_string(m_mpv, "vd-lavc-skiploopfilter", "all");
        if (decodeMode == 1) {
            api()->set_option_string(m_mpv, "vd-lavc-fast", "yes");
            api()->set_option_string(m_mpv, "vd-lavc-skipframe", "nonref");
        }
    }
    api()->set_option_string(m_mpv, "input-default-bindings", "no");
    api()->set_option_string(m_mpv, "config", "no");
    // Debug: PHOTON_MPV_OPTS="k=v,k2=v2" overrides for A/B tests.
    for (const QString &kv :
         qEnvironmentVariable("PHOTON_MPV_OPTS").split(',', Qt::SkipEmptyParts)) {
        int eq = kv.indexOf('=');
        if (eq > 0)
            api()->set_option_string(m_mpv, kv.left(eq).toUtf8().constData(),
                                     kv.mid(eq + 1).toUtf8().constData());
    }
    if (api()->initialize(m_mpv) < 0) { api()->destroy(m_mpv); m_mpv = nullptr; return; }
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_SW)},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    if (api()->render_context_create(&m_render, m_mpv, params) < 0) {
        fprintf(stderr, "[mpv] render context create failed\n");
        m_render = nullptr;
        return;
    }
    api()->render_context_set_update_callback(m_render, &MpvWidget::onMpvUpdate, this);
    api()->observe_property(m_mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    api()->observe_property(m_mpv, 0, "duration", MPV_FORMAT_DOUBLE);
    api()->observe_property(m_mpv, 0, "pause", MPV_FORMAT_FLAG);
    api()->observe_property(m_mpv, 0, "dwidth", MPV_FORMAT_INT64);
    api()->observe_property(m_mpv, 0, "dheight", MPV_FORMAT_INT64);
    api()->request_log_messages(m_mpv, "warn");
    api()->set_wakeup_callback(m_mpv, &MpvWidget::onMpvEvents, this);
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
    if (m_render) api()->render_context_free(m_render);
    if (m_mpv) api()->terminate_destroy(m_mpv);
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
    if (m_tile && m_tileFps > 0 && m_frameReady && !m_paused) {
        // Skip this frame; the next update callback brings a
        // newer one. Paused/first frames always render.
        qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (m_nextRenderMs < 1000000) // phase offset, first cap
            m_nextRenderMs = now + m_nextRenderMs;
        if (now < m_nextRenderMs) return;
        m_nextRenderMs = now + 850 / m_tileFps; // slack: cap==source fps must not halve
    }
    if (!(api()->render_context_update(m_render) & MPV_RENDER_UPDATE_FRAME)) return;
    // Render at unrotated dims; paint rotates. Rendering into the swapped
    // widget size would warp the aspect ratio. Capped at 1280 long edge
    // (mpv scales into this buffer on the GUI thread) and even-sized:
    // odd targets made mpv's scaler crop round past the frame
    // (mp_image_crop assert, 2026-12-24 hover crash).
    QSize renderSize = renderSizeFor(size(), m_rot, QSize(m_vw, m_vh),
                                     m_renderCapEdge);
    if (m_frame.size() != renderSize)
        // bgra/ARGB32, not bgr0/RGB32: bgr0 leaves alpha=0 and
        // RGB32 requires 0xFF there -- QGraphicsOpacityEffect
        // compositing then read frames as premultiplied-
        // transparent (high-contrast distortion when dimmed).
        m_frame = QImage(renderSize, QImage::Format_ARGB32);
    int dims[2] = {renderSize.width(), renderSize.height()};
    size_t stride = size_t(m_frame.bytesPerLine());
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_SW_SIZE, dims},
        {MPV_RENDER_PARAM_SW_FORMAT, const_cast<char *>("bgra")},
        {MPV_RENDER_PARAM_SW_STRIDE, &stride},
        {MPV_RENDER_PARAM_SW_POINTER, m_frame.bits()},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    QElapsedTimer rt; rt.start();
    api()->render_context_render(m_render, params);
    if (qEnvironmentVariableIsSet("PHOTON_MPV_STATS")) {
        qint64 now = rt.nsecsElapsed();
        m_statRenderNs += now;
        static QElapsedTimer clock = [] { QElapsedTimer t; t.start(); return t; }();
        qint64 t = clock.nsecsElapsed();
        if (m_statLastNs) {
            qint64 iv = t - m_statLastNs;
            m_statIntervalNs += iv;
            m_statMaxIntervalNs = qMax(m_statMaxIntervalNs, iv);
        }
        m_statLastNs = t;
        if (++m_statFrames >= 60) {
            fprintf(stderr,
                "[mpv] frames %d render %.2fms paint %.2fms interval "
                "avg %.2fms max %.2fms size %dx%d\n",
                m_statFrames,
                m_statRenderNs / 1e6 / m_statFrames,
                m_statPaintNs / 1e6 / m_statFrames,
                m_statIntervalNs / 1e6 / qMax(1, m_statFrames - 1),
                m_statMaxIntervalNs / 1e6,
                renderSize.width(), renderSize.height());
            m_statRenderNs = m_statPaintNs = m_statIntervalNs = 0;
            m_statMaxIntervalNs = 0; m_statFrames = 0;
        }
    }
    if (!m_frameReady) { m_frameReady = true; emit frameReady(); }
    update();
}

void MpvWidget::paintEvent(QPaintEvent *) {
    QElapsedTimer pt; pt.start();
    QPainter p(this);
    // transparent: backdrop shows through
    if (m_frame.isNull()) return;
    // No dims yet: painting would warp the frame to the widget
    // aspect for a frame or two. Paint nothing until dims land.
    if (m_vw <= 0 || m_vh <= 0) return;
    QImage img = m_frame;
    if (m_invert) { img = img.copy(); img.invertPixels(); }
    // Fast path (normal playback): no transform stack, plain blit.
    if (m_zoom == 1.0 && m_rot == 0 && !m_flipH && !m_flipV &&
        m_pan.isNull() && m_vw > 0 && m_vh > 0) {
        double va = double(m_vw) / m_vh;
        QSizeF dest = double(width()) / height() > va
            ? QSizeF(height() * va, height())
            : QSizeF(width(), width() / va);
        QRectF src(0, 0, img.width(), img.height());
        if (double(img.width()) / img.height() > va) {
            double w = img.height() * va;
            src = QRectF((img.width() - w) / 2, 0, w, img.height());
        } else if (double(img.width()) / img.height() < va) {
            double h = img.width() / va;
            src = QRectF(0, (img.height() - h) / 2, img.width(), h);
        }
        if (img.width() < dest.width())
            p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(QRectF((width() - dest.width()) / 2,
                           (height() - dest.height()) / 2,
                           dest.width(), dest.height()), img, src);
        if (qEnvironmentVariableIsSet("PHOTON_MPV_STATS"))
            m_statPaintNs += pt.nsecsElapsed();
        return;
    }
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
    if (qEnvironmentVariableIsSet("PHOTON_MPV_STATS"))
        m_statPaintNs += pt.nsecsElapsed();
}

void MpvWidget::handleEvents() {
    if (!m_mpv) return;
    while (true) {
        mpv_event *ev = api()->wait_event(m_mpv, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE) break;
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
            fprintf(stderr, "[mpv] event %s\n", api()->event_name(ev->event_id));
        if (ev->event_id == MPV_EVENT_LOG_MESSAGE) {
            auto *msg = static_cast<mpv_event_log_message *>(ev->data);
            fprintf(stderr, "[mpv/%s] %s", msg->prefix, msg->text);
        } else if (ev->event_id == MPV_EVENT_FILE_LOADED) {
            {   // Codec/fps/bitrate: mpv already knows, no probe
                // hitch. Cached per path for re-hover. (file-format
                // omitted: it's a comma list of extensions.)
                auto strProp = [this](const char *n) {
                    char *v = nullptr;
                    if (api()->get_property(m_mpv, n, MPV_FORMAT_STRING, &v) < 0 || !v)
                        return QString();
                    QString r = QString::fromUtf8(v);
                    api()->free(v);
                    return r;
                };
                QString codec = strProp("video-codec");
                if (codec.isEmpty()) codec = strProp("audio-codec");
                double fps = 0; int64_t br = 0;
                api()->get_property(m_mpv, "container-fps", MPV_FORMAT_DOUBLE, &fps);
                api()->get_property(m_mpv, "video-bitrate", MPV_FORMAT_INT64, &br);
                QStringList parts;
                if (!codec.isEmpty()) parts << codec;
                if (fps > 0) parts << QString("%1 fps").arg(fps, 0, 'f', fps == int(fps) ? 0 : 2);
                if (br > 0) parts << QString("%1 Mb/s").arg(br / 1e6, 0, 'f', 1);
                QString info = parts.join(" · ");
                if (!m_currentPath.isEmpty() && !info.isEmpty())
                    mediaInfoCache()[m_currentPath] = info;
                if (info != m_mediaInfo) {
                    m_mediaInfo = info;
                    emit mediaInfoChanged();
                }
            }
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG")) fprintf(stderr, "[mpv] file loaded\n");
            // Authoritative dims, queried directly: observed
            // dwidth/dheight only fire on CHANGE, so arrow-cycling
            // to a video sharing a dimension with the previous one
            // never re-emitted the pair -- widget stayed at the old
            // aspect and letterbox bars showed as black side edges.
            // Fresh hover worked because stop() made them unavailable.
            int64_t dw = 0, dh = 0;
            api()->get_property(m_mpv, "dwidth", MPV_FORMAT_INT64, &dw);
            api()->get_property(m_mpv, "dheight", MPV_FORMAT_INT64, &dh);
            if (dw > 0 && dh > 0 && (int(dw) != m_vw || int(dh) != m_vh)) {
                m_vw = int(dw); m_vh = int(dh);
                if (!m_currentPath.isEmpty())
                    rememberDims(m_currentPath, QSize(m_vw, m_vh));
                emit videoSizeChanged(m_vw, m_vh);
            }
        } else if (ev->event_id == MPV_EVENT_END_FILE) {
            auto *end = static_cast<mpv_event_end_file *>(ev->data);
            if (end->reason == MPV_END_FILE_REASON_ERROR) {
                fprintf(stderr, "[mpv] playback error: %s\n", api()->error_string(end->error));
                if (m_hwdecOn && !m_hwFallbackTried && !m_currentPath.isEmpty() &&
                    end->error != MPV_ERROR_UNKNOWN_FORMAT) {
                    // Retry same file software once. No async "stop"
                    // first: it raced the reload and killed playback.
                    m_hwFallbackTried = true;
                    m_hwdecOn = false;
                    fprintf(stderr, "[mpv] retrying with software decode\n");
                    api()->set_property_string(m_mpv, "hwdec", "no");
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
                        api()->set_property_string(m_mpv, "hwdec", "no");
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
        api()->set_property_string(m_mpv, "hwdec", hw.toUtf8().constData());
    }
    // Never carry the previous file's dimensions into this load;
    // seed from hint/known so paint crop is right from frame one.
    QSize seed = hint.isEmpty() ? knownDims(path) : hint;
    m_vw = seed.width(); m_vh = seed.height();
    if (path != m_currentPath) m_mediaInfo = mediaInfoCache().value(path);
    m_pos = 0; m_dur = 0; m_paused = false; m_currentPath = path;
    m_frame = QImage(); m_frameReady = false;
    QByteArray p = path.toUtf8();
    const char *args[] = {"loadfile", p.constData(), nullptr};
    int rc = api()->command_async(m_mpv, 0, args);
    if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
        fprintf(stderr, "[mpv] loadfile %s rc=%d\n", qPrintable(path), rc);
    const char *play[] = {"set", "pause", "no", nullptr};
    api()->command_async(m_mpv, 0, play);
}
void MpvWidget::stop() {
    m_currentPath.clear(); m_mediaInfo.clear();
    m_pos = 0; m_dur = 0; m_paused = false;
    m_frame = QImage(); m_frameReady = false;
    m_vw = 0; m_vh = 0;
    if (!m_mpv) return;
    const char *args[] = {"stop", nullptr};
    api()->command_async(m_mpv, 0, args);
}
void MpvWidget::seekRelative(double s) {
    if (!m_mpv) return;
    // Relative: mpv accumulates queued seeks itself. Absolute from
    // tracked m_pos broke on slow exact seeks: time-pos events
    // overwrote the optimistic target before the seek landed, so
    // every notch re-targeted the same spot (Alt+wheel dead).
    QByteArray v = QByteArray::number(s);
    const char *args[] = {"seek", v.constData(), "relative+exact", nullptr};
    int rc = api()->command_async(m_mpv, 0, args);
    if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
        fprintf(stderr, "[mpv] seek %+.2f rc=%d pos=%.2f\n", s, rc, m_pos);
}
void MpvWidget::seekFraction(double frac) {
    if (!m_mpv || m_dur <= 0) return;
    QByteArray v = QByteArray::number(frac * 100.0);
    const char *args[] = {"seek", v.constData(), "absolute-percent+exact", nullptr};
    api()->command_async(m_mpv, 0, args);
}
void MpvWidget::setPaused(bool paused) {
    if (!m_mpv) return;
    api()->set_property_string(m_mpv, "pause", paused ? "yes" : "no");
}
void MpvWidget::togglePause() {
    if (!m_mpv) return;
    const char *args[] = {"cycle", "pause", nullptr};
    api()->command_async(m_mpv, 0, args);
}
void MpvWidget::setMuted(bool muted, bool keepAudio) {
    m_muted = muted;
    if (!m_mpv) return;
    api()->set_property_string(m_mpv, "aid",
                               muted && !keepAudio ? "no" : "auto");
    api()->set_property_string(m_mpv, "mute", muted ? "yes" : "no");
}

void MpvWidget::setSpeed(double speed) {
    if (m_mpv) api()->set_property(m_mpv, "speed", MPV_FORMAT_DOUBLE, &speed);
}
