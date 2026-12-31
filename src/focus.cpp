#include "photon_internal.h"

    QVector<PlacesPanel::PlaceRow> PlacesPanel::gatherPlaces() {
        QVector<PlaceRow> rows;
        QSet<QString> seen;
        auto header = [&rows](const QString &text) {
            rows.push_back({true, text, {}, {}});
        };
        auto add = [&rows, &seen](const QString &label, const QString &path, const QString &icon) {
            if (path.isEmpty() || seen.contains(path) || !QFileInfo(path).isDir()) return;
            seen.insert(path);
            rows.push_back({false, label, path, icon});
        };
        header("PLACES");
        add("Home", QDir::homePath(), "⌂");
        using SP = QStandardPaths;
        add("Desktop", SP::writableLocation(SP::DesktopLocation), "▦");
        add("Documents", SP::writableLocation(SP::DocumentsLocation), "▤");
        add("Downloads", SP::writableLocation(SP::DownloadLocation), "↓");
        add("Pictures", SP::writableLocation(SP::PicturesLocation), "▧");
        add("Music", SP::writableLocation(SP::MusicLocation), "♪");
        add("Videos", SP::writableLocation(SP::MoviesLocation), "▶");
        QDir().mkpath(FileView::trashFilesDir());
        add("Trash", FileView::trashFilesDir(), "♻");
        add("Root", "/", "⬢");
        rows.push_back({false, "Pinboard", "photon://pinboard", "📌"}); // virtual folder

        // KDE/Dolphin bookmarks, shared with the rest of Plasma.
        QVector<QPair<QString, QString>> bookmarks;
        QFile xbel(QDir::homePath() + "/.local/share/user-places.xbel");
        if (xbel.open(QIODevice::ReadOnly)) {
            QXmlStreamReader xml(&xbel);
            QString href, title;
            while (!xml.atEnd()) {
                xml.readNext();
                if (xml.isStartElement() && xml.name() == QLatin1String("bookmark")) {
                    href = xml.attributes().value("href").toString();
                    title.clear();
                } else if (xml.isStartElement() && xml.name() == QLatin1String("title")) {
                    title = xml.readElementText();
                } else if (xml.isEndElement() && xml.name() == QLatin1String("bookmark")) {
                    QUrl url(href);
                    if (url.isLocalFile() && !title.isEmpty())
                        bookmarks.push_back({title, url.toLocalFile()});
                }
            }
        }
        bool anyBookmark = false;
        for (auto &b : bookmarks) if (!seen.contains(b.second) && QFileInfo(b.second).isDir()) anyBookmark = true;
        if (anyBookmark) {
            header("BOOKMARKS");
            for (auto &b : bookmarks) add(b.first, b.second, "★");
        }

        // SiriKali / FUSE encrypted mounts (gocryptfs, CryFS, EncFS, sshfs).
        QVector<QPair<QString, QString>> fuseMounts;
        QFile mounts("/proc/mounts");
        if (mounts.open(QIODevice::ReadOnly)) {
            for (const QByteArray &line : mounts.readAll().split('\n')) {
                QStringList parts = QString::fromUtf8(line).split(' ');
                if (parts.size() < 3) continue;
                QString fstype = parts[2];
                if (!fstype.startsWith("fuse.")) continue;
                QString mp = parts[1];
                mp.replace("\\040", " ").replace("\\011", "\t");
                QString label = QFileInfo(mp).fileName();
                fuseMounts.push_back({label.isEmpty() ? mp : label, mp});
            }
        }
        if (!fuseMounts.isEmpty()) {
            header("ENCRYPTED MOUNTS");
            for (auto &m : fuseMounts) add(m.first, m.second, "🔒");
        }

        header("DEVICES");
        for (const QStorageInfo &vol : QStorageInfo::mountedVolumes()) {
            if (!vol.isReady() || !vol.isValid()) continue;
            QString root = vol.rootPath();
            QString fstype = QString::fromUtf8(vol.fileSystemType());
            static const QStringList skipFs = {"tmpfs","devtmpfs","squashfs","overlay","proc",
                                               "sysfs","cgroup","cgroup2","debugfs","tracefs",
                                               "securityfs","pstore","bpf","configfs","fusectl",
                                               "mqueue","hugetlbfs","ramfs","autofs","binfmt_misc"};
            if (skipFs.contains(fstype) || fstype.startsWith("fuse.")) continue;
            if (root.startsWith("/snap") || root.startsWith("/boot") ||
                (root.startsWith("/run/") && !root.startsWith("/run/media"))) continue;
            // Real drives only: root, removable-media mounts, /mnt, or a
            // shallow /dev-backed mount. Skips bind-mount noise.
            QString device = QString::fromUtf8(vol.device());
            bool plausible = root == "/" || root.startsWith("/media/") ||
                             root.startsWith("/run/media/") || root.startsWith("/mnt/") ||
                             (device.startsWith("/dev/") && root.count('/') <= 2);
            if (!plausible) continue;
            QString label = vol.displayName();
            if (label.isEmpty() || label == root) label = root;
            if (vol.bytesTotal() > 0)
                label += QString("  (%1 free)").arg(humanSize(vol.bytesAvailable()));
            add(label, root, "💾");
        }
        return rows;
    }
    void PlacesPanel::populate(const QVector<PlaceRow> &rows) {
        clear();
        for (const PlaceRow &r : rows) {
            if (r.header) {
                auto *it = new QListWidgetItem(r.text, this);
                it->setFlags(Qt::NoItemFlags);
                QFont f = it->font(); f.setBold(true); f.setPointSize(9); it->setFont(f);
                it->setForeground(QColor(140, 140, 150));
            } else {
                auto *it = new QListWidgetItem(r.icon + "  " + r.text, this);
                it->setData(Qt::UserRole, r.path);
                it->setToolTip(r.path == "photon://pinboard" ? QString("Pinned files (Ctrl+B)")
                                                             : r.path);
            }
        }
        applyHighlight();
    }
    void PlacesPanel::applyHighlight() {
        for (int i = 0; i < count(); ++i) {
            auto *it = item(i);
            if (it->data(Qt::UserRole).toString() == m_highlightPath) {
                setCurrentItem(it);
                return;
            }
        }
        clearSelection();
    }
    // Coalesce event bursts (UDisks2 PropertiesChanged fires for SMART,
    // jobs, temps...): one gatherPlaces per burst, not one per signal.
    
void PlacesPanel::queueRefresh() {
        if (m_refreshQueued) return;
        m_refreshQueued = true;
        QTimer::singleShot(200, this, [this] { m_refreshQueued = false; refresh(); });
    }
    void PlacesPanel::refresh() {
        quint64 gen = ++m_refreshGen;
        auto *watcher = new QFutureWatcher<QVector<PlaceRow>>(this);
        connect(watcher, &QFutureWatcher<QVector<PlaceRow>>::finished, this,
                [this, watcher, gen] {
                    QVector<PlaceRow> rows = watcher->result();
                    watcher->deleteLater();
                    if (gen != m_refreshGen) return; // newer refresh pending
                    populate(rows);
                });
        watcher->setFuture(QtConcurrent::run([] { return gatherPlaces(); }));
    }
    void PlacesPanel::highlight(const QString &path) {
        m_highlightPath = path;
        applyHighlight();
    }
    void HueStrip::paintEvent(QPaintEvent *) {
        QPainter p(this);
        for (int x = 0; x < width(); ++x) {
            p.setPen(QColor::fromHsvF(float(x) / qMax(1, width()), 0.85f, 0.95f));
            p.drawLine(x, 0, x, height());
        }
    }
    void HueStrip::mousePressEvent(QMouseEvent *e) { pick(e); }
    void HueStrip::mouseMoveEvent(QMouseEvent *e) { if (e->buttons()) pick(e); }
    void HueStrip::pick(QMouseEvent *e) {
        emit huePicked(qBound(0.0f, float(e->pos().x()) / qMax(1, width()), 0.999f));
    }
    void ColorPopup::hideEvent(QHideEvent *e) {
        g_colorPopupOpen = false;
        QWidget::hideEvent(e);
    }
    float ColorPopup::amount() const { return m_amount->value() / 100.0f; }
    void PhotonHighlighter::highlightBlock(const QString &text) {
        auto fmt = [](const QColor &c) { QTextCharFormat f; f.setForeground(c); return f; };
        QColor kw = dark ? QColor(200,140,255) : QColor(120,40,180);
        QColor str = dark ? QColor(240,200,120) : QColor(160,100,10);
        QColor num = dark ? QColor(255,160,120) : QColor(190,80,20);
        QColor com = QColor(120,130,120);
        static const QRegularExpression kwRe(
            "\\b(if|else|for|while|return|function|func|var|let|const|class|struct|enum|import|from|include|public|private|static|void|int|float|double|bool|true|false|null|nullptr|new|delete|switch|case|break|continue|def|print|extends|signal|await|async|yield|in|of|not|and|or)\\b");
        static const QRegularExpression strRe("\"[^\"]*\"|'[^']*'|`[^`]*`");
        static const QRegularExpression numRe("\\b[0-9][0-9.]*\\b");
        for (auto m : kwRe.globalMatch(text)) setFormat(m.capturedStart(), m.capturedLength(), fmt(kw));
        for (auto m : numRe.globalMatch(text)) setFormat(m.capturedStart(), m.capturedLength(), fmt(num));
        for (auto m : strRe.globalMatch(text)) setFormat(m.capturedStart(), m.capturedLength(), fmt(str));
        QString t = text.trimmed();
        if (t.startsWith("//") || t.startsWith("#") || t.startsWith("/*") || t.startsWith("*"))
            setFormat(0, text.size(), fmt(com));
    }
    void MultiFocusCanvas::setItems(const QVector<Entry> &entries) {
        clearItems();
        ++m_gen;
        // No count cap: 2264 selected = 2264 shown. Eager decode
        // only for small sets; huge sets decode visible-first,
        // bounded in flight + bounded cache (evictDecoded).
        const int n = int(entries.size());
        const int maxDim = n <= 12 ? 1280 : n <= 48 ? 640 : 256;
        m_items.reserve(n);
        for (int i = 0; i < n; ++i) {
            Item it;
            it.e = entries[i];
            if (!it.e.thumb.isNull()) {
                it.img = it.e.thumb.toImage();
                it.decodedDim = qMax(it.img.width(), it.img.height());
            }
            // Canvas needs path/name/kind only; copied thumbs,
            // embeddings, cell pixmaps x2264 are pure RAM.
            it.e.thumb = QPixmap();
            it.e.cellCache = QPixmap();
            it.e.labelCache = QPixmap();
            it.e.dinoEmb.clear(); it.e.clipEmb.clear();
            it.e.faceEmbs.clear(); it.e.colorHist.clear();
            it.e.ocrText.clear();
            m_items.push_back(it);
        }
        m_overlap = false;
        m_fade = 0;
        m_userMoved = false;
        layout();
        fit();
        if (n <= 256)
            for (int i = 0; i < n; ++i) decodeItem(i, maxDim);
        else
            queueDecodeCheck();
        layoutMpv();
        update();
    }
    void MultiFocusCanvas::decodeItem(int i, int maxDim) {
        if (i < 0 || i >= m_items.size() || m_items[i].decodeReq)
            return;
        m_items[i].decodeReq = true;
        ++m_decodeInFlight;
        const quint64 gen = m_gen;
        const QString path = m_items[i].e.path;
        const Kind kind = m_items[i].e.kind;
        auto *w = new QFutureWatcher<QImage>(this);
        m_decodeWatchers.push_back(w);
        auto done = std::make_shared<std::atomic<bool>>(false);
        auto finish = [this, w, gen, i, maxDim, done] {
            if (done->exchange(true)) return; // finished + canceled
            QImage img = w->isCanceled() ? QImage() : w->result();
            m_decodeWatchers.removeAll(w);
            w->deleteLater();
            --m_decodeInFlight;
            if (gen != m_gen || i >= m_items.size()) {
                // Stale batch drained: refill the current set
                // (its cap was held by these, see clearItems).
                if (m_decodeInFlight < 16) queueDecodeCheck();
                return;
            }
            m_items[i].decodeReq = false;
            // Mark attempted dim even on failure: no retry loop.
            m_items[i].decodedDim = qMax(m_items[i].decodedDim,
                                         maxDim);
            if (!img.isNull()) {
                double oldA = aspect(m_items[i]);
                m_items[i].img = img;
                m_items[i].cache = QPixmap();
                m_items[i].lastUsed = ++m_useSeq;
                // Aspect learned: repack only before user moves
                // (mosaic settles), never yank tiles mid-pan.
                // Coalesced: 2264 decodes each doing layout+fit+
                // full repaint was the slow load, not decoding.
                if (!m_userMoved &&
                    qAbs(aspect(m_items[i]) - oldA) > oldA * 0.02 &&
                    !m_repackQueued) {
                    m_repackQueued = true;
                    QTimer::singleShot(60, this, [this] {
                        m_repackQueued = false;
                        if (!m_userMoved) { layout(); fit(); }
                        layoutMpv();
                        update();
                    });
                }
                evictDecoded();
                layoutMpv();
                // Repaint this tile only; repack timer repaints all.
                update(screenRect(m_items[i]).toRect()
                           .adjusted(-2, -2, 2, 2));
            }
            // Refill in batches: a requestVisible scan+sort per
            // completed decode is O(n^2 log n) on the GUI thread.
            if (m_decodeInFlight < 16)
                queueDecodeCheck(); // next visible batch
        };
        connect(w, &QFutureWatcher<QImage>::finished, this, finish);
        connect(w, &QFutureWatcher<QImage>::canceled, this, finish);
        auto ran = m_decodeRan;
        w->setFuture(QtConcurrent::run(loadPool(), [path, kind, maxDim, ran] {
            ++(*ran);
            if (kind == Kind::Image) return decodeImage(path, maxDim);
            if (kind == Kind::Video || kind == Kind::Audio)
                return makeVideoPoster(path);
            if (kind == Kind::Pdf) return makePdfThumb(path, 768);
            QImage img = decodeImage(path, maxDim);
            if (img.isNull()) img = makeArchiveThumb(path, QSize(768, 576));
            return img;
        }));
    }
    void MultiFocusCanvas::queueDecodeCheck() {
        if (m_decodeQueued) return;
        m_decodeQueued = true;
        QTimer::singleShot(0, this, [this] {
            m_decodeQueued = false;
            requestVisibleDecodes();
        });
    }
    void MultiFocusCanvas::requestVisibleDecodes() {
        if (!isVisible() || m_items.isEmpty()) return;
        QVector<QPair<double, int>> cand; // area, index
        QVector<int> dims;
        auto want = [&](int i, int dim) {
            if (!m_items[i].decodeReq &&
                m_items[i].decodedDim < dim) {
                cand.push_back({0, i});
                dims.push_back(dim);
            }
        };
        if (m_overlap) {
            int cur = qBound(0, int(m_fade),
                             qMax(0, int(m_items.size()) - 1));
            want(cur, 1280);
            if (cur + 1 < m_items.size()) want(cur + 1, 1280);
        } else {
            QRect view = rect().adjusted(-200, -200, 200, 200);
            for (int i = 0; i < m_items.size(); ++i) {
                QRectF r = screenRect(m_items[i]);
                if (!r.intersects(QRectF(view))) continue;
                double m = qMax(r.width(), r.height());
                // Tiny mosaic tiles (~25px at 2264) don't need
                // 128px decodes; zoom re-requests sharper.
                int dim = m <= 48 ? 64 : m <= 96 ? 128
                          : m <= 224 ? 256 : m <= 448 ? 512 : 1280;
                if (!m_items[i].decodeReq &&
                    m_items[i].decodedDim < dim) {
                    cand.push_back({r.width() * r.height(), i});
                    dims.push_back(dim);
                }
            }
            QVector<int> order(cand.size());
            std::iota(order.begin(), order.end(), 0);
            // Only the refill batch matters: partial-select it
            // instead of sorting thousands of candidates.
            int take = qMin(int(order.size()),
                            qMax(0, 32 - m_decodeInFlight));
            if (take > 0 && take < order.size())
                std::nth_element(order.begin(),
                                 order.begin() + take, order.end(),
                                 [&](int a, int b) {
                                     return cand[a].first >
                                            cand[b].first;
                                 });
            std::sort(order.begin(), order.begin() + take,
                      [&](int a, int b) {
                          return cand[a].first > cand[b].first;
                      });
            order.resize(take);
            QVector<QPair<double, int>> c2;
            QVector<int> d2;
            for (int o : order) { c2 << cand[o]; d2 << dims[o]; }
            cand = c2; dims = d2;
        }
        for (int k = 0; k < cand.size() && m_decodeInFlight < 32; ++k)
            decodeItem(cand[k].second, dims[k]);
    }
    void MultiFocusCanvas::evictDecoded() {
        const qint64 cap = 192LL * 1024 * 1024;
        qint64 bytes = 0;
        for (auto &it : m_items)
            if (!it.img.isNull()) bytes += it.img.sizeInBytes();
        if (bytes <= cap) return;
        QVector<int> old;
        int cur = qBound(0, int(m_fade),
                         qMax(0, int(m_items.size()) - 1));
        for (int i = 0; i < m_items.size(); ++i) {
            if (m_items[i].img.isNull() || m_items[i].decodeReq)
                continue;
            if (m_overlap && (i == cur || i == cur + 1)) continue;
            if (!m_overlap &&
                screenRect(m_items[i]).intersects(QRectF(rect())))
                continue;
            old.push_back(i);
        }
        std::sort(old.begin(), old.end(), [this](int a, int b) {
            return m_items[a].lastUsed < m_items[b].lastUsed;
        });
        for (int i : old) {
            if (bytes <= cap) break;
            bytes -= m_items[i].img.sizeInBytes();
            m_items[i].img = QImage();
            m_items[i].cache = QPixmap();
            m_items[i].decodedDim = 0;
        }
    }
    void MultiFocusCanvas::clearItems() {
        m_cacheMode = false;
        m_viewCache = QPixmap();
        m_settleTimer.stop();
        m_playingCount = 0;
        ++m_gen;
        // Cancel queued decodes (running ones finish into the
        // gen check). Never reset m_decodeInFlight: stale
        // finishes decrement it, so resetting let a reopen
        // start a second full batch on top of the first
        // (32+32 probed) and drove the count negative.
        for (auto *w : m_decodeWatchers) w->cancel();
        m_timer.stop();
        for (auto &it : m_items)
            if (it.mpv) { it.mpv->stop(); delete it.mpv; it.mpv = nullptr; }
        m_items.clear();
    }
    int MultiFocusCanvas::count() const { return m_items.size(); }
    bool MultiFocusCanvas::overlap() const { return m_overlap; }
    double MultiFocusCanvas::fadePos() const { return m_fade; }
    double MultiFocusCanvas::zoom() const { return m_zoom; }
    QRectF MultiFocusCanvas::itemRect(int i) const {
        return i >= 0 && i < m_items.size() ? m_items[i].rect : QRectF();
    }
    void MultiFocusCanvas::setOverlap(bool on) {
        if (m_overlap == on) return;
        endViewCache();
        m_overlap = on;
        m_userMoved = false;
        fit();
        queueDecodeCheck();
        layoutMpv();
        if (on) m_timer.start(); else m_timer.stop();
        update();
    }
    void MultiFocusCanvas::setFade(double pos) {
        m_fade = qBound(0.0, pos, double(qMax(0, int(m_items.size()) - 1)));
        queueDecodeCheck();
        layoutMpv();
        update();
    }
    void MultiFocusCanvas::fit() {
        if (width() <= 0 || height() <= 0) return;
        QRectF b = m_overlap ? QRectF(0, 0, 1600, 1000) : m_bounds;
        if (b.isEmpty()) return;
        m_zoom = qMin(width() / b.width(), height() / b.height()) * 0.98;
        m_pan = QPointF(width() / 2.0, height() / 2.0) -
                b.center() * m_zoom;
    }
    void MultiFocusCanvas::resizeEvent(QResizeEvent *) {
        endViewCache();
        if (!m_userMoved) fit();
        queueDecodeCheck();
        layoutMpv();
    }
    void MultiFocusCanvas::wheelEvent(QWheelEvent *e) {
        if (!m_overlap) beginViewCache();
        double old = m_zoom;
        m_zoom = qBound(0.01, m_zoom * (e->angleDelta().y() > 0 ? 1.15 : 0.87),
                        20.0);
        QPointF cur = e->position();
        m_pan = cur - (cur - m_pan) * (m_zoom / old); // cursor anchored
        m_userMoved = true;
        if (m_cacheMode) m_settleTimer.start(); // crisp on settle
        else { queueDecodeCheck(); layoutMpv(); }
        update();
        e->accept();
    }
    void MultiFocusCanvas::mousePressEvent(QMouseEvent *e) {
        if (e->button() == Qt::LeftButton) {
            m_dragging = true;
            m_dragStart = e->pos();
            m_panStart = m_pan;
        }
    }
    void MultiFocusCanvas::mouseMoveEvent(QMouseEvent *e) {
        if (!m_dragging) return;
        if (!m_overlap && !m_cacheMode &&
            (e->pos() - m_dragStart).manhattanLength() > 4)
            beginViewCache();
        m_pan = m_panStart + (e->pos() - m_dragStart);
        m_userMoved = true;
        if (!m_cacheMode) layoutMpv();
        update(); // cache mode: one pixmap blit
    }
    void MultiFocusCanvas::mouseReleaseEvent(QMouseEvent *) {
        m_dragging = false;
        endViewCache();
    }
    void MultiFocusCanvas::mouseDoubleClickEvent(QMouseEvent *) {
        endViewCache();
        m_userMoved = false;
        fit();
        layoutMpv();
        update();
    }
    void MultiFocusCanvas::paintEvent(QPaintEvent *e) {
        QPainter p(this);
        if (m_cacheMode && !m_viewCache.isNull()) {
            double scale = m_zoom / m_cacheZoom;
            QPointF tl = (m_cacheOrigin - m_cachePan) * scale + m_pan;
            if (scale != 1.0)
                p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawPixmap(QRectF(tl, QSizeF(m_viewCache.size()) * scale),
                         m_viewCache, QRectF(m_viewCache.rect()));
            return;
        }
        if (m_overlap) {
            int i = qBound(0, int(m_fade), qMax(0, int(m_items.size()) - 1));
            double frac = m_fade - i;
            paintItem(p, i, 1.0, e->rect());
            if (frac > 0.001 && i + 1 < m_items.size())
                paintItem(p, i + 1, frac, e->rect());
            return;
        }
        for (int i = 0; i < m_items.size(); ++i) {
            // Playing videos paint themselves as child widgets.
            if (m_items[i].mpv && m_items[i].appliedVisible) continue;
            paintItem(p, i, 1.0, e->rect());
        }
    }
    void MultiFocusCanvas::beginViewCache() {
        if (m_cacheMode || m_overlap || width() <= 0 || height() <= 0)
            return;
        // Snapshot viewport + 40% margin each side: panning into
        // the margin still shows content, not blank.
        int mx = width() * 2 / 5, my = height() * 2 / 5;
        m_viewCache = QPixmap(width() + 2 * mx, height() + 2 * my);
        m_viewCache.fill(Qt::transparent);
        m_cacheOrigin = QPointF(-mx, -my);
        m_cacheZoom = m_zoom;
        m_cachePan = m_pan;
        QRect clip(-mx, -my, m_viewCache.width(), m_viewCache.height());
        {
            QPainter p(&m_viewCache);
            p.translate(mx, my);
            for (int i = 0; i < m_items.size(); ++i)
                paintItem(p, i, 1.0, clip);
        }
        m_cacheMode = true;
        for (auto &it : m_items) {
            if (!it.mpv) continue;
            it.mpv->hide();
            it.appliedVisible = false;
            if (g_focusPausePan && !it.appliedPaused) {
                it.mpv->setPaused(true);
                it.appliedPaused = true;
            }
        }
    }
    void MultiFocusCanvas::endViewCache() {
        if (!m_cacheMode) return;
        m_cacheMode = false;
        m_viewCache = QPixmap();
        m_settleTimer.stop();
        queueDecodeCheck(); // newly exposed tiles decode
        layoutMpv(); // reposition, show, resume
        update();
    }
    QThreadPool *MultiFocusCanvas::loadPool() {
        static QThreadPool *pool = [] {
            auto *pl = new QThreadPool;
            pl->setMaxThreadCount(4);
            return pl;
        }();
        return pool;
    }
    double MultiFocusCanvas::aspect(const Item &it) const {
        if (!it.img.isNull() && it.img.height() > 0)
            return double(it.img.width()) / it.img.height();
        return 4.0 / 3.0;
    }
    // Justified rows: pack at a target height, scale each full
    // row to exactly the layout width (rect-packed, no gaps).
    
void MultiFocusCanvas::layout() {
        const double W = 1600.0;
        double gap = 8.0;
        double totalArea = 0;
        for (const auto &it : m_items) totalArea += aspect(it);
        // Row height so packed bounds aspect ~= canvas aspect:
        // a tall narrow stack wastes both sides of the window.
        double viewAspect = height() > 0 ? double(width()) / height() : 1.6;
        double targetH = m_items.isEmpty() ? 400
            : qBound(8.0,
                     std::sqrt(W * (W / qMax(0.5, viewAspect)) /
                               qMax(1.0, totalArea)),
                     700.0);
        if (targetH < 40) gap = 1.0; // 2264 tiles: gap is area
        double x = 0, y = 0;
        int rowStart = 0;
        double rowAspect = 0;
        auto flushRow = [&](int end, bool last) {
            if (end <= rowStart) return;
            double avail = W - gap * (end - rowStart - 1);
            // Last row stretches to full width too (capped, so
            // a 2-item tail doesn't balloon): no right-side gap.
            double h = last ? qMin(targetH * 1.35, avail / rowAspect)
                            : avail / rowAspect;
            double cx = 0;
            for (int i = rowStart; i < end; ++i) {
                double w = aspect(m_items[i]) * h;
                m_items[i].rect = QRectF(cx, y, w, h);
                cx += w + gap;
            }
            y += h + gap;
            rowStart = end;
            rowAspect = 0;
            x = 0;
        };
        for (int i = 0; i < m_items.size(); ++i) {
            double a = aspect(m_items[i]);
            double w = a * targetH;
            if (x > 0 && x + w > W) {
                // Break where row height lands closest to
                // target: including this item may shrink the
                // row less than excluding it stretches it.
                int cnt = i - rowStart;
                double hWithout = (W - gap * (cnt - 1)) / rowAspect;
                double hWith = (W - gap * cnt) / (rowAspect + a);
                if (std::abs(std::log(hWith / targetH)) <
                    std::abs(std::log(hWithout / targetH))) {
                    rowAspect += a;
                    flushRow(i + 1, false);
                    continue;
                }
                flushRow(i, false);
            }
            x += w + gap;
            rowAspect += a;
        }
        flushRow(int(m_items.size()), true);
        m_bounds = QRectF(0, 0, W, qMax(0.0, y - gap));
    }
    QRectF MultiFocusCanvas::screenRect(const Item &it) const {
        QRectF world = m_overlap ? QRectF(0, 0, 1600, 1000) : it.rect;
        if (m_overlap) { // contain in the shared box
            double a = aspect(it);
            QSizeF s = a > 1.6 ? QSizeF(1600, 1600 / a)
                               : QSizeF(1000 * a, 1000);
            world = QRectF((1600 - s.width()) / 2,
                           (1000 - s.height()) / 2, s.width(), s.height());
        }
        return QRectF(world.topLeft() * m_zoom + m_pan,
                      world.size() * m_zoom);
    }
    QImage MultiFocusCanvas::itemImage(Item &it) {
        if (it.e.kind == Kind::Video && it.mpv && it.mpv->hasFrame())
            return it.mpv->currentFrame();
        return it.img;
    }
    void MultiFocusCanvas::paintItem(QPainter &p, int i, double opacity,
                                     const QRect &clip) {
        if (i < 0 || i >= m_items.size()) return;
        Item &it = m_items[i];
        QRectF r = screenRect(it);
        if (!r.intersects(QRectF(clip))) return;
        p.setOpacity(opacity);
        bool liveFrame = it.e.kind == Kind::Video && it.mpv &&
                         it.mpv->hasFrame();
        QImage img = itemImage(it);
        if (!img.isNull()) {
            it.lastUsed = ++m_useSeq;
            // Contain: provisional 4/3 rects (huge lazy sets)
            // must not stretch the real image.
            if (!liveFrame && img.height() > 0) {
                double a = double(img.width()) / img.height();
                QSizeF s = a > r.width() / qMax(1.0, r.height())
                    ? QSizeF(r.width(), r.width() / a)
                    : QSizeF(r.height() * a, r.height());
                r = QRectF(r.center().x() - s.width() / 2,
                           r.center().y() - s.height() / 2,
                           s.width(), s.height());
            }
            QRectF vis = r.intersected(QRectF(clip));
            if (!liveFrame && opacity == 1.0) {
                // Cached pre-scaled pixmap: repaint = 1:1 blit,
                // not a smooth-scale of the source every time.
                QSize want = r.size().toSize();
                if (qMax(want.width(), want.height()) > 1920)
                    want = want.scaled(1920, 1920, Qt::KeepAspectRatio);
                if (it.cache.isNull() || it.cacheSrc != img.size() ||
                    qAbs(it.cacheFor.width() - want.width()) > 2 ||
                    qAbs(it.cacheFor.height() - want.height()) > 2) {
                    it.cache = QPixmap::fromImage(img.scaled(
                        want, Qt::IgnoreAspectRatio,
                        Qt::SmoothTransformation));
                    it.cacheFor = want;
                    it.cacheSrc = img.size();
                }
                double sx = double(it.cache.width()) / r.width();
                double sy = double(it.cache.height()) / r.height();
                QRectF src((vis.x() - r.x()) * sx, (vis.y() - r.y()) * sy,
                           vis.width() * sx, vis.height() * sy);
                if (qAbs(sx - 1.0) > 0.01)
                    p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.drawPixmap(vis, it.cache, src);
                p.setRenderHint(QPainter::SmoothPixmapTransform, false);
            } else {
                double sx = img.width() / r.width();
                double sy = img.height() / r.height();
                QRectF src((vis.x() - r.x()) * sx, (vis.y() - r.y()) * sy,
                           vis.width() * sx, vis.height() * sy);
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.drawImage(vis, img, src);
                p.setRenderHint(QPainter::SmoothPixmapTransform, false);
            }
        } else {
            p.fillRect(r, QColor(40, 40, 46));
            if (r.height() >= 24) { // 2264 mosaic: text is noise
                p.setPen(Qt::white);
                p.drawText(r, Qt::AlignCenter, it.e.name);
            }
        }
        // Poster badge only in grid. Overlap paints live frames
        // with the mpv widget hidden, so appliedVisible is false
        // there and the badge sat on playing video. Drawn as a
        // triangle: "▶" rendered as a yellow emoji glyph.
        if (!m_overlap && it.e.kind == Kind::Video &&
            !(it.mpv && it.appliedVisible)) {
            double s = qBound(14.0, r.height() / 6, 64.0);
            QPointF c = r.center();
            QPolygonF tri({c + QPointF(-s * 0.35, -s * 0.5),
                           c + QPointF(-s * 0.35, s * 0.5),
                           c + QPointF(s * 0.55, 0)});
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, 220));
            p.drawPolygon(tri);
        }
        p.setOpacity(1.0);
    }
    MpvWidget *MultiFocusCanvas::ensureVideo(Item &it) {
        if (!it.mpv) {
            int videos = 0;
            for (auto &o : m_items)
                if (o.e.kind == Kind::Video) ++videos;
            // Auto: fast decode once many tiles compete.
            int mode = g_focusDecode == 0
                ? (videos > 6 ? 1 : 2) : g_focusDecode;
            it.mpv = new MpvWidget(this, true, mode);
            it.mpv->setAttribute(Qt::WA_TransparentForMouseEvents);
            it.mpv->setMuted(true); // multi: never a chorus
            it.appliedPaused = false; // playFile starts playing
            it.mpv->playFile(it.e.path);
        }
        return it.mpv;
    }
    void MultiFocusCanvas::layoutMpv() {
        if (m_cacheMode) return;
        qint64 now = QDateTime::currentMSecsSinceEpoch();
        int cap = qBound(1, g_focusMaxVideos, 64);
        int cur = qBound(0, int(m_fade), qMax(0, int(m_items.size()) - 1));
        // Pick who plays: biggest visible area first (zoomed-in
        // tiles win over tiny ones), already-playing get a bonus
        // so the set doesn't churn while panning a little.
        QVector<int> cand;
        for (int i = 0; i < m_items.size(); ++i) {
            Item &it = m_items[i];
            it.want = false;
            if (it.e.kind != Kind::Video) continue;
            if (m_overlap) {
                // Only the 2 blending videos play/draw; rest
                // stay paused, undrawn. Blend needs both even
                // if tile cap is 1.
                if (i == cur || i == cur + 1) cand.push_back(i);
            } else if (screenRect(it).intersects(rect())) {
                cand.push_back(i);
            }
        }
        if (!m_overlap)
            std::sort(cand.begin(), cand.end(), [this](int a, int b) {
                auto score = [this](int i) {
                    QRectF v = screenRect(m_items[i]).intersected(rect());
                    double area = v.width() * v.height();
                    return m_items[i].want || m_items[i].appliedVisible
                        ? area * 4.0 : area; // sticky: poster-load relayouts must not churn the set
                };
                return score(a) > score(b);
            });
        int wantN = qMin(int(cand.size()), m_overlap ? 2 : cap);
        for (int k = 0; k < wantN; ++k) {
            m_items[cand[k]].want = true;
            m_items[cand[k]].lastWantMs = now;
        }
        // Auto budget: ~360 tile-frames/s total render+paint.
        int fps = g_focusTileFps > 0 ? g_focusTileFps
            : m_overlap ? 30 : qBound(8, 360 / qMax(1, wantN), 30);
        // Overlap: full canvas res for the 2 blending (was
        // 1280 cap + hidden widget at default tiny geometry,
        // so frames rendered small and upscaled blurry).
        int res = m_overlap
            ? qBound(1280, qMax(width(), height()) * 2, 3840)
            : g_focusTileRes > 0 ? g_focusTileRes
            : wantN <= 6 ? 1280 : wantN <= 12 ? 640
            : wantN <= 24 ? 480 : wantN <= 48 ? 360 : 256;
        int playing = 0;
        for (int i = 0; i < m_items.size(); ++i) {
            Item &it = m_items[i];
            if (it.e.kind != Kind::Video) continue;
            if (it.want) {
                if (!it.mpv && !m_overlap) {
                    // Stagger starts: 16 loadfiles at once thrash
                    // the HDD and spike CPU. 3 per 150ms.
                    if (now - m_startWindowMs > 150) {
                        m_startWindowMs = now;
                        m_startsInWindow = 0;
                    }
                    if (m_startsInWindow >= 3) {
                        if (!m_startQueued) {
                            m_startQueued = true;
                            QTimer::singleShot(160, this, [this] {
                                m_startQueued = false;
                                layoutMpv();
                                update();
                            });
                        }
                        continue; // poster until its turn
                    }
                    ++m_startsInWindow;
                }
                MpvWidget *m = ensureVideo(it);
                ++playing;
                m->setTileRenderCap(fps, res,
                                    fps > 0 ? (i * 37) % (1000 / fps) : 0);
                if (it.appliedPaused) {
                    m->setPaused(false);
                    it.appliedPaused = false;
                }
                if (m_overlap) {
                    // Hidden (canvas paints frames with opacity)
                    // but geometry = full contain rect, so mpv
                    // renders at display size, not widget default.
                    QRect g = screenRect(it).toRect();
                    if (g != it.appliedGeom) {
                        m->setGeometry(g);
                        it.appliedGeom = g;
                    }
                    if (it.appliedVisible) {
                        m->hide();
                        it.appliedVisible = false;
                    }
                } else {
                    QRect g = screenRect(it).toRect();
                    if (g != it.appliedGeom) {
                        m->setGeometry(g);
                        it.appliedGeom = g;
                    }
                    if (!it.appliedVisible) {
                        m->show();
                        m->raise();
                        it.appliedVisible = true;
                    }
                }
            } else if (it.mpv) {
                if (!it.appliedPaused) {
                    it.mpv->setPaused(true);
                    it.appliedPaused = true;
                }
                if (it.appliedVisible) {
                    it.mpv->hide();
                    it.appliedVisible = false;
                }
            }
        }
        m_playingCount = playing;
        // Bound live mpv instances (demuxer+decoder each): keep
        // playing set + a few recent, drop the stalest paused.
        int created = 0;
        for (auto &it : m_items) if (it.mpv) ++created;
        int excess = created - (cap + 6);
        if (excess > 0) {
            QVector<int> stale;
            for (int i = 0; i < m_items.size(); ++i)
                if (m_items[i].mpv && !m_items[i].want) stale.push_back(i);
            std::sort(stale.begin(), stale.end(), [this](int a, int b) {
                return m_items[a].lastWantMs < m_items[b].lastWantMs;
            });
            for (int k = 0; k < qMin(excess, int(stale.size())); ++k) {
                Item &it = m_items[stale[k]];
                it.mpv->stop();
                delete it.mpv;
                it.mpv = nullptr;
                it.appliedGeom = QRect();
                it.appliedVisible = false;
                it.appliedPaused = true;
            }
        }
    }
    void FocusOverlay::openFocus(const Entry &e) {
        ++m_loadGen;
        if (m_multi) m_multi->clearItems();
        if (m_gridBtn) m_gridBtn->hide();
        if (m_overlapBtn) m_overlapBtn->hide();
        if (m_mdBtn) { m_mdBtn->hide(); m_mdBtn->setChecked(false); }
        m_mdSource.clear(); m_mdLoaded = false;
        if (m_zoomLabel) m_zoomLabel->hide(); // stale flipped/rotated
        if (m_fadeSlider) m_fadeSlider->hide();
        const quint64 gen = m_loadGen;
        m_rot = 0; m_flipH = m_flipV = m_invert = false;
        m_zoom = 1.0; m_pan = QPoint();
        m_mpv->setTransform(false, false, 0, false);
        m_mpv->setZoomPan(1.0, QPoint());
        if (parentWidget()) {
            // One fast downscale: two smooth full-window scales on
            // the GUI thread were a visible open hitch (video worst,
            // preview frame repainting under the grab).
            QPixmap shot = parentWidget()->grab();
            m_backdrop = shot.scaled(qMax(1, shot.width() / 24),
                                     qMax(1, shot.height() / 24),
                                     Qt::IgnoreAspectRatio, Qt::FastTransformation);
        }
        m_path = e.path;
        m_hasSel = false; m_selRegion = QImage(); m_selSrcImg = QImage();
        if (m_selBox) m_selBox->hide();
        m_title->setText(e.name);
        m_zoom = 1.0;
        m_pan = QPoint();
        m_img = QImage();
        m_renderImgKey = -1;
        m_xformImg = QImage(); m_renderImgKey = -1;
        m_svgCrop = QImage(); m_svgCropFrac = QRectF(); ++m_svgGen;
        m_svgCropLimited = false;
        auto startImageLoad = [this, gen](const QString &path, bool archiveFallback) {
            auto *watcher = new QFutureWatcher<QImage>(this);
            connect(watcher, &QFutureWatcher<QImage>::finished, this,
                    [this, watcher, gen, archiveFallback] {
                        QImage img = watcher->result();
                        watcher->deleteLater();
                        if (gen != m_loadGen) return;
                        if (img.isNull()) {
                            m_img = QImage();
                            m_renderImgKey = -1;
                            m_imageLabel->setPixmap(QPixmap());
                            m_hint->setText("No preview");
                            return;
                        }
                        m_img = std::move(img);
                        m_renderImgKey = -1;
                        renderImage();
                        m_hint->setText(archiveFallback
                            ? "Space/Esc close"
                            : "Wheel zoom · drag pan · Shift+drag box, right-click it · Space/Esc close");
                    });
            watcher->setFuture(QtConcurrent::run([path, archiveFallback] {
                QImage img = decodeImage(path, 1600);
                if (img.isNull() && archiveFallback)
                    img = makeArchiveThumb(path, QSize(1000, 750));
                return img;
            }));
        };
        if (e.kind == Kind::Image) {
            ensureEmbedWarmup(); // load while user drags the box
            m_stack->setCurrentIndex(0);
            m_imageLabel->setPixmap(QPixmap());
            m_hint->setText("Loading image…");
            startImageLoad(e.path, false);
        } else if (e.kind == Kind::Text) {
            bool dark = textPreviewDark();
            m_textDark = dark;
            m_highlighter->dark = dark;
            m_highlighter->setDocument(m_text->document());
            bool md = e.path.endsWith(".md", Qt::CaseInsensitive) ||
                      e.path.endsWith(".markdown", Qt::CaseInsensitive);
            m_mdBtn->setVisible(md); // render lazy: on press only
            m_text->setStyleSheet(dark
                ? "background:#18181c;color:#d2d7dc;font-family:monospace;"
                : "background:#fafaf7;color:#23262a;font-family:monospace;");
            m_text->clear();
            m_stack->setCurrentIndex(1);
            m_hint->setText("Loading text…");
            const QString path = e.path;
            auto *watcher = new QFutureWatcher<QString>(this);
            connect(watcher, &QFutureWatcher<QString>::finished, this,
                    [this, watcher, gen] {
                        QString text = watcher->result();
                        watcher->deleteLater();
                        if (gen != m_loadGen) return;
                        m_mdSource = m_mdBtn->isVisible() ? text
                                                           : QString();
                        m_mdLoaded = m_mdBtn->isVisible();
                        m_text->setPlainText(text);
                        if (m_mdBtn->isChecked())
                            setMarkdownPreview(true);
                        m_hint->setText("Scroll · select text · Space/Esc close");
                    });
            watcher->setFuture(QtConcurrent::run([path] {
                QFile f(path);
                if (!f.open(QIODevice::ReadOnly)) return QString();
                return QString::fromUtf8(f.read(512 * 1024));
            }));
        } else if (e.kind == Kind::Pdf) {
            m_stack->setCurrentIndex(2);
            m_pdfPage = 1; m_pdfTotal = 0;
            m_pdfZoom = 1.0; m_pdfPan = QPoint();
            m_pdfCache.clear(); m_pdfCacheLo.clear(); m_pdfInFlight.clear();
            m_pdfImgPage = 0;
            m_pdfImg = e.thumb.isNull() ? QImage() : e.thumb.toImage(); // instant placeholder
            m_hint->setText("PgUp/PgDn · wheel zoom · drag pan · Space/Esc close");
            pdfUpdateCount();
            QTimer::singleShot(0, this, [this] { pdfRender(); });
            pdfRequest(1, true);
            const QString path = e.path;
            auto *cw = new QFutureWatcher<int>(this);
            connect(cw, &QFutureWatcher<int>::finished, this, [this, cw, gen] {
                int total = cw->result(); cw->deleteLater();
                if (gen != m_loadGen) return;
                if (total > 0) { m_pdfTotal = total; pdfUpdateCount(); pdfPrefetch(); }
            });
            cw->setFuture(QtConcurrent::run([path] { return pdfPageCount(path); }));
        } else if (e.kind == Kind::Video || e.kind == Kind::Audio) {
            m_stack->setCurrentIndex(3);
            // No embed warmup here: model load off HDD competed with
            // mpv start. Shift+drag triggers it when actually needed.
            m_hint->setText("Shift+drag box, right-click it · Space/Esc close");
            m_mpv->setMuted(!g_soundEnabled);
            m_mpv->playFile(e.path);
        } else {
            m_stack->setCurrentIndex(0);
            m_imageLabel->setPixmap(QPixmap());
            m_hint->setText("Loading preview…");
            startImageLoad(e.path, true);
        }
        if (parentWidget()) setGeometry(parentWidget()->rect());
        g_focusOpen = true;
        QTimer::singleShot(0, this, [this] { renderImage(); }); // layout settled
        // (parent is the main window: full coverage incl. toolbar)
        show();
        raise();
        setFocus();
    }
    void FocusOverlay::setMultiOverlap(bool on) {
        m_gridBtn->setChecked(!on);
        m_overlapBtn->setChecked(on);
        // :checked stylesheet does not paint under Fusion/Breeze
        // here; set the active button's colours explicitly.
        auto styleBtn = [](QPushButton *btn, bool active) {
            btn->setStyleSheet(active
                ? "color:white;background:#2a6db0;border-radius:4px;"
                  "padding:4px 12px;"
                : "color:white;background:#333;border-radius:4px;"
                  "padding:4px 12px;");
        };
        styleBtn(m_gridBtn, !on);
        styleBtn(m_overlapBtn, on);
        m_fadeSlider->setVisible(on && m_stack->currentIndex() == 4);
        m_multi->setOverlap(on);
    }
    bool FocusOverlay::multiOpen() const {
        return isVisible() && m_stack->currentIndex() == 4;
    }
    MultiFocusCanvas *FocusOverlay::multiCanvas() const { return m_multi; }
    void FocusOverlay::openMulti(const QVector<Entry> &entries) {
        if (entries.size() == 1) { openFocus(entries[0]); return; }
        ++m_loadGen;
        m_mpv->stop();
        if (parentWidget()) {
            QPixmap shot = parentWidget()->grab();
            m_backdrop = shot.scaled(qMax(1, shot.width() / 24),
                                     qMax(1, shot.height() / 24),
                                     Qt::IgnoreAspectRatio,
                                     Qt::FastTransformation);
        }
        m_path.clear();
        m_hasSel = false;
        if (m_selBox) m_selBox->hide();
        m_title->setText(QString("%1 files").arg(entries.size()));
        m_hint->setText("Wheel zoom · drag pan · Space/Esc close");
        if (m_mdBtn) m_mdBtn->hide();
        if (m_zoomLabel) m_zoomLabel->hide();
        m_gridBtn->show();
        m_overlapBtn->show();
        m_fadeSlider->setRange(0, qMax(0, int(entries.size()) - 1) * 100);
        m_fadeSlider->setValue(0);
        m_stack->setCurrentIndex(4);
        if (parentWidget()) setGeometry(parentWidget()->rect());
        show();
        raise();
        // Canvas sized by layout now: set items after show so
        // fit() sees real geometry.
        m_multi->setItems(entries);
        setMultiOverlap(false); // Grid default
        g_focusOpen = true;
        setFocus();
    }
    void FocusOverlay::updateZoomLabel() {
        QString t = QString("%1%").arg(int(m_zoom * 100));
        if (m_flipH || m_flipV) t += " · flipped";
        if (m_rot) t += QString(" · %1°").arg(m_rot);
        m_zoomLabel->setText(t);
        m_zoomLabel->adjustSize();
        m_zoomLabel->move(width() - m_zoomLabel->width() - 16, 40);
        m_zoomLabel->show();
        m_zoomLabel->raise();
    }
    void FocusOverlay::setMarkdownPreview(bool on) {
        m_mdBtn->setStyleSheet(on
            ? "color:white;background:#2a6db0;border-radius:4px;"
              "padding:4px 12px;"
            : "color:white;background:#333;border-radius:4px;"
              "padding:4px 12px;");
        if (!m_mdLoaded) return; // still loading (empty file is loaded)
        if (on) {
            // Lazy: markdown renders only when Preview pressed,
            // never on open. Highlighter off (it would recolour
            // the rendered doc + cost a full pass).
            m_highlighter->setDocument(nullptr);
            m_text->setStyleSheet(m_textDark
                ? "background:#18181c;color:#d2d7dc;"
                : "background:#fafaf7;color:#23262a;");
            m_text->setMarkdown(m_mdSource);
        } else {
            m_text->setStyleSheet(m_textDark
                ? "background:#18181c;color:#d2d7dc;font-family:monospace;"
                : "background:#fafaf7;color:#23262a;font-family:monospace;");
            m_text->setPlainText(m_mdSource);
            m_highlighter->setDocument(m_text->document());
        }
        m_text->moveCursor(QTextCursor::Start);
    }
    void FocusOverlay::applyTransform() {
        renderImage(); // updates label (image path)
        m_mpv->setTransform(m_flipH, m_flipV, m_rot / 90, m_invert);
        updateZoomLabel(); // video path: renderImage bails
    }
    bool FocusOverlay::eventFilter(QObject *o, QEvent *e) {
        if (o == m_zoomLabel &&
            e->type() == QEvent::MouseButtonPress &&
            static_cast<QMouseEvent *>(e)->button() ==
                Qt::LeftButton) {
            m_zoom = 1.0;
            m_pan = QPoint();
            if (m_stack->currentIndex() == 0) renderImage();
            m_mpv->setZoomPan(1.0, QPoint());
            if (m_hasSel) updateSelBox();
            updateZoomLabel(); // reads 100%
            return true;
        }
        if (o == m_pdfLabel) {
            if (e->type() == QEvent::Wheel) {
                auto *we = static_cast<QWheelEvent *>(e);
                int dy = we->angleDelta().y();
                if (dy == 0) return true;
                double old = m_pdfZoom;
                m_pdfZoom = qBound(0.2, m_pdfZoom * (dy > 0 ? 1.15 : 0.87), 8.0);
                // Zoom centred on cursor: point under it stays put.
                QPointF c(m_pdfLabel->width() / 2.0, m_pdfLabel->height() / 2.0);
                QPointF cur = we->position();
                m_pdfPan = (cur - c - (cur - c - QPointF(m_pdfPan)) *
                            (m_pdfZoom / old)).toPoint();
                pdfRender();
                return true;
            }
            if (e->type() == QEvent::MouseButtonPress) {
                m_pdfDrag = static_cast<QMouseEvent *>(e)->pos();
                m_pdfPanStart = m_pdfPan; m_pdfDragging = true;
                return true;
            }
            if (e->type() == QEvent::MouseMove && m_pdfDragging) {
                m_pdfPan = m_pdfPanStart + (static_cast<QMouseEvent *>(e)->pos() - m_pdfDrag);
                pdfRender();
                return true;
            }
            if (e->type() == QEvent::MouseButtonRelease) { m_pdfDragging = false; return true; }
        }
        if (o == m_mpv && e->type() == QEvent::ContextMenu) {
            auto *ce = static_cast<QContextMenuEvent *>(e);
            QPoint at = m_mpv->mapTo(this, ce->pos());
            if (m_hasSel && m_selRect.contains(at))
                showSelMenu(ce->globalPos());
            return true;
        }
        if (o == m_mpv && e->type() == QEvent::MouseButtonPress) {
            auto *me = static_cast<QMouseEvent *>(e);
            QPoint at = m_mpv->mapTo(this, me->pos());
            if (me->button() == Qt::RightButton) {
                if (m_hasSel && m_selRect.contains(at))
                    showSelMenu(me->globalPosition().toPoint());
                return true;
            }
            if ((me->modifiers() & Qt::ShiftModifier) &&
                m_stack->currentIndex() == 3) {
                // Pause on the frame being boxed; snapshot it so
                // Search/Copy use exactly what was selected.
                m_mpv->setPaused(true);
                ensureEmbedWarmup();
                m_selecting = true;
                m_hasSel = false; m_selRegion = QImage();
                m_selStart = m_selCur = at;
                QImage frame; QRect dest;
                if (videoSelGeometry(frame, dest)) {
                    m_selSrcImg = frame;
                    m_shownSize = dest.size();
                    m_shownOrigin = dest.topLeft();
                }
                return true;
            }
            m_lastDrag = me->pos();
            m_dragging = true;
            return true;
        }
        if (o == m_mpv && e->type() == QEvent::MouseMove && m_selecting) {
            m_selCur = m_mpv->mapTo(
                this, static_cast<QMouseEvent *>(e)->pos());
            m_selBox->setGeometry(QRect(m_selStart, m_selCur).normalized());
            m_selBox->show(); m_selBox->raise();
            return true;
        }
        if (o == m_mpv && e->type() == QEvent::MouseMove && m_dragging) {
            QPoint pos = static_cast<QMouseEvent *>(e)->pos();
            m_pan += pos - m_lastDrag;
            m_lastDrag = pos;
            m_mpv->setZoomPan(m_zoom, m_pan);
            updateSelBox();
            return true;
        }
        if (o == m_mpv && e->type() == QEvent::MouseButtonRelease) {
            auto *me = static_cast<QMouseEvent *>(e);
            if (m_selecting) {
                m_selecting = false;
                finishSel(QRect(m_selStart,
                                m_mpv->mapTo(this, me->pos())).normalized(),
                          m_selSrcImg, m_shownSize, m_shownOrigin);
                return true;
            }
            m_dragging = false;
            return true;
        }
        if (o == m_mpv && e->type() == QEvent::Wheel) {
            auto *we = static_cast<QWheelEvent *>(e);
            double old = m_zoom;
            m_zoom = qBound(0.1, m_zoom * (we->angleDelta().y() > 0 ? 1.15 : 0.87), 20.0);
            QPointF c(m_mpv->width() / 2.0, m_mpv->height() / 2.0);
            QPointF cur = we->position();
            m_pan = (cur - c - (cur - c - QPointF(m_pan)) * (m_zoom / old)).toPoint();
            m_mpv->setZoomPan(m_zoom, m_pan);
            if (m_hasSel) {
                QImage frame; QRect dest;
                if (videoSelGeometry(frame, dest)) {
                    m_shownSize = dest.size();
                    m_shownOrigin = dest.topLeft();
                    updateSelBox();
                }
            }
            updateZoomLabel();
            return true;
        }
        if (o == m_text && e->type() == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(e);
            if (ke->key() == Qt::Key_Space) { closeFocus(); return true; }
        }
        return QWidget::eventFilter(o, e);
    }
    void FocusOverlay::closeFocus() {
        g_focusOpen = false;
        ++m_loadGen;
        hide(); // vanish first; mpv stop after, off the close path
        if (m_multi) m_multi->clearItems();
        QTimer::singleShot(0, this, [this] { m_mpv->stop(); });
        emit closed();
    }
    bool FocusOverlay::isOpen() const { return isVisible(); }
    void FocusOverlay::keyPressEvent(QKeyEvent *e) {
        if (e->key() == Qt::Key_Space || e->key() == Qt::Key_Escape) closeFocus();
        else if (m_stack->currentIndex() == 2 && e->key() == Qt::Key_PageDown) pdfGo(m_pdfPage + 1);
        else if (m_stack->currentIndex() == 2 && e->key() == Qt::Key_PageUp) pdfGo(m_pdfPage - 1);
        else if (m_stack->currentIndex() == 4) QWidget::keyPressEvent(e);
        else if (e->key() == Qt::Key_Q) { m_flipH = !m_flipH; applyTransform(); }
        else if (e->key() == Qt::Key_W) { m_flipV = !m_flipV; applyTransform(); }
        else if (e->key() == Qt::Key_E) { m_rot = (m_rot + 90) % 360; applyTransform(); }
        else if (e->key() == Qt::Key_I) { m_invert = !m_invert; applyTransform(); }
        else QWidget::keyPressEvent(e);
    }
    void FocusOverlay::wheelEvent(QWheelEvent *e) {
        if (m_stack->currentIndex() != 0) { QWidget::wheelEvent(e); return; }
        double old = m_zoom;
        // SVG is math: no practical zoom cap, crop re-renders.
        double cap = isSvgPath(m_path) ? 10000.0 : 20.0;
        m_zoom = qBound(0.1, m_zoom * (e->angleDelta().y() > 0 ? 1.15 : 0.87), cap);
        // Zoom centred on cursor, not image centre.
        QPointF c = QPointF(m_imageLabel->mapTo(this, QPoint(0, 0))) +
                    QPointF(m_imageLabel->width() / 2.0, m_imageLabel->height() / 2.0);
        QPointF cur = e->position();
        m_pan = (cur - c - (cur - c - QPointF(m_pan)) * (m_zoom / old)).toPoint();
        renderImage();
        // Label even before decode lands (renderImage bails).
        updateZoomLabel();
    }
    void FocusOverlay::mousePressEvent(QMouseEvent *e) {
        if (e->button() == Qt::RightButton) {
            if (m_hasSel && m_selRect.contains(e->pos()))
                showSelMenu(e->globalPosition().toPoint());
            else if (m_stack->currentIndex() == 0)
                showImageMenu(e->globalPosition().toPoint());
            return;
        }
        m_dragStart = e->pos();
        m_panStart = m_pan;
        m_selecting = (e->modifiers() & Qt::ShiftModifier) &&
                      m_stack->currentIndex() == 0;
        m_selStart = e->pos();
        m_selCur = e->pos();
        if (m_selecting) { // models load while the box is drawn
            ensureEmbedWarmup();
            m_hasSel = false; m_selRegion = QImage();
        }
    }
    void FocusOverlay::contextMenuEvent(QContextMenuEvent *e) {
        if (m_hasSel && m_selRect.contains(e->pos()))
            showSelMenu(e->globalPos());
        else if (m_stack->currentIndex() == 0)
            showImageMenu(e->globalPos());
    }
    // Send to: installed image apps autodiscovered from .desktop
    // MimeType, reverse search (uploads, only on click), plus
    // custom entries from ~/.config/photon/sendto.txt, one per
    // line: Name|command %f   or   Name|https://...{file}
    // Opening in a running app (Krita/GIMP) reuses its instance
    // via its Exec; as a layer = Copy section + paste there.
    
QString FocusOverlay::sendTempPng(const QImage &img) {
        QString f = QDir::tempPath() + "/photon-send-" +
            QString::number(QCoreApplication::applicationPid()) + "-" +
            QString::number(QDateTime::currentMSecsSinceEpoch()) + ".png";
        return img.save(f, "PNG") ? f : QString();
    }
    void FocusOverlay::reverseSearch(const QString &engine, const QString &file) {
        if (file.isEmpty()) return;
        m_hint->setText("Uploading…");
        QString url, field;
        if (engine == "lens") {
            url = "https://lens.google.com/v3/upload?stcs=" +
                  QString::number(QDateTime::currentMSecsSinceEpoch());
            field = "encoded_image";
        } else if (engine == "yandex") {
            url = "https://yandex.com/images/search?rpt=imageview"
                  "&format=json&request={\"blocks\":[{\"block\":"
                  "\"b-page_type_search-by-image__link\"}]}";
            field = "upfile";
        } else {
            url = "https://tineye.com/search";
            field = "image";
        }
        auto *proc = new QProcess(this);
        connect(proc, &QProcess::finished, this,
                [this, proc](int, QProcess::ExitStatus) {
            QString out = QString::fromUtf8(proc->readAllStandardOutput());
            proc->deleteLater();
            QString target = out.trimmed();
            if (!target.startsWith("http")) { // Yandex JSON
                QRegularExpression re("\"url\":\"([^\"]+)\"");
                auto m = re.match(out);
                if (m.hasMatch()) {
                    target = m.captured(1);
                    target.replace("\\u0026", "&").replace("\\/", "/");
                    if (target.startsWith("/"))
                        target = "https://yandex.com" + target;
                }
            }
            if (target.startsWith("http")) {
                m_hint->setText(QString());
                QDesktopServices::openUrl(QUrl(target));
            } else m_hint->setText("Upload failed");
        });
        proc->start("curl", {"-s", "-m", "60", "-A",
            "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36",
            "-o", "-", "-w", "\n%{redirect_url}",
            "-F", field + "=@" + file + ";type=image/png", url});
    }
    void FocusOverlay::addSendTo(QMenu *menu, const QString &path, const QImage &img) {
        QMenu *send = menu->addMenu("Send to");
        auto fileFor = [this, path, img] {
            return img.isNull() ? path : sendTempPng(img);
        };
        // Autodiscover: image/* (or image/png) MimeType, visible.
        QMap<QString, QString> apps; // name -> exec
        QStringList dirs = {QDir::homePath() + "/.local/share/applications",
                            "/usr/local/share/applications",
                            "/usr/share/applications"};
        for (const QString &d : dirs) {
            for (const QString &fn : QDir(d).entryList({"*.desktop"})) {
                QFile f(d + "/" + fn);
                if (!f.open(QIODevice::ReadOnly)) continue;
                QString name, exec, mime; bool noDisplay = false;
                for (const QString &line :
                     QString::fromUtf8(f.readAll()).split('\n')) {
                    if (line.startsWith("Name=") && name.isEmpty())
                        name = line.mid(5).trimmed();
                    else if (line.startsWith("Exec=") && exec.isEmpty())
                        exec = line.mid(5).trimmed();
                    else if (line.startsWith("MimeType="))
                        mime = line.mid(9);
                    else if (line.startsWith("NoDisplay=true"))
                        noDisplay = true;
                }
                if (noDisplay || name.isEmpty() || exec.isEmpty()) continue;
                if (!mime.contains("image/")) continue;
                if (!apps.contains(name)) apps[name] = exec;
            }
        }
        for (auto it = apps.begin(); it != apps.end(); ++it) {
            QString exec = it.value();
            send->addAction(it.key(), this, [fileFor, exec] {
                QString file = fileFor();
                if (file.isEmpty()) return;
                QStringList parts = QProcess::splitCommand(exec);
                QStringList args;
                for (QString a : parts.mid(1)) {
                    if (a == "%f" || a == "%F" || a == "%u" || a == "%U")
                        a = file;
                    else if (a.contains("%f")) a.replace("%f", file);
                    else if (a.startsWith("%")) continue;
                    args << a;
                }
                if (!args.contains(file)) args << file;
                QProcess::startDetached(parts.value(0), args);
            });
        }
        if (!apps.isEmpty()) send->addSeparator();
        // Reverse search uploads the image: only ever on click.
        for (auto [label, engine] : {qMakePair("Google Lens (uploads)", "lens"),
                                     qMakePair("Yandex (uploads)", "yandex"),
                                     qMakePair("TinEye (uploads)", "tineye")}) {
            QString eng = engine;
            send->addAction(label, this, [this, fileFor, eng] {
                reverseSearch(eng, fileFor());
            });
        }
        // Custom apps/URLs, no hardcoding.
        QFile cfg(QDir::homePath() + "/.config/photon/sendto.txt");
        if (cfg.open(QIODevice::ReadOnly)) {
            bool first = true;
            for (const QString &line :
                 QString::fromUtf8(cfg.readAll()).split('\n')) {
                int bar = line.indexOf('|');
                if (bar <= 0) continue;
                QString name = line.left(bar).trimmed();
                QString cmd = line.mid(bar + 1).trimmed();
                if (name.isEmpty() || cmd.isEmpty()) continue;
                if (first) { send->addSeparator(); first = false; }
                send->addAction(name, this, [fileFor, cmd] {
                    QString file = fileFor();
                    if (file.isEmpty()) return;
                    if (cmd.startsWith("http")) {
                        QString u = cmd;
                        u.replace("{file}",
                            QString::fromUtf8(QUrl::toPercentEncoding(file)));
                        QDesktopServices::openUrl(QUrl(u));
                    } else {
                        QString c = cmd;
                        c.replace("%f", file);
                        QStringList parts = QProcess::splitCommand(c);
                        if (!parts.isEmpty())
                            QProcess::startDetached(parts[0], parts.mid(1));
                    }
                });
            }
        }
    }
    void FocusOverlay::showImageMenu(const QPoint &globalPos) {
        QMenu menu(this);
        // Video: send current frame; image: the file itself.
        QImage frame = m_mpv && m_mpv->isVisible()
                           ? m_mpv->currentFrame() : QImage();
        addSendTo(&menu, m_path, frame);
        menu.exec(globalPos);
    }
    void FocusOverlay::showSelMenu(const QPoint &globalPos) {
        QMenu menu(this);
        menu.addAction("Search similar", this, [this] {
            if (m_selRegion.isNull()) return;
            emit regionSearch(m_selRegion, m_path);
            closeFocus();
        });
        menu.addAction("Copy section", this, [this] {
            if (m_selRegion.isNull()) return;
            QGuiApplication::clipboard()->setImage(m_selRegion);
            m_hint->setText("Copied");
        });
        addSendTo(&menu, QString(), m_selRegion);
        menu.exec(globalPos);
    }
    // Box tracks the image through zoom/pan.
    
void FocusOverlay::updateSelBox() {
        if (!m_hasSel || m_shownSize.isEmpty()) return;
        const QImage &src = !m_selSrcImg.isNull() ? m_selSrcImg
                            : m_xformImg.isNull() ? m_img : m_xformImg;
        if (src.isNull()) return;
        double sx = double(m_shownSize.width()) / src.width();
        double sy = double(m_shownSize.height()) / src.height();
        m_selRect = QRect(m_shownOrigin.x() + qRound(m_selSrcRect.x() * sx),
                          m_shownOrigin.y() + qRound(m_selSrcRect.y() * sy),
                          qMax(1, qRound(m_selSrcRect.width() * sx)),
                          qMax(1, qRound(m_selSrcRect.height() * sy)));
        m_selBox->setGeometry(m_selRect);
        m_selBox->show(); m_selBox->raise();
    }
    void FocusOverlay::mouseMoveEvent(QMouseEvent *e) {
        if (!(e->buttons() & Qt::LeftButton)) return;
        if (m_selecting) {
            m_selCur = e->pos();
            m_selBox->setGeometry(QRect(m_selStart, m_selCur).normalized());
            m_selBox->show();
            m_selBox->raise();
            return;
        }
        m_pan = m_panStart + (e->pos() - m_dragStart);
        renderImage();
    }
    // Paused-frame geometry as displayed (zoom/pan/rot included),
    // in overlay coords; snapshot transformed to match.
    
bool FocusOverlay::videoSelGeometry(QImage &frame, QRect &dest) {
        frame = m_mpv->currentFrame();
        QSize vs = m_mpv->videoSize();
        if (frame.isNull() || vs.isEmpty()) return false;
        if (m_flipH || m_flipV) frame = frame.mirrored(m_flipH, m_flipV);
        if (m_rot) frame = frame.transformed(QTransform().rotate(m_rot));
        if (m_invert) frame.invertPixels();
        QSize ds = (m_rot % 180) ? QSize(m_mpv->height(), m_mpv->width())
                                 : m_mpv->size();
        double va = double(vs.width()) / vs.height();
        QSizeF fit = double(ds.width()) / ds.height() > va
            ? QSizeF(ds.height() * va, ds.height())
            : QSizeF(ds.width(), ds.width() / va);
        QSizeF shown = (m_rot % 180)
            ? QSizeF(fit.height(), fit.width()) : fit;
        shown *= m_zoom;
        QPoint center = m_mpv->mapTo(this, QPoint(m_mpv->width() / 2,
                                                  m_mpv->height() / 2)) +
                        m_pan;
        dest = QRect(int(center.x() - shown.width() / 2),
                     int(center.y() - shown.height() / 2),
                     qMax(1, int(shown.width())),
                     qMax(1, int(shown.height())));
        return true;
    }
    void FocusOverlay::finishSel(const QRect &r, const QImage &srcImg, QSize shown, QPoint origin) {
        if (r.width() < 10 || r.height() < 10 || srcImg.isNull() ||
            shown.isEmpty()) {
            m_selBox->hide(); update(); return;
        }
        double sx = double(srcImg.width()) / shown.width();
        double sy = double(srcImg.height()) / shown.height();
        QRect src(qRound((r.x() - origin.x()) * sx),
                  qRound((r.y() - origin.y()) * sy),
                  qRound(r.width() * sx), qRound(r.height() * sy));
        m_selSrcRect = src.intersected(srcImg.rect());
        m_selSrcImg = srcImg;
        m_selRegion = srcImg.copy(m_selSrcRect);
        m_hasSel = !m_selRegion.isNull();
        m_shownSize = shown; m_shownOrigin = origin;
        // Keep the exact drag rect: round-tripping through source
        // coords truncated and shifted the box up-left on release.
        // updateSelBox re-derives it only on zoom/pan.
        if (m_hasSel) { m_selRect = r; m_selBox->setGeometry(r);
                        m_selBox->show(); m_selBox->raise(); }
        else m_selBox->hide();
        update();
    }
    void FocusOverlay::mouseReleaseEvent(QMouseEvent *e) {
        if (!m_selecting) return;
        m_selecting = false;
        // Just show the box; right-click it for Search/Copy.
        finishSel(QRect(m_selStart, e->pos()).normalized(),
                  m_xformImg.isNull() ? m_img : m_xformImg,
                  m_shownSize, m_shownOrigin);
    }
    void FocusOverlay::paintEvent(QPaintEvent *e) {
        QPainter bg(this);
        if (!m_backdrop.isNull()) {
            // Backdrop+tint baked at window size once; repaint is
            // a clipped blit, not a full smooth-scale + alpha fill
            // (that ran under every multi-canvas repaint).
            if (m_backdropScaled.size() != size() ||
                m_backdropKey != m_backdrop.cacheKey()) {
                m_backdropScaled = QPixmap(size());
                QPainter bp(&m_backdropScaled);
                bp.setRenderHint(QPainter::SmoothPixmapTransform);
                bp.drawPixmap(rect(), m_backdrop);
                bp.fillRect(rect(), QColor(10, 10, 14, 170));
                m_backdropKey = m_backdrop.cacheKey();
            }
            bg.drawPixmap(e->rect(), m_backdropScaled, e->rect());
        } else {
            bg.fillRect(e->rect(), QColor(10, 10, 14, 170));
        }
        QWidget::paintEvent(e);
        if (m_selecting) {
            QPainter p(this);
            p.setPen(QPen(QColor(80, 200, 255), 2));
            p.drawRect(QRect(m_selStart, m_selCur).normalized());
        }
    }
    void FocusOverlay::resizeEvent(QResizeEvent *) { renderImage(); pdfRender(); }
    void FocusOverlay::pdfUpdateCount() {
        m_pdfCount->setText(m_pdfTotal > 0
            ? QString("%1/%2").arg(m_pdfPage).arg(m_pdfTotal)
            : QString("%1/?").arg(m_pdfPage));
        m_pdfPrev->setEnabled(m_pdfPage > 1);
        m_pdfNext->setEnabled(m_pdfTotal == 0 || m_pdfPage < m_pdfTotal);
    }
    void FocusOverlay::pdfGo(int page) {
        if (page < 1 || (m_pdfTotal > 0 && page > m_pdfTotal) || page == m_pdfPage) return;
        m_pdfPage = page;
        // Zoom + pan carry across pages.
        auto it = m_pdfCache.find(page);
        auto itLo = m_pdfCacheLo.find(page);
        if (it != m_pdfCache.end()) { m_pdfImg = it.value(); m_pdfImgPage = page; }
        else if (itLo != m_pdfCacheLo.end()) { m_pdfImg = itLo.value(); m_pdfImgPage = page; }
        // else hold previous, dimmed + page number (pdfRender)
        pdfUpdateCount();
        pdfRender();
        pdfRequest(page, true);
    }
    void FocusOverlay::pdfPrefetch() {
        if (m_pdfPage > 1) pdfRequest(m_pdfPage - 1, false);
        if (m_pdfTotal == 0 || m_pdfPage < m_pdfTotal) pdfRequest(m_pdfPage + 1, false);
    }
    QThreadPool *FocusOverlay::pdfPool() {
        static QThreadPool *pool = [] {
            auto *p = new QThreadPool; p->setMaxThreadCount(2); return p;
        }();
        return pool;
    }
    void FocusOverlay::pdfRequest(int page, bool current) {
        if (page < 1) return;
        if (m_pdfCache.contains(page)) { if (current) pdfPrefetch(); return; }
        // Fast low-res first (prefetch too), hi-res only for current page:
        // one 1400px render queued behind thumbs looked like a no-op.
        const bool hi = current && m_pdfCacheLo.contains(page);
        const int key = page * 2 + (hi ? 1 : 0);
        if (m_pdfInFlight.contains(key)) return;
        if (!hi && m_pdfCacheLo.contains(page)) {
            if (current) pdfRequest(page, true);
            return;
        }
        m_pdfInFlight.insert(key);
        const quint64 gen = m_loadGen;
        const QString path = m_path;
        const int width = hi ? 1100 : 520;
        auto *w = new QFutureWatcher<QImage>(this);
        connect(w, &QFutureWatcher<QImage>::finished, this,
                [this, w, gen, page, hi, key] {
            QImage img = w->result(); w->deleteLater();
            if (gen != m_loadGen) return;
            m_pdfInFlight.remove(key);
            if (img.isNull()) {
                if (page > 1 && m_pdfTotal == 0 && !hi) {
                    m_pdfTotal = page - 1;
                    if (m_pdfPage > m_pdfTotal) pdfGo(m_pdfTotal);
                    pdfUpdateCount();
                } else if (page == m_pdfPage && m_pdfImgPage != page) {
                    m_hint->setText("No preview \u00b7 Space/Esc close");
                }
                return;
            }
            if (img.height() > 6000)
                img = img.scaledToHeight(6000, Qt::SmoothTransformation);
            (hi ? m_pdfCache : m_pdfCacheLo).insert(page, img);
            for (auto *cache : {&m_pdfCache, &m_pdfCacheLo})
                while (cache->size() > 5) {
                    int far = -1, dist = -1;
                    for (int k : cache->keys())
                        if (k != m_pdfPage && qAbs(k - m_pdfPage) > dist) {
                            dist = qAbs(k - m_pdfPage); far = k;
                        }
                    if (far < 0) break;
                    cache->remove(far);
                }
            if (page == m_pdfPage) {
                m_pdfImg = img; m_pdfImgPage = page;
                pdfRender();
                if (!hi) pdfRequest(page, true); // upgrade to hi-res
                pdfPrefetch();
            }
        });
        w->setFuture(QtConcurrent::run(pdfPool(), [path, page, width] {
            return makePdfThumb(path, width, page);
        }));
    }
    // Zoom paint: draw ONLY the visible crop, sampled straight
    // from the source image. The old path smooth-scaled the full
    // image to the full shown size every step -- at zoom 20 that
    // is a ~32000px-wide pixmap, so each notch got laggier (and
    // hungrier) than the last. Crop cost is bounded by the window
    // and shrinks as zoom rises.
    
void FocusOverlay::drawVisibleCrop(QPainter &p, const QImage &src, QSize shown, QPoint origin, QSize avail) {
        QRect visible = QRect(QPoint(0, 0), avail)
                            .intersected(QRect(origin, shown));
        if (visible.isEmpty() || shown.isEmpty()) return;
        double sx = double(src.width()) / shown.width();
        double sy = double(src.height()) / shown.height();
        QRectF srcRect((visible.x() - origin.x()) * sx,
                       (visible.y() - origin.y()) * sy,
                       visible.width() * sx, visible.height() * sy);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(QRectF(visible), src, srcRect);
    }
    void FocusOverlay::pdfRender() {
        if (m_stack->currentIndex() != 2 || m_pdfImg.isNull()) return;
        QSize avail = m_pdfLabel->size();
        if (avail.isEmpty()) avail = QSize(900, 650);
        QSize fit = m_pdfImg.size().scaled(avail, Qt::KeepAspectRatio);
        QSize shown(qMax(1, int(fit.width() * m_pdfZoom)),
                    qMax(1, int(fit.height() * m_pdfZoom)));
        QPixmap canvas(avail);
        canvas.fill(Qt::transparent);
        QPainter p(&canvas);
        const bool stale = m_pdfImgPage != m_pdfPage;
        if (stale) p.setOpacity(0.35);
        drawVisibleCrop(p, m_pdfImg, shown,
                        QPoint((avail.width() - shown.width()) / 2 +
                                   m_pdfPan.x(),
                               (avail.height() - shown.height()) / 2 +
                                   m_pdfPan.y()),
                        avail);
        if (stale) { // instant feedback: page change registered
            p.setOpacity(1.0);
            p.setPen(Qt::white);
            QFont f = p.font(); f.setPixelSize(64); f.setBold(true); p.setFont(f);
            p.drawText(canvas.rect(), Qt::AlignCenter, QString::number(m_pdfPage));
        }
        m_pdfLabel->setPixmap(canvas);
    }
    void FocusOverlay::renderImage() {
        if (m_img.isNull() || m_stack->currentIndex() != 0) return;
        QSize avail = m_imageLabel->size();
        if (avail.isEmpty()) avail = QSize(900, 650);
        QSize srcSize = (m_rot % 180) ? QSize(m_img.height(), m_img.width())
                                      : m_img.size();
        QSize fit = srcSize.scaled(avail, Qt::KeepAspectRatio);
        QSize shown(int(fit.width() * m_zoom), int(fit.height() * m_zoom));
        m_shownSize = shown;
        // Transformed source cached across zoom/pan steps (was
        // re-mirrored/rotated/inverted full-size every notch).
        const qint64 key = m_img.cacheKey();
        if (m_renderImgKey != key || m_renderRot != m_rot ||
            m_renderFlipH != m_flipH || m_renderFlipV != m_flipV ||
            m_renderInvert != m_invert) {
            QImage img = m_img;
            if (m_flipH || m_flipV) img = img.mirrored(m_flipH, m_flipV);
            if (m_rot) img = img.transformed(QTransform().rotate(m_rot));
            if (m_invert) img.invertPixels();
            m_xformImg = img;
            m_renderImgKey = key;
            m_renderRot = m_rot;
            m_renderFlipH = m_flipH;
            m_renderFlipV = m_flipV;
            m_renderInvert = m_invert;
        }
        updateZoomLabel();
        QPixmap canvas(avail);
        canvas.fill(Qt::transparent);
        QPainter p(&canvas);
        QPoint origin((avail.width() - shown.width()) / 2 + m_pan.x(),
                      (avail.height() - shown.height()) / 2 + m_pan.y());
        m_shownOrigin = m_imageLabel->mapTo(this, origin);
        drawVisibleCrop(p, m_xformImg, shown, origin, avail);
        bool plainSvg = isSvgPath(m_path) && !m_rot && !m_flipH &&
                        !m_flipV && !m_invert;
        if (plainSvg && !m_svgCrop.isNull() &&
            m_svgCropFrac.isValid()) {
            QRectF dest(origin.x() + m_svgCropFrac.x() * shown.width(),
                        origin.y() + m_svgCropFrac.y() * shown.height(),
                        m_svgCropFrac.width() * shown.width(),
                        m_svgCropFrac.height() * shown.height());
            QRectF vis = dest.intersected(QRectF(QPointF(0, 0), avail));
            if (!vis.isEmpty() && dest.width() > 0) {
                double kx = m_svgCrop.width() / dest.width();
                double ky = m_svgCrop.height() / dest.height();
                QRectF src((vis.x() - dest.x()) * kx,
                           (vis.y() - dest.y()) * ky,
                           vis.width() * kx, vis.height() * ky);
                // Clear first: transparent SVG areas must not show
                // the blurred base image ghosting through the crop.
                p.save();
                p.setCompositionMode(QPainter::CompositionMode_Clear);
                p.fillRect(vis, Qt::transparent);
                p.restore();
                p.setRenderHint(QPainter::SmoothPixmapTransform, true);
                p.drawImage(vis, m_svgCrop, src);
            }
        }
        m_imageLabel->setPixmap(canvas);
        // Source pixels exhausted? Re-render the visible crop
        // from the vector (debounced, async).
        if (plainSvg && shown.width() > m_img.width() * 1.05) {
            QRect vis = QRect(QPoint(0, 0), avail)
                            .intersected(QRect(origin, shown));
            if (!vis.isEmpty()) {
                QRectF frac(double(vis.x() - origin.x()) / shown.width(),
                            double(vis.y() - origin.y()) / shown.height(),
                            double(vis.width()) / shown.width(),
                            double(vis.height()) / shown.height());
                // Covered = crop pixels per shown pixel ~1.
                // Old check compared crop width to viewport width,
                // so deeper zoom (frac shrinks, still contained)
                // never re-rendered and upscaled = pixels.
                double densX = m_svgCropFrac.width() > 0
                    ? m_svgCrop.width() /
                          (m_svgCropFrac.width() * shown.width())
                    : 0;
                double densY = m_svgCropFrac.height() > 0
                    ? m_svgCrop.height() /
                          (m_svgCropFrac.height() * shown.height())
                    : 0;
                bool covered = m_svgCropFrac.contains(frac) &&
                               ((densX >= 0.9 && densY >= 0.9) ||
                                m_svgCropLimited);
                // Limited = 4096 cap or fallback decode: density
                // cannot rise, re-scheduling every render looped
                // SVG renders forever on large windows.
                if (!covered) {
                    // Render with margin so small pan/zoom steps
                    // stay covered; same density, bigger out.
                    QRectF big = frac.adjusted(-frac.width() * 0.4,
                                               -frac.height() * 0.4,
                                               frac.width() * 0.4,
                                               frac.height() * 0.4)
                                     .intersected(QRectF(0, 0, 1, 1));
                    double kx = big.width() / frac.width();
                    double ky = big.height() / frac.height();
                    QSize out(qMin(4096, int(vis.width() * kx)),
                              qMin(4096, int(vis.height() * ky)));
                    if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                        qWarning() << "[svg] schedule" << big << out
                                   << "dens" << densX << densY;
                    scheduleSvgCrop(big, out);
                }
            }
        }
        updateSelBox();
    }

    // Re-render just the visible region of an SVG: inline the
    // original inside a wrapper whose viewBox is the crop, so
    // any zoom stays vector-sharp. Fallback: big full render,
    // cropped (still far sharper than the 1600px base).
    static QImage renderSvgCrop(const QString &path, QRectF frac,
                                QSize out) {
        if (!path.endsWith(".svgz", Qt::CaseInsensitive) &&
            QFileInfo(path).size() < 16 * 1024 * 1024) {
            QFile f(path);
            if (f.open(QIODevice::ReadOnly)) {
                QString text = QString::fromUtf8(f.readAll());
                int root = text.indexOf("<svg");
                int rootEnd = -1;
                if (root >= 0) { // '>' inside quoted attr is not end
                    QChar quote;
                    for (int i = root; i < text.size(); ++i) {
                        QChar ch = text[i];
                        if (!quote.isNull()) {
                            if (ch == quote) quote = QChar();
                        } else if (ch == '"' || ch == '\'')
                            quote = ch;
                        else if (ch == '>') { rootEnd = i; break; }
                    }
                }
                int close = text.lastIndexOf("</svg>");
                if (root >= 0 && rootEnd > root && close > rootEnd) {
                    QString tag = text.mid(root, rootEnd - root);
                    auto attr = [&tag](const char *name) {
                        QRegularExpression re(QString(
                            "\\b%1\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)')")
                            .arg(name));
                        auto m = re.match(tag);
                        return m.hasMatch()
                            ? (m.captured(1).isNull() ? m.captured(2)
                                                      : m.captured(1))
                            : QString();
                    };
                    QRectF vb;
                    QStringList parts = attr("viewBox")
                        .split(QRegularExpression("[\\s,]+"),
                               Qt::SkipEmptyParts);
                    if (parts.size() == 4)
                        vb = QRectF(parts[0].toDouble(),
                                    parts[1].toDouble(),
                                    parts[2].toDouble(),
                                    parts[3].toDouble());
                    if (!vb.isValid() || vb.isEmpty()) {
                        auto dim = [](QString v) {
                            v = v.trimmed().toLower();
                            double mul = 1; // px at 96dpi
                            if (v.endsWith("mm")) mul = 96 / 25.4;
                            else if (v.endsWith("cm")) mul = 96 / 2.54;
                            else if (v.endsWith("in")) mul = 96;
                            else if (v.endsWith("pt")) mul = 96 / 72.0;
                            else if (v.endsWith("pc")) mul = 16;
                            else if (v.endsWith("%")) return 0.0;
                            return v.toDouble() * mul;
                        };
                        double w = dim(attr("width"));
                        double h = dim(attr("height"));
                        if (w > 0 && h > 0) vb = QRectF(0, 0, w, h);
                    }
                    if (vb.isValid() && !vb.isEmpty()) {
                        QRectF crop(vb.x() + frac.x() * vb.width(),
                                    vb.y() + frac.y() * vb.height(),
                                    frac.width() * vb.width(),
                                    frac.height() * vb.height());
                        QString inner = text.mid(rootEnd + 1,
                                                 close - rootEnd - 1);
                        // inner/base concatenated, not %N args:
                        // SVG text may contain literal %11 etc.
                        QString wrap = QString(
                            "<svg xmlns=\"http://www.w3.org/2000/svg\" "
                            "xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
                            "xml:base=\"")
                            + QUrl::fromLocalFile(
                                  QFileInfo(path).absolutePath() + "/")
                                  .toString()
                            + QString(
                            "\" width=\"%1\" height=\"%2\" "
                            "viewBox=\"%3 %4 %5 %6\" "
                            "preserveAspectRatio=\"none\">"
                            "<svg x=\"%7\" y=\"%8\" width=\"%9\" "
                            "height=\"%10\" viewBox=\"%7 %8 %9 %10\">")
                            .arg(out.width()).arg(out.height())
                            .arg(crop.x()).arg(crop.y())
                            .arg(crop.width()).arg(crop.height())
                            .arg(vb.x()).arg(vb.y())
                            .arg(vb.width()).arg(vb.height())
                            + inner + "</svg></svg>";
                        QTemporaryFile tmp(
                            QDir::tempPath() + "/photon-svg-XXXXXX.svg");
                        if (tmp.open()) {
                            tmp.write(wrap.toUtf8());
                            tmp.flush();
                            QImage img = decodeSvg(tmp.fileName(), out);
                            if (!img.isNull()) return img;
                        }
                    }
                }
            }
        }
        QImage full = decodeSvg(path, QSize(8192, 8192));
        if (full.isNull()) return {};
        QRect r(int(frac.x() * full.width()),
                int(frac.y() * full.height()),
                qMax(1, int(frac.width() * full.width())),
                qMax(1, int(frac.height() * full.height())));
        return full.copy(r.intersected(full.rect()));
    }
    void FocusOverlay::scheduleSvgCrop(const QRectF &frac, QSize out) {
        m_svgWantFrac = frac;
        m_svgWantOut = out;
        if (!m_svgTimer) {
            m_svgTimer = new QTimer(this);
            m_svgTimer->setSingleShot(true);
            connect(m_svgTimer, &QTimer::timeout, this,
                    [this] { requestSvgCrop(); });
        }
        m_svgTimer->start(100); // settle after zoom/pan burst
    }
    void FocusOverlay::requestSvgCrop() {
        if (!isSvgPath(m_path) || m_svgWantFrac.isEmpty()) return;
        const quint64 gen = ++m_svgGen;
        const quint64 loadGen = m_loadGen;
        QString path = m_path;
        QRectF frac = m_svgWantFrac;
        QSize out = m_svgWantOut;
        auto *watcher = new QFutureWatcher<QImage>(this);
        connect(watcher, &QFutureWatcher<QImage>::finished, this,
                [this, watcher, gen, loadGen, frac, out] {
                    QImage img = watcher->result();
                    watcher->deleteLater();
                    if (gen != m_svgGen || loadGen != m_loadGen ||
                        img.isNull())
                        return;
                    if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                        qWarning() << "[svg] crop" << img.size()
                                   << "want" << out << frac;
                    m_svgCropLimited = img.width() < out.width() ||
                                       img.height() < out.height() ||
                                       out.width() >= 4096 ||
                                       out.height() >= 4096;
                    m_svgCrop = std::move(img);
                    m_svgCropFrac = frac;
                    renderImage();
                });
        watcher->setFuture(QtConcurrent::run(
            [path, frac, out] { return renderSvgCrop(path, frac, out); }));
    }
