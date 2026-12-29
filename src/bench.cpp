#include "photon_internal.h"

// --test-face-sort + --bench-* modes (were inline in main()).
int runFaceSortTest(const QStringList &args) {
    int i = args.indexOf("--test-face-sort");
    auto r = scanFaceSort(args.value(i + 1), args.value(i + 2), {});
    for (const auto &d : r.first)
        printf("DEST %s photos=%d\n", qPrintable(d.name), d.photos);
    for (const auto &it : r.second)
        printf("ITEM %s -> %s %.3f\n", qPrintable(QFileInfo(it.path).fileName()),
               qPrintable(it.destName), double(it.score));
    return r.first.isEmpty() || r.second.isEmpty() ? 1 : 0;
}

// Returns exit code, or -1 to fall through to normal startup.
int runBenchModes(const QStringList &args) {
    if (args.contains("--bench-start")) {
        benchWatchdog(40, "--bench-start");
        // Cold start: process launch (script wall-clock) -> listing ->
        // visible thumbs settled. Prints internal ms since main().
        int i = args.indexOf("--bench-start");
        QString dir = QFileInfo(args.value(i + 1)).absoluteFilePath();
        appSettings().setValue("indexingEnabled", false);
        appSettings().setValue("iconsEnabled", true);
        MainWindow win(dir);
        win.resize(1280, 820);
        win.show();
        // maxtime>0: processEvents(...,0) drains until empty and can
        // starve forever under a watcher/repaint event flood.
        auto pump = [](auto pred, int ms) {
            // Pred first, tiny maxtime: listing row must measure
            // entries landing, not the paint/thumb flood after it.
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                if (pred()) return true;
                QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
            }
            return pred();
        };
        FileView *v = nullptr;
        pump([&] {
            auto vs = win.findChildren<FileView *>();
            if (!vs.isEmpty() && vs[0]->entryCount() > 0) v = vs[0];
            return v != nullptr;
        }, 15000);
        qint64 listMs = g_bootClock.elapsed();
        bool settled = pump([&] { return g_thumbPending.load() == 0; }, 20000);
        printf("[bench-start] listing %lld ms thumbs %lld ms entries=%d loaded=%d pending=%d%s\n",
               (long long)listMs, (long long)g_bootClock.elapsed(),
               v ? v->entryCount() : -1, v ? v->loadedThumbCount() : -1,
               g_thumbPending.load(), settled ? "" : " TIMEOUT");
        fflush(stdout);
        killAllHelpers();
        std::_Exit(v ? 0 : 1); // destructors can wedge (see closeEvent)
    }
    if (args.contains("--bench-all")) {
        benchWatchdog(900, "--bench-all");
        // Perf battery over generated testdata (tools/bench-photon.sh).
        // Layout: small/ large/ subfolders/subNN/ media/ search/
        // Medians; first (cold-pack) vs warm where they differ.
        // Hot-loop rows isolate language-addressable CPU (histogram,
        // premultiply, scale, filter scan, pack parse) from I/O-bound
        // paths (decode, listing, process spawn): the lang-share rows
        // at the end say what % a language rewrite could even touch.
        int i = args.indexOf("--bench-all");
        QString root = QFileInfo(args.value(i + 1)).absoluteFilePath();
        int runs = qBound(1, args.value(i + 2, "5").toInt(), 21);
        appSettings().setValue("indexingEnabled", false);
        appSettings().setValue("iconsEnabled", true);
        auto median = [](QVector<double> v) {
            if (v.isEmpty()) return -1.0;
            std::sort(v.begin(), v.end());
            return v.size() % 2 ? v[v.size() / 2]
                                : (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2;
        };
        QHash<QString, double> med;
        auto report = [&](const QString &name, QVector<double> v,
                          const QString &note = QString()) {
            double m = median(v);
            med[name] = m;
            auto mm = std::minmax_element(v.begin(), v.end());
            printf("%-34s %9.2f ms  (%.2f..%.2f n=%d)%s%s\n",
                   qPrintable(name), m, v.isEmpty() ? -1 : *mm.first,
                   v.isEmpty() ? -1 : *mm.second, int(v.size()),
                   note.isEmpty() ? "" : "  ", qPrintable(note));
            fflush(stdout);
            return m;
        };
        auto pump = [](auto pred, int ms) { // pred first, see bench-start
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                if (pred()) return double(t.elapsed());
                QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
            }
            return pred() ? double(t.elapsed()) : -1.0;
        };
        auto timeIt = [&](auto fn, int n) {
            QVector<double> v;
            for (int k = 0; k < n; ++k) {
                QElapsedTimer t; t.start();
                fn(k);
                v.push_back(t.nsecsElapsed() / 1e6);
            }
            return v;
        };
        printf("photon ffmpeg: %s\n", qPrintable(ffmpegHelper("ffmpeg")));
        {
            QStringList fmts;
            for (const QByteArray &f : QImageReader::supportedImageFormats())
                fmts << QString::fromLatin1(f);
            printf("qt image formats: %s\n", qPrintable(fmts.join(" ")));
        }
        printf("== decode / thumbs (OS cache warm, no pack) ==\n");
        QString media = root + "/media";
        for (const char *f : {"photo.jpg", "photo.png", "photo.webp",
                              "alpha.png"}) {
            QString p = media + "/" + f;
            if (!QFile::exists(p)) continue;
            QImage probe;
            auto v = timeIt([&](int) { probe = makeImageThumb(p); }, runs);
            report(QString("thumb ") + f, v,
                   probe.isNull() ? "FAILED" : QString("%1x%2").arg(probe.width()).arg(probe.height()));
            auto hv = timeIt([&](int) { probe = decodeImageFit(p, QSize(1280, 960)); }, runs);
            report(QString("hover ") + f, hv,
                   probe.isNull() ? "FAILED" : QString("%1x%2").arg(probe.width()).arg(probe.height()));
        }
        if (QFile::exists(media + "/clip.mp4")) {
            QImage probe;
            auto v = timeIt([&](int) { probe = makeVideoPoster(media + "/clip.mp4"); }, runs);
            report("thumb clip.mp4 poster", v, probe.isNull() ? "FAILED" : "");
        }
        printf("== hot loops (language-addressable CPU) ==\n");
        QImage photo(media + "/photo.jpg");
        QImage thumb = makeImageThumb(media + "/photo.jpg");
        if (!thumb.isNull()) {
            volatile float sink = 0;
            auto v = timeIt([&](int) {
                for (int k = 0; k < 100; ++k) {
                    sink += colorHistogram(thumb)[0];
                    sink += imageStats(thumb).bright;
                }
            }, runs);
            for (double &x : v) x /= 100;
            report("loop histogram+stats /image", v);
            auto hv2 = timeIt([&](int) {
                for (int k = 0; k < 100; ++k) sink += colorHistogram(thumb)[0];
            }, runs);
            for (double &x : hv2) x /= 100;
            report("loop histogram /image", hv2);
        }
        QImage alpha(media + "/alpha.png");
        if (!alpha.isNull()) {
            QImage argb = alpha.convertToFormat(QImage::Format_ARGB32);
            auto v = timeIt([&](int) {
                for (int k = 0; k < 10; ++k)
                    (void)argb.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            }, runs);
            for (double &x : v) x /= 10;
            report("loop premultiply 1600x1200", v);
        }
        if (!photo.isNull()) {
            auto v = timeIt([&](int) {
                for (int k = 0; k < 10; ++k)
                    (void)photo.scaled(168, 168, Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation);
            }, runs);
            for (double &x : v) x /= 10;
            report("loop smooth scale ->168", v);
            auto fv = timeIt([&](int) {
                for (int k = 0; k < 10; ++k)
                    (void)photo.scaled(168, 168, Qt::KeepAspectRatio,
                                       Qt::FastTransformation);
            }, runs);
            for (double &x : fv) x /= 10;
            report("loop fast scale ->168", fv);
        }
        // Filter scan over the large folder's names (compiled tokens,
        // precomputed metadata: the real per-keystroke CPU).
        {
            QVector<Entry> entries;
            for (const QFileInfo &fi : QDir(root + "/large").entryInfoList(
                     QDir::AllEntries | QDir::NoDotAndDotDot, QDir::NoSort)) {
                Entry e; e.name = fi.fileName(); e.path = fi.absoluteFilePath();
                e.isDir = fi.isDir(); e.size = fi.size();
                e.kind = kindOf(e.name, e.isDir);
                ensureFilterMeta(e);
                entries.push_back(e);
            }
            auto compiled = compileFilterTokens({"apple"});
            volatile int hits = 0;
            auto v = timeIt([&](int) {
                hits = 0;
                for (Entry &e : entries) if (filterScoreEntry(e, compiled) > 0) ++hits;
            }, runs);
            report("loop filter scan large", v,
                   QString("%1 entries %2 hits").arg(entries.size()).arg(int(hits)));
            auto gv = timeIt([&](int) {
                auto c2 = compileFilterTokens({"*.jpg"});
                hits = 0;
                for (Entry &e : entries) if (filterScoreEntry(e, c2) > 0) ++hits;
            }, runs);
            report("loop filter glob large", gv, QString("%1 hits").arg(int(hits)));
        }
        // Pack parse: synthetic 5000-record pack, cache cleared per run.
        {
            QString pdir = root + "/packtest";
            QDir().mkpath(pdir);
            QByteArray jpeg;
            { QBuffer b(&jpeg); b.open(QIODevice::WriteOnly); thumb.save(&b, "JPEG", 75); }
            QFile pf(pdir + "/.photon.pack");
            if (pf.open(QIODevice::WriteOnly)) {
                pf.write("PHOTONPK1\n");
                for (int k = 0; k < 5000; ++k) {
                    QByteArray name = QString("thumb:img_%1.jpg").arg(k).toUtf8();
                    quint32 nl = name.size(), il = jpeg.size();
                    qint64 mt = 1700000000, sz = 12345;
                    pf.write(reinterpret_cast<const char *>(&nl), 4);
                    pf.write(name);
                    pf.write(reinterpret_cast<const char *>(&mt), 8);
                    pf.write(reinterpret_cast<const char *>(&sz), 8);
                    pf.write(reinterpret_cast<const char *>(&il), 4);
                    pf.write(jpeg);
                }
            }
            pf.close();
            auto v = timeIt([&](int) {
                PreviewPack::clearPackIndexCache();
                PreviewPack pack; pack.load(pdir);
            }, runs);
            report("loop pack parse 5000 rec", v,
                   QString("%1 KB").arg(QFileInfo(pdir + "/.photon.pack").size() / 1024));
        }
        printf("== folder enter / go-up (listing, then thumbs settled) ==\n");
        MainWindow win(root);
        win.resize(1280, 820);
        win.show();
        pump([&] { return !win.findChildren<FileView *>().isEmpty(); }, 10000);
        FileView *view = win.findChildren<FileView *>().value(0);
        if (!view) { printf("no view\n"); return 1; }
        auto settle = [&](int ms = 30000) {
            // Total deadline, not per-retry (was 20x60s if pending stuck).
            // packReady too: file thumbs defer until pack index lands,
            // so pending==0 alone can precede queueing.
            QElapsedTimer t; t.start();
            auto done = [&] {
                return g_thumbPending.load() == 0 && view->packReady();
            };
            while (t.elapsed() < ms) {
                pump(done, int(ms - t.elapsed()));
                pump([] { return false; }, 15);
                if (done()) break;
            }
            if (!done())
                printf("[bench] settle TIMEOUT pending=%d queued=%d "
                       "poolActive=%d packReady=%d loaded=%d jobs=%lld "
                       "packDecodes=%lld generated=%lld cacheHits=%lld "
                       "coalesced=%lld\n",
                       g_thumbPending.load(), g_thumbQueued.load(),
                       view->thumbPoolActive(), int(view->packReady()),
                       view->loadedThumbCount(),
                       (long long)g_thumbJobs.load(),
                       (long long)g_thumbPackDecodes.load(),
                       (long long)g_thumbGenerated.load(),
                       (long long)g_thumbCacheHits.load(),
                       (long long)g_thumbCoalesced.load());
            fflush(stdout);
            return 0.0;
        };
        settle();
        struct Target { QString name, path; int expect; };
        QVector<Target> targets = {
            {"small", root + "/small", 20},
            {"large", root + "/large", 2000},
            {"subfolders", root + "/subfolders", 60},
        };
        for (const Target &tg : targets) {
            // Cold pack first entry, then warm repeats.
            QFile::remove(tg.path + "/.photon.pack");
            QVector<double> listV, thumbV;
            double coldThumb = -1;
            qint64 jobs0 = g_thumbJobs.load(), pack0 = g_thumbPackDecodes.load(),
                   gen0 = g_thumbGenerated.load(), hit0 = g_thumbCacheHits.load();
            for (int k = 0; k < runs; ++k) {
                view->navigate(root);
                pump([&] { return view->dir() == root; }, 10000);
                settle();
                QElapsedTimer t; t.start();
                view->navigate(tg.path);
                double listMs = pump([&] {
                    return view->dir() == tg.path && view->entryCount() >= tg.expect;
                }, 30000);
                (void)listMs;
                listV.push_back(t.elapsed());
                settle();
                double total = t.elapsed();
                if (k == 0) coldThumb = total; else thumbV.push_back(total);
            }
            report("enter " + tg.name + " listing", listV,
                   QString("%1 entries").arg(tg.expect));
            printf("%-34s %9.2f ms  (first, pack deleted)\n",
                   qPrintable("enter " + tg.name + " thumbs cold"), coldThumb);
            med["enter " + tg.name + " thumbs cold"] = coldThumb;
            report("enter " + tg.name + " thumbs warm", thumbV,
                   QString("jobs=%1 packDecodes=%2 generated=%3 cacheHits=%4 loaded=%5")
                       .arg(g_thumbJobs.load() - jobs0)
                       .arg(g_thumbPackDecodes.load() - pack0)
                       .arg(g_thumbGenerated.load() - gen0)
                       .arg(g_thumbCacheHits.load() - hit0)
                       .arg(view->loadedThumbCount()));
        }
        {
            QVector<double> v;
            for (int k = 0; k < runs; ++k) {
                view->navigate(root + "/subfolders/sub00");
                pump([&] {
                    return view->dir() == root + "/subfolders/sub00" &&
                           view->entryCount() >= 30;
                }, 30000);
                settle();
                QElapsedTimer t; t.start();
                view->goUp();
                pump([&] {
                    return view->dir() == root + "/subfolders" &&
                           view->entryCount() >= 60;
                }, 30000);
                v.push_back(t.elapsed());
                settle();
            }
            report("go-up to subfolders listing", v);
        }
        printf("== filter / colour / search / paint ==\n");
        view->navigate(root + "/large");
        pump([&] { return view->entryCount() >= 2000; }, 30000);
        settle();
        {
            QVector<double> v;
            int full = view->entryCount(), filtered = -1;
            for (int k = 0; k < runs; ++k) {
                QElapsedTimer t; t.start();
                view->setFilter("apple");
                pump([&] { return view->entryCount() < full; }, 30000);
                v.push_back(t.elapsed());
                filtered = view->entryCount();
                view->setFilter("");
                pump([&] { return view->entryCount() >= full; }, 30000);
                settle();
            }
            report("filter typing 'apple' large", v,
                   QString("%1 -> %2").arg(full).arg(filtered));
        }
        {
            // Seed large pack with every thumb (fully-scrolled folder):
            // colour first-run then pays pack decode + histogram x2000.
            QByteArray jpeg;
            { QBuffer b(&jpeg); b.open(QIODevice::WriteOnly); thumb.save(&b, "JPEG", 75); }
            QFile pf(root + "/large/.photon.pack");
            if (pf.open(QIODevice::WriteOnly)) {
                pf.write("PHOTONPK1\n");
                for (const QFileInfo &fi : QDir(root + "/large").entryInfoList(
                         QDir::Files, QDir::NoSort)) {
                    QByteArray name = ("thumb:" + fi.fileName()).toUtf8();
                    quint32 nl = name.size(), il = jpeg.size();
                    qint64 mt = fi.lastModified().toSecsSinceEpoch(), sz = fi.size();
                    pf.write(reinterpret_cast<const char *>(&nl), 4);
                    pf.write(name);
                    pf.write(reinterpret_cast<const char *>(&mt), 8);
                    pf.write(reinterpret_cast<const char *>(&sz), 8);
                    pf.write(reinterpret_cast<const char *>(&il), 4);
                    pf.write(jpeg);
                }
            }
            pf.close();
            PreviewPack::clearPackIndexCache();
        }
        {
            QVector<double> v;
            double first = -1;
            int full = view->entryCount(), filtered = -1;
            int bucket = bucketForColor(QColor(220, 40, 40));
            for (int k = 0; k < runs; ++k) {
                QElapsedTimer t; t.start();
                view->setColorFilter(bucket, 0.50f, "Red");
                pump([&] { return view->entryCount() < full; }, 60000);
                double ms = t.elapsed();
                if (k == 0) first = ms; else v.push_back(ms);
                filtered = view->entryCount();
                view->setColorFilter(-1, 0.15f, "");
                pump([&] { return view->entryCount() >= full; }, 30000);
                settle();
            }
            printf("%-34s %9.2f ms  (first, histograms cold)\n",
                   "colour filter red large first", first);
            med["colour filter red large first"] = first;
            report("colour filter red large warm", v,
                   QString("%1 -> %2").arg(full).arg(filtered));
        }
        {
            QVector<double> buildV, queryV;
            qint64 n = 0, hits = 0;
            for (int k = 0; k < runs; ++k) {
                QElapsedTimer t; t.start();
                auto index = buildIndex(root + "/search", false);
                buildV.push_back(t.elapsed());
                n = index.size();
                t.restart();
                QVector<QPair<int, QString>> h;
                for (auto &e : index) {
                    int s = scoreMatch(e.nameLower, e.pathLower, {"apple", "fruit"});
                    if (s > 0) h.push_back({s, e.rel});
                }
                std::sort(h.begin(), h.end(),
                          [](auto &a, auto &b) { return a.first > b.first; });
                queryV.push_back(t.nsecsElapsed() / 1e6);
                hits = h.size();
            }
            report("search index build", buildV, QString("%1 names").arg(n));
            report("search query rank", queryV, QString("%1 hits").arg(hits));
        }
        {
            view->navigate(root + "/large");
            pump([&] { return view->entryCount() >= 2000; }, 30000);
            settle();
            QVector<double> v;
            for (int k = 0; k < runs; ++k) {
                QElapsedTimer t; t.start();
                for (int j = 0; j < 20; ++j) view->repaint();
                v.push_back(t.nsecsElapsed() / 1e6 / 20);
            }
            report("scroll paint /frame large", v, "offscreen raster");
            QVector<double> pv;
            for (int k = 0; k < runs; ++k) {
                QElapsedTimer t; t.start();
                QKeyEvent pg(QEvent::KeyPress, Qt::Key_PageDown, Qt::NoModifier);
                QApplication::sendEvent(view, &pg);
                view->repaint();
                pv.push_back(t.nsecsElapsed() / 1e6);
                settle();
            }
            report("page-down + paint large", pv);
        }
        printf("== montage / count ==\n");
        {
            QImage m;
            auto v = timeIt([&](int) {
                m = makeFolderThumb(root + "/subfolders/sub00");
            }, runs);
            report("montage sub00 (pack warm)", v, m.isNull() ? "FAILED" : "");
            QVector<double> cv;
            qint64 count = 0;
            for (int k = 0; k < runs; ++k) {
                QElapsedTimer t; t.start();
                count = 0;
                QDirIterator it(root + "/subfolders",
                                QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                                QDirIterator::Subdirectories);
                while (it.hasNext()) { it.next(); if (it.fileInfo().isFile()) ++count; }
                cv.push_back(t.elapsed());
            }
            report("count subfolders recursive", cv, QString("%1 files").arg(count));
        }
        printf("== language-addressable share ==\n");
        auto share = [&](const char *what, double loopMs, double totalMs) {
            if (loopMs < 0 || totalMs <= 0) return;
            printf("%-34s %9.1f %%  (loop %.2f of %.2f ms; even 2x loop = %.1f%% saved)\n",
                   what, 100.0 * loopMs / totalMs, loopMs, totalMs,
                   50.0 * loopMs / totalMs);
        };
        share("filter scan / filter typing",
              med.value("loop filter scan large", -1),
              med.value("filter typing 'apple' large", -1));
        share("histogram x2000 / colour 1st",
              med.value("loop histogram /image", -1) * 2000,
              med.value("colour filter red large first", -1));
        share("premultiply / hover alpha.png",
              med.value("loop premultiply 1600x1200", -1),
              med.value("hover alpha.png", -1));
        share("pack parse 5k / enter large warm",
              med.value("loop pack parse 5000 rec", -1),
              med.value("enter large thumbs warm", -1));
        share("search rank / index+rank",
              med.value("search query rank", -1),
              med.value("search index build", -1) +
                  med.value("search query rank", -1));
        printf("Rest is decode (ffmpeg/Qt codecs), stat/readdir, process\n"
               "spawn, paint/blit: same native code in any language.\n");
        fflush(stdout);
        killAllHelpers();
        std::_Exit(0); // destructors can wedge (see closeEvent)
    }
    if (args.contains("--bench-search")) {
        int i = args.indexOf("--bench-search");
        QString root = args.value(i + 1), query = args.value(i + 2, "apple");
        QElapsedTimer t; t.start();
        auto index = buildIndex(root, true);
        qint64 buildMs = t.elapsed();
        t.restart();
        QStringList tokens = query.toLower().split(' ', Qt::SkipEmptyParts);
        QVector<QPair<int, QString>> hits;
        for (auto &e : index) {
            int s = scoreMatch(e.nameLower, e.pathLower, tokens);
            if (s > 0) hits.push_back({s + (e.isDir ? 5 : 0), e.rel});
        }
        std::sort(hits.begin(), hits.end(), [](auto &a, auto &b) { return a.first > b.first; });
        printf("index: %lld names in %lld ms · query \"%s\": %lld hits ranked in %lld ms\n",
               (long long)index.size(), (long long)buildMs, qPrintable(query),
               (long long)hits.size(), (long long)t.elapsed());
        for (int k = 0; k < qMin(10, int(hits.size())); ++k)
            printf("  %d  %s\n", hits[k].first, qPrintable(hits[k].second));
        return 0;
    }
    if (args.contains("--bench-pack")) {
        // Time loading every record type for one folder (single-pass
        // shared index: first load parses, the rest are cache hits).
        int i = args.indexOf("--bench-pack");
        QString dir = args.value(i + 1);
        QElapsedTimer t; t.start();
        PreviewPack thumb, dino, clip, ocr, face;
        thumb.load(dir);
        qint64 firstMs = t.elapsed(); t.restart();
        dino.load(dir, ".embeddings-dino.pack");
        clip.load(dir, ".embeddings-clip.pack");
        ocr.load(dir, ".ocr.pack");
        face.load(dir, ".face.pack");
        printf("pack: thumb %lld + dino %lld + clip %lld + ocr %lld + face %lld records; "
               "first load %lld ms, other four %lld ms\n",
               (long long)thumb.index.size(), (long long)dino.index.size(),
               (long long)clip.index.size(), (long long)ocr.index.size(),
               (long long)face.index.size(), (long long)firstMs,
               (long long)t.elapsed());
        // readRaw throughput over the clip records (pread handle cache).
        t.restart();
        qint64 bytes = 0; int reads = 0;
        for (auto it = clip.index.constBegin(); it != clip.index.constEnd(); ++it) {
            bytes += clip.readRaw(it.key(), it->mtime, it->size).size();
            ++reads;
        }
        printf("pack: %d readRaw, %lld bytes in %lld ms\n", reads,
               (long long)bytes, (long long)t.elapsed());
        return 0;
    }
    if (args.contains("--bench-index")) {
        int i = args.indexOf("--bench-index");
        QString root = args.value(i + 1);
        bool semantic = args.value(i + 2) == "semantic";
        QElapsedTimer t; t.start();
        auto index = buildIndex(root, true, nullptr, nullptr, {}, semantic);
        qint64 buildMs = t.elapsed();
        qint64 clipBytes = 0, ocrBytes = 0;
        for (const auto &e : index) {
            clipBytes += e.clipEmb.size() * 4;
            ocrBytes += e.ocrText.size() * 2;
        }
        printf("index%s: %lld entries in %lld ms, clip %lld KB, ocr %lld KB\n",
               semantic ? " (semantic)" : " (name-only)",
               (long long)index.size(), (long long)buildMs,
               (long long)(clipBytes / 1024), (long long)(ocrBytes / 1024));
        return 0;
    }
    if (args.contains("--dump-index")) {
        // Traversal-order dump for index parity checks.
        int i = args.indexOf("--dump-index");
        bool hidden = args.value(i + 2) != "visible";
        for (const auto &e : buildIndex(args.value(i + 1), hidden))
            printf("%s\t%s\t%s\t%d\t%lld\t%lld\t%d\n", qPrintable(e.rel),
                   qPrintable(e.nameLower), qPrintable(e.pathLower), e.isDir ? 1 : 0,
                   (long long)e.size, (long long)e.mtime, int(e.kind));
        return 0;
    }
    if (args.contains("--bench-filter")) {
        int i = args.indexOf("--bench-filter");
        QString dir = args.value(i + 1), query = args.value(i + 2);
        QStringList tokens = query.toLower().split(' ', Qt::SkipEmptyParts);
        QVector<QPair<int, QString>> hits;
        for (const QFileInfo &fi : QDir(dir).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot)) {
            int sc = filterScore(fi.fileName(), fi.fileName(), fi.isDir(),
                                 kindOf(fi.fileName(), fi.isDir()), fi.size(), tokens);
            if (sc > 0) hits.push_back({sc, fi.fileName()});
        }
        std::sort(hits.begin(), hits.end(), [](auto &a, auto &b) { return a.first > b.first; });
        printf("filter \"%s\": %lld matches\n", qPrintable(query), (long long)hits.size());
        for (auto &h : hits) printf("  %d  %s\n", h.first, qPrintable(h.second));
        return 0;
    }
    if (args.contains("--bench-color")) {
        int i = args.indexOf("--bench-color");
        QString dir = args.value(i + 1), want = args.value(i + 2).toLower();
        int bucket = -1;
        for (auto &e : colorPalette()) if (e.first.toLower() == want) bucket = want == "transparent" ? 15 : bucketForColor(e.second);
        if (bucket < 0) { printf("unknown colour %s\n", qPrintable(want)); return 1; }
        for (const QFileInfo &fi : QDir(dir).entryInfoList(QDir::Files)) {
            if (kindOf(fi.fileName(), false) != Kind::Image) continue;
            QImage img = makeImageThumb(fi.absoluteFilePath());
            float score = colorMatchScore(colorHistogram(img), bucket);
            printf("  %.2f  %s\n", score, qPrintable(fi.fileName()));
        }
        return 0;
    }
    if (args.contains("--bench-tag")) {
        int i = args.indexOf("--bench-tag");
        QString dir = args.value(i + 1), tag = args.value(i + 2).toLower();
        for (const QFileInfo &fi : QDir(dir).entryInfoList(QDir::Files)) {
            if (kindOf(fi.fileName(), false) != Kind::Image) continue;
            float score = tagScore(imageStats(makeImageThumb(fi.absoluteFilePath())), tag);
            printf("  %.2f  %s\n", score, qPrintable(fi.fileName()));
        }
        return 0;
    }
    if (args.contains("--bench-folder")) {
        int i = args.indexOf("--bench-folder");
        QString dir = args.value(i + 1);
        QElapsedTimer t; t.start();
        QFileInfoList infos = QDir(dir).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::NoSort);
        qint64 listMs = t.elapsed();
        t.restart();
        PreviewPack pack; pack.load(dir);
        printf("folder: %lld entries listed in %lld ms · sidecar index: %lld previews scanned in %lld ms\n",
               (long long)infos.size(), (long long)listMs,
               (long long)pack.index.size(), (long long)t.elapsed());
        return 0;
    }

    if (args.contains("--bench-tabs")) {
        // Two tabs, same folder: tab2 should reuse tab1's icons.
        int i = args.indexOf("--bench-tabs");
        QString dir = QFileInfo(args.value(i + 1)).absoluteFilePath();
        appSettings().setValue("indexingEnabled", false);
        appSettings().setValue("iconsEnabled", true);
        auto pump = [](auto pred, int ms) {
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                if (pred()) return t.elapsed();
                QThread::msleep(2);
            }
            return qint64(-1);
        };
        auto snap = [] {
            return QVector<qint64>{g_thumbJobs.load(), g_thumbPackDecodes.load(),
                g_thumbGenerated.load(), g_thumbCacheHits.load(),
                g_thumbCoalesced.load()};
        };
        auto report = [](const char *what, qint64 ms, FileView *v,
                         const QVector<qint64> &a, const QVector<qint64> &b) {
            QElapsedTimer pt; pt.start();
            for (int k = 0; k < 20; ++k) v->repaint();
            printf("[bench-tabs] %s %lld ms entries=%d thumbs=%d "
                   "jobs=+%lld packDecodes=+%lld generated=+%lld "
                   "cacheHits=+%lld coalesced=+%lld paint=%.2f ms\n",
                   what, (long long)ms, v->entryCount(),
                   v->loadedThumbCount(), (long long)(b[0] - a[0]),
                   (long long)(b[1] - a[1]), (long long)(b[2] - a[2]),
                   (long long)(b[3] - a[3]), (long long)(b[4] - a[4]),
                   pt.elapsed() / 20.0);
            fflush(stdout);
        };
        auto s0 = snap();
        MainWindow win(dir);
        win.resize(1280, 820);
        win.show();
        auto views = [&] { return win.findChildren<FileView *>(); };
        pump([&] { return !views().isEmpty() && views()[0]->entryCount() > 0; }, 10000);
        FileView *v1 = views().value(0);
        if (!v1) { printf("[bench-tabs] no view\n"); return 1; }
        QElapsedTimer t1; t1.start();
        pump([&] { return g_thumbPending.load() == 0 && v1->loadedThumbCount() > 0; }, 60000);
        // Settle: pack-ready retry at 120ms can queue a second wave.
        pump([] { return false; }, 150);
        pump([&] { return g_thumbPending.load() == 0; }, 60000);
        report("tab1", t1.elapsed(), v1, s0, snap());
        auto s1 = snap();
        QElapsedTimer t2; t2.start();
        for (QAction *a : win.findChildren<QAction *>())
            if (a->text() == "New Tab") { a->trigger(); break; }
        FileView *v2 = nullptr;
        pump([&] {
            for (FileView *v : views())
                if (v != v1 && v->dir() == dir && v->entryCount() > 0) v2 = v;
            return v2 != nullptr;
        }, 10000);
        if (!v2) { printf("[bench-tabs] no tab2\n"); return 1; }
        pump([&] { return g_thumbPending.load() == 0 && v2->loadedThumbCount() > 0; }, 60000);
        pump([] { return false; }, 150);
        pump([&] { return g_thumbPending.load() == 0; }, 60000);
        report("tab2", t2.elapsed(), v2, s1, snap());
        // Scroll tab2 a page: same place tab1 would scroll to.
        auto s2 = snap();
        QElapsedTimer t3; t3.start();
        QKeyEvent pg(QEvent::KeyPress, Qt::Key_PageDown, Qt::NoModifier);
        QApplication::sendEvent(v2, &pg);
        pump([] { return false; }, 200);
        pump([&] { return g_thumbPending.load() == 0; }, 60000);
        report("tab2-scroll", t3.elapsed(), v2, s2, snap());
        // Idle CPU, both tabs open.
        struct rusage ru0, ru1;
        getrusage(RUSAGE_SELF, &ru0);
        pump([] { return false; }, 2000);
        getrusage(RUSAGE_SELF, &ru1);
        double cpu = (ru1.ru_utime.tv_sec - ru0.ru_utime.tv_sec) +
                     (ru1.ru_utime.tv_usec - ru0.ru_utime.tv_usec) / 1e6 +
                     (ru1.ru_stime.tv_sec - ru0.ru_stime.tv_sec) +
                     (ru1.ru_stime.tv_usec - ru0.ru_stime.tv_usec) / 1e6;
        printf("[bench-tabs] idle cpu %.3f s / 2 s, pending=%d\n",
               cpu, g_thumbPending.load());
        return 0;
    }
    return -1;
}
