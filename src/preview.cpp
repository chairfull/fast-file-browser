#include "photon_internal.h"

    void ProgressBar::paintEvent(QPaintEvent *) {
        QPainter p(this);
        p.fillRect(rect(), QColor(0, 0, 0, 140));
        p.fillRect(0, 0, int(width() * qBound(0.0, frac, 1.0)), height(),
                   QColor(80, 180, 255));
    }
    void ProgressBar::mousePressEvent(QMouseEvent *e) { emit seekTo(qBound(0.0, e->position().x() / width(), 1.0)); }
    void ProgressBar::mouseMoveEvent(QMouseEvent *e) {
        if (e->buttons() & Qt::LeftButton) emit seekTo(qBound(0.0, e->position().x() / width(), 1.0));
    }
    void AlphaLabel::paintEvent(QPaintEvent *) {
        QPainter p(this);
        // No background fill at all: this is a child overlay, the grid
        // painted beneath in the same backing store shows through the
        // image's alpha. (A top-level translucent window depended on the
        // compositor and showed a filled box when it didn't cooperate.)
        if (!pixmap().isNull())
            p.drawPixmap((width() - pixmap().width()) / 2,
                         (height() - pixmap().height()) / 2, pixmap());
        else if (!text().isEmpty()) {
            p.setPen(Qt::white);
            p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, text());
        }
    }
    IndexOverlay::IndexOverlay(QWidget *p) : QWidget(p) {
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAutoFillBackground(false);
    }
    QRect IndexOverlay::labelRect() const {
        QSize ts = fontMetrics().size(Qt::TextSingleLine, text);
        return QRect(6, 6, ts.width() + 12, ts.height() + 4);
    }
    void IndexOverlay::paintEvent(QPaintEvent *) {
        if (text.isEmpty()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 140));
        p.drawRoundedRect(labelRect(), 4, 4);
        p.setPen(Qt::white);
        p.drawText(labelRect(), Qt::AlignCenter, text);
    }
    // mpv handle + render context are created on first video/audio
    // hover, not per tab at startup. Software rendering unchanged.
    
MpvWidget *HoverPreview::ensureMpv() {
        if (m_mpv) return m_mpv;
        m_mpv = new MpvWidget(this);
        m_mpv->setAttribute(Qt::WA_TransparentForMouseEvents);
        connect(m_mpv, &MpvWidget::positionChanged, this, [this](double pos, double dur) {
            m_bar->frac = dur > 0 ? pos / dur : 0;
            if (m_bar->isVisible()) m_bar->update();
        });
        connect(m_mpv, &MpvWidget::mediaInfoChanged, this, [this] {
            if (isActive()) updateInfo();
        });
        connect(m_mpv, &MpvWidget::playbackFailed, this, [this] {
            // Decode error must not hide the preview: fall back to poster.
            if (!m_isVideo || (!isVisible() && !m_videoAwaiting)) return;
            beginSwap();
            m_videoAwaiting = false; m_videoPlaceholder = false;
            m_mpv->hide(); m_bar->hide(); m_image->show();
            if (!m_videoThumb.isNull())
                m_image->setPixmap(m_videoThumb.scaled(size(),
                    Qt::KeepAspectRatioByExpanding,
                    Qt::SmoothTransformation));
            else m_image->setText(m_name);
            placeAt(m_anchorCursor);
            show(); raise();
            endSwap();
        });
        connect(m_mpv, &MpvWidget::frameReady, this, [this] {
            // Paint only when ready: a frame arriving before the real
            // dims would show at the poster/guessed aspect, then snap
            // when dims land. Hold the poster (or stay hidden while
            // awaiting dims); videoSizeChanged does the atomic swap.
            if (!m_isVideo || m_vw <= 0 || m_vh <= 0) return;
            if (!isVisible() && !m_videoAwaiting) return;
            beginSwap();
            m_videoAwaiting = false; m_videoPlaceholder = false;
            m_image->hide(); m_mpv->show(); m_bar->show(); m_bar->raise();
            placeAt(m_anchorCursor);
            show(); raise();
            endSwap();
        });
        connect(m_mpv, &MpvWidget::videoSizeChanged, this, [this](int w, int h) {
            m_vw = w; m_vh = h;
            if (w <= 0 || h <= 0 || !m_isVideo) return;
            if (!isVisible() && !m_videoAwaiting) return;
            // One atomic paint at the final aspect: resize, rescale
            // poster or swap in the already-rendered frame, place,
            // show -- no intermediate setup frame in between.
            beginSwap();
            resizeToFit(m_rot % 2 ? h : w, m_rot % 2 ? w : h);
            if (m_mpv->hasFrame()) {
                m_image->hide(); m_mpv->show();
                m_bar->show(); m_bar->raise();
            } else if (!m_videoThumb.isNull()) {
                m_image->show();
                m_image->setPixmap(m_videoThumb.scaled(size(),
                    Qt::KeepAspectRatioByExpanding,
                    Qt::SmoothTransformation));
            } else { m_image->show(); m_image->setText(m_name); }
            m_videoAwaiting = false; m_videoPlaceholder = false;
            placeAt(m_anchorCursor);
            show(); raise();
            endSwap();
        });
        return m_mpv;
    }
    void HoverPreview::setAnchor(const QRect &globalRect) { m_anchor = globalRect; }
    // Window bounds: child overlay, grid shows through unpainted alpha.
    // Screen bounds: top-level translucent window, same unpainted alpha
    // backing (WA_TranslucentBackground), sized/placed against the full
    // screen rect instead of the app window.
    
void HoverPreview::attachTo(QWidget *win) {
        m_host = win;
        setUpdatesEnabled(true); // never inherit a poisoned swap state
        if (!g_previewWindowBounds) {
            if (parentWidget() || !testAttribute(Qt::WA_TranslucentBackground)) {
                hide();
                setParent(nullptr);
                setWindowFlags(Qt::Tool | Qt::FramelessWindowHint |
                               Qt::WindowStaysOnTopHint |
                               Qt::WindowTransparentForInput |
                               Qt::WindowDoesNotAcceptFocus);
                setAttribute(Qt::WA_TranslucentBackground, true);
                setAttribute(Qt::WA_NoSystemBackground, true);
                setAttribute(Qt::WA_TransparentForMouseEvents, true);
                setAttribute(Qt::WA_ShowWithoutActivating, true);
            }
        } else if (win && (parentWidget() != win ||
                           testAttribute(Qt::WA_TranslucentBackground))) {
            hide();
            setWindowOpacity(1.0);
            setParent(win, Qt::Widget); // drop Tool/StaysOnTop flags
            setAttribute(Qt::WA_TranslucentBackground, false);
            setAttribute(Qt::WA_NoSystemBackground, true);
        }
    }
    QRect HoverPreview::previewBounds() const { return bounds(); }
    bool HoverPreview::alphaBacking() const {
        // Nothing painted behind the image in either mode: child mode
        // relies on no autofill, screen mode on the translucent window.
        return !autoFillBackground() &&
               (parentWidget() || testAttribute(Qt::WA_TranslucentBackground));
    }
    void HoverPreview::paintEvent(QPaintEvent *) {
        if (m_videoPlaceholder) {
            // Area only while dims/frame load: no guessed-aspect
            // poster, no stale frame. Properties/index paint above.
            QPainter p(this);
            p.fillRect(rect(), QColor(0, 0, 0, 45));
            p.setPen(QPen(QColor(255, 255, 255, 190), 2));
            p.drawRect(rect().adjusted(1, 1, -2, -2));
            p.setPen(QPen(QColor(0, 0, 0, 150), 1));
            p.drawRect(rect().adjusted(3, 3, -4, -4));
            return;
        }
        // Child overlay: paint nothing, grid shows through alpha.
        // Unbound video: opaque black backing -- a screen-sized
        // translucent window forces the compositor to blend the
        // whole screen every frame (R9 choked, video died).
        if (!parentWidget() && m_isVideo) {
            QPainter p(this); p.fillRect(rect(), Qt::black);
        }
    }
    void HoverPreview::followCursor(const QPoint &c) {
        if (isVisible() || m_videoAwaiting) placeAt(c);
    }
    // Alpha ~0.85 while scrolling (lingers 0.5s, anti-flicker),
    // while cursor moving (instant on/off), and while a file
    // context popup is open.
    // Toggle: tab Show menu.
    
bool HoverPreview::dimmed() const { return m_dimmed; }
    bool HoverPreview::scrollingRecently() const {
        return m_lastScrollMs &&
               QDateTime::currentMSecsSinceEpoch() - m_lastScrollMs <
                   kScrollSettleMs;
    }
    bool HoverPreview::videoDeferred() const { return m_videoDeferred; }
    void HoverPreview::noteScrolling() {
        m_lastScrollMs = QDateTime::currentMSecsSinceEpoch();
        if (m_isVideo && isActive()) {
            if (m_videoDeferred || m_scrollPausedVideo) {
                m_videoStartTimer.start(kScrollSettleMs); // push out
            } else if (!m_isAudio && m_mpv && !m_mpv->paused()) {
                // Playing or still loading: pause, resume on settle.
                // Audio shares m_isVideo machinery; leave it alone.
                m_scrollPausedVideo = true;
                m_mpv->setPaused(true);
                m_videoStartTimer.start(kScrollSettleMs);
            }
        }
        noteDimActivity();
    }
    void HoverPreview::noteCursorMoving(const QPoint &pos) {
        if (!g_previewDim || !isActive()) return;
        // Few px of jitter/nudge must not trigger: fade only
        // once cursor travelled >8px from where it settled.
        if (m_moveAnchor.x() < 0) m_moveAnchor = pos;
        if (!m_moveDim &&
            (pos - m_moveAnchor).manhattanLength() <= 8) {
            m_moveDimTimer.start(60); // settle resets anchor
            return;
        }
        m_moveDim = true;
        applyDim();
        m_moveDimTimer.start(60); // stopped = fade off, no linger
    }
    void HoverPreview::noteDimActivity() {
        if (!g_previewDim || !isActive()) return;
        m_scrollDim = true;
        applyDim();
        m_dimTimer.start(500); // linger after last scroll
    }
    // Explicit intent (arrow step, Alt+wheel scrub) beats the
    // scroll deferral: start/resume now.
    
void HoverPreview::noteUserStep() {
        m_lastScrollMs = 0;
        if (!m_isVideo || !isActive()) return;
        m_videoStartTimer.stop();
        if (m_videoDeferred) {
            m_videoDeferred = false;
            startVideoPlayback(m_path);
        } else if (m_scrollPausedVideo) {
            m_scrollPausedVideo = false;
            if (m_mpv) m_mpv->setPaused(false);
        }
    }
    void HoverPreview::cancelVideoDefer() {
        m_videoStartTimer.stop();
        m_videoDeferred = false;
        m_scrollPausedVideo = false;
    }
    void HoverPreview::setMenuDim(bool on) {
        m_menuDim = on;
        applyDim();
    }
    void HoverPreview::applyDim() {
        bool want = g_previewDim && (m_scrollDim || m_menuDim || m_moveDim);
        if (want == m_dimmed) return;
        m_dimmed = want;
        if (!parentWidget()) { // unbound top-level
            setWindowOpacity(want ? 0.85 : 1.0);
            return;
        }
        if (want) {
            auto *fx = new QGraphicsOpacityEffect(this);
            fx->setOpacity(0.85);
            setGraphicsEffect(fx);
        } else {
            setGraphicsEffect(nullptr); // no offscreen pass at full
            if (parentWidget()) parentWidget()->update(geometry());
            update();
        }
    }
    // Q flip horizontal, W flip vertical, E rotate 90, I invert.
    // Reset on every new preview; never preserved.
    
QString HoverPreview::relativeTime(const QDateTime &dt) {
        qint64 secs = dt.secsTo(QDateTime::currentDateTime());
        if (secs < 60) return "just now";
        if (secs < 3600) return QString("%1 minutes ago").arg(secs / 60);
        if (secs < 86400) return QString("%1 hours ago").arg(secs / 3600);
        if (secs < 86400 * 30) return QString("%1 days ago").arg(secs / 86400);
        if (secs < 86400 * 365) return QString("%1 months ago").arg(secs / (86400 * 30));
        double years = secs / (86400.0 * 365);
        return QString("%1 years ago").arg(years, 0, 'f', years < 2 ? 1 : 0);
    }
    void HoverPreview::setIndex(int i, int total) {
        if (total <= 0) { m_indexLabel->text.clear(); m_indexLabel->hide(); return; }
        QString t = QString("%1/%2").arg(i).arg(total);
        if (m_indexLabel->text == t && m_indexLabel->isVisible()) return;
        // Shorter text (10/10 -> 1/10): repaint old+new rect or the
        // wider badge's tail stays in the backing store as a ghost.
        QRect oldRect = m_indexLabel->labelRect();
        m_indexLabel->text = t;
        m_indexLabel->setGeometry(rect());
        m_indexLabel->show(); m_indexLabel->raise();
        // No immediate repaint: callers set the index right before
        // show*(), whose endSwap paints badge+content in one frame.
        // Repainting here put the new index over the previous file
        // for a frame while arrow-cycling. Dirty old+new so the
        // wider badge's tail cannot ghost in that paint either.
        QRect dirty = oldRect.united(m_indexLabel->labelRect());
        update(dirty);
        if (m_image) m_image->update(dirty);
        m_indexLabel->update(dirty);
    }
    QString HoverPreview::indexText() const { return m_indexLabel->text; }
    QRect HoverPreview::indexRect() const { return m_indexLabel->labelRect(); }
    void HoverPreview::setClipEmb(const QVector<float> &e) { m_clipEmb = e; }
    void HoverPreview::setFaceEmbs(const QVector<QVector<float>> &f) { m_faceEmbs = f; }
    QStringList HoverPreview::zeroShotLabels(const QVector<float> &emb) {
        static const char *kLabels[] = {
            "person", "face", "dog", "cat", "animal", "bird", "car", "vehicle",
            "building", "house", "city", "street", "beach", "ocean", "forest",
            "mountain", "sky", "sunset", "food", "drink", "flower", "plant",
            "tree", "snow", "night", "indoor", "room", "screenshot", "text",
            "drawing", "cartoon", "landscape", "portrait", "group of people",
            "water", "fire", "weapon", "boat", "airplane", "train"};
        // Precomputed in background at startup; never compute on UI thread.
        QVector<QVector<float>> labelEmbs;
        { QMutexLocker l(&g_labelMutex); labelEmbs = g_labelEmbs; }
        if (labelEmbs.isEmpty() || labelEmbs[0].isEmpty()) return {};
        QVector<QPair<float, QString>> scored;
        for (int i = 0; i < labelEmbs.size(); ++i)
            if (!labelEmbs[i].isEmpty())
                scored.push_back({Embed::cosine(emb, labelEmbs[i]), kLabels[i]});
        std::sort(scored.begin(), scored.end(),
                  [](const auto &a, const auto &b) { return a.first > b.first; });
        QStringList out;
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG") && !scored.isEmpty())
            qWarning() << "[labels] top" << scored[0].second << scored[0].first;
        if (scored.isEmpty()) return out;
        if (scored[0].first < 0.08f) {
            out << QString("? %1 %2%").arg(scored[0].second)
                       .arg(int(scored[0].first * 100));
            return out;
        }
        for (int i = 0; i < qMin(3, int(scored.size())); ++i) {
            if (scored[i].first < scored[0].first - 0.05f) break;
            out << QString("%1 %2%").arg(scored[i].second)
                       .arg(int(scored[i].first * 100));
        }
        return out;
    }
    void HoverPreview::toggleInfo() {
        g_previewInfo = !g_previewInfo;
        appSettings().setValue("previewInfo", g_previewInfo);
        updateInfo();
    }
    void HoverPreview::updateInfo() {
        if (!m_info) return;
        // Properties toggle is absolute: off = never, any type.
        if (!g_previewInfo || m_path.isEmpty()) { m_info->hide(); m_infoKey.clear(); return; }
        QString key = m_path + "|" + QString::number(width()) + "x" +
            QString::number(height()) + "|" + QString::number(m_vw) + "x" +
            QString::number(m_vh) + "|" + QString::number(m_basePixmap.width()) +
            "|" + QString::number(m_clipEmb.size()) + "|" +
            QString::number(m_faceEmbs.size()) + "|" +
            QString::number(m_mpv ? int(m_mpv->duration()) : 0) +
            "|" + (m_mpv ? m_mpv->mediaInfo() : QString());
        if (key == m_infoKey && m_info->isVisible()) { positionInfo(); return; }
        m_infoKey = key;
        QFileInfo fi(m_path);
        QStringList lines;
        lines << fi.fileName();
        if (!fi.isDir()) lines << humanSize(fi.size());
        Kind k = kindOf(fi.fileName(), fi.isDir());
        bool visual = k == Kind::Image || k == Kind::Video;
        if (visual && m_vw > 0 && m_vh > 0) lines << QString("%1×%2").arg(m_vw).arg(m_vh);
        else if (visual && !m_basePixmap.isNull())
            lines << QString("%1×%2").arg(m_basePixmap.width()).arg(m_basePixmap.height());
        if (m_isVideo && m_mpv && m_mpv->duration() > 0) {
            int t = int(m_mpv->duration());
            lines << QString("%1:%2:%3").arg(t / 3600).arg((t / 60) % 60, 2, 10, QChar('0'))
                         .arg(t % 60, 2, 10, QChar('0'));
        }
        if (m_isVideo && m_mpv && !m_mpv->mediaInfo().isEmpty())
            lines << m_mpv->mediaInfo();
        if (visual) {
            QStringList labels = m_clipEmb.isEmpty()
                ? QStringList() : zeroShotLabels(m_clipEmb);
            lines << "🏷 " + (labels.isEmpty() ? QString("(none)") : labels.join(", "));
            if (!m_faceEmbs.isEmpty()) {
                QStringList names;
                for (const auto &f : m_faceEmbs) {
                    QString n = faceNameFor(f); // viewing must not create people
                    if (n.isEmpty()) n = "unnamed";
                    if (!names.contains(n)) names << n;
                }
                lines << "👤 " + names.join(", ");
            }
            lines << QString("clip dim %1 · norm %2")
                         .arg(m_clipEmb.size())
                         .arg(m_clipEmb.isEmpty() ? 0.0
                              : Embed::cosine(m_clipEmb, m_clipEmb), 0, 'f', 3);
        }
        lines << relativeTime(fi.lastModified()) + "  (" +
                     fi.lastModified().toString("yyyy-MM-dd") + ")";
        lines << fi.absolutePath();
        m_info->setText(lines.join("\n"));
        m_info->adjustSize();
        positionInfo();
        m_info->show();
        m_info->raise();
    }
    void HoverPreview::resizeEvent(QResizeEvent *) {
        // Synchronous child geometry: layout activation would lag a frame.
        if (m_image) m_image->setGeometry(0, 0, width(), height());
        if (m_mpv) m_mpv->setGeometry(0, 0, width(), height());
        if (m_bar) { m_bar->setGeometry(0, height() - 5, width(), 5); m_bar->raise(); }
        if (m_indexLabel) {
            m_indexLabel->setGeometry(0, 0, width(), height());
            if (m_indexLabel->isVisible()) m_indexLabel->raise();
        }
        positionInfo();
    }
    // One-frame swap: all mutations with updates off, single repaint.
    
void HoverPreview::beginSwap() { setUpdatesEnabled(false); }
    // Alpha child overlay: nothing is painted behind the image; the
    // grid beneath in the same backing store shows through. Moving
    // the visible box blits that composite (see placeAt).
    
bool HoverPreview::alphaContent() const {
        return parentWidget() && m_image && m_image->isVisible() &&
               !m_image->pixmap().isNull() &&
               m_image->pixmap().hasAlphaChannel();
    }
    void HoverPreview::endSwap() {
        setUpdatesEnabled(true);
        if ((alphaContent() || (m_videoPlaceholder && parentWidget())) && isVisible()) {
            // Dirty the stack, not just us: grid first, then image.
            parentWidget()->update(geometry());
            update();
        } else
            repaint();
    }
    void HoverPreview::positionInfo() {
        if (!m_info) return;
        QSize s = m_info->sizeHint();
        m_info->setGeometry(width() - s.width(), height() - s.height(),
                            s.width(), s.height());
    }
    void HoverPreview::resetTransform() {
        m_flipH = m_flipV = m_invert = false; m_rot = 0;
        if (m_mpv) m_mpv->setTransform(false, false, 0, false);
    }
    void HoverPreview::transformPreview(int key) {
        if (key == Qt::Key_Q) m_flipH = !m_flipH;
        else if (key == Qt::Key_W) m_flipV = !m_flipV;
        else if (key == Qt::Key_E) m_rot = (m_rot + 1) % 4;
        else if (key == Qt::Key_I) m_invert = !m_invert;
        else return;
        if (m_isVideo && m_mpv && m_mpv->isVisible()) {
            m_mpv->setTransform(m_flipH, m_flipV, m_rot, m_invert);
            if (key == Qt::Key_E && m_vw > 0)
                resizeToFit(m_rot % 2 ? m_vh : m_vw, m_rot % 2 ? m_vw : m_vh);
        } else if (!m_basePixmap.isNull()) {
            applyImageTransform();
        }
    }
    void HoverPreview::applyImageTransform() {
        QImage img = m_basePixmap.toImage();
        if (m_invert) img.invertPixels();
        QPixmap pm = QPixmap::fromImage(img);
        QTransform t;
        t.rotate(m_rot * 90);
        t.scale(m_flipH ? -1 : 1, m_flipV ? -1 : 1);
        pm = pm.transformed(t, Qt::SmoothTransformation);
        QSize cap = capSize();
        pm = pm.scaled(fitSize(pm.size(), cap), Qt::IgnoreAspectRatio,
                       Qt::SmoothTransformation);
        m_image->setPixmap(pm);
        setFixedSize(pm.size());
        placeAt(m_anchorCursor);
    }
    // Bounds the preview is sized/placed within: the Photon window
    // (default), or the full screen under the cursor when unbound.
    
QRect HoverPreview::bounds() const {
        if (!g_previewWindowBounds) {
            QPoint at = m_anchorCursor.isNull() ? QCursor::pos()
                                                : m_anchorCursor;
            QScreen *scr = QGuiApplication::screenAt(at);
            if (!scr && m_host) scr = m_host->screen();
            if (!scr) scr = QGuiApplication::primaryScreen();
            return scr->geometry(); // total screen, not available area
        }
        if (m_anchor.isValid() && m_anchor.width() > 100) return m_anchor;
        if (m_host)
            return QRect(m_host->mapToGlobal(QPoint(0, 0)), m_host->size());
        return QGuiApplication::primaryScreen()->availableGeometry();
    }
    QSize HoverPreview::capSize(int barH) const {
        QRect b = bounds();
        double f = g_previewFill ? 0.98 : 0.88;
        return QSize(int(b.width() * f), int(b.height() * f) - barH);
    }
    QSize HoverPreview::fitSize(QSize natural, QSize cap) const {
        if (natural.isEmpty()) return cap;
        QSize s = natural.scaled(cap, Qt::KeepAspectRatio);
        if (!g_previewFill && s.width() > natural.width()) s = natural;
        return s;
    }
    void HoverPreview::showImage(const QString &path, const QPixmap &placeholder, const QPoint &cursor) {
        // Same animated file already playing: just follow cursor,
        // never restart animation on resize/place/re-hover.
        if (m_movie && m_path == path && isVisible()) { placeAt(cursor); return; }
        cancelVideoDefer();
        stopMovie();
        // Every show invalidates in-flight decodes, cached or not:
        // a stale watcher for this same path (close/re-hover, bounds
        // toggle) returns null by design and must not icon-ify the
        // current preview.
        const quint64 gen = ++m_previewGen;
        // Clear old before setup (same as video): resizing the
        // visible box presented the previous image one tick at the
        // new aspect before the repaint landed.
        if (isVisible() && m_path != path) {
            QRect oldGeo = geometry();
            hide();
            if (parentWidget()) parentWidget()->update(oldGeo);
        }
        setUpdatesEnabled(false);
        m_genMode = -1; m_isVideo = false; m_isAudio = false; m_path = path; m_name = QFileInfo(path).fileName();
        m_videoAwaiting = false; m_videoPlaceholder = false;
        resetTransform(); m_basePixmap = QPixmap();
        if (m_mpv) { m_mpv->stop(); m_mpv->hide(); } m_bar->hide(); m_image->show();
        QSize cap = capSize();
        m_image->setPixmap(QPixmap());
        m_image->setText(QString());
        // Geometry decided once, from the natural size (header only):
        // placeholder thumb aspect/size differs from the decoded image
        // (cropped/even-rounded/small), and recomputing fit on decode
        // finish shifted/re-centred the preview. Final decode is scaled
        // into this exact target, so nothing moves.
        QSize target, natSize;
        {
            QImageReader reader(path);
            reader.setAutoTransform(true);
            if (reader.size().isValid()) {
                // size() is pre-transform: EXIF-rotated photos report
                // landscape while decoding portrait. Swap for 90/270.
                QSize nat = reader.size();
                if (reader.transformation() >= QImageIOHandler::TransformationRotate90)
                    nat.transpose();
                natSize = nat;
                target = fitSize(nat, cap);
            }
        }
        if (target.isEmpty() && !placeholder.isNull())
            target = fitSize(placeholder.size(), cap);
        if (!target.isEmpty()) setFixedSize(target); // never inherit prev size
        {   // Animated (gif/webp): geometry settled above before first
            // paint; movie scaled once to target, started once.
            QImageReader ar(path);
            static QSet<QString> movieFailed;
            if (!movieFailed.contains(path) &&
                ar.supportsAnimation() && ar.imageCount() != 1 && !target.isEmpty()) {
                m_movie = new QMovie(path, QByteArray(), this);
                if (m_movie->isValid()) {
                    m_movie->setScaledSize(target);
                    // CacheAll at near-window size is unbounded RAM:
                    // 200 frames at 1600x900 is >1 GB. Only cache
                    // when the whole animation fits a 96 MB budget;
                    // bigger ones decode per loop, still play.
                    qint64 frameBytes = qint64(target.width()) * target.height() * 4;
                    int frames = ar.imageCount();
                    m_movie->setCacheMode(frames > 1 && frames * frameBytes <= 48 * 1024 * 1024
                                              ? QMovie::CacheAll : QMovie::CacheNone);
                    m_image->setMovie(m_movie);
                    placeAt(cursor);
                    show(); raise();
                    endSwap();
                    m_movie->start();
                    // Valid-but-frameless movie (odd gif variants)
                    // left a blank preview forever: fall back to a
                    // static decode if no frame lands promptly.
                    QTimer::singleShot(600, this, [this, path, placeholder, cursor, gen] {
                        if (gen != m_previewGen || !m_movie || m_path != path) return;
                        if (!m_movie->currentPixmap().isNull()) return;
                        movieFailed.insert(path);
                        stopMovie();
                        m_path.clear(); // bypass same-file early return
                        showImage(path, placeholder, cursor);
                    });
                    return;
                }
                delete m_movie; m_movie = nullptr;
            }
        }
        bool cached = m_hoverCache.contains(path);
        // Cache is exact-size now but keyed by path only: after a
        // bounds/fill toggle or window grow, a smaller cached decode
        // would upscale-blur forever. Show it as placeholder, then
        // re-decode at the new target (unless source is that small).
        bool cachedOk = cached && (target.isEmpty() ||
            (m_hoverCache[path].width() >= target.width() - 2 &&
             m_hoverCache[path].height() >= target.height() - 2) ||
            (!natSize.isEmpty() &&
             natSize.width() <= m_hoverCache[path].width() + 2 &&
             natSize.height() <= m_hoverCache[path].height() + 2));
        if (cached) {
            m_cacheOrder.removeAll(path); m_cacheOrder.append(path);
            m_basePixmap = m_hoverCache[path];
            QPixmap pm = (!target.isEmpty() && m_basePixmap.size() == target)
                ? m_basePixmap // exact-size hit: zero GUI rescale
                : m_basePixmap.scaled(
                      target.isEmpty() ? fitSize(m_basePixmap.size(), cap) : target,
                      Qt::KeepAspectRatio, Qt::SmoothTransformation);
            m_image->setPixmap(pm);
            if (target.isEmpty() || qAbs(pm.width()-target.width()) > 2 ||
                qAbs(pm.height()-target.height()) > 2) setFixedSize(pm.size());
        } else if (!placeholder.isNull() && !target.isEmpty())
            m_image->setPixmap(placeholder.scaled(target,
                Qt::KeepAspectRatio, Qt::FastTransformation)); // brief, unwarped
        placeAt(cursor);
        show(); raise();
        endSwap();
        if (cachedOk) return;
        // Decode full image scaled to fit, off the UI thread, on a
        // dedicated 2-thread preview pool; stale hovers drop out before
        // decoding instead of queueing full decodes on the global pool.
        QString p = path;
        auto *watcher = new QFutureWatcher<QImage>(this);
        connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, p, cursor, cap, target, gen] {
            QImage img = watcher->result();
            watcher->deleteLater();
            if (m_previewGen.load() != gen) return; // stale decode
            if (m_path != p || m_isVideo || !isVisible()) return;
            if (img.isNull()) { // uncached/undecodable: icon, not blank wedge
                showIcon(p, m_anchorCursor);
                return;
            }
            m_basePixmap = QPixmap::fromImage(img);
            cacheInsert(p, m_basePixmap);
            QPixmap pm = (!target.isEmpty() && img.size() == target)
                ? m_basePixmap
                : m_basePixmap.scaled(
                      target.isEmpty() ? fitSize(img.size(), cap) : target,
                      Qt::KeepAspectRatio, Qt::SmoothTransformation);
            beginSwap();
            m_image->setPixmap(pm);
            if (target.isEmpty() || qAbs(pm.width()-target.width()) > 2 ||
                qAbs(pm.height()-target.height()) > 2) setFixedSize(pm.size());
            placeAt(m_anchorCursor); // mouse may have followed since show
            endSwap();
        });
        QSize box = target.isEmpty() ? cap : target;
        watcher->setFuture(QtConcurrent::run(previewPool(), [this, gen, p, box] {
            if (m_previewGen.load() != gen) return QImage();
            return decodeImageFit(p, box);
        }));
    }
    void HoverPreview::cacheInsert(const QString &path, const QPixmap &pm) {
        m_cacheOrder.removeAll(path); m_cacheOrder.append(path);
        m_hoverCache[path] = pm;
        // Byte cap, not count: 24 full-window pixmaps is ~200 MB at
        // 1080p (the Dec 21 RAM cap was 6). 96 MB keeps current +-2
        // neighbours plus a few back-steps at any window size.
        auto bytes = [this] {
            qint64 b = 0;
            for (const QPixmap &q : m_hoverCache)
                b += qint64(q.width()) * q.height() * 4;
            return b;
        };
        while (m_hoverCache.size() > 3 && bytes() > 48LL * 1024 * 1024 &&
               !m_cacheOrder.isEmpty())
            m_hoverCache.remove(m_cacheOrder.takeFirst());
    }
    // One batch per hover/step: only the latest batch's neighbours are
    // wanted. Queued tasks from older batches drop out before decoding
    // (sweeping the grid otherwise queues a full-window decode for
    // every cell crossed, on top of thumbs/indexing/video).
    
void HoverPreview::prefetchImages(const QStringList &paths) {
        const quint64 gen = ++m_prefetchGen;
        QSize cap = capSize();
        for (const QString &path : paths) {
            if (path.isEmpty() || m_hoverCache.contains(path) ||
                m_prefetching.value(path, 0) == gen) continue;
            m_prefetching[path] = gen;
            QSize box = cap; // exact hover target, so hit needs no rescale
            { QImageReader hr(path); hr.setAutoTransform(true);
              if (hr.size().isValid()) { QSize nat = hr.size();
                  if (hr.transformation() >= QImageIOHandler::TransformationRotate90)
                      nat.transpose();
                  box = fitSize(nat, cap); } }
            auto *watcher = new QFutureWatcher<QImage>(this);
            connect(watcher, &QFutureWatcher<QImage>::finished,
                    this, [this, watcher, path, gen] {
                QImage img = watcher->result(); watcher->deleteLater();
                if (m_prefetching.value(path, 0) == gen)
                    m_prefetching.remove(path);
                if (!img.isNull()) cacheInsert(path, QPixmap::fromImage(img));
            });
            watcher->setFuture(QtConcurrent::run(prefetchPool(),
                [this, gen, path, box] {
                    if (m_prefetchGen.load() != gen) return QImage();
                    return decodeImageFit(path, box);
                }));
        }
    }
    // Unknown/non-previewable: large system icon + properties, no fake
    // image. No icon resolvable = no preview at all.
    
void HoverPreview::showIcon(const QString &path, const QPoint &cursor) {
        QPixmap pm = formatIconFor(path, false, Kind::Other).pixmap(256, 256);
        if (pm.isNull()) { closePreview(); return; }
        cancelVideoDefer();
        stopMovie();
        ++m_previewGen; // drop any in-flight render for previous file
        beginSwap();
        m_genMode = 4;
        m_isVideo = false; m_isAudio = false; m_path = path; m_name = QFileInfo(path).fileName();
        m_videoAwaiting = false; m_videoPlaceholder = false;
        resetTransform(); m_basePixmap = QPixmap();
        if (m_mpv) { m_mpv->stop(); m_mpv->hide(); } m_bar->hide(); m_image->show();
        QSize cap = capSize();
        // Tight box around the icon: a fixed 440x340 transparent
        // box read as a black card (properties gradient + stale
        // backing) around a small icon. Properties overlay needs
        // room, so widen only when it is on.
        QSize is = pm.size().scaled(qMin(256, pm.width()),
                                     qMin(256, pm.height()),
                                     Qt::KeepAspectRatio);
        QSize box(qMin(cap.width(),
                       qMax(is.width() + 32, g_previewInfo ? 340 : 0)),
                  qMin(cap.height(),
                       qMax(is.height() + 32, g_previewInfo ? 210 : 0)));
        QImage canvas(box, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        QPainter cp(&canvas);
        cp.setRenderHint(QPainter::SmoothPixmapTransform);
        cp.drawPixmap(QPoint((box.width() - is.width()) / 2,
                             (box.height() - is.height()) / 2),
                      pm.scaled(is, Qt::KeepAspectRatio,
                                Qt::SmoothTransformation));
        m_image->setText(QString());
        m_image->setPixmap(QPixmap::fromImage(canvas));
        setFixedSize(box);
        placeAt(cursor);
        show(); raise();
        endSwap();
    }
    void HoverPreview::showGenerated(const QString &path, const QPoint &cursor, int mode, const QPixmap &thumb, bool keepPage) {
        bool sameFile = path == m_path;
        if (!keepPage || !sameFile) { m_pdfPage = 1; m_textLine = 0; }
        m_genMode = mode;
        cancelVideoDefer();
        stopMovie();
        beginSwap();
        m_isVideo = false; m_isAudio = false; m_path = path; m_name = QFileInfo(path).fileName();
        m_videoAwaiting = false; m_videoPlaceholder = false;
        resetTransform(); m_basePixmap = QPixmap();
        if (m_mpv) { m_mpv->stop(); m_mpv->hide(); } m_bar->hide(); m_image->show();
        QSize cap = capSize();
        if (!g_previewFill) cap.setWidth(qMin(760, cap.width()));
        // Placeholder: entry thumb (PDF page/text/archive) scaled to the
        // expected final box, so first frame already has content+size;
        // no thumb + already visible: hold previous frame until ready.
        // Either way no blank half-cap box snapping to final size.
        QSize expect = mode == 5 ? QSize(qMin(cap.width(), 920), qMin(cap.height(), 620))
                     : mode == 4 ? QSize(360, 240)
                     : mode == 2 ? QSize(qMin(cap.width(), 900),
                                         qMin(cap.height(), qMin(cap.width(), 900) * 11 / 8))
                     : QSize(cap.width() / 2, cap.height() / 2);
        if (!thumb.isNull()) {
            QSize t = fitSize(thumb.size(), expect);
            // PDF thumb aspect is the page aspect: size box from it.
            if (mode == 2) expect = t;
            m_image->setPixmap(thumb.scaled(expect, Qt::IgnoreAspectRatio,
                                            Qt::SmoothTransformation));
            m_image->setText(QString());
            setFixedSize(expect);
            placeAt(cursor);
        } else if (!sameFile || !isVisible() || m_image->pixmap().isNull()) {
            // Never show the previous file while this one renders.
            m_image->setPixmap(QPixmap());
            m_image->setText(QString());
            setFixedSize(expect);
            placeAt(cursor);
        } else {
            placeAt(cursor); // same file, alt-wheel: hold frame
        }
        show(); raise();
        endSwap();
        const quint64 gen = ++m_previewGen;
        QString p = path;
        auto *watcher = new QFutureWatcher<QImage>(this);
        bool hadThumb = !thumb.isNull();
        int pg = m_pdfPage, tl = m_textLine;
        connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, p, cursor, cap, hadThumb, gen, mode, pg, tl, keepPage] {
            QImage img = watcher->result();
            watcher->deleteLater();
            if (m_previewGen.load() != gen) return; // stale alt-wheel render
            if (m_path != p || m_isVideo || !isVisible()) return;
            if (img.isNull() && keepPage && ((mode == 2 && pg > 1) || (mode == 0 && tl > 0))) {
                // Alt-wheeled past the end: step back and re-show
                // instead of blank "(no preview)" needing equal
                // notches back. Terminates at page 1 / line 0.
                if (mode == 2) m_pdfPage = pg - 1; else m_textLine = qMax(0, tl - 3);
                showGenerated(p, m_anchorCursor, mode, QPixmap(), true);
                return;
            }
            beginSwap();
            if (img.isNull() && mode == 5) { showIcon(p, m_anchorCursor); return; }
            if (img.isNull()) {
                // Render failed: keep this file's placeholder + info.
                // A held previous frame is NOT a placeholder -- keeping
                // it would show the wrong file under the new name/index.
                if (!hadThumb || m_image->pixmap().isNull()) {
                    m_image->setText(m_name + "\n(no preview)");
                    setFixedSize(320, 120);
                    placeAt(m_anchorCursor);
                }
                endSwap();
                return;
            }
            // Tall-page PDFs render width-bounded but height-unbounded
            // (200x5000pt at 900 wide = 900x22500): cap to the window.
            if (img.width() > cap.width() || img.height() > cap.height())
                img = img.scaled(cap, Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation);
            m_basePixmap = QPixmap::fromImage(img);
            m_image->setText(QString());
            m_image->setPixmap(m_basePixmap);
            setFixedSize(img.size());
            placeAt(m_anchorCursor);
            endSwap();
        });
        watcher->setFuture(QtConcurrent::run(previewPool(), [this, gen, p, cap, mode, pg, tl] {
            if (m_previewGen.load() != gen) return QImage();
            return mode == 1 ? makeFolderThumb(p, 4, QSize(qMin(cap.width(), cap.height()) / 2, qMin(cap.width(), cap.height()) / 2),
                                               &m_previewGen, gen)
                 : mode == 2 ? makePdfThumb(p, qMin(cap.width(), 900), pg)
                 : mode == 3 ? makeArchiveThumb(p, QSize(cap.width() / 2, cap.height() / 2))
                 : mode == 5 ? makeFontThumb(p, QSize(qMin(cap.width(), 920), qMin(cap.height(), 620)), true)
                 : mode == 4 ? QImage() // unknown: showIcon, never fake
                             : makeTextThumb(p, QSize(cap.width(), cap.height()), tl);
        }));
    }
    void HoverPreview::showAudio(const QString &path, const QPixmap &thumb, const QPoint &cursor) {
        cancelVideoDefer();
        setUpdatesEnabled(false);
        stopMovie(); m_genMode = -1; m_isVideo = true; m_isAudio = true; // scrub/pause/progress machinery applies
        m_videoAwaiting = false; m_videoPlaceholder = false;
        m_path = path; m_name = QFileInfo(path).fileName();
        m_image->show(); ensureMpv()->hide();
        m_bar->frac = 0;
        if (!thumb.isNull())
            m_image->setPixmap(thumb.scaled(600, 300, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        else { m_image->setPixmap(QPixmap()); m_image->setText("♪ " + m_name); }
        int aw = qMin(600, capSize().width());
        setFixedSize(aw, aw / 2);
        m_bar->show();
        placeAt(cursor);
        show(); raise();
        endSwap();
        ensureMpv()->setMuted(!g_soundEnabled, true);
        m_mpv->playFile(path);
    }
    void HoverPreview::toggleMute() {
        if (!m_isVideo) return;
        bool unmute = ensureMpv()->muted();
        m_mpv->setMuted(!unmute, m_isAudio);
        // Persist both ways like 🔊: muting only the preview left
        // g_soundEnabled on, so the next hover was loud again.
        g_soundEnabled = unmute;
        appSettings().setValue("sound", unmute);
    }
    void HoverPreview::showVideo(const QString &path, const QPoint &cursor, const QPixmap &thumb) {
        // Re-hover/dwell re-fire on the same video: never restart
        // the load (awaiting-dims is hidden, so mouse wiggle would
        // otherwise reload it every dwell tick).
        if (m_isVideo && m_path == path && isActive()) {
            placeAt(cursor); return;
        }
        cancelVideoDefer();
        ++m_previewGen; // stale hw probe/decode for previous file dies
        QRect oldGeo = geometry();
        beginSwap();
        stopMovie(); m_genMode = -1; m_isVideo = true; m_isAudio = false; m_path = path; m_name = QFileInfo(path).fileName();
        m_videoThumb = thumb;
        m_vw = m_vh = 0; // never carry previous video's dims (cycle)
        resetTransform();
        // Poster until first frame: mpv still holds the previous
        // file's frame until playFile clears it, and repainting
        // before that showed the old movie at the new size.
        ensureMpv()->clearFrame(); m_mpv->hide();
        m_image->show(); m_bar->show(); m_bar->raise();
        m_bar->frac = 0;
        // Real dims if learned/probed before, else poster aspect:
        // arrow-cycling must land on the same geometry as hover.
        // (Thumb alone can be cell-cropped, leaving black side bars
        // until/unless mpv re-emits a dimension pair.)
        QSize known0 = MpvWidget::knownDims(path);
        if (!known0.isEmpty()) { m_vw = known0.width(); m_vh = known0.height();
                                 resizeToFit(m_vw, m_vh); }
        else if (!thumb.isNull()) resizeToFit(thumb.width(), thumb.height());
        else resizeToFit(854, 480);
        if (!thumb.isNull())
            m_image->setPixmap(thumb.scaled(size(),
                Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        else { m_image->setPixmap(QPixmap()); m_image->setText(m_name); }
        placeAt(cursor);
        // Dims unknown: poster aspect is a guess (cell-cropped thumb
        // or 854x480), and showing it then snapping to the real
        // aspect is the arrow-cycle flicker. Stay hidden -- previous
        // frame cleared right now -- until videoSizeChanged paints
        // once at the final geometry. Known dims show immediately.
        m_videoAwaiting = known0.isEmpty();
        m_videoPlaceholder = m_videoAwaiting;
        if (m_videoAwaiting) {
            // Show the area + properties now; frame/poster swaps
            // in atomically at final aspect when ready. Previous
            // frame already cleared above; dirty its old rect so
            // a smaller placeholder cannot leave a ghost tail.
            m_image->hide();
            m_image->setPixmap(QPixmap()); m_image->setText(QString());
            if (parentWidget()) parentWidget()->update(oldGeo);
            show(); raise();
            if (m_indexLabel && m_indexLabel->isVisible()) m_indexLabel->raise();
            updateInfo();
            if (m_info && m_info->isVisible()) m_info->raise();
            endSwap();
        } else {
            show(); raise();
            endSwap();
        }
        if (scrollingRecently()) {
            // Poster/placeholder only until scroll settles; stop
            // the previous file too, or it keeps decoding hidden.
            m_videoDeferred = true;
            m_mpv->stop();
            qint64 wait = kScrollSettleMs -
                (QDateTime::currentMSecsSinceEpoch() - m_lastScrollMs);
            m_videoStartTimer.start(int(qMax<qint64>(wait, 1)));
            return;
        }
        startVideoPlayback(path);
    }
    void HoverPreview::startVideoPlayback(const QString &path) {
        ensureMpv()->setMuted(!g_soundEnabled);
        QSize known = MpvWidget::knownDims(path);
        bool hwOn = appSettings().value("hwdec", false).toBool();
        if (hwOn && known.isEmpty()) {
            // Probe (Deckard ffprobe ~10ms) so tall video never starts
            // VAAPI: hwdec only inside 2048x1152, else software.
            const quint64 gen = ++m_previewGen;
            auto *w = new QFutureWatcher<QSize>(this);
            connect(w, &QFutureWatcher<QSize>::finished, this,
                    [this, w, path, gen] {
                QSize d = w->result(); w->deleteLater();
                if (m_previewGen.load() != gen || m_path != path ||
                    !m_isVideo || (!isVisible() && !m_videoAwaiting)) return;
                if (!d.isEmpty()) {
                    MpvWidget::rememberDims(path, d);
                    if (m_videoAwaiting) { // exact geometry, one paint
                        m_vw = d.width(); m_vh = d.height();
                        beginSwap();
                        resizeToFit(m_vw, m_vh);
                        if (!m_videoThumb.isNull())
                            m_image->setPixmap(m_videoThumb.scaled(size(),
                                Qt::KeepAspectRatioByExpanding,
                                Qt::SmoothTransformation));
                        m_videoAwaiting = false; m_videoPlaceholder = false;
                        m_image->show();
                        placeAt(m_anchorCursor);
                        show(); raise();
                        endSwap();
                    }
                }
                m_mpv->playFile(path, d);
            });
            w->setFuture(QtConcurrent::run(previewPool(), [path] {
                QProcess proc;
                proc.start(ffmpegHelper("ffprobe"),
                    {"-v", "error", "-select_streams", "v:0",
                     "-show_entries", "stream=width,height",
                     "-of", "csv=p=0", path});
                if (!proc.waitForFinished(3000)) { proc.kill(); return QSize(); }
                QStringList parts = QString::fromUtf8(proc.readAllStandardOutput())
                                        .trimmed().split(',');
                if (parts.size() != 2) return QSize();
                return QSize(parts[0].toInt(), parts[1].toInt());
            }));
        } else m_mpv->playFile(path, known);
    }
    bool HoverPreview::hasContent() const {
        return !m_image->pixmap().isNull() || !m_image->text().isEmpty();
    }
    void HoverPreview::closePreview() {
        cancelVideoDefer();
        stopMovie(); ++m_previewGen;
        if (m_mpv) { m_mpv->stop(); m_mpv->hide(); }
        setUpdatesEnabled(true);
        QRect oldGeo = geometry();
        bool wasVisible = isVisible();
        hide(); m_path.clear(); m_isVideo = false; m_genMode = -1;
        m_videoAwaiting = false; m_videoPlaceholder = false;
        m_dimTimer.stop(); m_moveDimTimer.stop();
        m_scrollDim = false; m_menuDim = false; m_moveDim = false;
        m_moveAnchor = QPoint(-1, -1);
        applyDim();
        // Previous frame absolutely cleared now, not next paint:
        // child overlay + WA_NoSystemBackground can leave the old
        // composite in the backing store until the grid repaints.
        if (wasVisible && parentWidget()) parentWidget()->repaint(oldGeo);
        m_image->show();
        m_image->setPixmap(QPixmap()); m_image->setText(QString());
        m_basePixmap = QPixmap(); m_videoThumb = QPixmap();
        m_bar->hide(); m_indexLabel->text.clear(); m_indexLabel->hide(); m_info->hide(); m_infoKey.clear();
        emit closed();
    }
    void HoverPreview::showEvent(QShowEvent *e) {
        QWidget::showEvent(e);
        makeInputTransparent();
    }
    // Zero input blocking: on X11, give the window an empty input shape so
    // the pointer never sees it at all (WA_TransparentForMouseEvents alone
    // still generates leave events on the window underneath when the
    // preview appears over the cursor). Wayland uses the Qt attribute.
    
void HoverPreview::makeInputTransparent() {
        if (QGuiApplication::platformName() != "xcb") return;
        using ShapeFn = int (*)(void *, unsigned long, int, int, int, void *, int, int, int);
        using FlushFn = int (*)(void *);
        static ShapeFn shape = nullptr;
        static FlushFn flush = nullptr;
        static void *display = nullptr;
        if (!shape) {
            QLibrary xext("libXext.so.6");
            QLibrary x11("libX11.so.6");
            shape = reinterpret_cast<ShapeFn>(xext.resolve("XShapeCombineRectangles"));
            flush = reinterpret_cast<FlushFn>(x11.resolve("XFlush"));
            if (auto *native = qApp->nativeInterface<QNativeInterface::QX11Application>())
                display = native->display();
        }
        if (shape && display) {
            // ShapeInput=2, ShapeSet=0, no rectangles = empty input region
            shape(display, winId(), 2, 0, 0, nullptr, 0, 0, 0);
            if (flush) flush(display);
        }
    }
    bool HoverPreview::isVideo() const { return m_isVideo; }
    // Up (placeholder while loading): input still targets it.
    
bool HoverPreview::isActive() const { return isVisible() || m_videoAwaiting; }
    bool HoverPreview::placeholderShown() const { return m_videoPlaceholder && isVisible(); }
    bool HoverPreview::infoShown() const { return m_info && m_info->isVisible(); }
    void HoverPreview::stopMovie() { if (m_movie) { m_movie->stop(); m_image->setMovie(nullptr); delete m_movie; m_movie = nullptr; } }
    bool HoverPreview::scrubbingRecently() const {
        return m_lastScrubMs &&
               QDateTime::currentMSecsSinceEpoch() - m_lastScrubMs < 3000;
    }
    void HoverPreview::altWheel(int deltaY, bool shift) {
        if (deltaY == 0) return;
        m_lastScrubMs = QDateTime::currentMSecsSinceEpoch();
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
            fprintf(stderr, "[scrub] deltaY=%d shift=%d video=%d gen=%d\n",
                    deltaY, int(shift), int(m_isVideo), m_genMode);
        // deltaY is wheelScrubDelta() output (already reversed):
        // negative advances, positive goes back (video/PDF/text).
        if (m_isVideo) {
            noteUserStep(); // scrub intent: start/resume now
            double step = scrubStep(shift);
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[alt-wheel] deltaY=%d step=%.2f pos=%.2f\n",
                        deltaY, step, m_mpv ? m_mpv->position() : -1.0);
            if (m_mpv) m_mpv->seekRelative(deltaY < 0 ? step : -step);
        } else if (m_genMode == 2) { // PDF page
            m_pdfPage = qMax(1, m_pdfPage + (deltaY > 0 ? -1 : 1));
            showGenerated(m_path, m_anchorCursor, 2, QPixmap(), true);
        } else if (m_genMode == 0) { // text scroll
            m_textLine = qMax(0, m_textLine + (deltaY > 0 ? -3 : 3));
            showGenerated(m_path, m_anchorCursor, 0, QPixmap(), true);
        }
    }
    QString HoverPreview::path() const { return m_path; }
    MpvWidget *HoverPreview::mpv() { return ensureMpv(); }
    double HoverPreview::scrubStep(bool shift) const {
        double dur = m_mpv ? m_mpv->duration() : 0;
        // Settings > Video: % of film length per notch (default
        // 1%), Shift x5, capped so a notch never slams the film.
        double pct = qBound(0.1, g_altScrubPercent, 10.0);
        if (dur <= 0) return shift ? 10.0 : 2.0;
        return dur * qMin(pct * (shift ? 5.0 : 1.0), 25.0) / 100.0;
    }
    void HoverPreview::wheelEvent(QWheelEvent *e) {
        if (!(e->modifiers() & Qt::AltModifier))
            return;
        int dy = wheelScrubDelta(e);
        altWheel(dy, e->modifiers() & Qt::ShiftModifier);
        e->accept();
    }
    void HoverPreview::keyPressEvent(QKeyEvent *e) {
        // Space opens focus (handled by view), never pauses preview.
        if (e->key() == Qt::Key_M &&
            (e->modifiers() & Qt::AltModifier)) toggleMute();
        else if (e->key() == Qt::Key_Escape) closePreview();
        else if (e->key() == Qt::Key_Right) emit stepFile(1);
        else if (e->key() == Qt::Key_Left) emit stepFile(-1);
        else QWidget::keyPressEvent(e);
    }
    QThreadPool *HoverPreview::prefetchPool() {
        static QThreadPool *pool = [] {
            auto *pl = new QThreadPool;
            pl->setMaxThreadCount(2);
            pl->setExpiryTimeout(30000);
            return pl;
        }();
        return pool;
    }
    QThreadPool *HoverPreview::previewPool() {
        static QThreadPool *pool = [] {
            auto *pl = new QThreadPool;
            pl->setMaxThreadCount(2);
            pl->setExpiryTimeout(30000);
            return pl;
        }();
        return pool;
    }
    void HoverPreview::resizeToFit(int w, int h) {
        QSize cap = capSize();
        QSize s = fitSize(QSize(w, h), cap);
        if (!g_previewFill && s.width() < 280) {
            QSize up = QSize(280, 280 * h / qMax(1, w));
            if (up.height() <= cap.height()) s = up;
        }
        ensureMpv()->setFixedSize(s);
        setFixedSize(s);
        if (isVisible()) placeAt(m_anchorCursor);
    }
    void HoverPreview::placeAt(const QPoint &cursorGlobal) {
        QRect oldGeo = geometry();
        bool wasVisible = isVisible();
        m_anchorCursor = cursorGlobal;
        // Child overlay: work in parent (main window) coordinates.
        QPoint cursor = parentWidget() ? parentWidget()->mapFromGlobal(cursorGlobal)
                                       : cursorGlobal;
        QRect avail = bounds();
        if (parentWidget())
            avail = QRect(parentWidget()->mapFromGlobal(avail.topLeft()), avail.size());
        QPoint pos = cursor + QPoint(28, 20);
        if (pos.x() + width() > avail.right())
            pos.setX(cursor.x() - width() - 28); // flip to left of cursor
        if (pos.y() + height() > avail.bottom())
            pos.setY(cursor.y() - height() - 20); // flip above cursor
        pos.setX(qBound(avail.left(), pos.x(), qMax(avail.left(), avail.right() - width())));
        pos.setY(qBound(avail.top(), pos.y(), qMax(avail.top(), avail.bottom() - height())));
        QRect newGeo(pos, size());
        // Alpha follow: moving a visible child makes Qt blit its old
        // composite (image over OLD bg) to the new spot, and a parent
        // repaint clips the child out -- bg inside the box stays
        // shifted by the mouse delta (the warp). Hide-move-show has
        // no composite to blit; dirty old+new and let one paint pass
        // sample the grid at the current position. All synchronous
        // within the mouse event, so no intermediate frame presents.
        if (wasVisible && updatesEnabled() && (alphaContent() || m_videoPlaceholder) &&
            oldGeo != newGeo) {
            hide();
            parentWidget()->update(oldGeo);
            setGeometry(newGeo);
            show();
            raise();
            parentWidget()->update(newGeo);
            update();
        } else {
            setGeometry(newGeo); // move+size atomically, no align frame
        }
        if (m_indexLabel && m_indexLabel->isVisible()) {
            if (m_indexLabel->geometry() != rect())
                m_indexLabel->setGeometry(rect());
            m_indexLabel->raise();
            m_indexLabel->update(m_indexLabel->labelRect());
        }
        updateInfo();
    }
    TerminalPanel::~TerminalPanel() { if (m_shellPid > 0) ::kill(m_shellPid, SIGHUP); }
    void TerminalPanel::toggle(const QString &cwd) {
        if (isVisible()) { hide(); return; }
        show();
        if (m_master < 0) startShell(cwd);
        else cdTo(cwd);
        m_out->setFocus();
    }
    void TerminalPanel::cdTo(const QString &cwd) {
        if (m_master >= 0 && isVisible()) {
            QString cmd = "cd '" + QString(cwd).replace("'", "'\\''") + "'\n";
            ssize_t n = ::write(m_master, cmd.toUtf8().constData(), cmd.toUtf8().size()); (void)n;
        }
    }
    bool TerminalPanel::eventFilter(QObject *, QEvent *e) {
        if (e->type() != QEvent::KeyPress || m_master < 0) return false;
        auto *k = static_cast<QKeyEvent *>(e);
        QByteArray bytes;
        if (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter) bytes = "\r";
        else if (k->key() == Qt::Key_Backspace) bytes = "\x7f";
        else if (k->key() == Qt::Key_Tab) bytes = "\t";
        else if (k->key() == Qt::Key_Up) bytes = "\x1b[A";
        else if (k->key() == Qt::Key_Down) bytes = "\x1b[B";
        else if (k->key() == Qt::Key_Right) bytes = "\x1b[C";
        else if (k->key() == Qt::Key_Left) bytes = "\x1b[D";
        else if (k->modifiers() & Qt::ControlModifier && k->key() >= Qt::Key_A && k->key() <= Qt::Key_Z)
            bytes = QByteArray(1, char(k->key() - Qt::Key_A + 1));
        else bytes = k->text().toUtf8();
        if (!bytes.isEmpty()) { ssize_t n = ::write(m_master, bytes.constData(), bytes.size()); (void)n; }
        return true;
    }
    void TerminalPanel::resizeEvent(QResizeEvent *) {
        if (m_master >= 0) {
            winsize ws{};
            ws.ws_col = ushort(qMax(20, width() / 8));
            ws.ws_row = ushort(qMax(5, height() / 16));
            ioctl(m_master, TIOCSWINSZ, &ws);
        }
    }
    void TerminalPanel::startShell(const QString &cwd) {
        int slave = -1;
        if (openpty(&m_master, &slave, nullptr, nullptr, nullptr) != 0) return;
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            ioctl(slave, TIOCSCTTY, 0);
            dup2(slave, 0); dup2(slave, 1); dup2(slave, 2);
            if (chdir(cwd.toUtf8().constData()) != 0) {}
            setenv("TERM", "xterm-256color", 1);
            const char *shell = getenv("SHELL");
            execl(shell ? shell : "/bin/bash", shell ? shell : "/bin/bash", "-i", nullptr);
            _exit(127);
        }
        m_shellPid = pid;
        ::close(slave);
        auto *notifier = new QSocketNotifier(m_master, QSocketNotifier::Read, this);
        connect(notifier, &QSocketNotifier::activated, this, [this] {
            char buf[8192];
            ssize_t n = ::read(m_master, buf, sizeof(buf));
            if (n <= 0) return;
            QString text = stripAnsi(QByteArray(buf, int(n)));
            m_out->moveCursor(QTextCursor::End);
            m_out->insertPlainText(text);
            m_out->moveCursor(QTextCursor::End);
        });
        resizeEvent(nullptr);
    }
    QString TerminalPanel::stripAnsi(const QByteArray &in) {
        QString out;
        for (int i = 0; i < in.size(); ++i) {
            unsigned char c = in[i];
            if (c == 0x1b) {
                if (i + 1 < in.size() && in[i + 1] == '[') {
                    i += 2;
                    while (i < in.size() && !(in[i] >= '@' && in[i] <= '~')) ++i;
                } else if (i + 1 < in.size() && in[i + 1] == ']') {
                    i += 2;
                    while (i < in.size() && in[i] != 0x07 && !(in[i] == 0x1b)) ++i;
                } else ++i;
                continue;
            }
            if (c == '\r') continue;
            if (c == 0x08) { if (!out.isEmpty()) out.chop(1); continue; }
            out += QChar(c);
        }
        return out;
    }
