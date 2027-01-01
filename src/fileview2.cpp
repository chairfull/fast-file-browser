#include "photon_internal.h"
// FileView thumbs/mouse/drop/face (split from fileview.cpp: peak RAM + critical path).

    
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
        for (auto &e : v->m_baseEntries)
            if (e.path == w.path && e.mtime == w.mtime) {
                e.thumb = pm; e.tintCached = false; break;
            }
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
    HoverPreview *FileView::preview() {
        // QPointer nulls when the bound host window dies; every
        // deref must go through here or the surviving pane's next
        // key/mouse event segfaults (suite crash, Dec 30 audit).
        if (!m_preview) m_preview = ensureSharedPreview();
        return m_preview.data();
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
        if (kind == Kind::Image) preview()->showImage(path, thumb, QCursor::pos());
        else if (kind == Kind::Video) preview()->showVideo(path, QCursor::pos(), thumb);
        else if (kind == Kind::Text) preview()->showGenerated(path, QCursor::pos(), 0, thumb);
        else if (kind == Kind::Audio) preview()->showAudio(path, thumb, QCursor::pos());
        else if (kind == Kind::Pdf) preview()->showGenerated(path, QCursor::pos(), 2, thumb);
        else if (kind == Kind::Archive) preview()->showGenerated(path, QCursor::pos(), 3, thumb);
        else if (kind == Kind::Font) preview()->showGenerated(path, QCursor::pos(), 5, thumb);
        else preview()->showIcon(path, QCursor::pos());
    }
    void FileView::saveFolderIdx() {
        if (!m_folderPreviewDir.isEmpty() && !m_folderFiles.isEmpty())
            appSettings().setValue("folderPreviewIdx/" + folderKey(m_folderPreviewDir),
                                 m_folderIdx);
    }
    void FileView::startFolderScan(const QString &dir, const QString &keepPath) {
        const quint64 gen = ++m_folderScanGen;
        m_folderScanPending = true;
        runGlobal([this, gen, dir, keepPath] {
            qint64 mt = QFileInfo(dir).lastModified().toMSecsSinceEpoch();
            QStringList files;
            QDirIterator it(dir, QDir::Files | QDir::NoDotAndDotDot);
            int scanned = 0;
            while (it.hasNext() && scanned < 20000 && files.size() < 5000) {
                ++scanned;
                QString fp = it.next();
                if (kindOf(QFileInfo(fp).fileName(), false) != Kind::Other)
                    files << fp;
            }
            std::sort(files.begin(), files.end(),
                      [](const QString &a, const QString &b) {
                          return QFileInfo(a).fileName().toLower() <
                                 QFileInfo(b).fileName().toLower();
                      });
            PreviewPack pack;
            pack.load(dir);
            QMetaObject::invokeMethod(this, [this, gen, dir, keepPath, mt,
                                             files, pack]() mutable {
                if (gen != m_folderScanGen || dir != m_folderPreviewDir) return;
                m_folderScanPending = false;
                m_folderDirMtime = mt;
                m_folderFiles = files;
                m_folderPack = pack;
                int at = keepPath.isEmpty() ? -1 : m_folderFiles.indexOf(keepPath);
                if (at >= 0) m_folderIdx = at;
                else if (!m_folderFiles.isEmpty())
                    m_folderIdx = qBound(0, m_folderIdx, int(m_folderFiles.size()) - 1);
                int delta = m_folderPendingDelta;
                m_folderPendingDelta = 0;
                if (m_folderFiles.isEmpty() && delta != 0) {
                    stepHover(delta); // empty folder: arrow to grid neighbour
                    return;
                }
                m_folderIdx += delta;
                if (preview()->isActive()) showFolderFile();
            }, Qt::QueuedConnection);
        });
    }
    void FileView::refreshFolderFiles() {
        if (m_folderPreviewDir.isEmpty() || m_folderScanPending) return;
        qint64 mt = QFileInfo(m_folderPreviewDir)
                        .lastModified().toMSecsSinceEpoch();
        if (mt == m_folderDirMtime) return;
        QString cur = m_folderFiles.isEmpty() ? QString()
            : m_folderFiles[(m_folderIdx % m_folderFiles.size() +
                             m_folderFiles.size()) % m_folderFiles.size()];
        startFolderScan(m_folderPreviewDir, cur);
    }
    void FileView::showFolderFile() {
        if (m_folderFiles.isEmpty()) {
            preview()->showGenerated(m_folderPreviewDir, QCursor::pos(), 1);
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
        if (ph.isNull() && m_folderPack.dir == m_folderPreviewDir) {
            // Placeholder fetch off GUI: pack pread+decode.
            PreviewPack pack = m_folderPack;
            const QString dir = m_folderPreviewDir;
            runGlobal([this, pack, p, dir] {
                QFileInfo fi(p);
                QImage t = pack.readThumb(fi.fileName(),
                    fi.lastModified().toSecsSinceEpoch(), fi.size());
                if (t.isNull()) return;
                QMetaObject::invokeMethod(this, [this, p, dir, t] {
                    if (dir != m_folderPreviewDir) return;
                    if (m_folderThumbs.size() > 128) m_folderThumbs.clear();
                    m_folderThumbs[p] = QPixmap::fromImage(t);
                }, Qt::QueuedConnection);
            });
        }
        if (dbg.isValid())
            fprintf(stderr, "[folder-cycle] %d/%d placeholder %lld ms\n",
                    m_folderIdx + 1, int(m_folderFiles.size()),
                    (long long)dbg.elapsed());
        preview()->setIndex(m_folderIdx + 1, int(m_folderFiles.size()));
        showPathPreview(p, kindOf(QFileInfo(p).fileName(), false), ph);
        int n = m_folderFiles.size();
        QStringList neighbours;
        for (int d : {-2, -1, 1, 2}) {
            QString np = m_folderFiles[(m_folderIdx + d + n) % n];
            if (kindOf(QFileInfo(np).fileName(), false) == Kind::Image)
                neighbours << np;
        }
        preview()->prefetchImages(neighbours);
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
        preview()->attachTo(window());
        preview()->setAnchor(QRect(window()->mapToGlobal(QPoint(0, 0)), window()->size()));
        preview()->setClipEmb(e.clipEmb);
        preview()->setFaceEmbs(e.faceEmbs);
        if (e.kind == Kind::Dir) {
            // Inner file's info, not the folder entry's.
            preview()->setClipEmb({});
            preview()->setFaceEmbs({});
            if (!preview()->isActive() || m_folderPreviewDir != e.path) {
                saveFolderIdx();
                m_folderPreviewDir = e.path;
                m_folderFiles.clear(); m_folderThumbs.clear();
                m_folderPack = PreviewPack();
                m_folderIdx = appSettings().value(
                    "folderPreviewIdx/" + folderKey(e.path), 0).toInt();
                startFolderScan(e.path);
                preview()->showGenerated(e.path, QCursor::pos(), 1);
                return;
            } else refreshFolderFiles();
            if (m_folderScanPending) return;
            showFolderFile();
        }
        else {
            if (!m_folderPreviewDir.isEmpty()) {
                saveFolderIdx();
                // Cancel any in-flight folder scan, else its
                // completion returns on dir mismatch leaving
                // m_folderScanPending stuck true.
                ++m_folderScanGen;
                m_folderScanPending = false;
                m_folderPendingDelta = 0;
                m_folderPreviewDir.clear(); m_folderFiles.clear();
            }
            preview()->setIndex(m_hover + 1, int(m_entries.size()));
            QStringList neighbours;
            for (int d : {-2, -1, 1, 2}) {
                int j = m_hover + d;
                if (j >= 0 && j < m_entries.size() &&
                    m_entries[j].kind == Kind::Image)
                    neighbours << m_entries[j].path;
            }
            preview()->prefetchImages(neighbours);
            if (e.kind == Kind::Image) preview()->showImage(e.path, e.thumb, QCursor::pos());
            else if (e.kind == Kind::Video) preview()->showVideo(e.path, QCursor::pos(), e.thumb);
            else if (e.kind == Kind::Text) preview()->showGenerated(e.path, QCursor::pos(), 0, e.thumb);
            else if (e.kind == Kind::Audio) preview()->showAudio(e.path, e.thumb, QCursor::pos());
            else if (e.kind == Kind::Pdf) preview()->showGenerated(e.path, QCursor::pos(), 2, e.thumb);
            else if (e.kind == Kind::Archive) preview()->showGenerated(e.path, QCursor::pos(), 3, e.thumb);
            else if (e.kind == Kind::Font) preview()->showGenerated(e.path, QCursor::pos(), 5, e.thumb);
            else preview()->showIcon(e.path, QCursor::pos());
        }
    }
    void FileView::closePreviewNow() {
        ++m_folderScanGen; m_folderScanPending = false; m_folderPendingDelta = 0;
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
        // Stationary cursor after arrow-step: refresh would revert
        // preview to the cell under cursor (empty folder -> neighbour).
        if (preview()->isActive() && QCursor::pos() == m_stepCursor) return;
        QPoint pos = mapFromGlobal(QCursor::pos());
        if (!rect().contains(pos)) return;
        int i = indexAt(pos);
        if (i == m_hover) {
            // Scroll under a stationary cursor: preview may belong
            // to the other pane (crossing fix only covered mouseMove).
            if (preview()->isActive() && previewOwner() &&
                previewOwner() != this) {
                if (i >= 0) showHover(); else closeAnyPreview();
            } else if (!preview()->isActive() && i >= 0 &&
                       !m_hoverTimer.isActive())
                m_hoverTimer.start();
            return;
        }
        bool wasPreviewing = preview()->isActive();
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
        m_stepCursor = QCursor::pos();
        // Left/Right while previewing: cycle previews (wrapping), never
        // move the grid selection/focus.
        m_stepClock.restart();
        if (m_preview) preview()->noteUserStep();
        // Folder state alone decides: on fresh open m_hover/entries
        // can be reset by the async listing landing after hover,
        // and gating on them silently dropped Left/Right until
        // entering the folder rebuilt the state.
        if (!m_folderPreviewDir.isEmpty()) {
            refreshFolderFiles();
            if (m_folderScanPending) { m_folderPendingDelta += delta; return; }
            // Nothing to cycle: fall through to grid neighbours
            // instead of eating every arrow in an empty folder.
            if (!m_folderFiles.isEmpty()) {
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[folder-step] idx=%d n=%d delta=%d\n",
                        m_folderIdx, int(m_folderFiles.size()), delta);
            m_folderIdx += delta;
            preview()->attachTo(window());
            preview()->setAnchor(QRect(window()->mapToGlobal(QPoint(0,0)), window()->size()));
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
        bool foreignPreview = preview()->isActive() &&
                              previewOwner() && previewOwner() != this;
        // Follow keyed on the hovered cell, not preview path: a
        // folder preview shows an inner file, so entry path !=
        // preview path and folders never followed the cursor.
        if (preview()->isActive() && !foreignPreview && i >= 0 &&
            i == m_hover && previewOwner() == this)
            preview()->followCursor(QCursor::pos()); // follow mouse
        else if (!preview()->isActive() && i >= 0 && i == m_hover &&
                 !m_hoverTimer.isActive())
            m_hoverTimer.start(); // preview was closed under us (guard/
                                  // bounds toggle): re-show same cell
        if (foreignPreview && i >= 0 && i == m_hover) {
            m_hoverTimer.stop(); showHover(); // same index, new pane
        }
        if (foreignPreview && i < 0) closeAnyPreview(); // empty area
        if (i != m_hover && preview()->isActive() &&
            QCursor::pos() == m_stepCursor) {
            preview()->followCursor(QCursor::pos());
            return; // stationary cursor after arrow-step
        }
        if (i != m_hover) {
            m_hover = i;
            if (m_relatedHeld) computeRelated();
            update();
            m_hoverTimer.stop();
            bool wasPreviewing = preview()->isActive();
            if (wasPreviewing && !foreignPreview) {
                bool sameItem = i >= 0 && m_entries[i].path == preview()->path();
                if (!sameItem) closeOwnPreview();
            }
            if (i >= 0 && (foreignPreview || !preview()->isActive())) {
                // Sweeping across items/panes while previewing swaps
                // instantly; first hover still needs the dwell.
                if (wasPreviewing) showHover();
                else m_hoverTimer.start();
            }
        }
        // Subtle fade while cursor moving, instant off on stop
        // (same toggle/alpha as scroll fade).
        if (preview()->isActive() && previewOwner() == this)
            preview()->noteCursorMoving(ev->globalPosition().toPoint());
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
            preview()->isActive()) {
            int dy = wheelScrubDelta(ev);
            preview()->altWheel(dy,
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
        // Geometry changed (splitter/minimise/restore): reapply
        // this child's stored anchor exactly. Recapturing from
        // the derived offset quantised index to each
        // intermediate row start (50 -> 48 -> 45) and scrolls
        // rearranged, esp. same-folder sibling children.
        int newCols = m_grid ? cols() : 1;
        if (m_scrollRestorePending) {
            // Transient restore geometry: never apply/clamp.
            // Each resize restarts the stable-geometry debounce.
            if (!windowMinimized()) m_scrollRestoreTimer.start();
            updateScroll();
        } else if (m_scrollAnchorValid &&
                   m_scrollAnchorDir == scrollAnchorKey() &&
                   !m_entries.isEmpty())
            applyScrollAnchor();
        else
            updateScroll();
        m_lastCols = newCols;
        m_lastCellH = cellH();
        requestVisibleThumbs();
    }
    void FileView::showEvent(QShowEvent *e) {
        QWidget::showEvent(e);
        if (m_scrollRestorePending) {
            if (!windowMinimized()) m_scrollRestoreTimer.start();
        } else if (m_scrollAnchorValid &&
                   m_scrollAnchorDir == scrollAnchorKey() &&
                   !m_entries.isEmpty())
            applyScrollAnchor();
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
        if (windowMinimized()) return;
        if (m_scrollRestorePending) {
            m_revalidateAfterRestore = true;
            return;
        }
        if (isVisible() &&
            QGuiApplication::applicationState() == Qt::ApplicationActive &&
            !m_searchMode && !m_dir.isEmpty() && m_pinboardName.isEmpty() &&
            m_loadClock.isValid() && m_loadClock.elapsed() > 2000 &&
            m_loadingDir.isEmpty())
            loadDir(m_dir, false, 2);
    }
    void FileView::openEntry(int i, bool newTab) {
        if (i < 0 || i >= m_entries.size()) return;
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
            !preview()->isActive()) {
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
        if (!preview()->isActive() &&
            (ev->key() == Qt::Key_Right || ev->key() == Qt::Key_Left ||
             ev->key() == Qt::Key_Up || ev->key() == Qt::Key_Down) &&
            previewKey(ev->key()))
            return;
        if (preview()->isActive()) {
            if (ev->key() == Qt::Key_Escape) { closeOwnPreview(); return; }
            // Space always focuses (video controls live there), even mid-preview
            if (ev->key() == Qt::Key_M &&
                (ev->modifiers() & Qt::AltModifier) &&
                preview()->isVideo()) {
                preview()->toggleMute(); return;
            }
            if (ev->key() == Qt::Key_Right) { stepHover(1); return; }
            if (ev->key() == Qt::Key_Left) { stepHover(-1); return; }
            if (!m_folderPreviewDir.isEmpty() && !m_folderFiles.isEmpty()) {
                if (ev->key() == Qt::Key_Up) { stepHover(-10); return; }
                if (ev->key() == Qt::Key_Down) { stepHover(10); return; }
            }
            if (ev->key() == Qt::Key_P) { preview()->toggleInfo(); return; }
            if (ev->key() == Qt::Key_Q || ev->key() == Qt::Key_W ||
                ev->key() == Qt::Key_E || ev->key() == Qt::Key_I) {
                preview()->transformPreview(ev->key()); return;
            }
        }
        switch (ev->key()) {
        case Qt::Key_Left: moveSel(-1); break;
        case Qt::Key_Right: moveSel(1); break;
        case Qt::Key_Up: moveSel(-colsN); break;
        case Qt::Key_Down: moveSel(colsN); break;
        case Qt::Key_PageDown: smoothPage(1); break;
        case Qt::Key_PageUp: smoothPage(-1); break;
        case Qt::Key_Home: case Qt::Key_End: {
            if (m_entries.isEmpty()) break;
            const int i = ev->key() == Qt::Key_Home
                ? 0 : int(m_entries.size()) - 1;
            setSingleSelection(i); // cursor-only left Delete on old file
            ensureVisible(i); update(); requestVisibleThumbs();
            break;
        }
        case Qt::Key_Return: case Qt::Key_Enter:
            if (m_selected >= 0 && m_selected < m_entries.size())
                openEntry(m_selected, ev->modifiers() & Qt::ControlModifier);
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
        case Qt::Key_D:
            if (ev->modifiers() & Qt::ControlModifier) {
                if (m_selected >= 0 && m_selected < m_entries.size()) {
                    const Entry &e = m_entries[m_selected];
                    if (e.kind == Kind::Image && !e.isDir &&
                        !isInTrash(m_dir)) {
                        closeOwnPreview();
                        emit quickEditRequested(e);
                    } else {
                        emit status("Ctrl+D: images only");
                    }
                }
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
            updateScroll(); captureScrollAnchor(); update();
            requestVisibleThumbs();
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
                Kind kind = e.kind;
                emit status("Face test " + name + " … models " +
                            (Embed::faceModelsAvailable() ? "present" : "MISSING"));
                runGlobal([this, dir, path, name, kind] {
                    QFileInfo fi(path); // names-first: e.mtime/size may be 0
                    qint64 mtime = fi.lastModified().toSecsSinceEpoch();
                    qint64 size = fi.size();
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
                Kind kind = e.kind;
                emit status("Re-indexing " + name + " …");
                runGlobal([this, dir, path, name, kind] {
                    QFileInfo fi(path);
                    qint64 mtime = fi.lastModified().toSecsSinceEpoch();
                    qint64 size = fi.size();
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
        if (e.kind == Kind::Image && !isInTrash(m_dir))
            menu.addAction("Duplicate + Edit\tCtrl+D", this,
                           [this, e] { emit quickEditRequested(e); });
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
            if (!g_previewInfo) preview()->toggleInfo();
            m_hover = m_selected;
            showHover();
        });
        m_menuOpen = true;
        preview()->setMenuDim(true); // preview stays, translucent
        menu.exec(globalPos);
        preview()->setMenuDim(false);
        m_menuOpen = false;
    }
    void FileView::renameSelected() {
        if (m_selected < 0 || m_selected >= m_entries.size()) return;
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
                m_preserveFilterScroll = m_offset;
                applyFilters(); // refined ranking, keep place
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
        const quint64 gen = ++m_simGen; // supersede in-flight search
        ensureEmbedWarmup();
        emit status("Preparing similarity reference…");
        m_queryPool.start([this, path, gen] {
            QImage img = decodeImage(path, 512);
            if (img.isNull()) img = makeVideoPoster(path);
            if (img.isNull()) {
                QMetaObject::invokeMethod(this, [this, gen] {
                    if (gen != m_simGen) return;
                    emit status("No preview for similarity reference");
                }, Qt::QueuedConnection);
                return;
            }
            SimDesc desc = simDescriptor(img, colorHistogram(img));
            QVector<float> dino = Embed::image(img, Embed::Model::Dino);
            QVector<float> clip = Embed::image(img, Embed::Model::Clip);
            QMetaObject::invokeMethod(this,
                [this, path, img, desc, dino, clip, gen] {
                if (gen != m_simGen) return; // cleared/superseded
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
                QFileInfo vfi(e.path);
                PreviewPack::appendAsyncTo(
                    dir, ".face.pack", e.name,
                    vfi.lastModified().toSecsSinceEpoch(), vfi.size(), fb);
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
        if (!m_searchMode && !m_dir.isEmpty())
            m_scrollByDir[m_dir] = scrollAnchor();
        m_displayLabel = label;
        m_entries = entries;
        m_baseEntries = entries;
        m_searchMode = true;
        m_selected = m_entries.isEmpty() ? -1 : 0;
        m_selection.clear();
        if (m_selected >= 0) m_selection.insert(0);
        m_offset = 0;
        updateScroll(); captureScrollAnchor(); update();
        requestVisibleThumbs();
        emit pathChanged(label);
    }
    void FileView::openPinboard(const QString &name, bool allowRelink) {
        // Stat items on a worker: a stale path on a dead FUSE mount
        // must not freeze the GUI. Token bump stops the addTab(home)
        // listing from overwriting the board when it lands.
        if (!m_searchMode && !m_dir.isEmpty())
            m_scrollByDir[m_dir] = scrollAnchor();
        m_pinboardName = name;
        int token = ++m_loadToken;
        m_entries.clear();
        m_baseEntries.clear();
        m_selected = -1;
        m_selection.clear();
        m_offset = 0;
        m_scrollAnchorValid = false;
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
            updateScroll(); captureScrollAnchor(); update();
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
        if (m_scrollAnchorValid && m_scrollAnchorDir == scrollAnchorKey()) {
            ScrollAnchor a = m_scrollAnchor;
            if (m_scrollAnchorCellH > 0)
                a.intra = a.intra * cellH() / m_scrollAnchorCellH;
            a.offset = m_offset;
            return a;
        }
        ScrollAnchor a;
        a.offset = m_offset;
        int colsN = m_grid ? cols() : 1;
        int row = qMax(0, (m_offset - barHeight() - 2) / cellH());
        a.index = row * colsN;
        a.intra = m_offset - (barHeight() + 2 + row * cellH());
        if (a.index >= 0 && a.index < m_entries.size())
            a.path = m_entries[a.index].path;
        return a;
    }
    void FileView::captureScrollAnchor() {
        if (m_scrollRestorePending) return;
        if (m_entries.isEmpty() || cellH() <= 0) return;
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG_SCROLL"))
            qWarning() << "[scrollcap]" << m_dir << "off" << m_offset
                       << "size" << size() << "entries"
                       << m_entries.size();
        int colsN = m_grid ? cols() : 1;
        int row = qMax(0, (m_offset - barHeight() - 2) / cellH());
        m_scrollAnchor = {row * colsN,
                          m_offset - (barHeight() + 2 + row * cellH()),
                          m_offset, QString()};
        if (m_scrollAnchor.index < m_entries.size())
            m_scrollAnchor.path =
                m_entries[m_scrollAnchor.index].path;
        m_scrollAnchorDir = scrollAnchorKey();
        m_scrollAnchorCellH = cellH();
        m_scrollAnchorValid = true;
    }
    QString FileView::scrollAnchorKey() const {
        // Virtual listings share m_dir with their folder; their
        // indices must never apply to (or be saved as) the
        // folder's scroll, and vice versa on resize.
        if (!m_pinboardName.isEmpty())
            return QStringLiteral("\x01pin:") + m_pinboardName;
        if (m_searchMode)
            return QStringLiteral("\x01virt:") + m_dir + '\x01' +
                   m_searchQuery + '\x01' + m_displayLabel;
        return m_dir;
    }
    void FileView::applyScrollAnchor() {
        if (m_scrollRestorePending || windowMinimized()) {
            updateScroll(); // thumb only; offset/anchor frozen
            return;
        }
        if (!m_scrollAnchorValid || m_entries.isEmpty() ||
            m_scrollAnchorDir != scrollAnchorKey()) {
            updateScroll();
            return;
        }
        int colsN = m_grid ? cols() : 1;
        // Path wins over index: reloads insert/resort above
        // the viewport and index-only anchors shift content.
        if (!m_scrollAnchor.path.isEmpty() &&
            !(m_scrollAnchor.index >= 0 &&
              m_scrollAnchor.index < m_entries.size() &&
              m_entries[m_scrollAnchor.index].path ==
                  m_scrollAnchor.path)) {
            for (int i = 0; i < m_entries.size(); ++i)
                if (m_entries[i].path == m_scrollAnchor.path) {
                    m_scrollAnchor.index = i;
                    break;
                }
        }
        int row = qBound(0, m_scrollAnchor.index,
                         int(m_entries.size()) - 1) / colsN;
        int intra = m_scrollAnchorCellH > 0
            ? m_scrollAnchor.intra * cellH() / m_scrollAnchorCellH
            : m_scrollAnchor.intra;
        updateScroll(); // range for current geometry first
        m_restoringScroll = true;
        // Clamped only for display at transient geometry; the
        // stored anchor survives and reapplies exact on the
        // next resize/show when the range fits again.
        // Assign m_offset directly: setValue(target) is a no-op
        // (no valueChanged) when setRange already clamped the
        // thumb to that same target, stranding the old offset.
        m_offset = qBound(0, barHeight() + 2 + row * cellH() + intra,
                          m_scroll->maximum());
        m_scroll->setValue(m_offset);
        m_restoringScroll = false;
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG_SCROLL"))
            qWarning() << "[scrollapply]" << m_dir << "idx"
                       << m_scrollAnchor.index << "off" << m_offset
                       << "size" << size() << "max"
                       << m_scroll->maximum();
    }
    int FileView::scrollOffset() const { return m_offset; }
    void FileView::restoreScrollAnchor(const ScrollAnchor &a) {
        m_scrollAnchor = a;
        m_scrollAnchorDir = !m_loadingDir.isEmpty() ? m_loadingDir
                                                    : scrollAnchorKey();
        m_scrollAnchorCellH = cellH();
        m_scrollAnchorValid = true;
        if (m_entries.isEmpty()) { // listing not landed yet
            m_pendingAnchor = a;
            m_hasPendingAnchor = true;
            m_pendingAnchorDir = m_scrollAnchorDir;
            m_offset = a.offset;
            return;
        }
        applyScrollAnchor();
    }
    void FileView::freezeScroll() {
        if (m_scrollRestorePending) return; // never overwrite
        if (m_entries.isEmpty()) return;
        m_scrollAnim.stop();
        m_dragScroll.stop();
        if (!m_scrollAnchorValid || m_scrollAnchorDir != scrollAnchorKey())
            captureScrollAnchor();
        m_frozenOffset = m_offset;
        m_frozenCols = m_grid ? cols() : 1;
        m_frozenGeomCellH = cellH();
        m_frozenAnchor = m_scrollAnchor;
        m_frozenDir = scrollAnchorKey();
        m_frozenCellH = m_scrollAnchorCellH;
        m_frozenValid = m_scrollAnchorValid &&
                        m_scrollAnchorDir == m_frozenDir;
        m_frozenThawed = false;
        m_revalidateAfterRestore = false;
        m_scrollRestorePending = true;
    }
    void FileView::thawScroll() {
        if (!m_scrollRestorePending) return;
        if (windowMinimized() || !isVisible()) return;
        m_scrollRestoreTimer.start(); // debounce to stable geom
    }
    void FileView::commitScrollRestore() {
        if (!m_scrollRestorePending) return;
        if (windowMinimized() || !isVisible()) return;
        if (m_entries.isEmpty()) { m_scrollRestoreTimer.start(); return; }
        const bool sameGeom = scrollAnchorKey() == m_frozenDir &&
            (m_grid ? cols() : 1) == m_frozenCols &&
            cellH() == m_frozenGeomCellH;
        // Exact pixels only if anchor item still at same index
        // (reload inserts/resort while frozen -> path mapping).
        bool sameIndex = !m_frozenValid || m_frozenAnchor.path.isEmpty() ||
            (m_frozenAnchor.index >= 0 &&
             m_frozenAnchor.index < m_entries.size() &&
             m_entries[m_frozenAnchor.index].path == m_frozenAnchor.path);
        m_scrollRestorePending = false;
        if (m_frozenValid) {
            m_scrollAnchor = m_frozenAnchor;
            m_scrollAnchorDir = m_frozenDir;
            m_scrollAnchorCellH = m_frozenCellH;
            m_scrollAnchorValid = true;
        }
        if (sameGeom && sameIndex) {
            updateScroll();
            m_restoringScroll = true;
            m_offset = qBound(0, m_frozenOffset, m_scroll->maximum());
            m_scroll->setValue(m_offset);
            m_restoringScroll = false;
        } else if (m_frozenValid)
            applyScrollAnchor(); // final geometry, path-corrected
        m_frozenThawed = true;
        update();
        if (m_revalidateAfterRestore) {
            m_revalidateAfterRestore = false;
            revalidate();
        }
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
        if (preview()->isActive() && !m_folderPreviewDir.isEmpty() &&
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
        if (!preview()->isActive()) {
            // Arrow during hover dwell/decode on a folder: show
            // now and apply the step, never drop the key.
            if (!arrow || m_hover < 0 || m_hover >= m_entries.size() ||
                m_entries[m_hover].kind != Kind::Dir)
                return false;
            m_hoverTimer.stop();
            showHover();
            if (!preview()->isActive()) return false;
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
        if (key == Qt::Key_Escape) { preview()->closePreview(); return true; }
        if (key == Qt::Key_P) { preview()->toggleInfo(); return true; }
        if (key == Qt::Key_Q || key == Qt::Key_W || key == Qt::Key_E || key == Qt::Key_I) {
            preview()->transformPreview(key); return true;
        }
        if (key == Qt::Key_M && (mods & Qt::AltModifier) &&
            preview()->isVideo()) {
            preview()->toggleMute(); return true;
        }
        // [ ] scrub fallback (KWin eats Alt+wheel for opacity on
        // some setups); { } = Shift, bigger step.
        if (key == Qt::Key_BracketLeft) { preview()->altWheel(120, false); return true; }
        if (key == Qt::Key_BracketRight) { preview()->altWheel(-120, false); return true; }
        if (key == Qt::Key_BraceLeft) { preview()->altWheel(120, true); return true; }
        if (key == Qt::Key_BraceRight) { preview()->altWheel(-120, true); return true; }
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
        if (out.isEmpty() && m_selected >= 0 &&
            m_selected < m_entries.size())
            out << m_entries[m_selected].path;
        return out;
    }
    void FileView::setSingleSelection(int i) {
        m_selected = i; m_anchor = i;
        m_selection.clear();
        if (i >= 0) m_selection.insert(i);
    }
