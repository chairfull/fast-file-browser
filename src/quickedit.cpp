#include "photon_internal.h"
#include <QImageWriter>

// Ctrl+D quick editor: duplicate + crop/flip/annotate/box.
// See QuickEditOverlay in photon_internal.h.

namespace {
const char *kBtn =
    "QPushButton{color:white;background:#333;border:none;"
    "border-radius:4px;padding:4px 10px;}"
    "QPushButton:checked{background:#2a6db0;}"
    "QPushButton:disabled{color:#777;background:#26262a;}";
QPushButton *barBtn(const QString &text, QWidget *parent) {
    auto *b = new QPushButton(text, parent);
    b->setStyleSheet(kBtn);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}
// Formats we can write back in place. Anything else (gif/svg/
// avif/heic/jxl) edits into a .png duplicate instead of
// destroying animation/vector data under the same name.
// Qt format name for an extension ("" = not writable here).
// "tif" is not a Qt format -- the plugin registers "tiff" --
// and webp/tiff need plugins that may be absent; those edit
// into .png instead of failing on Done.
QString formatForExt(const QString &ext) {
    QString e = ext.toLower();
    QString fmt = e == "tif" ? "tiff" : e;
    static const QStringList ok = {"png", "jpg", "jpeg", "webp",
                                   "bmp", "tiff"};
    if (!ok.contains(fmt)) return {};
    for (const QByteArray &f : QImageWriter::supportedImageFormats())
        if (f.compare(fmt.toLatin1(), Qt::CaseInsensitive) == 0)
            return fmt;
    return {};
}
bool writableExt(const QString &ext) {
    return !formatForExt(ext).isEmpty();
}
QImage decodeFull(const QString &path) {
    QImageReader r(path);
    r.setAutoTransform(true);
    QSize s = r.size();
    if (s.isValid() && qint64(s.width()) * s.height() <=
                           120LL * 1024 * 1024) {
        QImage img = r.read();
        if (!img.isNull()) return img;
    }
    return decodeImage(path, 16384); // ffmpeg/svg fallback
}
bool saveImage(const QImage &img, const QString &path) {
    QString ext = QFileInfo(path).suffix().toLower();
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    QImage out = img;
    int quality = -1;
    if (ext == "jpg" || ext == "jpeg") {
        quality = 92;
        if (out.hasAlphaChannel()) { // flatten on white, not black
            QImage flat(out.size(), QImage::Format_RGB32);
            flat.fill(Qt::white);
            QPainter p(&flat);
            p.drawImage(0, 0, out);
            out = flat;
        }
    } else if (ext == "webp") {
        quality = 90;
    }
    QString fmt = formatForExt(ext);
    if (fmt.isEmpty()) return false;
    if (!out.save(&f, fmt.toLatin1().constData(), quality))
        return false;
    return f.commit();
}
// Reserve the duplicate name atomically (O_EXCL placeholder):
// a file created at that name while editing can then never be
// overwritten by Done, same-format or converted. Returns the
// reserved path, or "" if the folder is not writable.
QString reserveDuplicate(const QString &src) {
    QFileInfo fi(src);
    QString ext = fi.suffix();
    if (!writableExt(ext)) ext = "png";
    for (int n = 2;; ++n) {
        QString cand = QDir(fi.absolutePath())
                           .filePath(fi.completeBaseName() + " (" +
                                     QString::number(n) + ")." + ext);
        int fd = ::open(QFile::encodeName(cand).constData(),
                        O_CREAT | O_EXCL | O_WRONLY, 0644);
        if (fd >= 0) { ::close(fd); return cand; }
        if (errno != EEXIST) return {};
    }
}
// Byte copy into our reserved placeholder.
bool copyInto(const QString &src, const QString &dup) {
    QFile in(src), out(dup);
    if (!in.open(QIODevice::ReadOnly) ||
        !out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    char buf[1 << 20];
    qint64 r;
    while ((r = in.read(buf, sizeof buf)) > 0)
        if (out.write(buf, r) != r) return false;
    return r == 0 && out.flush();
}
} // namespace

QString QuickEditOverlay::duplicatePathFor(const QString &src) {
    QFileInfo fi(src);
    QString base = fi.completeBaseName();
    QString ext = fi.suffix();
    if (!writableExt(ext)) ext = "png";
    for (int n = 2;; ++n) {
        QString cand = QDir(fi.absolutePath())
                           .filePath(base + " (" + QString::number(n) +
                                     ")." + ext);
        if (!QFile::exists(cand) && !QFileInfo(cand).isSymLink())
            return cand;
    }
}

QImage QuickEditOverlay::pixeliseRegion(QImage img, QRect r, int block) {
    r = r.intersected(img.rect());
    if (r.isEmpty() || block < 2) return img;
    QImage region = img.copy(r);
    QSize small(qMax(1, r.width() / block), qMax(1, r.height() / block));
    QImage tiny = region.scaled(small, Qt::IgnoreAspectRatio,
                                Qt::SmoothTransformation);
    QImage big = tiny.scaled(r.size(), Qt::IgnoreAspectRatio,
                             Qt::FastTransformation);
    QPainter p(&img);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.drawImage(r.topLeft(), big);
    return img;
}

QImage QuickEditOverlay::blurRegion(QImage img, QRect r, int radius) {
    r = r.intersected(img.rect());
    if (r.isEmpty() || radius < 1) return img;
    // Separable sliding-window box blur x3 on premultiplied
    // pixels: O(region) per pass regardless of radius.
    QImage region = img.copy(r).convertToFormat(
        QImage::Format_ARGB32_Premultiplied);
    const int w = region.width(), h = region.height();
    QVector<quint32> buf(size_t(w) * h), tmp(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        memcpy(&buf[size_t(y) * w], region.constScanLine(y),
               size_t(w) * 4);
    auto pass = [&](bool horiz) {
        const int n = horiz ? w : h, lines = horiz ? h : w;
        const int stride = horiz ? 1 : w, lineStride = horiz ? w : 1;
        for (int line = 0; line < lines; ++line) {
            quint32 *src = &buf[size_t(line) * lineStride];
            quint32 *dst = &tmp[size_t(line) * lineStride];
            qint64 sum[4] = {0, 0, 0, 0};
            auto add = [&](int i, int sign) {
                quint32 px = src[size_t(qBound(0, i, n - 1)) * stride];
                for (int c = 0; c < 4; ++c)
                    sum[c] += sign * qint64((px >> (c * 8)) & 0xff);
            };
            for (int i = -radius; i <= radius; ++i) add(i, 1);
            const int win = radius * 2 + 1;
            for (int i = 0; i < n; ++i) {
                quint32 px = 0;
                for (int c = 0; c < 4; ++c)
                    px |= quint32((sum[c] + win / 2) / win) << (c * 8);
                dst[size_t(i) * stride] = px;
                add(i - radius, -1);
                add(i + radius + 1, 1);
            }
        }
        buf.swap(tmp);
    };
    for (int i = 0; i < 3; ++i) { pass(true); pass(false); }
    for (int y = 0; y < h; ++y)
        memcpy(region.scanLine(y), &buf[size_t(y) * w], size_t(w) * 4);
    if (img.format() != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(QImage::Format_ARGB32);
    QPainter p(&img);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.drawImage(r.topLeft(), region);
    return img;
}

QuickEditOverlay::QuickEditOverlay(QWidget *p) : QWidget(p) {
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet("QuickEditOverlay{background:transparent;}");
    setMouseTracking(true);
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(12, 8, 12, 8);
    m_bar = new QWidget(this);
    auto *barLay = new QVBoxLayout(m_bar);
    barLay->setContentsMargins(0, 0, 0, 0);
    barLay->setSpacing(6);
    auto *row1 = new QHBoxLayout();
    m_title = new QLabel(this);
    m_title->setStyleSheet("color:white;font-size:15px;");
    row1->addWidget(m_title);
    row1->addStretch(1);
    struct ToolDef { const char *label; Tool tool; };
    for (auto def : {ToolDef{"Pan", Tool::Pan}, {"Crop", Tool::Crop},
                     {"Draw", Tool::Draw}, {"Text", Tool::Text},
                     {"Box", Tool::Box}}) {
        auto *b = barBtn(def.label, this);
        b->setCheckable(true);
        Tool t = def.tool;
        connect(b, &QPushButton::clicked, this, [this, t] { setTool(t); });
        m_toolBtns.push_back(b);
        row1->addWidget(b);
    }
    auto *flipH = barBtn("Flip ↔", this);
    auto *flipV = barBtn("Flip ↕", this);
    connect(flipH, &QPushButton::clicked, this, [this] { flipForTest(true); });
    connect(flipV, &QPushButton::clicked, this, [this] { flipForTest(false); });
    row1->addWidget(flipH);
    row1->addWidget(flipV);
    m_undoBtn = barBtn("↶", this);
    m_redoBtn = barBtn("↷", this);
    connect(m_undoBtn, &QPushButton::clicked, this, [this] { undo(); });
    connect(m_redoBtn, &QPushButton::clicked, this, [this] { redo(); });
    row1->addWidget(m_undoBtn);
    row1->addWidget(m_redoBtn);
    m_discardBtn = barBtn("✕ Discard", this);
    m_doneBtn = barBtn("✓ Done", this);
    m_doneBtn->setStyleSheet(
        "QPushButton{color:white;background:#2a7d3a;border:none;"
        "border-radius:4px;padding:4px 12px;}"
        "QPushButton:disabled{color:#777;background:#26262a;}");
    connect(m_discardBtn, &QPushButton::clicked, this,
            [this] { finish(false); });
    connect(m_doneBtn, &QPushButton::clicked, this,
            [this] { finish(true); });
    row1->addWidget(m_discardBtn);
    row1->addWidget(m_doneBtn);
    barLay->addLayout(row1);
    // Row 2: pending-op controls, only while relevant.
    m_row2 = new QWidget(this);
    auto *row2 = new QHBoxLayout(m_row2);
    row2->setContentsMargins(0, 0, 0, 0);
    row2->addStretch(1);
    for (const QColor &c :
         {QColor(255, 60, 60), QColor(255, 220, 0), QColor(255, 255, 255),
          QColor(0, 0, 0), QColor(60, 140, 255), QColor(60, 220, 90)}) {
        auto *b = new QPushButton(this);
        b->setFixedSize(24, 24);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet(QString("QPushButton{background:%1;border:none;"
                                 "border-radius:4px;}")
                             .arg(c.name()));
        connect(b, &QPushButton::clicked, this,
                [this, c] { m_penColor = c; update(); });
        m_drawWidgets.push_back(b);
        row2->addWidget(b);
    }
    m_pixelBtn = barBtn("Pixelise", this);
    m_blurBtn = barBtn("Blur", this);
    m_pixelBtn->setCheckable(true);
    m_blurBtn->setCheckable(true);
    connect(m_pixelBtn, &QPushButton::clicked, this, [this] {
        m_boxBlur = false; refreshBar(); updateBoxPreview(); update();
    });
    connect(m_blurBtn, &QPushButton::clicked, this, [this] {
        m_boxBlur = true; refreshBar(); updateBoxPreview(); update();
    });
    m_boxWidgets = {m_pixelBtn, m_blurBtn};
    row2->addWidget(m_pixelBtn);
    row2->addWidget(m_blurBtn);
    m_sliderLabel = new QLabel(this);
    m_sliderLabel->setStyleSheet("color:#ccc;");
    row2->addWidget(m_sliderLabel);
    m_slider = new QSlider(Qt::Horizontal, this);
    m_slider->setFixedWidth(180);
    m_slider->setFocusPolicy(Qt::NoFocus);
    connect(m_slider, &QSlider::valueChanged, this, [this](int v) {
        if (m_tool == Tool::Box) { updateBoxPreview(); }
        else m_penSize = v;
        refreshBar();
        update();
    });
    row2->addWidget(m_slider);
    m_cancelBtn = barBtn("Cancel", this);
    m_applyBtn = barBtn("Apply", this);
    m_applyBtn->setStyleSheet(
        "QPushButton{color:white;background:#2a6db0;border:none;"
        "border-radius:4px;padding:4px 12px;}"
        "QPushButton:disabled{color:#777;background:#26262a;}");
    connect(m_cancelBtn, &QPushButton::clicked, this,
            [this] { cancelPending(); refreshBar(); update(); });
    connect(m_applyBtn, &QPushButton::clicked, this,
            [this] { applyPending(); });
    row2->addWidget(m_cancelBtn);
    row2->addWidget(m_applyBtn);
    barLay->addWidget(m_row2);
    lay->addWidget(m_bar);
    lay->addStretch(1);
    m_zoomLabel = new QLabel(this);
    m_zoomLabel->setStyleSheet("color:white;background:rgba(0,0,0,140);"
                               "border-radius:6px;padding:2px 8px;");
    m_zoomLabel->hide();
    hide();
}

void QuickEditOverlay::openEdit(const Entry &e) {
    // Re-open while a session is live: the old duplicate must
    // not orphan. Loaded: discard it now. Still loading: its
    // watcher removes it on the generation mismatch below.
    if (m_active && !m_loading && (m_reserved || m_copied))
        QFile::remove(m_dupPath);
    const quint64 gen = ++m_loadGen;
    m_srcPath = e.path;
    m_dupPath = reserveDuplicate(e.path);
    m_reserved = !m_dupPath.isEmpty();
    if (!m_reserved) // unwritable folder: name only, Done warns
        m_dupPath = duplicatePathFor(e.path);
    m_active = true;
    m_copied = false;
    m_img = QImage();
    m_history.clear();
    m_pos = 0;
    m_dropped = 0;
    m_zoom = 1.0;
    m_pan = QPointF();
    m_tool = Tool::Pan;
    cancelPending();
    m_loading = true;
    m_discardOnLoad = false;
    m_title->setText(QFileInfo(m_dupPath).fileName() + " …");
    if (parentWidget()) {
        QPixmap shot = parentWidget()->grab();
        m_backdrop = shot.scaled(qMax(1, shot.width() / 24),
                                 qMax(1, shot.height() / 24),
                                 Qt::IgnoreAspectRatio,
                                 Qt::FastTransformation);
        setGeometry(parentWidget()->rect());
    }
    g_focusOpen = true; // suppress hover previews underneath
    refreshBar();
    show();
    raise();
    setFocus();
    const QString src = m_srcPath, dup = m_dupPath;
    // Same-format: byte copy first (Done with no edits keeps an
    // exact duplicate). Converted format: decode only, the .png
    // is written on Done.
    const bool reserved = m_reserved;
    const bool copyBytes = reserved &&
        QFileInfo(src).suffix().compare(QFileInfo(dup).suffix(),
                                        Qt::CaseInsensitive) == 0;
    auto *watcher = new QFutureWatcher<QPair<bool, QImage>>(this);
    connect(watcher, &QFutureWatcher<QPair<bool, QImage>>::finished,
            this, [this, watcher, gen, copyBytes, dup, reserved] {
                auto res = watcher->result();
                watcher->deleteLater();
                if (gen != m_loadGen) {
                    // Superseded by a re-open: remove our
                    // reserved duplicate, never orphan it.
                    if (reserved) QFile::remove(dup);
                    return;
                }
                m_loading = false;
                m_copied = copyBytes && res.first;
                if (m_discardOnLoad || res.second.isNull()) {
                    if (m_reserved || m_copied)
                        QFile::remove(m_dupPath);
                    m_copied = m_reserved = m_active = false;
                    hide();
                    g_focusOpen = false;
                    emit closed(m_dupPath, false);
                    return;
                }
                m_img = res.second;
                m_history = {m_img};
                m_pos = 0;
                m_penSize = qBound(2, m_img.width() / 200, 40);
                m_title->setText(QFileInfo(m_dupPath).fileName());
                refreshBar();
                update();
            });
    watcher->setFuture(QtConcurrent::run([src, dup, copyBytes] {
        bool copied = false;
        if (copyBytes) copied = copyInto(src, dup);
        QImage img = decodeFull(copied ? dup : src);
        return qMakePair(copied, img);
    }));
}

QRectF QuickEditOverlay::shownRect() const {
    if (m_img.isNull()) return {};
    int top = m_bar->geometry().bottom() + 8;
    QSize avail(width() - 24, height() - top - 12);
    QSize fit = m_img.size().scaled(avail, Qt::KeepAspectRatio);
    QSizeF shown(fit.width() * m_zoom, fit.height() * m_zoom);
    QPointF origin((width() - shown.width()) / 2 + m_pan.x(),
                   top + (avail.height() - shown.height()) / 2 + m_pan.y());
    return QRectF(origin, shown);
}
QPointF QuickEditOverlay::toImage(QPointF screen) const {
    QRectF r = shownRect();
    if (r.isEmpty()) return {};
    return QPointF((screen.x() - r.x()) / r.width() * m_img.width(),
                   (screen.y() - r.y()) / r.height() * m_img.height());
}
QPointF QuickEditOverlay::toScreen(QPointF image) const {
    QRectF r = shownRect();
    return QPointF(r.x() + image.x() / m_img.width() * r.width(),
                   r.y() + image.y() / m_img.height() * r.height());
}

bool QuickEditOverlay::hasPending() const {
    switch (m_tool) {
    case Tool::Crop: return m_crop.isValid() &&
        m_crop.size() != QSizeF(m_img.size());
    case Tool::Draw:
    case Tool::Text: return !m_strokes.isEmpty() || !m_texts.isEmpty();
    case Tool::Box: return m_box.isValid() && !m_box.isEmpty();
    case Tool::Pan: return m_flipH || m_flipV;
    }
    return false;
}
void QuickEditOverlay::cancelPending() {
    m_crop = QRectF();
    m_flipH = m_flipV = false;
    m_strokes.clear();
    m_texts.clear();
    m_box = QRectF();
    m_boxPreview = QImage();
}
void QuickEditOverlay::setTool(Tool t) {
    if (t == m_tool) return;
    cancelPending(); // one pending op at a time
    m_tool = t;
    if (t == Tool::Crop && !m_img.isNull()) {
        double mx = m_img.width() * 0.05, my = m_img.height() * 0.05;
        m_crop = QRectF(mx, my, m_img.width() - 2 * mx,
                        m_img.height() - 2 * my);
    }
    refreshBar();
    update();
}
void QuickEditOverlay::refreshBar() {
    const Tool tools[] = {Tool::Pan, Tool::Crop, Tool::Draw,
                          Tool::Text, Tool::Box};
    for (int i = 0; i < m_toolBtns.size(); ++i)
        m_toolBtns[i]->setChecked(tools[i] == m_tool);
    bool draw = m_tool == Tool::Draw || m_tool == Tool::Text;
    for (QWidget *w : m_drawWidgets) w->setVisible(draw);
    for (QWidget *w : m_boxWidgets) w->setVisible(m_tool == Tool::Box);
    m_pixelBtn->setChecked(!m_boxBlur);
    m_blurBtn->setChecked(m_boxBlur);
    bool slider = draw || m_tool == Tool::Box;
    m_slider->setVisible(slider);
    m_sliderLabel->setVisible(slider);
    if (m_tool == Tool::Box) {
        QSignalBlocker block(m_slider);
        if (m_boxBlur) {
            m_slider->setRange(2, 60);
            if (m_slider->value() < 2 || m_slider->value() > 60)
                m_slider->setValue(16);
            m_sliderLabel->setText(
                QString("Blur %1").arg(m_slider->value()));
        } else {
            m_slider->setRange(4, 64);
            if (m_slider->value() < 4) m_slider->setValue(16);
            m_sliderLabel->setText(
                QString("Pixel %1").arg(m_slider->value()));
        }
    } else if (draw) {
        QSignalBlocker block(m_slider);
        m_slider->setRange(1, 60);
        m_slider->setValue(m_penSize);
        m_sliderLabel->setText(QString("Size %1").arg(m_penSize));
    }
    m_row2->setVisible(slider || hasPending());
    m_applyBtn->setEnabled(hasPending());
    m_cancelBtn->setEnabled(hasPending());
    m_undoBtn->setEnabled(m_pos > 0);
    m_redoBtn->setEnabled(m_pos + 1 < m_history.size());
    m_doneBtn->setEnabled(!m_loading);
    m_zoomLabel->setText(QString("%1%").arg(int(m_zoom * 100)));
    m_zoomLabel->adjustSize();
    m_zoomLabel->move(width() - m_zoomLabel->width() - 16,
                      m_bar->geometry().bottom() + 12);
    m_zoomLabel->setVisible(!m_img.isNull());
    m_zoomLabel->raise();
}

void QuickEditOverlay::pushHistory(QImage img) {
    m_history.resize(m_pos + 1); // drop redo branch
    m_history.push_back(img);
    ++m_pos;
    // Bound undo RAM: drop oldest past ~256MB of pixels.
    auto bytes = [](const QImage &i) {
        return qint64(i.width()) * i.height() * 4;
    };
    qint64 total = 0;
    for (const QImage &i : m_history) total += bytes(i);
    while (total > 256LL * 1024 * 1024 && m_history.size() > 2) {
        total -= bytes(m_history.first());
        m_history.removeFirst();
        --m_pos;
        ++m_dropped;
    }
    m_img = img;
}
void QuickEditOverlay::undo() {
    if (m_pos <= 0) return;
    cancelPending();
    m_img = m_history[--m_pos];
    refreshBar();
    update();
}
void QuickEditOverlay::redo() {
    if (m_pos + 1 >= m_history.size()) return;
    cancelPending();
    m_img = m_history[++m_pos];
    refreshBar();
    update();
}
void QuickEditOverlay::flipForTest(bool horiz) {
    if (m_img.isNull()) return;
    setTool(Tool::Pan);
    if (horiz) m_flipH = !m_flipH;
    else m_flipV = !m_flipV;
    refreshBar();
    update();
}
void QuickEditOverlay::setCropForTest(QRect r) {
    setTool(Tool::Crop);
    m_crop = QRectF(r);
    refreshBar();
    update();
}
void QuickEditOverlay::boxForTest(QRect r, bool blur, int amount) {
    setTool(Tool::Box);
    m_box = QRectF(r);
    m_boxBlur = blur;
    refreshBar();
    m_slider->setValue(amount);
    updateBoxPreview();
    refreshBar();
    update();
}
void QuickEditOverlay::strokeForTest(QVector<QPointF> pts) {
    setTool(Tool::Draw);
    m_strokes.push_back(pts);
    refreshBar();
    update();
}
void QuickEditOverlay::updateBoxPreview() {
    m_boxPreview = QImage();
    if (m_img.isNull() || !m_box.isValid() || m_box.isEmpty()) return;
    QRect r = m_box.toRect().intersected(m_img.rect());
    if (r.isEmpty()) return;
    QImage effected = m_boxBlur
        ? blurRegion(m_img, r, m_slider->value())
        : pixeliseRegion(m_img, r, m_slider->value());
    m_boxPreview = effected.copy(r);
}
void QuickEditOverlay::applyPending() {
    if (m_img.isNull() || !hasPending()) return;
    QImage out = m_img;
    if (m_tool == Tool::Crop) {
        QRect r = m_crop.toRect().intersected(m_img.rect());
        if (r.isEmpty()) return;
        out = m_img.copy(r);
        m_zoom = 1.0;
        m_pan = QPointF();
    } else if (m_tool == Tool::Pan) { // pending flip
        out = m_img.mirrored(m_flipH, m_flipV);
    } else if (m_tool == Tool::Box) {
        QRect r = m_box.toRect().intersected(m_img.rect());
        out = m_boxBlur ? blurRegion(m_img, r, m_slider->value())
                        : pixeliseRegion(m_img, r, m_slider->value());
    } else { // Draw/Text annotate
        out = m_img.convertToFormat(QImage::Format_ARGB32);
        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(m_penColor, m_penSize, Qt::SolidLine, Qt::RoundCap,
                 Qt::RoundJoin);
        p.setPen(pen);
        for (const auto &stroke : m_strokes)
            if (stroke.size() == 1)
                p.drawPoint(stroke.first());
            else
                p.drawPolyline(stroke.constData(), stroke.size());
        QFont font = p.font();
        font.setPixelSize(qMax(12, m_penSize * 4));
        font.setBold(true);
        p.setFont(font);
        for (const TextItem &t : m_texts) p.drawText(t.pos, t.text);
    }
    cancelPending();
    pushHistory(out);
    if (m_tool == Tool::Crop) setTool(Tool::Pan);
    refreshBar();
    update();
}
void QuickEditOverlay::finish(bool keep) {
    if (m_loading) {
        if (!keep) { m_discardOnLoad = true; hide(); }
        return;
    }
    // Unapplied pending op is dropped, never silently baked.
    cancelPending();
    bool kept = false;
    if (keep) {
        // No reservation (folder was unwritable at open): claim
        // a fresh name now rather than overwrite whatever may
        // have appeared at the unreserved one.
        if (!m_reserved && !m_copied) {
            QString fresh = reserveDuplicate(m_srcPath);
            if (!fresh.isEmpty()) {
                m_dupPath = fresh;
                m_reserved = true;
                m_title->setText(QFileInfo(m_dupPath).fileName());
            }
        }
        bool dirty = (m_pos + m_dropped) != 0;
        kept = m_copied && !dirty
                   ? true
                   : (m_reserved && saveImage(m_img, m_dupPath));
        if (!kept) {
            // Stay open: closing here would lose the edit with
            // no retry. Non-modal so the editor stays usable.
            if (!m_warnBox) {
                m_warnBox = new QMessageBox(
                    QMessageBox::Warning, "Photon", QString(),
                    QMessageBox::Ok, this);
                m_warnBox->setModal(false);
            }
            m_warnBox->setText("Could not save " + m_dupPath);
            m_warnBox->show();
            m_warnBox->raise();
            return;
        }
    } else if (m_reserved || m_copied) {
        QFile::remove(m_dupPath);
    }
    if (m_warnBox) m_warnBox->hide();
    m_active = m_reserved = m_copied = false;
    hide();
    g_focusOpen = false;
    emit closed(m_dupPath, kept);
}

void QuickEditOverlay::paintEvent(QPaintEvent *) {
    QPainter p(this);
    if (!m_backdrop.isNull())
        p.drawPixmap(rect(), m_backdrop);
    p.fillRect(rect(), QColor(0, 0, 0, 165));
    if (m_img.isNull()) {
        p.setPen(Qt::white);
        p.drawText(rect(), Qt::AlignCenter, "Loading…");
        return;
    }
    QRectF shown = shownRect();
    // Checkerboard under alpha, clipped to the image.
    p.save();
    p.setClipRect(shown);
    const int cell = 12;
    // Intersect with viewport: zoomed shown can be 20x the widget
    // (millions of off-screen tiles). Align start to shown origin
    // so the checker phase does not shift while panning.
    const QRect vis = shown.toRect().intersected(rect());
    const int x0 = int(shown.left()) +
        qMax(0, (vis.left() - int(shown.left())) / cell) * cell;
    const int y0 = int(shown.top()) +
        qMax(0, (vis.top() - int(shown.top())) / cell) * cell;
    for (int y = y0; y < vis.bottom() + 1; y += cell)
        for (int x = x0; x < vis.right() + 1; x += cell)
            if (((x / cell) + (y / cell)) % 2 == 0)
                p.fillRect(x, y, cell, cell, QColor(90, 90, 96));
            else
                p.fillRect(x, y, cell, cell, QColor(60, 60, 66));
    p.restore();
    p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 4);
    if (m_flipH || m_flipV) {
        p.save();
        p.translate(shown.center());
        p.scale(m_flipH ? -1 : 1, m_flipV ? -1 : 1);
        p.translate(-shown.center());
        p.drawImage(shown, m_img);
        p.restore();
    } else {
        p.drawImage(shown, m_img);
    }
    auto imgRectToScreen = [&](QRectF r) {
        return QRectF(toScreen(r.topLeft()), toScreen(r.bottomRight()));
    };
    if (m_tool == Tool::Crop && m_crop.isValid()) {
        QRectF cr = imgRectToScreen(m_crop);
        p.save();
        QRegion dim = QRegion(rect()) - QRegion(cr.toRect());
        p.setClipRegion(dim);
        p.fillRect(rect(), QColor(0, 0, 0, 140));
        p.restore();
        p.setPen(QPen(QColor(80, 200, 255), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(cr);
        p.setBrush(QColor(80, 200, 255));
        p.setPen(Qt::NoPen);
        const QPointF pts[8] = {
            cr.topLeft(), {cr.center().x(), cr.top()}, cr.topRight(),
            {cr.right(), cr.center().y()}, cr.bottomRight(),
            {cr.center().x(), cr.bottom()}, cr.bottomLeft(),
            {cr.left(), cr.center().y()}};
        for (const QPointF &pt : pts)
            p.drawRect(QRectF(pt.x() - 5, pt.y() - 5, 10, 10));
        p.setPen(Qt::white);
        p.drawText(cr.topLeft() + QPointF(6, -8),
                   QString("%1×%2").arg(int(m_crop.width()))
                       .arg(int(m_crop.height())));
    }
    if ((m_tool == Tool::Draw || m_tool == Tool::Text) &&
        (!m_strokes.isEmpty() || !m_texts.isEmpty())) {
        double scale = shown.width() / m_img.width();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(m_penColor, qMax(1.0, m_penSize * scale),
                      Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        for (const auto &stroke : m_strokes) {
            QVector<QPointF> pts;
            for (const QPointF &pt : stroke) pts.push_back(toScreen(pt));
            if (pts.size() == 1) p.drawPoint(pts.first());
            else if (!pts.isEmpty())
                p.drawPolyline(pts.constData(), pts.size());
        }
        QFont font = p.font();
        font.setPixelSize(qMax(10, int(m_penSize * 4 * scale)));
        font.setBold(true);
        p.setFont(font);
        for (const TextItem &t : m_texts)
            p.drawText(toScreen(t.pos), t.text);
    }
    if (m_tool == Tool::Box && m_box.isValid() && !m_box.isEmpty()) {
        QRectF br = imgRectToScreen(m_box);
        if (!m_boxPreview.isNull()) p.drawImage(br, m_boxPreview);
        p.setPen(QPen(QColor(255, 200, 60), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(br);
    }
}

int QuickEditOverlay::cropHandleAt(QPointF screen) const {
    if (!m_crop.isValid()) return -1;
    QRectF cr(toScreen(m_crop.topLeft()), toScreen(m_crop.bottomRight()));
    const QPointF pts[8] = {
        cr.topLeft(), {cr.center().x(), cr.top()}, cr.topRight(),
        {cr.right(), cr.center().y()}, cr.bottomRight(),
        {cr.center().x(), cr.bottom()}, cr.bottomLeft(),
        {cr.left(), cr.center().y()}};
    for (int i = 0; i < 8; ++i)
        if (QRectF(pts[i].x() - 9, pts[i].y() - 9, 18, 18).contains(screen))
            return i;
    return cr.contains(screen) ? 8 : -1;
}

void QuickEditOverlay::mousePressEvent(QMouseEvent *e) {
    if (m_img.isNull() || (e->button() != Qt::LeftButton &&
                               e->button() != Qt::MiddleButton))
        return;
    setFocus();
    m_dragStart = e->pos();
    m_panStart = m_pan;
    m_dragging = true;
    m_panning = e->button() == Qt::MiddleButton ||
                m_tool == Tool::Pan;
    if (m_panning) return;
    QPointF img = toImage(e->pos());
    if (m_tool == Tool::Crop) {
        m_cropDrag = cropHandleAt(e->pos());
        m_cropStart = img;
        if (m_cropDrag < 0) { // start a fresh crop rect
            m_crop = QRectF(img, QSizeF(1, 1));
            m_cropDrag = 4; // drag bottom-right
        }
    } else if (m_tool == Tool::Draw) {
        m_drawing = true;
        m_strokes.push_back({img});
    } else if (m_tool == Tool::Text) {
        bool ok = false;
        QString text = QInputDialog::getText(this, "Text", "Text:",
                                             QLineEdit::Normal, "", &ok);
        if (ok && !text.isEmpty()) m_texts.push_back({img, text});
        m_dragging = false;
        refreshBar();
        update();
    } else if (m_tool == Tool::Box) {
        m_box = QRectF(img, QSizeF(1, 1));
        m_boxPreview = QImage();
    }
}
void QuickEditOverlay::mouseMoveEvent(QMouseEvent *e) {
    if (!m_dragging || m_img.isNull()) return;
    if (m_panning) {
        m_pan = m_panStart + (QPointF(e->pos()) - m_dragStart);
        update();
        return;
    }
    QPointF img = toImage(e->pos());
    img.setX(qBound(0.0, img.x(), double(m_img.width())));
    img.setY(qBound(0.0, img.y(), double(m_img.height())));
    if (m_tool == Tool::Crop && m_cropDrag >= 0) {
        if (m_cropDrag == 8) { // move whole rect
            QPointF d = img - m_cropStart;
            m_crop.translate(d);
            m_cropStart = img;
            m_crop.moveLeft(qBound(0.0, m_crop.left(),
                                   m_img.width() - m_crop.width()));
            m_crop.moveTop(qBound(0.0, m_crop.top(),
                                  m_img.height() - m_crop.height()));
        } else {
            // Handles: 0 TL 1 T 2 TR 3 R 4 BR 5 B 6 BL 7 L
            double l = m_crop.left(), t = m_crop.top();
            double r = m_crop.right(), b = m_crop.bottom();
            if (m_cropDrag == 0 || m_cropDrag == 6 || m_cropDrag == 7)
                l = qMin(img.x(), r - 4);
            if (m_cropDrag == 2 || m_cropDrag == 3 || m_cropDrag == 4)
                r = qMax(img.x(), l + 4);
            if (m_cropDrag == 0 || m_cropDrag == 1 || m_cropDrag == 2)
                t = qMin(img.y(), b - 4);
            if (m_cropDrag == 4 || m_cropDrag == 5 || m_cropDrag == 6)
                b = qMax(img.y(), t + 4);
            m_crop = QRectF(QPointF(l, t), QPointF(r, b));
        }
        refreshBar();
    } else if (m_tool == Tool::Draw && m_drawing &&
               !m_strokes.isEmpty()) {
        m_strokes.last().push_back(img);
    } else if (m_tool == Tool::Box) {
        m_box.setBottomRight(img);
    }
    update();
}
void QuickEditOverlay::mouseReleaseEvent(QMouseEvent *) {
    if (m_tool == Tool::Box && m_dragging && !m_panning) {
        m_box = m_box.normalized().intersected(
            QRectF(QPointF(0, 0), QSizeF(m_img.size())));
        updateBoxPreview();
        refreshBar();
    }
    if (m_tool == Tool::Draw) refreshBar();
    m_dragging = m_panning = m_drawing = false;
    m_cropDrag = -1;
    update();
}
void QuickEditOverlay::wheelEvent(QWheelEvent *e) {
    if (m_img.isNull()) return;
    double old = m_zoom;
    m_zoom = qBound(0.1, m_zoom * (e->angleDelta().y() > 0 ? 1.15 : 0.87),
                    20.0);
    // Cursor-centred, like focus.
    QRectF shown = shownRect();
    QPointF c = shown.center() - m_pan; // centre at pan 0, approx:
    // shownRect already includes pan; recover unpanned centre:
    c = QPointF(width() / 2.0,
                (m_bar->geometry().bottom() + 8 + height() - 12) / 2.0);
    QPointF cur = e->position();
    m_pan = cur - c - (cur - c - m_pan) * (m_zoom / old);
    refreshBar();
    update();
}
void QuickEditOverlay::keyPressEvent(QKeyEvent *e) {
    bool ctrl = e->modifiers() & Qt::ControlModifier;
    if (ctrl && e->key() == Qt::Key_Z) {
        if (e->modifiers() & Qt::ShiftModifier) redo();
        else undo();
    } else if (ctrl && e->key() == Qt::Key_Y) {
        redo();
    } else if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        if (hasPending()) applyPending();
    } else if (e->key() == Qt::Key_Escape) {
        if (hasPending()) { cancelPending(); refreshBar(); update(); }
        else finish(true);
    } else if (e->key() == Qt::Key_Q) {
        flipForTest(true);
    } else if (e->key() == Qt::Key_W) {
        flipForTest(false);
    } else {
        QWidget::keyPressEvent(e);
    }
}
void QuickEditOverlay::resizeEvent(QResizeEvent *) { refreshBar(); }
