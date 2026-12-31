#include "photon_internal.h"

    void MainWindow::hoverFile(const QString &path) { view()->hoverPath(path); }
    FocusOverlay *MainWindow::ensureFocusOverlay() {
        if (!m_focus) {
            m_focus = new FocusOverlay(this); // covers whole window
            connect(m_focus, &FocusOverlay::regionSearch, this,
                    [this](const QImage &region, const QString &path) {
                        view()->setSimilarityImage(region, path);
                    });
            connect(m_focus, &FocusOverlay::cropSearchRequested, this,
                    [this](const QString &path) {
                        view()->searchByCrop(path);
                    });
            connect(m_focus, &FocusOverlay::closed, this, [this] {
                updatePills(); // pills back after focus
                if (view()) view()->setFocus();
            });
        }
        return m_focus;
    }
    void MainWindow::focusFile(const QString &path) {
        Entry e; e.path = path; e.name = QFileInfo(path).fileName();
        e.kind = kindOf(e.name, false);
        ensureFocusOverlay()->openFocus(e);
    }
    FocusOverlay *MainWindow::focusOverlay() const { return m_focus; }
    QuickEditOverlay *MainWindow::ensureQuickEdit() {
        if (!m_quickEdit) {
            m_quickEdit = new QuickEditOverlay(this);
            connect(m_quickEdit, &QuickEditOverlay::closed, this,
                    [this](const QString &dup, bool kept) {
                        updatePills();
                        QString dir = QFileInfo(dup).absolutePath();
                        forEachView([&](FileView *fv) {
                            if (fv->dir() == dir) fv->refresh();
                        });
                        if (view()) view()->setFocus();
                        if (!kept) return;
                        // Listing reloads async: select the
                        // duplicate once it lands.
                        QPointer<FileView> v = view();
                        auto *timer = new QTimer(this);
                        int tries = 0;
                        connect(timer, &QTimer::timeout, this,
                                [timer, v, dup, tries]() mutable {
                                    if (!v || v->selectPath(dup) ||
                                        ++tries > 40) {
                                        timer->stop();
                                        timer->deleteLater();
                                    }
                                });
                        timer->start(100);
                    });
        }
        return m_quickEdit;
    }
    // Palette above its button, clamped inside the app window
    // (button sits at the pane's right edge: unclamped it stuck
    // out of the window/screen and got cut off).
    
ColorPopup *MainWindow::ensureColorPopup() {
        if (m_colorPopup) return m_colorPopup;
        m_colorPopup = new ColorPopup(this);
        connect(m_colorPopup, &ColorPopup::colorChosen, this,
                [this](int bucket, const QString &name, const QColor &col) {
                    m_colorBucket = bucket;
                    m_colorName = name;
                    m_colorBtn->setChecked(true);
                    m_colorBtn->setText("🎨 " + name);
                    QString css = bucket == 15
                        ? QString("background:qconicalgradient(cx:0.5,cy:0.5,"
                                  "stop:0 #fff,stop:0.25 #fff,stop:0.25 #bbb,"
                                  "stop:0.5 #bbb,stop:0.5 #fff,stop:0.75 #fff,"
                                  "stop:0.75 #bbb,stop:1 #bbb);color:#000;")
                        : QString("background:%1;color:%2;")
                              .arg(col.name(),
                                   col.lightness() > 140 ? "#000" : "#fff");
                    m_colorBtn->setStyleSheet(css);
                    FileView *t = m_colorTarget ? m_colorTarget : view();
                    t->setColorFilter(bucket, m_colorPopup->amount(), name);
                    t->setPaneColorState(true, name, css);
                });
        connect(m_colorPopup, &ColorPopup::amountChanged, this, [this](float frac) {
            if (m_colorBucket >= 0) (m_colorTarget ? m_colorTarget : view())
                ->setColorFilter(m_colorBucket, frac, m_colorName);
        });
        connect(m_colorPopup, &ColorPopup::cleared, this,
                [this] { clearColorFilter(); });
        return m_colorPopup;
    }
    TerminalPanel *MainWindow::ensureTerminal() {
        if (!m_terminal) {
            m_terminal = new TerminalPanel(this);
            m_terminal->setMinimumHeight(180);
            m_vsplit->addWidget(m_terminal);
            m_vsplit->setStretchFactor(0, 1);
        }
        return m_terminal;
    }
    void MainWindow::showColorPopup(QWidget *anchor) {
        ensureColorPopup();
        QSize sz = m_colorPopup->sizeHint();
        m_colorPopup->resize(sz);
        QPoint pos = anchor->mapToGlobal(QPoint(0, -sz.height()));
        QRect win = geometry(); // top-level: global coords
        pos.setX(qBound(win.left(), pos.x(),
                        qMax(win.left(), win.right() - sz.width() + 1)));
        pos.setY(qBound(win.top(), pos.y(),
                        qMax(win.top(), win.bottom() - sz.height() + 1)));
        m_colorPopup->move(pos);
        g_colorPopupOpen = true;
        forEachView([](FileView *fv) { fv->closePreviewNow(); });
        m_colorPopup->show(); m_colorPopup->raise();
    }
    void MainWindow::clearColorFilter() {
        m_colorBucket = -1;
        m_colorBtn->setChecked(false);
        m_colorBtn->setText("🎨");
        m_colorBtn->setStyleSheet("");
        FileView *t = m_colorTarget ? m_colorTarget : view();
        t->setColorFilter(-1, 0.15f, "");
        t->setPaneColorState(false, "", "");
    }
    // "Go to Folder" resolution: ~ expands, a file goes to its folder,
    // anything missing is an error and navigates nowhere.
    
QString MainWindow::resolveGoToFolder(QString input, QString *error) {
        QString t = input.trimmed();
        if (t == "~") t = QDir::homePath();
        else if (t.startsWith("~/")) t = QDir::homePath() + t.mid(1);
        QString clean = QDir::cleanPath(QFileInfo(t).absoluteFilePath());
        QFileInfo fi(clean);
        if (fi.isDir()) return clean;
        if (fi.isFile()) return fi.absolutePath();
        if (error) *error = "Not found: " + clean;
        return QString();
    }
    bool MainWindow::goToFolderPath(const QString &input, FileView *target) {
        QString err;
        QString dest = resolveGoToFolder(input, &err);
        if (dest.isEmpty()) { QMessageBox::warning(this, "Photon", err); return false; }
        FileView *v = target ? target : view();
        activateView(v);
        v->navigate(dest);
        v->setFocus();
        syncChrome();
        return true;
    }
    void MainWindow::showGoToFolder(FileView *target) {
        FileView *v = target ? target : view();
        auto *dlg = new QDialog(this);
        dlg->setObjectName("goToFolderDialog");
        dlg->setWindowTitle("Go to Folder");
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        auto *lay = new QVBoxLayout(dlg);
        auto *edit = new QLineEdit(v->dir(), dlg);
        edit->setObjectName("goToFolderEdit");
        edit->setMinimumWidth(420);
        edit->selectAll();
        auto *err = new QLabel(dlg);
        err->setObjectName("goToFolderError");
        err->setStyleSheet("color: palette(mid);");
        err->hide();
        auto *buttons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
        lay->addWidget(edit);
        lay->addWidget(err);
        lay->addWidget(buttons);
        QPointer<FileView> targetView = v; // tab may close first
        auto tryGo = [this, dlg, edit, err, targetView] {
            QString e;
            if (resolveGoToFolder(edit->text(), &e).isEmpty()) {
                err->setText(e); err->show(); edit->setFocus(); edit->selectAll();
                return;
            }
            dlg->accept();
            goToFolderPath(edit->text(), targetView.data());
        };
        connect(edit, &QLineEdit::returnPressed, dlg, tryGo);
        connect(buttons, &QDialogButtonBox::accepted, dlg, tryGo);
        connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
        dlg->show();
        edit->setFocus();
        edit->selectAll();
    }
    void MainWindow::navigatePlace(const QString &path, FileView *v, QTabWidget *) {
        if (path == "photon://pinboard") {
            addTab(QDir::homePath());
            if (view()) view()->openPinboard();
        } else if (QGuiApplication::keyboardModifiers() & Qt::ControlModifier) {
            addTab(path);
        } else if (v && !v->pinboardName().isEmpty()) {
            addTab(path);
        } else if (v) {
            activateView(v);
            v->navigate(path);
            v->setFocus();
        }
        syncChrome();
    }
    // Breadcrumb replacement: ancestors root->current in the tab
    // menu. Ctrl+click opens a new tab (Places precedent, via
    // navigatePlace). Current folder checked + disabled.
    
QMenu *MainWindow::buildPathMenu(FileView *v, QTabWidget *tw, QWidget *parent) {
        auto *menu = new QMenu("Path", parent);
        menu->setObjectName("pathMenu");
        QString path = v ? QDir::cleanPath(v->dir()) : QString();
        if (path.isEmpty() || !path.startsWith('/')) return menu;
        auto addAncestor = [&](const QString &label, const QString &target) {
            QAction *a = menu->addAction(label);
            a->setToolTip(target);
            a->setCheckable(true);
            a->setChecked(target == path);
            a->setEnabled(target != path);
            connect(a, &QAction::triggered, this,
                    [this, target, v, tw] { navigatePlace(target, v, tw); });
        };
        addAncestor("/", "/");
        QString acc;
        for (const QString &part : path.split('/', Qt::SkipEmptyParts)) {
            acc += "/" + part;
            addAncestor(part, acc);
        }
        return menu;
    }
    QMenu *MainWindow::buildPlacesMenu(FileView *v, QTabWidget *tw, QWidget *parent) {
        auto *menu = new QMenu("Places", parent);
        menu->setObjectName("placesMenu");
        for (const auto &row : PlacesPanel::gatherPlaces()) {
            if (row.header) {
                menu->addSection(row.text);
                continue;
            }
            QAction *a = menu->addAction(row.icon + "  " + row.text);
            a->setToolTip(row.path == "photon://pinboard"
                              ? QString("Pinned files (Ctrl+B)") : row.path);
            a->setCheckable(true);
            a->setChecked(v && v->dir() == row.path);
            QString path = row.path;
            connect(a, &QAction::triggered, this,
                    [this, path, v, tw] { navigatePlace(path, v, tw); });
        }
        return menu;
    }
    MainWindow::MainWindow(const QString &startDir) {
        refreshWorkerConfig();
        setWindowTitle("Photon");
        resize(1280, 820);
        QSettings &settings = appSettings();
        // Window geometry is part of scroll restore: pane
        // widths decide cols/cellH, so reopening at the ctor
        // default readjusted every child's scroll row even
        // with exact per-child anchors + splitter sizes.
        if (settings.contains("session/geometry")) {
            restoreGeometry(
                settings.value("session/geometry").toByteArray());
            // Corrupt/stale-monitor geometry can restore a
            // window bigger than every screen (20000x20000
            // probed): clamp to the union of screens, which
            // still allows spanning monitors. Off-screen pos
            // Qt already pulls back; huge size it does not.
            QRect uni;
            for (QScreen *sc : QGuiApplication::screens())
                uni = uni.united(sc->geometry());
            if (!uni.isEmpty() && !isMaximized() &&
                !isFullScreen() &&
                (width() > uni.width() ||
                 height() > uni.height() ||
                 !uni.intersects(geometry()))) {
                resize(qMin(width(), uni.width()),
                       qMin(height(), uni.height()));
                move(qBound(uni.x(), x(),
                            uni.x() + uni.width() - width()),
                     qBound(uni.y(), y(),
                            uni.y() + uni.height() - height()));
            }
        }
        g_sidecarEnabled = settings.value("sidecar", true).toBool();
        g_soundEnabled = settings.value("sound", false).toBool();
        g_iconsEnabled = settings.value("iconsEnabled", true).toBool();
        g_fillWidth = settings.value("fillWidth", true).toBool();
        g_previewDim = settings.value("previewDim", true).toBool();
        if (settings.contains("altScrubPercent")) {
            g_altScrubPercent = qBound(0.1, settings.value("altScrubPercent").toDouble(), 10.0);
        } else if (settings.contains("altScrubSpeed")) {
            // Migrate old multiplier (default 0.5 = ~1%/notch).
            g_altScrubPercent = qBound(0.1, settings.value("altScrubSpeed").toDouble() * 2.0, 10.0);
            settings.setValue("altScrubPercent", g_altScrubPercent);
        }
        g_focusMaxVideos = qBound(1, settings.value("focusMaxVideos", 12).toInt(), 64);
        g_focusTileFps = settings.value("focusTileFps", 0).toInt();
        g_focusTileRes = settings.value("focusTileRes", 0).toInt();
        g_focusDecode = qBound(0, settings.value("focusDecode", 0).toInt(), 3);
        g_focusPausePan = settings.value("focusPausePan", true).toBool();
        g_previewFill = settings.value("previewFill", true).toBool();
        g_previewWindowBounds = settings.value("previewWindowBounds", true).toBool();
        g_scrollBars = settings.value("scrollBars", false).toBool();
        g_indexingEnabled = settings.value("indexingEnabled", true).toBool();
        g_indexPauseMs = settings.value("indexPauseMs", 250).toInt();
        g_ocrMode = settings.value("ocrMode", 0).toInt();
        g_indexDecodeSize = settings.value("indexDecodeSize", 256).toInt();
        setVariants(settings.value("clipVariant", "s2").toString(),
                    settings.value("dinoVariant", "b").toString());
        g_previewInfo = settings.value("previewInfo", false).toBool();
        g_thumbSmooth = settings.value("thumbSmooth", true).toBool();
        m_showHiddenFiles = g_hiddenFilesDefault = settings.value("showHiddenFiles",
            settings.value("showHidden", false)).toBool();
        m_showHiddenFolders = g_hiddenFoldersDefault = settings.value("showHiddenFolders",
            settings.value("showHidden", false)).toBool();
        m_grid = settings.value("grid", true).toBool();
        m_showSize = settings.value("showSize", true).toBool();
        m_hideExt = settings.value("hideExt", false).toBool();

        dbgBoot("ctor settings");
        m_searchEdit = new QLineEdit(this);
        m_searchEdit->setPlaceholderText("Search names… (Ctrl+F)");
        m_searchEdit->setMinimumWidth(180);
        m_searchEdit->setMaximumWidth(340);
        m_searchEdit->setClearButtonEnabled(true);
        m_searchDebounce.setSingleShot(true);
        m_searchDebounce.setInterval(60);
        connect(m_searchEdit, &QLineEdit::textChanged, this, [this] { m_searchDebounce.start(); });
        connect(&m_searchDebounce, &QTimer::timeout, this, [this] { view()->search(m_searchEdit->text()); });
        dbgBoot("ctor searchEdit");
        m_filterEdit = new QLineEdit(this);
        m_filterEdit->setPlaceholderText("Filter (Ctrl+I): fruit apple · *.mp4 · type:video · size:>100mb");
        m_filterEdit->setMinimumWidth(240);
        m_filterEdit->setMaximumWidth(460);
        m_filterEdit->setClearButtonEnabled(true);
        m_filterEdit->installEventFilter(this);
        m_filterEdit->setAcceptDrops(true);
        m_filterDebounce.setSingleShot(true);
        m_filterDebounce.setInterval(30);
        connect(m_filterEdit, &QLineEdit::textChanged, this, [this] { m_filterDebounce.start(); });
        connect(&m_filterDebounce, &QTimer::timeout, this, [this] {
            if (auto *v = view()) v->setFilter(m_filterEdit->text());
        });
        connect(m_filterEdit, &QLineEdit::returnPressed, this, [this] { view()->setFocus(); });
        dbgBoot("ctor filterEdits");
        m_colorBtn = new QPushButton("🎨 Colour", this);
        m_colorBtn->setCheckable(true);
        m_colorBtn->setToolTip("Filter/search by colour (palette + hue picker)");
        connect(m_colorBtn, &QPushButton::clicked, this, [this] {
            if (m_colorBucket >= 0 && !m_colorBtn->isChecked()) {
                clearColorFilter();
                return;
            }
            m_colorBtn->setChecked(m_colorBucket >= 0);
            showColorPopup(m_colorBtn);
        });

        dbgBoot("ctor edits+colour");
        m_tabs = new PhotonTabs(this);
        setupTabWidget(m_tabs);
        m_snap = new SnapOverlay(this);
        auto *vsplit = new QSplitter(Qt::Vertical, this);
        m_vsplit = vsplit;
        vsplit->addWidget(m_tabs);
        vsplit->setStretchFactor(0, 1);
        setCentralWidget(vsplit);

        // No bottom bar: search is a Ctrl+F popup, split/similarity
        // live in the top-right corner, RAM lives in the title,
        // status messages are gone.
        dbgBoot("ctor terminal");
        m_filterEdit->hide();
        m_colorBtn->hide();
        m_searchPopup = new QFrame(this, Qt::Popup);
        m_searchPopup->setObjectName("searchPopup");
        m_searchPopup->setFrameShape(QFrame::StyledPanel);
        auto *searchLay = new QVBoxLayout(m_searchPopup);
        searchLay->setContentsMargins(6, 6, 6, 6);
        searchLay->addWidget(m_searchEdit);
        m_searchEdit->installEventFilter(this);
        connect(m_searchEdit, &QLineEdit::returnPressed, this, [this] {
            m_searchPopup->hide();
            if (view()) view()->setFocus();
        });
        dbgBoot("ctor searchpopup");
        setStatusBar(nullptr);
        auto *memTimer = new QTimer(this);
        connect(memTimer, &QTimer::timeout, this, [this] { refreshMemory(); });
        memTimer->start(3000);
        auto *settingsTimer = new QTimer(this);
        connect(settingsTimer, &QTimer::timeout, this,
                [] { appSettings().sync(); });
        settingsTimer->start(30000); // sync rewrites config on GUI thread
        auto *modelTimer = new QTimer(this);
        connect(modelTimer, &QTimer::timeout, this, [this] { maybeUnloadModels(); });
        modelTimer->start(30000); // unload models: indexing off / 5min idle
        QTimer::singleShot(0, this, [this] { refreshMemory(); });
        m_embLabel = new QLabel(this);
        m_embLabel->setToolTip("Embedding indexing progress");
        m_embLabel->installEventFilter(this);
        m_embLabel->hide();
        dbgBoot("ctor widgets");
        buildMenus();
        dbgBoot("ctor menus");
        applyTheme(settings.value("theme", "System").toString());
        qApp->installEventFilter(this);
        auto *previewGuard = new QTimer(this);
        connect(previewGuard, &QTimer::timeout, this, [this] {
            QPoint cp = QCursor::pos();
            QWidget *aw = QApplication::activeWindow();
            // Unbound: cursor may roam the whole screen and the
            // preview Tool window may hold activation. Only a
            // genuinely other active window (or bound + cursor
            // outside) kills the preview.
            bool bad = qEnvironmentVariableIsSet("PHOTON_HOVER_SHOT") ? false
                : (aw && aw != this &&
                   !(aw->windowFlags() & Qt::Tool)) ||
                (g_previewWindowBounds &&
                 !QRect(mapToGlobal(QPoint(0,0)), size()).contains(cp));
            if (!bad && QRect(mapToGlobal(QPoint(0,0)), size()).contains(cp)) {
                QWidget *w = QApplication::widgetAt(cp);
                // Over filter bar / toolbar / status: no preview.
                bool overGrid = false;
                for (QWidget *a = w; a; a = a->parentWidget())
                    if (qobject_cast<FileView *>(a)) { overGrid = true; break; }
                if (w && qobject_cast<QLineEdit *>(w)) overGrid = false;
                bad = !overGrid;
            }
            if (bad) forEachView([](FileView *fv) { fv->closePreviewNow(); });
        });
        previewGuard->start(150);
        // A folder argument must open that folder: previously a
        // non-home startDir added no tab at all, leaving a totally
        // empty window (no tab at all).
        dbgBoot("ctor pre-tab");
        if (startDir != QDir::homePath())
            addTab(startDir);
        else if (!restoreSession())
            addTab(startDir);
        // Model warmup + label precompute are lazy (ensureEmbedWarmup on
        // first media-folder indexing / semantic use): a text-only or
        // no-models session pays nothing at startup. Views load before
        // they're visible, so kick indexing once the window is up.
        QTimer::singleShot(600, this, [this] {
            if (view()) view()->queueEmbeddings();
        });
        if (qEnvironmentVariableIsSet("PHOTON_SPLIT")) toggleSplit();
        dbgBoot("ctor tab");
        for (QPushButton *b : findChildren<QPushButton *>())
            b->setFocusPolicy(Qt::NoFocus);
    }
    QVariantMap MainWindow::serializeNode(QWidget *node) const {
        QVariantMap m;
        if (auto *leaf = dynamic_cast<ChildPane *>(node)) {
            m["dir"] = leaf->view ? leaf->view->dir() : QString();
            if (leaf->view && !leaf->view->searchMode()) {
                // per-child scroll, by index (virtual listing
                // indices are not the folder's scroll)
                auto a = leaf->view->scrollAnchor();
                m["scrollIdx"] = a.index;
                m["scrollIntra"] = a.intra;
                m["scrollOff"] = a.offset;
                m["scrollPath"] = a.path;
            }
            return m;
        }
        if (auto *sp = qobject_cast<QSplitter *>(node)) {
            m["orient"] = int(sp->orientation());
            QVariantList kids, sizes;
            for (int i = 0; i < sp->count(); ++i) {
                kids << serializeNode(sp->widget(i));
                sizes << sp->sizes().value(i);
            }
            m["children"] = kids;
            m["sizes"] = sizes;
        }
        return m;
    }
    QWidget *MainWindow::restoreNode(const QVariantMap &m, int depth) {
        if (depth > 5) return nullptr;
        if (m.contains("children")) {
            auto *sp = new QSplitter(
                Qt::Orientation(m.value("orient", Qt::Horizontal).toInt()),
                this);
            sp->setHandleWidth(3);
            sp->setSizePolicy(QSizePolicy::Expanding,
                              QSizePolicy::Expanding);
            for (const QVariant &cv : m.value("children").toList())
                if (QWidget *kid = restoreNode(cv.toMap(), depth + 1))
                    sp->addWidget(kid);
            if (sp->count() == 0) { delete sp; return nullptr; }
            if (sp->count() == 1) {
                QWidget *only = sp->widget(0);
                only->setParent(this);
                delete sp;
                return only;
            }
            QList<int> sizes;
            for (const QVariant &v : m.value("sizes").toList())
                sizes << v.toInt();
            if (sizes.size() == sp->count()) {
                sp->setSizes(sizes); // now, and again once laid out
                QTimer::singleShot(0, sp, [sp, sizes] {
                    sp->setSizes(sizes);
                });
            }
            return sp;
        }
        QString dir = m.value("dir").toString();
        if (!QFileInfo(dir).isDir()) return nullptr;
        FileView *v = makeView(dir);
        v->navigate(dir, false);
        if (m.contains("scrollIdx")) {
            FileView::ScrollAnchor a;
            a.index = m.value("scrollIdx").toInt();
            a.intra = m.value("scrollIntra").toInt();
            a.offset = m.value("scrollOff").toInt();
            a.path = m.value("scrollPath").toString();
            v->restoreScrollAnchor(a); // pending until listing
        }
        return wrapLeaf(v);
    }
    bool MainWindow::restoreSession() {
        QSettings &settings = appSettings();
        QVariantList parents = settings.value("session/parents").toList();
        if (!parents.isEmpty()) {
            for (const QVariant &pv : parents) {
                QVariantMap pm = pv.toMap();
                QWidget *root = restoreNode(pm.value("tree").toMap());
                if (!root) continue;
                auto *pp = new ParentPage(root);
                if (pm.contains("stashed"))
                    pp->stashed = restoreNode(
                        pm.value("stashed").toMap());
                int i = m_tabs->addTab(pp, QString());
                (void)i;
            }
            if (m_tabs->count() == 0) return false;
            ensureCloseButtons(m_tabs);
            m_tabs->setCurrentIndex(qBound(0,
                settings.value("session/parentIdx", 0).toInt(),
                m_tabs->count() - 1));
            if (auto *pp = currentParent())
                m_activeView = pp->firstView();
            refreshParentTabs();
            syncChrome();
            return true;
        }
        // Legacy session: dir + child dirs -> parent + split tree.
        QVariantList heroes = settings.value("session/heroes").toList();
        if (!heroes.isEmpty()) {
            for (const QVariant &hv : heroes) {
                QVariantMap h = hv.toMap();
                QString dir = h.value("dir").toString();
                if (!QFileInfo(dir).isDir()) continue;
                FileView *v = addTab(dir);
                ParentPage *pp = parentPageOf(v);
                if (h.value("splitOpen", true).toBool())
                    for (const QString &d :
                         h.value("children").toStringList())
                        if (QFileInfo(d).isDir() && pp &&
                            !pp->visibleLeaves().isEmpty()) {
                            FileView *cv = makeView(d);
                            cv->navigate(d, false);
                            splitLeaf(pp, pp->visibleLeaves().first(),
                                      wrapLeaf(cv),
                                      h.value("zone", 1).toInt());
                        }
            }
            if (m_tabs->count() == 0) return false;
            m_tabs->setCurrentIndex(qBound(0,
                settings.value("session/heroIdx", 0).toInt(),
                m_tabs->count() - 1));
            if (auto *pp = currentParent())
                m_activeView = pp->firstView();
            refreshParentTabs();
            syncChrome();
            return true;
        }
        QStringList left = settings.value("session/left").toStringList();
        if (left.isEmpty()) return false;
        for (const QString &d : left)
            if (QFileInfo(d).isDir()) addTab(d);
        if (m_tabs->count() == 0) return false;
        m_tabs->setCurrentIndex(qBound(0,
            settings.value("session/leftIdx", 0).toInt(),
            m_tabs->count() - 1));
        if (auto *pp = currentParent()) {
            for (const QString &d :
                 settings.value("session/right").toStringList())
                if (QFileInfo(d).isDir() &&
                    !pp->visibleLeaves().isEmpty()) {
                    FileView *cv = makeView(d);
                    cv->navigate(d, false);
                    splitLeaf(pp, pp->visibleLeaves().first(),
                              wrapLeaf(cv), 1);
                }
            m_activeView = pp->firstView();
        }
        refreshParentTabs();
        syncChrome();
        return true;
    }
    void MainWindow::saveSession() {
        QSettings &settings = appSettings();
        settings.setAtomicSyncRequired(false);
        QVariantList parents;
        for (int i = 0; i < m_tabs->count(); ++i) {
            auto *pp = dynamic_cast<ParentPage *>(m_tabs->widget(i));
            if (!pp || !pp->root) continue;
            QVariantMap pm;
            pm["tree"] = serializeNode(pp->root);
            if (pp->stashed) pm["stashed"] = serializeNode(pp->stashed);
            parents << pm;
        }
        settings.setValue("session/parents", parents);
        settings.setValue("session/parentIdx", m_tabs->currentIndex());
        settings.setValue("session/geometry", saveGeometry());
        settings.sync();
    }
    void MainWindow::closeEvent(QCloseEvent *ev) {
        QElapsedTimer t; t.start();
        hide(); // perceived close is instant; work below is invisible
        if (auto *pv = view()->previewPtr()) pv->hide();
        saveSession();
        PackWriter::instance().flush(2000);
        // Kill helper subprocesses so nothing lingers in htop.
        killAllHelpers();
        for (QProcess *p : findChildren<QProcess *>()) p->kill();
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
            fprintf(stderr, "[close] %lld ms\n", (long long)t.elapsed());
        ev->accept();
        // Pools/models/mpv destructors may wedge or take seconds;
        // exit now, helpers already killed, session saved.
        std::_Exit(0);
    }
    void MainWindow::activateView(FileView *v) {
        if (!v) return;
        m_activeView = v;
        int idx = parentIndexOf(v);
        if (idx >= 0 && m_tabs->currentIndex() != idx)
            m_tabs->setCurrentIndex(idx);
        syncChrome();
    }
    FileView *MainWindow::view() {
        if (m_activeView && parentPageOf(m_activeView) == currentParent())
            return m_activeView;
        if (auto *pp = currentParent())
            if (FileView *v = pp->firstView()) {
                m_activeView = v;
                return v;
            }
        if (!m_dummyView) m_dummyView = new FileView(this);
        return m_dummyView;
    }
    // Models are the RAM: DINO-B ~347MB + CLIP vision ~143MB + text
    // ~254MB (already unloaded after labels) + SFace ~38MB + ORT
    // arenas. Unload when indexing off, or 5 min after last inference;
    // sessions reload lazily on next index/query/similarity/face use.
    
void MainWindow::maybeUnloadModels() {
        if (!Embed::sessionsLoaded()) return;
        const qint64 idleMs = QDateTime::currentMSecsSinceEpoch() -
                              Embed::lastUsedMs();
        if (g_indexingEnabled && idleMs < 5 * 60 * 1000) return;
        { QMutexLocker l(&g_treeMutex); if (g_treeActive) return; }
        bool busy = false;
        forEachView([&](FileView *fv) { if (fv->modelBusy()) busy = true; });
        if (busy) return; // timer retries; never unload mid-index/query
        Embed::unloadSessions();
        g_embedWarmStarted = false; // warmup reloads on demand
    }
    QColor MainWindow::tabColorFor(const QString &path) {
        return folderColour(path); // Trash red, pinboard pink, user pick
    }
    void MainWindow::setDragTabGlow(QTabWidget *tw, int idx) {
        if (m_dragGlowTabs == tw && m_dragGlowIndex == idx) return;
        clearDragTabGlow();
        if (!tw || idx < 0) return;
        m_dragGlowTabs = tw; m_dragGlowIndex = idx;
        m_dragGlowSaved = tw->tabBar()->tabTextColor(idx);
        tw->tabBar()->setTabTextColor(idx, QColor(255, 215, 0));
    }
    void MainWindow::clearDragTabGlow() {
        if (m_dragGlowTabs && m_dragGlowIndex >= 0 &&
            m_dragGlowIndex < m_dragGlowTabs->count())
            m_dragGlowTabs->tabBar()->setTabTextColor(m_dragGlowIndex,
                                                      m_dragGlowSaved);
        m_dragGlowTabs = nullptr; m_dragGlowIndex = -1;
    }
    // Custom × per tab: Breeze's close button slides/fades on tab
    // swap while everything else snaps. Ours is instant, semi-
    // translucent, red circle on hover (Dolphin-style).
    
void MainWindow::ensureCloseButtons(QTabWidget *tw) {
        if (!tw) return;
        for (int i = 0; i < tw->count(); ++i) {
            QWidget *cur = tw->tabBar()->tabButton(i, QTabBar::RightSide);
            if (cur && cur->objectName() == "photonClose") continue;
            auto *b = new QToolButton(tw->tabBar());
            b->setObjectName("photonClose");
            b->setText("×");
            b->setFixedSize(16, 16);
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet(
                "QToolButton{border:none;border-radius:8px;background:transparent;"
                "color:rgba(140,140,140,170);font-size:13px;padding:0;}"
                "QToolButton:hover{background:#d33;color:white;}");
            QWidget *page = tw->widget(i);
            connect(b, &QToolButton::clicked, this, [this, tw, page] {
                int idx = tw->indexOf(page);
                if (idx >= 0) emit tw->tabCloseRequested(idx);
            });
            tw->tabBar()->setTabButton(i, QTabBar::RightSide, b);
        }
    }
    void MainWindow::setupTabWidget(QTabWidget *tw) {
        tw->setTabsClosable(true);
        // NOT movable: QTabBar's native drag hides/shifts the
        // dragged tab, and our release (consumed to split/make
        // child) never reached it, so the parent tab stayed
        // gone until another tab was clicked. Reorder is manual
        // in handlePaneEvent (ghost in hand, moveTab on release).
        tw->setMovable(false);
        tw->tabBar()->setAcceptDrops(true); // drop files onto a tab
        tw->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
        tw->tabBar()->installEventFilter(this);
        connect(tw->tabBar(), &QTabBar::tabBarClicked, this, [this, tw](int idx) {
            auto *pp = dynamic_cast<ParentPage *>(tw->widget(idx));
            FileView *v = pp && m_activeView && pp->contains(m_activeView)
                              ? m_activeView : pageView(tw->widget(idx));
            if (v) { activateView(v); v->setFocus(); }
            syncChrome();
        });
        connect(tw->tabBar(), &QWidget::customContextMenuRequested, this, [this, tw](const QPoint &pos) {
            int idx = tw->tabBar()->tabAt(pos);
            if (idx < 0) return;
            auto *pp0 = dynamic_cast<ParentPage *>(tw->widget(idx));
            auto *v = pp0 && m_activeView && pp0->contains(m_activeView)
                          ? m_activeView : pageView(tw->widget(idx));
            if (!v) return;
            QMenu menu(this);
            if (v && v->dir().startsWith('/'))
                menu.addMenu(buildPathMenu(v, tw, &menu));
            menu.addMenu(buildPlacesMenu(v, tw, &menu));
            menu.addAction("Go to Folder…\tCtrl+L", this,
                           [this, v] { showGoToFolder(v); });
            menu.addSeparator();
            if (v && !v->personEmb().isEmpty()) {
                menu.addAction("👤 Rename Person…", this, [this, tw, idx, v] {
                    QString cur = tw->tabText(idx);
                    if (cur.startsWith("👤 ")) cur = cur.mid(3);
                    bool ok = false;
                    QString name = QInputDialog::getText(this, "Rename person",
                        "Name:", QLineEdit::Normal, cur, &ok);
                    if (!ok || name.trimmed().isEmpty()) return;
                    auto people = loadFaceRegistry();
                    // Rename the best-matching person, not the first
                    // over threshold, and refresh their embedding.
                    int bi = -1; float bc = 0.45f;
                    for (int pi = 0; pi < people.size(); ++pi) {
                        float cos = Embed::cosine(v->personEmb(), people[pi].emb);
                        if (cos > bc) { bc = cos; bi = pi; }
                    }
                    bool found = bi >= 0;
                    if (found) { people[bi].name = name.trimmed(); people[bi].emb = v->personEmb(); }
                    if (!found) people.push_back({name.trimmed(), v->personEmb()});
                    saveFaceRegistry(people); g_faceRegistryDirty = true;
                    v->setDisplayLabel("👤 " + name.trimmed()); refreshParentTabs(); updatePills();
                });
                menu.addSeparator();
            }
            QMenu *sortMenu = menu.addMenu("Sort by");
            auto *group = new QActionGroup(sortMenu);
            const QVector<QPair<QString, FileView::SortMode>> modes = {
                {"Name (A\u2192Z)", FileView::SortMode::Name},
                {"Name (Z\u2192A)", FileView::SortMode::NameDesc},
                {"Last modified (newest)", FileView::SortMode::ModifiedNew},
                {"Last modified (oldest)", FileView::SortMode::ModifiedOld},
                {"Size (largest)", FileView::SortMode::SizeBig},
                {"Size (smallest)", FileView::SortMode::SizeSmall},
                {"Type / extension", FileView::SortMode::Type},
            };
            for (auto &m : modes) {
                QAction *a = sortMenu->addAction(m.first);
                a->setCheckable(true);
                a->setChecked(v->sortMode() == m.second);
                group->addAction(a);
                connect(a, &QAction::triggered, this, [v, m] { v->setSortMode(m.second, v->dirsFirst()); });
            }
            sortMenu->addSeparator();
            QAction *dirs = sortMenu->addAction("Folders first");
            dirs->setCheckable(true);
            dirs->setChecked(v->dirsFirst());
            connect(dirs, &QAction::toggled, this, [v](bool on) { v->setSortMode(v->sortMode(), on); });
            QMenu *showMenu = menu.addMenu("Show");
            QAction *hidF = showMenu->addAction("Hidden files");
            hidF->setCheckable(true); hidF->setChecked(v->showHiddenFiles());
            connect(hidF, &QAction::toggled, this, [v](bool on) { v->setShowHiddenFiles(on); });
            QAction *hidD = showMenu->addAction("Hidden folders");
            hidD->setCheckable(true); hidD->setChecked(v->showHiddenFolders());
            connect(hidD, &QAction::toggled, this, [v](bool on) { v->setShowHiddenFolders(on); });
            QAction *fill = showMenu->addAction("Fill width");
            fill->setCheckable(true); fill->setChecked(g_fillWidth);
            connect(fill, &QAction::toggled, this, [this](bool on) {
                g_fillWidth = on;
                appSettings().setValue("fillWidth", on);
                forEachView([](FileView *fv) { fv->applyScrollAnchor(); fv->update(); });
            });
            QAction *dim = showMenu->addAction("Fade preview");
            dim->setCheckable(true); dim->setChecked(g_previewDim);
            connect(dim, &QAction::toggled, this, [](bool on) {
                g_previewDim = on;
                appSettings().setValue("previewDim", on);
            });
            const char *catNames[5] = {"Folders", "Images", "Videos", "Audio", "Files"};
            for (int c = 0; c < 5; ++c) {
                QAction *a = showMenu->addAction(catNames[c]);
                a->setCheckable(true);
                a->setChecked(v->categoryVisible(c));
                connect(a, &QAction::toggled, this, [v, c](bool on) { v->setCategory(c, on); });
            }
            menu.addMenu(folderColourMenu(this, v->dir(), [this, v] {
                v->update();
                refreshParentTabs();
                updatePills();
            }));
            menu.addSeparator();
            if (FileView::isInTrash(v->dir())) {
                // No indexing Trash (packs/orphans); Empty instead.
                menu.addAction("Empty Trash", this, [v] { v->emptyTrashNow(); });
            } else {
                QAction *idxAct = menu.addAction("🧠 Index this folder");
                idxAct->setCheckable(true);
                idxAct->setChecked(folderIndexingAllowed(v->dir()));
                connect(idxAct, &QAction::toggled, this, [v](bool on) {
                    setFolderIndexingAllowed(v->dir(), on);
                    if (on) v->indexTree(); else v->stopIndexing();
                });
            }
            {
                QAction *rootAct = menu.addAction("👤 Face destination root");
                rootAct->setCheckable(true);
                rootAct->setChecked(faceDestRoot() == QDir::cleanPath(v->dir()));
                connect(rootAct, &QAction::toggled, this, [v](bool on) {
                    setFaceDestRoot(on ? v->dir() : QString());
                });
                menu.addAction("👤 Auto Face Sort", this, [v] { v->autoFaceSort(); });
            }
            menu.addAction("Make child of current tab",
                           this, [this, tw, idx] { moveTabToOtherPane(tw, idx); });
            menu.addAction("Close tab", this, [this, tw, idx] {
                emit tw->tabCloseRequested(idx);
            });
            menu.exec(tw->tabBar()->mapToGlobal(pos));
        });
        connect(tw, &QTabWidget::tabCloseRequested, this, [this, tw](int i) {
            QWidget *w = tw->widget(i);
            tw->removeTab(i);
            closeParent(w); // parent + all its children
            if (auto *pp = currentParent())
                if (!m_activeView || !pp->contains(m_activeView))
                    m_activeView = pp->firstView();
            syncChrome(); // zero tabs is allowed
        });
        connect(tw, &QTabWidget::currentChanged, this, [this] {
            // Inactive parents retain no pixmaps/embeddings.
            bool freed = false;
            for (int i = 0; i < m_tabs->count(); ++i) {
                auto *pp = dynamic_cast<ParentPage *>(m_tabs->widget(i));
                if (pp && pp != currentParent())
                    for (ChildPane *leaf : pp->leaves())
                        freed |= leaf->view->trimInactiveCaches();
            }
            // Only when something freed: malloc_trim on a big
            // heap stalls the tab switch it is meant to speed.
            if (freed) malloc_trim(0);
            if (auto *pp = currentParent()) {
                if (!m_activeView || !pp->contains(m_activeView))
                    m_activeView = pp->firstView();
                for (ChildPane *leaf : pp->visibleLeaves())
                    if (leaf->view) leaf->view->queueEmbeddings();
            }
            syncChrome();
        });
    }

    ChildPane *MainWindow::wrapLeaf(FileView *v) {
        auto *leaf = new ChildPane(v);
        connect(leaf, &QObject::destroyed, this, [this, leaf] {
            if (m_snapTarget == leaf) m_snapTarget = nullptr;
        });
        leaf->onActivate = [this](ChildPane *l) {
            activateView(l->view);
        };
        leaf->onMenu = [this](ChildPane *l, QPoint globalPos) {
            activateView(l->view);
            QMenu menu(this);
            menu.addAction("Split right", this,
                           [this, l] { splitCopy(l, 1); });
            menu.addAction("Split bottom", this,
                           [this, l] { splitCopy(l, 3); });
            menu.addMenu(folderColourMenu(this, l->view->dir(),
                                          [this, l] {
                                              l->view->update();
                                              refreshParentTabs();
                                              updatePills();
                                          }));
            menu.addSeparator();
            menu.addAction("Move to top bar", this,
                           [this, l] { promoteLeaf(l); });
            menu.addAction("Close child", this,
                           [this, l] { closeLeaf(l); });
            menu.exec(globalPos);
        };
        leaf->onDragMove = [this](ChildPane *l, QPoint g) {
            m_pillDragging = true;
            showSnap(g, l->view->displayLabel());
        };
        leaf->onDragRelease = [this](ChildPane *l, QPoint g, bool dragged) {
            m_pillDragging = false;
            int zone = snapZoneAt(g);
            ChildPane *target = m_snapTarget;
            hideSnap();
            if (!dragged) {
                activateView(l->view);
                l->view->setFocus();
                return;
            }
            if (zone >= 0 && target && target != l) {
                // Move this child: split the leaf under cursor.
                ParentPage *pp = parentPageOf(l->view);
                if (pp && parentPageOf(target->view) == pp) {
                    detachNode(pp, l);
                    if (!splitLeaf(pp, target, l, zone))
                        splitLeaf(pp, pp->visibleLeaves().first(), l, 1);
                    activateView(l->view);
                    l->view->setFocus();
                    syncChrome();
                    return;
                }
            }
            if (zone >= 0 && target == l) {
                // Own side: copy split, like tab into itself.
                // (Was a no-op: snap showed, release did nothing.)
                splitCopy(l, zone);
                return;
            }
            promoteLeaf(l); // centre: back to top bar
        };
        return leaf;
    }
    int MainWindow::nodeDepth(QWidget *node) const {
        if (!node || dynamic_cast<ChildPane *>(node)) return 0;
        if (auto *sp = qobject_cast<QSplitter *>(node)) {
            int d = 0;
            for (int i = 0; i < sp->count(); ++i)
                d = qMax(d, nodeDepth(sp->widget(i)));
            return d + 1;
        }
        return 0;
    }
    // Split target leaf: new node takes the zone half, exact.
    // Nesting splitters: any hor/ver combination, exact half
    // of the target child (1 left + 3 stacked right works).
    bool MainWindow::splitLeaf(ParentPage *pp, ChildPane *target,
                               QWidget *node, int zone) {
        if (!pp || !target || !node || node == target) return false;
        if (pp->leaves().size() >= 16) return false; // sane cap
        zone = qBound(0, zone, 3);
        Qt::Orientation orient = zone >= 2 ? Qt::Vertical
                                           : Qt::Horizontal;
        bool nodeFirst = zone == 0 || zone == 2;
        auto *parentSplit = qobject_cast<QSplitter *>(
            target->parentWidget());
        if (nodeDepth(pp->root) >= 5) return false; // depth cap
        auto *sp = new QSplitter(orient, pp);
        sp->setHandleWidth(3);
        sp->setSizePolicy(QSizePolicy::Expanding,
                          QSizePolicy::Expanding);
        QSize targetSize = target->size();
        int at = parentSplit ? parentSplit->indexOf(target) : -1;
        QList<int> parentSizes = parentSplit ? parentSplit->sizes()
                                             : QList<int>();
        sp->addWidget(nodeFirst ? node : static_cast<QWidget *>(target));
        sp->addWidget(nodeFirst ? static_cast<QWidget *>(target) : node);
        if (pp->root == target) {
            pp->setRoot(sp);
        } else if (parentSplit && at >= 0) {
            parentSplit->insertWidget(at, sp);
            if (parentSizes.size() == parentSplit->count())
                parentSplit->setSizes(parentSizes);
        } else {
            delete sp;
            return false;
        }
        sp->show();
        node->setSizePolicy(QSizePolicy::Expanding,
                            QSizePolicy::Expanding);
        node->show();
        target->show();
        sp->setStretchFactor(0, 1);
        sp->setStretchFactor(1, 1);
        int total = orient == Qt::Horizontal ? targetSize.width()
                                             : targetSize.height();
        if (total > 0) {
            sp->setSizes({total / 2, total / 2});
            QTimer::singleShot(0, sp, [sp, total] {
                if (sp->count() == 2)
                    sp->setSizes({total / 2, total / 2});
            });
        }
        refreshParentTabs();
        updatePills();
        return true;
    }
    FileView *MainWindow::splitCopy(ChildPane *target, int zone) {
        if (!target || !target->view) return nullptr;
        ParentPage *pp = parentPageOf(target->view);
        if (!pp) return nullptr;
        FileView *src = target->view;
        auto anchor = src->searchMode()
            ? FileView::ScrollAnchor{} : src->scrollAnchor();
        QString dir = src->dir().isEmpty() ? src->pendingDir()
                                           : src->dir();
        FileView *nv = makeView(dir);
        if (!dir.isEmpty()) nv->navigate(dir, false);
        if (!splitLeaf(pp, target, wrapLeaf(nv), zone)) {
            closeViewAsync(nv);
            return nullptr;
        }
        nv->restoreScrollAnchor(anchor);
        activateView(nv);
        nv->setFocus();
        syncChrome();
        return nv;
    }
    // Detach node from its tree, collapsing single-child splits.
    void MainWindow::detachNode(ParentPage *pp, QWidget *node) {
        if (!pp || !node) return;
        if (pp->root == node) {
            pp->root = nullptr;
            node->setParent(this);
            node->hide();
            return;
        }
        if (pp->stashed == node) {
            pp->stashed = nullptr;
            node->setParent(this);
            node->hide();
            return;
        }
        auto *sp = qobject_cast<QSplitter *>(node->parentWidget());
        if (!sp) { node->setParent(this); node->hide(); return; }
        node->setParent(this);
        node->hide();
        if (sp->count() == 1) {
            QWidget *only = sp->widget(0);
            if (pp->root == sp) {
                pp->setRoot(only);
            } else if (pp->stashed == sp) {
                only->setParent(pp);
                only->hide();
                pp->stashed = only;
            } else if (auto *up = qobject_cast<QSplitter *>(
                           sp->parentWidget())) {
                int at = up->indexOf(sp);
                QList<int> sizes = up->sizes();
                up->insertWidget(at, only);
                if (sizes.size() == up->count()) up->setSizes(sizes);
            }
            sp->setParent(this);
            sp->deleteLater();
        }
    }
    void MainWindow::closeLeaf(ChildPane *leaf) {
        if (!leaf) return;
        ParentPage *pp = parentPageOf(leaf->view);
        if (!pp) return;
        if (pp->leaves().size() <= 1) {
            int idx = m_tabs->indexOf(pp);
            if (idx >= 0) emit m_tabs->tabCloseRequested(idx);
            return;
        }
        bool wasActive = m_activeView == leaf->view;
        detachNode(pp, leaf);
        closeViewAsync(leaf->view);
        leaf->deleteLater();
        if (wasActive)
            m_activeView = pp->firstView();
        refreshParentTabs();
        syncChrome();
        if (m_activeView) m_activeView->setFocus();
    }
    void MainWindow::promoteLeaf(ChildPane *leaf) {
        if (!leaf) return;
        ParentPage *pp = parentPageOf(leaf->view);
        if (!pp) return;
        if (pp->leaves().size() <= 1) {
            activateView(leaf->view);
            return;
        }
        detachNode(pp, leaf);
        auto *np = new ParentPage(leaf);
        int i = m_tabs->addTab(np, QString());
        ensureCloseButtons(m_tabs);
        m_tabs->setCurrentIndex(i);
        activateView(leaf->view);
        leaf->view->setFocus();
        refreshParentTabs();
        syncChrome();
    }
    void MainWindow::closeParent(QWidget *page) {
        auto *pp = dynamic_cast<ParentPage *>(page);
        if (!pp) { closeViewAsync(page); return; }
        for (ChildPane *leaf : pp->leaves()) {
            if (m_activeView == leaf->view) m_activeView = nullptr;
            closeViewAsync(leaf->view);
        }
        pp->deleteLater();
    }
    // Dragged parent tab becomes a child of `parent`, splitting
    // target leaf (default: its selected/first child). Its own
    // whole tree moves in, so combinations survive.
    void MainWindow::makeChild(QWidget *parent, QWidget *page,
                               int zone, ChildPane *target) {
        auto *pp = dynamic_cast<ParentPage *>(parent);
        auto *src = dynamic_cast<ParentPage *>(page);
        if (!pp || !src || pp == src) return;
        QWidget *node = src->root;
        QWidget *stash = src->stashed;
        src->root = nullptr;
        src->stashed = nullptr;
        int hi = m_tabs->indexOf(src);
        if (hi >= 0) m_tabs->removeTab(hi);
        src->deleteLater();
        if (!target || parentPageOf(target->view) != pp) {
            target = nullptr;
            for (ChildPane *leaf : pp->visibleLeaves())
                if (leaf->view == m_activeView) target = leaf;
            if (!target && !pp->visibleLeaves().isEmpty())
                target = pp->visibleLeaves().first();
        }
        m_tabs->setCurrentWidget(pp);
        bool ok = target && node && splitLeaf(pp, target, node, zone);
        if (!ok && node) { // cap hit: keep it as its own parent
            auto *np = new ParentPage(node);
            np->stashed = stash;
            m_tabs->addTab(np, QString());
            ensureCloseButtons(m_tabs);
            m_tabs->setCurrentWidget(np);
        } else if (stash) {
            // Stashed subtree joins beside the moved tree.
            if (!pp->visibleLeaves().isEmpty())
                splitLeaf(pp, pp->visibleLeaves().last(), stash, 3);
        }
        if (auto *v = pageView(node)) {
            activateView(v);
            v->setFocus();
        }
        refreshParentTabs();
        syncChrome();
    }
    QString MainWindow::parentLabel(ParentPage *pp) const {
        if (!pp) return QString();
        auto leaves = pp->visibleLeaves();
        if (leaves.isEmpty()) return QString();
        if (leaves.size() == 1)
            return leaves.first()->view->displayLabel();
        // First folder chopped + count of the rest: "Dow… +4".
        QString n = leaves.first()->view->displayLabel();
        if (n.size() > 4) n = n.left(3) + "…";
        return QString("%1 +%2").arg(n).arg(leaves.size() - 1);
    }
    void MainWindow::refreshParentTabs() {
        if (!m_tabs) return;
        for (int i = 0; i < m_tabs->count(); ++i) {
            auto *pp = dynamic_cast<ParentPage *>(m_tabs->widget(i));
            if (!pp) continue;
            m_tabs->setTabText(i, parentLabel(pp));
            // Selected child highlights its parent tab: current
            // parent is the selected tab; trash/pinboard colour
            // from the selected child when it lives here.
            FileView *v = m_activeView && pp->contains(m_activeView)
                              ? m_activeView : pp->firstView();
            QString vdir = v && v->dir().isEmpty() ? v->pendingDir()
                                                   : v ? v->dir()
                                                       : QString();
            QColor c = v ? tabColorFor(v->displayLabel().startsWith("📌")
                                           ? v->displayLabel()
                                           : vdir)
                         : QColor();
            // Colour = parent tab background fill, both states;
            // text stays default (drag glow yellow excepted).
            m_tabs->photonBar()->setTabFill(i, c);
            if (!(m_dragGlowTabs == m_tabs && m_dragGlowIndex == i))
                m_tabs->tabBar()->setTabTextColor(i, QColor());
            else
                m_dragGlowSaved = QColor();
            QStringList dirs;
            if (v && !v->dir().isEmpty()) dirs << v->dir();
            for (ChildPane *leaf : pp->visibleLeaves())
                if (leaf->view != v && !leaf->view->dir().isEmpty())
                    dirs << leaf->view->dir();
            dirs.removeDuplicates(); // 5 children, same folder
            m_tabs->tabBar()->setTabToolTip(i, dirs.join("\n"));
        }
        ensureCloseButtons(m_tabs);
        m_tabs->tabBar()->update();
    }
    void MainWindow::updatePills() {
        bool focusUp = m_focus && m_focus->isVisible();
        for (int i = 0; m_tabs && i < m_tabs->count(); ++i) {
            auto *pp = dynamic_cast<ParentPage *>(m_tabs->widget(i));
            if (!pp) continue;
            for (ChildPane *leaf : pp->leaves()) {
                leaf->pillsSuppressed = focusUp;
                leaf->refreshPills();
            }
        }
        if (focusUp) m_focus->raise();
        else if (auto *pv = FileView::sharedPreview();
                 pv && pv->isVisible() && pv->parentWidget() == this)
            pv->raise();
    }
    ChildPane *MainWindow::leafAtGlobal(QPoint globalPos) const {
        auto *pp = currentParent();
        if (!pp) return nullptr;
        for (ChildPane *leaf : pp->visibleLeaves()) {
            QRect r(leaf->mapToGlobal(QPoint(0, 0)), leaf->size());
            if (r.contains(globalPos)) return leaf;
        }
        return nullptr;
    }
    int MainWindow::snapZoneAt(QPoint globalPos) {
        if (!m_snap || m_snap->isHidden()) return -1;
        return m_snap->zoneAt(m_snap->mapFromGlobal(globalPos));
    }
    void MainWindow::showSnap(QPoint globalPos, const QString &ghost) {
        if (!m_snap) return;
        // Snap box = exact half of the child under the cursor:
        // dropping splits THAT child, recursively.
        ChildPane *leaf = leafAtGlobal(globalPos);
        QWidget *base = leaf ? static_cast<QWidget *>(leaf)
                             : static_cast<QWidget *>(currentParent());
        if (!base) base = m_tabs;
        m_snapTarget = leaf;
        QRect r(base->mapTo(this, QPoint(0, 0)), base->size());
        m_snap->setGeometry(r);
        m_snap->zone = m_snap->zoneAt(m_snap->mapFromGlobal(globalPos));
        m_snap->ghostText = ghost;
        m_snap->ghostPos = m_snap->mapFromGlobal(globalPos);
        m_snap->show();
        m_snap->raise();
        m_snap->update();
    }
    void MainWindow::hideSnap() {
        if (m_snap) {
            m_snap->hide();
            m_snap->zone = -1;
            m_snap->ghostText.clear();
        }
        m_snapTarget = nullptr;
    }
    void MainWindow::moveTabToOtherPane(QTabWidget *from, int idx,
                                        int zone) {
        if (!from || idx < 0 || idx >= from->count()) return;
        QWidget *page = from->widget(idx);
        QWidget *parent = m_tabs->currentWidget();
        if (page == parent) { // into itself: copy split
            if (auto *leaf = leafOf(view())) splitCopy(leaf, zone);
            return;
        }
        makeChild(parent, page, zone);
    }
    void MainWindow::refreshMemory() {
        qint64 rss = 0;
        QFile f("/proc/self/status");
        if (f.open(QIODevice::ReadOnly))
            for (const QByteArray &line : f.readAll().split('\n'))
                if (line.startsWith("VmRSS:"))
                    rss = QString::fromLatin1(line).split(QChar(' '), Qt::SkipEmptyParts).value(1).toLongLong() * 1024;
        QString ram = humanSize(rss);
        auto *sbtn = findChild<QPushButton *>("soundBtn");
        if (ram != m_ramText ||
            (sbtn && sbtn->isChecked() != g_soundEnabled)) {
            m_ramText = ram; syncChrome();
        }
        // Deduped accounting: duplicate children share pixmaps /
        // vectors, counting them per child inflated tab data 5x.
        QSet<qint64> seenPix;
        QSet<const void *> seenVec;
        // Shared thumbs counted on their own line: seed so tab
        // data excludes them and the breakdown sums to total.
        FileView::seedSharedThumbKeys(seenPix);
        QVector<qint64> tabBytes;
        qint64 allTabs = 0;
        for (int i = 0; m_tabs && i < m_tabs->count(); ++i) {
            auto *pp = dynamic_cast<ParentPage *>(m_tabs->widget(i));
            qint64 bytes = 0;
            if (pp)
                for (ChildPane *leaf : pp->leaves())
                    if (leaf->view)
                        bytes += leaf->view->memoryBytes(seenPix, seenVec);
            tabBytes << bytes;
            allTabs += bytes;
        }
        qint64 shared = FileView::sharedThumbBytes();
        qint64 other = qMax<qint64>(0, rss - allTabs - shared);
        // Retained-but-freed heap (decodes, models, mpv) shows as
        // "other": hand it back periodically when it dominates.
        static qint64 lastTrim = 0;
        qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (rss > 1500LL * 1024 * 1024 && other > rss / 2 &&
            now - lastTrim > 30000) {
            lastTrim = now;
            malloc_trim(0);
        }
        for (int i = 0; m_tabs && i < m_tabs->count(); ++i) {
            auto *pp = dynamic_cast<ParentPage *>(m_tabs->widget(i));
            if (!pp) continue;
            QStringList dirs;
            if (m_activeView && pp->contains(m_activeView) &&
                !m_activeView->dir().isEmpty())
                dirs << m_activeView->dir();
            for (ChildPane *leaf : pp->visibleLeaves())
                if (leaf->view && leaf->view != m_activeView &&
                    !leaf->view->dir().isEmpty())
                    dirs << leaf->view->dir();
            dirs.removeDuplicates();
            m_tabs->tabBar()->setTabToolTip(i,
                QString("%1\nTab data ~%2 · all tabs ~%3 · shared "
                        "thumbs %4 · models %5 · other/retained ~%6 "
                        "· Photon total %7")
                    .arg(dirs.join("\n")).arg(humanSize(tabBytes[i]))
                    .arg(humanSize(allTabs)).arg(humanSize(shared))
                    .arg(Embed::sessionsLoaded() ? "loaded" : "off")
                    .arg(humanSize(other)).arg(humanSize(rss)));
        }
    }
    void MainWindow::setSplitLayout(int zone) {
        m_splitZone = qBound(0, zone, 3);
        if (auto *leaf = leafOf(view())) splitCopy(leaf, m_splitZone);
    }
    void MainWindow::toggleSplit() {
        // F3: split active child copy; again hides the rest of
        // the tree (stashed in the parent); again restores it.
        ParentPage *pp = currentParent();
        if (!pp) return;
        QHash<FileView *, FileView::ScrollAnchor> anchors;
        forEachView([&](FileView *fv) {
            anchors[fv] = fv->scrollAnchor();
        });
        auto restore = [this, anchors] {
            for (auto it = anchors.begin(); it != anchors.end(); ++it)
                it.key()->restoreScrollAnchor(it.value());
        };
        if (pp->stashed) {
            QWidget *stash = pp->stashed;
            pp->stashed = nullptr;
            auto leaves = pp->visibleLeaves();
            if (!leaves.isEmpty())
                splitLeaf(pp, leaves.first(), stash, 1);
            else
                pp->setRoot(stash);
        } else if (pp->visibleLeaves().size() > 1) {
            ChildPane *keep = leafOf(view());
            if (!keep) keep = pp->visibleLeaves().first();
            detachNode(pp, keep);
            pp->stashed = pp->root;
            if (pp->stashed) {
                pp->stashed->setParent(pp);
                pp->stashed->hide();
            }
            pp->root = nullptr;
            pp->setRoot(keep);
            activateView(keep->view);
        } else if (auto *leaf = leafOf(view())) {
            splitCopy(leaf, m_splitZone);
        }
        refreshParentTabs();
        syncChrome();
        restore();
        QTimer::singleShot(0, this, restore);
    }
    bool MainWindow::handlePaneEvent(QObject *obj, QEvent *ev) {
        // Dragging a parent tab: blue snap box over the child
        // under the cursor + translucent ghost in hand. Drop on
        // a parent tab (dwell) or into a child = become its child.
        if (m_tabs && obj == m_tabs->tabBar()) {
            QTabWidget *tw = m_tabs;
            if (ev->type() == QEvent::DragEnter ||
                ev->type() == QEvent::DragMove ||
                ev->type() == QEvent::DragLeave ||
                ev->type() == QEvent::Drop) {
                if (ev->type() == QEvent::DragLeave) {
                    clearDragTabGlow();
                    return true;
                }
                auto *de = static_cast<QDropEvent *>(ev);
                if (!de->mimeData()->hasUrls()) return false;
                int idx = tw->tabBar()->tabAt(de->position().toPoint());
                auto *pp = idx >= 0 ? dynamic_cast<ParentPage *>(
                                          tw->widget(idx)) : nullptr;
                FileView *v = pp && m_activeView &&
                                      pp->contains(m_activeView)
                                  ? m_activeView
                                  : pageView(tw->widget(idx));
                bool ok = v && v->dir().startsWith('/') &&
                          QFileInfo(v->dir()).isDir();
                if (!ok) { clearDragTabGlow(); de->ignore(); return true; }
                bool copy = de->modifiers() & Qt::ControlModifier;
                if (ev->type() == QEvent::Drop) {
                    clearDragTabGlow();
                    QStringList paths;
                    for (const QUrl &u : de->mimeData()->urls())
                        if (u.isLocalFile()) paths << u.toLocalFile();
                    v->dropPathsTo(paths, copy, v->dir());
                    de->setDropAction(copy ? Qt::CopyAction
                                           : Qt::MoveAction);
                    de->accept();
                } else {
                    setDragTabGlow(tw, idx);
                    de->setDropAction(copy ? Qt::CopyAction
                                           : Qt::MoveAction);
                    de->accept();
                }
                return true;
            }
            if (ev->type() == QEvent::MouseButtonDblClick) {
                auto *me = static_cast<QMouseEvent *>(ev);
                if (me->button() == Qt::LeftButton &&
                    tw->tabBar()->tabAt(me->pos()) >= 0) {
                    emit tw->tabBar()->customContextMenuRequested(me->pos());
                    return true;
                }
            } else if (ev->type() == QEvent::MouseButtonPress) {
                auto *me = static_cast<QMouseEvent *>(ev);
                m_tabDragStart = me->pos();
                m_tabDragIndex = tw->tabBar()->tabAt(me->pos());
                m_tabDragSource = tw;
                m_tabDragPage = m_tabDragIndex >= 0
                    ? tw->widget(m_tabDragIndex) : nullptr;
                m_tabDragPrevParent = tw->currentWidget();
                m_tabDropParent = nullptr;
                m_tabDropCandidate = nullptr;
            } else if (ev->type() == QEvent::MouseMove &&
                       m_tabDragSource == tw && m_tabDragIndex >= 0) {
                auto *me = static_cast<QMouseEvent *>(ev);
                if (!(me->buttons() & Qt::LeftButton)) return false;
                bool outside = me->pos().y() > tw->tabBar()->height() + 4 ||
                     me->pos().x() < -4 ||
                     me->pos().x() > tw->tabBar()->width() + 4;
                if (outside) {
                    m_tabDropParent = nullptr;
                    m_tabDropCandidate = nullptr;
                    clearDragTabGlow();
                    QString ghost;
                    if (auto *pp = dynamic_cast<ParentPage *>(
                            m_tabDragPage))
                        ghost = parentLabel(pp);
                    showSnap(me->globalPosition().toPoint(), ghost);
                } else {
                    // In-hand ghost while reordering/dwelling
                    // (native movable drag is off, see setup).
                    if ((me->pos() - m_tabDragStart)
                            .manhattanLength() > 12 && m_snap) {
                        m_snapTarget = nullptr;
                        m_snap->setGeometry(rect());
                        m_snap->zone = -1;
                        if (auto *pp = dynamic_cast<ParentPage *>(
                                m_tabDragPage))
                            m_snap->ghostText = parentLabel(pp);
                        m_snap->ghostPos =
                            mapFromGlobal(me->globalPosition().toPoint());
                        m_snap->show();
                        m_snap->raise();
                        m_snap->update();
                    } else if (m_snap && !m_snap->isHidden()) {
                        hideSnap();
                    }
                    int over = tw->tabBar()->tabAt(me->pos());
                    QWidget *overPage = over >= 0
                        ? tw->widget(over) : nullptr;
                    if (!overPage || overPage == m_tabDragPage) {
                        m_tabDropCandidate = nullptr;
                        m_tabDropParent = nullptr;
                        clearDragTabGlow();
                    } else if (overPage != m_tabDropCandidate) {
                        m_tabDropCandidate = overPage;
                        m_tabDropParent = nullptr;
                        m_tabDropSince =
                            QDateTime::currentMSecsSinceEpoch();
                        clearDragTabGlow();
                    } else if (QDateTime::currentMSecsSinceEpoch() -
                                   m_tabDropSince >= 350) {
                        m_tabDropParent = overPage;
                        setDragTabGlow(tw, over);
                    }
                }
            } else if (ev->type() == QEvent::MouseButtonRelease &&
                       m_tabDragSource == tw) {
                auto *me = static_cast<QMouseEvent *>(ev);
                // Ghost overlay covers the window while dragging
                // on the bar; its zone must not turn a bar
                // release (reorder/dwell) into a pane split.
                bool outsideBar =
                    me->pos().y() > tw->tabBar()->height() + 4 ||
                    me->pos().x() < -4 ||
                    me->pos().x() > tw->tabBar()->width() + 4;
                int zone = outsideBar
                    ? snapZoneAt(me->globalPosition().toPoint()) : -1;
                ChildPane *target = outsideBar ? m_snapTarget
                                               : nullptr;
                hideSnap();
                QWidget *page = m_tabDragPage;
                QWidget *prevParent = m_tabDragPrevParent;
                QWidget *dropParent = m_tabDropParent;
                m_tabDragIndex = -1; m_tabDragSource = nullptr;
                m_tabDragPage = nullptr;
                m_tabDragPrevParent = nullptr;
                m_tabDropParent = nullptr;
                m_tabDropCandidate = nullptr;
                clearDragTabGlow();
                if (page && dropParent && dropParent != page) {
                    makeChild(dropParent, page, 1);
                    return true;
                }
                bool intoPane = me->pos().y() >
                    tw->tabBar()->height() + 50;
                if (page && (zone >= 0 || intoPane)) {
                    if (page == prevParent) {
                        // Into itself: copy of selected child split
                        // into the child under the cursor.
                        ChildPane *t = target ? target : leafOf(view());
                        if (t) splitCopy(t, zone >= 0 ? zone : 1);
                        return true;
                    }
                    QWidget *parent = nullptr;
                    if (prevParent && prevParent != page &&
                        tw->indexOf(prevParent) >= 0)
                        parent = prevParent;
                    else
                        for (int i = 0; i < tw->count(); ++i)
                            if (tw->widget(i) != page) {
                                parent = tw->widget(i);
                                break;
                            }
                    if (parent)
                        makeChild(parent, page, zone >= 0 ? zone : 1,
                                  target);
                    return true;
                }
                // Dropped back on the bar, no dwell target:
                // manual reorder (movable is off).
                if (page && (me->pos() - m_tabDragStart)
                                .manhattanLength() > 12) {
                    int from = tw->indexOf(page);
                    int to = tw->tabBar()->tabAt(me->pos());
                    if (to < 0 && tw->count() > 0 &&
                        me->pos().x() > tw->tabBar()
                                            ->tabRect(tw->count() - 1)
                                            .right())
                        to = tw->count() - 1;
                    if (from >= 0 && to >= 0 && to != from) {
                        tw->tabBar()->moveTab(from, to);
                        syncChrome();
                    }
                    return true;
                }
            }
        }
        if (ev->type() == QEvent::MouseButtonPress) {
            for (QWidget *w = qobject_cast<QWidget *>(obj); w;
                 w = w->parentWidget())
                if (auto *v = qobject_cast<FileView *>(w)) {
                    if (parentPageOf(v)) activateView(v);
                    break;
                }
        }
        return false;
    }
