#include "photon_internal.h"

    FileView::FileView(QWidget *p) : QWidget(p) {
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setAcceptDrops(true);
        // Filter is a translucent bubble bottom-right, same style
        // as the folder/hidden pills top-left. No index button.
        m_filterBar = new QWidget(this);
        m_filterBar->setObjectName("filterBubble");
        m_filterBar->setStyleSheet(
            "QWidget#filterBubble{border:none;border-radius:4px;"
            "background:rgba(40,40,40,175);}"
            "QLineEdit{border:none;background:transparent;"
            "color:rgba(255,255,255,235);}"
            "QPushButton{border:none;background:transparent;"
            "color:rgba(255,255,255,235);padding:0;}");
        auto *barLay = new QHBoxLayout(m_filterBar);
        barLay->setContentsMargins(8, 2, 4, 2);
        barLay->setSpacing(4);
        m_paneColorBtn = new QPushButton("🎨", m_filterBar);
        m_paneColorBtn->setFixedWidth(34);
        m_paneColorBtn->setStyleSheet("background:rgba(255,255,255,40);border:none;border-radius:4px;padding:0;");
        m_paneColorBtn->setCheckable(true);
        m_paneColorBtn->setFocusPolicy(Qt::NoFocus);
        m_paneColorBtn->setToolTip("Colour filter for this pane");
        connect(m_paneColorBtn, &QPushButton::clicked, this,
                [this] { emit colorFilterRequested(); });
        m_paneFilter = new QLineEdit(m_filterBar);
        m_paneFilter->setPlaceholderText("Filter…");
        { QPalette fp = m_paneFilter->palette();
          fp.setColor(QPalette::PlaceholderText,
                      QColor(255, 255, 255, 160));
          m_paneFilter->setPalette(fp); }
        m_paneFilter->setClearButtonEnabled(false); // explicit ✕ beside it
        connect(m_paneFilter, &QLineEdit::textChanged, this,
                [this](const QString &t) { setFilter(t); });
        connect(m_paneFilter, &QLineEdit::returnPressed, this,
                [this] { setFocus(); });
        m_paneFilter->setAcceptDrops(true);
        m_paneFilter->installEventFilter(this);
        barLay->addWidget(m_paneFilter, 1);
        auto *clearBtn = new QPushButton("✕", m_filterBar);
        clearBtn->setFocusPolicy(Qt::NoFocus);
        clearBtn->setToolTip("Clear filter");
        connect(clearBtn, &QPushButton::clicked, this, [this] {
            m_paneFilter->clear(); clearSimilarity();
        });
        barLay->addWidget(clearBtn);
        barLay->addWidget(m_paneColorBtn);
        m_filterBar->installEventFilter(this);
        for (QWidget *w : m_filterBar->findChildren<QWidget *>())
            w->installEventFilter(this);
        m_scroll = new QScrollBar(Qt::Vertical, this);
        connect(m_scroll, &QScrollBar::valueChanged, this, [this](int v) {
            m_offset = v; update();
            // Any pane scrolling defers video start (shared preview);
            // arrow-step ensureVisible is not user scrolling.
            if (m_preview && !m_suppressScrollNote)
                m_preview->noteScrolling();
            m_scrollDebounce.start(); // reprioritise thumbs around new viewport
            if (m_preview)
                refreshHoverAtCursor(); // items move under a still cursor
        });
        connect(&m_scrollAnim, &QTimer::timeout, this, [this] {
            double diff = m_scrollTarget - m_offset;
            if (qAbs(diff) <= 2.0) {
                m_scroll->setValue(int(qRound(m_scrollTarget)));
                m_scrollAnim.stop();
                return;
            }
            double step = qBound(-90.0, diff * 0.22, 90.0);
            if (qAbs(step) < 2.0) step = diff > 0 ? 2.0 : -2.0;
            if (qAbs(step) > qAbs(diff)) step = diff; // never overshoot/bounce
            m_scroll->setValue(qBound(0, int(qRound(m_offset + step)),
                                      m_scroll->maximum()));
        });
        connect(&m_dragScroll, &QTimer::timeout, this, [this] {
            QPoint pos = mapFromGlobal(QCursor::pos());
            if (!rect().contains(pos)) return;
            const int edge = 56;
            int speed = 0;
            if (pos.y() < edge) speed = -int((edge - pos.y()) * 0.55) - 2;
            else if (pos.y() > height() - edge)
                speed = int((pos.y() - (height() - edge)) * 0.55) + 2;
            if (speed)
                m_scroll->setValue(qBound(0, m_offset + speed, m_scroll->maximum()));
        });
        m_scrollDebounce.setSingleShot(true);
        m_scrollDebounce.setInterval(90);
        connect(&m_scrollDebounce, &QTimer::timeout, this, [this] {
            ++m_generation; // queued jobs for the old viewport become stale
            m_countPool.clear(); // queued counts for old viewport: drop
            for (auto &e : m_entries) {
                if (e.thumb.isNull()) e.thumbRequested = false;
                // Stale-cache counts too: queued validations just
                // cleared above would otherwise stay requested
                // forever and never requeue.
                if (e.dirCount < 0 || e.countStale)
                    e.countRequested = false;
            }
            requestVisibleThumbs();
        });
        m_pool.setMaxThreadCount(4); // icons first-class
        m_countPool.setMaxThreadCount(1); // visible-only work, capped: heat budget
        m_embPool.setMaxThreadCount(1);
        m_facePool.setMaxThreadCount(1); // low priority, after CLIP/DINO
        m_textPool.setMaxThreadCount(1); // search/filter query embeddings
        m_queryPool.setMaxThreadCount(4); // user-initiated scoring burst
        m_colorTimer.setSingleShot(true);
        m_colorTimer.setInterval(16); // coalesce hue-strip / amount drags
        connect(&m_colorTimer, &QTimer::timeout, this, [this] { applyFilters(); });
        m_pulseClock.start();
        m_pulseTimer.setInterval(60);
        connect(&m_pulseTimer, &QTimer::timeout, this, [this] {
            if (!isVisible() || !m_grid || m_selection.isEmpty()) return;
            // Walk the viewport, not the selection: Ctrl+A in a huge
            // folder must not make every pulse O(selection).
            QRegion region;
            int first = 0, last = 0;
            visibleRange(0, &first, &last);
            for (int i = first; i < last; ++i) {
                if (!m_selection.contains(i)) continue;
                QRect r = cellRect(i).adjusted(-2, -2, 2, 2).intersected(rect());
                if (!r.isEmpty()) region += r;
            }
            if (!region.isEmpty()) update(region);
        });
        m_pulseTimer.start();
        m_hoverTimer.setSingleShot(true);
        m_hoverTimer.setInterval(120); // snappier hover
        connect(&m_hoverTimer, &QTimer::timeout, this, [this] { showHover(); });
        m_watcher = new QFileSystemWatcher(this);
        connect(m_watcher, &QFileSystemWatcher::directoryChanged, this,
                [this](const QString &changed) {
            invalidateListingCache(changed);
            if (m_searchMode) { invalidateIndex(); return; }
            // The watcher still points at the old folder while a
            // navigation load is in flight (m_dir updates on finish).
            // Reloading the old folder here would bump the load token
            // and silently cancel the navigation -- with indexing on,
            // our own pack appends make this fire constantly.
            if (changed != m_dir) return;
            if (!m_loadingDir.isEmpty() && m_loadingDir != m_dir) return;
            m_reloadTimer.start(250);
        });
        m_reloadTimer.setSingleShot(true);
        connect(&m_reloadTimer, &QTimer::timeout, this, [this] {
            if (!m_loadingDir.isEmpty() && m_loadingDir != m_dir) return;
            loadDir(m_dir, false);
        });
        m_preview = ensureSharedPreview();
    }
    bool FileView::modelBusy() {
        return m_embIndexing || m_embPending.load() > 0 ||
               !m_textRunning.isEmpty() ||
               m_embPool.activeThreadCount() > 0 ||
               m_facePool.activeThreadCount() > 0 ||
               m_textPool.activeThreadCount() > 0;
    }
    bool FileView::poolsIdle() {
        return !m_transferActive && m_globalJobs->load() == 0 &&
               m_embPool.activeThreadCount() == 0 &&
               m_textPool.activeThreadCount() == 0 &&
               m_pool.activeThreadCount() == 0 &&
               m_queryPool.activeThreadCount() == 0 &&
               m_facePool.activeThreadCount() == 0 &&
               m_countPool.activeThreadCount() == 0;
    }
    void FileView::prepareClose() {
        m_closing.store(true);
        if (m_statCancel) m_statCancel->store(true);
        if (m_indexCancel) m_indexCancel->store(true);
        ++m_embGen; ++m_generation;
        m_embPool.clear(); m_facePool.clear(); m_textPool.clear(); m_pool.clear(); m_countPool.clear(); m_queryPool.clear();
        closeOwnPreview();
    }
    FileView::~FileView() {
        // Don't let pool destructors wait out hundreds of queued jobs.
        if (m_indexCancel) m_indexCancel->store(true);
        ++m_embGen;
        ++m_generation;
        m_embPool.clear();
        m_facePool.clear();
        m_textPool.clear();
        m_pool.clear();
        m_countPool.clear();
        m_queryPool.clear();
        if (previewOwner() == this) {
            if (m_preview) m_preview->closePreview();
            previewOwner() = nullptr;
        }
        // shared preview outlives views (app-lifetime singleton)
    }
    QString FileView::dir() const { return m_dir; }
    void FileView::autoFaceSort() {
        if (isInTrash(m_dir)) return; // moving out orphans .trashinfo
        const QString root = faceDestRoot();
        if (root.isEmpty() || !QFileInfo(root).isDir()) {
            emit status("👤 No face destination root — right-click folder to mark");
            return;
        }
        if (m_searchMode || m_dir.isEmpty()) return;
        QHash<QString, QVector<QVector<float>>> known;
        for (const Entry &e : m_baseEntries)
            if (!e.faceEmbs.isEmpty()) known[e.path] = e.faceEmbs;
        const QString dir = m_dir;
        emit status("👤 Scanning…");
        auto *watcher = new QFutureWatcher<
            QPair<QVector<FaceDest>, QVector<FaceSortItem>>>(this);
        connect(watcher, &QFutureWatcher<
                    QPair<QVector<FaceDest>, QVector<FaceSortItem>>>::finished,
                this, [this, watcher] {
            auto result = watcher->result();
            watcher->deleteLater();
            const auto &dests = result.first;
            QVector<FaceSortItem> items = result.second;
            if (dests.isEmpty()) {
                emit status("👤 No face data in destination subfolders — index them first");
                return;
            }
            if (items.isEmpty()) {
                emit status("👤 No matches");
                return;
            }
            FaceSortDialog dlg(this);
            int idx = 0, moved = 0;
            std::function<void()> show = [&] {
                if (idx >= items.size()) { dlg.accept(); return; }
                const FaceSortItem &it = items[idx];
                QPixmap pm;
                for (const Entry &e : m_baseEntries)
                    if (e.path == it.path && !e.thumb.isNull()) pm = e.thumb;
                if (pm.isNull())
                    pm = QPixmap::fromImage(decodeImage(it.path, 720));
                dlg.setItem(pm, QString("→ %1  %2%  ·  %3/%4")
                    .arg(it.destName).arg(int(it.score * 100))
                    .arg(idx + 1).arg(items.size()));
            };
            dlg.onApprove = [&] {
                if (idx >= items.size()) return;
                const FaceSortItem it = items[idx++];
                QPair<int, int> r;
                if (pastePaths({it.path}, true, it.destPath, &r) && r.first > 0)
                    ++moved;
                show();
            };
            dlg.onSkip = [&] { ++idx; show(); };
            show();
            dlg.exec();
            refresh();
            emit status(QString("👤 Moved %1 — Ctrl+Z undoes last").arg(moved));
        });
        watcher->setFuture(QtConcurrent::run([root, dir, known] {
            return scanFaceSort(root, dir, known);
        }));
    }
    void FileView::setBrainText(const QString &t) { if (m_brainLabel) m_brainLabel->setText(t); }
    int FileView::faceCheckedCount() const {
        int n = 0;
        for (const auto &e : m_baseEntries)
            if ((e.kind == Kind::Image || e.kind == Kind::Video) && e.faceChecked) ++n;
        return n;
    }
    void FileView::setPaneColorState(bool on, const QString & /*name*/, const QString &css) {
        if (!m_paneColorBtn) return;
        m_paneColorBtn->setChecked(on);
        m_paneColorBtn->setText("🎨");
        m_paneColorBtn->setFixedWidth(34);
        // Swatch via background when a colour is active. (css carries
        // the actual colour; it must not overwrite the border.)
        m_paneColorBtn->setStyleSheet(on
            ? css + "border:none;border-radius:4px;padding:0;"
            : "background:rgba(255,255,255,40);border:none;border-radius:4px;padding:0;");
    }
    QPushButton *FileView::paneColorBtn() const { return m_paneColorBtn; }
    void FileView::setScrollBarsVisible(bool on) { g_scrollBars = on; updateScroll(); }
    bool FileView::scrollBarsVisible() const { return m_scroll->isVisible(); }
    int FileView::scrollBarWidth() const { return m_scroll->width(); }
    int FileView::entryCount() const { return m_entries.size(); }
    int FileView::loadedThumbCount() const {
        int n = 0;
        for (const auto &e : m_entries) if (!e.thumb.isNull()) ++n;
        return n;
    }
    int FileView::thumbPoolActive() const { return m_pool.activeThreadCount(); }
    bool FileView::packReady() const { return m_packReady.load(); }
    int FileView::hiddenDotCount() const { return m_hiddenDotFiles; }
    int FileView::embDone() const { return m_embDone; }
    int FileView::embTotal() const { return m_embTotal; }
    bool FileView::searchMode() const { return m_searchMode; }
    void FileView::setGridMode(bool g) { m_grid = g; updateScroll(); update(); requestVisibleThumbs(); }
    bool FileView::gridMode() const { return m_grid; }
    // Manual toggle (tab Show menu) = per-folder override, kept
    // across visits and Settings-default changes.
    void FileView::setShowHidden(bool s) { // both, one reload (not two)
        m_showHiddenFiles = m_showHiddenFolders = s;
        if (!m_dir.isEmpty() && m_pinboardName.isEmpty()) {
            appSettings().setValue("folderHiddenFiles/" + folderKey(m_dir), s);
            appSettings().setValue("folderHiddenFolders/" + folderKey(m_dir), s);
        }
        reloadForHidden();
    }
    void FileView::setShowHiddenFiles(bool s) {
        m_showHiddenFiles = s;
        if (!m_dir.isEmpty() && m_pinboardName.isEmpty())
            appSettings().setValue("folderHiddenFiles/" + folderKey(m_dir), s);
        reloadForHidden();
    }
    void FileView::setShowHiddenFolders(bool s) {
        m_showHiddenFolders = s;
        if (!m_dir.isEmpty() && m_pinboardName.isEmpty())
            appSettings().setValue("folderHiddenFolders/" + folderKey(m_dir), s);
        reloadForHidden();
    }
    void FileView::reloadForHidden() {
        invalidateIndex();
        if (m_searchMode) {
            if (!m_searchQuery.isEmpty()) search(m_searchQuery);
        } else if (!m_dir.isEmpty()) {
            loadDir(m_dir, false);
        }
    }
    void FileView::setShowSize(bool s) { m_showSize = s; update(); }
    bool FileView::showHidden() const { return m_showHiddenFiles && m_showHiddenFolders; }
    bool FileView::showHiddenFiles() const { return m_showHiddenFiles; }
    bool FileView::showHiddenFolders() const { return m_showHiddenFolders; }
    // Category visibility (tab right-click): 0 folders 1 images 2 videos 3 audio 4 files
    
bool FileView::categoryVisible(int cat) const { return m_cats[cat]; }
    void FileView::setCategory(int cat, bool on) {
        m_cats[cat] = on;
        if (!m_dir.isEmpty() && m_pinboardName.isEmpty()) {
            int mask = 0;
            for (int i = 0; i < 5; ++i) if (m_cats[i]) mask |= (1 << i);
            appSettings().setValue("folderCats/" + folderKey(m_dir), mask);
        }
        if (!m_searchMode && !m_dir.isEmpty()) loadDir(m_dir, false);
    }
    QString FileView::folderKey(const QString &path) { return folderSettingsKey(path); }
    QString FileView::trashFilesDir() { return photonTrashFilesDir(); }
    bool FileView::isTrashDir(const QString &path) {
        return QDir::cleanPath(path) == trashFilesDir() ||
               canonicalPrefixPath(path) ==
                   canonicalPrefixPath(trashFilesDir());
    }
    bool FileView::isInTrash(const QString &path) { return isInTrashPath(path); }
    QString FileView::dirDisplayName(const QString &path) {
        // Common folders: emoji only. Tooltip carries full path.
        if (isTrashDir(path)) return QStringLiteral("🗑️");
        QString clean = QDir::cleanPath(path);
        struct Common { QStandardPaths::StandardLocation loc;
                        const char *emoji; };
        static const Common common[] = {
            {QStandardPaths::HomeLocation, "🏠"},
            {QStandardPaths::DownloadLocation, "📥"},
            {QStandardPaths::DocumentsLocation, "📄"},
            {QStandardPaths::PicturesLocation, "🖼️"},
            {QStandardPaths::MusicLocation, "🎵"},
            {QStandardPaths::MoviesLocation, "🎬"},
            {QStandardPaths::DesktopLocation, "🖥️"},
        };
        for (const auto &c : common) {
            QString loc = QStandardPaths::writableLocation(c.loc);
            if (!loc.isEmpty() && clean == QDir::cleanPath(loc))
                return QString::fromUtf8(c.emoji);
        }
        QString n = QFileInfo(path).fileName();
        return n.isEmpty() ? path : n;
    }
    void FileView::loadFolderCats(const QString &path) {
        int mask = appSettings().value("folderCats/" + folderKey(path), 31).toInt();
        for (int i = 0; i < 5; ++i) m_cats[i] = mask & (1 << i);
    }
    int FileView::hiddenTotal() const {
        int t = 0; for (int c : m_hiddenCounts) t += c; return t;
    }
    QString FileView::hiddenLabel() const {
        if (m_searchMode) return QString();
        const char *names[5] = {"folders", "images", "videos", "audio", "files"};
        // Dotfiles merge into files/folders: separate parts read
        // "Hidden: 1 files, 1 files".
        int counts[5];
        for (int i = 0; i < 5; ++i) counts[i] = m_hiddenCounts[i];
        counts[0] += m_hiddenDotFolders;
        counts[4] += m_hiddenDotFiles;
        QStringList parts;
        for (int i = 0; i < 5; ++i)
            if (counts[i] > 0)
                parts << QString("%1 %2").arg(counts[i]).arg(names[i]);
        return parts.isEmpty() ? QString()
                               : "Hidden: " + parts.join(", ");
    }
    void FileView::showEverything() {
        for (int i = 0; i < 5; ++i) m_cats[i] = true;
        appSettings().remove("folderCats/" + folderKey(m_dir));
        if (m_hiddenDotFiles > 0) {
            m_showHiddenFiles = true;
            appSettings().setValue(
                "folderHiddenFiles/" + folderKey(m_dir), true);
        }
        if (m_hiddenDotFolders > 0) {
            m_showHiddenFolders = true;
            appSettings().setValue(
                "folderHiddenFolders/" + folderKey(m_dir), true);
        }
        loadDir(m_dir, false);
    }
    QString FileView::displayLabel() const {
        if (!m_loadingDir.isEmpty() && m_dir.isEmpty())
            return dirDisplayName(m_loadingDir);
        if (!m_displayLabel.isEmpty()) return m_displayLabel;
        if (!m_pinboardName.isEmpty()) return "📌 " + m_pinboardName;
        return m_dir.isEmpty() ? QString("Photon")
                               : dirDisplayName(m_dir);
    }
    bool FileView::kindVisible(Kind k) const {
        switch (k) {
        case Kind::Dir: return m_cats[0];
        case Kind::Image: return m_cats[1];
        case Kind::Video: return m_cats[2];
        case Kind::Audio: return m_cats[3];
        default: return m_cats[4]; // text, pdf, other files
        }
    }
    void FileView::setHideExt(bool s) { m_hideExt = s; update(); }
    QString FileView::displayName(const Entry &e) const {
        if (!m_hideExt || e.isDir) return e.name;
        if (e.displayCacheMode != 1) {
            QString base = QFileInfo(e.name).completeBaseName();
            e.displayCache = base.isEmpty() ? e.name : base;
            e.displayCacheMode = 1;
        }
        return e.displayCache;
    }
    void FileView::navigate(const QString &path, bool pushHistory) {
        QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
        if (pushHistory && !m_dir.isEmpty() && clean != m_dir) {
            m_back.push_back(m_dir);
            m_forward.clear();
        }
        loadDir(clean, true);
    }
    void FileView::goBack() {
        if (m_back.isEmpty()) return;
        m_forward.push_back(m_dir);
        loadDir(m_back.takeLast(), true);
    }
    void FileView::goForward() {
        if (m_forward.isEmpty()) return;
        m_back.push_back(m_dir);
        loadDir(m_forward.takeLast(), true);
    }
    void FileView::goUp() { navigate(isTrashDir(m_dir) ? QDir::homePath()
                                             : QFileInfo(m_dir).absolutePath()); }
    void FileView::refresh() {
        invalidateIndex();
        invalidateListingCache(m_dir);
        if (!m_pinboardName.isEmpty()) {
            openPinboard(m_pinboardName);
        } else if (m_searchMode) {
            if (!m_searchQuery.isEmpty()) search(m_searchQuery);
        } else {
            loadDir(m_dir, false, 2); // explicit: validate + recount
        }
    }
    // freshMode: 0 cache ok, 1 bypass cache, 2 bypass + recount folders
    
void FileView::loadDir(const QString &path, bool resetScroll, int freshMode) {
        const qint64 loadT0 = g_bootClock.elapsed();
        m_pinboardName.clear();
        m_displayLabel.clear();
        const bool sameDir = path == m_dir;
        const bool wasSearch = m_searchMode;
        if (!sameDir && !m_dir.isEmpty() && !wasSearch) {
            m_scrollByDir[m_dir] = scrollAnchor();
            appSettings().setValue(
                "folderScroll/" + folderKey(m_dir), m_offset);
        }
        if (resetScroll) m_pendingQuery.clear();
        if (!sameDir) invalidateIndex();
        loadFolderCats(path); // per-folder type hiding, default show all
        // Hidden: per-folder manual override, else Settings default.
        {
            QSettings &st = appSettings();
            QString hk = folderKey(path);
            m_showHiddenFiles = st.contains("folderHiddenFiles/" + hk)
                ? st.value("folderHiddenFiles/" + hk).toBool()
                : g_hiddenFilesDefault;
            m_showHiddenFolders = st.contains("folderHiddenFolders/" + hk)
                ? st.value("folderHiddenFolders/" + hk).toBool()
                : g_hiddenFoldersDefault;
        }
        int sortVal = appSettings().value("folderSort/" + folderKey(path), -1).toInt();
        if (sortVal >= 0) {
            m_sortMode = SortMode(sortVal / 2);
            m_dirsFirst = sortVal % 2;
        }
        int token = ++m_loadToken;
        if (m_statCancel) m_statCancel->store(true);
        m_statToken = 0;
        m_statAll.clear();
        m_statInFlight.clear();
        m_loadingDir = path;
        if (!sameDir) m_reloadTimer.stop();
        bool showHiddenFiles = m_showHiddenFiles;
        bool showHiddenFolders = m_showHiddenFolders;
        if (isTrashDir(path)) // trashed dotfiles must stay restorable
            showHiddenFiles = showHiddenFolders = true;
        // Snapshot view state so filtering + sorting can run in the
        // listing worker; changing either triggers a fresh loadDir.
        int catMask = 0;
        for (int i = 0; i < 5; ++i) if (m_cats[i]) catMask |= (1 << i);
        SortMode sortMode = m_sortMode;
        bool dirsFirst = m_dirsFirst;
        if (!sameDir) m_thumbFailed.clear();
        emit status("Loading " + path + " …");
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
            qWarning() << "[load] start" << g_bootClock.elapsed() << "ms" << path << "token" << token;
        auto *watcher = new QFutureWatcher<ListedFolder>(this);
        connect(watcher, &QFutureWatcher<ListedFolder>::finished,
                this, [this, watcher, path, resetScroll, sameDir, wasSearch, token, freshMode, loadT0, showHiddenFiles, showHiddenFolders] {
            ListedFolder lr = watcher->result();
            watcher->deleteLater();
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                qWarning() << "[load]" << g_bootClock.elapsed() << path << "entries" << lr.entries.size()
                           << "token" << token << "current" << m_loadToken
                           << "error" << lr.error
                           << "guiPrep" << lr.submitMs - loadT0
                           << "queue" << lr.workerStartMs - lr.submitMs
                           << "readdir" << lr.readdirMs
                           << "sort" << lr.sortMs
                           << "deliver" << g_bootClock.elapsed() - lr.workerDoneMs
                           << "cache" << lr.fromCache;
            if (token != m_loadToken) return;
            m_loadingDir.clear();
            QVector<Entry> fresh = std::move(lr.entries);
            PreviewPack loadedPack = std::move(lr.pack);
            QElapsedTimer t; t.start();
            for (int i = 0; i < 5; ++i) m_hiddenCounts[i] = lr.hiddenCounts[i];
            m_hiddenDotFiles = lr.hiddenDotFiles;
            m_hiddenDotFolders = lr.hiddenDotFolders;
            emit hiddenChanged();
            const QString loadError = lr.error;
            const bool fromCache = lr.fromCache;
            const qint64 cacheAgeMs = lr.cacheAgeMs;
            // Stale-while-revalidate: cached paint is instant, but an
            // in-place edit / subfolder change while the folder was
            // closed moves no dir mtime, so validate in background.
            if (fromCache && cacheAgeMs > 2000 && freshMode == 0)
                QTimer::singleShot(0, this, [this, path, token] {
                    if (m_dir == path && m_loadToken == token)
                        loadDir(path, false, 2);
                });
            QStringList keepSelected;
            QString keepCurrent;
            if (sameDir && !resetScroll && !wasSearch) {
                keepSelected = selectedPaths();
                if (m_selected >= 0 && m_selected < m_entries.size())
                    keepCurrent = m_entries[m_selected].path;
            }
                if (!resetScroll && sameDir && !wasSearch && fresh.size() == m_baseEntries.size()) {
                    bool same = true;
                    for (int i = 0; i < fresh.size(); ++i)
                        if (fresh[i].name != m_baseEntries[i].name || fresh[i].mtime != m_baseEntries[i].mtime ||
                            fresh[i].size != m_baseEntries[i].size) { same = false; break; }
                    if (same) { // watcher fired on our own pack append: no-op
                        if (freshMode == 2) {
                            // Entries unchanged but a deep change can
                            // still stale recursive counts: recount.
                            for (auto *list : {&m_entries, &m_baseEntries})
                                for (auto &e : *list)
                                    if (e.isDir) {
                                        e.dirCount = -1;
                                        e.countRequested = false;
                                        g_countCache.remove(e.path);
                                    }
                            m_loadClock.restart();
                            requestVisibleThumbs();
                        }
                        return; // keep loaded pack; loadedPack is empty (files-first)
                    }
                }
                bool entriesChanged = false;
                if (sameDir && !wasSearch) {
                    auto keyOf = [](const Entry &e) {
                        return e.name + QChar(0x1f) + QString::number(e.mtime) +
                               QChar(0x1f) + QString::number(e.size);
                    };
                    QSet<QString> oldSet, newSet;
                    for (const Entry &e : m_baseEntries)
                        oldSet.insert(lr.namesOnly ? e.name : keyOf(e));
                    for (const Entry &e : fresh)
                        newSet.insert(lr.namesOnly ? e.name : keyOf(e));
                    entriesChanged = oldSet != newSet;
                    if (entriesChanged) invalidateIndex();
                    // Carry cached per-entry data across the reload so
                    // dots/embeddings/thumbs survive a watcher refresh.
                    QHash<QString, const Entry *> oldByKey;
                    for (const Entry &e : m_baseEntries) {
                        oldByKey.insert(keyOf(e), &e);
                        oldByKey.insert(e.name, &e); // names-first key
                    }
                    for (Entry &e : fresh) {
                        auto it = oldByKey.constFind(
                            e.statKnown ? keyOf(e) : e.name);
                        if (it == oldByKey.constEnd()) continue;
                        const Entry &o = *it.value();
                        if (!e.statKnown && o.statKnown) {
                            e.size = o.size; e.mtime = o.mtime;
                            e.statKnown = true;
                        }
                        e.thumb = o.thumb; e.colorHist = o.colorHist;
                        e.colorKnown = o.colorKnown; e.stats = o.stats;
                        e.dirCount = o.dirCount; e.dinoEmb = o.dinoEmb;
                        e.clipEmb = o.clipEmb; e.faceEmbs = o.faceEmbs;
                        e.faceChecked = o.faceChecked; e.ocrText = o.ocrText;
                    }
                }
                m_searchMode = false;
                m_searchQuery.clear();
                m_dir = path;
                m_loadClock.restart();
                closeOwnPreview();
                ++m_generation;
                m_countPool.clear(); // previous folder's queued counts
                m_entries = std::move(fresh);
                m_baseEntries = m_entries;
                // Fresh entries have no embeddings/dots: force rescan
                // of cached records even when revisiting same folder.
                if (!sameDir) { // m_dir already == path here; path!=m_dir was dead
                    m_embLoadedDir.clear();
                    m_embScanComplete = false;
                    m_embDone = m_embTotal = 0;
                    m_filterQuery.clear();
                    m_filterForceSem.clear();
                    if (m_paneFilter) {
                        QSignalBlocker b(m_paneFilter); m_paneFilter->clear();
                    }
                } else if (entriesChanged) {
                    // New/removed files: rescan cache (merged data above
                    // keeps dots for unchanged files meanwhile).
                    m_embLoadedDir.clear();
                    m_embScanComplete = false;
                }
                // Any search/filter worker still scoring the previous
                // folder must never land over this listing.
                ++m_filterGen; ++m_searchGen;
                m_filterPending = false;
                {
                    QMutexLocker lock(&m_packMutex);
                    m_pack = std::move(loadedPack);
                }
                m_packReady = false; // until async pack load lands below
                {
                    QString pdir = path;
                    int ptoken = token;
                    auto *pw = new QFutureWatcher<PreviewPack>(this);
                    connect(pw, &QFutureWatcher<PreviewPack>::finished, this,
                            [this, pw, ptoken, pdir] {
                        PreviewPack pk = pw->result();
                        pw->deleteLater();
                        // Dir, not token: stale-revalidate bumps the
                        // token and early-returns assuming the pack
                        // is loaded; token check discarded this load
                        // and m_packReady stayed false forever (thumb
                        // workers poll-waiting, settle never done).
                        (void)ptoken;
                        if (m_dir != pdir) return;
                        {
                            QMutexLocker lock(&m_packMutex);
                            m_pack = std::move(pk);
                        }
                        m_packReady = true;
                        dbgBoot("pack ready", m_dir);
                        requestVisibleThumbs();
                        queueEmbeddings();
                        update();
                    });
                    static QThreadPool *packPool = [] {
                        auto *p = new QThreadPool;
                        p->setMaxThreadCount(2);
                        return p;
                    }();
                    pw->setFuture(QtConcurrent::run(packPool, [pdir, view = QPointer<FileView>(this)] {
                        // Idle compaction: big pack, once per dir per session.
                        static QSet<QString> compacted;
                        static QMutex cm;
                        QString packPath = pdir + "/" + kPackName;
                        qint64 sz = QFileInfo(packPath).size();
                        bool doCompact = false;
                        {
                            QMutexLocker l(&cm);
                            if (!isInTrashPath(pdir) &&
                                sz > 8 * 1024 * 1024 &&
                                !compacted.contains(pdir)) {
                                compacted.insert(pdir);
                                doCompact = true;
                            }
                        }
                        PreviewPack pk;
                        pk.load(pdir); // icons first: compact after load
                        if (doCompact) {
                            // Compaction rewrites the pack, invalidating
                            // every offset in the loaded index: reload and
                            // hand the fresh index back, or later icon
                            // reads pread garbage and regenerate. Hop to
                            // the GUI thread first: QTimer needs its
                            // event loop, this runs on a pool thread.
                            QMetaObject::invokeMethod(qApp, [packPath, pdir, view] {
                                QTimer::singleShot(5000, qApp, [packPath, pdir, view] {
                                    (void)QtConcurrent::run([packPath, pdir, view] {
                                        compactPackFile(packPath, true);
                                        if (!view) return;
                                        PreviewPack fresh;
                                        fresh.load(pdir);
                                        QMetaObject::invokeMethod(view.data(),
                                            [view, pdir, fresh] {
                                                if (!view || view->m_dir != pdir) return;
                                                {
                                                    QMutexLocker lock(&view->m_packMutex);
                                                    view->m_pack = fresh;
                                                }
                                                view->m_packReady = true;
                                                for (auto &e : view->m_entries)
                                                    if (e.thumb.isNull()) e.thumbRequested = false;
                                                view->requestVisibleThumbs();
                                            }, Qt::QueuedConnection);
                                    });
                                });
                            }, Qt::QueuedConnection);
                        }
                        return pk;
                    }));
                }
                int cached = 0;
                for (auto &e : m_entries)
                    if ((e.kind == Kind::Image || e.kind == Kind::Video) && m_pack.has(e.name, e.mtime, e.size)) ++cached;
                m_selected = m_entries.isEmpty() ? -1 : 0;
                m_anchor = m_selected;
                m_selection.clear();
                if (m_selected >= 0) m_selection.insert(m_selected);
                if (!keepSelected.isEmpty()) {
                    m_selection.clear();
                    for (int i = 0; i < m_entries.size(); ++i) {
                        if (keepSelected.contains(m_entries[i].path))
                            m_selection.insert(i);
                        if (m_entries[i].path == keepCurrent) {
                            m_selected = i; m_anchor = i;
                        }
                    }
                    if (m_selection.isEmpty() && m_selected >= 0)
                        m_selection.insert(m_selected);
                }
                if (freshMode == 2 && sameDir)
                    for (auto *list : {&m_entries, &m_baseEntries})
                        for (auto &e : *list)
                            if (e.isDir && e.dirCount >= 0) {
                                e.dirCount = -1;
                                e.countRequested = false;
                                g_countCache.remove(e.path);
                            }
                if (resetScroll && !sameDir) {
                    auto it = m_scrollByDir.find(path);
                    if (it != m_scrollByDir.end()) {
                        // This child's own place, by index: pixel
                        // offsets pop when cols differ per child.
                        m_pendingAnchor = it.value();
                        m_hasPendingAnchor = true;
                        m_offset = it.value().offset;
                    } else
                        m_offset = appSettings()
                            .value("folderScroll/" + folderKey(path), 0)
                            .toInt();
                }
                else if (resetScroll) m_offset = 0;
                if (m_hasPendingAnchor) {
                    m_hasPendingAnchor = false;
                    ScrollAnchor pending = m_pendingAnchor;
                    // Entries landed: anchor by index, not pixels.
                    QTimer::singleShot(0, this, [this, pending] {
                        restoreScrollAnchor(pending);
                    });
                }
                if (!m_watcher->directories().isEmpty()) m_watcher->removePaths(m_watcher->directories());
                m_watcher->addPath(path);
                QString parentDir = QFileInfo(path).absolutePath();
                if (parentDir != path) m_watcher->addPath(parentDir);
                updateScroll();
                update();
                requestVisibleThumbs();
                // View may not have final geometry yet at load: retry once
                // settled so visible thumbs/icons actually get requested.
                QTimer::singleShot(120, this, [this] { requestVisibleThumbs(); update(); });
                if (!m_filterQuery.isEmpty()) applyFilters();
                queueEmbeddings();
                if (sameDir && !m_filterQuery.isEmpty()) {
                    m_preserveFilterScroll = m_offset;
                    applyFilters(); // fresh listing arrived unfiltered
                }
                if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                    qWarning() << "[load] handler" << t.elapsed() << "ms" << path;
                if (lr.namesOnly) {
                    m_statAll = lr.allEntries;
                    m_statDirMtimeMs = lr.dirMtimeMs;
                    startStatBackfill(token, path, showHiddenFiles,
                                      showHiddenFolders);
                }
                emit pathChanged(m_dir);
                if (!loadError.isEmpty())
                    emit status(loadError);
                else
                    emit status(QString("%1 items \u00b7 %2 icons \u00b7 drawn in %3 ms")
                                    .arg(m_entries.size()).arg(cached).arg(t.elapsed()));
        });
        // Dedicated pool: listing must never queue behind indexing/thumbs.
        static QThreadPool *listPool = [] {
            auto *p = new QThreadPool;
            p->setMaxThreadCount(2);
            return p;
        }();
        const qint64 submitMs = g_bootClock.elapsed();
        watcher->setFuture(QtConcurrent::run(listPool,
            [path, showHiddenFiles, showHiddenFolders, catMask, sortMode, dirsFirst, freshMode, submitMs] {
            ListedFolder res;
            res.submitMs = submitMs;
            res.workerStartMs = g_bootClock.elapsed();
            QElapsedTimer stage; stage.start();
            QVector<Entry> fresh;
            bool fromCache = false;
            if (freshMode == 0) {
                QMutexLocker lock(&g_listingMutex);
                auto it = g_listingCache.find(listingCacheKey(path, showHiddenFiles, showHiddenFolders));
                // 300s cache, but only while the dir itself is
                // untouched: create/delete/rename moves dir mtime,
                // so a closed folder changed externally relists on
                // re-enter instead of showing 5-min-stale entries.
                if (it != g_listingCache.end() &&
                    QDateTime::currentMSecsSinceEpoch() - it->ms < 300000 &&
                    QFileInfo(path).lastModified().toMSecsSinceEpoch() ==
                        it->dirMtimeMs) {
                    fresh = it->entries;
                    fromCache = true;
                    res.fromCache = true;
                    res.cacheAgeMs =
                        QDateTime::currentMSecsSinceEpoch() - it->ms;
                }
            }
            if (!fromCache) {
                // Capture before listing: a change mid-listing then
                // mismatches on next hit and relists.
                qint64 dirMtimeMs =
                    QFileInfo(path).lastModified().toMSecsSinceEpoch();
                // Raw readdir, not entryInfoList: measured 30k
                // files 500ms -> 111ms with fstatat per entry (VM).
                // Names-first for big folders (Blodo): d_type gives
                // dir/file + kind from extension, so names paint
                // after readdir alone (~30ms/30k); size/mtime are
                // statted visible-first by the GUI backfill and
                // merged before pack keys / embeddings / size sort
                // are trusted (Entry::statKnown). Links and
                // DT_UNKNOWN stat inline: isDir must be exact for
                // hidden/category filtering. Small folders stat
                // inline as before -- no churn where it buys ~0.
                // Always list dotfiles so they can be counted and
                // announced instead of the folder looking fake-empty;
                // they are filtered out below when hidden are off.
                DIR *d = ::opendir(QFile::encodeName(path).constData());
                if (!d) {
                    res.error = errno == ENOENT
                        ? "Folder does not exist: " + path
                        : "Folder is not readable (permissions or "
                          "unmounted vault?): " + path;
                } else {
                    const int dfd = ::dirfd(d);
                    QString base = path.endsWith('/') && path.size() > 1
                                       ? path.left(path.size() - 1) : path;
                    if (base == "/") base.clear();
                    struct RawName { QByteArray name; unsigned char type; };
                    QVector<RawName> raw;
                    while (const dirent *de = ::readdir(d)) {
                        const char *name = de->d_name;
                        if (name[0] == '.' &&
                            (!name[1] || (name[1] == '.' && !name[2])))
                            continue;
                        if (isPackFile(name)) continue;
                        raw.push_back({QByteArray(name), de->d_type});
                    }
                    const int kNamesFirstMin = [] {
                        bool ok = false;
                        int v = qEnvironmentVariableIntValue(
                            "PHOTON_NAMES_FIRST_MIN", &ok);
                        return ok && v > 0 ? v : 2000;
                    }();
                    res.namesOnly = raw.size() >= kNamesFirstMin;
                    res.dirMtimeMs = dirMtimeMs;
                    fresh.reserve(raw.size());
                    for (const RawName &rn : raw) {
                        const char *name = rn.name.constData();
                        QString qname = QFile::decodeName(name);
                        for (const char *p = name; *p; ++p)
                            if (uchar(*p) >= 128) {
                                if (QFile::encodeName(qname) != name)
                                    qname.clear();
                                break;
                            }
                        if (qname.isEmpty()) continue;
                        Entry e;
                        e.name = qname;
                        e.path = base + '/' + qname;
                        const bool needStat = !res.namesOnly ||
                            rn.type == DT_LNK || rn.type == DT_UNKNOWN;
                        if (needStat) {
                            struct stat st;
                            if (::fstatat(dfd, name, &st, 0) != 0 &&
                                ::fstatat(dfd, name, &st,
                                          AT_SYMLINK_NOFOLLOW) != 0)
                                continue; // vanished mid-listing
                            e.isDir = S_ISDIR(st.st_mode);
                            e.size = qint64(st.st_size);
                            e.mtime = qint64(st.st_mtime);
                        } else {
                            e.isDir = rn.type == DT_DIR;
                            e.statKnown = false;
                        }
                        e.kind = kindOf(e.name, e.isDir);
                        e.filterNameLower = lowerFast(e.name);
                        e.filterPathLower = e.filterNameLower;
                        int dot = e.name.lastIndexOf('.');
                        e.filterExtLower = dot >= 0
                            ? lowerFast(e.name.mid(dot + 1)) : QString();
                        e.filterMetaReady = true;
                        fresh.push_back(std::move(e));
                    }
                    ::closedir(d);
                }
                if (res.error.isEmpty() && !res.namesOnly) {
                    // Names-only listings cache after backfill merge,
                    // never with placeholder size/mtime.
                    QMutexLocker lock(&g_listingMutex);
                    g_listingCache[listingCacheKey(path, showHiddenFiles, showHiddenFolders)] =
                        {QDateTime::currentMSecsSinceEpoch(), dirMtimeMs, fresh};
                    pruneListingCacheLocked();
                }
            }
            res.readdirMs = stage.elapsed(); stage.restart();
            // Category filtering + sort here, not on the UI thread.
            QVector<Entry> visible;
            visible.reserve(fresh.size());
            for (auto &e : fresh) {
                if (e.name.startsWith('.') &&
                    !(e.isDir ? showHiddenFolders : showHiddenFiles)) {
                    if (e.isDir) res.hiddenDotFolders++; else res.hiddenDotFiles++;
                    if (res.namesOnly) res.allEntries.push_back(std::move(e));
                    continue;
                }
                int cat = e.kind == Kind::Dir ? 0 : e.kind == Kind::Image ? 1
                        : e.kind == Kind::Video ? 2 : e.kind == Kind::Audio ? 3 : 4;
                if (!(catMask & (1 << cat))) {
                    res.hiddenCounts[cat]++;
                    if (res.namesOnly) res.allEntries.push_back(std::move(e));
                    continue;
                }
                visible.push_back(std::move(e));
            }
            sortEntries(visible,
                        res.namesOnly && (sortMode == SortMode::SizeBig ||
                                          sortMode == SortMode::SizeSmall ||
                                          sortMode == SortMode::ModifiedNew ||
                                          sortMode == SortMode::ModifiedOld)
                            ? SortMode::Name : sortMode,
                        dirsFirst);
            res.sortMs = stage.elapsed();
            res.entries = std::move(visible);
            res.workerDoneMs = g_bootClock.elapsed();
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                qWarning() << "[load] listed" << path << visible.size();
            // Pack parse NOT in listing path: huge packs must not delay
            // showing files. Loaded async after listing lands.
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                qWarning() << "[load] pack deferred" << path;
            return res;
        }));
    }
    // Names-first backfill: stat visible window first (thumbs/pack
    // keys unblock immediately), then the rest in chunks. Merge is
    // in place by name so selection/scroll/thumbs survive; final
    // chunk resorts size/mtime order, caches the full listing, and
    // re-runs filter/embeddings that were deferred on statKnown.
    void FileView::startStatBackfill(int token, const QString &path,
                                     bool showHiddenFiles,
                                     bool showHiddenFolders) {
        m_statToken = token;
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        m_statCancel = cancel;
        QStringList order;
        QSet<QString> queued;
        auto pushUnknown = [&](const Entry &e) {
            if (!e.statKnown && !queued.contains(e.name)) {
                queued.insert(e.name);
                order.push_back(e.name);
            }
        };
        int vFirst = 0, vLast = 0;
        visibleRange(400, &vFirst, &vLast);
        const int visibleCount = qMax(0, vLast - vFirst);
        for (int i = vFirst; i < vLast && i < m_entries.size(); ++i)
            pushUnknown(m_entries[i]);
        const int firstChunk = order.size();
        for (const Entry &e : m_entries) pushUnknown(e);
        for (const Entry &e : m_statAll) pushUnknown(e);
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
            qWarning() << "[names-first]" << path << "unknown" << order.size()
                       << "visible" << visibleCount;
        if (order.isEmpty()) {
            mergeStats({}, true, token, path, showHiddenFiles,
                       showHiddenFolders);
            return;
        }
        for (const QString &n : order) m_statInFlight.insert(n);
        auto self = QPointer<FileView>(this);
        runGlobal([self, cancel, token, path, order, firstChunk,
                   showHiddenFiles, showHiddenFolders] {
            QString base = path.endsWith('/') && path.size() > 1
                               ? path.left(path.size() - 1) : path;
            if (base == "/") base.clear();
            int i = 0;
            while (i < order.size()) {
                if (cancel->load()) return;
                int chunk = i == 0 && firstChunk > 0
                                ? qMin(firstChunk, 512) : 4096;
                int end = qMin(int(order.size()), i + chunk);
                QVector<StatResult> batch;
                batch.reserve(end - i);
                for (; i < end; ++i) {
                    StatResult r;
                    r.name = order[i];
                    QByteArray p = QFile::encodeName(base + '/' + r.name);
                    struct stat st;
                    if (::stat(p.constData(), &st) == 0 ||
                        ::lstat(p.constData(), &st) == 0) {
                        r.ok = true;
                        r.isDir = S_ISDIR(st.st_mode);
                        r.size = qint64(st.st_size);
                        r.mtime = qint64(st.st_mtime);
                    }
                    batch.push_back(std::move(r));
                }
                const bool finalBatch = i >= order.size();
                if (!self) return;
                QMetaObject::invokeMethod(self.data(),
                    [self, batch, finalBatch, token, path,
                     showHiddenFiles, showHiddenFolders] {
                        if (self)
                            self->mergeStats(batch, finalBatch, token, path,
                                             showHiddenFiles,
                                             showHiddenFolders);
                    }, Qt::QueuedConnection);
            }
        });
    }
    void FileView::statVisibleNow(const QStringList &names) {
        QStringList todo;
        for (const QString &n : names)
            if (!m_statInFlight.contains(n)) {
                m_statInFlight.insert(n);
                todo.push_back(n);
            }
        if (todo.isEmpty() || m_dir.isEmpty()) return;
        const int token = m_loadToken;
        const QString path = m_dir;
        auto self = QPointer<FileView>(this);
        runGlobal([self, token, path, todo] {
            QString base = path.endsWith('/') && path.size() > 1
                               ? path.left(path.size() - 1) : path;
            if (base == "/") base.clear();
            QVector<StatResult> batch;
            for (const QString &name : todo) {
                StatResult r;
                r.name = name;
                QByteArray p = QFile::encodeName(base + '/' + name);
                struct stat st;
                if (::stat(p.constData(), &st) == 0 ||
                    ::lstat(p.constData(), &st) == 0) {
                    r.ok = true;
                    r.isDir = S_ISDIR(st.st_mode);
                    r.size = qint64(st.st_size);
                    r.mtime = qint64(st.st_mtime);
                }
                batch.push_back(std::move(r));
            }
            if (!self) return;
            QMetaObject::invokeMethod(self.data(),
                [self, batch, token, path] {
                    if (self)
                        self->mergeStats(batch, false, token, path,
                                         false, false);
                }, Qt::QueuedConnection);
        });
    }
    void FileView::mergeStats(const QVector<StatResult> &batch,
                              bool finalBatch, int token,
                              const QString &path, bool showHiddenFiles,
                              bool showHiddenFolders) {
        if (token != m_loadToken || m_dir != path) return;
        QHash<QString, StatResult> byName;
        byName.reserve(batch.size() * 2);
        for (const StatResult &r : batch) {
            byName.insert(r.name, r);
            m_statInFlight.remove(r.name);
        }
        auto apply = [&](QVector<Entry> &list) {
            for (int i = list.size() - 1; i >= 0; --i) {
                Entry &e = list[i];
                if (e.statKnown) continue;
                auto it = byName.constFind(e.name);
                if (it == byName.constEnd()) continue;
                if (!it->ok) { list.removeAt(i); continue; } // vanished
                e.size = it->size;
                e.mtime = it->mtime;
                e.isDir = it->isDir;
                e.kind = kindOf(e.name, e.isDir);
                e.statKnown = true;
                e.sizeCache.clear();
                e.dateCache.clear();
                e.cellCache = QPixmap();
                e.labelCache = QPixmap();
                e.cellCacheKey = e.labelCacheKey = 0;
            }
        };
        apply(m_entries);
        apply(m_baseEntries);
        apply(m_statAll);
        if (!finalBatch) {
            update();
            requestVisibleThumbs();
            return;
        }
        m_statToken = 0;
        m_statInFlight.clear();
        // Cache the completed listing (base + filtered-out =
        // pre-filter). Over the 20k cache cap: skip, a 30k-entry
        // copy on the GUI thread costs more than it saves.
        if (m_baseEntries.size() + m_statAll.size() <= 20000) {
            QVector<Entry> all = m_baseEntries;
            all += m_statAll;
            QMutexLocker lock(&g_listingMutex);
            g_listingCache[listingCacheKey(path, showHiddenFiles,
                                           showHiddenFolders)] =
                {QDateTime::currentMSecsSinceEpoch(), m_statDirMtimeMs,
                 std::move(all)};
            pruneListingCacheLocked();
        }
        m_statAll.clear();
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
            qWarning() << "[names-first] backfill done" << path
                       << m_loadClock.elapsed() << "ms since load";
        const bool resort = m_sortMode == SortMode::SizeBig ||
                            m_sortMode == SortMode::SizeSmall ||
                            m_sortMode == SortMode::ModifiedNew ||
                            m_sortMode == SortMode::ModifiedOld;
        if (resort) {
            QStringList keepSelected = selectedPaths();
            QString keepCurrent, anchorPath;
            if (m_selected >= 0 && m_selected < m_entries.size())
                keepCurrent = m_entries[m_selected].path;
            int vFirst = 0, vLast = 0;
            visibleRange(0, &vFirst, &vLast);
            if (vFirst < m_entries.size()) anchorPath = m_entries[vFirst].path;
            const int anchorRow = m_grid && cols() > 0 ? vFirst / cols()
                                                       : vFirst;
            const int intra = m_offset - anchorRow * cellH();
            sortEntries(m_baseEntries, m_sortMode, m_dirsFirst);
            if (m_filterQuery.isEmpty() && m_colorBucket < 0 &&
                !m_simActive)
                m_entries = m_baseEntries;
            else
                sortEntries(m_entries, m_sortMode, m_dirsFirst);
            m_selection.clear();
            for (int i = 0; i < m_entries.size(); ++i) {
                if (keepSelected.contains(m_entries[i].path))
                    m_selection.insert(i);
                if (m_entries[i].path == keepCurrent) {
                    m_selected = i; m_anchor = i;
                }
                if (m_entries[i].path == anchorPath) {
                    int row = m_grid && cols() > 0 ? i / cols() : i;
                    m_offset = qMax(0, row * cellH() + intra);
                }
            }
            if (m_selection.isEmpty() && m_selected >= 0 &&
                m_selected < m_entries.size())
                m_selection.insert(m_selected);
            updateScroll();
        }
        update();
        requestVisibleThumbs();
        if (!m_filterQuery.isEmpty() || m_colorBucket >= 0 || m_simActive)
            applyFilters(); // colour/sem/size tokens now exact
        queueEmbeddings();
    }
    // Text query embeddings are computed on a worker and cached, so typing
    // never blocks the UI thread on ONNX inference.
    
bool FileView::textEmbeddingCached(const QString &query, QVector<float> *out) {
        auto it = m_textCache.find(query);
        if (it == m_textCache.end()) return false;
        m_textCacheOrder.removeAll(query);
        m_textCacheOrder.append(query);
        if (out) *out = it.value();
        return true;
    }
    void FileView::pumpTextEmbedding() {
        if (!m_textRunning.isEmpty()) return;
        QString q;
        if (!m_searchSemWant.isEmpty()) q = m_searchSemWant;
        else if (!m_filterSemWant.isEmpty()) q = m_filterSemWant;
        if (q.isEmpty() || m_textCache.contains(q)) return;
        ensureEmbedWarmup();
        m_textRunning = q;
        m_textPool.start([this, q] {
            QVector<float> v = Embed::textEnsemble(q);
            QMetaObject::invokeMethod(this, [this, q, v] {
                m_textRunning.clear();
                while (m_textCache.size() >= 128 && !m_textCacheOrder.isEmpty())
                    m_textCache.remove(m_textCacheOrder.takeFirst());
                if (!m_textCache.contains(q)) m_textCacheOrder.append(q);
                m_textCache.insert(q, v);
                if (m_searchSemWant == q) m_searchSemWant.clear();
                if (m_filterSemWant == q) m_filterSemWant.clear();
                if (m_searchMode && m_indexReady && !m_searchQuery.isEmpty() &&
                    m_searchQuery.trimmed() == q && q.size() >= 3) {
                    rerankSearch();
                } else if (!m_filterQuery.isEmpty()) {
                    FilterSpec spec = parseFilterQuery();
                    if (!spec.semQuery.isEmpty() && m_textCache.contains(spec.semQuery))
                        applyFilters();
                }
                pumpTextEmbedding();
            }, Qt::QueuedConnection);
        });
    }
    FileView::FilterSpec FileView::parseFilterQuery() const {
        FilterSpec spec;
        for (const QString &t : m_filterQuery.toLower().split(' ', Qt::SkipEmptyParts)) {
            if (t == "indexed:" || t == "indexed:yes") spec.indexedOnly = true;
            else if (t.startsWith("tag:")) spec.tagTokens.push_back(t.mid(4));
            else if (t.startsWith("sem:"))
                spec.semQuery = QString(t.mid(4)).replace('_', ' ');
            else spec.tokens.push_back(t);
        }
        spec.semExplicit = !spec.semQuery.isEmpty();
        if (!spec.semExplicit && m_filterForceSem == m_filterQuery.trimmed() &&
            spec.tagTokens.isEmpty() && m_colorBucket < 0 && !m_simActive)
            spec.semQuery = m_filterQuery.trimmed(); // no name hits: meaning
        else if (!spec.semExplicit && m_filterQuery.trimmed().contains(' ') &&
            m_filterQuery.trimmed().size() >= 3 &&
            spec.tagTokens.isEmpty() && m_colorBucket < 0 && !m_simActive)
            spec.semQuery = m_filterQuery.trimmed(); // plain words search meaning too
        return spec;
    }
    // Search: index built once per root in background, then ranked per keystroke.
    // Name/OCR hits render immediately; semantic ranking streams in off-thread.
    
void FileView::search(const QString &query) {
        if (query.trimmed().isEmpty()) {
            m_pendingQuery.clear();
            m_searchQuery.clear();
            m_searchSemWant.clear();
            loadDir(m_dir, false);
            return;
        }
        m_searchQuery = query;
        m_searchSemWant.clear();
        if (!m_indexReady || m_indexRoot != m_dir) {
            if (!m_indexBuilding) {
                m_indexBuilding = true;
                m_indexRoot = m_dir;
                m_index.clear();
                m_indexReady = false;
                m_indexStreamClock.start();
                quint64 gen = m_indexGen;
                QString root = m_dir;
                bool showHidden = m_showHiddenFiles || m_showHiddenFolders;
                auto cancel = std::make_shared<std::atomic<bool>>(false);
                m_indexCancel = cancel;
                auto *watcher = new QFutureWatcher<void>(this);
                connect(watcher, &QFutureWatcher<void>::finished, this,
                        [this, watcher, gen] {
                            m_indexBuilding = false;
                            m_indexCancel.reset();
                            watcher->deleteLater();
                            if (gen != m_indexGen) {
                                if (!m_pendingQuery.isEmpty()) search(m_pendingQuery);
                                return;
                            }
                            m_indexReady = true;
                            if (m_indexSemanticWant) ensureSemanticIndex();
                            QString q = m_pendingQuery;
                            m_pendingQuery.clear();
                            if (!q.isEmpty()) search(q);
                            else if (!m_searchQuery.isEmpty()) refreshSearchFromIndex();
                        });
                auto self = QPointer<FileView>(this);
                watcher->setFuture(QtConcurrent::run([root, showHidden, cancel, self, gen] {
                    auto sink = [self, gen](QVector<IndexEntry> &&batch) {
                        if (!self) return;
                        auto held = std::make_shared<QVector<IndexEntry>>(std::move(batch));
                        QMetaObject::invokeMethod(self.data(), [self, gen, held]() {
                            if (!self || gen != self->m_indexGen) return;
                            FileView *v = self.data();
                            v->m_index.reserve(v->m_index.size() + held->size());
                            for (IndexEntry &e : *held) v->m_index.push_back(std::move(e));
                            const bool first = !v->m_indexReady;
                            if (first) v->m_indexReady = true;
                            if (first && !v->m_pendingQuery.isEmpty()) {
                                QString q = v->m_pendingQuery;
                                v->m_pendingQuery.clear();
                                v->search(q);
                            } else if (!v->m_searchQuery.isEmpty() &&
                                       v->m_filterQuery.isEmpty() && v->m_colorBucket < 0 &&
                                       (!v->m_indexBuilding ||
                                        v->m_indexStreamClock.elapsed() >= 1000)) {
                                v->m_indexStreamClock.restart();
                                v->refreshSearchFromIndex();
                            }
                        }, Qt::QueuedConnection);
                    };
                    buildIndex(root, showHidden, nullptr, cancel.get(), sink);
                }));
            }
            m_pendingQuery = query;
            emit status("Building filename index for " + m_dir + " …");
            return;
        }
        m_pendingQuery.clear();
        m_filterQuery.clear();
        QVector<float> semEmb;
        bool semPending = false;
        const QString semQuery = query.trimmed();
        if (semQuery.size() >= 3) {
            ensureSemanticIndex();
            if (!textEmbeddingCached(semQuery, &semEmb)) {
                m_searchSemWant = semQuery;
                semPending = true;
                pumpTextEmbedding();
            }
        }
        showSearchResults(query, semEmb, semPending);
    }
    // Attach CLIP/OCR to the name-only index in the background, once,
    // when a query long enough for semantic/OCR matching is made.
    
void FileView::ensureSemanticIndex() {
        if (m_indexSemanticReady || m_indexSemanticLoading) return;
        if (!m_indexReady || m_indexRoot != m_dir) { m_indexSemanticWant = true; return; }
        m_indexSemanticLoading = true;
        const quint64 gen = m_indexGen;
        const QString root = m_dir;
        QVector<IndexEntry> snapshot = m_index;
        m_queryPool.start([this, gen, root, snapshot]() mutable {
            QVector<IndexEntry> filled = attachSemanticData(std::move(snapshot), root);
            QMetaObject::invokeMethod(this, [this, gen, root, filled = std::move(filled)]() mutable {
                m_indexSemanticLoading = false;
                if (gen != m_indexGen || root != m_dir) return;
                // Index may have grown while attaching: keep the larger
                // name set and re-attach rather than dropping entries.
                if (filled.size() < m_index.size()) { ensureSemanticIndex(); return; }
                m_index = std::move(filled);
                m_indexSemanticReady = true;
                if (!m_searchQuery.isEmpty()) refreshSearchFromIndex();
            }, Qt::QueuedConnection);
        });
    }
    void FileView::refreshSearchFromIndex() {
        if (m_searchQuery.isEmpty() || m_indexRoot != m_dir) return;
        QVector<float> semEmb;
        bool semPending = false;
        const QString semQuery = m_searchQuery.trimmed();
        if (semQuery.size() >= 3) {
            ensureSemanticIndex();
            if (!textEmbeddingCached(semQuery, &semEmb)) {
                m_searchSemWant = semQuery;
                semPending = true;
                pumpTextEmbedding();
            }
        }
        showSearchResults(m_searchQuery, semEmb, semPending, true);
    }
    void FileView::rerankSearch() {
        if (!m_indexReady || m_indexRoot != m_dir || m_searchQuery.isEmpty()) return;
        const QString semQuery = m_searchQuery.trimmed();
        QVector<float> semEmb;
        if (semQuery.size() < 3 || !textEmbeddingCached(semQuery, &semEmb)) return;
        showSearchResults(m_searchQuery, semEmb, false, true);
    }
    // Scoring runs on the query pool; only the finished top-500 lands on
    // the UI thread. A generation token drops stale keystrokes, and
    // streamed index refreshes preserve selection/scroll instead of
    // resetting them every 300 ms.
    
void FileView::showSearchResults(const QString &query, const QVector<float> &semEmb, bool semPending, bool preserveSelection) {
        const quint64 gen = ++m_searchGen;
        QVector<IndexEntry> index = m_index; // shared strings/vectors
        const QString dir = m_dir;
        const QString selectedPath = preserveSelection && m_selected >= 0 &&
                                             m_selected < m_entries.size()
                                         ? m_entries[m_selected].path : QString();
        const int savedOffset = m_offset;
        m_queryPool.start([this, gen, query, semEmb, semPending, index, dir,
                           selectedPath, savedOffset]() mutable {
            QElapsedTimer t; t.start();
            QStringList tokens = query.toLower().split(' ', Qt::SkipEmptyParts);
            struct Scored { int score; int idx; };
            QVector<Scored> hits;
            for (int i = 0; i < index.size(); ++i) {
                const IndexEntry &e = index[i];
                int sc = scoreMatch(e.nameLower, e.pathLower, tokens);
                if (!e.ocrText.isEmpty()) {
                    bool all = true;
                    for (const QString &tok : tokens)
                        if (!e.ocrText.contains(tok)) { all = false; break; }
                    if (all) sc = qMax(sc, 500);
                }
                if (!semEmb.isEmpty() && !e.clipEmb.isEmpty()) {
                    float cos = Embed::cosine(semEmb, e.clipEmb);
                    if (cos > 0.18f) sc = qMax(sc, int(cos * 1000));
                }
                if (sc > 0) hits.push_back({sc + (e.isDir ? 5 : 0), i});
            }
            auto byScore = [](const Scored &a, const Scored &b) { return a.score > b.score; };
            if (hits.size() > 500) {
                std::nth_element(hits.begin(), hits.begin() + 500, hits.end(), byScore);
                hits.resize(500);
            }
            std::sort(hits.begin(), hits.end(), byScore);
            QVector<Entry> entries;
            entries.reserve(hits.size());
            for (const Scored &h : hits) {
                const IndexEntry &ie = index[h.idx];
                Entry e;
                e.path = QDir(dir).filePath(ie.rel);
                e.name = ie.rel; // show relative path in search results
                e.isDir = ie.isDir; e.size = ie.size;
                e.mtime = ie.mtime;
                e.kind = ie.kind;
                e.filterNameLower = ie.nameLower;
                e.filterPathLower = e.name.toLower();
                e.filterExtLower = QFileInfo(ie.nameLower).suffix();
                e.filterMetaReady = true;
                entries.push_back(std::move(e));
            }
            const qint64 elapsed = t.elapsed();
            const int indexSize = index.size();
            QMetaObject::invokeMethod(this, [this, gen, query, semPending,
                                             entries = std::move(entries),
                                             selectedPath, savedOffset,
                                             elapsed, indexSize]() mutable {
                if (gen != m_searchGen) return; // newer keystroke owns the view
                m_searchMode = true;
                ++m_generation;
                m_entries = std::move(entries);
                m_baseEntries = m_entries;
                if (!m_filterQuery.isEmpty() || m_colorBucket >= 0) { applyFilters(); return; }
                m_selected = m_entries.isEmpty() ? -1 : 0;
                if (!selectedPath.isEmpty())
                    for (int i = 0; i < m_entries.size(); ++i)
                        if (m_entries[i].path == selectedPath) { m_selected = i; break; }
                m_anchor = m_selected;
                m_selection.clear();
                if (m_selected >= 0) m_selection.insert(m_selected);
                m_offset = selectedPath.isEmpty() ? 0 : savedOffset;
                updateScroll();
                if (!selectedPath.isEmpty())
                    m_scroll->setValue(qMin(m_offset, m_scroll->maximum()));
                update();
                requestVisibleThumbs();
                if (semPending) {
                    emit status(QString("%1 name matches for \"%2\" · semantic ranking…")
                                    .arg(m_entries.size()).arg(query));
                } else {
                    emit status(QString("%1 results for \"%2\" · ranked in %3 ms over %4 indexed names")
                                    .arg(m_entries.size()).arg(query).arg(elapsed).arg(indexSize));
                }
            }, Qt::QueuedConnection);
        });
    }
    void FileView::invalidateIndex() {
        if (m_indexCancel) m_indexCancel->store(true);
        ++m_indexGen;
        ++m_searchGen; ++m_filterGen; // stale query results never land
        m_indexSemanticReady = m_indexSemanticLoading = m_indexSemanticWant = false;
        m_index.clear(); m_index.squeeze();
        m_indexRoot.clear();
        m_pendingQuery.clear();
        m_searchSemWant.clear();
        m_filterSemWant.clear();
        m_indexReady = false;
    }
    bool FileView::hoverPath(const QString &path) { // for --hover-shot diagnostics
        for (int i = 0; i < m_entries.size(); ++i)
            if (m_entries[i].path == path) {
                m_hover = i; m_selected = i;
                QCursor::setPos(mapToGlobal(cellRect(i).center()));
                m_forceHover = true; // explicit request, not mouse hover
                showHover();
                m_forceHover = false;
                return true;
            }
        return false;
    }
    void FileView::focusPaneFilter() {
        if (m_paneFilter) { m_paneFilter->setFocus(); m_paneFilter->selectAll(); }
    }
    bool FileView::eventFilter(QObject *obj, QEvent *ev) {
        if (m_filterBar && (obj == m_filterBar ||
            m_filterBar->isAncestorOf(qobject_cast<QWidget *>(obj))) &&
            (ev->type() == QEvent::Enter || ev->type() == QEvent::MouseMove ||
             ev->type() == QEvent::FocusIn)) {
            closePreviewNow();
        }
        if (obj == m_paneFilter) {
            if (ev->type() == QEvent::KeyPress &&
                static_cast<QKeyEvent *>(ev)->key() == Qt::Key_Escape) {
                m_paneFilter->clear(); // textChanged -> setFilter("")
                setFocus();
                return true;
            }
            if (ev->type() == QEvent::DragEnter || ev->type() == QEvent::Drop) {
                auto *de = static_cast<QDropEvent *>(ev);
                if (de->mimeData()->hasUrls()) {
                    de->acceptProposedAction();
                    if (ev->type() == QEvent::Drop)
                        for (const QUrl &u : de->mimeData()->urls())
                            if (u.isLocalFile()) { setSimilarityRef(u.toLocalFile()); break; }
                    return true;
                }
            }
        }
        return QWidget::eventFilter(obj, ev);
    }
    // Ctrl+I fuzzy filter + colour filter over the current listing
    // (folder or search results). Either or both may be active.
    
void FileView::setFilter(const QString &query) {
        if (!m_searchMode && !m_dir.isEmpty())
            appSettings().setValue(
                "folderFilter/" + folderKey(m_dir), query.trimmed());
        if (query.trimmed().isEmpty()) { m_dupGroup.clear(); if (m_dupCancel) m_dupCancel->store(true); }
        m_filterQuery = query.trimmed();
        if (m_filterForceSem != m_filterQuery) m_filterForceSem.clear();
        applyFilters();
    }
    void FileView::setColorFilter(int bucket, float minFrac, const QString &name) {
        m_colorBucket = bucket;
        m_colorMinFrac = minFrac;
        m_colorName = name;
        m_colorTimer.start(); // coalesce hue/amount drags (16 ms)
    }
    // Colour/tag/similarity inputs for one entry, worker-thread safe:
    // never touches QPixmap. Uses the UI-captured thumb image when given,
    // otherwise reads the folder pack (shared single-pass index, pread).
    
bool FileView::ensureColorWorker(Entry &e, const QHash<QString, QImage> &thumbImages, QHash<QString, PreviewPack> &packCache, QImage *imgOut, bool needStats, bool allowWrite) {
        if (e.colorKnown && (!needStats || e.stats.known)) {
            if (imgOut) *imgOut = thumbImages.value(e.path);
            return true;
        }
        const QString dir = QFileInfo(e.path).absolutePath();
        const QString name = QFileInfo(e.path).fileName();
        auto packFor = [&]() -> PreviewPack & {
            auto it = packCache.find(dir);
            if (it == packCache.end()) {
                PreviewPack pack;
                pack.load(dir);
                if (packCache.size() >= 64) packCache.clear();
                it = packCache.insert(dir, pack);
            }
            return it.value();
        };
        if (!e.statKnown) return false; // pack key needs mtime/size
        // hist: record (16 floats, +5 stats when known) beats decoding
        // the pack thumb + histogram on every restart's colour-first.
        if (!imgOut && !e.colorKnown) {
            QByteArray raw = packFor().readRawAs("hist:", name, e.mtime, e.size);
            if (raw.size() == 16 * 4 || raw.size() == 21 * 4) {
                const float *f = reinterpret_cast<const float *>(raw.constData());
                bool sane = true;
                for (int i = 0; i < raw.size() / 4; ++i)
                    if (!(f[i] >= -0.01f && f[i] <= 1.01f)) sane = false;
                if (sane) {
                    e.colorHist = QVector<float>(f, f + 16);
                    e.colorKnown = true;
                    if (raw.size() == 21 * 4) {
                        e.stats = {f[16], f[17], f[18], f[19], f[20], true};
                        return true;
                    }
                    if (!needStats) return true;
                }
            }
        }
        QImage img = thumbImages.value(e.path);
        if (img.isNull())
            img = packFor().readThumb(name, e.mtime, e.size);
        if (img.isNull()) return false;
        if (!e.colorKnown) e.colorHist = colorHistogram(img);
        if (needStats && !e.stats.known) e.stats = imageStats(img);
        e.colorKnown = true;
        if (allowWrite && !isInTrashPath(dir)) {
            QVector<float> rec = e.colorHist;
            if (e.stats.known)
                rec += {e.stats.skin, e.stats.green, e.stats.sky,
                        e.stats.edge, e.stats.bright};
            if (rec.size() == 16 || rec.size() == 21)
                PreviewPack::appendAsyncPrefix(
                    dir, "hist:", name, e.mtime, e.size,
                    QByteArray(reinterpret_cast<const char *>(rec.constData()),
                               rec.size() * 4));
        }
        if (imgOut) *imgOut = img;
        return true;
    }
    // Filter scoring (incl. colour decode/histograms and similarity
    // descriptors) runs on the query pool over a snapshot; generation +
    // pending coalescing mean stale keystrokes/hue drags never land.
    // Scoring logic is identical to the old UI-thread loop.
    
void FileView::applyFilters() {
        QElapsedTimer filtT; filtT.start();
        auto filtDbg = [&] {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                qWarning() << "[filter] gui" << filtT.elapsed() << "ms entries"
                           << m_entries.size() << "base" << m_baseEntries.size();
        };
        // Merge back thumbnails/colours generated while filtered.
        QHash<QString, int> prevIndex;
        prevIndex.reserve(m_entries.size() * 2);
        for (int i = 0; i < m_entries.size(); ++i)
            prevIndex.insert(m_entries[i].path, i);
        for (Entry &e : m_baseEntries) {
            auto it = prevIndex.constFind(e.path);
            if (it == prevIndex.constEnd()) continue;
            const Entry &src = m_entries[it.value()];
            if (e.thumb.isNull()) {
                e.thumb = src.thumb;
                e.tintCached = src.tintCached;
                e.tintCache = src.tintCache;
            }
            if (!e.colorKnown && src.colorKnown) { e.colorHist = src.colorHist; e.colorKnown = true; }
            if (!e.stats.known && src.stats.known) e.stats = src.stats;
            if (e.dinoEmb.isEmpty()) e.dinoEmb = src.dinoEmb;
            if (e.clipEmb.isEmpty()) e.clipEmb = src.clipEmb;
            if (e.ocrText.isEmpty()) e.ocrText = src.ocrText;
        }
        if (m_filterQuery.isEmpty() && m_colorBucket < 0 && !m_simActive &&
            m_dupGroup.isEmpty()) {
            ++m_filterGen; m_filterPending = false;
            m_filterSemWant.clear();
            m_entries = m_baseEntries;
            finishFilterApply(false);
            filtDbg();
            return;
        }
        if (m_filterRunning) { m_filterPending = true; ++m_filterGen; return; } // cancel stale run
        FilterSpec spec = parseFilterQuery();
        if (!spec.tokens.isEmpty() && spec.tagTokens.isEmpty() &&
            spec.semQuery.isEmpty() && !spec.indexedOnly &&
            m_colorBucket < 0 && !m_simActive && m_dupGroup.isEmpty()) {
            auto compiled = compileFilterTokens(spec.tokens);
            QVector<Entry> result;
            for (Entry &e : m_baseEntries) {
                if (filterScoreEntry(e, compiled) > 0) { result.push_back(e); continue; }
                if (!e.ocrText.isEmpty()) {
                    bool all = true;
                    for (const QString &t : spec.tokens)
                        if (!e.ocrText.contains(t)) { all = false; break; }
                    if (all) result.push_back(e);
                }
            }
            bool semFallback = result.isEmpty() && !m_filterQuery.contains(' ') &&
                m_filterQuery.size() >= 3 && !m_filterQuery.contains(':') &&
                m_filterForceSem != m_filterQuery;
            if (!semFallback) {
                ++m_filterGen;
                m_filterSemWant.clear();
                m_entries = std::move(result);
                emit status(QString("Filter \"%1\": %2 of %3 shown")
                                .arg(m_filterQuery).arg(m_entries.size())
                                .arg(m_baseEntries.size()));
                finishFilterApply(true);
                filtDbg();
                return;
            }
            m_filterForceSem = m_filterQuery;
            emit status(QString("No name matches for \"%1\" — searching meaning…")
                            .arg(m_filterQuery));
            spec = parseFilterQuery(); // now with semQuery
        }
        QVector<float> semEmb;
        bool semPending = false;
        if (!spec.semQuery.isEmpty()) {
            if (textEmbeddingCached(spec.semQuery, &semEmb)) {
                if (m_filterSemWant == spec.semQuery) m_filterSemWant.clear();
            } else {
                m_filterSemWant = spec.semQuery;
                semPending = true;
                pumpTextEmbedding();
            }
        } else {
            m_filterSemWant.clear();
        }
        const bool needColor = m_colorBucket >= 0 || !spec.tagTokens.isEmpty() || m_simActive;
        QHash<QString, QImage> thumbImages;
        if (needColor)
            for (const Entry &e : m_baseEntries)
                if (!e.colorKnown && !e.thumb.isNull())
                    thumbImages.insert(e.path, e.thumb.toImage());
        const quint64 gen = ++m_filterGen;
        m_filterRunning = true;
        QVector<Entry> base = m_baseEntries;
        const int colorBucket = m_colorBucket;
        const float colorMinFrac = m_colorMinFrac;
        const QString colorName = m_colorName, filterQuery = m_filterQuery;
        const bool simActive = m_simActive;
        const SimDesc simDesc = m_simDesc;
        const QVector<float> simDino = m_simDino, simClip = m_simClip;
        const QString simRefPath = m_simRefPath;
        const QHash<QString, int> dupGroup = m_dupGroup;
        const bool searchMode = m_searchMode;
        QHash<QString, SimDesc> simCache = m_simCache;
        filtDbg();
        m_queryPool.start([this, gen, spec, semEmb, semPending, base, thumbImages,
                           colorBucket, colorMinFrac, colorName, filterQuery,
                           simActive, simDesc, simDino, simClip, simRefPath,
                           dupGroup, simCache, searchMode]() mutable {
            const QStringList &tokens = spec.tokens;
            const QStringList &tagTokens = spec.tagTokens;
            const QVector<FilterToken> compiledTokens = compileFilterTokens(tokens);
            QHash<QString, PreviewPack> packCache;
            // Colour/tag first-run over 2000 entries was one sequential
            // pack-decode+histogram pass (565ms FX-6300). Precompute in
            // parallel chunks; scoring below then hits colorKnown.
            if (colorBucket >= 0 || !tagTokens.isEmpty() || simActive) {
                base.detach(); // chunk threads write entries: no COW race
                const bool needStats = !tagTokens.isEmpty();
                const int nChunks = qBound(1, int(base.size()) / 128, 4);
                std::atomic<int> nextChunk{0};
                auto work = [&] {
                    QHash<QString, PreviewPack> localPacks;
                    for (int c = nextChunk.fetch_add(1); c < nChunks;
                         c = nextChunk.fetch_add(1)) {
                        int lo = int(qint64(base.size()) * c / nChunks);
                        int hi = int(qint64(base.size()) * (c + 1) / nChunks);
                        for (int i = lo; i < hi; ++i) {
                            if (gen != m_filterGen.load()) return;
                            Entry &e = base[i];
                            if (e.kind != Kind::Image && e.kind != Kind::Video)
                                continue;
                            if (!e.colorKnown || (needStats && !e.stats.known))
                                ensureColorWorker(e, thumbImages, localPacks,
                                                  nullptr, needStats,
                                                  !searchMode);
                        }
                    }
                };
                std::vector<std::thread> threads;
                for (int t = 1; t < nChunks; ++t) threads.emplace_back(work);
                work();
                for (auto &th : threads) th.join();
            }
            QHash<QString, SimDesc> newSimDescs;
            struct Scored { float score; int index; };
            QVector<Scored> hits;
            for (int ei = 0; ei < base.size(); ++ei) {
                // Stale run (new keystroke/hue/amount/navigation):
                // stop, esp. transparent filter's per-file decodes --
                // otherwise every slider tick queues a full-folder
                // decode pass behind the previous one.
                if (gen != m_filterGen.load()) break; // completion discards/reruns
                Entry &e = base[ei];
                bool semanticFilter = spec.indexedOnly || !semEmb.isEmpty() ||
                                      !tagTokens.isEmpty() || simActive;
                if (semanticFilter &&
                    (e.kind == Kind::Image || e.kind == Kind::Video) &&
                    e.dinoEmb.isEmpty() && e.clipEmb.isEmpty())
                    continue;
                float score = 1.0f;
                if (!tokens.isEmpty()) {
                    int sc = filterScoreEntry(e, compiledTokens);
                    if (sc == 0 && semEmb.isEmpty()) continue;
                    // Name matches always rank above semantic-only hits.
                    score = sc > 0 ? 10000.0f + float(sc) : 0.0f;
                }
                for (const QString &tag : tagTokens) {
                    if (e.kind != Kind::Image && e.kind != Kind::Video) { score = -1; break; }
                    if (!ensureColorWorker(e, thumbImages, packCache, nullptr, true, !searchMode)) { score = -1; break; }
                    float ts = tagScore(e.stats, tag);
                    if (ts < 0.08f) { score = -1; break; }
                    score = tokens.isEmpty() && colorBucket < 0 ? ts * 1000.0f : score + ts * 500.0f;
                }
                if (score < 0) continue;
                if (simActive) {
                    if (e.kind != Kind::Image && e.kind != Kind::Video) continue;
                    if ((!simDino.isEmpty() && !e.dinoEmb.isEmpty()) ||
                        (!simClip.isEmpty() && !e.clipEmb.isEmpty())) {
                        float cos;
                        if (!simDino.isEmpty() && !e.dinoEmb.isEmpty()) {
                            cos = Embed::cosine(simDino, e.dinoEmb);
                            if (!simClip.isEmpty() && !e.clipEmb.isEmpty())
                                cos = 0.65f * cos +
                                      0.35f * Embed::cosine(simClip, e.clipEmb);
                        } else // Dino still computing: CLIP-only pass
                            cos = Embed::cosine(simClip, e.clipEmb);
                        if (cos < 0.42f && e.path != simRefPath) continue;
                        score = cos * 1000.0f;
                    } else {
                        const QString cacheKey = e.path + QChar(0x1f) +
                            QString::number(e.mtime) + QChar(0x1f) + QString::number(e.size);
                        auto cit = simCache.constFind(cacheKey);
                        SimDesc desc;
                        if (cit != simCache.constEnd()) {
                            desc = cit.value();
                            if (!e.colorKnown) ensureColorWorker(e, thumbImages, packCache, nullptr, false, !searchMode);
                        } else {
                            QImage img;
                            if (!ensureColorWorker(e, thumbImages, packCache, &img, false, !searchMode) ||
                                img.isNull())
                                continue;
                            desc = simDescriptor(img, e.colorHist);
                            newSimDescs.insert(cacheKey, desc);
                        }
                        float dist = simDistance(simDesc, desc);
                        if (dist > 0.42f && e.path != simRefPath) continue;
                        score = (1.0f - dist) * 1000.0f;
                    }
                }
                if (!semEmb.isEmpty() && !e.clipEmb.isEmpty()) {
                    float cos = Embed::cosine(semEmb, e.clipEmb);
                    if (spec.semExplicit) {
                        if (cos < 0.12f) continue;
                        score = cos * 1000.0f;
                    } else if (cos > 0.18f) {
                        score = qMax(score, cos * 1000.0f);
                    }
                } else if (spec.semExplicit) continue;
                if (colorBucket >= 0) {
                    if (e.kind != Kind::Image && e.kind != Kind::Video) continue;
                    if (!ensureColorWorker(e, thumbImages, packCache, nullptr, false, !searchMode)) {
                        // Transparent: no cached thumb yet -- decode
                        // check directly (alpha-capable sources only).
                        if (colorBucket != 15 || e.kind != Kind::Image ||
                            !sourceMayHaveAlpha(e.path)) continue;
                        QImage img = decodeImage(e.path, 96);
                        if (img.isNull()) continue;
                        e.colorHist = colorHistogram(img);
                        e.colorKnown = true;
                    }
                    float cs = colorMatchScore(e.colorHist, colorBucket);
                    if (cs < colorMinFrac) continue;
                    score = tokens.isEmpty() ? cs * 1000.0f : score + cs * 500.0f;
                }
                if (score <= 0 && !tokens.isEmpty() && !e.ocrText.isEmpty()) {
                    bool all = true;
                    for (const QString &t : tokens)
                        if (!e.ocrText.contains(t)) { all = false; break; }
                    if (all) score = 500.0f;
                }
                if (!dupGroup.isEmpty()) {
                    auto it = dupGroup.constFind(e.path);
                    if (it == dupGroup.constEnd()) continue;
                    score = 100000.0f - it.value() * 1000.0f + score;
                }
                if (score <= 0) continue;
                hits.push_back({score, ei});
            }
            if (colorBucket >= 0 || !tagTokens.isEmpty() || simActive)
                std::sort(hits.begin(), hits.end(),
                          [](const Scored &a, const Scored &b) { return a.score > b.score; });
            QVector<Entry> result;
            result.reserve(hits.size());
            for (const Scored &h : hits) result.push_back(base[h.index]);
            QMetaObject::invokeMethod(this, [this, gen, semPending, filterQuery,
                                             colorBucket, colorName,
                                             base = std::move(base),
                                             result = std::move(result),
                                             newSimDescs = std::move(newSimDescs)]() mutable {
                m_filterRunning = false;
                if (m_filterPending) {
                    // A newer apply was requested while this ran.
                    m_filterPending = false;
                    applyFilters(); // latest state wins
                    return;
                }
                if (gen != m_filterGen) return; // invalidated (navigation)
                // Merge worker-computed colour/stats + descriptors back.
                QHash<QString, int> baseIndex;
                baseIndex.reserve(m_baseEntries.size() * 2);
                for (int i = 0; i < m_baseEntries.size(); ++i)
                    baseIndex.insert(m_baseEntries[i].path, i);
                for (const Entry &e : base) {
                    if (!e.colorKnown) continue;
                    auto it = baseIndex.constFind(e.path);
                    if (it == baseIndex.constEnd()) continue;
                    Entry &dst = m_baseEntries[it.value()];
                    if (!dst.colorKnown) {
                        dst.colorHist = e.colorHist;
                        dst.colorKnown = true;
                    }
                    if (!dst.stats.known && e.stats.known) dst.stats = e.stats;
                }
                if (m_simCache.size() + newSimDescs.size() > 8192) m_simCache.clear();
                for (auto it = newSimDescs.constBegin(); it != newSimDescs.constEnd(); ++it)
                    m_simCache.insert(it.key(), it.value());
                // Keep thumbs that landed while scoring ran.
                QHash<QString, QPixmap> liveThumbs;
                for (const Entry &e : m_entries)
                    if (!e.thumb.isNull()) liveThumbs.insert(e.path, e.thumb);
                for (Entry &e : result)
                    if (e.thumb.isNull()) e.thumb = liveThumbs.value(e.path);
                if (result.isEmpty() && !filterQuery.contains(' ') &&
                    filterQuery.size() >= 3 && !filterQuery.contains(':') &&
                    m_filterForceSem != filterQuery &&
                    colorBucket < 0 && !m_simActive) {
                    m_filterForceSem = filterQuery;
                    emit status(QString("No name matches for \"%1\" — searching meaning…")
                                    .arg(filterQuery));
                    applyFilters();
                    return;
                }
                m_entries = std::move(result);
                if (!filterQuery.isEmpty() || colorBucket >= 0) {
                    QString what = filterQuery;
                    if (colorBucket >= 0)
                        what += (what.isEmpty() ? "" : " + ") + colorName +
                                QString(" ≥%1%").arg(int(m_colorMinFrac * 100));
                    emit status(QString("Filter \"%1\": %2 of %3 shown%4")
                                    .arg(what).arg(m_entries.size()).arg(m_baseEntries.size())
                                    .arg(semPending ? " · semantic ranking…" : ""));
                }
                finishFilterApply(true);
            }, Qt::QueuedConnection);
        });
    }
    void FileView::finishFilterApply(bool /*scored*/) {
        m_selected = m_entries.isEmpty() ? -1 : 0;
        m_anchor = m_selected;
        m_selection.clear();
        if (m_selected >= 0) m_selection.insert(m_selected);
        bool active = !m_filterQuery.isEmpty() || m_colorBucket >= 0 ||
                      m_simActive;
        if (active && !m_filterWasActive) m_savedScroll = m_offset;
        m_filterWasActive = active;
        m_offset = m_preserveFilterScroll >= 0 ? m_preserveFilterScroll : 0;
        m_preserveFilterScroll = -1;
        updateScroll();
        if (!active && m_savedScroll > 0) {
            m_scroll->setValue(qMin(m_savedScroll, m_scroll->maximum()));
            m_savedScroll = -1;
        }
        update(); requestVisibleThumbs();
    }
QVector<float> FileView::embFromBytes(const QByteArray &b) { return embFromBytesFwd(b); }
QVector<float> FileView::embFromBytesOld(const QByteArray &b) {
        QVector<float> v(b.size() / int(sizeof(float)));
        if (!v.isEmpty()) memcpy(v.data(), b.constData(), v.size() * sizeof(float));
        return v;
    }
    QByteArray FileView::embToBytes(const QVector<float> &v) {
        return embToBytesFwd(v);
    }
    // One view owns embedding scan/inference per folder; a second
    // tab on the same folder defers, then loads the cached records
    // instead of duplicating inference. GUI-thread only.
    
QHash<QString, QPointer<FileView>> &FileView::embOwners() {
        static QHash<QString, QPointer<FileView>> m; return m;
    }
    bool FileView::embBusy() const {
        return m_embIndexing || m_embPending.load() > 0 ||
               m_embScanDir == m_dir;
    }
    void FileView::queueEmbeddings(bool background) {
        if (m_closing.load()) return; // deferred retry after tab close
        if (statPending()) return; // merge final re-queues
        if (m_searchMode || isInTrash(m_dir) ||
            (!background && !isVisible())) return; // never index Trash
        // Visible cached thumbs first: embedding scan (pack parse +
        // model warmup) must not compete with first paint. Retry
        // until the thumb pool drains; explicit calls coalesce.
        if (!background && g_thumbPending.load() > 0) {
            if (!m_embDeferred) {
                m_embDeferred = true;
                QTimer::singleShot(400, this, [this] {
                    m_embDeferred = false;
                    queueEmbeddings();
                });
            }
            return;
        }
        if (m_embLoadedDir == m_dir && m_embScanComplete &&
            m_embDone >= m_embTotal) return; // tab swap: already loaded
                                               // (incl. zero-media folders)
        if (m_embIndexing) return; // jobs actually queued
        if (m_embScanDir == m_dir) return; // cache scan already running
        {
            auto &owners = embOwners();
            FileView *owner = owners.value(m_dir).data();
            if (owner && owner != this && owner->dir() == m_dir &&
                owner->embBusy()) {
                if (!m_embDeferred) {
                    m_embDeferred = true;
                    QTimer::singleShot(1000, this, [this, background] {
                        m_embDeferred = false;
                        queueEmbeddings(background);
                    });
                }
                return;
            }
            // Duplicate child, same folder: share owner's vectors
            // (implicit-shared, no copy) instead of rescanning the
            // pack and retaining a second set per child.
            if (owner && owner != this && owner->dir() == m_dir &&
                owner->m_embLoadedDir == m_dir &&
                owner->m_embScanComplete) {
                QHash<QString, const Entry *> byPath;
                for (const Entry &e : owner->m_baseEntries)
                    byPath.insert(e.path, &e);
                for (Entry &e : m_baseEntries) {
                    auto it = byPath.constFind(e.path);
                    if (it == byPath.constEnd()) continue;
                    const Entry &o = *it.value();
                    if (e.dinoEmb.isEmpty()) e.dinoEmb = o.dinoEmb;
                    if (e.clipEmb.isEmpty()) e.clipEmb = o.clipEmb;
                    if (e.faceEmbs.isEmpty()) e.faceEmbs = o.faceEmbs;
                    if (e.ocrText.isEmpty()) e.ocrText = o.ocrText;
                    e.faceChecked = e.faceChecked || o.faceChecked;
                }
                m_embLoadedDir = m_dir;
                m_embScanComplete = true;
                m_embDone = owner->m_embDone;
                m_embTotal = owner->m_embTotal;
                emit embedProgress(m_embDone, m_embTotal);
                return;
            }
            owners.insert(m_dir, this);
        }
        // Cached embeddings always load (sem:/labels/similarity work with
        // indexing off); only generating new ones is gated.
        QVector<EmbScanItem> items;
        for (int i = 0; i < m_baseEntries.size(); ++i) {
            const Entry &e = m_baseEntries[i];
            if (e.kind != Kind::Image && e.kind != Kind::Video) continue;
            EmbScanItem it;
            it.index = i; it.path = e.path; it.name = e.name;
            it.mtime = e.mtime; it.size = e.size; it.kind = e.kind;
            items.push_back(std::move(it));
        }
        const QString dir = m_dir;
        const quint64 gen = ++m_embGen;
        m_embPending = 0;
        m_embLoadedDir = dir;
        m_embScanDir = dir;
        m_embScanComplete = false;
        m_embDone = 0; m_embTotal = 0; // done/total over ALL indexable files
        // Hoist settings/stat checks out of the per-file loop.
        const bool folderAllowed = folderIndexingAllowed(dir);
        const bool indexOn = g_indexingEnabled;
        const bool haveDinoModel = Embed::modelAvailable(Embed::Model::Dino);
        const bool haveClipModel = Embed::modelAvailable(Embed::Model::Clip);
        const bool canDino = indexOn && folderAllowed && haveDinoModel &&
                             downloadedVariantMatches(true);
        const bool canClip = indexOn && folderAllowed && haveClipModel &&
                             downloadedVariantMatches(false);
        const bool canOcr = indexOn && folderAllowed && tesseractAvailable();
        const bool canFace = indexOn && folderAllowed && Embed::faceModelsAvailable();
        const bool haveModels = haveDinoModel || haveClipModel;
        // Browsing a media folder must not load ~750 MB of sessions:
        // warm only when indexing will generate, or on explicit
        // semantic/similarity use (those call ensureEmbedWarmup).
        if ((canDino || canClip) && !items.isEmpty()) ensureEmbedWarmup();
        runGlobal([this, gen, dir, items, canDino, canClip, canOcr, canFace, haveModels, indexOn]() mutable {
            // One parse: load() builds every prefix index at once; the
            // old four loads re-parsed (or cache-raced) the same pack.
            PreviewPack pack;
            pack.load(dir);
            const QString dinoPfx = PreviewPack::prefixFor(".embeddings-dino.pack");
            const QString clipPfx = PreviewPack::prefixFor(".embeddings-clip.pack");
            int scanned = 0;
            for (auto &it : items) {
                // Tab closed / navigated: stop parsing the pack
                // instead of holding the view alive to the end.
                if ((++scanned & 255) == 0 && gen != m_embGen.load())
                    return;
                it.dino = embFromBytes(pack.readRawAs(dinoPfx, it.name, it.mtime, it.size));
                it.clip = embFromBytes(pack.readRawAs(clipPfx, it.name, it.mtime, it.size));
                if (it.dino.size() < 16) it.dino.clear(); // garbage record: re-index
                if (it.clip.size() < 16) it.clip.clear();
                it.ocr = QString::fromUtf8(pack.readRawAs("ocr:", it.name, it.mtime, it.size));
                QByteArray raw = pack.readRawAs("face:", it.name, it.mtime, it.size);
                // Only F2 records count: F1/JSON records predate the YuNet
                // input-size fix, when detection always returned no faces,
                // so their "checked, none" (and any vectors) are stale and
                // must re-detect once instead of blocking forever.
                if (raw.startsWith("F2") && raw.size() >= 3) {
                    it.faceChecked = true; // checked marker, maybe no faces
                    int count = quint8(raw[2]); int off = 3;
                    for (int fi = 0; fi < count && off + 2 <= raw.size(); ++fi) {
                        quint16 dim; memcpy(&dim, raw.constData() + off, 2); off += 2;
                        QVector<float> v;
                        for (int k = 0; k < dim && off + 2 <= raw.size(); ++k) {
                            quint16 h; memcpy(&h, raw.constData() + off, 2); off += 2;
                            v.push_back(halfToFloat(h));
                        }
                        if (!v.isEmpty()) it.faces.push_back(v);
                    }
                }
            }
            QMetaObject::invokeMethod(this, [this, gen, dir, items = std::move(items), canDino, canClip, canOcr, canFace, haveModels, indexOn]() mutable {
                if (gen != m_embGen.load() || dir != m_dir) return;
                if (m_embScanDir == dir) m_embScanDir.clear();
                int done = 0, total = 0;
                for (auto &it : items) {
                    if (it.index < 0 || it.index >= m_baseEntries.size() ||
                        m_baseEntries[it.index].path != it.path)
                        continue;
                    Entry &e = m_baseEntries[it.index];
                    if (e.dinoEmb.isEmpty() && !it.dino.isEmpty()) e.dinoEmb = it.dino;
                    if (e.clipEmb.isEmpty() && !it.clip.isEmpty()) e.clipEmb = it.clip;
                    if (e.ocrText.isEmpty() && !it.ocr.isEmpty()) e.ocrText = it.ocr;
                    if (e.faceEmbs.isEmpty() && !it.faces.isEmpty()) e.faceEmbs = it.faces;
                    if (it.faceChecked) e.faceChecked = true;
                    ++total;
                    const bool needDino = canDino && e.dinoEmb.isEmpty();
                    const bool needClip = canClip && e.clipEmb.isEmpty();
                    const bool needOcr = canOcr && e.ocrText.isEmpty() &&
                                         e.kind == Kind::Image;
                    const bool needFace = canFace && e.faceEmbs.isEmpty() &&
                                          (g_forceFaceRecheck.load() ||
                                           !(it.faceChecked && it.faces.isEmpty()));
                    if (!needDino && !needClip && !needOcr && !needFace) {
                        if (!e.dinoEmb.isEmpty() || !e.clipEmb.isEmpty()) ++done;
                        continue;
                    }
                    const QString path = e.path, name = e.name;
                    const qint64 mtime = e.mtime, size = e.size;
                    const Kind kind = e.kind;
                    const QString dinoVar = dinoVariant(), clipVar = clipVariant();
                    ++m_embPending;
                    m_embPool.start([this, gen, dir, path, name, mtime, size, kind, needDino, needClip, needOcr, needFace, dinoVar, clipVar] {
                        yieldToThumbs(); // icons before indexing
                        if (gen != m_embGen.load()) return;
                        QElapsedTimer indexTimer; indexTimer.start();
                        QVector<float> dino, clip;
                        QVector<QVector<float>> cachedFaces;
                        QString cachedOcr;
                        // Metadata first: no file read on a hit. Hash
                        // only on a miss, and never read a huge file
                        // whole for the cache (meta key suffices).
                        const QString metaKey = hashCacheMetaKey(path);
                        QJsonObject cached = hashCacheLookupMeta(metaKey);
                        QString sha;
                        if (cached.isEmpty() && size <= 256 * 1024 * 1024) {
                            sha = fileSha256(path);
                            if (!sha.isEmpty()) cached = hashCacheLookup(sha);
                        }
                        bool hashHit = !cached.isEmpty();
                        if (hashHit) {
                            // A cached vector counts only for the variant
                            // that produced it. Untagged legacy records:
                            // DINO dim identifies S(384)/B(768); CLIP dims
                            // match across variants, so legacy CLIP is
                            // accepted once and re-tagged only if recomputed.
                            dino = embFromBytes(QByteArray::fromBase64(
                                cached["dino"].toString().toLatin1()));
                            clip = embFromBytes(QByteArray::fromBase64(
                                cached["clip"].toString().toLatin1()));
                            const QString dTag = cached["dinoVariant"].toString();
                            const QString cTag = cached["clipVariant"].toString();
                            if (dino.size() < 16 ||
                                (!dTag.isEmpty() && dTag != dinoVar) ||
                                (dTag.isEmpty() &&
                                 dino.size() != (dinoVar == "s" ? 384 : 768)))
                                dino.clear();
                            if (clip.size() < 16 ||
                                (!cTag.isEmpty() && cTag != clipVar))
                                clip.clear();
                            cachedOcr = cached["ocr"].toString();
                            for (const QJsonValue &fv : cached["faces"].toArray()) {
                                QVector<float> v;
                                for (const QJsonValue &x : fv.toArray())
                                    v.push_back(float(x.toDouble()));
                                if (!v.isEmpty()) cachedFaces.push_back(v);
                            }
                        }
                        QImage img;
                        // Decode whenever a needed vector is still
                        // missing after the cache: a partial hit (one
                        // model cached, the other not / wrong variant)
                        // used to skip decoding, count as done, and
                        // never produce the missing vector -- tags
                        // silently never appeared for those files.
                        const bool needDecode =
                            (needDino && dino.isEmpty()) ||
                            (needClip && clip.isEmpty());
                        if (needDecode)
                            img = kind == Kind::Image ? decodeImage(path, g_indexDecodeSize.load())
                                                      : makeVideoPoster(path);
                        bool computedDino = false, computedClip = false;
                        if (!img.isNull()) {
                            // CLIP first: tags/search are the priority.
                            if (needClip && clip.isEmpty()) {
                                clip = Embed::image(img, Embed::Model::Clip);
                                computedClip = !clip.isEmpty();
                            }
                            if (needDino && dino.isEmpty()) {
                                dino = Embed::image(img, Embed::Model::Dino);
                                computedDino = !dino.isEmpty();
                            }
                        }
                        // Thermal pause only when inference/OCR actually
                        // ran (or is about to): a pure hash-cache hit did
                        // no model work to cool down from.
                        const bool didModelWork =
                            (!img.isNull() && (needDino || needClip || needFace)) ||
                            (needOcr && cachedOcr.isEmpty());
                        if (didModelWork && g_indexPauseMs.load() > 0)
                            QThread::msleep(g_indexPauseMs.load());
                        // Face detection is lower priority: queued on a
                        // separate 1-thread pool after embeddings land.
                        QVector<QVector<float>> faceEmbs = cachedFaces;
                        bool ocrWanted = needOcr && g_ocrMode.load() != 2;
                        if (ocrWanted && g_ocrMode.load() == 0 && !clip.isEmpty()) {
                            float ts = textLabelScore(clip);
                            // Unknown labels -> OCR (safe). Low threshold:
                            // CLIP misses small meme text, err toward OCR.
                            if (ts >= 0 && ts < 0.16f) ocrWanted = false;
                        }
                        QString ocr = !cachedOcr.isEmpty() ? cachedOcr
                                      : ocrWanted ? ocrImage(path) : QString();
                        if (needOcr && ocr.isEmpty()) ocr = " "; // checked, no text
                        {
                            // Embeddings only globally; OCR/face stay
                            // in the folder pack (vault safety). Store
                            // only vectors computed in this job, tagged
                            // with their variant; the store merges, so a
                            // partial job cannot erase the other model.
                            QJsonObject rec;
                            if (computedDino) {
                                rec["dino"] = QString::fromLatin1(embToBytes(dino).toBase64());
                                rec["dinoVariant"] = dinoVar;
                            }
                            if (computedClip) {
                                rec["clip"] = QString::fromLatin1(embToBytes(clip).toBase64());
                                rec["clipVariant"] = clipVar;
                            }
                            const QString key = !sha.isEmpty() ? sha : metaKey;
                            if (!key.isEmpty() && !rec.isEmpty())
                                hashCacheStore(key, rec, metaKey);
                        }
                        g_indexMsTotal += indexTimer.elapsed();
                        ++g_indexCount;
                        QMetaObject::invokeMethod(this, [this, gen, dir, path, name, mtime, size, kind, dino, clip, ocr, faceEmbs, needFace] {
                            if (gen != m_embGen.load()) return;
                            decPending(m_embPending);
                            if (!dino.isEmpty())
                                PreviewPack::appendAsyncTo(dir, ".embeddings-dino.pack",
                                                            name, mtime, size, embToBytes(dino));
                            if (!clip.isEmpty())
                                PreviewPack::appendAsyncTo(dir, ".embeddings-clip.pack",
                                                            name, mtime, size, embToBytes(clip));
                            if (!ocr.isEmpty())
                                PreviewPack::appendAsyncTo(dir, ".ocr.pack",
                                                            name, mtime, size, ocr.toUtf8());
                            if (needFace && faceEmbs.isEmpty()) {
                                // Deferred low-priority face pass. A
                                // separate pool alone still runs faces
                                // concurrently with CLIP (both ONNX,
                                // up to 2x inference threads on an old
                                // CPU), so wait until this view's
                                // embedding queue has fully drained:
                                // tags first, faces afterwards.
                                m_facePool.start([this, gen, dir, path, name, mtime, size, kind] {
                                    while (gen == m_embGen.load() &&
                                           m_embPending.load() > 0)
                                        QThread::msleep(50);
                                    if (gen != m_embGen.load()) return;
                                    QImage fimg = kind == Kind::Image
                                        ? decodeImage(path, 768) : makeVideoPoster(path);
                                    QVector<QVector<float>> embs;
                                    if (!fimg.isNull())
                                        for (const auto &f : Embed::faces(fimg))
                                            if (!f.emb.isEmpty()) embs.push_back(f.emb);
                                    if (g_indexPauseMs.load() > 0)
                                        QThread::msleep(g_indexPauseMs.load());
                                    QMetaObject::invokeMethod(this, [this, gen, dir, path, name, mtime, size, embs] {
                                        if (gen != m_embGen.load()) return;
                                        QByteArray fb("F2", 2);
                                        fb.append(char(embs.size()));
                                        for (const auto &v : embs) {
                                            quint16 dim = quint16(v.size());
                                            fb.append(reinterpret_cast<const char *>(&dim), 2);
                                            for (float x : v) {
                                                quint16 h = floatToHalf(x);
                                                fb.append(reinterpret_cast<const char *>(&h), 2);
                                            }
                                        }
                                        PreviewPack::appendAsyncTo(dir, ".face.pack", name, mtime, size, fb);
                                        for (auto *list : {&m_entries, &m_baseEntries})
                                            for (auto &en : *list)
                                                if (en.path == path) {
                                                    en.faceEmbs = embs;
                                                    en.faceChecked = true;
                                                }
                                        update();
                                        emit embedProgress(m_embDone, m_embTotal);
                                    }, Qt::QueuedConnection);
                                });
                            } else if (needFace) {
                                QByteArray fb("F2", 2);
                                fb.append(char(faceEmbs.size()));
                                for (const auto &v : faceEmbs) {
                                    quint16 dim = quint16(v.size());
                                    fb.append(reinterpret_cast<const char *>(&dim), 2);
                                    for (float x : v) {
                                        quint16 h = floatToHalf(x);
                                        fb.append(reinterpret_cast<const char *>(&h), 2);
                                    }
                                }
                                PreviewPack::appendAsyncTo(dir, ".face.pack", name, mtime, size, fb);
                            }
                            QRect dirty;
                            for (int i = 0; i < m_entries.size(); ++i) {
                                Entry &e = m_entries[i];
                                if (e.path != path) continue;
                                if (!dino.isEmpty()) e.dinoEmb = dino;
                                if (!clip.isEmpty()) { e.clipEmb = clip; e.adultCache = -1; }
                                if (!ocr.isEmpty()) e.ocrText = ocr;
                                if (!faceEmbs.isEmpty()) e.faceEmbs = faceEmbs;
                                if (needFace && !faceEmbs.isEmpty()) e.faceChecked = true;
                                dirty = cellRect(i).adjusted(-2, -2, 2, 2).intersected(rect());
                            }
                            for (auto &e : m_baseEntries)
                                if (e.path == path) {
                                    if (!dino.isEmpty()) e.dinoEmb = dino;
                                    if (!clip.isEmpty()) { e.clipEmb = clip; e.adultCache = -1; }
                                    if (!ocr.isEmpty()) e.ocrText = ocr;
                                    if (!faceEmbs.isEmpty()) e.faceEmbs = faceEmbs;
                                if (needFace && !faceEmbs.isEmpty()) e.faceChecked = true;
                                    break;
                                }
                            ++m_embDone;
                            if (m_embDone >= m_embTotal) { m_embIndexing = false; hashCacheFlushAsync(); malloc_trim(0); }
                            if (!dirty.isEmpty()) update(dirty);
                            emit embedProgress(m_embDone, m_embTotal);
                            if ((m_simActive || m_filterQuery.contains("sem:")) &&
                                (m_embDone == m_embTotal || m_embDone % 20 == 0))
                                applyFilters();
                        }, Qt::QueuedConnection);
                    });
                }
                m_embDone = done; m_embTotal = total;
                m_embIndexing = done < total && (canDino || canClip || canOcr || canFace);
                m_embScanComplete = true; // even when total == 0: don't rescan
                // Mirror loaded embeddings into visible entries.
                QHash<QString, const Entry *> byPath;
                for (const auto &b : m_baseEntries) byPath[b.path] = &b;
                for (auto &e : m_entries)
                    if (const Entry *b = byPath.value(e.path, nullptr)) {
                        e.dinoEmb = b->dinoEmb; e.clipEmb = b->clipEmb; e.adultCache = b->adultCache;
                        e.ocrText = b->ocrText;
                        e.faceEmbs = b->faceEmbs; e.faceChecked = b->faceChecked;
                    }
                if (!indexOn) emit embedProgress(-2, -2);
                else if (!haveModels) emit embedProgress(-1, -1);
                else if (!canDino && !canClip && done < total)
                    emit embedProgress(-3, -3); // gated: folder opt-in / variant
                else emit embedProgress(m_embDone, m_embTotal);
                update();
            }, Qt::QueuedConnection);
        });
    }
    // ---- layout helpers
    
int FileView::cols() const { return qMax(1, (width() - 4) / 152); }
    // Leftover width right of last column, spread over cells.
    
double FileView::cellScale() const {
        if (!g_fillWidth || !m_grid) return 1.0;
        int c = cols();
        return qBound(1.0, double(width() - 4) / (c * 152), 1.5);
    }
    int FileView::cellW() const { return int(152 * cellScale() + 0.5); }
    int FileView::cellH() const { return m_grid ? int(120 * cellScale() + 0.5) : 25; }
    int FileView::contentHeight() const {
        int rows = m_grid ? int((m_entries.size() + cols() - 1) / cols()) * cellH()
                          : int(m_entries.size()) * 25;
        return rows + barHeight() + 20 + 42; // filter bubble reserve
    }
    void FileView::visibleRange(int margin, int *first, int *last) const {
        const int n = m_entries.size();
        const int colsN = m_grid ? cols() : 1;
        const int cellH = this->cellH();
        const int totalRows = (n + colsN - 1) / colsN;
        if (n <= 0 || totalRows <= 0) { *first = *last = 0; return; }
        const int top0 = barHeight() + 2;
        int firstRow = qMax(0, (m_offset - margin - top0) / cellH);
        int lastRow = qMax(firstRow, (m_offset + height() + margin - top0) / cellH);
        if (firstRow >= totalRows) { *first = *last = n; return; }
        lastRow = qMin(totalRows - 1, lastRow);
        *first = firstRow * colsN;
        *last = qMin(n, (lastRow + 1) * colsN);
    }
    void FileView::updateScroll() {
        m_scroll->setVisible(g_scrollBars);
        m_scroll->setGeometry(width() - 8, 0, 8, height());
        m_scroll->setRange(0, qMax(0, contentHeight() - height()));
        m_scroll->setPageStep(qMax(1, height()));
        m_scroll->setSingleStep(cellH());
        m_scroll->setValue(m_offset);
    }
    int FileView::barHeight() const {
        return 0; // hidden count is a pill on every child pane
    }
    QRect FileView::cellRect(int i) const {
        int top = barHeight();
        if (m_grid) {
            int c = cols();
            return QRect(2 + (i % c) * cellW(), top + 2 + (i / c) * cellH() - m_offset,
                         cellW() - 2, cellH() - 2);
        }
        return QRect(2, top + 2 + i * 25 - m_offset, width() - 18, 24);
    }
    int FileView::indexAt(const QPoint &pos) const {
        if (m_entries.isEmpty()) return -1;
        const int colsN = m_grid ? cols() : 1;
        const int cellH = this->cellH();
        const int yrel = pos.y() + m_offset - barHeight() - 2;
        if (yrel < 0) return -1;
        const int row = yrel / cellH;
        const int col = m_grid ? (pos.x() - 2) / cellW() : 0;
        if (col < 0 || col >= colsN) return -1;
        const int i = row * colsN + col;
        if (i < 0 || i >= m_entries.size()) return -1;
        return cellRect(i).contains(pos) ? i : -1;
    }
    void FileView::setSortModeForTest(int mode, bool dirsFirst) {
        setSortMode(SortMode(mode), dirsFirst);
    }
    void FileView::setSortMode(SortMode mode, bool dirsFirst) {
        m_sortMode = mode;
        m_dirsFirst = dirsFirst;
        if (!m_dir.isEmpty() && m_pinboardName.isEmpty())
            appSettings().setValue("folderSort/" + folderKey(m_dir),
                                 int(mode) * 2 + (dirsFirst ? 1 : 0));
        if (!m_searchMode) loadDir(m_dir, false);
    }
    FileView::SortMode FileView::sortMode() const { return m_sortMode; }
    bool FileView::dirsFirst() const { return m_dirsFirst; }
    // Static so the listing worker can sort off the UI thread. Collator
    // sort keys are precomputed once per entry instead of running a
    // locale-aware compare inside every comparator call.
    
void FileView::sortEntries(QVector<Entry> &entries, SortMode mode, bool dirsFirst) {
        if (entries.size() < 2) return;
        // ASCII names (the 30k-folder case): natural compare on
        // lowercased names. QCollator sort keys cost ~100ms/30k
        // and dominated names-first paint. Non-ASCII keeps the
        // locale collator exactly as before.
        bool ascii = true;
        for (const Entry &e : entries) {
            for (QChar c : e.name)
                if (c.unicode() >= 128) { ascii = false; break; }
            if (!ascii) break;
        }
        QVector<QString> natKeys;
        QVector<QCollatorSortKey> keys;
        if (ascii) {
            natKeys.reserve(entries.size());
            for (const Entry &e : entries)
                natKeys.push_back(e.filterMetaReady ? e.filterNameLower
                                                    : lowerFast(e.name));
        } else {
            QCollator coll;
            coll.setNumericMode(true);
            coll.setCaseSensitivity(Qt::CaseInsensitive);
            keys.reserve(entries.size());
            for (const Entry &e : entries) keys.push_back(coll.sortKey(e.name));
        }
        auto natCmp = [](const QString &a, const QString &b) {
            int i = 0, j = 0;
            while (i < a.size() && j < b.size()) {
                QChar ca = a[i], cb = b[j];
                if (ca >= '0' && ca <= '9' && cb >= '0' && cb <= '9') {
                    int i0 = i, j0 = j;
                    while (i < a.size() && a[i] >= '0' && a[i] <= '9') ++i;
                    while (j < b.size() && b[j] >= '0' && b[j] <= '9') ++j;
                    int ia = i0, jb = j0;
                    while (ia < i - 1 && a[ia] == '0') ++ia;
                    while (jb < j - 1 && b[jb] == '0') ++jb;
                    if (i - ia != j - jb) return i - ia < j - jb ? -1 : 1;
                    for (int k = 0; k < i - ia; ++k)
                        if (a[ia + k] != b[jb + k])
                            return a[ia + k] < b[jb + k] ? -1 : 1;
                    continue;
                }
                if (ca != cb) return ca < cb ? -1 : 1;
                ++i; ++j;
            }
            if (i < a.size()) return 1;
            if (j < b.size()) return -1;
            return a.compare(b);
        };
        auto nameCmp = [&](int ia, int ib) {
            return ascii ? natCmp(natKeys[ia], natKeys[ib])
                         : keys[ia].compare(keys[ib]);
        };
        QVector<QString> exts;
        if (mode == SortMode::Type) {
            exts.reserve(entries.size());
            for (const Entry &e : entries)
                exts.push_back(QFileInfo(e.name).suffix().toLower());
        }
        QVector<int> order(entries.size());
        for (int i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](int ia, int ib) {
            const Entry &a = entries[ia], &b = entries[ib];
            if (dirsFirst && a.isDir != b.isDir) return a.isDir;
            switch (mode) {
            case SortMode::Name: return nameCmp(ia, ib) < 0;
            case SortMode::NameDesc: return nameCmp(ia, ib) > 0;
            case SortMode::ModifiedNew: return a.mtime != b.mtime ? a.mtime > b.mtime
                                                                   : nameCmp(ia, ib) < 0;
            case SortMode::ModifiedOld: return a.mtime != b.mtime ? a.mtime < b.mtime
                                                                   : nameCmp(ia, ib) < 0;
            case SortMode::SizeBig: return a.size != b.size ? a.size > b.size
                                                             : nameCmp(ia, ib) < 0;
            case SortMode::SizeSmall: return a.size != b.size ? a.size < b.size
                                                               : nameCmp(ia, ib) < 0;
            case SortMode::Type:
                return exts[ia] != exts[ib] ? exts[ia] < exts[ib]
                                             : nameCmp(ia, ib) < 0;
            }
            return false;
        });
        // In-place permute: a sorted copy is 30k Entry copies.
        QVector<char> done(entries.size(), 0);
        for (int i = 0; i < entries.size(); ++i) {
            if (done[i] || order[i] == i) { done[i] = 1; continue; }
            Entry tmp = std::move(entries[i]);
            int cur = i;
            while (order[cur] != i) {
                entries[cur] = std::move(entries[order[cur]]);
                done[cur] = 1;
                cur = order[cur];
            }
            entries[cur] = std::move(tmp);
            done[cur] = 1;
        }
    }
    void FileView::paintEvent(QPaintEvent *ev) {
        struct PaintGuard {
            QElapsedTimer t; QRect clip; int entries;
            ~PaintGuard() {
                if (qEnvironmentVariableIsSet("PHOTON_DEBUG") && t.elapsed() >= 3)
                    qWarning() << "[paint]" << g_bootClock.elapsed()
                               << t.elapsed() << "ms clip" << clip
                               << "entries" << entries;
            }
        } paintGuard{QElapsedTimer(), ev->rect(), int(m_entries.size())};
        paintGuard.t.start();
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform, g_thumbSmooth);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        // Clip-aware: alpha preview follow repaints old+new preview
        // rect synchronously; painting every visible cell each move
        // would make that atomic repaint the new lag.
        QRect clip = ev->rect();
        QColor bg = palette().base().color();
        if (isInTrash(m_dir)) { // pronounced red, blended with theme
            bool dark = bg.lightness() < 128;
            QColor red = dark ? QColor(140, 42, 48) : QColor(244, 165, 165);
            bg = QColor((bg.red() * 45 + red.red() * 55) / 100,
                        (bg.green() * 45 + red.green() * 55) / 100,
                        (bg.blue() * 45 + red.blue() * 55) / 100);
        }
        p.fillRect(clip, bg);
        int first = 0, last = 0;
        visibleRange(0, &first, &last);
        if (m_grid) { // name/meta font, once instead of per cell
            QFont nf = p.font(); nf.setPointSize(9); p.setFont(nf);
        }
        for (int i = first; i < last; ++i) {
            QRect r = cellRect(i);
            if (r.bottom() < 0) continue;
            if (r.top() > height()) break;
            if (!r.intersects(clip)) continue;
            const Entry &e = m_entries[i];
            if (!m_grid && i == m_selected) {
                p.setPen(Qt::NoPen);
                QColor sc = folderColour(m_dir);
                p.setBrush(sc.isValid() ? sc : palette().highlight().color());
                p.drawRoundedRect(r, 4, 4);
            } else if (!m_grid && i == m_hover) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(128, 128, 128, 40));
                p.drawRoundedRect(r, 4, 4);
            }
            QColor fg = (m_selection.contains(i)) ? palette().highlightedText().color() : palette().text().color();
            if (i == m_lastDeselected && !m_selection.contains(i)) {
                p.setPen(QPen(QColor(80, 140, 255), 3));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(r.adjusted(1,1,-1,-1), 8, 8);
            }
            if (m_related.contains(i)) {
                p.setPen(QPen(QColor(255, 170, 0), 3));
                p.setBrush(QColor(255, 140, 0, 70));
                p.drawRoundedRect(r.adjusted(1,1,-1,-1), 8, 8);
            }
            if (m_grid) {
                QRect box = r;
                if (!g_iconsEnabled || e.thumb.isNull()) {
                    drawFormatIcon(p, box, e);
                } else {
                    // Baked cell: crop/round/checker/badge rendered
                    // once per thumb, painted 1:1 after. Per-frame
                    // smooth scale + rounded clip + shadow text was
                    // 30ms/frame on the FX-6300.
                    const bool blur = g_blurAdult && entryAdultBlur(e);
                    QColor dirCol = e.isDir ? folderColour(e.path) : QColor();
                    quint64 key = quint64(e.thumb.cacheKey()) * 1315423911u +
                        quint64(int(e.kind)) + (e.isDir ? 0x100 : 0) +
                        (blur ? 0x200 : 0) + (g_thumbSmooth ? 0x400 : 0) +
                        quint64(dirCol.isValid() ? dirCol.rgb() : 0);
                    if (e.cellCacheKey != key || e.cellCache.isNull()) {
                        QPixmap cell(150, 118);
                        cell.fill(Qt::transparent);
                        QPainter cp(&cell);
                        cp.setRenderHint(QPainter::SmoothPixmapTransform,
                                         g_thumbSmooth);
                        QRect cb(0, 0, 150, 118);
                        if (e.isDir) {
                            // Montage in folder silhouette + plate behind.
                            QRect body = cb.adjusted(5, 16, -5, -5);
                            QPainterPath shape;
                            shape.addRoundedRect(body, 6, 6);
                            QPainterPath tab;
                            tab.addRoundedRect(QRect(body.x(), cb.y() + 5,
                                body.width() * 45 / 100, 18), 5, 5);
                            shape = shape.united(tab);
                            cp.save();
                            cp.translate(3, -3);
                            cp.setPen(Qt::NoPen);
                            cp.setBrush(dirCol.isValid() ? dirCol.darker(115)
                                                         : QColor(196, 144, 44));
                            cp.drawPath(shape);
                            cp.restore();
                            QSize sz = e.thumb.size().scaled(body.size(),
                                Qt::KeepAspectRatioByExpanding);
                            QRect tr(QPoint(body.center().x() - sz.width() / 2,
                                            body.center().y() - sz.height() / 2), sz);
                            cp.save();
                            cp.setClipPath(shape);
                            cp.drawPixmap(tr, e.thumb);
                            cp.restore();
                            cp.setPen(QPen(dirCol.isValid() ? dirCol
                                                            : QColor(240, 190, 80), 2));
                            cp.setBrush(Qt::NoBrush);
                            cp.drawPath(shape);
                        } else if (e.kind == Kind::Text) {
                            // Page silhouette with folded corner.
                            QRect body = cb.adjusted(10, 4, -10, -4);
                            int fold = 22;
                            QPainterPath shape;
                            shape.moveTo(body.topLeft());
                            shape.lineTo(body.right() - fold, body.top());
                            shape.lineTo(body.right(), body.top() + fold);
                            shape.lineTo(body.right(), body.bottom());
                            shape.lineTo(body.bottomLeft());
                            shape.closeSubpath();
                            QSize sz = e.thumb.size().scaled(body.size(),
                                Qt::KeepAspectRatioByExpanding);
                            QRect tr(QPoint(body.center().x() - sz.width() / 2,
                                            body.center().y() - sz.height() / 2), sz);
                            cp.save();
                            cp.setClipPath(shape);
                            cp.drawPixmap(tr, e.thumb);
                            cp.restore();
                            cp.setPen(QPen(QColor(170, 180, 195), 2));
                            cp.setBrush(Qt::NoBrush);
                            cp.drawPath(shape);
                            QPainterPath flap;
                            flap.moveTo(body.right() - fold, body.top());
                            flap.lineTo(body.right() - fold, body.top() + fold);
                            flap.lineTo(body.right(), body.top() + fold);
                            cp.setBrush(QColor(170, 180, 195, 90));
                            cp.drawPath(flap);
                        } else {
                            QSize sz = e.thumb.size().scaled(cb.size(),
                                Qt::KeepAspectRatioByExpanding);
                            QRect tr(QPoint(cb.center().x() - sz.width() / 2,
                                            cb.center().y() - sz.height() / 2), sz);
                            cp.save();
                            QPainterPath clip;
                            clip.addRoundedRect(cb, 8, 8);
                            cp.setClipPath(clip);
                            // Checker shows image transparency; icon-only
                            // thumbs (Other, font fallback) sit straight
                            // on the grid bg instead.
                            if (e.thumb.hasAlphaChannel() &&
                                e.kind != Kind::Other && e.kind != Kind::Font) {
                                static const QBrush checker = [] {
                                    QPixmap tile(20, 20);
                                    tile.fill(QColor(235, 235, 235));
                                    QPainter tp(&tile);
                                    tp.fillRect(10, 0, 10, 10, QColor(170, 170, 170));
                                    tp.fillRect(0, 10, 10, 10, QColor(170, 170, 170));
                                    return QBrush(tile);
                                }();
                                cp.fillRect(cb, checker);
                            }
                            if (blur) {
                                QPixmap step = e.thumb.scaled(48, 36,
                                    Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                                step = step.scaled(16, 12, Qt::IgnoreAspectRatio,
                                                   Qt::SmoothTransformation);
                                cp.setRenderHint(QPainter::SmoothPixmapTransform);
                                cp.drawPixmap(cb, step);
                            } else cp.drawPixmap(tr, e.thumb);
                            cp.restore();
                            if (e.kind == Kind::Video) {
                                cp.setRenderHint(QPainter::Antialiasing, true);
                                cp.setBrush(QColor(0, 0, 0, 110));
                                cp.setPen(Qt::NoPen);
                                cp.drawEllipse(cb.center(), 19, 19);
                                cp.setBrush(QColor(255, 255, 255, 200));
                                QPolygonF tri;
                                QPointF c = cb.center();
                                tri << c + QPointF(-6, -10) << c + QPointF(-6, 10)
                                    << c + QPointF(11, 0);
                                cp.drawPolygon(tri);
                            }
                        }
                        e.cellCache = cell;
                        e.cellCacheKey = key;
                    }
                    // Selected shrinks inward a tinge to pop (few cells).
                    p.setRenderHint(QPainter::SmoothPixmapTransform,
                                    g_thumbSmooth);
                    if (m_selection.contains(i))
                        p.drawPixmap(box.adjusted(5, 5, -5, -5), e.cellCache);
                    else
                        p.drawPixmap(box, e.cellCache);
                }
                if (e.faceChecked) { // cyan halo: face-checked (sanity)
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(0, 220, 255, e.faceEmbs.isEmpty() ? 140 : 255));
                    p.drawEllipse(QPoint(r.right() - 9, r.top() + 9), 8, 8);
                }
                if (!e.dinoEmb.isEmpty() || !e.clipEmb.isEmpty()) {
                    bool both = !e.dinoEmb.isEmpty() && !e.clipEmb.isEmpty();
                    p.setPen(Qt::NoPen);
                    p.setBrush(both ? QColor(255, 80, 180) : QColor(255, 80, 180, 110));
                    p.drawEllipse(QPoint(r.right() - 9, r.top() + 9), 5, 5);
                }
                // Name + size overlaid; shadow text baked once per
                // label state (was 6 drawText/cell/frame).
                bool sel = m_selection.contains(i);
                QString meta;
                if (e.isDir || m_showSize) { // folder count always shown
                    if (e.isDir) {
                        if (e.dirCountCacheVal != e.dirCount) {
                            e.dirCountCacheVal = e.dirCount;
                            e.dirCountCache = e.dirCount < 0 ? "…"
                                : e.dirCount >= 100000 ? "100k+"
                                : QLocale().toString(e.dirCount);
                        }
                        meta = e.dirCountCache;
                    } else meta = entrySizeText(e);
                }
                // Label alpha same F3 on/off.
                QColor nameFg = (sel && m_selection.size() > 1) ? QColor(255,255,255,255)
                    : QColor(255, 255, 255, i == m_hover ? 255
                             : e.isDir ? 128 : 80); // half alpha, hover full
                QColor metaFg = nameFg; // count exactly like name
                quint64 lkey = qHash(displayName(e)) * 1099511628211ULL ^
                    qHash(meta) ^ (quint64(nameFg.rgba()) << 32) ^
                    metaFg.rgba() ^ quint64(r.width()) << 8 ^
                    qHash(p.font().family()) ^
                    quint64(p.font().pointSizeF() * 4);
                if (e.labelCacheKey != lkey || e.labelCache.isNull()) {
                    QPixmap strip(r.width(), 15);
                    strip.fill(Qt::transparent);
                    QPainter lp(&strip);
                    lp.setFont(p.font());
                    int metaW = meta.isEmpty() ? 0
                        : lp.fontMetrics().horizontalAdvance(meta) + 8;
                    auto shadowText = [&](QRect rect, int align,
                                          const QString &txt, QColor fg) {
                        lp.setPen(QColor(0, 0, 0, qMin(200, fg.alpha())));
                        lp.drawText(rect.translated(1, 1), align, txt);
                        lp.setPen(QColor(0, 0, 0, 14));
                        for (QPoint o : {QPoint(-1,-1),QPoint(1,-1),
                                         QPoint(-1,1),QPoint(1,1)})
                            lp.drawText(rect.translated(o), align, txt);
                        lp.setPen(fg);
                        lp.drawText(rect, align, txt);
                    };
                    shadowText(QRect(4, 0, r.width() - metaW - 6, 15),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        lp.fontMetrics().elidedText(displayName(e),
                            Qt::ElideMiddle, r.width() - metaW - 6), nameFg);
                    if (!meta.isEmpty())
                        shadowText(QRect(r.width() - metaW, 0, metaW - 4, 15),
                            Qt::AlignRight | Qt::AlignVCenter, meta, metaFg);
                    e.labelCache = strip;
                    e.labelCacheKey = lkey;
                }
                p.drawPixmap(r.x(), r.bottom() - 15, e.labelCache);
                if (m_selection.contains(i) || i == m_selected) {
                    bool multi = m_selection.size() > 1;
                    // Glow (multi only): screen/add image with itself,
                    // pulsing, colours lighten and blow out.
                    double t = m_pulseClock.elapsed() / 140.0;
                    double phase = 0.5 + 0.5 * std::sin(t);
                    QColor fc = folderColour(m_dir);
                    QColor hl = fc.isValid() ? fc
                                             : palette().highlight().color();
                    if (multi) {
                    p.save();
                    QPainterPath clip;
                    clip.addRoundedRect(r, 8, 8);
                    p.setClipPath(clip);
                    if (g_iconsEnabled && !e.thumb.isNull()) {
                        QRect b2 = r.adjusted(5, 5, -5, -5);
                        QSize sz = e.thumb.size().scaled(b2.size(),
                            Qt::KeepAspectRatioByExpanding);
                        QRect tr(QPoint(b2.center().x() - sz.width() / 2,
                                        b2.center().y() - sz.height() / 2), sz);
                        p.setOpacity(0.55 + 0.45 * phase);
                        p.setCompositionMode(QPainter::CompositionMode_Screen);
                        p.drawPixmap(tr, e.thumb);
                        p.setCompositionMode(QPainter::CompositionMode_Plus);
                        p.setOpacity(0.15 + 0.35 * phase);
                        p.drawPixmap(tr, e.thumb);
                        p.setOpacity(1.0);
                    }
                    // No blue wash: glow/pulse is enough.
                    p.restore();
                    }
                    p.setPen(QPen(hl, i == m_selected ? 3 : 2));
                    p.setBrush(QColor(hl.red(), hl.green(), hl.blue(),
                                      int(8 + 14 * phase)));
                    p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 8, 8);
                    p.setBrush(Qt::NoBrush);
                } else if (i == m_hover) {
                    p.setPen(QPen(QColor(255, 255, 255, 160), 2));
                    p.setBrush(Qt::NoBrush);
                    p.drawRect(r.adjusted(1, 1, -1, -1));
                }
                if (i == m_dropTarget) { // folder drop target glows yellow
                    p.setPen(QPen(QColor(255, 215, 0, 90), 7));
                    p.setBrush(QColor(255, 215, 0, 55));
                    p.drawRoundedRect(r.adjusted(3, 3, -3, -3), 8, 8);
                    p.setPen(QPen(QColor(255, 215, 0), 3));
                    p.setBrush(Qt::NoBrush);
                    p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 8, 8);
                }
            } else {
                QRect box(r.x() + 2, r.y() + 2, 36, 24);
                if (!g_iconsEnabled) drawFormatIcon(p, box, e);
                else if (!e.thumb.isNull()) {
                    QSize s = e.thumb.size().scaled(box.size(), Qt::KeepAspectRatio);
                    p.drawPixmap(QRect(QPoint(box.center().x() - s.width() / 2,
                                              box.center().y() - s.height() / 2), s), e.thumb);
                } else drawFormatIcon(p, box, e);
                p.setPen(fg);
                p.drawText(QRect(r.x() + 46, r.y(), r.width() - 260, r.height()),
                           Qt::AlignVCenter | Qt::AlignLeft, displayName(e));
                p.drawText(QRect(r.right() - 210, r.y(), 90, r.height()),
                           Qt::AlignVCenter | Qt::AlignRight,
                           e.isDir
                               ? (e.dirCount < 0 ? "…" : QLocale().toString(e.dirCount))
                               : m_showSize ? entrySizeText(e) : "");
                p.setPen(QColor(fg.red(), fg.green(), fg.blue(), 170));
                p.drawText(QRect(r.right() - 110, r.y(), 104, r.height()),
                           Qt::AlignVCenter | Qt::AlignRight,
                           entryDateText(e));
                if (i == m_dropTarget) {
                    p.setPen(QPen(QColor(255, 215, 0), 3));
                    p.setBrush(QColor(255, 215, 0, 55));
                    p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 6, 6);
                }
            }
        }
        if (m_entries.isEmpty()) {
            p.setPen(palette().text().color());
            p.drawText(rect(), Qt::AlignCenter,
                       m_searchMode ? "No results"
                       : hiddenTotal() > 0 ? "Everything here is hidden by the type filter"
                                           : "Empty folder");
        }
        if (m_selection.size() > 1) {
            int counts[5] = {0, 0, 0, 0, 0};
            for (int idx : m_selection) {
                if (idx < 0 || idx >= m_entries.size()) continue;
                Kind k = m_entries[idx].kind;
                counts[k == Kind::Dir ? 0 : k == Kind::Image ? 1 : k == Kind::Video ? 2
                       : k == Kind::Audio ? 3 : 4]++;
            }
            const char *names[5] = {"folders", "images", "videos", "audio", "files"};
            QStringList parts;
            for (int i = 0; i < 5; ++i)
                if (counts[i]) parts << QString("%1 %2").arg(counts[i]).arg(names[i]);
            QString label = QString("Selected %1").arg(parts.join(", "));
            // Under folder pill (10,8,h22), same pill style.
            p.setFont(font());
            int w = p.fontMetrics().horizontalAdvance(label) + 16;
            QRect pill(10, 36, w, 22);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(40, 40, 40, 175));
            p.drawRoundedRect(pill, 4, 4);
            p.setPen(QColor(255, 255, 255, 235));
            p.drawText(pill.adjusted(8, 0, -8, 0),
                       Qt::AlignLeft | Qt::AlignVCenter, label);
        }
        if (m_dragOver) { // whole icon window glows yellow as drop target
            p.setPen(QPen(QColor(255, 215, 0, 80), 10));
            p.setBrush(Qt::NoBrush);
            p.drawRect(rect().adjusted(5, 5, -5, -5));
            p.setPen(QPen(QColor(255, 215, 0), 3));
            p.drawRect(rect().adjusted(1, 1, -1, -1));
        }
    }
    QString FileView::elideMiddle(const QString &s, int max) {
        if (s.size() <= max) return s;
        return s.left(max / 2 - 1) + "…" + s.right(max / 2 - 1);
    }
    void FileView::drawFormatIcon(QPainter &p, const QRect &box, const Entry &e) {
        static QHash<QString, QIcon> cache; // GUI thread only (paint/drag)
        QString key = e.isDir ? QStringLiteral("/")
            : QFileInfo(e.name).suffix().toLower() + QChar(0x1f) +
              QString::number(int(e.kind));
        auto it = cache.find(key);
        if (it == cache.end())
            it = cache.insert(key, formatIconFor(e.path, e.isDir, e.kind));
        int side = qMin(96, qMin(box.width(), box.height()) - 8);
        QPixmap pm = side > 0 ? it->pixmap(side, side) : QPixmap();
        if (pm.isNull()) { drawGeneric(p, box, e); return; }
        p.drawPixmap(QPoint(box.center().x() - pm.width() / 2,
                            box.center().y() - pm.height() / 2), pm);
    }
    void FileView::setIconsEnabled(bool on) {
        if (!on) { m_pool.clear(); closePreviewNow(); } // no previews either
        else {
            for (auto &e : m_entries) if (e.thumb.isNull()) e.thumbRequested = false;
            for (auto &e : m_baseEntries) if (e.thumb.isNull()) e.thumbRequested = false;
        }
        update();
        if (on) requestVisibleThumbs();
    }
    void FileView::drawGeneric(QPainter &p, const QRect &box, const Entry &e) {
        p.setPen(Qt::NoPen);
        if (e.isDir) {
            p.setBrush(QColor(240, 190, 80));
            QRect b = box.adjusted(box.width() / 8, box.height() / 6, -box.width() / 8, -box.height() / 4);
            p.drawRoundedRect(b, 6, 6);
            p.setBrush(QColor(250, 210, 110));
            p.drawRoundedRect(QRect(b.x(), b.y() - 8, b.width() / 2, 14), 4, 4);
        } else {
            p.setBrush(e.kind == Kind::Pdf ? QColor(200, 60, 50, 200) : QColor(150, 155, 165, 90));
            QRect b = box.adjusted(box.width() / 4, 4, -box.width() / 4, -22);
            p.drawRoundedRect(b, 4, 4);
            QString ext = QFileInfo(e.name).suffix().toUpper().left(5);
            p.setPen(e.kind == Kind::Pdf ? Qt::white : palette().text().color());
            QFont old = p.font();
            QFont f = old; f.setPointSize(8); p.setFont(f);
            p.drawText(b, Qt::AlignCenter, ext);
            p.setFont(old);
        }
    }
    // ---- thumbnails: visible only, cancellable by generation
    
void FileView::evictOffscreenThumbs() {
        // Keep visible+margin only: duplicate children each
        // retaining 256 thumbs/cells was GBs for ~50 visible.
        if (m_evictClock.isValid() && m_evictClock.elapsed() < 250) {
            // Final scroll state must still evict: without a retry
            // the last (throttled) request retained everything
            // loaded along the way until the next scroll.
            if (!m_evictDeferred) {
                m_evictDeferred = true;
                QTimer::singleShot(260, this, [this] {
                    m_evictDeferred = false;
                    evictOffscreenThumbs();
                });
            }
            return;
        }
        m_evictClock.restart();
        int vFirst = 0, vLast = 0;
        visibleRange(400, &vFirst, &vLast);
        const int kCap = qMax(96, (vLast - vFirst) + 64);
        if (m_entries.size() <= kCap) return;
        int loaded = 0;
        for (const auto &e : m_entries)
            if (!e.thumb.isNull() || !e.cellCache.isNull() ||
                !e.labelCache.isNull()) ++loaded;
        if (loaded <= kCap) return;
        QSet<QString> keep;
        keep.reserve(qMax(0, vLast - vFirst));
        for (int i = vFirst; i < vLast; ++i) keep.insert(m_entries[i].path);
        auto clearEntry = [](Entry &e) {
            e.thumb = QPixmap();
            e.cellCache = QPixmap();
            e.labelCache = QPixmap();
            e.cellCacheKey = e.labelCacheKey = 0;
            e.thumbRequested = false;
            e.tintCached = false;
        };
        for (int i = 0; i < m_entries.size(); ++i)
            if (i < vFirst || i >= vLast) clearEntry(m_entries[i]);
        for (auto &e : m_baseEntries)
            if (!keep.contains(e.path)) clearEntry(e);
    }
    // Inactive parent: drop pixmaps + embeddings/OCR/faces.
    // They reload from pack/shared cache on return; retaining
    // them per tab was GBs across many tabs/children.
    bool FileView::trimInactiveCaches() {
        bool freed = false;
        auto trim = [&freed](QVector<Entry> &entries) {
            for (Entry &e : entries) {
                if (!e.thumb.isNull() || !e.dinoEmb.isEmpty() ||
                    !e.clipEmb.isEmpty() || !e.ocrText.isEmpty())
                    freed = true;
                e.thumb = QPixmap();
                e.cellCache = QPixmap();
                e.labelCache = QPixmap();
                e.cellCacheKey = e.labelCacheKey = 0;
                e.thumbRequested = false;
                e.tintCached = false;
                e.dinoEmb.clear(); e.dinoEmb.squeeze();
                e.clipEmb.clear(); e.clipEmb.squeeze();
                e.faceEmbs.clear(); e.faceEmbs.squeeze();
                e.colorHist.clear(); e.colorHist.squeeze();
                e.colorKnown = false;
                e.ocrText.clear(); e.ocrText.squeeze();
            }
        };
        trim(m_entries);
        trim(m_baseEntries);
        m_simCache.clear();
        m_textCache.clear();
        m_textCacheOrder.clear();
        if (!m_embIndexing) {
            m_embLoadedDir.clear();
            m_embScanComplete = false;
            m_embDone = m_embTotal = 0;
        }
        return freed;
    }
    FileView::SharedThumbs &FileView::sharedThumbs() { static SharedThumbs s; return s; }
    bool FileView::sharedThumbsOff() {
        return qEnvironmentVariableIsSet("PHOTON_NO_SHARED_THUMBS");
    }
    QString FileView::thumbKey(const QString &path, qint64 mtime, qint64 size, bool force, bool searchMode) {
        return path + QChar(0x1f) + QString::number(mtime) + QChar(0x1f) +
               QString::number(size) + QChar(0x1f) +
               QString::number(thumbSizeSetting()) +
               (force ? "|f" : "") + (searchMode ? "|s" : "");
    }
    void FileView::sharedThumbInsert(const QString &key, const QPixmap &pm) {
        if (sharedThumbsOff() || pm.isNull()) return;
        auto &st = sharedThumbs();
        auto it = st.cache.find(key);
        if (it != st.cache.end()) {
            st.bytes -= qint64(it->width()) * it->height() * 4;
            st.order.removeAll(key);
        }
        st.cache.insert(key, pm);
        st.order.append(key);
        st.bytes += qint64(pm.width()) * pm.height() * 4;
        const qint64 kCap = 64 * 1024 * 1024;
        while (st.bytes > kCap && st.order.size() > 1) {
            QString old = st.order.takeFirst();
            auto oit = st.cache.find(old);
            if (oit == st.cache.end()) continue;
            st.bytes -= qint64(oit->width()) * oit->height() * 4;
            st.cache.erase(oit);
        }
    }
    void FileView::applyThumb(const ThumbWaiter &w, const QPixmap &pm, const QByteArray &jpeg, bool generated, bool appendPack) {
        FileView *v = w.view.data();
        if (!v || w.gen != v->m_generation.load()) return;
        if (generated && appendPack && !w.searchMode &&
            !isInTrashPath(v->m_dir))
            v->m_pack.appendAsync(w.name, w.mtime, w.size, jpeg);
        if (w.force && generated) v->m_forceRegen.remove(w.path);
        for (int i = 0; i < v->m_entries.size(); ++i) {
            Entry &e = v->m_entries[i];
            if (e.path == w.path && e.mtime == w.mtime) {
                e.thumb = pm;
                e.tintCached = false;
                QRect r = v->cellRect(i).adjusted(-2, -2, 2, 2)
                              .intersected(v->rect());
                if (!r.isEmpty()) v->update(r);
                break;
            }
        }
    }
    // GUI thread: fan a finished job out to every waiter, cache it.
    
void FileView::finishThumbJob(const QString &key, const QImage &img, const QByteArray &jpeg, bool generated) {
        auto &st = sharedThumbs();
        QVector<ThumbWaiter> waiters = st.inFlight.take(key);
        st.waiters.remove(key);
        if (img.isNull()) {
            for (const auto &w : waiters) {
                FileView *v = w.view.data();
                if (!v) continue;
                for (auto &e : v->m_entries)
                    if (e.path == w.path && e.mtime == w.mtime)
                        e.thumbRequested = false;
                // Cancelled by scroll/navigation is not a decode
                // failure: negative-caching it blanked icons for
                // 30s after scrolling away and back (montages
                // queued behind the seed semaphore hit this most).
                if (!w.searchMode &&
                    w.gen == v->m_generation.load()) {
                    const QString failKey = w.path + QChar(0x1f) +
                        QString::number(w.mtime) + QChar(0x1f) +
                        QString::number(w.size);
                    if (v->m_thumbFailed.size() >= 4096)
                        v->m_thumbFailed.clear();
                    v->m_thumbFailed.insert(failKey,
                        QDateTime::currentMSecsSinceEpoch());
                }
            }
            return;
        }
        QPixmap pm = QPixmap::fromImage(img);
        // Cache under the plain key even if this was a force/search
        // job: the decoded pixels are the same for everyone.
        if (!waiters.isEmpty()) {
            const auto &w0 = waiters.first();
            sharedThumbInsert(thumbKey(w0.path, w0.mtime, w0.size,
                                       false, false), pm);
        }
        bool appended = false;
        for (const auto &w : waiters) {
            bool append = generated && !appended && !w.searchMode &&
                          w.view && w.gen == w.view->m_generation.load();
            applyThumb(w, pm, jpeg, generated, append);
            if (append) appended = true;
        }
    }
    void FileView::requestVisibleThumbs() {
        if (!isVisible()) return; // hidden restored tabs: no competing work
        evictOffscreenThumbs();
        quint64 gen = m_generation;
        PreviewPack packCopy;
        {
            QMutexLocker lock(&m_packMutex);
            packCopy = m_pack; // index snapshot for workers
        }
        const bool packWasReady = m_packReady.load();
        QVector<int> order;
        int vFirst = 0, vLast = 0;
        visibleRange(400, &vFirst, &vLast);
        order.reserve(qMax(0, vLast - vFirst));
        for (int i = vFirst; i < vLast; ++i) {
            QRect r = cellRect(i);
            if (r.bottom() < -400 || r.top() > height() + 400) continue;
            order.push_back(i);
        }
        std::sort(order.begin(), order.end(), [this](int a, int b) {
            if (m_entries[a].isDir != m_entries[b].isDir)
                return !m_entries[a].isDir; // files first, folders after
            return qAbs(cellRect(a).center().y() - height() / 2) <
                   qAbs(cellRect(b).center().y() - height() / 2);
        });
        // Folder montages (scan+seed-decode subfolders) and recursive
        // counts are the enter/go-up lag on HDD: they compete with the
        // listing + file thumbs. Files first; folder work after a
        // settle delay (scrolling later is past it, so immediate).
        const bool folderWorkReady = !m_loadClock.isValid() ||
            m_loadClock.elapsed() > 2500 ||
            (m_loadClock.elapsed() > 700 &&
             g_thumbPending.load() == 0 &&
             m_pool.activeThreadCount() == 0);
        bool folderWorkWaiting = false;
        QStringList unknownVisible;
        // path -> (ms, count, dirMtimeMs): dir mtime moves on
        // direct add/remove, so external changes recount on
        // re-enter instead of showing a 2-min-stale count.
        auto &countCache = g_countCache;
        for (int i : order) {
            Entry &e = m_entries[i];
            if (e.isDir && e.dirCount < 0) {
                auto cit = countCache.constFind(e.path);
                // No GUI-thread stat per folder (HDD hang with many
                // folders): show cache, validate mtime in worker.
                if (cit != countCache.constEnd() &&
                    QDateTime::currentMSecsSinceEpoch() - std::get<0>(*cit) < 600000) {
                    e.dirCount = std::get<1>(*cit);
                    e.countStale = true;
                    e.countCachedMtime = std::get<2>(*cit);
                }
            }
            qint64 cachedCountMtime =
                e.countStale ? e.countCachedMtime : -1;
            if (e.isDir && !folderWorkReady &&
                (e.dirCount < 0 || cachedCountMtime >= 0 ||
                 (g_iconsEnabled && e.thumb.isNull() &&
                  !e.thumbRequested)))
                folderWorkWaiting = true;
            if (e.isDir && folderWorkReady &&
                (e.dirCount < 0 || cachedCountMtime >= 0) &&
                !e.countRequested) {
                e.countRequested = true;
                QString path = e.path;
                m_countPool.start([this, gen, path, cachedCountMtime] {
                    qint64 dirMtimeMs =
                        QFileInfo(path).lastModified().toMSecsSinceEpoch();
                    if (cachedCountMtime >= 0 &&
                        dirMtimeMs == cachedCountMtime) {
                        QMetaObject::invokeMethod(this, [this, path] {
                            for (auto &en : m_entries)
                                if (en.path == path) {
                                    en.countRequested = false;
                                    en.countStale = false;
                                }
                            requestVisibleThumbs();
                        }, Qt::QueuedConnection);
                        return;
                    }
                    // Cancellable + bounded: a recursive count is a
                    // nice-to-have label, never a reason to hog CPU/IO
                    // after the user scrolled/navigated away. Stale
                    // walks abort within 512 entries; queued stale
                    // walks are cleared on scroll/load (see below).
                    auto clearReq = [this, path] {
                        QMetaObject::invokeMethod(this, [this, path] {
                            for (auto &en : m_entries)
                                if (en.path == path)
                                    en.countRequested = false;
                            requestVisibleThumbs(); // requeue if still needed
                        }, Qt::QueuedConnection);
                    };
                    if (gen != m_generation) { clearReq(); return; }
                    qint64 count = 0;
                    qint64 visited = 0;
                    QDirIterator it(path, QDir::Files | QDir::Dirs |
                                              QDir::NoDotAndDotDot,
                                    QDirIterator::Subdirectories);
                    while (it.hasNext() && count < 100000 && visited < 250000) {
                        it.next();
                        ++visited;
                        if ((visited & 511) == 0 && gen != m_generation) {
                            clearReq(); return;
                        }
                        if (it.fileInfo().isFile()) ++count;
                    }
                    if (visited >= 250000 && count < 100000) count = 100000;
                    QMetaObject::invokeMethod(this, [this, gen, path, count, dirMtimeMs] {
                        if (countCache.size() > 4096) countCache.clear();
                        countCache.insert(path,
                            {QDateTime::currentMSecsSinceEpoch(), count,
                             dirMtimeMs});
                        if (gen != m_generation) {
                            // Scrolled mid-count: clear flags or the
                            // entry stays requested (stuck …) forever.
                            for (auto &en : m_entries)
                                if (en.path == path)
                                    en.countRequested = false;
                            requestVisibleThumbs();
                            return;
                        }
                        for (int j = 0; j < m_entries.size(); ++j)
                            if (m_entries[j].path == path) {
                                m_entries[j].dirCount = count;
                                m_entries[j].countRequested = false;
                                m_entries[j].countStale = false;
                                QRect r = cellRect(j).adjusted(-2, -2, 2, 2).intersected(rect());
                                if (!r.isEmpty()) update(r);
                                break;
                            }
                        for (auto &b : m_baseEntries)
                            if (b.path == path) b.dirCount = count;
                    }, Qt::QueuedConnection);
                });
            }
            if (!e.statKnown) {
                // Names-first: no pack key yet. Priority-stat the
                // visible window; merge re-calls requestVisibleThumbs.
                unknownVisible.push_back(e.name);
                continue;
            }
            if (!g_iconsEnabled) continue;
            if (e.isDir && !folderWorkReady) continue; // montage after files
            if (e.thumbRequested || !e.thumb.isNull()) continue;
            if (e.kind == Kind::Other) {
                // QIcon/QPixmap are GUI-thread only: resolve here, cache by ext.
                static QHash<QString, QPixmap> iconCache;
                QString ext = QFileInfo(e.name).suffix().toLower();
                auto it = iconCache.find(ext);
                if (it == iconCache.end()) {
                    QImage img = makeSystemIconThumb(e.path);
                    it = iconCache.insert(ext, img.isNull() ? QPixmap()
                                          : QPixmap::fromImage(img));
                }
                if (!it->isNull()) e.thumb = *it;
                continue;
            }
            QString name = e.name, path = e.path;
            qint64 mtime = e.mtime, size = e.size;
            Kind kind = e.kind;
            bool searchMode = m_searchMode;
            bool force = m_forceRegen.contains(path);
            // Negative cache: generation already failed for this exact
            // path+mtime+size, so scroll pauses don't retry broken files
            // forever. A changed file (new mtime/size) or an explicit
            // regenerate (force) retries; cleared on folder change.
            const QString failKey = path + QChar(0x1f) + QString::number(mtime) +
                                    QChar(0x1f) + QString::number(size);
            // Expire after 30s: a timeout under load must not hide the
            // icon for the whole session; next scroll pause retries.
            if (!force && !searchMode &&
                QDateTime::currentMSecsSinceEpoch() -
                        m_thumbFailed.value(failKey, 0) < 30000 &&
                m_thumbFailed.contains(failKey)) continue;
            const QString key = thumbKey(path, mtime, size, force, searchMode);
            if (!sharedThumbsOff() && !force) {
                auto &st = sharedThumbs();
                auto cit = st.cache.find(thumbKey(path, mtime, size, false, false));
                if (cit != st.cache.end()) {
                    e.thumb = *cit;
                    e.tintCached = false;
                    ++g_thumbCacheHits;
                    continue;
                }
                auto iit = st.inFlight.find(key);
                if (iit != st.inFlight.end()) {
                    iit->push_back({this, gen, name, path, mtime, size,
                                    force, searchMode});
                    if (auto wc = st.waiters.value(key)) ++(*wc);
                    e.thumbRequested = true;
                    ++g_thumbCoalesced;
                    continue;
                }
            }
            // Pack index not landed yet: queueing now parks all 4
            // thumb workers in a 25ms poll-sleep waiting for it
            // (plus wake latency after). Defer instead; pack-ready
            // re-calls requestVisibleThumbs. 3s fallback timer in
            // case pack load is wedged behind a long parse.
            if (!packWasReady && !searchMode && !force && !e.isDir &&
                m_loadClock.isValid() && m_loadClock.elapsed() < 3000) {
                if (!m_packThumbDeferred) {
                    m_packThumbDeferred = true;
                    QTimer::singleShot(3100, this, [this] {
                        m_packThumbDeferred = false;
                        requestVisibleThumbs();
                    });
                }
                continue;
            }
            e.thumbRequested = true;
            ++g_thumbPending; ++g_thumbJobs; ++g_thumbQueued;
            auto extraWaiters = std::make_shared<std::atomic<int>>(0);
            {
                // Always register the owner waiter (fan-out target);
                // PHOTON_NO_SHARED_THUMBS only disables lookup/coalesce.
                auto &st = sharedThumbs();
                st.inFlight.insert(key, {{this, gen, name, path, mtime,
                                          size, force, searchMode}});
                st.waiters.insert(key, extraWaiters);
            }
            m_pool.start([this, gen, packCopy, packWasReady, name, path, mtime, size, kind, searchMode, force, key, extraWaiters] {
                --g_thumbQueued;
                struct Guard { ~Guard() { --g_thumbPending; } } guard;
                auto finish = [key](const QImage &im, const QByteArray &jp,
                                     bool gen2) {
                    QMetaObject::invokeMethod(qApp, [key, im, jp, gen2] {
                        finishThumbJob(key, im, jp, gen2);
                    }, Qt::QueuedConnection);
                };
                if (!g_iconsEnabled) { finish(QImage(), {}, false); return; }
                if (gen != m_generation && extraWaiters->load() == 0) {
                    finish(QImage(), {}, false); return;
                } // scrolled away, nobody waiting: drop
                QImage img;
                PreviewPack thumbPack = packCopy;
                if (searchMode) {
                    // Results span folders: read each result's own folder
                    // pack (read-only, no generation/writes from search).
                    PreviewPack pack;
                    pack.load(QFileInfo(path).absolutePath());
                    // Pack keys are bare filenames; search entry names are rel paths.
                    img = pack.readThumb(QFileInfo(path).fileName(), mtime, size);
                    if (!img.isNull()) ++g_thumbPackDecodes;
                    if (img.isNull()) { finish(QImage(), {}, false); return; }
                } else if (!force) {
                    img = packCopy.readThumb(name, mtime, size);
                    if (!img.isNull()) ++g_thumbPackDecodes;
                    if (img.isNull() && !packWasReady && kind != Kind::Dir) {
                        // Files-first listing queues icons before the pack
                        // index lands; packCopy is empty, so a miss here
                        // means "not loaded yet", not "not cached".
                        // Regenerating from the original (full decode /
                        // ffmpeg poster) is the slow startup path -- wait
                        // briefly for the index and recheck it instead.
                        for (int i = 0; i < 120 && !m_packReady.load(); ++i) {
                            if (gen != m_generation &&
                                extraWaiters->load() == 0) {
                                finish(QImage(), {}, false); return;
                            }
                            QThread::msleep(25);
                        }
                        if (m_packReady.load()) {
                            {
                                QMutexLocker lock(&m_packMutex);
                                thumbPack = m_pack;
                            }
                            img = thumbPack.readThumb(name, mtime, size);
                            if (!img.isNull()) ++g_thumbPackDecodes;
                        }
                    }
                }
                bool generated = false;
                QByteArray jpeg;
                if (!searchMode && !img.isNull() && kind == Kind::Image &&
                    !hasRealAlpha(img) && sourceMayHaveAlpha(path)) {
                    // Cached thumb may be alpha-flattened (old WebP/JPEG
                    // storage). PNG-stored thumbs are trusted; anything
                    // else: decode source once, re-store as PNG either
                    // way so this check never repeats for this file.
                    // packWasReady is false on the startup path (workers
                    // queued before the pack landed, then rechecked the
                    // live pack): gating on it full-decoded every
                    // alpha-capable cached thumb at startup. Check the
                    // pack the thumb actually came from.
                    QByteArray raw = thumbPack.readRaw(name, mtime, size);
                    bool trustedPng = raw.startsWith("\x89PNG");
                    if (!trustedPng) {
                        QImage dec = makeImageThumb(path);
                        if (!dec.isNull() && (hasRealAlpha(dec) || !searchMode)) {
                            img = dec;
                            if (!searchMode) {
                                generated = true;
                                QBuffer pb(&jpeg); pb.open(QIODevice::WriteOnly);
                                img.save(&pb, "PNG"); // trusted marker
                            }
                        }
                    }
                }
                // Old pack icon thumbs are white-backed opaque;
                // regenerate once, stored PNG replaces them.
                if (img.isNull() ||
                    (kind == Kind::Other && !hasRealAlpha(img))) {
                    img = kind == Kind::Image ? makeImageThumb(path)
                        : kind == Kind::Video ? makeVideoPoster(path)
                        : kind == Kind::Text ? makeTextThumb(path)
                        : kind == Kind::Audio ? makeAudioThumb(path)
                        : kind == Kind::Pdf ? makePdfThumb(path, thumbSizeSetting())
                        : kind == Kind::Archive ? makeArchiveThumb(path)
                        : kind == Kind::Font ? makeFontThumb(path)
                        : kind == Kind::Other ? makeSystemIconThumb(path)
                        : makeFolderThumb(path, 2, QSize(150, 118),
                                          &m_generation, gen);
                    generated = !img.isNull();
                    if (generated) { ++g_thumbGenerated; jpeg = toJpeg(img); }
                }
                if (img.isNull()) { finish(QImage(), {}, false); return; }
                finish(img, jpeg, generated);
            });
        }
        if (!unknownVisible.isEmpty()) statVisibleNow(unknownVisible);
        if (folderWorkWaiting && !m_folderWorkDeferred) {
            m_folderWorkDeferred = true;
            QTimer::singleShot(2600, this, [this] {
                m_folderWorkDeferred = false;
                requestVisibleThumbs();
            });
        }
    }
    // ---- hover / Imagus
    
FileView *&FileView::previewOwner() { static FileView *o = nullptr; return o; }
    HoverPreview *&FileView::sharedPreview() { static HoverPreview *p = nullptr; return p; }
    HoverPreview *FileView::ensureSharedPreview() {
        // Exactly ONE preview for all panes/tabs (was one per
        // FileView: stale transparent top-level = ghost box).
        if (!sharedPreview()) {
            sharedPreview() = new HoverPreview(nullptr);
            connect(sharedPreview(), &HoverPreview::stepFile,
                    [](int d) { if (previewOwner()) previewOwner()->stepHover(d); });
            connect(sharedPreview(), &HoverPreview::closed,
                    [] { if (previewOwner()) previewOwner()->saveFolderIdx(); });
            // Bound mode parents preview to host window; if that
            // host dies the singleton dies with it. QPointer
            // members null out; statics cleared for recreation.
            connect(sharedPreview(), &QObject::destroyed, [] {
                sharedPreview() = nullptr; previewOwner() = nullptr;
            });
        }
        return sharedPreview();
    }
    void FileView::closeOwnPreview() { // never kill the other pane's preview
        if (m_preview && (!previewOwner() || previewOwner() == this))
            m_preview->closePreview();
    }
    // Cursor/key intent in THIS pane says no preview: kill it even
    // when the other pane owns it, else it lingers stale over here.
    
void FileView::closeAnyPreview() {
        if (previewOwner() && previewOwner() != this)
            previewOwner()->closePreviewNow();
        else closeOwnPreview();
    }
    void FileView::showPathPreview(const QString &path, Kind kind, const QPixmap &thumb) {
        if (!m_preview) m_preview = ensureSharedPreview();
        if (kind == Kind::Image) m_preview->showImage(path, thumb, QCursor::pos());
        else if (kind == Kind::Video) m_preview->showVideo(path, QCursor::pos(), thumb);
        else if (kind == Kind::Text) m_preview->showGenerated(path, QCursor::pos(), 0, thumb);
        else if (kind == Kind::Audio) m_preview->showAudio(path, thumb, QCursor::pos());
        else if (kind == Kind::Pdf) m_preview->showGenerated(path, QCursor::pos(), 2, thumb);
        else if (kind == Kind::Archive) m_preview->showGenerated(path, QCursor::pos(), 3, thumb);
        else if (kind == Kind::Font) m_preview->showGenerated(path, QCursor::pos(), 5, thumb);
        else m_preview->showIcon(path, QCursor::pos());
    }
    void FileView::saveFolderIdx() {
        if (!m_folderPreviewDir.isEmpty() && !m_folderFiles.isEmpty())
            appSettings().setValue("folderPreviewIdx/" + folderKey(m_folderPreviewDir),
                                 m_folderIdx);
    }
    void FileView::scanFolderFiles(const QString &dir) {
        m_folderDirMtime =
            QFileInfo(dir).lastModified().toMSecsSinceEpoch();
        m_folderFiles.clear();
        QDirIterator it(dir, QDir::Files | QDir::NoDotAndDotDot);
        int scanned = 0;
        while (it.hasNext() && scanned < 20000 &&
               m_folderFiles.size() < 5000) {
            ++scanned;
            QString fp = it.next();
            if (kindOf(QFileInfo(fp).fileName(), false) != Kind::Other)
                m_folderFiles << fp;
        }
        std::sort(m_folderFiles.begin(), m_folderFiles.end(),
                  [](const QString &a, const QString &b) {
                      return QFileInfo(a).fileName().toLower() <
                             QFileInfo(b).fileName().toLower();
                  });
    }
    // Downloads since last preview: dir mtime moved, inner list
    // (and remembered index) is stale. Rescan, keep current file.
    
void FileView::refreshFolderFiles() {
        if (m_folderPreviewDir.isEmpty()) return;
        qint64 mt = QFileInfo(m_folderPreviewDir)
                        .lastModified().toMSecsSinceEpoch();
        // Empty list too: bypassing the mtime check rescanned up to
        // 20k entries on the GUI thread per arrow press/hover in an
        // empty or other-only folder. A new file moves dir mtime.
        if (mt == m_folderDirMtime) return;
        QString cur = m_folderFiles.isEmpty() ? QString()
            : m_folderFiles[(m_folderIdx % m_folderFiles.size() +
                             m_folderFiles.size()) % m_folderFiles.size()];
        scanFolderFiles(m_folderPreviewDir);
        int at = cur.isEmpty() ? -1 : m_folderFiles.indexOf(cur);
        if (at >= 0) m_folderIdx = at;
        else if (!m_folderFiles.isEmpty())
            m_folderIdx = qBound(0, m_folderIdx,
                                 int(m_folderFiles.size()) - 1);
    }
    void FileView::showFolderFile() {
        if (m_folderFiles.isEmpty()) {
            m_preview->showGenerated(m_folderPreviewDir, QCursor::pos(), 1);
            return;
        }
        m_folderIdx = (m_folderIdx % m_folderFiles.size() + m_folderFiles.size())
                      % m_folderFiles.size();
        QString p = m_folderFiles[m_folderIdx];
        emit status(QString("%1  %2/%3")
            .arg(QFileInfo(p).fileName()).arg(m_folderIdx + 1)
            .arg(m_folderFiles.size()));
        // Placeholder from RAM like inside-folder e.thumb. Previously
        // every step did pack.load() (5 stats + full index hash copy)
        // + stat + pread + thumb decode on the GUI thread.
        QElapsedTimer dbg; if (qEnvironmentVariableIsSet("PHOTON_DEBUG")) dbg.start();
        QPixmap ph = m_folderThumbs.value(p);
        if (ph.isNull()) {
            if (m_folderPack.dir != m_folderPreviewDir)
                m_folderPack.load(m_folderPreviewDir);
            QFileInfo fi(p);
            QImage t = m_folderPack.readThumb(fi.fileName(),
                fi.lastModified().toSecsSinceEpoch(), fi.size());
            if (!t.isNull()) {
                ph = QPixmap::fromImage(t);
                if (m_folderThumbs.size() > 128) m_folderThumbs.clear();
                m_folderThumbs[p] = ph;
            }
        }
        if (dbg.isValid())
            fprintf(stderr, "[folder-cycle] %d/%d placeholder %lld ms\n",
                    m_folderIdx + 1, int(m_folderFiles.size()),
                    (long long)dbg.elapsed());
        m_preview->setIndex(m_folderIdx + 1, int(m_folderFiles.size()));
        showPathPreview(p, kindOf(QFileInfo(p).fileName(), false), ph);
        int n = m_folderFiles.size();
        QStringList neighbours;
        for (int d : {-2, -1, 1, 2}) {
            QString np = m_folderFiles[(m_folderIdx + d + n) % n];
            if (kindOf(QFileInfo(np).fileName(), false) == Kind::Image)
                neighbours << np;
        }
        m_preview->prefetchImages(neighbours);
    }
    void FileView::showHover() {
        // Shift/Ctrl held = selecting (or focus box drag): never pop
        // a hover preview, incl. dwell timer / modifier-release paths
        // and while Space focus is up. Alt exempt: Alt+Shift scrub.
        auto mods = QGuiApplication::keyboardModifiers();
        if (!m_forceHover && (g_focusOpen ||
            ((mods & (Qt::ShiftModifier | Qt::ControlModifier)) &&
             !(mods & Qt::AltModifier)))) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[showHover] mods=%x focus=%d\n",
                        int(mods), int(g_focusOpen));
            m_hoverTimer.stop();
            return;
        }
        if (!g_iconsEnabled) { closeOwnPreview(); return; }
        if (m_menuOpen) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[showHover] menuOpen\n");
            return;
        }
        // Unbound preview is a top-level Tool window: it can hold
        // activation itself. Blocking on main-window-active then
        // killed every hover after the first unbound preview.
        QWidget *aw = QApplication::activeWindow();
        if (aw && aw != window() && aw != m_preview &&
            !qEnvironmentVariableIsSet("PHOTON_HOVER_SHOT")) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[showHover] activeWindow=%s mine=%s\n",
                        aw->metaObject()->className(),
                        window()->metaObject()->className());
            return;
        }
        QPoint cp = QCursor::pos();
        if (!QRect(mapToGlobal(QPoint(0,0)), size()).contains(cp)) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[showHover] cursor %d,%d outside %d,%d %dx%d\n",
                        cp.x(), cp.y(), mapToGlobal(QPoint(0,0)).x(),
                        mapToGlobal(QPoint(0,0)).y(), width(), height());
            return;
        }
        if (m_filterBar && m_filterBar->geometry().contains(mapFromGlobal(cp))) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[showHover] filterBar %d,%d %dx%d vis=%d\n",
                        m_filterBar->x(), m_filterBar->y(),
                        m_filterBar->width(), m_filterBar->height(),
                        int(m_filterBar->isVisible()));
            return;
        }
        if (previewOwner() && previewOwner() != this) previewOwner()->closePreviewNow();
        previewOwner() = this;
        if (m_hover < 0 || m_hover >= m_entries.size()) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[showHover] hover=%d entries=%d\n",
                        m_hover, int(m_entries.size()));
            return;
        }
        const Entry &e = m_entries[m_hover];
        // Client area only: preview must not cover the titlebar buttons.
        m_preview->attachTo(window());
        m_preview->setAnchor(QRect(window()->mapToGlobal(QPoint(0, 0)), window()->size()));
        m_preview->setClipEmb(e.clipEmb);
        m_preview->setFaceEmbs(e.faceEmbs);
        if (e.kind == Kind::Dir) {
            // Inner file's info, not the folder entry's.
            m_preview->setClipEmb({});
            m_preview->setFaceEmbs({});
            if (!m_preview->isActive() || m_folderPreviewDir != e.path) {
                saveFolderIdx();
                m_folderPreviewDir = e.path;
                m_folderFiles.clear(); m_folderThumbs.clear();
                m_folderPack = PreviewPack();
                m_folderIdx = appSettings().value(
                    "folderPreviewIdx/" + folderKey(e.path), 0).toInt();
                // Bounded, name-only scan (see scanFolderFiles).
                scanFolderFiles(e.path);
            } else refreshFolderFiles();
            showFolderFile();
        }
        else {
            if (!m_folderPreviewDir.isEmpty()) {
                saveFolderIdx();
                m_folderPreviewDir.clear(); m_folderFiles.clear();
            }
            m_preview->setIndex(m_hover + 1, int(m_entries.size()));
            QStringList neighbours;
            for (int d : {-2, -1, 1, 2}) {
                int j = m_hover + d;
                if (j >= 0 && j < m_entries.size() &&
                    m_entries[j].kind == Kind::Image)
                    neighbours << m_entries[j].path;
            }
            m_preview->prefetchImages(neighbours);
            if (e.kind == Kind::Image) m_preview->showImage(e.path, e.thumb, QCursor::pos());
            else if (e.kind == Kind::Video) m_preview->showVideo(e.path, QCursor::pos(), e.thumb);
            else if (e.kind == Kind::Text) m_preview->showGenerated(e.path, QCursor::pos(), 0, e.thumb);
            else if (e.kind == Kind::Audio) m_preview->showAudio(e.path, e.thumb, QCursor::pos());
            else if (e.kind == Kind::Pdf) m_preview->showGenerated(e.path, QCursor::pos(), 2, e.thumb);
            else if (e.kind == Kind::Archive) m_preview->showGenerated(e.path, QCursor::pos(), 3, e.thumb);
            else if (e.kind == Kind::Font) m_preview->showGenerated(e.path, QCursor::pos(), 5, e.thumb);
            else m_preview->showIcon(e.path, QCursor::pos());
        }
    }
    void FileView::closePreviewNow() {
        saveFolderIdx();
        m_folderPreviewDir.clear(); m_folderFiles.clear();
        m_hoverTimer.stop();
        if (m_preview && (!previewOwner() || previewOwner() == this))
            m_preview->closePreview();
        if (previewOwner() == this) previewOwner() = nullptr;
    }
    void FileView::refreshHoverAtCursor() {
        if (!m_preview) m_preview = ensureSharedPreview();
        // Filter focus alone must not kill previews while scrolling
        // icons; only cursor actually over the filter bubble does.
        // (m_paneFilter geometry is bubble-relative, not view coords.)
        if (m_filterBar &&
            m_filterBar->geometry().contains(mapFromGlobal(QCursor::pos()))) {
            closePreviewNow(); return;
        }
        if (!window()->geometry().contains(QCursor::pos())) {
            closePreviewNow(); return;
        }
        if (g_colorPopupOpen) { closePreviewNow(); return; }
        if ((QApplication::keyboardModifiers() &
             (Qt::ShiftModifier | Qt::ControlModifier)) &&
            !(QApplication::keyboardModifiers() & Qt::AltModifier)) {
            m_hoverTimer.stop();
            closeAnyPreview();
            return;
        }
        if (anyDragging()) return;
        if (m_stepClock.isValid() && m_stepClock.elapsed() < 400) return; // arrow-stepping
        QPoint pos = mapFromGlobal(QCursor::pos());
        if (!rect().contains(pos)) return;
        int i = indexAt(pos);
        if (i == m_hover) {
            // Scroll under a stationary cursor: preview may belong
            // to the other pane (crossing fix only covered mouseMove).
            if (m_preview->isActive() && previewOwner() &&
                previewOwner() != this) {
                if (i >= 0) showHover(); else closeAnyPreview();
            } else if (!m_preview->isActive() && i >= 0 &&
                       !m_hoverTimer.isActive())
                m_hoverTimer.start();
            return;
        }
        bool wasPreviewing = m_preview->isActive();
        m_hover = i;
        if (m_relatedHeld) computeRelated();
        update();
        m_hoverTimer.stop();
        if (wasPreviewing) {
            if (i >= 0 && true) showHover();
            else closeAnyPreview();
        } else if (i >= 0 && true) {
            m_hoverTimer.start();
        }
    }
    void FileView::stepHover(int delta) {
        // Left/Right while previewing: cycle previews (wrapping), never
        // move the grid selection/focus.
        m_stepClock.restart();
        if (m_preview) m_preview->noteUserStep();
        // Folder state alone decides: on fresh open m_hover/entries
        // can be reset by the async listing landing after hover,
        // and gating on them silently dropped Left/Right until
        // entering the folder rebuilt the state.
        if (!m_folderPreviewDir.isEmpty()) {
            refreshFolderFiles();
            // Nothing to cycle: fall through to grid neighbours
            // instead of eating every arrow in an empty folder.
            if (!m_folderFiles.isEmpty()) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[folder-step] idx=%d n=%d delta=%d\n",
                        m_folderIdx, int(m_folderFiles.size()), delta);
            m_folderIdx += delta;
            m_preview->attachTo(window());
            m_preview->setAnchor(QRect(window()->mapToGlobal(QPoint(0,0)), window()->size()));
            showFolderFile();
            return;
            }
        }
        if (m_entries.isEmpty()) return;
        int i = m_hover;
        for (int n = 0; n < m_entries.size(); ++n) {
            int sz = int(m_entries.size());
            i = ((i + delta) % sz + sz) % sz; // m_hover may be -1
            if (true) {
                m_hover = i;
                ensureVisible(i);
                update();
                showHover();
                return;
            }
        }
    }
    void FileView::ensureVisible(int i) {
        QRect r = cellRect(i);
        m_suppressScrollNote = true; // arrow step, not user scroll
        if (r.top() < 0) m_scroll->setValue(m_offset + r.top() - 8);
        else if (r.bottom() > height()) m_scroll->setValue(m_offset + r.bottom() - height() + 8);
        m_suppressScrollNote = false;
    }
    QPixmap FileView::dragPixmap() {
        QVector<int> idx(m_selection.begin(), m_selection.end());
        std::sort(idx.begin(), idx.end());
        int n = qMin(int(idx.size()), 9);
        int colsN = n <= 1 ? 1 : n <= 4 ? 2 : 3;
        int rows = (n + colsN - 1) / colsN;
        QPixmap pm(colsN * 62, rows * 50 + 16);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        for (int k = 0; k < n; ++k) {
            const Entry &e = m_entries[idx[k]];
            QRect r((k % colsN) * 62 + 1, (k / colsN) * 50 + 1, 60, 48);
            if (!g_iconsEnabled) drawFormatIcon(p, r, e);
            else if (!e.thumb.isNull()) {
                QSize sz = e.thumb.size().scaled(r.size(), Qt::KeepAspectRatio);
                QRect tr(QPoint(r.center().x()-sz.width()/2, r.center().y()-sz.height()/2), sz);
                p.drawPixmap(tr, e.thumb);
            }
            else { p.setBrush(QColor(120, 125, 135, 200)); p.drawRect(r); }
            p.setPen(QColor(255, 255, 255, 200)); p.setBrush(Qt::NoBrush);
            p.drawRect(r);
        }
        p.setPen(Qt::white);
        p.fillRect(QRect(0, rows * 50, pm.width(), 16), QColor(0,0,0,160));
        p.drawText(QRect(0, rows * 50, pm.width(), 16), Qt::AlignCenter,
                   QString("%1 file%2").arg(idx.size()).arg(idx.size()==1?"":"s"));
        return pm;
    }
    // ---- input
    
void FileView::mouseMoveEvent(QMouseEvent *ev) {
        if (m_filterBar && m_filterBar->geometry().contains(ev->pos())) {
            closeAnyPreview(); return;
        }
        if (anyDragging()) return;
        if (barHeight() > 0 && ev->pos().y() < barHeight()) {
            m_hoverTimer.stop();
            closeAnyPreview();
            if (m_hover != -1) { m_hover = -1; update(); }
            setCursor(Qt::PointingHandCursor);
            return;
        }
        unsetCursor();
        if ((ev->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)) &&
            !(ev->modifiers() & Qt::AltModifier)) {
            m_hoverTimer.stop();
            closeAnyPreview();
            return; // selecting: no previews
        }
        int i = indexAt(ev->pos());
        // Preview up but owned by the OTHER pane: crossing into this
        // pane must transfer ownership and swap instantly. Previously
        // closeOwnPreview() no-opped (not owner) and the visible
        // preview then blocked showHover/timer: no preview on this
        // side until the other pane happened to close it.
        bool foreignPreview = m_preview->isActive() &&
                              previewOwner() && previewOwner() != this;
        // Follow keyed on the hovered cell, not preview path: a
        // folder preview shows an inner file, so entry path !=
        // preview path and folders never followed the cursor.
        if (m_preview->isActive() && !foreignPreview && i >= 0 &&
            i == m_hover && previewOwner() == this)
            m_preview->followCursor(QCursor::pos()); // follow mouse
        else if (!m_preview->isActive() && i >= 0 && i == m_hover &&
                 !m_hoverTimer.isActive())
            m_hoverTimer.start(); // preview was closed under us (guard/
                                  // bounds toggle): re-show same cell
        if (foreignPreview && i >= 0 && i == m_hover) {
            m_hoverTimer.stop(); showHover(); // same index, new pane
        }
        if (foreignPreview && i < 0) closeAnyPreview(); // empty area
        if (i != m_hover) {
            m_hover = i;
            if (m_relatedHeld) computeRelated();
            update();
            m_hoverTimer.stop();
            bool wasPreviewing = m_preview->isActive();
            if (wasPreviewing && !foreignPreview) {
                bool sameItem = i >= 0 && m_entries[i].path == m_preview->path();
                if (!sameItem) closeOwnPreview();
            }
            if (i >= 0 && (foreignPreview || !m_preview->isActive())) {
                // Sweeping across items/panes while previewing swaps
                // instantly; first hover still needs the dwell.
                if (wasPreviewing) showHover();
                else m_hoverTimer.start();
            }
        }
        // Subtle fade while cursor moving, instant off on stop
        // (same toggle/alpha as scroll fade).
        if (m_preview->isActive() && previewOwner() == this)
            m_preview->noteCursorMoving(ev->globalPosition().toPoint());
        if ((ev->buttons() & Qt::LeftButton) && m_selected >= 0 &&
            (ev->pos() - m_pressPos).manhattanLength() > 12 && !m_dragging &&
            m_selection.contains(indexAt(m_pressPos))) {
            m_dragging = true;
            anyDragging() = true;
            closeOwnPreview();
            m_hoverTimer.stop();
            QStringList paths = selectedPaths();
            auto *mime = new QMimeData;
            QList<QUrl> urls;
            for (const QString &p : paths) urls << QUrl::fromLocalFile(p);
            mime->setUrls(urls);
            auto *drag = new QDrag(this);
            drag->setMimeData(mime);
            drag->setPixmap(dragPixmap());
            drag->setHotSpot(QPoint(30, 24));
            // Move is the default; Ctrl at release copies; Esc cancels
            // (Qt handles Esc) and the selection stays as it was.
            m_dragScroll.start(16);
            drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::MoveAction);
            m_dragScroll.stop();
            m_dragging = false;
            anyDragging() = false;
            m_dropTarget = -1; m_dragOver = false;
            update();
        }
    }
    void FileView::mousePressEvent(QMouseEvent *ev) {
        setFocus();
        m_pressPos = ev->pos();
        int i = indexAt(ev->pos());
        if (ev->button() == Qt::BackButton) { goBack(); return; }
        if (ev->button() == Qt::ForwardButton) { goForward(); return; }
        if (i >= 0 && ev->button() == Qt::LeftButton) {
            if (ev->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier))
                closeAnyPreview(); // selecting, not scrubbing
            if (ev->modifiers() & Qt::ShiftModifier) {
                int from = m_anchor >= 0 ? m_anchor : i;
                                for (int k = qMin(from, i); k <= qMax(from, i); ++k) m_selection.insert(k);
                m_selected = i;
            } else if (ev->modifiers() & Qt::ControlModifier) {
                if (m_selection.contains(i)) { m_selection.remove(i); m_lastDeselected = i; }
                else m_selection.insert(i);
                m_selected = i; m_anchor = i;
            } else if (!m_selection.contains(i)) {
                setSingleSelection(i);
            } else {
                m_selected = i; // keep group for dragging; collapse on release w/o drag
                m_anchor = i;
            }
            update();
        } else if (i >= 0 && ev->button() == Qt::RightButton) {
            if (!m_selection.contains(i)) setSingleSelection(i);
            else m_selected = i;
            update();
            contextMenu(ev->globalPosition().toPoint());
        } else if (i < 0 && ev->button() == Qt::RightButton &&
                   isTrashDir(m_dir)) {
            QMenu menu(this);
            menu.addAction("Empty Trash", this, [this] { emptyTrash(); });
            m_menuOpen = true; closePreviewNow();
            menu.exec(ev->globalPosition().toPoint());
            m_menuOpen = false;
        } else if (i < 0 && ev->button() == Qt::LeftButton &&
                   !(ev->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
            m_selection.clear(); update();
        }
    }
    void FileView::mouseDoubleClickEvent(QMouseEvent *ev) {
        int i = indexAt(ev->pos());
        if (i >= 0) openEntry(i, ev->modifiers() & Qt::ControlModifier);
    }
    void FileView::wheelEvent(QWheelEvent *ev) {
        // Alt+wheel acts on preview (scrub/page/text); plain wheel
        // always scrolls grid, even over a video preview.
        if ((ev->modifiers() & Qt::AltModifier) &&
            m_preview->isActive()) {
            int dy = wheelScrubDelta(ev);
            m_preview->altWheel(dy,
                                ev->modifiers() & Qt::ShiftModifier);
            ev->accept();
            return;
        }
        m_scroll->setValue(m_offset - ev->angleDelta().y() / 2);
        refreshHoverAtCursor();
    }
    void FileView::leaveEvent(QEvent *) {
        // Preview appearing over the cursor can generate a spurious leave
        // even though the cursor is still inside the grid. Only treat it
        // as a real exit when the cursor is actually outside.
        QRect global(mapToGlobal(QPoint(0, 0)), size());
        if (global.contains(QCursor::pos())) return;
        m_hoverTimer.stop();
        // Crossing to the other pane: leave fires before its
        // mouseMove. Keep the preview so ownership transfers
        // instantly; guard timer kills it if cursor is over
        // chrome instead of a grid.
        QRect win(window()->mapToGlobal(QPoint(0, 0)), window()->size());
        if (!win.contains(QCursor::pos())) closeOwnPreview();
        m_hover = -1;
        update();
    }
    void FileView::resizeEvent(QResizeEvent *) {
        if (m_filterBar) { // bubble bottom-right, clear of scrollbar
            int w = qMin(340, qMax(0, width() - 28));
            m_filterBar->setGeometry(width() - 18 - w, height() - 42, w, 32);
            m_filterBar->raise();
        }
        // Cols changed (splitter/parent switch): keep top item,
        // not pixel offset -- same pixels, different row = pop.
        int newCols = m_grid ? cols() : 1;
        if (m_grid && m_lastCols > 0 && newCols != m_lastCols &&
            m_offset > 0 && !m_entries.isEmpty() && m_lastCellH > 0) {
            int row = qMax(0, (m_offset - barHeight() - 2) /
                                  m_lastCellH);
            int intra = m_offset - (barHeight() + 2 +
                                    row * m_lastCellH);
            ScrollAnchor a;
            a.index = row * m_lastCols;
            a.intra = cellH() > 0
                ? intra * cellH() / m_lastCellH : intra;
            a.offset = m_offset;
            updateScroll();
            restoreScrollAnchor(a);
        } else
            updateScroll();
        m_lastCols = newCols;
        m_lastCellH = cellH();
        requestVisibleThumbs();
    }
    void FileView::showEvent(QShowEvent *e) {
        QWidget::showEvent(e);
        dbgBoot("view shown", m_dir);
        requestVisibleThumbs(); // deferred while hidden (session restore)
        queueEmbeddings();
    }
    void FileView::changeEvent(QEvent *e) {
        QWidget::changeEvent(e);
        if (e->type() == QEvent::ActivationChange) revalidate();
    }
    // Back from an external editor: in-place saves move no dir
    // mtime and fire no directory watcher, so revalidate.
    
void FileView::revalidate() {
        if (isVisible() &&
            QGuiApplication::applicationState() == Qt::ApplicationActive &&
            !m_searchMode && !m_dir.isEmpty() && m_pinboardName.isEmpty() &&
            m_loadClock.isValid() && m_loadClock.elapsed() > 2000 &&
            m_loadingDir.isEmpty())
            loadDir(m_dir, false, 2);
    }
    void FileView::openEntry(int i, bool newTab) {
        const Entry e = m_entries[i];
        closeOwnPreview();
        if (e.isDir) {
            if (newTab) emit openInNewTab(e.path);
            else navigate(e.path);
        } else {
            QDesktopServices::openUrl(QUrl::fromLocalFile(e.path));
        }
    }
    void FileView::computeRelated() {
        m_related.clear();
        int src = m_hover >= 0 ? m_hover : m_selected;
        if (src < 0 || src >= m_entries.size()) { update(); return; }
        const Entry &a = m_entries[src];
        auto stem = [](QString n) {
            n = QFileInfo(n).completeBaseName().toLower();
            while (!n.isEmpty() && (n.back().isDigit() || n.back()=='_' || n.back()=='-' || n.back()==' '))
                n.chop(1);
            // Strip trailing hash/id segment: Gemini_Generated_Image_<hash>
            int us = n.lastIndexOf('_');
            if (us > 0) {
                QString tail = n.mid(us + 1);
                bool hashy = tail.size() >= 10;
                int digits = 0, letters = 0, transitions = 0;
                bool prevDigit = false, first = true;
                for (QChar c : tail) {
                    if (c.isDigit()) { ++digits; if (!first && !prevDigit) ++transitions; prevDigit = true; }
                    else if (c.isLetter()) { ++letters; if (!first && prevDigit) ++transitions; prevDigit = false; }
                    else hashy = false;
                    first = false;
                }
                // Hash tails interleave digits/letters; word+year tails
                // (vacation_2024photos) have one transition, keep them.
                if (hashy && digits >= 3 && letters >= 3 && transitions >= 3)
                    n = n.left(us);
            }
            return n;
        };
        QString sa = stem(a.name);
        for (int i = 0; i < m_entries.size(); ++i) {
            const Entry &b = m_entries[i];
            qint64 dt = qAbs(b.mtime - a.mtime);
            bool nameRel = !sa.isEmpty() && stem(b.name) == sa;
            bool timeRel = dt <= 600;
            bool hit = (m_rHeld && m_tHeld) ? (nameRel && timeRel)
                     : m_rHeld ? nameRel : timeRel;
            if (hit) m_related.insert(i);
        }
        emit status(QString("Related: %1 file(s) (%2)")
                    .arg(m_related.size())
                    .arg(m_rHeld && m_tHeld ? "name+time" : m_rHeld ? "name" : "time"));
        update();
    }
    void FileView::keyReleaseEvent(QKeyEvent *ev) {
        QWidget::keyReleaseEvent(ev);
    }
    void FileView::keyPressEvent(QKeyEvent *ev) {
        if ((ev->key() == Qt::Key_Shift || ev->key() == Qt::Key_Control) &&
            !(ev->modifiers() & Qt::AltModifier) &&
            !m_preview->isActive()) {
            m_hoverTimer.stop();
            closeOwnPreview();
        }
        int colsN = m_grid ? cols() : 1;
        auto moveSel = [&](int d) {
            if (m_entries.isEmpty()) return;
            m_selected = qBound(0, m_selected + d, int(m_entries.size()) - 1);
            if (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier) {
                int from = m_anchor >= 0 ? m_anchor : m_selected;
                for (int k = qMin(from, m_selected); k <= qMax(from, m_selected); ++k)
                    m_selection.insert(k);
            } else setSingleSelection(m_selected);
            ensureVisible(m_selected);
            update();
            requestVisibleThumbs();
        };
        if (!m_preview->isActive() &&
            (ev->key() == Qt::Key_Right || ev->key() == Qt::Key_Left ||
             ev->key() == Qt::Key_Up || ev->key() == Qt::Key_Down) &&
            previewKey(ev->key()))
            return;
        if (m_preview->isActive()) {
            if (ev->key() == Qt::Key_Escape) { closeOwnPreview(); return; }
            // Space always focuses (video controls live there), even mid-preview
            if (ev->key() == Qt::Key_M &&
                (ev->modifiers() & Qt::AltModifier) &&
                m_preview->isVideo()) {
                m_preview->toggleMute(); return;
            }
            if (ev->key() == Qt::Key_Right) { stepHover(1); return; }
            if (ev->key() == Qt::Key_Left) { stepHover(-1); return; }
            if (!m_folderPreviewDir.isEmpty() && !m_folderFiles.isEmpty()) {
                if (ev->key() == Qt::Key_Up) { stepHover(-10); return; }
                if (ev->key() == Qt::Key_Down) { stepHover(10); return; }
            }
            if (ev->key() == Qt::Key_P) { m_preview->toggleInfo(); return; }
            if (ev->key() == Qt::Key_Q || ev->key() == Qt::Key_W ||
                ev->key() == Qt::Key_E || ev->key() == Qt::Key_I) {
                m_preview->transformPreview(ev->key()); return;
            }
        }
        switch (ev->key()) {
        case Qt::Key_Left: moveSel(-1); break;
        case Qt::Key_Right: moveSel(1); break;
        case Qt::Key_Up: moveSel(-colsN); break;
        case Qt::Key_Down: moveSel(colsN); break;
        case Qt::Key_PageDown: smoothPage(1); break;
        case Qt::Key_PageUp: smoothPage(-1); break;
        case Qt::Key_Home: m_selected = 0; ensureVisible(0); update(); break;
        case Qt::Key_End: m_selected = int(m_entries.size()) - 1; ensureVisible(m_selected); update(); break;
        case Qt::Key_Return: case Qt::Key_Enter:
            if (m_selected >= 0) openEntry(m_selected, ev->modifiers() & Qt::ControlModifier);
            break;
        case Qt::Key_Backspace: goUp(); break;
        case Qt::Key_Space:
            focusHovered(ev->modifiers() & Qt::ShiftModifier); break;
        case Qt::Key_F2: if (!isInTrash(m_dir)) renameSelected(); break;
        case Qt::Key_Delete:
            // In Trash (incl. inside a trashed folder) Del is
            // permanent + confirm; moveToTrash there deletes
            // silently with no confirm at all.
            if ((ev->modifiers() & Qt::ShiftModifier) || isInTrash(m_dir))
                deleteSelected();
            else trashSelected();
            break;
        case Qt::Key_A:
            if (ev->modifiers() & Qt::ControlModifier) {
                m_selection.clear();
                for (int i = 0; i < m_entries.size(); ++i) m_selection.insert(i);
                update();
            } else typeAhead(ev->text());
            break;
        case Qt::Key_C:
            if (ev->modifiers() & Qt::ControlModifier) copySelected(false);
            else typeAhead(ev->text());
            break;
        case Qt::Key_X:
            if (ev->modifiers() & Qt::ControlModifier) copySelected(true);
            else typeAhead(ev->text());
            break;
        case Qt::Key_V:
            if (ev->modifiers() & Qt::ControlModifier) pasteHere();
            else typeAhead(ev->text());
            break;
        default:
            if (!(ev->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) && !ev->text().isEmpty())
                typeAhead(ev->text());
            else QWidget::keyPressEvent(ev);
        }
    }
    void FileView::typeAhead(const QString &text) {
        if (text.isEmpty()) return;
        if (m_typeTimer.elapsed() > 900) m_typeBuffer.clear();
        m_typeBuffer += text.toLower();
        m_typeTimer.restart();
        int found = -1;
        for (int i = 0; i < m_entries.size() && found < 0; ++i)
            if (m_entries[i].name.toLower().startsWith(m_typeBuffer)) found = i;
        if (found < 0)
            for (int i = 0; i < m_entries.size() && found < 0; ++i)
                if (m_entries[i].name.toLower().contains(m_typeBuffer)) found = i;
        if (found >= 0) {
            m_selected = found;
            setSingleSelection(found);
            int row = m_grid ? found / cols() : found;
            m_offset = qMax(0, row * cellH());
            updateScroll(); update(); requestVisibleThumbs();
        }
    }
    // ---- file ops (careful, boring, tested paths only)
    
void FileView::pinTo(const Entry &e, const QString &board) {
        emit status("Pinning " + e.name + " to " + board + " …");
        auto *watcher = new QFutureWatcher<QString>(this);
        connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
            emit status(watcher->result());
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run(
            [path = e.path, board] { return pinboardAdd(path, board); }));
    }
    void FileView::contextMenu(const QPoint &globalPos) {
        const Entry e = m_entries[m_selected];
        QMenu menu(this);
        menu.addAction("Open", this, [this] { openEntry(m_selected); });
        if (isTrashDir(m_dir)) {
            menu.addAction("Restore", this, [this] { restoreSelected(); });
            menu.addAction("Delete Permanently", this,
                           [this] { deleteSelected(); });
            menu.addAction("Empty Trash", this, [this] { emptyTrash(); });
            menu.addSeparator();
        }
        QMenu *pinMenu = menu.addMenu("📌 Pin to Board");
        for (const QString &board : pinboardNames())
            pinMenu->addAction(board, this, [this, e, board] { pinTo(e, board); });
        pinMenu->addSeparator();
        pinMenu->addAction("New Pinboard…", this, [this, e] {
            bool ok = false;
            QString name = QInputDialog::getText(this, "New Pinboard", "Name:",
                                                 QLineEdit::Normal, "", &ok);
            if (ok && !name.trimmed().isEmpty()) pinTo(e, name.trimmed());
        });
        if (!m_pinboardName.isEmpty())
            menu.addAction("Remove from Pinboard", this, [this, e] {
                QMutexLocker lock(&pinboardMutex());
                QJsonArray items = loadPinboard(m_pinboardName);
                QJsonArray kept;
                for (const QJsonValue &v : items)
                    if (v.toObject()["path"].toString() != e.path) kept.append(v);
                savePinboard(kept, m_pinboardName);
                openPinboard(m_pinboardName);
            });
        if (false) menu.addAction("📌 Pin to Board", this, [this, e] {
            emit status("Pinning " + e.name + " …");
            auto *watcher = new QFutureWatcher<QString>(this);
            connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
                emit status(watcher->result());
                watcher->deleteLater();
            });
            watcher->setFuture(QtConcurrent::run([path = e.path] { return pinboardAdd(path); }));
        });
        menu.addAction("Filter by Similarity", this, [this, e] { setSimilarityRef(e.path); });
        menu.addAction("Select Matching Name", this, [this] {
            m_rHeld = true; m_tHeld = false; computeRelated();
            m_selection = m_related; update();
        });
        menu.addAction("Select Matching Time (10m)", this, [this] {
            m_rHeld = false; m_tHeld = true; computeRelated();
            m_selection = m_related; update();
        });
        menu.addAction("Select Similar (CLIP)", this, [this, e] {
            m_selection.clear(); m_related.clear();
            if (!e.clipEmb.isEmpty())
                for (int i = 0; i < m_entries.size(); ++i)
                    if (!m_entries[i].clipEmb.isEmpty() &&
                        Embed::cosine(e.clipEmb, m_entries[i].clipEmb) >= 0.85f) {
                        m_selection.insert(i); m_related.insert(i);
                    }
            emit status(QString("Similar (CLIP ≥0.85): %1").arg(m_selection.size()));
            update();
        });
        menu.addAction("Select Matching Name + Time", this, [this] {
            m_rHeld = true; m_tHeld = true; computeRelated();
            m_selection = m_related; update();
        });
        if (!e.faceEmbs.isEmpty())
            menu.addAction("👤 Find This Person", this, [this, e] {
                QVector<float> ref = e.faceEmbs.first();
                QVector<Entry> hits;
                for (const Entry &en : m_baseEntries)
                    for (const auto &v : en.faceEmbs)
                        if (Embed::cosine(ref, v) > 0.45f) {
                            hits.push_back(en);
                            break;
                        }
                QString pname = faceNameFor(ref, true);
                emit personTabRequested(hits, "👤 " + pname, ref);
                emit status(QString("Person: %1 matches in folder").arg(hits.size()));
            });
        if (!isInTrash(m_dir) &&
            (e.kind == Kind::Image || e.kind == Kind::Video)) {
            menu.addAction("👤 Force Face Test", this, [this, e] {
                QString dir = m_dir, path = e.path, name = e.name;
                qint64 mtime = e.mtime, size = e.size; Kind kind = e.kind;
                emit status("Face test " + name + " … models " +
                            (Embed::faceModelsAvailable() ? "present" : "MISSING"));
                runGlobal([this, dir, path, name, mtime, size, kind] {
                    QImage img = kind == Kind::Image
                        ? decodeImage(path, 768) : makeVideoPoster(path);
                    auto faces = img.isNull() ? QVector<Embed::Face>()
                                              : Embed::faces(img);
                    QVector<QVector<float>> embs;
                    for (auto &f : faces) if (!f.emb.isEmpty()) embs.push_back(f.emb);
                    QMetaObject::invokeMethod(this, [this, dir, path, name, mtime, size, embs] {
                        QByteArray fb("F2", 2);
                        fb.append(char(embs.size()));
                        for (const auto &v : embs) {
                            quint16 dim = quint16(v.size());
                            fb.append(reinterpret_cast<const char *>(&dim), 2);
                            for (float x : v) {
                                quint16 h = floatToHalf(x);
                                fb.append(reinterpret_cast<const char *>(&h), 2);
                            }
                        }
                        PreviewPack::appendAsyncTo(dir, ".face.pack", name, mtime, size, fb);
                        for (auto *list : {&m_entries, &m_baseEntries})
                            for (auto &en : *list)
                                if (en.path == path) {
                                    en.faceEmbs = embs; en.faceChecked = true;
                                }
                        update();
                        emit status(QString("Face test %1: %2 face(s)").arg(name).arg(embs.size()));
                    }, Qt::QueuedConnection);
                });
            });
            menu.addAction("🧠 Force Re-index (tags)", this, [this, e] {
                // Single file only, regardless of the indexing toggle.
                QString dir = m_dir, path = e.path, name = e.name;
                qint64 mtime = e.mtime, size = e.size;
                Kind kind = e.kind;
                emit status("Re-indexing " + name + " …");
                runGlobal([this, dir, path, name, mtime, size, kind] {
                    QImage img = kind == Kind::Image
                        ? decodeImage(path, g_indexDecodeSize.load())
                        : makeVideoPoster(path);
                    QVector<float> dino, clip;
                    if (!img.isNull()) {
                        dino = Embed::image(img, Embed::Model::Dino);
                        clip = Embed::image(img, Embed::Model::Clip);
                    }
                    QMetaObject::invokeMethod(this, [this, dir, path, name, mtime, size, dino, clip] {
                        if (!dino.isEmpty())
                            PreviewPack::appendAsyncTo(dir, ".embeddings-dino.pack", name,
                                                        mtime, size, embToBytes(dino));
                        if (!clip.isEmpty())
                            PreviewPack::appendAsyncTo(dir, ".embeddings-clip.pack", name,
                                                        mtime, size, embToBytes(clip));
                        for (auto *list : {&m_entries, &m_baseEntries})
                            for (auto &en : *list)
                                if (en.path == path) {
                                    if (!dino.isEmpty()) en.dinoEmb = dino;
                                    if (!clip.isEmpty()) { en.clipEmb = clip; en.adultCache = -1; }
                                }
                        update();
                        emit status(QString("Re-indexed %1: dino %2d, clip %3d%4")
                            .arg(name).arg(dino.size()).arg(clip.size())
                            .arg(clip.isEmpty()
                                ? " — CLIP FAILED (model missing/variant mismatch?)"
                                : ""));
                    }, Qt::QueuedConnection);
                });
            });
        }
        if (e.kind == Kind::Image)
            menu.addAction("Search by Crop…", this, [this, e] { searchByCrop(e.path); });
        if (m_simActive)
            menu.addAction("Clear Similarity Filter", this, [this] { clearSimilarity(); });
        if (e.isDir) {
            menu.addMenu(folderColourMenu(this, e.path, [this] {
                update();
                emit pathChanged(m_dir); // tab + pill colour refresh
            }));
            menu.addAction("Open in New Tab", this, [this, e] { emit openInNewTab(e.path); });
            QAction *rootAct = menu.addAction("👤 Face destination root");
            rootAct->setCheckable(true);
            rootAct->setChecked(faceDestRoot() == QDir::cleanPath(e.path));
            connect(rootAct, &QAction::toggled, this, [this, e](bool on) {
                setFaceDestRoot(on ? e.path : QString());
                emit status(on ? "👤 Root: " + e.name : "👤 Root cleared");
            });
        }
        menu.addAction("👤 Auto Face Sort", this, [this] { autoFaceSort(); });
        menu.addSeparator();
        menu.addAction("Copy\tCtrl+C", this, [this] { copySelected(false); });
        menu.addAction("Cut\tCtrl+X", this, [this] { copySelected(true); });
        menu.addAction("Paste\tCtrl+V", this, [this] { pasteHere(); });
        menu.addSeparator();
        if (!isInTrash(m_dir)) {
            menu.addAction("Rename…\tF2", this, [this] { renameSelected(); });
            menu.addAction("Move to Trash\tDel", this, [this] { trashSelected(); });
        }
        menu.addAction("Copy Path", this, [e] { QGuiApplication::clipboard()->setText(e.path); });
        menu.addSeparator();
        menu.addAction("Properties\tP", this, [this] {
            if (!g_previewInfo) m_preview->toggleInfo();
            m_hover = m_selected;
            showHover();
        });
        m_menuOpen = true;
        m_preview->setMenuDim(true); // preview stays, translucent
        menu.exec(globalPos);
        m_preview->setMenuDim(false);
        m_menuOpen = false;
    }
    void FileView::renameSelected() {
        if (m_selected < 0) return;
        Entry e = m_entries[m_selected];
        bool ok = false;
        QString name = QInputDialog::getText(this, "Rename", "New name:", QLineEdit::Normal,
                                             QFileInfo(e.path).fileName(), &ok);
        if (!ok || name.isEmpty() || name.contains('/') || name == "." || name == "..") return;
        QString dest = QDir(QFileInfo(e.path).absolutePath()).filePath(name);
        if (sameFilePath(e.path, dest)) return;
        if (QFile::exists(dest) || QFileInfo(dest).isSymLink()) {
            emit status("Rename failed: target exists");
            return;
        }
        QHash<QString, std::shared_ptr<PreviewPack>> packCache;
        CachedData cached = cachedDataFor(e.path, packCache);
        if (renameNoReplace(e.path, dest) == 0) {
            storeCachedData(dest, cached, packCache);
            pinboardMoved(e.path, dest);
            invalidateIndex(); refresh();
            emit status(QString("Renamed %1 → %2").arg(e.name, name));
        } else {
            emit status("Rename failed");
        }
    }
    void FileView::trashSelected() {
        QStringList paths = selectedPaths();
        QVector<UndoOp> undo;
        for (const QString &p : paths) {
            QString trashed;
            if (QFile::moveToTrash(p, &trashed) && !trashed.isEmpty())
                undo.push_back({p, trashed, false, {}, true});
        }
        pushUndo(undo);
        if (!undo.isEmpty()) { invalidateIndex(); refresh(); }
        emit status(QString("Trashed %1 of %2 — Ctrl+Z undoes")
                        .arg(undo.size()).arg(paths.size()));
    }
    // Freedesktop trash: files/ + info/<name>.trashinfo (Path= original).
    
QString FileView::trashOriginalPath(const QString &trashedPath) {
        QString info = QFileInfo(trashedPath).absolutePath() + "/../info/" +
                       QFileInfo(trashedPath).fileName() + ".trashinfo";
        QFile f(QDir::cleanPath(info));
        if (!f.open(QIODevice::ReadOnly)) return {};
        for (const QByteArray &line : f.readAll().split('\n'))
            if (line.startsWith("Path=")) {
                QString orig = QUrl::fromPercentEncoding(line.mid(5).trimmed());
                if (orig.isEmpty()) return {}; // corrupt info: nowhere
                if (QFileInfo(orig).isRelative())
                    // Spec: relative to the dir the Trash dir resides in.
                    orig = QDir::cleanPath(photonTrashFilesDir() +
                                           "/../../" + orig);
                orig = QDir::cleanPath(orig);
                // Corrupt/crafted info pointing back into Trash (or
                // /) would strand the item info-less; refuse.
                if (orig == "/" || isInTrashPath(orig)) return {};
                return orig;
            }
        return {};
    }
    void FileView::restoreSelected() {
        QStringList paths = selectedPaths();
        int done = 0;
        for (const QString &path : paths) {
            QString orig = trashOriginalPath(path);
            if (orig.isEmpty()) continue;
            QDir().mkpath(QFileInfo(orig).absolutePath());
            QString dst = orig;
            if (QFile::exists(dst) || QFileInfo(dst).isSymLink())
                dst = autoRename(orig);
            if (movePathNoOverwrite(path, dst)) {
                QFile::remove(QDir::cleanPath(
                    QFileInfo(path).absolutePath() + "/../info/" +
                    QFileInfo(path).fileName() + ".trashinfo"));
                pinboardMoved(path, dst);
                ++done;
            }
        }
        if (done) { invalidateIndex(); refresh(); }
        emit status(QString("Restored %1 of %2").arg(done).arg(paths.size()));
    }
    void FileView::emptyTrash() {
        QDir files(trashFilesDir());
        QStringList names = files.entryList(
            QDir::AllEntries | QDir::Hidden | QDir::System |
            QDir::NoDotAndDotDot);
        // Our own sidecars in Trash (older builds wrote them) are
        // not user items: don't count them, still sweep them.
        QStringList items;
        for (const QString &n : names)
            if (!isPackFile(n)) items << n;
        if (items.isEmpty()) { emit status("Trash empty"); return; }
        if (QMessageBox::question(this, "Empty Trash?",
                QString("Permanently delete %1 item(s)?").arg(items.size()))
                != QMessageBox::Yes) return;
        int done = 0;
        for (const QString &n : names) {
            if (removePathWithPerms(files.filePath(n))) {
                QFile::remove(QDir::cleanPath(trashFilesDir() +
                                              "/../info/" + n + ".trashinfo"));
                if (!isPackFile(n)) ++done;
            }
        }
        // Orphan .trashinfo (item deleted elsewhere / cut out by
        // older builds): sweep, or they accumulate forever.
        QDir info(QDir::cleanPath(trashFilesDir() + "/../info"));
        for (const QString &n : info.entryList(QDir::Files | QDir::Hidden))
            if (n.endsWith(".trashinfo") &&
                !QFile::exists(files.filePath(n.chopped(10))) &&
                !QFileInfo(files.filePath(n.chopped(10))).isSymLink())
                QFile::remove(info.filePath(n));
        invalidateIndex(); refresh();
        emit status(QString("Emptied Trash: %1 of %2 item(s)")
                        .arg(done).arg(items.size()));
    }
    void FileView::deleteSelected() {
        QStringList paths = selectedPaths();
        if (paths.isEmpty()) return;
        if (QMessageBox::question(this, "Delete permanently?",
                QString("Permanently delete %1 item(s)?").arg(paths.size()))
                != QMessageBox::Yes) return;
        int done = 0;
        for (const QString &p : paths) {
            if (!removePathWithPerms(p)) continue;
            if (QFileInfo(p).absolutePath() == trashFilesDir())
                QFile::remove(QDir::cleanPath(trashFilesDir() + "/../info/" +
                              QFileInfo(p).fileName() + ".trashinfo"));
            ++done;
        }
        if (done) { invalidateIndex(); refresh(); }
        emit status(QString("Deleted %1 of %2").arg(done).arg(paths.size()));
    }
    QStringList &FileView::clipPaths() { static QStringList p; return p; }
    bool &FileView::clipCut() { static bool c = false; return c; }
    void FileView::copySelected(bool cut) {
        QStringList paths = selectedPaths();
        if (paths.isEmpty()) return;
        clipPaths() = paths;
        clipCut() = cut;
        auto *mime = new QMimeData;
        QList<QUrl> urls;
        for (const QString &p : paths) urls << QUrl::fromLocalFile(p);
        mime->setUrls(urls);
        QGuiApplication::clipboard()->setMimeData(mime);
        emit status(QString(cut ? "Cut %1 item(s)" : "Copied %1 item(s)").arg(paths.size()));
    }
    QPair<int, int> FileView::runTransfer(const QStringList &paths, bool move, const QString &dest, const QHash<QString, int> &decisions, QVector<UndoOp> &undo, QStringList &newConflicts, bool *cancelledOut) {
        TransferProgress prog;
        // Non-modal bottom-corner panel inside the window (Dolphin-like):
        // browsing stays usable while the transfer runs.
        QWidget *win = window();
        auto *panel = new QWidget(win);
        panel->setAutoFillBackground(true);
        panel->setStyleSheet("background:palette(window);border:none;");
        auto *play = new QVBoxLayout(panel);
        play->setContentsMargins(10, 8, 10, 8);
        auto *plabel = new QLabel(QString("%1…").arg(move ? "Moving" : "Copying"), panel);
        plabel->setWordWrap(true);
        auto *pbar = new QProgressBar(panel);
        pbar->setRange(0, 0);
        auto *pcancel = new QPushButton("Cancel", panel);
        pcancel->setFocusPolicy(Qt::NoFocus);
        play->addWidget(plabel);
        play->addWidget(pbar);
        play->addWidget(pcancel, 0, Qt::AlignRight);
        panel->setFixedWidth(560);
        panel->adjustSize();
        panel->move(qMax(0, win->width() - panel->width() - 12),
                    qMax(0, win->height() - panel->height() - 40));
        connect(pcancel, &QPushButton::clicked, this,
                [&prog] { prog.cancelled = true; });
        // Progress UI only if the transfer outlives 400 ms (no popup
        // spam for instant moves): KDE notification if available,
        // in-window panel otherwise.
        KdeJobView job(&prog);
        bool uiShown = false, jobActive = false, jobPending = false;
        QElapsedTimer uiClock;
        uiClock.start();
        QTimer poll;
        connect(&poll, &QTimer::timeout, this, [&] {
            if (!uiShown && uiClock.elapsed() >= 400) {
                uiShown = true;
                jobPending = true;
                job.start(move, dest, [&](bool ok) {
                    jobPending = false;
                    jobActive = ok;
                    if (!ok) { panel->show(); panel->raise(); }
                });
            }
            if (jobActive) { job.update(); return; }
            if (!uiShown || jobPending) return;
            qint64 total = prog.totalBytes.load();
            qint64 done = prog.doneBytes.load();
            if (prog.cancelled) {
                plabel->setText("Cancelling…");
            } else if (total > 0) {
                pbar->setRange(0, 100);
                pbar->setValue(int(qMin<qint64>(done * 100 / total, 100)));
                plabel->setText(QString("%1\n%2/%3 files · %4 / %5")
                                     .arg(prog.currentName())
                                     .arg(qMin(prog.doneFiles.load(),
                                               prog.totalFiles.load()))
                                     .arg(prog.totalFiles.load())
                                     .arg(humanSize(done), humanSize(total)));
            }
        });
        poll.start(100);
        QFutureWatcher<QPair<int, int>> watcher;
        QEventLoop loop;
        connect(&watcher, &QFutureWatcher<QPair<int, int>>::finished,
                &loop, &QEventLoop::quit);
        watcher.setFuture(QtConcurrent::run(
            [paths, dest, move, &undo, decisions, &newConflicts, &prog] {
                qint64 total = 0, files = 0;
                QHash<QString, qint64> knownSizes, knownFiles;
                for (const QString &p : paths) {
                    if (prog.cancelled) break;
                    qint64 f = 0;
                    const qint64 sz = treeSize(p, &prog.cancelled, &f);
                    knownSizes.insert(QDir::cleanPath(p), sz);
                    knownFiles.insert(QDir::cleanPath(p), f);
                    total += sz;
                    files += f;
                }
                prog.totalBytes = total;
                prog.totalFiles = files;
                return transferPaths(paths, dest, !move, &undo, false, &decisions,
                                     &newConflicts, &prog, &knownSizes,
                                     &knownFiles);
            }));
        loop.exec();
        poll.stop();
        job.finish(prog.cancelled.load(), watcher.result().second);
        panel->hide();
        panel->deleteLater();
        bool cancelled = prog.cancelled.load();
        if (cancelledOut) *cancelledOut = cancelled;
        return watcher.result();
    }
    bool FileView::pastePaths(const QStringList &paths, bool move, const QString &destDir, QPair<int, int> *resultOut) {
        static bool transferActive = false; // panel is non-modal: no reentry
        if (transferActive) {
            emit status("Transfer already running");
            return false;
        }
        struct Guard {
            bool &f; bool &mine;
            ~Guard() { f = false; mine = false; }
        } guard{transferActive, m_transferActive};
        transferActive = true;
        m_transferActive = true; // closeViewAsync waits on poolsIdle()
        QString dest = destDir.isEmpty() ? m_dir : destDir;
        if (isInTrash(dest)) { // would orphan: no .trashinfo
            emit status("Trash: Restore or Delete Permanently");
            if (resultOut) *resultOut = {0, int(paths.size())};
            return false;
        }
        // Pre-scan: find every conflict BEFORE anything moves.
        QStringList conflicts;
        for (const QString &raw : paths) {
            QString src = QDir::cleanPath(raw);
            QString dst = QDir(dest).filePath(QFileInfo(src).fileName());
            if (!sameFilePath(src, dst) &&
                (QFile::exists(dst) || QFileInfo(dst).isSymLink()))
                conflicts << src;
        }
        QHash<QString, int> decisions;
        if (!conflicts.isEmpty()) {
            ConflictDialog dlg(conflicts, dest, !move, this);
            if (dlg.exec() != QDialog::Accepted) {
                emit status("Transfer cancelled — nothing moved");
                if (resultOut) *resultOut = {0, int(paths.size())};
                return false;
            }
            decisions = dlg.decisions();
        }
        QVector<UndoOp> undo;
        QStringList newConflicts;
        bool cancelled = false;
        QPair<int, int> r = runTransfer(paths, move, dest, decisions, undo,
                                        newConflicts, &cancelled);
        // Folder changed mid-transfer: new conflicts get one dialog at the
        // end (transfer already finished), never a mid-transfer pause.
        if (!cancelled && !newConflicts.isEmpty()) {
            const int n = newConflicts.size();
            ConflictDialog dlg(newConflicts, dest, !move, this);
            if (dlg.exec() == QDialog::Accepted) {
                auto d2 = dlg.decisions();
                QStringList more;
                bool cancelled2 = false;
                auto r2 = runTransfer(newConflicts, move, dest, d2, undo,
                                      more, &cancelled2);
                r.first += r2.first;
                r.second -= n;
                r.second += r2.second;
                cancelled = cancelled2;
            }
        }
        pushUndo(undo);
        for (const UndoOp &op : undo)
            if (!op.wasCopy) {
                pinboardMoved(op.src, op.dst);
                // Cut out of Trash: the item left, its info must too.
                if (QFileInfo(op.src).absolutePath() == trashFilesDir())
                    QFile::remove(QDir::cleanPath(
                        trashFilesDir() + "/../info/" +
                        QFileInfo(op.src).fileName() + ".trashinfo"));
            }
        invalidateListingCache(dest);
        for (const QString &p : paths)
            invalidateListingCache(QFileInfo(p).absolutePath());
        invalidateIndex();
        // Targeted repaint: full reload only if this pane's listing
        // actually changed; a move into a subfolder just bumps its
        // count label, icons untouched.
        bool affectsThis = dest == m_dir;
        if (move)
            for (const QString &p : paths)
                if (QFileInfo(p).absolutePath() == m_dir) affectsThis = true;
        if (affectsThis || m_searchMode) {
            refresh();
        } else if (r.first > 0) {
            // Counts are recursive: a moved folder changes an ancestor
            // by its whole file count, not 1. Mark affected folder
            // cells unknown; the count pool recounts just those,
            // icons untouched.
            QHash<QString, qint64> changed;
            // String-prefix ancestor test (all absolute): canonicalising
            // per cell would stat the whole listing on the UI thread.
            auto inside = [](const QString &child, const QString &parent) {
                return child == parent || child.startsWith(parent + "/");
            };
            const QString cleanDest = QDir::cleanPath(dest);
            QStringList srcParents;
            if (move)
                for (const QString &p : paths)
                    srcParents << QDir::cleanPath(QFileInfo(p).absolutePath());
            for (int i = 0; i < m_entries.size(); ++i) {
                Entry &e = m_entries[i];
                if (!e.isDir || e.dirCount < 0) continue;
                const QString ep = QDir::cleanPath(e.path);
                bool hit = inside(cleanDest, ep);
                if (!hit)
                    for (const QString &sp : srcParents)
                        if (inside(sp, ep)) hit = true;
                if (!hit) continue;
                e.dirCount = -1;
                e.countRequested = false;
                changed.insert(e.path, -1);
                update(cellRect(i).adjusted(-2, -2, 2, 2).intersected(rect()));
            }
            if (!changed.isEmpty()) {
                for (auto &b : m_baseEntries)
                    if (changed.contains(b.path)) {
                        b.dirCount = -1;
                        b.countRequested = false;
                    }
                requestVisibleThumbs(); // kicks count pool for unknown cells
            }
        }
        if (cancelled)
            emit status("Transfer cancelled — completed files kept, Ctrl+Z undoes");
        else
            emit status(QString("%1 %2, skipped %3 — Ctrl+Z undoes")
                            .arg(move ? "Moved" : "Copied").arg(r.first).arg(r.second));
        if (resultOut) *resultOut = r;
        return !cancelled && r.second == 0;
    }
    void FileView::pasteHere() {
        QStringList paths;
        bool cut = false;
        const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
        if (mime && mime->hasUrls()) {
            for (const QUrl &u : mime->urls())
                if (u.isLocalFile()) paths << u.toLocalFile();
            if (!paths.isEmpty()) {
                bool same = normalizedLocalPaths(paths) ==
                            normalizedLocalPaths(clipPaths());
                if (same) {
                    cut = clipCut();
                } else {
                    clipPaths().clear();
                    clipCut() = false;
                }
            }
        }
        if (paths.isEmpty()) {
            if (mime && !mime->formats().isEmpty()) {
                clipPaths().clear();
                clipCut() = false;
                emit status("Clipboard has no local files to paste");
                return;
            }
            if (!clipPaths().isEmpty()) {
                paths = clipPaths();
                cut = clipCut();
            }
        }
        if (paths.isEmpty()) return;
        QPair<int, int> result;
        bool allDone = pastePaths(paths, cut, QString(), &result);
        if (cut && allDone) {
            clipPaths().clear();
            clipCut() = false;
            const QMimeData *cur = QGuiApplication::clipboard()->mimeData();
            if (cur && cur->hasUrls()) {
                QStringList urls;
                for (const QUrl &u : cur->urls())
                    if (u.isLocalFile()) urls << u.toLocalFile();
                if (normalizedLocalPaths(urls) == normalizedLocalPaths(paths))
                    QGuiApplication::clipboard()->clear();
            }
        }
    }
    void FileView::dragEnterEvent(QDragEnterEvent *ev) {
        if (ev->mimeData()->hasUrls()) {
            m_dragOver = true; update();
            m_dragScroll.start(16);
            ev->setDropAction(ev->modifiers() & Qt::ControlModifier
                                  ? Qt::CopyAction : Qt::MoveAction);
            ev->accept();
        }
    }
    void FileView::dragMoveEvent(QDragMoveEvent *ev) {
        if (!ev->mimeData()->hasUrls()) return;
        if (!m_dragOver) { m_dragOver = true; update(); }
        ev->setDropAction(ev->modifiers() & Qt::ControlModifier
                              ? Qt::CopyAction : Qt::MoveAction);
        ev->accept();
        int i = indexAt(ev->position().toPoint());
        int target = (i >= 0 && m_entries[i].isDir) ? i : -1;
        if (target != m_dropTarget) { m_dropTarget = target; update(); }
    }
    void FileView::dragLeaveEvent(QDragLeaveEvent *) {
        m_dragScroll.stop(); m_dropTarget = -1; m_dragOver = false; update();
    }
    void FileView::trashPaths(const QStringList &paths) {
        int done = 0, skipped = 0;
        m_lastTrashed.clear();
        QVector<UndoOp> undo;
        for (const QString &p : paths) {
            if (isInTrashPath(p)) { ++skipped; continue; } // already there
            QString trashed;
            if (QFile::moveToTrash(p, &trashed)) {
                ++done; m_lastTrashed << trashed;
                if (!trashed.isEmpty())
                    undo.push_back({p, trashed, false, {}, true});
            } else ++skipped;
            invalidateListingCache(QFileInfo(p).absolutePath());
        }
        pushUndo(undo);
        invalidateListingCache(trashFilesDir());
        invalidateIndex();
        if (isInTrash(m_dir)) refresh();
        emit status(skipped ? QString("Trashed %1, skipped %2 — Ctrl+Z undoes").arg(done).arg(skipped)
                            : QString("Trashed %1 — Ctrl+Z undoes").arg(done));
    }
    // Shared by pane drop and drop-onto-tab: move (Ctrl copies)
    // into dest; Trash dest trashes properly with .trashinfo.
    
void FileView::dropPathsTo(const QStringList &paths, bool copy, const QString &dest) {
        if (paths.isEmpty() || dest.isEmpty()) return;
        if (isInTrash(dest)) { trashPaths(paths); return; }
        invalidateListingCache(dest);
        for (const QString &p : paths)
            invalidateListingCache(QFileInfo(p).absolutePath());
        pastePaths(paths, !copy, dest);
    }
    void FileView::dropEvent(QDropEvent *ev) {
        m_dragScroll.stop();
        m_dragOver = false;
        QStringList paths;
        for (const QUrl &u : ev->mimeData()->urls()) if (u.isLocalFile()) paths << u.toLocalFile();
        bool copy = ev->modifiers() & Qt::ControlModifier;
        QString dest = m_dir;
        int i = indexAt(ev->position().toPoint());
        if (i >= 0 && m_entries[i].isDir && !paths.contains(m_entries[i].path))
            dest = m_entries[i].path;
        m_dropTarget = -1;
        update();
        dropPathsTo(paths, copy, dest);
        ev->setDropAction(copy ? Qt::CopyAction : Qt::MoveAction);
        ev->accept();
    }
    void FileView::setSimilarityImage(const QImage &imgIn, const QString &path) {
        ensureEmbedWarmup();
        emit status("Preparing similarity reference…");
        const quint64 gen = ++m_simGen;
        m_queryPool.start([this, imgIn, path, gen] {
            // Region can be 1600px; models take 224/256 and the
            // descriptor 32 -- full-size convert+scale in every
            // preprocess was pure wait.
            QImage img = imgIn;
            if (qMax(img.width(), img.height()) > 512)
                img = img.scaled(512, 512, Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation);
            SimDesc desc = simDescriptor(img, colorHistogram(img));
            // CLIP first, filter lands; Dino (ViT-B, the slow one)
            // refines after. Sequential Dino+CLIP before any
            // result was the select-drag -> filter lag, worst when
            // models had unloaded and reload from HDD.
            QVector<float> clip = Embed::image(img, Embed::Model::Clip);
            QMetaObject::invokeMethod(this,
                [this, path, img, desc, clip, gen] {
                if (gen != m_simGen) return;
                m_simRefPath = path;
                m_simDesc = desc;
                m_simDino.clear();
                m_simClip = clip;
                m_simActive = true;
                emit similarityChanged(path, QPixmap::fromImage(img));
                applyFilters();
            }, Qt::QueuedConnection);
            QVector<float> dino = Embed::image(img, Embed::Model::Dino);
            if (dino.isEmpty()) return;
            QMetaObject::invokeMethod(this, [this, dino, gen] {
                if (gen != m_simGen || !m_simActive) return;
                m_simDino = dino;
                applyFilters(); // refined ranking
            }, Qt::QueuedConnection);
        });
    }
    void FileView::searchByCrop(const QString &path) {
        m_queryPool.start([this, path] {
            QImage img = decodeImage(path, 1024);
            QMetaObject::invokeMethod(this, [this, path, img] {
                if (img.isNull()) { emit status("No image for crop search"); return; }
                QDialog dlg(this);
                dlg.setWindowTitle("Drag a region — search by crop");
                auto *label = new CropLabel(img, &dlg);
                auto *lay = new QVBoxLayout(&dlg);
                lay->addWidget(label);
                auto *hint = new QLabel("Drag a rectangle around the thing you want more of.", &dlg);
                lay->addWidget(hint);
                connect(label, &CropLabel::cropped, &dlg, [this, path, &dlg](const QImage &crop) {
                    setSimilarityImage(crop, path);
                    dlg.accept();
                });
                dlg.exec();
            }, Qt::QueuedConnection);
        });
    }
    void FileView::setSimilarityRef(const QString &path) {
        ++m_simGen; // supersede any in-flight region search
        ensureEmbedWarmup();
        emit status("Preparing similarity reference…");
        m_queryPool.start([this, path] {
            QImage img = decodeImage(path, 512);
            if (img.isNull()) img = makeVideoPoster(path);
            if (img.isNull()) {
                QMetaObject::invokeMethod(this, [this] {
                    emit status("No preview for similarity reference");
                }, Qt::QueuedConnection);
                return;
            }
            SimDesc desc = simDescriptor(img, colorHistogram(img));
            QVector<float> dino = Embed::image(img, Embed::Model::Dino);
            QVector<float> clip = Embed::image(img, Embed::Model::Clip);
            QMetaObject::invokeMethod(this, [this, path, img, desc, dino, clip] {
                m_simRefPath = path;
                m_simDesc = desc;
                m_simDino = dino;
                m_simClip = clip;
                m_simActive = true;
                emit similarityChanged(path, QPixmap::fromImage(img));
                applyFilters();
            }, Qt::QueuedConnection);
        });
    }
    void FileView::clearSimilarity() {
        ++m_simGen;
        m_simActive = false; m_simRefPath.clear();
        emit similarityChanged(QString(), QPixmap());
        applyFilters();
    }
    bool FileView::similarityActive() const { return m_simActive; }
    void FileView::stopIndexing() {
        m_embIndexing = false;
        ++m_embGen;
        m_embPool.clear();
        m_facePool.clear();
        m_embPending = 0;
        m_embScanDir.clear();
        m_embScanComplete = false;
        m_embDone = m_embTotal = 0;
        emit embedProgress(-2, -2);
    }
    void FileView::indexTree() {
        if (isInTrash(m_dir)) return; // never write packs in Trash
        QString root = m_dir;
        emit status("Indexing tree under " + root + " …");
        auto *watcher = new QFutureWatcher<QString>(this);
        connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
            emit status(watcher->result());
            watcher->deleteLater();
            invalidateIndex();
            queueEmbeddings();
        });
        watcher->setFuture(QtConcurrent::run([root] {
            { QMutexLocker l(&g_treeMutex);
              g_treeActive = true; g_treeDir = root; g_treeDone = 0; }
            int folders = 0, done = 0, skipped = 0;
            QVector<QString> stack{root};
            while (!stack.isEmpty()) {
                QString dir = stack.takeLast();
                const bool allowed = folderIndexingAllowed(dir);
                if (!allowed) ++skipped; else ++folders;
                { QMutexLocker l(&g_treeMutex); g_treeDir = dir; }
                PreviewPack dinoPack, clipPack, ocrPack, thumbPack;
                if (allowed) {
                    dinoPack.load(dir, ".embeddings-dino.pack");
                    clipPack.load(dir, ".embeddings-clip.pack");
                    ocrPack.load(dir, ".ocr.pack");
                    thumbPack.load(dir);
                }
                const bool dinoAvail = downloadedVariantMatches(true) &&
                                       Embed::modelAvailable(Embed::Model::Dino);
                const bool clipAvail = downloadedVariantMatches(false) &&
                                       Embed::modelAvailable(Embed::Model::Clip);
                const bool ocrAvail = tesseractAvailable();
                for (const QFileInfo &fi : QDir(dir).entryInfoList(
                         QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDir::NoSort)) {
                    if (isPackFile(fi.fileName())) continue;
                    if (fi.isDir() && !fi.isSymLink()) { stack.push_back(fi.filePath()); continue; }
                    if (!allowed) continue; // still descended above
                    Kind kind = kindOf(fi.fileName(), false);
                    if (kind != Kind::Image && kind != Kind::Video) continue;
                    qint64 mt = fi.lastModified().toSecsSinceEpoch();
                    bool needDino = dinoAvail && !dinoPack.has(fi.fileName(), mt, fi.size());
                    bool needClip = clipAvail && !clipPack.has(fi.fileName(), mt, fi.size());
                    bool needOcr = ocrAvail && kind == Kind::Image &&
                                   !ocrPack.has(fi.fileName(), mt, fi.size());
                    if (!needDino && !needClip && !needOcr) { ++skipped; continue; }
                    QImage img;
                    if (kind == Kind::Image) img = decodeImage(fi.filePath(), g_indexDecodeSize.load());
                    else {
                        QImage poster = thumbPack.readThumb(fi.fileName(), mt, fi.size());
                        if (!poster.isNull()) img = poster;
                    }
                    if (!img.isNull() && needDino) {
                        auto v = Embed::image(img, Embed::Model::Dino);
                        if (!v.isEmpty())
                            PreviewPack::appendAsyncTo(dir, ".embeddings-dino.pack",
                                fi.fileName(), mt, fi.size(), embToBytes(v));
                    }
                    if (!img.isNull() && needClip) {
                        auto v = Embed::image(img, Embed::Model::Clip);
                        if (!v.isEmpty())
                            PreviewPack::appendAsyncTo(dir, ".embeddings-clip.pack",
                                fi.fileName(), mt, fi.size(), embToBytes(v));
                    }
                    if (needOcr) {
                        QString ocr = ocrImage(fi.filePath());
                        if (ocr.isEmpty()) ocr = " ";
                        PreviewPack::appendAsyncTo(dir, ".ocr.pack",
                            fi.fileName(), mt, fi.size(), ocr.toUtf8());
                    }
                    ++done;
                    { QMutexLocker l(&g_treeMutex); g_treeDone = done; }
                    if ((!img.isNull() && (needDino || needClip)) || needOcr)
                        if (g_indexPauseMs.load() > 0) QThread::msleep(g_indexPauseMs.load());
                }
            }
            { QMutexLocker l(&g_treeMutex); g_treeActive = false; g_treeDir.clear(); }
            return QString("Tree indexed: %1 folders, %2 files processed, %3 already done")
                .arg(folders).arg(done).arg(skipped);
        }));
    }
    void FileView::relinkPinboard(const QString &name) {
        // Other tools moved files: find by size + sha256 under home,
        // update JSON. Was: one full-home walk + hash pass PER missing
        // item on the global pool (starving thumbs/listings), always
        // for "default", and reopening re-triggered it -- Pinboard
        // appeared to hang forever. Now: one walk total, dedicated
        // 1-thread pool, no .cache descent, correct board.
        static QThreadPool *pool = [] {
            auto *p = new QThreadPool;
            p->setMaxThreadCount(1);
            return p;
        }();
        static QMutex inFlightMutex;
        static QSet<QString> inFlight;
        {
            QMutexLocker lock(&inFlightMutex);
            if (inFlight.contains(name)) return; // walk already queued/running
            inFlight.insert(name);
        }
        auto inFlightGuard = std::shared_ptr<void>(nullptr, [name](void *) {
            QMutexLocker lock(&inFlightMutex);
            inFlight.remove(name);
        });
        auto *watcher = new QFutureWatcher<int>(this);
        connect(watcher, &QFutureWatcher<int>::finished, this,
                [this, watcher, name] {
            int fixed = watcher->result();
            watcher->deleteLater();
            if (fixed > 0 && m_pinboardName == name) {
                emit status(QString("Pinboard: relinked %1 moved files by hash")
                                .arg(fixed));
                openPinboard(name, false); // no relink loop
            }
        });
        watcher->setFuture(QtConcurrent::run(pool, [name, inFlightGuard] {
            QJsonArray items = loadPinboard(name);
            QHash<qint64, QVector<QPair<QString, QString>>> want; // size -> (old,hash)
            for (const QJsonValue &v : items) {
                QJsonObject o = v.toObject();
                QString oldPath = o["path"].toString();
                if (QFile::exists(oldPath)) continue;
                qint64 size = o["size"].toVariant().toLongLong();
                QString sha = o["sha256"].toString();
                if (size <= 0 || sha.isEmpty()) continue;
                want[size].push_back({oldPath, sha});
            }
            if (want.isEmpty()) return 0;
            QVector<QPair<QString, QString>> fixes;
            QVector<QString> stack{QDir::homePath()};
            while (!stack.isEmpty() && !want.isEmpty()) {
                QString dir = stack.takeLast();
                for (const QFileInfo &fi : QDir(dir).entryInfoList(
                         QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
                         QDir::NoSort)) {
                    if (fi.isDir() && !fi.isSymLink()) {
                        if (fi.fileName() != ".cache")
                            stack.push_back(fi.filePath());
                    } else if (want.contains(fi.size())) {
                        auto &cands = want[fi.size()];
                        QString hash;
                        for (int i = 0; i < cands.size(); ++i) {
                            if (hash.isEmpty()) hash = fileSha256(fi.filePath());
                            if (hash == cands[i].second) {
                                fixes.push_back({cands[i].first, fi.filePath()});
                                cands.removeAt(i);
                                break;
                            }
                        }
                        if (cands.isEmpty()) want.remove(fi.size());
                    }
                }
            }
            if (fixes.isEmpty()) return 0;
            QMutexLocker lock(&pinboardMutex());
            QJsonArray cur = loadPinboard(name);
            int fixed = 0;
            for (int i = 0; i < cur.size(); ++i) {
                QJsonObject o = cur[i].toObject();
                for (const auto &fx : fixes)
                    if (o["path"].toString() == fx.first) {
                        o["path"] = fx.second;
                        cur[i] = o;
                        ++fixed;
                        break;
                    }
            }
            if (fixed) savePinboard(cur, name);
            return fixed;
        }));
    }
    QString FileView::pinboardName() const { return m_pinboardName; }
    const QVector<Entry> &FileView::entriesSnapshot() const { return m_baseEntries; }
    qint64 FileView::sharedThumbBytes() {
        return sharedThumbsOff() ? 0 : sharedThumbs().bytes;
    }
    void FileView::seedSharedThumbKeys(QSet<qint64> &seenPix) {
        if (sharedThumbsOff()) return;
        for (const QPixmap &p : sharedThumbs().cache)
            seenPix.insert(p.cacheKey());
    }
    qint64 FileView::memoryBytes(QSet<qint64> &seenPix,
                                 QSet<const void *> &seenVec) const {
        qint64 bytes = 0;
        auto pix = [&](const QPixmap &p) {
            if (p.isNull() || seenPix.contains(p.cacheKey())) return;
            seenPix.insert(p.cacheKey());
            bytes += qint64(p.width()) * p.height() * 4;
        };
        auto vec = [&](const QVector<float> &v) {
            if (v.isEmpty() || seenVec.contains(v.constData())) return;
            seenVec.insert(v.constData());
            bytes += qint64(v.size()) * 4;
        };
        for (const QVector<Entry> *list : {&m_entries, &m_baseEntries})
            for (const Entry &e : *list) {
                bytes += 512;
                pix(e.thumb); pix(e.cellCache); pix(e.labelCache);
                vec(e.dinoEmb); vec(e.clipEmb);
                for (const auto &f : e.faceEmbs) vec(f);
                if (!e.colorHist.isEmpty() &&
                    !seenVec.contains(e.colorHist.constData())) {
                    seenVec.insert(e.colorHist.constData());
                    bytes += e.colorHist.size() * 4;
                }
                // OCR QStrings are implicit-shared across the
                // two lists and duplicate children: count once.
                if (!e.ocrText.isEmpty() &&
                    !seenVec.contains(e.ocrText.constData())) {
                    seenVec.insert(e.ocrText.constData());
                    bytes += e.ocrText.size() * 2;
                }
            }
        return bytes;
    }
    void FileView::setPersonEmb(const QVector<float> &e) { m_personEmb = e; }
    QVector<float> FileView::personEmb() const { return m_personEmb; }
    void FileView::forceRescan() { m_embLoadedDir.clear(); m_embScanComplete = false; m_embIndexing = false; queueEmbeddings(); }
    // Stage 2 (idle/deep): sample video frames every ~5s for faces.
    // Stage 1 is the poster frame during normal indexing.
    
void FileView::deepFaceScanVideos() {
        QVector<Entry> videos;
        for (const Entry &e : m_baseEntries)
            if (e.kind == Kind::Video) videos.push_back(e);
        if (videos.isEmpty()) { emit status("No videos in folder"); return; }
        emit status(QString("Deep face scan: %1 video(s), frame every 5s…").arg(videos.size()));
        QString dir = m_dir;
        runGlobal([this, dir, videos] {
            int done = 0;
            for (const Entry &e : videos) {
                // Tab closed: stop instead of scanning hidden
                // for minutes (scroll bumps generation, so key
                // on m_closing, not generation).
                if (m_closing.load()) return;
                QByteArray jpg = runCapture("ffmpeg",
                    {"-v","quiet","-threads","1","-i",e.path,
                     "-vf","fps=1/5,scale=640:-2","-f","image2pipe",
                     "-vcodec","mjpeg","-q:v","5","-"},
                    600000, 256 * 1024 * 1024);
                QVector<QVector<float>> embs = e.faceEmbs;
                int frames = 0;
                for (int i = 0; i + 1 < jpg.size();) {
                    int soi = jpg.indexOf("\xff\xd8", i);
                    if (soi < 0) break;
                    int eoi = jpg.indexOf("\xff\xd9", soi + 2);
                    if (eoi < 0) break;
                    QImage img = QImage::fromData(
                        jpg.mid(soi, eoi + 2 - soi), "JPEG");
                    i = eoi + 2;
                    if (img.isNull()) continue;
                    ++frames;
                    for (const auto &f : Embed::faces(img)) {
                        if (f.emb.isEmpty()) continue;
                        bool known = false;
                        for (const auto &v : embs)
                            if (Embed::cosine(f.emb, v) > 0.45f) known = true;
                        if (!known) embs.push_back(f.emb);
                    }
                    QThread::msleep(50); // idle-friendly
                }
                QByteArray fb("F2", 2);
                fb.append(char(qMin(255, int(embs.size()))));
                for (const auto &v : embs) {
                    quint16 dim = quint16(v.size());
                    fb.append(reinterpret_cast<const char *>(&dim), 2);
                    for (float x : v) {
                        quint16 h = floatToHalf(x);
                        fb.append(reinterpret_cast<const char *>(&h), 2);
                    }
                }
                PreviewPack::appendAsyncTo(dir, ".face.pack", e.name,
                                           e.mtime, e.size, fb);
                ++done;
                QMetaObject::invokeMethod(this, [this, e, embs, frames, done, total = videos.size()] {
                    for (auto *list : {&m_entries, &m_baseEntries})
                        for (auto &en : *list)
                            if (en.path == e.path) {
                                en.faceEmbs = embs; en.faceChecked = true;
                            }
                    update();
                    emit status(QString("Deep face scan %1/%2: %3 — %4 frame(s), %5 person(s)")
                        .arg(done).arg(total).arg(e.name).arg(frames).arg(embs.size()));
                }, Qt::QueuedConnection);
            }
        });
    }
    void FileView::setVirtualEntries(const QVector<Entry> &entries, const QString &label) {
        m_displayLabel = label;
        m_entries = entries;
        m_baseEntries = entries;
        m_searchMode = true;
        m_selected = m_entries.isEmpty() ? -1 : 0;
        m_selection.clear();
        if (m_selected >= 0) m_selection.insert(0);
        m_offset = 0;
        updateScroll(); update();
        requestVisibleThumbs();
        emit pathChanged(label);
    }
    void FileView::openPinboard(const QString &name, bool allowRelink) {
        // Stat items on a worker: a stale path on a dead FUSE mount
        // must not freeze the GUI. Token bump stops the addTab(home)
        // listing from overwriting the board when it lands.
        m_pinboardName = name;
        int token = ++m_loadToken;
        m_entries.clear();
        m_baseEntries.clear();
        m_selected = -1;
        m_selection.clear();
        m_offset = 0;
        updateScroll(); update();
        emit status("Pinboard: loading " + name + " …");
        struct Loaded { QVector<Entry> entries; int missing = 0; };
        auto *watcher = new QFutureWatcher<Loaded>(this);
        connect(watcher, &QFutureWatcher<Loaded>::finished, this,
                [this, watcher, name, token, allowRelink] {
            Loaded loaded = watcher->result();
            watcher->deleteLater();
            if (token != m_loadToken || m_pinboardName != name) return;
            m_entries = loaded.entries;
            m_baseEntries = m_entries;
            m_searchMode = true; // virtual listing, no sidecar writes
            m_selected = m_entries.isEmpty() ? -1 : 0;
            m_selection.clear();
            if (m_selected >= 0) m_selection.insert(0);
            m_offset = 0;
            updateScroll(); update();
            requestVisibleThumbs();
            if (loaded.missing > 0 && allowRelink) relinkPinboard(name);
            emit status(QString("Pinboard: %1 items%2 — %3")
                            .arg(m_entries.size())
                            .arg(loaded.missing ? QString(", %1 missing (hash relink pending)").arg(loaded.missing) : "")
                            .arg(pinboardDir() + "/" + name + ".json"));
            emit pathChanged("📌 " + name);
        });
        watcher->setFuture(QtConcurrent::run([name] {
            Loaded loaded;
            for (const QJsonValue &v : loadPinboard(name)) {
                QString path = v.toObject()["path"].toString();
                QFileInfo fi(path);
                if (!fi.exists()) { ++loaded.missing; continue; }
                Entry e;
                e.path = path; e.name = fi.fileName(); e.isDir = fi.isDir();
                e.size = fi.size(); e.mtime = fi.lastModified().toSecsSinceEpoch();
                e.kind = kindOf(e.name, e.isDir);
                ensureFilterMeta(e);
                loaded.entries.push_back(e);
            }
            return loaded;
        }));
    }
    void FileView::findDuplicates() {
        QVector<Entry> entries = m_baseEntries;
        emit status("Finding duplicates…");
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        m_dupCancel = cancel;
        auto *watcher = new QFutureWatcher<QHash<QString, int>>(this);
        connect(watcher, &QFutureWatcher<QHash<QString, int>>::finished,
                this, [this, watcher, entries, cancel] {
            watcher->deleteLater();
            if (cancel->load()) { emit status("Duplicate search cancelled"); return; }
            m_dupGroup = watcher->result();
            QSet<int> groups;
            for (int g : m_dupGroup) groups.insert(g);
            emit status(groups.isEmpty()
                ? "No duplicates found (folder must be indexed)"
                : QString("Duplicates: %1 groups, %2 files (clear filter to exit)")
                      .arg(groups.size()).arg(m_dupGroup.size()));
            applyFilters();
            if (!m_dupGroup.isEmpty()) emit duplicatesReady(m_dupGroup, entries);
        });
        watcher->setFuture(QtConcurrent::run(
            [entries, cancel] { return findDuplicateGroups(entries, cancel.get()); }));
    }
    void FileView::compactPack() {
        if (isInTrash(m_dir)) return;
        // Rewrite .photon.pack keeping only the latest record per key.
        if (m_compacting) {
            emit status("Pack compaction already running");
            return;
        }
        m_compacting = true;
        QString dir = m_dir;
        QString path = dir + "/" + kPackName;
        emit status("Compacting preview pack…");
        auto *watcher = new QFutureWatcher<QPair<bool, QString>>(this);
        connect(watcher, &QFutureWatcher<QPair<bool, QString>>::finished, this,
                [this, watcher, dir] {
                    auto result = watcher->result();
                    watcher->deleteLater();
                    m_compacting = false;
                    if (result.first && dir == m_dir) {
                        QMutexLocker lock(&m_packMutex);
                        m_pack.load(dir);
                    }
                    emit status(result.second);
                });
        watcher->setFuture(QtConcurrent::run(
            [path] { return compactPackFile(path); }));
    }
    void FileView::regeneratePreviews(bool textOnly) {
        int n = 0;
        {
            auto &st = sharedThumbs();
            for (const QString &k : st.cache.keys())
                for (const auto &e : m_entries)
                    if (k.startsWith(e.path + QChar(0x1f))) {
                        auto it = st.cache.find(k);
                        st.bytes -= qint64(it->width()) * it->height() * 4;
                        st.cache.erase(it);
                        st.order.removeAll(k);
                        break;
                    }
        }
        for (auto &e : m_entries) {
            if (textOnly && e.kind != Kind::Text) continue;
            if (e.kind == Kind::Other) continue;
            m_forceRegen.insert(e.path);
            e.thumb = QPixmap();
            e.tintCached = false;
            e.thumbRequested = false;
            e.colorKnown = false;
            ++n;
        }
        for (auto &e : m_baseEntries) {
            if (textOnly && e.kind != Kind::Text) continue;
            e.thumb = QPixmap(); e.tintCached = false; e.thumbRequested = false; e.colorKnown = false;
        }
        ++m_generation;
        update();
        requestVisibleThumbs();
        emit status(QString("Regenerating %1 previews…").arg(n));
    }
    void FileView::smoothPage(int dir) {
        int page = qMax(120, height() - 80);
        if (!m_scrollAnim.isActive()) {
            m_scrollTarget = m_offset;
            m_scrollVel = 0;
            m_scrollAnim.start(16);
        }
        m_scrollTarget = qBound(0.0, m_scrollTarget + dir * page,
                                double(m_scroll->maximum()));
    }
    void FileView::closePreviewIfAny() { m_hoverTimer.stop(); closeAnyPreview(); }
    void FileView::resetPreviewState() { // bounds/fill toggle: clean slate
        m_hoverTimer.stop(); m_hover = -1;
        m_folderPreviewDir.clear(); m_folderFiles.clear();
        if (previewOwner() == this) previewOwner() = nullptr;
        if (m_preview) m_preview->closePreview(); // regardless of owner
    }
    void FileView::modifierReleased() {
        QPoint pos = mapFromGlobal(QCursor::pos());
        if (!rect().contains(pos)) return;
        int i = indexAt(pos);
        if (i >= 0 && true) {
            m_hover = i;
            update();
            showHover();
        }
    }
    FileView *FileView::previewOwnerView() { return previewOwner(); }
    HoverPreview *FileView::previewPtr() const { return m_preview.data(); }
    // --test-transfer helpers
    
bool FileView::selectPath(const QString &path) {
        for (int i = 0; i < m_entries.size(); ++i)
            if (m_entries[i].path == path) { setSingleSelection(i); return true; }
        return false;
    }
    FileView::ScrollAnchor FileView::scrollAnchor() const {
        ScrollAnchor a;
        a.offset = m_offset;
        int colsN = m_grid ? cols() : 1;
        int row = qMax(0, (m_offset - barHeight() - 2) / cellH());
        a.index = row * colsN;
        a.intra = m_offset - (barHeight() + 2 + row * cellH());
        return a;
    }
    int FileView::scrollOffset() const { return m_offset; }
    void FileView::restoreScrollAnchor(const ScrollAnchor &a) {
        if (m_entries.isEmpty()) { // listing not landed yet
            m_pendingAnchor = a;
            m_hasPendingAnchor = true;
            m_offset = a.offset;
            return;
        }
        int colsN = m_grid ? cols() : 1;
        int row = qBound(0, a.index, int(m_entries.size()) - 1) / colsN;
        updateScroll();
        m_scroll->setValue(qBound(0, barHeight() + 2 + row * cellH() +
                                         a.intra,
                                  m_scroll->maximum()));
    }
    qint64 FileView::entryDirCount(const QString &path) const {
        for (const Entry &e : m_entries)
            if (e.path == path) return e.dirCount;
        return -2;
    }
    qint64 FileView::entrySize(const QString &path) const {
        for (const Entry &e : m_entries)
            if (e.path == path) return e.size;
        return -2;
    }
    qint64 FileView::entryMtime(const QString &path) const {
        for (const Entry &e : m_entries)
            if (e.path == path) return e.mtime;
        return -2;
    }
    int FileView::selectPathsForTest(const QStringList &paths) {
        m_selection.clear();
        for (int i = 0; i < m_entries.size(); ++i)
            if (paths.contains(m_entries[i].path)) {
                m_selection.insert(i); m_selected = i; m_anchor = i;
            }
        return m_selection.size();
    }
    QStringList FileView::selectedPathsForTest() const { return selectedPaths(); }
    void FileView::trashSel() { trashSelected(); }
    void FileView::restoreSel() { restoreSelected(); }
    void FileView::deleteSel() { deleteSelected(); }
    void FileView::emptyTrashNow() { emptyTrash(); }
    QStringList FileView::dropForTest(const QStringList &paths) {
        QMimeData mime;
        QList<QUrl> urls;
        for (const QString &p : paths) urls << QUrl::fromLocalFile(p);
        mime.setUrls(urls);
        QDropEvent ev(QPointF(width() - 20, height() - 20),
                      Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        dropEvent(&ev);
        return m_lastTrashed;
    }
    QString FileView::trashOrig(const QString &p) { return trashOriginalPath(p); }
    void FileView::focusHovered(bool unionSplit) {
        if (m_preview->isActive() && !m_folderPreviewDir.isEmpty() &&
            !m_folderFiles.isEmpty()) {
            int fi2 = (m_folderIdx % m_folderFiles.size() +
                       m_folderFiles.size()) % m_folderFiles.size();
            QString p = m_folderFiles[fi2];
            QFileInfo qfi(p);
            Entry inner;
            inner.name = qfi.fileName(); inner.path = p;
            inner.isDir = false; inner.size = qfi.size();
            inner.mtime = qfi.lastModified().toSecsSinceEpoch();
            inner.kind = kindOf(inner.name, false);
            emit focusRequested(inner);
            return;
        }
        int idx = m_hover >= 0 ? m_hover : m_selected;
        // Space: this pane's selection only. Shift+Space: union
        // both split panes (compare similar folders). Focused is
        // not selected: focusing never changes the selection.
        if (!m_selection.isEmpty() &&
            (m_hover < 0 || m_selection.contains(idx))) {
            QVector<Entry> entries = selectedEntries();
            if (!entries.isEmpty() && (unionSplit || entries.size() > 1)) {
                emit focusMultiRequested(entries, unionSplit);
                return;
            }
            if (!entries.isEmpty()) {
                emit focusRequested(entries.first());
                return;
            }
        }
        if (unionSplit) { // no selection here; other pane may have one
            emit focusMultiRequested({}, true);
            return;
        }
        if (idx >= 0 && idx < m_entries.size())
            emit focusRequested(m_entries[idx]);
    }
    bool FileView::previewKey(int key, Qt::KeyboardModifiers mods) {
        bool arrow = key == Qt::Key_Right || key == Qt::Key_Left ||
                     key == Qt::Key_Up || key == Qt::Key_Down;
        if (!m_preview->isActive()) {
            // Arrow during hover dwell/decode on a folder: show
            // now and apply the step, never drop the key.
            if (!arrow || m_hover < 0 || m_hover >= m_entries.size() ||
                m_entries[m_hover].kind != Kind::Dir)
                return false;
            m_hoverTimer.stop();
            showHover();
            if (!m_preview->isActive()) return false;
        }
        if (previewOwner() != this) return false;
        if (key == Qt::Key_Space) {
            focusHovered(mods & Qt::ShiftModifier); return true;
        }
        if (key == Qt::Key_Right) { stepHover(1); return true; }
        if (key == Qt::Key_Left) { stepHover(-1); return true; }
        if (!m_folderPreviewDir.isEmpty()) {
            if (key == Qt::Key_Up) { stepHover(-10); return true; }
            if (key == Qt::Key_Down) { stepHover(10); return true; }
        }
        if (key == Qt::Key_Escape) { m_preview->closePreview(); return true; }
        if (key == Qt::Key_P) { m_preview->toggleInfo(); return true; }
        if (key == Qt::Key_Q || key == Qt::Key_W || key == Qt::Key_E || key == Qt::Key_I) {
            m_preview->transformPreview(key); return true;
        }
        if (key == Qt::Key_M && (mods & Qt::AltModifier) &&
            m_preview->isVideo()) {
            m_preview->toggleMute(); return true;
        }
        // [ ] scrub fallback (KWin eats Alt+wheel for opacity on
        // some setups); { } = Shift, bigger step.
        if (key == Qt::Key_BracketLeft) { m_preview->altWheel(120, false); return true; }
        if (key == Qt::Key_BracketRight) { m_preview->altWheel(-120, false); return true; }
        if (key == Qt::Key_BraceLeft) { m_preview->altWheel(120, true); return true; }
        if (key == Qt::Key_BraceRight) { m_preview->altWheel(-120, true); return true; }
        return false;
    }
    void FileView::decPending(std::atomic<int> &c) {
        int v = c.load();
        while (v > 0 && !c.compare_exchange_weak(v, v - 1)) {}
    }
    bool &FileView::anyDragging() { static bool d = false; return d; }
    QVector<Entry> FileView::selectedEntries() const {
        QVector<Entry> out;
        QVector<int> idx(m_selection.begin(), m_selection.end());
        std::sort(idx.begin(), idx.end());
        for (int i : idx)
            if (i >= 0 && i < m_entries.size()) out.push_back(m_entries[i]);
        return out;
    }
    QStringList FileView::selectedPaths() const {
        QStringList out;
        QVector<int> idx(m_selection.begin(), m_selection.end());
        std::sort(idx.begin(), idx.end());
        for (int i : idx) if (i >= 0 && i < m_entries.size()) out << m_entries[i].path;
        if (out.isEmpty() && m_selected >= 0) out << m_entries[m_selected].path;
        return out;
    }
    void FileView::setSingleSelection(int i) {
        m_selected = i; m_anchor = i;
        m_selection.clear();
        if (i >= 0) m_selection.insert(i);
    }
