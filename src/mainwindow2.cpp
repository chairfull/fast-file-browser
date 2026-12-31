#include "photon_internal.h"
// MainWindow close/theme/menus (split from mainwindow.cpp).

    void MainWindow::closeViewAsync(QWidget *w) {
        auto *v = pageView(w);
        if (!v) { if (w) w->deleteLater(); return; }
        v->prepareClose();
        v->hide();
        v->setParent(this);
        if (w != v) w->deleteLater(); // leaf wrapper
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [timer, v] {
            if (v->poolsIdle()) { timer->stop(); timer->deleteLater(); v->deleteLater(); }
        });
        timer->start(100);
    }
    FileView *MainWindow::makeView(const QString &dir) {
        auto *v = new FileView(this);
        v->setGridMode(m_grid);
        v->m_showHiddenFiles = m_showHiddenFiles;
        v->m_showHiddenFolders = m_showHiddenFolders;
        v->setShowSize(m_showSize);
        v->setHideExt(m_hideExt);
        v->installEventFilter(this);
        connect(v, &QObject::destroyed, this, [this, v] {
            if (m_activeView == v) m_activeView = nullptr;
            if (m_colorTarget == v) m_colorTarget = nullptr;
            if (m_dummyView == v) m_dummyView = nullptr;
        });
        if (!dir.isEmpty())
            v->setDisplayLabel(FileView::dirDisplayName(dir));
        connect(v, &FileView::hiddenChanged, this,
                [this] { updatePills(); });
        connect(v, &FileView::pathChanged, this, [this, v](const QString &) {
            refreshParentTabs();
            updatePills();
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
        connect(v, &FileView::quickEditRequested, this,
                [this, v](const Entry &e) {
                    v->closePreviewIfAny();
                    ensureQuickEdit()->openEdit(e);
                });
        connect(v, &FileView::focusMultiRequested, this,
                [this, v](const QVector<Entry> &entries, bool unionSplit) {
            v->closePreviewIfAny();
            // Shift+Space only: union all children of this
            // parent, deduped. Plain Space: this child only.
            QVector<Entry> all;
            QSet<QString> seen;
            auto addAll = [&](const QVector<Entry> &es) {
                for (const Entry &e : es)
                    if (!seen.contains(e.path)) {
                        seen.insert(e.path);
                        all.push_back(e);
                    }
            };
            if (unionSplit) {
                if (auto *pp = parentPageOf(v))
                    for (ChildPane *leaf : pp->visibleLeaves())
                        addAll(leaf->view->selectedEntries());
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
            activateView(v);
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
            FileView *top = makeView(QString());
            FileView *bottom = makeView(QString());
            auto *split = new QSplitter(Qt::Vertical, this);
            split->setHandleWidth(3);
            split->addWidget(wrapLeaf(top));
            split->addWidget(wrapLeaf(bottom));
            int idx = m_tabs->addTab(new ParentPage(split), QString());
            ensureCloseButtons(m_tabs);
            m_tabs->setCurrentIndex(idx);
            top->setVirtualEntries(reps, "⧉ Duplicates");
            bottom->setVirtualEntries(all, "⧉ Duplicates");
            activateView(top);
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
        return v;
    }
    FileView *MainWindow::addTab(const QString &dir, QTabWidget *) {
        FileView *v = makeView(dir);
        auto *pp = new ParentPage(wrapLeaf(v));
        int i = m_tabs->addTab(pp, QString());
        ensureCloseButtons(m_tabs);
        m_tabs->setCurrentIndex(i);
        if (!dir.isEmpty() && QFileInfo(dir).isDir())
            v->navigate(dir, false);
        activateView(v);
        refreshParentTabs();
        v->setFocus();
        return v;
    }
    FileView *MainWindow::addVirtualTab(const QVector<Entry> &entries, const QString &label) {
        FileView *v = addTab(QString());
        v->setVirtualEntries(entries, label);
        return v;
    }
    void MainWindow::applyTheme(const QString &name) {
        // QPalette() inherits the *current* app palette, so a
        // Light palette built from it on a dark system kept dark
        // Midlight/ToolTip roles: black colour button in the
        // filter bar, dark tooltip. Set every role we rely on.
        static QPalette systemPal;
        static bool haveSystem = false;
        if (!haveSystem) { systemPal = qApp->palette(); haveSystem = true; }
        if (name == "System") {
            qApp->setPalette(systemPal);
        } else if (name == "Light") {
            QPalette p = systemPal;
            p.setColor(QPalette::Window, QColor(245, 245, 245));
            p.setColor(QPalette::WindowText, Qt::black);
            p.setColor(QPalette::Base, Qt::white);
            p.setColor(QPalette::AlternateBase, QColor(238, 238, 238));
            p.setColor(QPalette::Text, Qt::black);
            p.setColor(QPalette::Button, QColor(235, 235, 235));
            p.setColor(QPalette::ButtonText, Qt::black);
            p.setColor(QPalette::BrightText, Qt::white);
            p.setColor(QPalette::Light, Qt::white);
            p.setColor(QPalette::Midlight, QColor(225, 225, 225));
            p.setColor(QPalette::Mid, QColor(190, 190, 190));
            p.setColor(QPalette::Dark, QColor(150, 150, 150));
            p.setColor(QPalette::Shadow, QColor(110, 110, 110));
            p.setColor(QPalette::Highlight, QColor(60, 110, 180));
            p.setColor(QPalette::HighlightedText, Qt::white);
            p.setColor(QPalette::ToolTipBase, QColor(250, 250, 250));
            p.setColor(QPalette::ToolTipText, Qt::black);
            p.setColor(QPalette::PlaceholderText, QColor(120, 120, 120));
            for (auto role : {QPalette::WindowText, QPalette::Text,
                              QPalette::ButtonText})
                p.setColor(QPalette::Disabled, role, QColor(0, 0, 0, 90));
            qApp->setPalette(p);
        } else {
            QPalette p = systemPal;
            p.setColor(QPalette::Window, QColor(32, 32, 36));
            p.setColor(QPalette::WindowText, QColor(230, 230, 230));
            p.setColor(QPalette::Base, QColor(24, 24, 28));
            p.setColor(QPalette::AlternateBase, QColor(40, 40, 46));
            p.setColor(QPalette::Text, QColor(230, 230, 230));
            p.setColor(QPalette::Button, QColor(45, 45, 50));
            p.setColor(QPalette::ButtonText, QColor(230, 230, 230));
            p.setColor(QPalette::BrightText, Qt::white);
            p.setColor(QPalette::Light, QColor(70, 70, 78));
            p.setColor(QPalette::Midlight, QColor(56, 56, 62));
            p.setColor(QPalette::Mid, QColor(38, 38, 42));
            p.setColor(QPalette::Dark, QColor(20, 20, 24));
            p.setColor(QPalette::Shadow, Qt::black);
            p.setColor(QPalette::Highlight, QColor(60, 110, 180));
            p.setColor(QPalette::HighlightedText, Qt::white);
            p.setColor(QPalette::ToolTipBase, QColor(45, 45, 50));
            p.setColor(QPalette::ToolTipText, QColor(230, 230, 230));
            p.setColor(QPalette::PlaceholderText, QColor(150, 150, 150));
            for (auto role : {QPalette::WindowText, QPalette::Text,
                              QPalette::ButtonText})
                p.setColor(QPalette::Disabled, role,
                           QColor(230, 230, 230, 90));
            qApp->setPalette(p);
        }
        // Explicit tooltip colours: palette() refs in the app
        // stylesheet resolved against the tooltip's own (stale
        // dark) palette, unreadable in light mode.
        QPalette pal = qApp->palette();
        qApp->setStyleSheet(QString(
            "QToolTip{background:%1;color:%2;border:none;}")
            .arg(pal.color(QPalette::ToolTipBase).name(),
                 pal.color(QPalette::ToolTipText).name()));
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
        if (!m_tabs) return;
        if (!m_tabs->property("photonStyled").toBool()) {
            m_tabs->setProperty("photonStyled", true);
            // No outlines. Selected parent tab = highlight fill;
            // that is how the selected child marks its parent.
            m_tabs->setStyleSheet(
                "QTabBar::tab{height:20px;padding:1px 8px;border:none;}"
                "QTabBar::tab:!selected{background:transparent;}"
                "QTabBar::close-button{width:14px;height:14px;}"
                "QTabWidget::pane{border:none;}"
                "QTabBar::tab:selected{font-weight:bold;}");
        }
        m_tabs->setToolTip(QString());
        refreshParentTabs();
        updatePills();
        QStringList dirs;
        if (auto *pp = currentParent())
            for (ChildPane *leaf : pp->visibleLeaves())
                if (!leaf->view->dir().isEmpty())
                    dirs << leaf->view->dir();
        dirs.removeDuplicates();
        QString title = composeTitle(dirs, m_ramText);
        if (title != windowTitle()) setWindowTitle(title);
        // Alt+M flips g_soundEnabled behind the button's back.
        if (auto *sb = findChild<QPushButton *>("soundBtn");
            sb && sb->isChecked() != g_soundEnabled) {
            QSignalBlocker block(sb);
            sb->setChecked(g_soundEnabled);
            sb->setText(g_soundEnabled ? "🔊" : "🔇");
            sb->setToolTip(g_soundEnabled ? "Sound — preview audio on"
                                          : "Muted — preview audio off");
        }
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
            bool previewUp = owner && owner->previewPtr() &&
                owner->previewPtr()->isActive();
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
                        FileView::previewOwnerView()->previewPtr() &&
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
                refreshWorkerConfig();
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
            if (m_tabs->count() == 0) return;
            emit m_tabs->tabCloseRequested(m_tabs->currentIndex());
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
            refreshWorkerConfig();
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
                "QPushButton{background:transparent;border:none;"
                "border-radius:4px;padding:0;margin:0;}"
                "QPushButton:hover{background:palette(midlight);}"
                "QPushButton:checked{background:palette(highlight);"
                "border:none;}");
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
