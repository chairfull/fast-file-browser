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
                updateChildChip(); // pills back after focus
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
        auto tryGo = [this, dlg, edit, err, v] {
            QString e;
            if (resolveGoToFolder(edit->text(), &e).isEmpty()) {
                err->setText(e); err->show(); edit->setFocus(); edit->selectAll();
                return;
            }
            dlg->accept();
            goToFolderPath(edit->text(), v);
        };
        connect(edit, &QLineEdit::returnPressed, dlg, tryGo);
        connect(buttons, &QDialogButtonBox::accepted, dlg, tryGo);
        connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
        dlg->show();
        edit->setFocus();
        edit->selectAll();
    }
    void MainWindow::navigatePlace(const QString &path, FileView *v, QTabWidget *tw) {
        m_activeTabs = tw;
        if (path == "photon://pinboard") {
            addTab(QDir::homePath(), tw);
            if (view()) view()->openPinboard();
        } else if (QGuiApplication::keyboardModifiers() & Qt::ControlModifier) {
            addTab(path, tw);
        } else if (v && !v->pinboardName().isEmpty()) {
            addTab(path, tw);
        } else if (v) {
            if (tw == m_tabs) activateView(v);
            else tw->setCurrentWidget(v);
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
        setWindowTitle("Photon");
        resize(1280, 820);
        QSettings &settings = appSettings();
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
            if (auto *v = pageView(m_tabs->currentWidget()))
                v->setFilter(m_filterEdit->text());
        });
        m_filterEdit2 = new QLineEdit(this);
        m_filterEdit2->setPlaceholderText("Filter right pane");
        m_filterEdit2->setClearButtonEnabled(true);
        m_filterEdit2->hide();
        connect(m_filterEdit2, &QLineEdit::textChanged, this, [this] {
            if (auto *v = qobject_cast<FileView *>(m_tabs2->currentWidget()))
                v->setFilter(m_filterEdit2->text());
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
        m_tabs = new QTabWidget(this);
        m_tabs2 = new QTabWidget(this);
        m_activeTabs = m_tabs;
        setupTabWidget(m_tabs);
        setupTabWidget(m_tabs2);
        m_tabs2->hide();
        // No window-level pane splitter: the child pane lives
        // inside the current hero page (HeroPage::split), so
        // the hero tab bar stays full width. m_paneSplit points
        // at the current hero's splitter while attached.
        m_snap = new SnapOverlay(this);
        // Child pane label: floating top-left inside the child
        // pane, no x. Hover = solid, right-click = menu,
        // drag = re-snap to an edge (centre release = unsplit).
        m_childChip = new QLabel(this);
        m_childChip->setObjectName("childChip");
        m_childChip->setFocusPolicy(Qt::NoFocus);
        m_childChip->setContextMenuPolicy(Qt::CustomContextMenu);
        m_childChip->installEventFilter(this);
        m_childChip->hide();
        m_hiddenChip = new QLabel(this);
        m_hiddenChip->setObjectName("hiddenChip");
        m_hiddenChip->setFocusPolicy(Qt::NoFocus);
        m_hiddenChip->installEventFilter(this);
        m_hiddenChip->hide();
        connect(m_childChip, &QWidget::customContextMenuRequested,
                this, [this](const QPoint &pos) {
            QMenu menu(this);
            for (int i = 0; i < m_tabs2->count(); ++i) {
                QAction *a = menu.addAction(m_tabs2->tabText(i));
                a->setCheckable(true);
                a->setChecked(i == m_tabs2->currentIndex());
                connect(a, &QAction::triggered, this, [this, i] {
                    m_tabs2->setCurrentIndex(i);
                    m_activeTabs = m_tabs2; syncChrome();
                });
            }
            menu.addSeparator();
            menu.addAction("Close child tab", this, [this] {
                int i = m_tabs2->currentIndex();
                if (i >= 0) emit m_tabs2->tabCloseRequested(i);
            });
            menu.addAction("Move to top bar", this,
                           [this] { promoteChild(); });
            menu.exec(m_childChip->mapToGlobal(pos));
        });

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
    bool MainWindow::restoreSession() {
        QSettings &settings = appSettings();
        // v2: each hero with its own children.
        QVariantList heroes =
            settings.value("session/heroes").toList();
        if (!heroes.isEmpty()) {
            int cur = qBound(0,
                settings.value("session/heroIdx", 0).toInt(),
                int(heroes.size()) - 1);
            for (const QVariant &hv : heroes) {
                QVariantMap h = hv.toMap();
                QString dir = h.value("dir").toString();
                if (!QFileInfo(dir).isDir()) continue;
                addTab(dir, m_tabs);
                for (const QString &d :
                     h.value("children").toStringList())
                    if (QFileInfo(d).isDir()) addTab(d, m_tabs2);
                if (m_tabs2->count() > 0) {
                    m_tabs2->setCurrentIndex(qBound(0,
                        h.value("childIdx", 0).toInt(),
                        m_tabs2->count() - 1));
                    m_splitZone = h.value("zone", 1).toInt();
                    if (h.value("splitOpen", true).toBool()) {
                        m_tabs2->show();
                        setSplitLayout(m_splitZone);
                        QList<int> sizes;
                        for (const QVariant &v :
                             h.value("sizes").toList())
                            sizes << v.toInt();
                        if (sizes.size() == 2 && sizes[0] > 0 &&
                            sizes[1] > 0)
                            if (m_paneSplit) m_paneSplit->setSizes(sizes);
                    } else {
                        m_tabs2->hide();
                    }
                }
            }
            if (m_tabs->count() == 0) return false;
            m_tabs->setCurrentIndex(
                qBound(0, cur, m_tabs->count() - 1));
            m_activeTabs = m_tabs;
            syncChrome();
            return true;
        }
        // Legacy: right pane children belong to current hero.
        QStringList left = settings.value("session/left").toStringList();
        QStringList right = settings.value("session/right").toStringList();
        if (left.isEmpty()) return false;
        for (const QString &d : left)
            if (QFileInfo(d).isDir()) addTab(d, m_tabs);
        if (m_tabs->count() == 0) return false;
        m_tabs->setCurrentIndex(qBound(0, settings.value("session/leftIdx", 0).toInt(),
                                       m_tabs->count() - 1));
        for (const QString &d : right)
            if (QFileInfo(d).isDir()) addTab(d, m_tabs2);
        if (m_tabs2->count() > 0) {
            m_tabs2->show();
            m_tabs2->setCurrentIndex(qBound(0, settings.value("session/rightIdx", 0).toInt(),
                                            m_tabs2->count() - 1));
            QList<int> sizes;
            for (const QVariant &v : settings.value("session/splitSizes").toList())
                sizes << v.toInt();
            setSplitLayout(settings.value("session/splitZone", 1).toInt());
            if (sizes.size() == 2 && sizes[0] > 0 && sizes[1] > 0)
                if (m_paneSplit) m_paneSplit->setSizes(sizes);
        }
        m_activeTabs = m_tabs;
        syncChrome();
        return true;
    }
    void MainWindow::saveSession() {
        QSettings &settings = appSettings();
        settings.setAtomicSyncRequired(false);
        auto dirOf = [](QWidget *w) {
            auto *v = pageView(w);
            return v ? v->dir() : QString();
        };
        QVariantList heroes;
        QStringList left;
        for (int i = 0; i < m_tabs->count(); ++i) {
            QWidget *page = m_tabs->widget(i);
            QString dir = dirOf(page);
            if (dir.isEmpty()) continue;
            left << dir;
            QVariantMap h;
            h["dir"] = dir;
            QStringList children;
            int childIdx = 0, zone = 1;
            QList<int> sizes;
            bool splitOpen = false;
            if (page == m_currentHero) {
                for (int j = 0; j < m_tabs2->count(); ++j) {
                    QString d = dirOf(m_tabs2->widget(j));
                    if (!d.isEmpty()) children << d;
                }
                childIdx = m_tabs2->currentIndex();
                zone = m_splitZone;
                sizes = m_paneSplit ? m_paneSplit->sizes()
                                    : QList<int>();
                // isHidden, not isVisible: close hides window first.
                splitOpen = !m_tabs2->isHidden() &&
                            m_tabs2->count() > 0;
            } else if (m_workspaces.contains(page)) {
                const Workspace &ws = m_workspaces[page];
                for (QWidget *w : ws.children) {
                    QString d = dirOf(w);
                    if (!d.isEmpty()) children << d;
                }
                childIdx = ws.childIdx;
                zone = ws.zone;
                sizes = ws.sizes;
                splitOpen = ws.splitOpen;
            }
            h["children"] = children;
            h["childIdx"] = childIdx;
            h["zone"] = zone;
            QVariantList sz;
            for (int v : sizes) sz << v;
            h["sizes"] = sz;
            h["splitOpen"] = splitOpen;
            heroes << h;
        }
        settings.setValue("session/heroes", heroes);
        settings.setValue("session/heroIdx", m_tabs->currentIndex());
        // Legacy keys: current hero only.
        settings.setValue("session/left", left);
        settings.setValue("session/leftIdx", m_tabs->currentIndex());
        QStringList right;
        if (!m_tabs2->isHidden())
            for (int j = 0; j < m_tabs2->count(); ++j) {
                QString d = dirOf(m_tabs2->widget(j));
                if (!d.isEmpty()) right << d;
            }
        settings.setValue("session/right", right);
        settings.setValue("session/rightIdx", m_tabs2->currentIndex());
        if (!m_tabs2->isHidden() && m_paneSplit &&
            m_paneSplit->sizes().size() == 2) {
            settings.setValue("session/splitSizes", QVariant::fromValue(m_paneSplit->sizes()));
            settings.setValue("session/splitZone", m_splitZone);
        }
        settings.sync();
    }
    void MainWindow::closeEvent(QCloseEvent *ev) {
        QElapsedTimer t; t.start();
        hide(); // perceived close is instant; work below is invisible
        if (auto *pv = view()->previewPtr()) pv->hide();
        saveSession();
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
        int hi = heroIndexOf(v);
        if (hi >= 0) {
            m_activeTabs = m_tabs;
            m_tabs->setCurrentIndex(hi);
        } else {
            m_activeTabs = m_tabs2;
            m_tabs2->setCurrentWidget(v);
        }
    }
    // Put the child pane inside the current hero page.
    void MainWindow::attachChildPane() {
        auto *hp = dynamic_cast<HeroPage *>(m_tabs->currentWidget());
        if (!hp) { m_paneSplit = nullptr; return; }
        if (m_tabs2->parentWidget() != hp->split) {
            bool childFirst = m_splitZone == 0 || m_splitZone == 2;
            hp->split->insertWidget(childFirst ? 0 : 1, m_tabs2);
            if (!hp->split->property("chipHooked").toBool()) {
                hp->split->setProperty("chipHooked", true);
                connect(hp->split, &QSplitter::splitterMoved, this,
                        [this] { updateChildChip(); });
            }
        }
        m_paneSplit = hp->split;
    }
    void MainWindow::detachChildPane() {
        if (m_tabs2->parentWidget() != this)
            m_tabs2->setParent(this);
        m_tabs2->hide();
        m_paneSplit = nullptr;
    }
    FileView *MainWindow::view() {
        auto *v = pageView(m_activeTabs->currentWidget());
        if (!v) v = pageView(m_tabs->currentWidget());
        if (!v) { // all tabs closed: dummy keeps callers safe
            if (!m_dummyView) m_dummyView = new FileView(this);
            v = m_dummyView;
        }
        return v;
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
        if (path.startsWith("📌")) return QColor(255, 80, 180);
        if (FileView::isInTrash(path)) return QColor(230, 40, 40);
        return QColor();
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
        tw->setMovable(true);
        tw->tabBar()->setAcceptDrops(true); // drop files onto a tab
        tw->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
        tw->tabBar()->installEventFilter(this);
        connect(tw->tabBar(), &QTabBar::tabBarClicked, this, [this, tw](int idx) {
            m_activeTabs = tw;
            if (auto *v = pageView(tw->widget(idx))) v->setFocus();
            syncChrome();
        });
        connect(tw->tabBar(), &QWidget::customContextMenuRequested, this, [this, tw](const QPoint &pos) {
            int idx = tw->tabBar()->tabAt(pos);
            if (idx < 0) return;
            auto *v = pageView(tw->widget(idx));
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
                    tw->setTabText(idx, "👤 " + name.trimmed());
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
                forEachView([](FileView *fv) { fv->updateScroll(); fv->update(); });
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
            menu.addAction(tw == m_tabs ? "Make child of current tab"
                                         : "Move to top bar",
                           this, [this, tw, idx] { moveTabToOtherPane(tw, idx); });
            menu.addAction("Close tab", this, [this, tw, idx] {
                // Same as tabCloseRequested (X): last right tab hides
                // the pane, active pane resets, split button syncs.
                // (Old code hid the pane but left tab+active+button.)
                emit tw->tabCloseRequested(idx);
            });
            menu.exec(tw->tabBar()->mapToGlobal(pos));
        });
        connect(tw, &QTabWidget::tabCloseRequested, this, [this, tw](int i) {
            QWidget *w = tw->widget(i);
            tw->removeTab(i);
            if (tw == m_tabs) closeWorkspace(w); // children belong to hero
            closeViewAsync(w);
            if (tw->count() == 0) {
                if (tw == m_tabs2) { detachChildPane(); m_activeTabs = m_tabs; }
                syncChrome(); // zero tabs is allowed
            }
        });
        connect(tw, &QTabWidget::currentChanged, this, [this, tw] {
            if (m_switchingHero) return;
            if (tw == m_tabs) switchHero(tw->currentWidget());
            if (tw->currentWidget()) {
                m_activeTabs = tw; syncChrome();
                if (auto *v = pageView(tw->currentWidget()))
                    v->queueEmbeddings();
            }
        });
    }

    // Each hero tab is a workspace: m_tabs2 shows only the
    // current hero's children; other heroes' children are
    // stashed detached and restored on switch.
    void MainWindow::stashWorkspace() {
        if (!m_currentHero) return;
        Workspace ws;
        ws.zone = m_splitZone;
        ws.sizes = m_paneSplit ? m_paneSplit->sizes() : QList<int>();
        ws.splitOpen = !m_tabs2->isHidden() && m_tabs2->count() > 0;
        ws.childIdx = m_tabs2->currentIndex();
        m_switchingHero = true;
        while (m_tabs2->count() > 0) {
            QWidget *w = m_tabs2->widget(0);
            ws.children << w;
            ws.labels << m_tabs2->tabText(0);
            m_tabs2->removeTab(0);
            w->setParent(this);
            w->hide();
        }
        m_switchingHero = false;
        detachChildPane();
        if (!ws.children.isEmpty() || ws.splitOpen)
            m_workspaces[m_currentHero] = ws;
        else
            m_workspaces.remove(m_currentHero);
    }
    void MainWindow::restoreWorkspace(QWidget *hero) {
        m_currentHero = hero;
        Workspace ws = m_workspaces.take(hero);
        m_switchingHero = true;
        for (int i = 0; i < ws.children.size(); ++i) {
            QWidget *w = ws.children[i];
            if (auto *fv = qobject_cast<FileView *>(w))
                fv->setChildPane(true);
            int idx = m_tabs2->addTab(w, ws.labels.value(i));
            if (auto *fv = qobject_cast<FileView *>(w))
                m_tabs2->tabBar()->setTabTextColor(
                    idx, tabColorFor(fv->dir()));
        }
        if (!ws.children.isEmpty())
            m_tabs2->setCurrentIndex(
                qBound(0, ws.childIdx, m_tabs2->count() - 1));
        m_switchingHero = false;
        m_splitZone = ws.zone;
        if (ws.splitOpen && m_tabs2->count() > 0) {
            setSplitLayout(ws.zone); // attaches inside hero
            m_tabs2->show();
            if (ws.sizes.size() == 2 && ws.sizes[0] > 0 &&
                ws.sizes[1] > 0 && m_paneSplit)
                m_paneSplit->setSizes(ws.sizes);
        } else {
            detachChildPane();
        }
        updateChildChip();
    }
    void MainWindow::switchHero(QWidget *hero) {
        if (hero == m_currentHero) return;
        stashWorkspace();
        restoreWorkspace(hero);
    }
    void MainWindow::closeWorkspace(QWidget *hero) {
        // Visible children were stashed by the hero switch that
        // removeTab triggered; stashed ones are here directly.
        Workspace ws = m_workspaces.take(hero);
        for (QWidget *w : ws.children) closeViewAsync(w);
        if (m_currentHero == hero) m_currentHero = nullptr;
    }
    void MainWindow::makeChild(QWidget *hero, QWidget *page, int zone) {
        if (!hero || !page || hero == page) return;
        // Page's own children merge in as siblings.
        Workspace own;
        bool hadOwn = false;
        if (page == m_currentHero) {
            stashWorkspace();
            own = m_workspaces.take(page);
            hadOwn = true;
        } else if (m_workspaces.contains(page)) {
            own = m_workspaces.take(page);
            hadOwn = true;
        }
        QString label;
        int hi = m_tabs->indexOf(page);
        if (hi >= 0) {
            label = m_tabs->tabText(hi);
            m_switchingHero = true;
            m_tabs->removeTab(hi);
            m_switchingHero = false;
        }
        if (m_currentHero != hero) {
            stashWorkspace();
            m_switchingHero = true;
            m_tabs->setCurrentWidget(hero);
            m_switchingHero = false;
            restoreWorkspace(hero);
        }
        auto addChild = [this](QWidget *w, const QString &lab) {
            if (auto *fv = qobject_cast<FileView *>(w))
                fv->setChildPane(true);
            int i = m_tabs2->addTab(w, lab);
            if (auto *fv = qobject_cast<FileView *>(w))
                m_tabs2->tabBar()->setTabTextColor(
                    i, tabColorFor(fv->dir()));
            return i;
        };
        // Child pages are bare FileViews; unwrap the hero page.
        QWidget *childPage = page;
        if (auto *hp = dynamic_cast<HeroPage *>(page)) {
            childPage = hp->view ? static_cast<QWidget *>(hp->view)
                                 : hp->content;
            childPage->setParent(this);
            hp->deleteLater();
        }
        int idx = addChild(childPage, label);
        if (hadOwn)
            for (int i = 0; i < own.children.size(); ++i)
                addChild(own.children[i], own.labels.value(i));
        m_tabs2->setCurrentIndex(idx);
        setSplitLayout(zone); // attaches inside hero
        m_tabs2->show();
        m_activeTabs = m_tabs2;
        syncChrome();
        if (auto *fv = pageView(childPage)) fv->setFocus();
    }
    void MainWindow::promoteChild(int idx) {
        if (idx < 0) idx = m_tabs2->currentIndex();
        if (idx < 0 || idx >= m_tabs2->count()) return;
        QWidget *w = m_tabs2->widget(idx);
        QString label = m_tabs2->tabText(idx);
        m_switchingHero = true;
        m_tabs2->removeTab(idx);
        m_switchingHero = false;
        if (auto *fv = qobject_cast<FileView *>(w))
            fv->setChildPane(false);
        if (m_tabs2->count() == 0) detachChildPane();
        int i = m_tabs->addTab(new HeroPage(w, pageView(w)), label);
        ensureCloseButtons(m_tabs);
        if (auto *fv = qobject_cast<FileView *>(w))
            m_tabs->tabBar()->setTabTextColor(i, tabColorFor(fv->dir()));
        // Becoming current hero stashes the old workspace.
        m_tabs->setCurrentIndex(i);
        m_activeTabs = m_tabs;
        syncChrome();
        if (auto *fv = qobject_cast<FileView *>(w)) fv->setFocus();
    }
    // Child pane snaps to one edge INSIDE the current hero
    // page. Left/top put the child first in that page's
    // splitter; the hero tab bar above stays full width.
    void MainWindow::setSplitLayout(int zone) {
        m_splitZone = qBound(0, zone, 3);
        attachChildPane();
        if (!m_paneSplit) return;
        bool vert = m_splitZone >= 2;
        m_paneSplit->setOrientation(vert ? Qt::Vertical
                                         : Qt::Horizontal);
        bool childFirst = m_splitZone == 0 || m_splitZone == 2;
        if ((m_paneSplit->widget(0) == m_tabs2) != childFirst)
            m_paneSplit->insertWidget(0, childFirst ? m_tabs2
                : dynamic_cast<HeroPage *>(
                      m_tabs->currentWidget())->content);
        QWidget *heroPane = m_tabs->currentWidget();
        int total = vert ? heroPane->height() : heroPane->width();
        if (!m_tabs2->isHidden() && total > 0)
            m_paneSplit->setSizes({total / 2, total / 2});
        updateChildChip();
    }
    void MainWindow::updateChildChip() {
        if (!m_childChip || !m_tabs2) return;
        bool split = !m_tabs2->isHidden() && m_tabs2->count() > 0;
        m_tabs2->tabBar()->setVisible(!split);
        if (!split) {
            m_childChip->hide();
            if (m_hiddenChip) m_hiddenChip->hide();
            return;
        }
        int i = m_tabs2->currentIndex();
        auto *fv = i >= 0 ? qobject_cast<FileView *>(
                                m_tabs2->widget(i)) : nullptr;
        m_childChip->setText(i >= 0 ? m_tabs2->tabText(i) : QString());
        m_childChip->setToolTip(fv ? fv->dir() : QString());
        auto fit = [](QLabel *l) {
            l->adjustSize();
            l->resize(qMax(l->width(),
                l->fontMetrics().horizontalAdvance(l->text()) + 22),
                qMax(l->height(), 22));
        };
        fit(m_childChip);
        QPoint p = m_tabs2->mapTo(this, QPoint(10, 8));
        m_childChip->move(p);
        bool hot = m_childChip->underMouse() || m_chipDragging;
        QString style = QString(
            "QLabel{border:1px solid rgba(120,120,120,%1);"
            "border-radius:4px;padding:1px 8px;"
            "background:rgba(40,40,40,%2);color:rgba(255,255,255,%3);}")
            .arg(hot ? 220 : 140).arg(hot ? 225 : 175)
            .arg(hot ? 255 : 235);
        m_childChip->setStyleSheet(style);
        m_childChip->show();
        m_childChip->raise();
        // Hidden count: own bubble beside the folder name,
        // same style, click shows everything.
        QString hidden = fv ? fv->hiddenLabel() : QString();
        if (m_hiddenChip && !hidden.isEmpty()) {
            m_hiddenChip->setText(hidden);
            fit(m_hiddenChip);
            m_hiddenChip->move(p.x() + m_childChip->width() + 6, p.y());
            m_hiddenChip->setStyleSheet(style);
            m_hiddenChip->show();
            m_hiddenChip->raise();
        } else if (m_hiddenChip) {
            m_hiddenChip->hide();
        }
        // Pills never over focus/preview: hiddenChanged etc. call
        // us while they are up and raise() put pills on top.
        if (m_focus && m_focus->isVisible()) {
            m_childChip->hide();
            if (m_hiddenChip) m_hiddenChip->hide();
            m_focus->raise();
        } else if (auto *pv = FileView::sharedPreview();
                   pv && pv->isVisible() && pv->parentWidget() == this) {
            pv->raise();
        }
    }
    int MainWindow::snapZoneAt(QPoint globalPos) {
        if (!m_snap || m_snap->isHidden()) return -1;
        return m_snap->zoneAt(m_snap->mapFromGlobal(globalPos));
    }
    void MainWindow::showSnap(QPoint globalPos) {
        if (!m_snap) return;
        // Based on the current hero pane, not the whole window:
        // with a split up, zones are halves of the hero side.
        QWidget *heroPane = m_tabs->currentWidget();
        if (!heroPane) heroPane = m_tabs;
        QRect r(heroPane->mapTo(this, QPoint(0, 0)), heroPane->size());
        m_snap->setGeometry(r);
        m_snap->zone = m_snap->zoneAt(m_snap->mapFromGlobal(globalPos));
        m_snap->show();
        m_snap->raise();
        m_snap->update();
    }
    void MainWindow::hideSnap() {
        if (m_snap) { m_snap->hide(); m_snap->zone = -1; }
    }
    void MainWindow::moveTabToOtherPane(QTabWidget *from, int idx, int zone) {
        if (idx < 0 || idx >= from->count()) return;
        QWidget *page = from->widget(idx);
        if (from == m_tabs2) { promoteChild(idx); return; }
        QWidget *hero = m_tabs->currentWidget();
        if (page == hero) {
            // Current hero: split a copy of itself as its child.
            if (auto *fv = pageView(page)) {
                addTab(fv->dir(), m_tabs2);
                setSplitLayout(zone);
                m_tabs2->show();
                setSplitLayout(zone);
                syncChrome();
            }
            return;
        }
        makeChild(hero, page, zone);
    }
    void MainWindow::refreshMemory() {
        qint64 rss = 0;
        QFile f("/proc/self/status");
        if (f.open(QIODevice::ReadOnly))
            for (const QByteArray &line : f.readAll().split('\n'))
                if (line.startsWith("VmRSS:"))
                    rss = QString::fromLatin1(line).split(QChar(' '), Qt::SkipEmptyParts).value(1).toLongLong() * 1024; // VmRSS:\t   N kB
        QString ram = humanSize(rss);
        if (ram != m_ramText) { m_ramText = ram; syncChrome(); }
        // Per-tab tooltip: entries + thumbs estimate, Chrome-style.
        for (QTabWidget *tw : {m_tabs, m_tabs2})
            for (int i = 0; i < tw->count(); ++i) {
                auto *v = pageView(tw->widget(i));
                if (!v) continue;
                qint64 bytes = 0;
                for (const Entry &e : v->entriesSnapshot()) {
                    bytes += 512 + e.dinoEmb.size()*4 + e.clipEmb.size()*4;
                    if (!e.thumb.isNull())
                        bytes += qint64(e.thumb.width()) * e.thumb.height() * 4;
                }
                tw->tabBar()->setTabToolTip(i, QString("%1\nTab data ~%2 · Photon total %3")
                    .arg(v->dir()).arg(humanSize(bytes)).arg(humanSize(rss)));
            }
    }
    void MainWindow::toggleSplit() {
        // Current hero's workspace only. Off hides its children
        // (kept, belonging to this hero); on restores them, or
        // splits a copy of the hero if it has none yet.
        QHash<FileView *, FileView::ScrollAnchor> anchors;
        forEachView([&](FileView *fv) {
            anchors[fv] = fv->scrollAnchor();
        });
        auto restore = [this, anchors] {
            for (auto it = anchors.begin(); it != anchors.end(); ++it)
                it.key()->restoreScrollAnchor(it.value());
        };
        if (m_tabs2->isHidden()) {
            FileView *src = pageView(m_tabs->currentWidget());
            auto srcAnchor = src ? src->scrollAnchor()
                                 : FileView::ScrollAnchor();
            if (m_tabs2->count() == 0 && src) {
                FileView *nv = addTab(src->dir(), m_tabs2);
                if (nv) nv->restoreScrollAnchor(srcAnchor);
            }
            setSplitLayout(m_splitZone); // attaches inside hero
            m_tabs2->show();
            setSplitLayout(m_splitZone);
            syncChrome();
        } else {
            detachChildPane();
            if (m_filterEdit2) m_filterEdit2->hide();
            m_activeTabs = m_tabs;
            updateChildChip();
            syncChrome();
        }
        restore();
        QTimer::singleShot(0, this, restore); // after splitter layout
    }
    bool MainWindow::handlePaneEvent(QObject *obj, QEvent *ev) {
        if (obj == m_hiddenChip) {
            if (ev->type() == QEvent::MouseButtonRelease) {
                auto *me = static_cast<QMouseEvent *>(ev);
                if (me->button() == Qt::LeftButton)
                    if (auto *v = qobject_cast<FileView *>(
                            m_tabs2->currentWidget()))
                        v->showEverything();
                return true;
            }
            return false;
        }
        // Child chip: hover solid, drag to re-snap / promote.
        if (obj == m_childChip) {
            if (ev->type() == QEvent::Enter ||
                ev->type() == QEvent::Leave) {
                QTimer::singleShot(0, this, [this] { updateChildChip(); });
            } else if (ev->type() == QEvent::MouseButtonPress) {
                auto *me = static_cast<QMouseEvent *>(ev);
                if (me->button() == Qt::LeftButton) {
                    m_chipDragStart = me->globalPosition().toPoint();
                    m_chipDragging = false;
                }
            } else if (ev->type() == QEvent::MouseMove) {
                auto *me = static_cast<QMouseEvent *>(ev);
                QPoint g = me->globalPosition().toPoint();
                if ((me->buttons() & Qt::LeftButton) &&
                    (g - m_chipDragStart).manhattanLength() > 12) {
                    m_chipDragging = true;
                    showSnap(g);
                    updateChildChip();
                }
            } else if (ev->type() == QEvent::MouseButtonRelease) {
                auto *me = static_cast<QMouseEvent *>(ev);
                if (me->button() == Qt::LeftButton && m_chipDragging) {
                    int zone = snapZoneAt(me->globalPosition().toPoint());
                    m_chipDragging = false;
                    hideSnap();
                    if (zone >= 0) setSplitLayout(zone);
                    else promoteChild(); // centre: back to top bar
                    syncChrome();
                    return true;
                }
                if (me->button() == Qt::LeftButton) {
                    m_activeTabs = m_tabs2;
                    if (auto *v = qobject_cast<FileView *>(
                            m_tabs2->currentWidget())) v->setFocus();
                    syncChrome();
                }
            }
            return false;
        }
        // Dragging a tab to a window edge snaps it as child pane;
        // blue segments show the zones while dragging.
        for (QTabWidget *tw : {m_tabs, m_tabs2}) {
            if (tw && obj == tw->tabBar()) {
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
                    auto *v = idx >= 0 ? pageView(tw->widget(idx))
                                       : nullptr;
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
                        // Double-click tab = right-click tab menu.
                        emit tw->tabBar()->customContextMenuRequested(me->pos());
                        return true;
                    }
                } else if (ev->type() == QEvent::MouseButtonPress) {
                    auto *me = static_cast<QMouseEvent *>(ev);
                    m_tabDragStart = me->pos();
                    m_tabDragIndex = tw->tabBar()->tabAt(me->pos());
                    m_tabDragSource = tw;
                    // Filter runs before the tab bar switches:
                    // remember hero we were in + dragged page.
                    m_tabDragPage = m_tabDragIndex >= 0
                        ? tw->widget(m_tabDragIndex) : nullptr;
                    m_tabDragPrevHero = m_tabs->currentWidget();
                    m_tabDropHero = nullptr;
                    m_tabDropCandidate = nullptr;
                } else if (ev->type() == QEvent::MouseMove &&
                           m_tabDragSource == tw && m_tabDragIndex >= 0) {
                    auto *me = static_cast<QMouseEvent *>(ev);
                    if (!(me->buttons() & Qt::LeftButton)) return false;
                    bool outside = me->pos().y() > tw->tabBar()->height() + 4 ||
                         me->pos().x() < -4 ||
                         me->pos().x() > tw->tabBar()->width() + 4;
                    if (outside) {
                        m_tabDropHero = nullptr;
                        m_tabDropCandidate = nullptr;
                        clearDragTabGlow();
                        // Snap box only once drag leaves tab bar,
                        // so plain reordering never snaps.
                        showSnap(me->globalPosition().toPoint());
                    } else {
                        if (m_snap && !m_snap->isHidden()) hideSnap();
                        // Dwell on another hero tab = drop target
                        // (quick pass = reorder). Glow marks it.
                        int over = tw == m_tabs
                            ? tw->tabBar()->tabAt(me->pos()) : -1;
                        QWidget *overPage = over >= 0
                            ? tw->widget(over) : nullptr;
                        if (!overPage || overPage == m_tabDragPage) {
                            m_tabDropCandidate = nullptr;
                            m_tabDropHero = nullptr;
                            clearDragTabGlow();
                        } else if (overPage != m_tabDropCandidate) {
                            m_tabDropCandidate = overPage;
                            m_tabDropHero = nullptr;
                            m_tabDropSince =
                                QDateTime::currentMSecsSinceEpoch();
                            clearDragTabGlow();
                        } else if (QDateTime::currentMSecsSinceEpoch() -
                                       m_tabDropSince >= 350) {
                            m_tabDropHero = overPage;
                            setDragTabGlow(tw, over);
                        }
                    }
                } else if (ev->type() == QEvent::MouseButtonRelease && m_tabDragSource == tw) {
                    auto *me = static_cast<QMouseEvent *>(ev);
                    int zone = snapZoneAt(me->globalPosition().toPoint());
                    hideSnap();
                    QWidget *page = m_tabDragPage;
                    QWidget *prevHero = m_tabDragPrevHero;
                    QWidget *dropHero = m_tabDropHero;
                    m_tabDragIndex = -1; m_tabDragSource = nullptr;
                    m_tabDragPage = nullptr;
                    m_tabDragPrevHero = nullptr;
                    m_tabDropHero = nullptr;
                    m_tabDropCandidate = nullptr;
                    clearDragTabGlow();
                    if (tw == m_tabs && page && dropHero &&
                        dropHero != page) {
                        // Dropped onto a hero tab: its child.
                        makeChild(dropHero, page, 1);
                        return true;
                    }
                    bool intoPane = me->pos().y() >
                        tw->tabBar()->height() + 50;
                    if (tw == m_tabs && page &&
                        (zone >= 0 || intoPane)) {
                        // Into a pane / edge: child of the hero
                        // we were in. Dragging that hero into
                        // itself splits a copy of itself as its
                        // own child (not nested under another).
                        if (page == prevHero) {
                            if (auto *fv = pageView(page)) {
                                addTab(fv->dir(), m_tabs2);
                                setSplitLayout(zone >= 0 ? zone : 1);
                                m_tabs2->show();
                                setSplitLayout(zone >= 0 ? zone : 1);
                                syncChrome();
                            }
                            return true;
                        }
                        QWidget *hero = nullptr;
                        if (prevHero && prevHero != page &&
                            m_tabs->indexOf(prevHero) >= 0)
                            hero = prevHero;
                        else
                            for (int i = 0; i < m_tabs->count(); ++i)
                                if (m_tabs->widget(i) != page) {
                                    hero = m_tabs->widget(i);
                                    break;
                                }
                        if (hero)
                            makeChild(hero, page,
                                      zone >= 0 ? zone : 1);
                        else if (auto *fv = pageView(page)) {
                            addTab(fv->dir(), m_tabs2);
                            setSplitLayout(zone >= 0 ? zone : 1);
                            m_tabs2->show();
                            setSplitLayout(zone >= 0 ? zone : 1);
                            syncChrome();
                        }
                        return true;
                    }
                    if (tw == m_tabs2 && page && zone >= 0) {
                        setSplitLayout(zone);
                        return true;
                    }
                }
            }
        }
        if (ev->type() == QEvent::MouseButtonPress) {
            for (QWidget *w = qobject_cast<QWidget *>(obj); w; w = w->parentWidget())
                if (auto *v = qobject_cast<FileView *>(w)) {
                    m_activeTabs = (heroIndexOf(v) >= 0) ? m_tabs : m_tabs2;
                    syncChrome();
                    break;
                }
        }
        return false;
    }
    void MainWindow::closeViewAsync(QWidget *w) {
        auto *v = pageView(w);
        if (!v) { if (w) w->deleteLater(); return; }
        v->prepareClose();
        v->hide();
        v->setParent(this);
        if (w != v) w->deleteLater(); // hero page wrapper
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [timer, v] {
            if (v->poolsIdle()) { timer->stop(); timer->deleteLater(); v->deleteLater(); }
        });
        timer->start(100);
    }
    FileView *MainWindow::addTab(const QString &dir, QTabWidget *tw) {
        if (!tw) tw = m_activeTabs;
        auto *v = new FileView(this);
        v->setGridMode(m_grid);
        v->m_showHiddenFiles = m_showHiddenFiles;
        v->m_showHiddenFolders = m_showHiddenFolders;
        v->setShowSize(m_showSize);
        v->setHideExt(m_hideExt);
        v->installEventFilter(this);
        v->setChildPane(tw == m_tabs2);
        int i = tw == m_tabs
            ? tw->addTab(new HeroPage(v, v),
                         FileView::dirDisplayName(dir))
            : tw->addTab(v, FileView::dirDisplayName(dir));
        ensureCloseButtons(tw);
        connect(v, &FileView::hiddenChanged, this,
                [this] { updateChildChip(); });
        tw->tabBar()->setTabTextColor(i, tabColorFor(dir));
        connect(v, &FileView::pathChanged, this, [this, v](const QString &p) {
            int hi = heroIndexOf(v);
            QTabWidget *owner = hi >= 0 ? m_tabs : m_tabs2;
            int idx = hi >= 0 ? hi : owner->indexOf(v);
            if (idx < 0) return; // stashed child of another hero
            owner->setTabText(idx, FileView::dirDisplayName(p));
            // Full path lives here now (no breadcrumb bar);
            // refreshMemory appends tab-data stats below it.
            owner->tabBar()->setTabToolTip(idx, p);
            if (!(m_dragGlowTabs == owner && m_dragGlowIndex == idx))
                owner->tabBar()->setTabTextColor(idx, tabColorFor(p));
            else m_dragGlowSaved = tabColorFor(p);
            updateChildChip();
            if (v == view()) {
                syncChrome();
                QSignalBlocker block(m_filterEdit);
                m_filterEdit->clear();
            }
        });
        connect(v, &FileView::focusRequested, this, [this, v](const Entry &e) {
            v->closePreviewIfAny();
            ensureFocusOverlay()->openFocus(e);
        });
        connect(v, &FileView::focusMultiRequested, this,
                [this, v](const QVector<Entry> &entries, bool unionSplit) {
            v->closePreviewIfAny();
            // Shift+Space only: union both panes' selections,
            // hero pane first, deduped by path. Plain Space
            // never touches the other pane.
            QVector<Entry> all;
            QSet<QString> seen;
            auto addAll = [&](const QVector<Entry> &es) {
                for (const Entry &e : es)
                    if (!seen.contains(e.path)) {
                        seen.insert(e.path);
                        all.push_back(e);
                    }
            };
            FileView *left = pageView(m_tabs->currentWidget());
            FileView *right = m_tabs2->isHidden() ? nullptr
                : qobject_cast<FileView *>(m_tabs2->currentWidget());
            if (unionSplit && (v == left || v == right)) {
                if (left) addAll(left->selectedEntries());
                if (right) addAll(right->selectedEntries());
            }
            if (all.isEmpty()) addAll(entries);
            if (all.size() > 1) ensureFocusOverlay()->openMulti(all);
            else if (!all.isEmpty())
                ensureFocusOverlay()->openFocus(all.first());
        });
        connect(v, &FileView::embedProgress, this, [this, v](int done, int total) {
            // Idle: active folder done -> index other open folders.
            if (total >= 0 && done >= total && g_indexingEnabled) {
                bool started = false;
                forEachView([&](FileView *o) {
                    if (!started && o != v && folderIndexingAllowed(o->dir())) {
                        o->queueEmbeddings(true);
                        started = true;
                    }
                });
            }
            if (total == -3) v->setBrainText("🧠 not opted in");
            else if (total == -2) v->setBrainText("🧠 off");
            else if (total < 0) v->setBrainText("🧠 no models");
            else if (total == 0) v->setBrainText("🧠");
            else v->setBrainText(QString("🧠 %1/%2/%3")
                                     .arg(v->faceCheckedCount()).arg(done).arg(total));
            if (v != view()) return;
            if (total == -3) m_embLabel->setText("🧠 folder not opted in (right-click tab)");
            else if (total == -2) m_embLabel->setText("🧠 indexing off");
            else if (total < 0) m_embLabel->setText("🧠 no models");
            else if (total == 0) m_embLabel->clear();
            else {
                QString avg;
                {
                    qint64 now = QDateTime::currentMSecsSinceEpoch();
                    // Rate is per folder/scan: a tab switch, rescan, or
                    // cached-count jump must not inherit the last
                    // folder's rate or count its jump as instant work.
                    if (v->dir() != g_wallDir || total != g_wallTotal ||
                        done < g_wallLastDone) {
                        g_wallDir = v->dir(); g_wallTotal = total;
                        g_wallMsPerFile = 0; g_wallLastDone = -1;
                    }
                    if (g_wallLastDone >= 0 && done > g_wallLastDone &&
                        now > g_wallLastMs && now - g_wallLastMs <= 30000) {
                        double inst = double(now - g_wallLastMs) / (done - g_wallLastDone);
                        g_wallMsPerFile = g_wallMsPerFile > 0
                            ? 0.8 * g_wallMsPerFile + 0.2 * inst : inst;
                    }
                    if (done != g_wallLastDone) { g_wallLastDone = done; g_wallLastMs = now; }
                }
                if (g_wallMsPerFile > 0) {
                    double ms = g_wallMsPerFile;
                    avg = ms >= 1000 ? QString(" · %1s/file").arg(ms / 1000, 0, 'f', 1)
                                     : QString(" · %1ms/file").arg(int(ms));
                }
                m_embLabel->setText(QString("🧠 %1/%2/%3%4")
                                        .arg(v->faceCheckedCount()).arg(done).arg(total).arg(avg));
            }
        });
        connect(v, &FileView::colorFilterRequested, this, [this, v] {
            m_colorTarget = v;
            m_activeTabs = (heroIndexOf(v) >= 0) ? m_tabs : m_tabs2;
            syncChrome();
            if (m_colorBucket >= 0 && !v->paneColorBtn()->isChecked()) {
                clearColorFilter(); return;
            }
            v->paneColorBtn()->setChecked(m_colorBucket >= 0);
            showColorPopup(v->paneColorBtn());
        });
        connect(v, &FileView::openInNewTab, this, [this](const QString &p) { addTab(p); });
        connect(v, &FileView::personTabRequested, this,
                [this](const QVector<Entry> &entries, const QString &label,
                       const QVector<float> &emb) {
                    FileView *nv = addVirtualTab(entries, label);
                    if (nv) nv->setPersonEmb(emb);
                });
        connect(v, &FileView::duplicatesReady, this,
                [this](const QHash<QString, int> &groups,
                       const QVector<Entry> &entries) {
            QMap<int, QVector<Entry>> byGroup;
            for (const Entry &e : entries)
                if (groups.contains(e.path)) byGroup[groups[e.path]].push_back(e);
            QVector<Entry> reps, all;
            for (auto &members : byGroup) {
                reps.push_back(members.first());
                for (auto &e : members) all.push_back(e);
            }
            auto *split = new QSplitter(Qt::Vertical, this);
            auto *top = new FileView(split);
            auto *bottom = new FileView(split);
            split->addWidget(top);
            split->addWidget(bottom);
            int idx = m_tabs->addTab(new HeroPage(split, top),
                                     "⧉ Duplicates");
            m_tabs->setCurrentIndex(idx);
            top->setVirtualEntries(reps, "⧉ Duplicates");
            bottom->setVirtualEntries(all, "⧉ Duplicates");
        });
        connect(v, &FileView::similarityChanged, this,
                [this](const QString &p, const QPixmap &thumb) {
            if (p.isEmpty()) { m_simChip->hide(); return; }
            m_simChip->setIcon(QIcon(thumb.scaled(24, 18, Qt::KeepAspectRatio,
                                                  Qt::SmoothTransformation)));
            m_simChip->setText(QString());
            m_simChip->setToolTip(QFileInfo(p).fileName());
            m_simChip->show();
        });
        tw->setCurrentIndex(i);
        m_activeTabs = tw;
        if (!dir.isEmpty()) v->navigate(dir, false);
        v->setFocus();
        return v;
    }
    FileView *MainWindow::addVirtualTab(const QVector<Entry> &entries, const QString &label) {
        FileView *v = addTab(QString());
        v->setVirtualEntries(entries, label);
        return v;
    }
    void MainWindow::applyTheme(const QString &name) {
        if (name == "System") {
            qApp->setPalette(QPalette());
        } else if (name == "Light") {
            QPalette p;
            p.setColor(QPalette::Window, QColor(245, 245, 245));
            p.setColor(QPalette::WindowText, Qt::black);
            p.setColor(QPalette::Base, Qt::white);
            p.setColor(QPalette::Text, Qt::black);
            p.setColor(QPalette::Button, QColor(235, 235, 235));
            p.setColor(QPalette::ButtonText, Qt::black);
            for (auto role : {QPalette::WindowText, QPalette::Text,
                              QPalette::ButtonText})
                p.setColor(QPalette::Disabled, role, QColor(0, 0, 0, 90));
            qApp->setPalette(p);
        } else {
            QPalette p;
            p.setColor(QPalette::Window, QColor(32, 32, 36));
            p.setColor(QPalette::WindowText, QColor(230, 230, 230));
            p.setColor(QPalette::Base, QColor(24, 24, 28));
            p.setColor(QPalette::Text, QColor(230, 230, 230));
            p.setColor(QPalette::Button, QColor(45, 45, 50));
            p.setColor(QPalette::ButtonText, QColor(230, 230, 230));
            p.setColor(QPalette::Highlight, QColor(60, 110, 180));
            for (auto role : {QPalette::WindowText, QPalette::Text,
                              QPalette::ButtonText})
                p.setColor(QPalette::Disabled, role,
                           QColor(230, 230, 230, 90));
            qApp->setPalette(p);
        }
        // App stylesheet repolishes every widget; tooltip style can
        // land after first paint instead of inside the ctor.
        QTimer::singleShot(0, this, [] {
            // Disabled items (Undo with empty stack) drew extra
            // dark under Breeze/custom palettes: dim translucent
            // text instead, matching the theme's foreground.
            bool dark = qApp->palette().color(QPalette::Window)
                            .lightness() < 128;
            (void)dark; // disabled text: PhotonStyle paint, not CSS
            qApp->setStyleSheet(
                "QToolTip{background:palette(window);color:palette(window-text);border:1px solid palette(mid);}");
        });
        update();
    }
    void MainWindow::showSearchPopup() {
        if (!m_searchPopup || !view()) return;
        m_searchPopup->adjustSize();
        QPoint anchor = view()->mapToGlobal(QPoint(0, 0));
        int x = anchor.x() + (view()->width() - m_searchPopup->width()) / 2;
        m_searchPopup->move(x, anchor.y() + 8);
        m_searchPopup->show();
        m_searchPopup->raise();
        m_searchEdit->setFocus();
        m_searchEdit->selectAll();
    }
    QString MainWindow::titleFolderName(const QString &dir) {
        if (dir == "/") return "/";
        return FileView::dirDisplayName(dir);
    }
    QString MainWindow::composeTitle(const QStringList &dirs, const QString &ram) {
        QStringList names;
        for (const QString &d : dirs) names << titleFolderName(d);
        QString t = names.isEmpty() ? QString("Photon")
                                    : names.join(", ") + " — Photon";
        if (!ram.isEmpty()) t += " · RAM " + ram;
        return t;
    }
    void MainWindow::syncChrome() {
        // setStyleSheet repolishes the whole tab subtree; syncChrome
        // runs on every navigate, so only restyle on active-pane flip.
        static QTabWidget *styledActive = nullptr;
        const bool restyle = styledActive != m_activeTabs;
        if (restyle) styledActive = m_activeTabs;
        for (QTabWidget *tw : {m_tabs, m_tabs2}) {
            if (!tw) continue;
            ensureCloseButtons(tw);
            bool active = (tw == m_activeTabs);
            if (restyle) tw->setStyleSheet(
                "QTabBar::tab{height:20px;padding:1px 8px;border:none;}"
                "QTabBar::tab:!selected{background:transparent;}"
                "QTabBar::close-button{width:14px;height:14px;}" +
                QString(active
                    ? "QTabWidget::pane{border:2px solid palette(highlight);}"
                      "QTabBar::tab:selected{background:palette(highlight);color:palette(highlighted-text);font-weight:bold;}"
                    // Reserve the same 2px: no border on the inactive
                    // pane shifted its icons up 2px until selected.
                    : "QTabWidget::pane{border:2px solid transparent;}"));
            tw->setToolTip(QString());
        }
        updateChildChip();
        if (!view()) return;
        QStringList dirs;
        for (QTabWidget *tw : {m_tabs, m_tabs2}) {
            if (!tw || !tw->isVisible()) continue;
            if (auto *v = pageView(tw->currentWidget()))
                dirs << v->dir();
        }
        QString title = composeTitle(dirs, m_ramText);
        if (title != windowTitle()) setWindowTitle(title);
        if (dirs.isEmpty() && m_embLabel) m_embLabel->clear();
    }
    void MainWindow::refreshEmbTooltip() {
        QStringList lines;
        QSet<QString> seenDirs;
        forEachView([&](FileView *v) {
            if (seenDirs.contains(v->dir())) return;
            seenDirs.insert(v->dir());
            if (v->embTotal() > 0 && v->embDone() < v->embTotal()) {
                int remaining = v->embTotal() - v->embDone();
                QString eta;
                if (g_wallMsPerFile > 0) {
                    double secs = remaining * g_wallMsPerFile / 1000.0;
                    eta = secs >= 3600 ? QString(" (~%1h left)").arg(secs / 3600, 0, 'f', 1)
                        : secs >= 60 ? QString(" (~%1m left)").arg(int(secs / 60))
                                     : QString(" (~%1s left)").arg(int(secs));
                }
                lines << QString("%1 — %2 of %3 done, %4 remaining%5")
                             .arg(v->dir()).arg(v->embDone()).arg(v->embTotal())
                             .arg(remaining).arg(eta);
            }
        });
        { QMutexLocker l(&g_treeMutex);
          if (g_treeActive)
              lines << QString("Tree: %1 — %2 files processed so far")
                           .arg(g_treeDir).arg(g_treeDone); }
        m_embLabel->setToolTip(lines.isEmpty()
            ? QString("Nothing indexing right now") : lines.join("\n"));
    }
    bool MainWindow::eventFilter(QObject *obj, QEvent *ev) {
        if (ev->type() == QEvent::Wheel) {
            auto *we = static_cast<QWheelEvent *>(ev);
            FileView *owner = FileView::previewOwnerView();
            bool previewUp = owner && owner->previewPtr()->isActive();
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr,
                    "[wheel] target=%s mods=0x%x angle=(%d,%d) "
                    "pixel=(%d,%d) preview=%d focus=%d popup=%d\n",
                    obj ? obj->metaObject()->className() : "?",
                    int(we->modifiers()), we->angleDelta().x(),
                    we->angleDelta().y(), we->pixelDelta().x(),
                    we->pixelDelta().y(), int(previewUp),
                    int(m_focus && m_focus->isVisible()),
                    int(QApplication::activePopupWidget() != nullptr));
            // Scrub from ANY widget in the window (grid, scrollbar,
            // filter bar, places, toolbar): wheel delivery to the
            // grid alone silently missed cursor-over-chrome cases.
            // Alt+wheel only; plain/Ctrl wheel untouched.
            QWidget *tw = qobject_cast<QWidget *>(obj);
            bool inWindow = tw && (tw == this || isAncestorOf(tw) ||
                                   tw->window() == this);
            if (previewUp && inWindow &&
                !(m_focus && m_focus->isVisible()) &&
                !QApplication::activePopupWidget() &&
                (we->modifiers() & Qt::AltModifier)) {
                int dy = wheelScrubDelta(we);
                if (dy != 0) {
                    owner->previewPtr()->altWheel(
                        dy, we->modifiers() & Qt::ShiftModifier);
                    we->accept();
                    return true;
                }
            }
        }
        if (ev->type() == QEvent::KeyPress && m_tabs && view()) {
            auto *k = static_cast<QKeyEvent *>(ev);
            bool alt = k->modifiers() & Qt::AltModifier;
            bool nav = k->key() == Qt::Key_Backspace ||
                       (alt && (k->key() == Qt::Key_Left ||
                                k->key() == Qt::Key_Right ||
                                k->key() == Qt::Key_Up));
            QWidget *fw = QApplication::focusWidget();
            bool inWindow = fw && (fw == this || isAncestorOf(fw));
            bool editing = fw && (qobject_cast<QLineEdit *>(fw) ||
                                  qobject_cast<QTextEdit *>(fw) ||
                                  qobject_cast<QPlainTextEdit *>(fw) ||
                                  qobject_cast<QSpinBox *>(fw) ||
                                  qobject_cast<QComboBox *>(fw));
            bool inDialog = false;
            for (QWidget *w = fw; w; w = w->parentWidget())
                if (qobject_cast<QDialog *>(w)) { inDialog = true; break; }
            if (nav && inWindow && !editing && !inDialog &&
                !QApplication::activePopupWidget()) {
                if (k->key() == Qt::Key_Backspace) view()->goUp();
                else if (k->key() == Qt::Key_Left) view()->goBack();
                else if (k->key() == Qt::Key_Right) view()->goForward();
                else view()->goUp();
                return true;
            }
        }
        if (obj == m_embLabel && ev->type() == QEvent::Enter) refreshEmbTooltip();
        if (handlePaneEvent(obj, ev)) return true;
        // Preview up: arrows belong to it even if a line edit
        // somehow holds focus (fresh-open focus state). Arrows ONLY:
        // letters/space/shift typed into search/filter must edit
        // text, not transform/toggle/close the preview.
        bool editingText =
            qobject_cast<QLineEdit *>(QApplication::focusWidget()) ||
            qobject_cast<QTextEdit *>(QApplication::focusWidget()) ||
            qobject_cast<QPlainTextEdit *>(QApplication::focusWidget());
        if ((ev->type() == QEvent::KeyPress || ev->type() == QEvent::KeyRelease) &&
            view() && (!editingText ||
                       (FileView::previewOwnerView() &&
                        FileView::previewOwnerView()->previewPtr()->isActive()))) {
            auto *k = static_cast<QKeyEvent *>(ev);
            bool arrowKey = k->key() == Qt::Key_Left ||
                            k->key() == Qt::Key_Right ||
                            k->key() == Qt::Key_Up ||
                            k->key() == Qt::Key_Down;
            if (editingText && !arrowKey) {
                // fall through to the line edit
            } else
            if (k->key() == Qt::Key_Shift || k->key() == Qt::Key_Control) {
                // Alt+Shift = bigger scrub step: Shift press with
                // Alt held must not kill the preview being scrubbed.
                // Ctrl is for selection/other things: it closes.
                bool scrubExempt = k->key() == Qt::Key_Shift &&
                    (k->modifiers() & Qt::AltModifier);
                if (ev->type() == QEvent::KeyPress && !scrubExempt)
                    view()->closePreviewIfAny();
                else if (!(k->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)))
                    view()->modifierReleased();
             } else if (ev->type() == QEvent::KeyPress &&
                   k->key() == Qt::Key_Space &&
                   (k->modifiers() & Qt::ShiftModifier) && !editingText &&
                   !(m_focus && m_focus->isVisible()) &&
                   !QApplication::activePopupWidget()) {
                FileView *fv = FileView::previewOwnerView()
                    ? FileView::previewOwnerView() : view();
                if (fv) fv->focusHovered(true);
                return true;
            } else if (ev->type() == QEvent::KeyPress &&
                   !(k->isAutoRepeat() && k->key() == Qt::Key_Space) &&
                   ((FileView::previewOwnerView() &&
                     FileView::previewOwnerView()->previewKey(k->key(), k->modifiers())) ||
                    view()->previewKey(k->key(), k->modifiers()))) {
                return true;
            }
        }
        if (obj == m_filterEdit && (ev->type() == QEvent::DragEnter ||
                                    ev->type() == QEvent::Drop)) {
            auto *de = static_cast<QDropEvent *>(ev);
            if (de->mimeData()->hasUrls()) {
                de->acceptProposedAction();
                if (ev->type() == QEvent::Drop) {
                    for (const QUrl &u : de->mimeData()->urls())
                        if (u.isLocalFile()) { view()->setSimilarityRef(u.toLocalFile()); break; }
                }
                return true;
            }
        }
        if (obj == m_searchEdit && ev->type() == QEvent::KeyPress) {
            auto *k = static_cast<QKeyEvent *>(ev);
            if (k->key() == Qt::Key_Escape) {
                m_searchEdit->clear();
                if (view()) { view()->search(""); view()->setFocus(); }
                m_searchPopup->hide();
                return true;
            }
        }
        if (obj == m_filterEdit && ev->type() == QEvent::KeyPress) {
            auto *k = static_cast<QKeyEvent *>(ev);
            if (k->key() == Qt::Key_Escape) {
                m_filterEdit->clear();
                view()->setFilter("");
                view()->setFocus();
                return true;
            }
        }
        return QMainWindow::eventFilter(obj, ev);
    }
    void MainWindow::setIconsEnabled(bool on) {
        g_iconsEnabled = on;
        appSettings().setValue("iconsEnabled", on);
        if (m_iconsBtn) {
            QSignalBlocker b(m_iconsBtn);
            m_iconsBtn->setChecked(on);
            m_iconsBtn->setText("🖼️");
            m_iconsBtn->setToolTip(on ? "Icons (Ctrl+F3)" : "Icons off (Ctrl+F3)");
        }
        if (m_iconsAct) {
            QSignalBlocker b(m_iconsAct);
            m_iconsAct->setChecked(on);
        }
        forEachView([on](FileView *fv) { fv->setIconsEnabled(on); });
    }
    void MainWindow::setHwDecode(bool on) {
        // mpv reads this on each new file (playFile); default off (R9 VAAPI).
        appSettings().setValue("hwdec", on);
        if (m_hwBtn) {
            QSignalBlocker b(m_hwBtn);
            m_hwBtn->setChecked(on);
            m_hwBtn->setToolTip(on ? "Hardware Video Decode"
                                   : "Hardware Video Decode off");
        }
        if (m_hwAct) {
            QSignalBlocker b(m_hwAct);
            m_hwAct->setChecked(on);
        }
    }
    void MainWindow::buildMenus() {
        QMenu *file = menuBar()->addMenu("File");
        QMenu *edit = menuBar()->addMenu("Edit");
        // No & mnemonics: plain letters type-select in grid;
        // menus open with Alt+letter only (Ctrl+F is Search).
        file->menuAction()->setShortcut(QKeySequence("Alt+F"));
        edit->menuAction()->setShortcut(QKeySequence("Alt+E"));
        QAction *undoAct = edit->addAction("Undo", QKeySequence("Ctrl+Z"),
                                           this, [this] {
            undoLastTransfer();
            forEachView([](FileView *fv) { fv->refresh(); });
        });
        connect(edit, &QMenu::aboutToShow, this, [undoAct] {
            undoAct->setText(undoLabel());
            undoAct->setEnabled(!undoStack().isEmpty());
        });
        edit->addSeparator();
        edit->addAction("Settings…", this, [this] {
            QDialog dlg(this);
            dlg.setObjectName("settingsDialog");
            dlg.setWindowTitle("Settings");
            auto *lay = new QVBoxLayout(&dlg);
            auto *tabs = new QTabWidget(&dlg);
            auto *video = new QWidget(tabs);
            auto *form = new QFormLayout(video);
            auto *speed = new QDoubleSpinBox(video);
            speed->setObjectName("altScrubPercent");
            speed->setRange(0.1, 10.0);
            speed->setSingleStep(0.1);
            speed->setDecimals(1);
            speed->setSuffix(" % of length");
            speed->setValue(g_altScrubPercent);
            auto *slider = new QSlider(Qt::Horizontal, video);
            slider->setRange(1, 100); // tenths of a percent
            slider->setValue(int(qRound(speed->value() * 10)));
            connect(slider, &QSlider::valueChanged, speed,
                    [speed](int v) { speed->setValue(v / 10.0); });
            connect(speed, &QDoubleSpinBox::valueChanged, slider,
                    [slider](double v) { slider->setValue(int(qRound(v * 10))); });
            form->addRow("Alt+scroll per notch:", speed);
            form->addRow(slider);
            tabs->addTab(video, "Video");
            // Focus tab: multi-select Space grid video budget.
            auto *focus = new QWidget(tabs);
            auto *fform2 = new QFormLayout(focus);
            auto *maxVid = new QSpinBox(focus);
            maxVid->setObjectName("focusMaxVideos");
            maxVid->setRange(1, 64);
            maxVid->setValue(g_focusMaxVideos);
            fform2->addRow("Max playing videos:", maxVid);
            auto *tileFps = new QComboBox(focus);
            tileFps->setObjectName("focusTileFps");
            tileFps->addItem("Auto", 0);
            for (int f : {30, 24, 15, 12, 8})
                tileFps->addItem(QString("%1 fps").arg(f), f);
            tileFps->setCurrentIndex(
                qMax(0, tileFps->findData(g_focusTileFps)));
            fform2->addRow("Tile frame rate:", tileFps);
            auto *tileRes = new QComboBox(focus);
            tileRes->setObjectName("focusTileRes");
            tileRes->addItem("Auto", 0);
            for (int r : {1280, 960, 720, 480, 360, 240})
                tileRes->addItem(QString("%1 px").arg(r), r);
            tileRes->setCurrentIndex(
                qMax(0, tileRes->findData(g_focusTileRes)));
            fform2->addRow("Tile resolution:", tileRes);
            auto *decode = new QComboBox(focus);
            decode->setObjectName("focusDecode");
            decode->addItems({"Auto", "Fast", "Balanced", "Full"});
            decode->setCurrentIndex(g_focusDecode);
            fform2->addRow("Tile decode:", decode);
            auto *pausePan = new QCheckBox(
                "Pause videos while panning", focus);
            pausePan->setObjectName("focusPausePan");
            pausePan->setChecked(g_focusPausePan);
            fform2->addRow(pausePan);
            tabs->addTab(focus, "Focus");
            // Icon tab; Preview subsection (was Edit > Preview
            // Image Settings).
            auto *preview = new QWidget(tabs);
            auto *pform = new QFormLayout(preview);
            auto *showSize = new QCheckBox("Show file size", preview);
            showSize->setObjectName("showSize");
            showSize->setChecked(m_showSize);
            pform->addRow(showSize);
            auto *previewHead = new QLabel("Preview", preview);
            previewHead->setStyleSheet("font-weight:bold");
            pform->addRow(previewHead);
            QSettings &st = appSettings();
            auto *size = new QSpinBox(preview);
            size->setObjectName("thumbSize");
            size->setRange(64, 512); size->setSuffix(" px");
            size->setValue(st.value("thumbSize", 168).toInt());
            pform->addRow("Icon size:", size);
            auto *fmt = new QComboBox(preview);
            fmt->addItems({"WEBP", "JPEG", "PNG"});
            fmt->setCurrentText(st.value("thumbFormat", "WEBP").toString());
            pform->addRow("Format:", fmt);
            auto *quality = new QSpinBox(preview);
            quality->setRange(10, 100);
            quality->setValue(st.value("thumbQuality", 75).toInt());
            pform->addRow("Quality:", quality);
            auto *textTheme = new QComboBox(preview);
            textTheme->addItems({"Auto (follow app theme)", "Dark", "Light"});
            QString tt = st.value("textPreviewTheme", "Auto").toString();
            textTheme->setCurrentIndex(tt == "Dark" ? 1 : tt == "Light" ? 2 : 0);
            pform->addRow("Text preview theme:", textTheme);
            auto *smooth = new QCheckBox("Bilinear filtering", preview);
            smooth->setChecked(st.value("thumbSmooth", true).toBool());
            pform->addRow(smooth);
            tabs->addTab(preview, "Icon");
            auto *folder = new QWidget(tabs);
            auto *fform = new QFormLayout(folder);
            auto *hidFiles = new QCheckBox("Hidden Files", folder);
            hidFiles->setObjectName("hiddenFilesDefault");
            hidFiles->setChecked(g_hiddenFilesDefault);
            fform->addRow(hidFiles);
            auto *hidFolders = new QCheckBox("Hidden Folders", folder);
            hidFolders->setObjectName("hiddenFoldersDefault");
            hidFolders->setChecked(g_hiddenFoldersDefault);
            fform->addRow(hidFolders);
            tabs->addTab(folder, "Folder");
            lay->addWidget(tabs);
            auto *buttons = new QDialogButtonBox(
                QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
            lay->addWidget(buttons);
            connect(buttons, &QDialogButtonBox::accepted, &dlg,
                    &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dlg,
                    &QDialog::reject);
            if (dlg.exec() == QDialog::Accepted) {
                g_altScrubPercent = speed->value();
                appSettings().setValue("altScrubPercent", g_altScrubPercent);
                g_focusMaxVideos = maxVid->value();
                g_focusTileFps = tileFps->currentData().toInt();
                g_focusTileRes = tileRes->currentData().toInt();
                g_focusDecode = decode->currentIndex();
                g_focusPausePan = pausePan->isChecked();
                st.setValue("focusMaxVideos", g_focusMaxVideos);
                st.setValue("focusTileFps", g_focusTileFps);
                st.setValue("focusTileRes", g_focusTileRes);
                st.setValue("focusDecode", g_focusDecode);
                st.setValue("focusPausePan", g_focusPausePan);
                st.setValue("thumbSize", size->value());
                g_thumbSize.store(size->value());
                st.setValue("thumbFormat", fmt->currentText());
                st.setValue("thumbQuality", quality->value());
                st.setValue("thumbSmooth", smooth->isChecked());
                st.setValue("textPreviewTheme",
                            textTheme->currentIndex() == 1 ? "Dark"
                            : textTheme->currentIndex() == 2 ? "Light" : "Auto");
                g_thumbSmooth = smooth->isChecked();
                m_showSize = showSize->isChecked();
                st.setValue("showSize", m_showSize);
                forEachView([this](FileView *fv) { fv->setShowSize(m_showSize); });
                // Folder defaults: folders with a manual override
                // keep it (loadDir resolves override first).
                g_hiddenFilesDefault = m_showHiddenFiles = hidFiles->isChecked();
                g_hiddenFoldersDefault = m_showHiddenFolders = hidFolders->isChecked();
                st.setValue("showHiddenFiles", g_hiddenFilesDefault);
                st.setValue("showHiddenFolders", g_hiddenFoldersDefault);
                forEachView([](FileView *fv) { fv->reloadForHidden(); fv->update(); });
            }
        });
        file->addAction("New Tab", QKeySequence("Ctrl+T"), this, [this] {
            QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
            if (docs.isEmpty() || !QFileInfo(docs).isDir()) docs = QDir::homePath() + "/Documents";
            if (!QFileInfo(docs).isDir()) docs = QDir::homePath();
            addTab(docs);
        });
        file->addAction("New Folder", QKeySequence("F10"), this, [this] {
            if (FileView::isInTrash(view()->dir())) return; // orphan
            bool ok = false;
            QString name = QInputDialog::getText(this, "New Folder", "Name:", QLineEdit::Normal, "", &ok);
            name = name.trimmed();
            if (ok && !name.isEmpty() && !name.contains('/')) {
                if (!QDir(view()->dir()).mkdir(name))
                    QMessageBox::warning(this, "Photon",
                                         "Could not create folder (exists?)");
                view()->invalidateIndex();
                view()->refresh();
            }
        });
        file->addAction("Close Tab", QKeySequence("Ctrl+W"), this, [this] {
            QTabWidget *tw = m_activeTabs;
            if (tw->count() == 0) return;
            emit tw->tabCloseRequested(tw->currentIndex());
        });
        file->addAction("Quit", QKeySequence("Ctrl+Q"), this, &QWidget::close);
        edit->addAction("Indexing Properties…", this, [this] {
            QDialog dlg(this);
            dlg.setWindowTitle("Indexing Properties");
            auto *form = new QFormLayout(&dlg);
            auto *pause = new QSpinBox(&dlg);
            pause->setRange(0, 10000);
            pause->setSuffix(" ms");
            pause->setValue(g_indexPauseMs.load());
            form->addRow("Pause between files (cooldown):", pause);
            auto *threads = new QSpinBox(&dlg);
            threads->setRange(0, 16);
            threads->setValue(appSettings().value("indexThreads", 3).toInt());
            threads->setToolTip("0 = all cores. Applies after restart or model re-download.");
            form->addRow("Indexing threads (0 = all):", threads);
            auto *decode = new QComboBox(&dlg);
            decode->addItems({"256", "384", "512", "768"});
            decode->setCurrentText(QString::number(g_indexDecodeSize.load()));
            form->addRow("Image decode size:", decode);
            auto *clip = new QComboBox(&dlg);
            clip->addItems({"s0 (fastest)", "s2 (balanced)", "b (best, slow)"});
            clip->setCurrentIndex(clipVariant() == "s0" ? 0 : clipVariant() == "b" ? 2 : 1);
            form->addRow("Text-search model (MobileCLIP2):", clip);
            auto *dino = new QComboBox(&dlg);
            dino->addItems({"s (fast)", "b (best)"});
            dino->setCurrentIndex(dinoVariant() == "s" ? 0 : 1);
            form->addRow("Similarity model (DINOv2):", dino);
            auto *ocrMode = new QComboBox(&dlg);
            ocrMode->addItems({"Smart (CLIP-gated)", "Exhaustive", "Off"});
            ocrMode->setCurrentIndex(qBound(0, g_ocrMode.load(), 2));
            form->addRow("OCR:", ocrMode);
            form->addRow(new QLabel(
                "Model change needs Edit → Debug → Download Embedding Models,\n"
                "then folders re-index (old records kept, ignored).", &dlg));
            auto *ok = new QPushButton("Save", &dlg);
            form->addRow(ok);
            connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
            if (dlg.exec() != QDialog::Accepted) return;
            g_indexPauseMs = pause->value();
            g_indexDecodeSize = decode->currentText().toInt();
            setVariants(QStringList{"s0", "s2", "b"}[clip->currentIndex()],
                        dino->currentIndex() == 0 ? "s" : "b");
            QSettings &settings = appSettings();
            settings.setValue("indexPauseMs", g_indexPauseMs.load());
            settings.setValue("indexThreads", threads->value());
            settings.setValue("indexDecodeSize", g_indexDecodeSize.load());
            settings.setValue("clipVariant", clipVariant());
            settings.setValue("dinoVariant", dinoVariant());
            g_ocrMode = ocrMode->currentIndex();
            settings.setValue("ocrMode", g_ocrMode.load());
            if (view()) view()->queueEmbeddings();
        });
        edit->addAction("👤 Deep Face Scan Videos (idle)", this, [this] {
            if (view()) view()->deepFaceScanVideos();
        });
        edit->addAction("👤 Faces in Folder…", this, [this] {
            if (!view()) return;
            struct Cluster { QVector<float> emb; QVector<Entry> photos;
                             QVector<QVector<float>> faceEmbs;
                             QVector<float> scores; QString name; };
            QVector<Cluster> clusters;
            for (const Entry &e : view()->entriesSnapshot())
                for (const auto &f : e.faceEmbs) {
                    // Best-matching cluster, not first over threshold:
                    // first-match let an earlier lookalike cluster steal
                    // faces that matched their own person far better.
                    int bestIdx = -1; float bestCos = 0.45f;
                    for (int ci = 0; ci < clusters.size(); ++ci) {
                        float cos = Embed::cosine(f, clusters[ci].emb);
                        if (cos > bestCos) { bestCos = cos; bestIdx = ci; }
                    }
                    if (bestIdx < 0) {
                        clusters.push_back({f, {e}, {f}, {1.0f}, QString()});
                        continue;
                    }
                    Cluster &c = clusters[bestIdx];
                    bool dup = false;
                    for (int pi = 0; pi < c.photos.size(); ++pi)
                        if (c.photos[pi].path == e.path) {
                            dup = true;
                            if (bestCos > c.scores[pi]) c.faceEmbs[pi] = f;
                        }
                    if (!dup) {
                        c.photos.push_back(e); c.faceEmbs.push_back(f);
                        c.scores.push_back(bestCos);
                        // True running mean (w = 1/n): the old 1/20 cap
                        // kept the centroid drifting at constant step
                        // forever, so large clusters could walk across
                        // identities one lookalike at a time.
                        float w = 1.0f / int(c.photos.size());
                        float norm = 0;
                        for (int k = 0; k < c.emb.size() && k < f.size(); ++k) {
                            c.emb[k] += (f[k] - c.emb[k]) * w;
                            norm += c.emb[k] * c.emb[k];
                        }
                        norm = qSqrt(norm);
                        if (norm > 0) for (float &x : c.emb) x /= norm;
                    }
                }
            // Rescore against the final centroid: join-time scores are
            // stale, and the seed's hard-coded 1.0 made the first photo
            // encountered always the representative and "Best match"
            // always 100%. Name from the centroid, not the seed face.
            for (auto &c : clusters) {
                if (c.photos.size() > 1)
                    for (int k = 0; k < c.photos.size(); ++k)
                        c.scores[k] = Embed::cosine(c.faceEmbs[k], c.emb);
                c.name = faceNameFor(c.emb, true);
            }
            QDialog dlg(this);
            dlg.setWindowTitle("👤 Faces");
            auto *lay = new QVBoxLayout(&dlg);
            auto *list = new QTableWidget(int(clusters.size()), 4, &dlg);
            list->setHorizontalHeaderLabels({"Preview", "Person", "Photos", "Best match"});
            list->setIconSize(QSize(64, 64));
            list->verticalHeader()->setDefaultSectionSize(68);
            list->setSortingEnabled(false); // enable after fill or rows scramble
            list->setSelectionBehavior(QAbstractItemView::SelectRows);
            for (int r = 0; r < clusters.size(); ++r) {
                const auto &c = clusters[r];
                float best = 0; for (float sc : c.scores) best = qMax(best, sc);
                // Representative: highest-likelihood photo. Regenerated
                // from the cluster each open, so moves/deletes just fall
                // back to the next-best photo; identity is the embedding.
                int rep = 0;
                for (int k = 1; k < c.scores.size(); ++k)
                    if (c.scores[k] > c.scores[rep]) rep = k;
                QPixmap pix = c.photos[rep].thumb; // cached preview only, no sync decode
                auto *pv = new QTableWidgetItem;
                if (!pix.isNull())
                    pv->setIcon(QIcon(pix.scaled(64, 64, Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation)));
                pv->setData(Qt::UserRole, r);
                list->setItem(r, 0, pv);
                auto *n = new QTableWidgetItem(c.name);
                n->setData(Qt::UserRole, r);
                list->setItem(r, 1, n);
                auto *cnt = new QTableWidgetItem;
                cnt->setData(Qt::DisplayRole, int(c.photos.size()));
                list->setItem(r, 2, cnt);
                auto *bm = new QTableWidgetItem;
                bm->setData(Qt::DisplayRole, int(best * 100));
                list->setItem(r, 3, bm);
            }
            list->setSortingEnabled(true);
            list->sortByColumn(2, Qt::DescendingOrder);
            // Async face-crop previews: ONE sequential job, not one
            // QtConcurrent task per person (unbounded 768px decodes all
            // queueing on the shared Embed mutex, competing with CLIP
            // indexing). Completion is keyed by cluster index, not row,
            // so sorting while crops load cannot put a face on the
            // wrong person; an alive flag stops the job and guards the
            // GUI callback if the dialog closes first.
            {
                struct CropJob { int ci; QString path; QVector<float> emb; };
                QVector<CropJob> jobs;
                for (int r = 0; r < clusters.size(); ++r) {
                    if (!list->item(r, 0)) continue;
                    int ci = list->item(r, 0)->data(Qt::UserRole).toInt();
                    const auto &c = clusters[ci];
                    int rep = 0;
                    for (int k = 1; k < c.scores.size(); ++k)
                        if (c.scores[k] > c.scores[rep]) rep = k;
                    jobs.push_back({ci, c.photos[rep].path, c.emb});
                }
                auto alive = std::make_shared<std::atomic<bool>>(true);
                connect(list, &QObject::destroyed, [alive] { alive->store(false); });
                (void)QtConcurrent::run([list, jobs, alive] {
                    for (const auto &job : jobs) {
                        if (!alive->load()) return;
                        // Re-detect on representative only: cheap, and
                        // crop shows WHICH person in a group photo.
                        // Embed::faces box is NORMALISED (0..1), so it
                        // must be scaled by the image size -- treating
                        // it as pixels cropped a ~0px rect and silently
                        // fell back to the full photo.
                        QImage img = decodeImage(job.path, 768);
                        if (img.isNull()) continue;
                        float best = -1; QRectF box;
                        for (const auto &f : Embed::faces(img)) {
                            float cos = Embed::cosine(f.emb, job.emb);
                            if (cos > best) { best = cos; box = f.box; }
                        }
                        if (best > 0.2f && !box.isEmpty()) {
                            QRectF px(box.x() * img.width(),
                                      box.y() * img.height(),
                                      box.width() * img.width(),
                                      box.height() * img.height());
                            QRect crop = px.adjusted(-px.width() * 0.4,
                                                     -px.height() * 0.4,
                                                     px.width() * 0.4,
                                                     px.height() * 0.4)
                                             .toRect().intersected(img.rect());
                            if (!crop.isEmpty()) img = img.copy(crop);
                        }
                        int ci = job.ci;
                        QMetaObject::invokeMethod(qApp, [list, ci, img, alive] {
                            if (!alive->load()) return; // dialog gone
                            for (int r = 0; r < list->rowCount(); ++r)
                                if (list->item(r, 0) &&
                                    list->item(r, 0)->data(Qt::UserRole).toInt() == ci) {
                                    list->item(r, 0)->setIcon(QIcon(
                                        QPixmap::fromImage(img).scaled(
                                            64, 64, Qt::KeepAspectRatio,
                                            Qt::SmoothTransformation)));
                                    break;
                                }
                        }, Qt::QueuedConnection);
                    }
                });
            }
            if (clusters.isEmpty()) {
                int withFaces = 0, total = 0;
                for (const Entry &e : view()->entriesSnapshot()) {
                    ++total; if (!e.faceEmbs.isEmpty()) ++withFaces;
                }
                list->setRowCount(1);
                list->setItem(0, 0, new QTableWidgetItem(QString("No faces found. Entries %1, with face data %2, face models %3")
                    .arg(total).arg(withFaces)
                    .arg(Embed::faceModelsAvailable() ? "present" : "MISSING — Edit → Debug → Download Embedding Models")));
            }
            lay->addWidget(list);
            auto *row = new QHBoxLayout;
            auto *rename = new QPushButton("Rename", &dlg);
            auto *show = new QPushButton("Show Photos", &dlg);
            auto *recheck = new QPushButton("Re-check Faces", &dlg);
            row->addWidget(rename); row->addWidget(show); row->addWidget(recheck);
            connect(recheck, &QPushButton::clicked, &dlg, [this, &dlg] {
                g_forceFaceRecheck = true;
                if (view()) view()->forceRescan();
                dlg.accept();
            });
            lay->addLayout(row);
            connect(rename, &QPushButton::clicked, &dlg, [&] {
                int row = list->currentRow();
                int i = row >= 0 && list->item(row,0) ? list->item(row,0)->data(Qt::UserRole).toInt() : -1;
                if (i < 0 || i >= clusters.size()) return;
                bool ok = false;
                QString name = QInputDialog::getText(&dlg, "Rename person",
                    "Name:", QLineEdit::Normal, clusters[i].name, &ok);
                if (!ok || name.trimmed().isEmpty()) return;
                auto people = loadFaceRegistry();
                // Rename the best-matching person, not the first
                // over threshold, and refresh their embedding.
                int bi = -1; float bc = 0.45f;
                for (int pi = 0; pi < people.size(); ++pi) {
                    float cos = Embed::cosine(clusters[i].emb, people[pi].emb);
                    if (cos > bc) { bc = cos; bi = pi; }
                }
                bool found = bi >= 0;
                if (found) { people[bi].name = name.trimmed(); people[bi].emb = clusters[i].emb; }
                if (!found) people.push_back({name.trimmed(), clusters[i].emb});
                saveFaceRegistry(people); g_faceRegistryDirty = true;
                clusters[i].name = name.trimmed();
                if (list->item(row,1)) list->item(row,1)->setText(clusters[i].name);
            });
            connect(show, &QPushButton::clicked, &dlg, [&] {
                int row = list->currentRow();
                int i = row >= 0 && list->item(row,0) ? list->item(row,0)->data(Qt::UserRole).toInt() : -1;
                if (i < 0 || i >= clusters.size()) return;
                QVector<int> order;
                for (int k = 0; k < clusters[i].photos.size(); ++k) order.push_back(k);
                std::sort(order.begin(), order.end(), [&](int a, int b){
                    return clusters[i].scores[a] > clusters[i].scores[b]; });
                QVector<Entry> photos;
                for (int k : order) {
                    Entry e = clusters[i].photos[k];
                    e.name = QString("%1 (%2%)").arg(e.name)
                        .arg(int(clusters[i].scores[k] * 100));
                    photos.push_back(e);
                }
                FileView *v = addVirtualTab(photos, "👤 " + clusters[i].name);
                if (v) v->setPersonEmb(clusters[i].emb);
                dlg.accept();
            });
            dlg.resize(420, 480);
            dlg.exec();
        });
        QMenu *pinView = menuBar()->addMenu("📌 Pinboard");
        pinView->menuAction()->setShortcut(QKeySequence("Alt+P"));
        connect(pinView, &QMenu::aboutToShow, this, [this, pinView] {
            pinView->clear();
            for (const QString &board : pinboardNames())
                pinView->addAction(board, this, [this, board] {
                    addTab(QDir::homePath());
                    if (view()) view()->openPinboard(board);
                });
            pinView->addSeparator();
            pinView->addAction("New Pinboard…", this, [this] {
                bool ok = false;
                QString name = QInputDialog::getText(this, "New Pinboard", "Name:",
                                                     QLineEdit::Normal, "", &ok);
                if (ok && !name.trimmed().isEmpty()) {
                    savePinboard(QJsonArray(), name.trimmed());
                    addTab(QDir::homePath());
                    if (view()) view()->openPinboard(name.trimmed());
                }
            });
        });
        {   // Ctrl+B shortcut only; menu entry is the Pinboard submenu
            auto *pinAct = new QAction(this);
            pinAct->setShortcut(QKeySequence("Ctrl+B"));
            addAction(pinAct);
            connect(pinAct, &QAction::triggered, this, [this] {
                addTab(QDir::homePath());
                if (view()) view()->openPinboard();
            });
        }
        edit->addAction("Index This Tree (recursive)", this, [this] {
            if (view()) view()->indexTree();
        });
        edit->addAction("Find Duplicates in Folder", this, [this] {
            if (view()) view()->findDuplicates();
        });
        QMenu *debug = edit->addMenu("Debug");
        debug->addAction("Regenerate Text Previews", this, [this] {
            if (view()) view()->regeneratePreviews(true);
        });
        debug->addAction("Regenerate All Previews in Folder", this, [this] {
            if (view()) view()->regeneratePreviews(false);
        });
        debug->addAction("Compact .photon.pack", this, [this] {
            if (view()) view()->compactPack();
        });
        debug->addAction("Download Embedding Models (~750 MB, S2 + DINO-B)", this, [this] {
            QString dir = Embed::modelsDir();
            QDir().mkpath(dir);
            QString dinoUrl = dinoVariant() == "s"
                ? "https://huggingface.co/onnx-community/dinov2-small/resolve/main/onnx/model.onnx"
                : "https://huggingface.co/onnx-community/dinov2-base/resolve/main/onnx/model.onnx";
            QString clipBase = "https://huggingface.co/plhery/mobileclip2-onnx/resolve/main/onnx/" +
                               clipVariant() + "/";
            QString script =
                "cd '" + dir + "' && "
                "curl -sL -C - -o dino.onnx " + dinoUrl + " && "
                "curl -sL -C - -o clip-vision.onnx " + clipBase + "vision_model.onnx && "
                "curl -sL -C - -o clip-text.onnx " + clipBase + "text_model.onnx && "
                "curl -sL -C - -o tokenizer.json https://huggingface.co/felixhrdyn/mobileclip2-s0-onnx/resolve/main/tokenizer.json && "
                "curl -sL https://github.com/microsoft/onnxruntime/releases/download/v1.23.2/onnxruntime-linux-x64-1.23.2.tgz | tar xz --strip-components=2 onnxruntime-linux-x64-1.23.2/lib/libonnxruntime.so.1.23.2 && "
                "mv libonnxruntime.so.1.23.2 libonnxruntime.so.1 && "
                "echo " + clipVariant() + " > clip-variant.txt && " +
                "curl -sL -C - -o yunet.onnx https://github.com/opencv/opencv_zoo/raw/main/models/face_detection_yunet/face_detection_yunet_2023mar.onnx && "
                "curl -sL -C - -o sface.onnx https://github.com/opencv/opencv_zoo/raw/main/models/face_recognition_sface/face_recognition_sface_2021dec.onnx && "
                "echo " + dinoVariant() + " > dino-variant.txt";
            auto *proc = new QProcess(this);
            auto *dlg = new QProgressDialog(
                "Downloading embedding models…\nResumes if interrupted.", "Cancel",
                0, 750, this);
            dlg->setWindowTitle("Photon models");
            dlg->setMinimumDuration(0);
            dlg->show();
            connect(dlg, &QProgressDialog::canceled, proc, &QProcess::kill);
            auto *poll = new QTimer(this);
            connect(poll, &QTimer::timeout, this, [this, dir, dlg] {
                qint64 bytes = 0;
                for (const QFileInfo &fi : QDir(dir).entryInfoList(QDir::Files))
                    bytes += fi.size();
                int mb = int(bytes / (1024 * 1024));
                dlg->setValue(qMin(mb, 750));
                dlg->setLabelText(QString("Downloading embedding models… %1 MB\n"
                                          "Resumes if interrupted.").arg(mb));
                m_embLabel->setText(QString("🧠 downloading %1 MB").arg(mb));
            });
            poll->start(1000);
            connect(proc, &QProcess::finished, this, [this, proc, poll, dlg](int code) {
                poll->stop(); poll->deleteLater();
                dlg->close(); dlg->deleteLater();
                if (code == 0) { Embed::resetSessions(); resetEmbedWarmup(); ensureEmbedWarmup(); }
                m_embLabel->setText(code == 0 ? "🧠 models ready" : "🧠 download failed");
                if (code != 0)
                    QMessageBox::warning(this, "Photon",
                        "Model download failed (curl/tar needed)");
                proc->deleteLater();
            });
            proc->start("sh", {"-c", script});
        });
        QAction *hiddenAct = new QAction(this);
        hiddenAct->setShortcut(QKeySequence("Ctrl+H"));
        connect(hiddenAct, &QAction::triggered, this, [this] {
            if (FileView *v = view())
                v->setShowHidden(!(v->showHiddenFiles() &&
                                   v->showHiddenFolders()));
        });
        addAction(hiddenAct);
        QMenu *viewMenu = menuBar()->addMenu("View");
        viewMenu->menuAction()->setShortcut(QKeySequence("Alt+V"));
        auto *gridAct = viewMenu->addAction("Grid View", this, [this] {
            m_grid = !m_grid;
            appSettings().setValue("grid", m_grid);
            forEachView([this](FileView *fv) { fv->setGridMode(m_grid); });
        });
        gridAct->setCheckable(true); gridAct->setChecked(m_grid);
        auto *extAct = viewMenu->addAction("Hide File Extensions", this, [this] {
            m_hideExt = !m_hideExt;
            appSettings().setValue("hideExt", m_hideExt);
            forEachView([this](FileView *fv) { fv->setHideExt(m_hideExt); });
        });
        extAct->setCheckable(true); extAct->setChecked(m_hideExt);
        auto *sidecarAct = viewMenu->addAction("Sidecar Preview Pack", this, [this] {
            g_sidecarEnabled = !g_sidecarEnabled;
            appSettings().setValue("sidecar", g_sidecarEnabled);
        });
        sidecarAct->setCheckable(true); sidecarAct->setChecked(g_sidecarEnabled);
        QAction *blurAct = viewMenu->addAction("Blur Adult (CLIP guess)");
        blurAct->setCheckable(true);
        blurAct->setChecked(g_blurAdult);
        connect(blurAct, &QAction::toggled, this, [this](bool on) {
            g_blurAdult = on;
            appSettings().setValue("blurAdult", on);
            forEachView([](FileView *fv) { fv->update(); });
        });
        m_iconsAct = viewMenu->addAction("Icons", QKeySequence("Ctrl+F3"));
        m_iconsAct->setCheckable(true);
        m_iconsAct->setChecked(g_iconsEnabled);
        connect(m_iconsAct, &QAction::toggled, this, [this](bool on) {
            setIconsEnabled(on);
        });
        m_hwAct = viewMenu->addAction("Hardware Video Decode");
        m_hwAct->setCheckable(true);
        m_hwAct->setChecked(appSettings().value("hwdec", false).toBool());
        connect(m_hwAct, &QAction::toggled, this, [this](bool on) {
            setHwDecode(on);
        });
        auto *splitAct = viewMenu->addAction("Split View", this,
                                             [this] { toggleSplit(); });
        splitAct->setShortcuts({QKeySequence("F3"),
                                QKeySequence("Ctrl+\\")});
        QAction *fillAct = viewMenu->addAction("Preview Fills Window");
        fillAct->setCheckable(true);
        fillAct->setChecked(g_previewFill);
        connect(fillAct, &QAction::toggled, this, [this](bool on) {
            g_previewFill = on;
            appSettings().setValue("previewFill", on);
            forEachView([](FileView *fv) { fv->resetPreviewState(); });
        });
        QAction *boundsAct = viewMenu->addAction("Bound Preview to Window");
        boundsAct->setCheckable(true);
        boundsAct->setChecked(g_previewWindowBounds);
        connect(boundsAct, &QAction::toggled, this, [this](bool on) {
            g_previewWindowBounds = on;
            appSettings().setValue("previewWindowBounds", on);
            // Hard reset; next hover uses new bounds, clean state.
            forEachView([](FileView *fv) { fv->resetPreviewState(); });
        });
        QAction *infoAct = viewMenu->addAction("Preview Information (P)");
        infoAct->setCheckable(true);
        infoAct->setChecked(g_previewInfo);
        connect(infoAct, &QAction::toggled, this, [](bool on) {
            g_previewInfo = on;
            appSettings().setValue("previewInfo", on);
        });
        QAction *scrollAct = viewMenu->addAction("Scroll Bars");
        scrollAct->setCheckable(true);
        scrollAct->setChecked(g_scrollBars);
        connect(scrollAct, &QAction::toggled, this, [this](bool on) {
            g_scrollBars = on;
            appSettings().setValue("scrollBars", on);
            forEachView([on](FileView *fv) { fv->setScrollBarsVisible(on); });
        });
        viewMenu->addAction("Terminal Panel", QKeySequence("F4"), this,
                            [this] { ensureTerminal()->toggle(view()->dir()); });
        viewMenu->addAction("Refresh", QKeySequence("F5"), this, [this] { view()->refresh(); });
        QMenu *themeMenu = viewMenu->addMenu("Theme");
        auto *themeGroup = new QActionGroup(this);
        for (const QString name : {"System", "Light", "Dark"}) {
            auto *act = themeMenu->addAction(name);
            act->setCheckable(true);
            themeGroup->addAction(act);
            if (appSettings().value("theme", "System").toString() == name)
                act->setChecked(true);
            connect(act, &QAction::triggered, this, [this, name] {
                appSettings().setValue("theme", name);
                applyTheme(name);
            });
        }
        viewMenu->addAction("Go to Folder…", QKeySequence("Ctrl+L"), this,
                            [this] { showGoToFolder(); });
        viewMenu->addAction("Filter", QKeySequence("Ctrl+I"), this, [this] {
            if (view()) view()->focusPaneFilter();
        });
        viewMenu->addAction("Search…", QKeySequence("Ctrl+F"), this,
                            [this] { showSearchPopup(); });
        // Quick sound toggle right in the menu bar (not a dropdown):
        // ON = preview audio loads and plays (music/SFX auditioning),
        // OFF = audio track never loaded, previews snappier.
        auto *soundBtn = new QPushButton(g_soundEnabled ? "🔊" : "🔇", this);
        soundBtn->setObjectName("soundBtn");
        soundBtn->setCheckable(true);
        soundBtn->setChecked(g_soundEnabled);
        soundBtn->setFlat(true);
        soundBtn->setFocusPolicy(Qt::NoFocus);
        soundBtn->setToolTip(g_soundEnabled ? "Sound — preview audio on"
                                            : "Muted — preview audio off");
        connect(soundBtn, &QPushButton::toggled, this, [soundBtn](bool on) {
            g_soundEnabled = on;
            soundBtn->setText(on ? "🔊" : "🔇");
            soundBtn->setToolTip(on ? "Sound — preview audio on"
                                    : "Muted — preview audio off");
            appSettings().setValue("sound", on);
        });
        auto *indexBtn = new QPushButton("🧠", this);
        indexBtn->setObjectName("indexBtn");
        indexBtn->setCheckable(true);
        indexBtn->setChecked(g_indexingEnabled);
        indexBtn->setFlat(true);
        indexBtn->setFocusPolicy(Qt::NoFocus);
        indexBtn->setToolTip(g_indexingEnabled ? "Indexing"
                                               : "Indexing off");
        connect(indexBtn, &QPushButton::toggled, this, [this, indexBtn](bool on) {
            g_indexingEnabled = on;
            indexBtn->setToolTip(on ? "Indexing" : "Indexing off");
            appSettings().setValue("indexingEnabled", on);
            forEachView([on](FileView *fv) {
                if (on) fv->queueEmbeddings(); else fv->stopIndexing();
            });
            if (!on) QTimer::singleShot(2000, this, [this] { maybeUnloadModels(); });
        });
        m_iconsBtn = new QPushButton("🖼️", this);
        m_iconsBtn->setObjectName("iconsBtn");
        m_iconsBtn->setCheckable(true);
        m_iconsBtn->setChecked(g_iconsEnabled);
        m_iconsBtn->setFlat(true);
        m_iconsBtn->setFocusPolicy(Qt::NoFocus);
        m_iconsBtn->setToolTip(g_iconsEnabled ? "Icons (Ctrl+F3)" : "Icons off (Ctrl+F3)");
        connect(m_iconsBtn, &QPushButton::toggled, this, [this](bool on) {
            setIconsEnabled(on);
        });
        m_hwBtn = new QPushButton("⚡️", this);
        m_hwBtn->setObjectName("hwBtn");
        m_hwBtn->setCheckable(true);
        m_hwBtn->setChecked(appSettings().value("hwdec", false).toBool());
        m_hwBtn->setFlat(true);
        m_hwBtn->setFocusPolicy(Qt::NoFocus);
        m_hwBtn->setToolTip(m_hwBtn->isChecked() ? "Hardware Video Decode"
                                                 : "Hardware Video Decode off");
        connect(m_hwBtn, &QPushButton::toggled, this, [this](bool on) {
            setHwDecode(on);
        });
        m_simChip = new QPushButton(this);
        m_simChip->setObjectName("simChip");
        m_simChip->setFlat(true);
        m_simChip->setFocusPolicy(Qt::NoFocus);
        m_simChip->setAttribute(Qt::WA_TransparentForMouseEvents); // preview only; filter ✕ clears
        m_simChip->hide();
        auto *corner = new QWidget(this);
        auto *cornerLay = new QHBoxLayout(corner);
        cornerLay->setContentsMargins(0, 0, 0, 0);
        cornerLay->setSpacing(2);
        // One spec for every corner toggle: same box, emoji font/size,
        // checked = highlight fill (flat theme checked state was invisible
        // or inconsistent per glyph/system emoji font).
        for (QPushButton *b : {indexBtn, m_iconsBtn, m_hwBtn, soundBtn}) {
            b->setFixedSize(34, 28);
            QFont f("Noto Color Emoji");
            f.setPixelSize(16);
            b->setFont(f);
            b->setStyleSheet(
                "QPushButton{background:transparent;border:1px solid transparent;"
                "border-radius:4px;padding:0;margin:0;}"
                "QPushButton:hover{background:palette(midlight);}"
                "QPushButton:checked{background:palette(highlight);"
                "border:1px solid palette(highlight);}");
        }
        if (const QString dp = deckardFfmpegPath(); !dp.isEmpty()) {
            auto *badge = new QLabel("🚀", corner);
            badge->setFixedSize(34, 28);
            badge->setAlignment(Qt::AlignCenter);
            { QFont f("Noto Color Emoji"); f.setPixelSize(16); badge->setFont(f); }
            badge->setToolTip("Deckard ffmpeg\n" + dp + "\nlibmpv: " + MpvWidget::libmpvPath());
            cornerLay->addWidget(badge);
        }
        cornerLay->addWidget(m_simChip);
        cornerLay->addWidget(indexBtn);
        cornerLay->addWidget(m_iconsBtn);
        cornerLay->addWidget(m_hwBtn);
        cornerLay->addWidget(soundBtn);
        menuBar()->setCornerWidget(corner, Qt::TopRightCorner);
        QMenu *help = menuBar()->addMenu("Help");
        help->menuAction()->setShortcut(QKeySequence("Alt+H"));
        help->addAction("About", this, [this] {
            QMessageBox::about(this, "Photon",
                "Photon\nMade with Muse.");
        });
    }
