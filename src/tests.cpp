#include "photon_internal.h"

// --test-transfer self-test (was inline in main()).
int runTransferTests() {
    // Self-test of the safe transfer engine in a temp sandbox.
    QTemporaryDir tmp;
    QString a = tmp.path() + "/a", b = tmp.path() + "/b";
    QDir().mkpath(a + "/sub"); QDir().mkpath(b);
    auto write = [](const QString &p, const QByteArray &d) {
        QFile f(p); f.open(QIODevice::WriteOnly); f.write(d);
    };
    write(a + "/one.txt", "hello");
    write(a + "/sub/two.txt", "world!");
    QFile::link(a + "/one.txt", a + "/link.txt");
    int fails = 0;
    auto check = [&](bool cond, const char *what) {
        printf("%s %s\n", cond ? "PASS" : "FAIL", what);
        if (!cond) ++fails;
    };
    QVector<UndoOp> undo;
    auto r1 = transferPaths({a + "/one.txt"}, b, false, &undo);
    check(r1.first == 1 && QFile::exists(b + "/one.txt") && !QFile::exists(a + "/one.txt"), "move file");
    pushUndo(undo);
    check(undoLabel() == "Revert moving one.txt", "undo label move");
    undoLastTransfer();
    check(QFile::exists(a + "/one.txt") && !QFile::exists(b + "/one.txt"), "undo move");
    write(b + "/one.txt", "existing");
    auto r2 = transferPaths({a + "/one.txt"}, b, false);
    check(r2.first == 0 && QFile::exists(a + "/one.txt"), "collision never overwrites, source intact");
    QFile::remove(b + "/one.txt");
    auto r3 = transferPaths({a}, a + "/sub", false);
    check(r3.first == 0 && QFile::exists(a + "/sub/two.txt"), "move folder into itself refused");
    QVector<UndoOp> undo2;
    auto r4 = transferPaths({a + "/sub"}, b, true, &undo2);
    check(r4.first == 1 && QFile::exists(b + "/sub/two.txt") && QFile::exists(a + "/sub/two.txt"), "copy folder recursive");
    { undoStack().push_back(undo2); while (undoStack().size() > 50) undoStack().removeFirst(); }
    undoLastTransfer();
    check(!QFile::exists(b + "/sub") && QFile::exists(a + "/sub/two.txt"), "undo copy removes copy only");
    auto r5 = transferPaths({a + "/link.txt"}, b, false, nullptr, true);
    check(r5.first == 1 && QFileInfo(b + "/link.txt").isSymLink() && QFile::exists(a + "/one.txt"),
          "symlink moved as link (copy path), target untouched");
    auto r6 = transferPaths({a + "/sub"}, b, false, nullptr, true);
    check(r6.first == 1 && QFile::exists(b + "/sub/two.txt") && !QFile::exists(a + "/sub"),
          "forced copy-path move (cross-device sim)");
    check(QDir(b).entryList({".photon-partial-*"}, QDir::Hidden).isEmpty(), "no partials left behind");
    auto r7 = transferPaths({a + "/one.txt"}, a, false);
    check(r7.first == 0 && QFile::exists(a + "/one.txt"), "move onto itself is a no-op");
    // Conflict decisions: rename, replace (to trash), undo replace.
    write(a + "/dup.txt", "incoming");
    write(b + "/dup.txt", "existing");
    QHash<QString, int> decRename{{a + "/dup.txt", ConflictRename}};
    auto r8 = transferPaths({a + "/dup.txt"}, b, true, nullptr, false, &decRename);
    check(r8.first == 1 && QFile::exists(b + "/dup (2).txt") && QFile::exists(b + "/dup.txt"),
          "conflict rename keeps both");
    QVector<UndoOp> undo3;
    QHash<QString, int> decReplace{{a + "/dup.txt", ConflictReplace}};
    auto r9 = transferPaths({a + "/dup.txt"}, b, true, &undo3, false, &decReplace);
    QFile bf(b + "/dup.txt"); bf.open(QIODevice::ReadOnly);
    check(r9.first == 1 && bf.readAll() == "incoming" && !undo3.isEmpty() &&
          !undo3[0].trashed.isEmpty(), "conflict replace, original in trash");
    { undoStack().push_back(undo3); while (undoStack().size() > 50) undoStack().removeFirst(); }
    undoLastTransfer();
    QFile bf2(b + "/dup.txt"); bf2.open(QIODevice::ReadOnly);
    check(bf2.readAll() == "existing", "undo replace restores original");
    // Undo move-replace returns the incoming item to its source and
    // brings the replaced original back from Trash.
    write(a + "/mv.txt", "incoming");
    write(b + "/mv.txt", "existing");
    QHash<QString, int> decMv{{a + "/mv.txt", ConflictReplace}};
    QVector<UndoOp> undoMv;
    auto r9b = transferPaths({a + "/mv.txt"}, b, false, &undoMv, false, &decMv);
    { undoStack().push_back(undoMv); while (undoStack().size() > 50) undoStack().removeFirst(); }
    undoLastTransfer();
    QFile amv(a + "/mv.txt"), bmv(b + "/mv.txt");
    amv.open(QIODevice::ReadOnly); bmv.open(QIODevice::ReadOnly);
    check(r9b.first == 1 && amv.readAll() == "incoming" &&
          bmv.readAll() == "existing",
          "undo move-replace restores source and original destination");
    // Relative symlink target must stay raw, not be rewritten absolute.
    bool relLinkOk = ::symlink("one.txt",
                               QFile::encodeName(a + "/rel.txt").constData()) == 0;
    auto r10 = transferPaths({a + "/rel.txt"}, b, true, nullptr, false);
    check(relLinkOk && r10.first == 1 && readSymlinkRaw(b + "/rel.txt") == "one.txt",
          "relative symlink target preserved raw");
    // Replace decision must not trash anything when folder is moved into itself.
    QDir(a).mkpath("parent/child/parent");
    write(a + "/parent/keep.txt", "source");
    write(a + "/parent/child/parent/precious.txt", "precious");
    QHash<QString, int> decSelf{{a + "/parent", ConflictReplace}};
    QStringList ncSelf;
    auto r11 = transferPaths({a + "/parent"}, a + "/parent/child", false, nullptr,
                             false, &decSelf, &ncSelf);
    check(r11.first == 0 && QFile::exists(a + "/parent/child/parent/precious.txt") &&
          QFile::exists(a + "/parent/keep.txt") && ncSelf.isEmpty(),
          "folder into itself does not trash existing destination");
    // Failed copy must restore a replaced destination, not delete it.
    QDir(a).mkpath("faildir");
    QDir(b).mkpath("faildir");
    write(b + "/faildir/precious.txt", "keep");
    int sfd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    bool sockOk = false;
    if (sfd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        QByteArray sp = QFile::encodeName(a + "/faildir/sock");
        if (sp.size() < int(sizeof(addr.sun_path))) {
            memcpy(addr.sun_path, sp.constData(), size_t(sp.size() + 1));
            sockOk = ::bind(sfd, reinterpret_cast<sockaddr *>(&addr),
                           sizeof(addr)) == 0;
        }
    }
    QVector<UndoOp> undoFail;
    QHash<QString, int> decFail{{a + "/faildir", ConflictReplace}};
    QStringList ncFail;
    auto r12 = transferPaths({a + "/faildir"}, b, true, &undoFail, false,
                             &decFail, &ncFail);
    check(sockOk && r12.first == 0 && QFile::exists(b + "/faildir/precious.txt") &&
          QFile::exists(a + "/faildir/sock") && undoFail.isEmpty(),
          "failed copy restores replaced destination");
    if (sfd >= 0) ::close(sfd);
    // mtime and permission bits survive the copy path.
    write(a + "/mtime.txt", "mt");
    struct timespec ts[2];
    ts[0].tv_sec = 1234567890; ts[0].tv_nsec = 0;
    ts[1].tv_sec = 1234567890; ts[1].tv_nsec = 0;
    ::utimensat(AT_FDCWD, QFile::encodeName(a + "/mtime.txt").constData(), ts, 0);
    ::chmod(QFile::encodeName(a + "/mtime.txt").constData(), 0640);
    auto r13 = transferPaths({a + "/mtime.txt"}, b, true);
    struct stat stM{};
    ::stat(QFile::encodeName(b + "/mtime.txt").constData(), &stM);
    check(r13.first == 1 && QFileInfo(b + "/mtime.txt").lastModified().toSecsSinceEpoch()
                                    == 1234567890 &&
          (stM.st_mode & 0777) == 0640,
          "copy preserves mtime and permissions");
    // FIFO copy must not block reading a pipe as a regular file.
    bool fifoOk = ::mkfifo(QFile::encodeName(a + "/pipe").constData(), 0644) == 0;
    auto r14 = transferPaths({a + "/pipe"}, b, true);
    struct stat stF{};
    check(fifoOk && r14.first == 1 &&
          ::lstat(QFile::encodeName(b + "/pipe").constData(), &stF) == 0 &&
          S_ISFIFO(stF.st_mode),
          "FIFO copied without hanging");
    // Undo of rename-conflict puts the file back under its original name.
    write(a + "/ren.txt", "new");
    write(b + "/ren.txt", "old");
    QHash<QString, int> decRen{{a + "/ren.txt", ConflictRename}};
    QVector<UndoOp> undoRen;
    auto r15 = transferPaths({a + "/ren.txt"}, b, false, &undoRen, false, &decRen);
    bool renMoved = r15.first == 1 && !QFile::exists(a + "/ren.txt") &&
                    QFile::exists(b + "/ren (2).txt");
    { undoStack().push_back(undoRen); while (undoStack().size() > 50) undoStack().removeFirst(); }
    undoLastTransfer();
    check(renMoved && QFile::exists(a + "/ren.txt") &&
          !QFile::exists(b + "/ren (2).txt") && QFile::exists(b + "/ren.txt"),
          "undo rename-conflict restores original filename");
    check(QDir(b).entryList({".photon-partial-*"}, QDir::Hidden).isEmpty(),
          "no partials left after failure tests");
    // PreviewPack append offsets stay valid across reopen.
    QString c = tmp.path() + "/c";
    QDir().mkpath(c);
    {
        PreviewPack p; p.load(c);
        p.append("a.bin", 100, 5, QByteArray("hello"));
        p.append("b.bin", 200, 6, QByteArray("world!"));
        check(p.stamp == QFileInfo(c + "/" + kPackName).size(),
              "pack stamp tracks file size");
    }
    {
        PreviewPack p; p.load(c);
        check(p.readRaw("a.bin", 100, 5) == "hello" &&
              p.readRaw("b.bin", 200, 6) == "world!",
              "pack append offsets round-trip");
    }
    // Index respects hidden setting and produces root-relative paths.
    write(a + "/.secret", "hidden");
    auto idxVisible = buildIndex(a, false);
    auto idxHidden = buildIndex(a, true);
    auto hasRel = [](const QVector<IndexEntry> &idx, const QString &rel) {
        for (const auto &e : idx) if (e.rel == rel) return true;
        return false;
    };
    check(hasRel(idxVisible, "one.txt") && !hasRel(idxVisible, ".secret") &&
          hasRel(idxHidden, ".secret"),
          "index respects hidden setting");
    // Raw-walk parity: broken symlinks/fifos excluded, dir symlinks
    // listed not descended, packs excluded, unicode lowercased.
    {
        QString e = tmp.path() + "/edge";
        QDir().mkpath(e + "/sub");
        write(e + "/sub/inner.txt", "i");
        write(e + "/UPPER.JPG", "x");
        write(e + "/.photon.pack", "p");
        write(QString::fromUtf8(e.toUtf8() + "/\xc3\x84\xc3\x96.TXT"), "u");
        bool linksOk =
            ::symlink("sub", QFile::encodeName(e + "/link-dir").constData()) == 0 &&
            ::symlink("missing", QFile::encodeName(e + "/link-broken.jpg").constData()) == 0;
        ::mkfifo(QFile::encodeName(e + "/pipe").constData(), 0644);
        int badFd = ::open((QFile::encodeName(e) + "/bad-\xff.txt").constData(),
                           O_CREAT | O_WRONLY, 0644);
        if (badFd >= 0) ::close(badFd);
        auto idx = buildIndex(e, true);
        auto find = [&](const QString &rel) -> const IndexEntry * {
            for (const auto &en : idx) if (en.rel == rel) return &en;
            return nullptr;
        };
        const IndexEntry *linkDir = find("link-dir");
        const IndexEntry *upper = find("UPPER.JPG");
        bool anyBad = false;
        for (const auto &en : idx) if (en.rel.startsWith("bad-")) anyBad = true;
        check(linksOk && find("sub/inner.txt") && linkDir && linkDir->isDir &&
              !find("link-dir/inner.txt") && !find("link-broken.jpg") &&
              !find("pipe") && !find(".photon.pack") && !anyBad &&
              upper && upper->nameLower == "upper.jpg" &&
              upper->kind == Kind::Image && upper->size == 1,
              "index raw walk edge parity");
    }
    std::atomic<bool> cancelIndex{true};
    check(buildIndex(a, true, nullptr, &cancelIndex).isEmpty(),
          "index build responds to cancellation");
    // Cancellation set after traversal starts, not only before it.
    {
        QString scan = tmp.path() + "/scan";
        const int scanDirs = 300;
        for (int i = 0; i < scanDirs; ++i) {
            QString d = scan + "/d" + QString::number(i);
            QDir().mkpath(d);
            write(d + "/f.txt", "x");
        }
        std::atomic<int> scanProgress{0};
        std::atomic<bool> scanCancel{false};
        std::thread canceller([&] {
            while (scanProgress.load() < 1) std::this_thread::yield();
            scanCancel.store(true);
        });
        auto canceled = buildIndex(scan, false, &scanProgress, &scanCancel);
        canceller.join();
        check(canceled.isEmpty() && scanProgress.load() < scanDirs * 2,
              "index build cancels during traversal");
    }
    // PreviewPack self-appends must not look like external writes.
    {
        PreviewPack p; p.load(c);
        p.append("c.bin", 300, 4, QByteArray("cccc"));
        bool quiet = !p.fileChanged();
        PreviewPack other; other.load(c);
        other.append("d.bin", 301, 4, QByteArray("dddd"));
        check(quiet && p.fileChanged(), "pack fileChanged detects external writes only");
    }
    // Compaction keeps only latest records, preserves mode, and is atomic.
    // a.bin/b.bin exist with matching mtime+size; c.bin/d.bin records
    // are orphans (no such files) and must be pruned, not kept forever.
    {
        QString pack = c + "/" + kPackName;
        write(c + "/a.bin", "12345");
        write(c + "/b.bin", "123456");
        for (auto [name, mt] : {qMakePair("a.bin", 111), qMakePair("b.bin", 200)}) {
            struct timespec ts[2];
            ts[0].tv_sec = mt; ts[0].tv_nsec = 0;
            ts[1].tv_sec = mt; ts[1].tv_nsec = 0;
            ::utimensat(AT_FDCWD, QFile::encodeName(c + "/" + name).constData(), ts, 0);
        }
        PreviewPack p; p.load(c);
        p.append("a.bin", 111, 5, QByteArray("fresh"));
        ::chmod(QFile::encodeName(pack).constData(), 0600);
        qint64 beforeCompact = QFileInfo(pack).size();
        auto compacted = compactPackFile(pack);
        PreviewPack after; after.load(c);
        struct stat pst{};
        bool modeKept = ::stat(QFile::encodeName(pack).constData(), &pst) == 0 &&
                        (pst.st_mode & 0777) == 0600;
        check(compacted.first && QFileInfo(pack).size() < beforeCompact &&
              after.readRaw("a.bin", 111, 5) == "fresh" &&
              after.readRaw("b.bin", 200, 6) == "world!" && modeKept &&
              after.readRaw("c.bin", 300, 4).isEmpty() &&
              after.readRaw("d.bin", 301, 4).isEmpty(),
              "pack compaction keeps latest, prunes orphans, shrinks, preserves mode");
        // Second run: mostly live, auto mode must not rewrite.
        qint64 trimSize = QFileInfo(pack).size();
        auto again = compactPackFile(pack, true);
        check(again.first && QFileInfo(pack).size() == trimSize,
              "auto-compaction skips a mostly-live pack");
    }
    // Single-pass pack index: every prefix, aliases, legacy rules.
    {
        QString pd = tmp.path() + "/packtypes";
        QDir().mkpath(pd);
        auto writePack = [](const QString &path,
                            const QVector<QPair<QByteArray, QByteArray>> &recs) {
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly)) return false;
            f.write("PHOTONPK1\n", 10);
            for (const auto &r : recs)
                f.write(PreviewPack::makeRecord(r.first, 100, 5, r.second));
            return true;
        };
        // Legacy: thumbs + OCR fall back; legacy clip pack must NOT.
        writePack(pd + "/.previews.pack", {{"old.jpg", "legacy-thumb"},
                                           {"both.jpg", "legacy-both"}});
        writePack(pd + "/.ocr.pack", {{"old.jpg", "legacy-ocr"}});
        writePack(pd + "/.embeddings-clip.pack", {{"old.jpg", "stale-clip"}});
        writePack(pd + "/" + kPackName, {
            {"thumb:both.jpg", "unified-both"},     // unified wins
            {"thumb:a:b.jpg", "colon-name"},        // colon in filename
            {"clip2:x.jpg", "clip-alias-old"},
            {"clip-s2:x.jpg", "clip-current"},      // later wins over alias
            {"clip2:y.jpg", "clip-alias-only"},
            {"dino2:x.jpg", "dino-alias"},
            {"ocr:x.jpg", "ocr-text"},
            {"face:x.jpg", "[]"},
            {"meta:x.jpg", "{}"},
            {"thumb:dup.jpg", "first"},
            {"thumb:dup.jpg", "second"},            // last record wins
        });
        PreviewPack thumb, clip, dino, ocr, face;
        thumb.load(pd); clip.load(pd, ".embeddings-clip.pack");
        dino.load(pd, ".embeddings-dino.pack"); ocr.load(pd, ".ocr.pack");
        face.load(pd, ".face.pack");
        check(thumb.readRaw("old.jpg", 100, 5) == "legacy-thumb" &&
              thumb.readRaw("both.jpg", 100, 5) == "unified-both" &&
              thumb.readRaw("a:b.jpg", 100, 5) == "colon-name" &&
              thumb.readRaw("dup.jpg", 100, 5) == "second" &&
              clip.readRaw("x.jpg", 100, 5) == "clip-current" &&
              clip.readRaw("y.jpg", 100, 5) == "clip-alias-only" &&
              clip.readRaw("old.jpg", 100, 5).isEmpty() &&
              dino.readRaw("x.jpg", 100, 5) == "dino-alias" &&
              ocr.readRaw("old.jpg", 100, 5) == "legacy-ocr" &&
              ocr.readRaw("x.jpg", 100, 5) == "ocr-text" &&
              face.readRaw("x.jpg", 100, 5) == "[]",
              "pack single-pass index: prefixes, aliases, legacy rules");
    }
    // Hash cache: legacy migration, OCR/face stripping, meta lookup,
    // append-log reload.
    {
        QString hc = tmp.path() + "/hashcache";
        QDir().mkpath(hc);
        qputenv("PHOTON_HASH_CACHE_DIR", hc.toUtf8());
        hashCacheResetForTest();
        {
            QFile f(hc + "/hash-cache.json");
            f.open(QIODevice::WriteOnly);
            f.write(R"({"legacysha":{"dino":"AA==","clip":"BB==","ocr":"secret text","faces":[[1,2]]}})");
        }
        QJsonObject legacy = hashCacheLookup("legacysha");
        bool stripped = legacy["dino"].toString() == "AA==" &&
                        !legacy.contains("ocr") && !legacy.contains("faces");
        write(a + "/hc.bin", "cache-me");
        const QString meta = hashCacheMetaKey(a + "/hc.bin");
        QJsonObject rec; rec["dino"] = "CC=="; rec["ocr"] = "nope";
        hashCacheStore("newsha", rec, meta);
        bool metaHit = hashCacheLookupMeta(meta)["dino"].toString() == "CC==";
        hashCacheResetForTest(); // reload from append log + legacy
        bool reloaded = hashCacheLookupMeta(meta)["dino"].toString() == "CC==" &&
                        hashCacheLookup("legacysha")["clip"].toString() == "BB==" &&
                        !hashCacheLookup("newsha").contains("ocr");
        check(stripped && metaHit && reloaded && !meta.isEmpty(),
              "hash cache migrates, strips OCR/face, meta lookup, log reload");
        // Merge: storing one model must not erase the other, and an
        // empty value must not overwrite a good vector.
        {
            QJsonObject onlyClip; onlyClip["clip"] = "DD==";
            onlyClip["clipVariant"] = "s2";
            hashCacheStore("newsha", onlyClip, meta);
            QJsonObject emptyDino; emptyDino["dino"] = "";
            hashCacheStore("newsha", emptyDino, meta);
            QJsonObject merged = hashCacheLookup("newsha");
            check(merged["dino"].toString() == "CC==" &&
                  merged["clip"].toString() == "DD==" &&
                  merged["clipVariant"].toString() == "s2",
                  "hash cache merge keeps both models, empty never overwrites");
        }
        qunsetenv("PHOTON_HASH_CACHE_DIR");
        hashCacheResetForTest();
    }
    // Embedding bytes: truncated headers read empty; int8 round-trips.
    {
        check(embFromBytesFwd(QByteArray("I1\0\0\200?", 6)).isEmpty() &&
              embFromBytesFwd(QByteArray("H1", 2)).isEmpty() &&
              embToBytesFwd(QVector<float>{}).isEmpty(),
              "truncated/empty embedding bytes read as empty, not garbage");
        QVector<float> v(512);
        for (int i = 0; i < v.size(); ++i) v[i] = float(i % 17 - 8) / 64.0f;
        QVector<float> back = embFromBytesFwd(embToBytesFwd(v));
        double maxErr = 0;
        for (int i = 0; i < v.size() && i < back.size(); ++i)
            maxErr = qMax(maxErr, double(qAbs(v[i] - back[i])));
        check(back.size() == 512 && maxErr < 0.002,
              "int8 embedding round-trip within tolerance");
    }
    // Compaction transcodes legacy fp32 embeddings + JSON faces to
    // int8/binary and prunes meta records, so old packs actually shrink.
    {
        QString td = tmp.path() + "/transcode";
        QDir().mkpath(td);
        write(td + "/x.jpg", "12345");
        struct timespec ts[2];
        ts[0].tv_sec = ts[1].tv_sec = 100; ts[0].tv_nsec = ts[1].tv_nsec = 0;
        ::utimensat(AT_FDCWD, QFile::encodeName(td + "/x.jpg").constData(), ts, 0);
        QVector<float> v(512, 0.01f);
        QByteArray fp32(reinterpret_cast<const char *>(v.constData()),
                        v.size() * sizeof(float));
        QJsonArray faceArr;
        QJsonArray one;
        for (int i = 0; i < 128; ++i) one.push_back(0.01);
        faceArr.push_back(one);
        QFile pf(td + "/" + kPackName);
        pf.open(QIODevice::WriteOnly);
        pf.write("PHOTONPK1\n", 10);
        pf.write(PreviewPack::makeRecord("clip-s2:x.jpg", 100, 5, fp32));
        pf.write(PreviewPack::makeRecord(
            "face:x.jpg", 100, 5,
            QJsonDocument(faceArr).toJson(QJsonDocument::Compact)));
        pf.write(PreviewPack::makeRecord("meta:x.jpg", 100, 5, "{}"));
        pf.close();
        qint64 beforeT = QFileInfo(td + "/" + kPackName).size();
        auto tc = compactPackFile(td + "/" + kPackName);
        PreviewPack clipP, faceP, metaP;
        clipP.load(td, ".embeddings-clip.pack");
        faceP.load(td, ".face.pack");
        metaP.load(td, ".meta.pack");
        QByteArray clipRaw = clipP.readRaw("x.jpg", 100, 5);
        QByteArray faceRaw = faceP.readRaw("x.jpg", 100, 5);
        check(tc.first && QFileInfo(td + "/" + kPackName).size() < beforeT / 2 &&
              clipRaw.startsWith("I1") && clipRaw.size() == 6 + 512 &&
              embFromBytesFwd(clipRaw).size() == 512 &&
              faceRaw.startsWith("F1") &&
              metaP.readRaw("x.jpg", 100, 5).isEmpty(),
              "compaction transcodes fp32/JSON records, prunes meta, shrinks");
    }
    // Duplicate grouping: exact at small n, LSH+verify at large n,
    // same groups on well-separated synthetic clusters.
    {
        auto makeEntries = [](int clusters, int perCluster, int singles) {
            QVector<Entry> es;
            quint64 state = 12345;
            auto rnd = [&] {
                state = state * 6364136223846793005ull + 1442695040888963407ull;
                return float((state >> 33) % 2000000) / 1000000.0f - 1.0f;
            };
            auto norm = [](QVector<float> v) {
                double n = 0; for (float x : v) n += double(x) * x;
                n = std::sqrt(n);
                for (float &x : v) x = float(x / n);
                return v;
            };
            for (int c = 0; c < clusters; ++c) {
                QVector<float> centre(768);
                for (float &x : centre) x = rnd();
                centre = norm(centre);
                for (int k = 0; k < perCluster; ++k) {
                    Entry e;
                    e.path = QString("/dup/c%1_%2.jpg").arg(c).arg(k);
                    QVector<float> v = centre;
                    for (float &x : v) x += rnd() * 0.01f; // cos ~0.98 pairwise
                    e.dinoEmb = norm(v);
                    es.push_back(e);
                }
            }
            for (int i = 0; i < singles; ++i) {
                Entry e;
                e.path = QString("/dup/s%1.jpg").arg(i);
                QVector<float> v(768);
                for (float &x : v) x = rnd();
                e.dinoEmb = norm(v);
                es.push_back(e);
            }
            return es;
        };
        auto small = findDuplicateGroups(makeEntries(3, 4, 20));
        QSet<int> smallGroups;
        for (int g : small) smallGroups.insert(g);
        auto large = findDuplicateGroups(makeEntries(50, 10, 3000));
        QSet<int> largeGroups;
        for (int g : large) largeGroups.insert(g);
        check(small.size() == 12 && smallGroups.size() == 3 &&
              large.size() == 500 && largeGroups.size() == 50,
              "duplicate grouping exact small-n and LSH large-n agree");
    }
    // Cross-process flock: loads share, appends exclude, loads wait on EX.
    {
        QString lockDir = tmp.path() + "/pack-lock";
        QDir().mkpath(lockDir);
        auto startHolder = [&](const QString &mode, QProcess &proc) {
            proc.start(QCoreApplication::applicationFilePath(),
                       QStringList{"--test-pack-lock-child", lockDir, mode});
            if (!proc.waitForStarted(2000)) return false;
            QByteArray out;
            QElapsedTimer t; t.start();
            while (!out.contains("LOCKED") && t.elapsed() < 3000) {
                if (proc.waitForReadyRead(200)) out += proc.readAllStandardOutput();
                if (proc.state() == QProcess::NotRunning) break;
            }
            return out.contains("LOCKED");
        };
        auto releaseHolder = [](QProcess &proc) {
            if (proc.state() == QProcess::NotRunning) return;
            proc.write("\n");
            proc.closeWriteChannel();
            proc.waitForFinished(2000);
        };
        auto waitFuture = [](auto &future, int ms) {
            QElapsedTimer t; t.start();
            while (!future.isFinished() && t.elapsed() < ms) QThread::msleep(10);
            return future.isFinished();
        };
        QProcess sharedHolder;
        bool sharedReady = startHolder("shared", sharedHolder);
        auto loadFuture = QtConcurrent::run([lockDir] {
            PreviewPack p; p.load(lockDir); return p.loaded;
        });
        bool loadWhileShared = waitFuture(loadFuture, 2000) &&
                               loadFuture.result();
        auto appendFuture = QtConcurrent::run([lockDir] {
            PreviewPack p; p.load(lockDir);
            p.append("lock.bin", 7, 4, QByteArray("lock"));
            return p.readRaw("lock.bin", 7, 4) == "lock";
        });
        QThread::msleep(150);
        bool appendBlocked = !appendFuture.isFinished();
        releaseHolder(sharedHolder);
        bool appendDone = waitFuture(appendFuture, 2000) &&
                          appendFuture.result();
        check(sharedReady && loadWhileShared && appendBlocked && appendDone,
              "pack load shares lock; append waits for exclusive");
        QProcess exclusiveHolder;
        bool exclusiveReady = startHolder("exclusive", exclusiveHolder);
        auto blockedLoad = QtConcurrent::run([lockDir] {
            PreviewPack p; p.load(lockDir); return p.loaded;
        });
        QThread::msleep(150);
        bool loadBlocked = !blockedLoad.isFinished();
        releaseHolder(exclusiveHolder);
        bool loadDone = waitFuture(blockedLoad, 2000) &&
                        blockedLoad.result();
        check(exclusiveReady && loadBlocked && loadDone,
              "pack load waits behind exclusive cross-process lock");
    }
    // Concurrent pinboard additions must not lose either update.
    {
        qputenv("PHOTON_PINBOARD_DIR", (tmp.path() + "/pins").toUtf8());
        write(a + "/pin1.txt", "p1");
        write(a + "/pin2.txt", "p2");
        auto f1 = QtConcurrent::run([a] { return pinboardAdd(a + "/pin1.txt"); });
        auto f2 = QtConcurrent::run([a] { return pinboardAdd(a + "/pin2.txt"); });
        bool bothAdded = f1.result().startsWith("Pinned") &&
                         f2.result().startsWith("Pinned");
        QJsonArray items = loadPinboard();
        bool bothStored = items.size() == 2;
        pinboardMoved(a + "/pin1.txt", a + "/pin1-moved.txt");
        QJsonArray moved = loadPinboard();
        bool movedOk = moved.size() == 2;
        bool hasOld = false, hasNew = false;
        for (const QJsonValue &v : moved) {
            QString p = v.toObject()["path"].toString();
            if (p == QDir::cleanPath(a + "/pin1.txt")) hasOld = true;
            if (p == QDir::cleanPath(a + "/pin1-moved.txt")) hasNew = true;
        }
        check(bothAdded && bothStored && movedOk && !hasOld && hasNew,
              "pinboard concurrent add and move preserve both entries");
    }
    // 000-mode nested dirs must be collected for mode restoration.
    {
        QString modeRoot = tmp.path() + "/modes";
        QString outer = modeRoot + "/outer";
        QString inner = outer + "/inner";
        QDir().mkpath(inner);
        write(inner + "/f.txt", "x");
        ::chmod(QFile::encodeName(inner).constData(), 0000);
        ::chmod(QFile::encodeName(outer).constData(), 0000);
        ::chmod(QFile::encodeName(modeRoot).constData(), 0000);
        QVector<QPair<QString, mode_t>> modes;
        collectDirModes(modeRoot, modes);
        QHash<QString, mode_t> saved;
        for (const auto &m : modes) saved.insert(m.first, m.second);
        bool collected = modes.size() == 3 && saved.contains(modeRoot) &&
                         saved.contains(outer) && saved.contains(inner) &&
                         saved.value(modeRoot) == 0 && saved.value(outer) == 0 &&
                         saved.value(inner) == 0;
        restoreDirModes(modes);
        auto modeOf = [](const QString &p) {
            struct stat st{};
            return ::lstat(QFile::encodeName(p).constData(), &st) == 0
                       ? int(st.st_mode & 0777) : -1;
        };
        bool restored = modeOf(modeRoot) == 0;
        ::chmod(QFile::encodeName(modeRoot).constData(), 0700);
        restored = restored && modeOf(outer) == 0;
        ::chmod(QFile::encodeName(outer).constData(), 0700);
        restored = restored && modeOf(inner) == 0;
        bool removed = removePathWithPerms(modeRoot) &&
                       !QFileInfo::exists(modeRoot);
        check(collected && restored && removed,
              "000-mode nested dirs collected, restored, and removable");
    }
    // Read-only source trees must move cross-device without losing entries.
    {
        QDir().mkpath(a + "/ro/sub");
        write(a + "/ro/sub/data.txt", "readonly");
        ::chmod(QFile::encodeName(a + "/ro/sub/data.txt").constData(), 0444);
        ::chmod(QFile::encodeName(a + "/ro/sub").constData(), 0500);
        ::chmod(QFile::encodeName(a + "/ro").constData(), 0550);
        auto rro = transferPaths({a + "/ro"}, b, false, nullptr, true);
        struct stat sro{}, ssub{}, sdata{};
        bool modes = ::stat(QFile::encodeName(b + "/ro").constData(), &sro) == 0 &&
                     ::stat(QFile::encodeName(b + "/ro/sub").constData(), &ssub) == 0 &&
                     ::stat(QFile::encodeName(b + "/ro/sub/data.txt").constData(), &sdata) == 0 &&
                     (sro.st_mode & 0777) == 0550 && (ssub.st_mode & 0777) == 0500 &&
                     (sdata.st_mode & 0777) == 0444;
        check(rro.first == 1 && !QFileInfo::exists(a + "/ro") &&
              QFileInfo::exists(b + "/ro/sub/data.txt") && modes,
              "read-only source moved cross-device with modes preserved");
        ::chmod(QFile::encodeName(b + "/ro").constData(), 0755);
        ::chmod(QFile::encodeName(b + "/ro/sub").constData(), 0755);
        ::chmod(QFile::encodeName(b + "/ro/sub/data.txt").constData(), 0644);
    }
    // Real rename EXDEV fallback when /dev/shm is a separate filesystem.
    {
        struct stat stTmp{}, stShm{};
        bool crossDev = ::stat(QFile::encodeName(tmp.path()).constData(), &stTmp) == 0 &&
                        ::stat("/dev/shm", &stShm) == 0 &&
                        stTmp.st_dev != stShm.st_dev;
        if (crossDev) {
            QTemporaryDir shmTmp("/dev/shm/photon-exdev-XXXXXX");
            if (shmTmp.isValid()) {
                QString src = tmp.path() + "/exdev";
                QDir().mkpath(src + "/dir");
                write(src + "/dir/file.txt", "cross-device");
                auto rex = transferPaths({src}, shmTmp.path(), false);
                QFile moved(shmTmp.path() + "/exdev/dir/file.txt");
                bool movedOk = moved.open(QIODevice::ReadOnly) &&
                               moved.readAll() == "cross-device";
                check(rex.first == 1 && !QFileInfo::exists(src) && movedOk,
                      "real cross-device move via rename EXDEV fallback");
            }
        }
    }
    // Symlink timestamps come from lstat(source), not the target.
    {
        write(a + "/ts-target.txt", "target");
        QFile::link(a + "/ts-target.txt", a + "/ts-link");
        struct timespec tsl[2] = {{1000000000, 0}, {1100000000, 0}};
        ::utimensat(AT_FDCWD, QFile::encodeName(a + "/ts-link").constData(), tsl,
                    AT_SYMLINK_NOFOLLOW);
        auto rts = transferPaths({a + "/ts-link"}, b, true);
        struct stat ss{}, sd{};
        bool tsok = ::lstat(QFile::encodeName(a + "/ts-link").constData(), &ss) == 0 &&
                    ::lstat(QFile::encodeName(b + "/ts-link").constData(), &sd) == 0 &&
                    S_ISLNK(sd.st_mode) &&
                    sd.st_atim.tv_sec == 1000000000 && sd.st_mtim.tv_sec == 1100000000 &&
                    sd.st_mtim.tv_sec == ss.st_mtim.tv_sec;
        check(rts.first == 1 && tsok, "symlink copy preserves lstat timestamps");
    }
    // Offscreen GUI conflict dialog: auto-skip, bulk choose, accept.
    {
        write(a + "/cd-same.txt", "same-content");
        write(b + "/cd-same.txt", "same-content");
        write(a + "/cd-diff.txt", "AAAA");
        write(b + "/cd-diff.txt", "BBBB");
        ConflictDialog dlg({a + "/cd-same.txt", a + "/cd-diff.txt"}, b, true);
        auto combos = dlg.findChildren<QComboBox *>();
        bool autoSkipped = false;
        QElapsedTimer t; t.start();
        while (t.elapsed() < 3000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            int infoReady = 0;
            for (QLabel *l : dlg.findChildren<QLabel *>())
                if (l->text().contains("incoming:")) ++infoReady;
            if (combos.size() == 2 && infoReady == 2 &&
                combos[0]->currentIndex() == ConflictReplace) {
                autoSkipped = true;
                break;
            }
            QThread::msleep(10);
        }
        bool diffDefaultOk = combos.size() == 2 &&
                             combos[1]->currentIndex() == ConflictRename;
        QPushButton *replaceAll = nullptr;
        for (QPushButton *btn : dlg.findChildren<QPushButton *>())
            if (btn->text() == "Replace all") replaceAll = btn;
        if (replaceAll) replaceAll->click();
        auto decisions = dlg.decisions();
        bool bulkOk = replaceAll && combos.size() == 2 &&
                      combos[0]->currentIndex() == ConflictReplace &&
                      combos[1]->currentIndex() == ConflictReplace &&
                      decisions.value(a + "/cd-same.txt") == ConflictReplace &&
                      decisions.value(a + "/cd-diff.txt") == ConflictReplace;
        QPushButton *acceptBtn = nullptr;
        for (QPushButton *btn : dlg.findChildren<QPushButton *>())
            if (btn->text() == "Copy with these choices") acceptBtn = btn;
        if (acceptBtn) acceptBtn->click();
        bool accepted = acceptBtn && dlg.result() == QDialog::Accepted;
        check(autoSkipped && diffDefaultOk && bulkOk && accepted,
              "conflict dialog auto-replaces identical and bulk choices apply");
    }
    // GUI navigation regressions: a folder must never open empty
    // when it has contents.
    {
        auto pumpUntil = [](auto pred, int ms) {
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                if (pred()) return true;
                QThread::msleep(5);
            }
            return pred();
        };
        QString gui = tmp.path() + "/gui";
        QDir().mkpath(gui + "/sub");
        write(gui + "/sub/one.txt", "1");
        write(gui + "/sub/two.txt", "2");
        // Launching with a non-home folder argument opens that folder.
        {
            MainWindow win(gui + "/sub");
            win.show();
            bool opened = pumpUntil([&] {
                for (FileView *v : win.findChildren<FileView *>())
                    if (v->dir() == gui + "/sub" && v->entryCount() == 2)
                        return true;
                return false;
            }, 5000);
            check(opened, "non-home startDir opens a tab with its contents");
        }
        // A filter still scoring when the user navigates must not
        // land its (empty) result over the new folder.
        {
            FileView v;
            v.resize(900, 600);
            v.show();
            // Slow the target listing (big pack parse) so it lands
            // between the two stale filter runs.
            {
                QFile pf(gui + "/sub/.photon.pack");
                pf.open(QIODevice::WriteOnly);
                pf.write("PHOTONPK1\n");
                QDataStream out(&pf);
                out.setByteOrder(QDataStream::LittleEndian);
                for (int i = 0; i < 50000; ++i) {
                    QByteArray name = QString("thumb:x%1.jpg").arg(i).toUtf8();
                    out << quint32(name.size());
                    out.writeRawData(name.constData(), name.size());
                    out << qint64(1) << qint64(1) << quint32(1);
                    pf.write("x");
                }
            }
            QVector<Entry> fake;
            fake.reserve(20000);
            QPixmap thumb(96, 96);
            thumb.fill(Qt::blue);
            for (int i = 0; i < 20000; ++i) {
                Entry e;
                e.name = QString("file%1.jpg").arg(i);
                e.path = tmp.path() + "/" + e.name;
                e.kind = Kind::Image;
                e.thumb = thumb;
                e.dinoEmb = {1.0f, 0.0f};
                e.clipEmb = {1.0f, 0.0f};
                fake.push_back(e);
            }
            v.setVirtualEntries(fake, "test");
            // tag: forces per-entry colour histogram work on the
            // filter worker, so it is still running at navigate.
            v.setFilter("tag:red");
            v.navigate(gui + "/sub");
            bool landed = pumpUntil([&] {
                return v.dir() == gui + "/sub" && v.entryCount() == 2;
            }, 5000);
            // Give any stale filter worker time to (wrongly) land.
            pumpUntil([] { return false; }, 700);
            check(landed && v.entryCount() == 2,
                  "stale filter result does not empty the new folder");
        }
        // A dotfile-only folder announces its hidden files
        // instead of looking totally empty.
        {
            QDir().mkpath(gui + "/dotonly");
            write(gui + "/dotonly/.secret", "s");
            auto *vp = new FileView;
            ChildPane leaf(vp);
            FileView &v = *vp;
            leaf.resize(900, 600);
            leaf.show();
            v.navigate(gui + "/dotonly");
            bool announced = pumpUntil([&] {
                return v.dir() == gui + "/dotonly" &&
                       v.hiddenDotCount() == 1;
            }, 5000);
            check(announced && v.entryCount() == 0,
                  "dotfile-only folder announces hidden files");
            // Hidden pill click reveals them (persisted override).
            leaf.refreshPills();
            bool pillOk = leaf.hiddenPill->isVisible() &&
                          leaf.folderPill->isVisible();
            QMouseEvent pillRel(QEvent::MouseButtonRelease,
                                QPointF(5, 5), QPointF(5, 5),
                                Qt::LeftButton, Qt::NoButton,
                                Qt::NoModifier);
            QCoreApplication::sendEvent(leaf.hiddenPill, &pillRel);
            check(pillOk &&
                  pumpUntil([&] { return v.entryCount() == 1; }, 5000),
                  "hidden pill click reveals hidden files");
        }
    }
    // mpv hover crash 2026-12-24: 2064x1088 + 720x1280 hwdec
    // failures, then mp_image_crop assert. Render target must be
    // even/capped, hw gate must reject both sizes, dimensions must
    // not carry across loads.
    {
        bool geom = true;
        for (QSize w : {QSize(2064, 1088), QSize(720, 1280),
                        QSize(627, 418), QSize(1, 1), QSize(333, 999)})
            for (int rot = 0; rot < 4; ++rot) {
                QSize s = MpvWidget::renderSizeFor(w, rot);
                geom &= s.width() % 2 == 0 && s.height() % 2 == 0 &&
                        s.width() >= 2 && s.height() >= 2 &&
                        qMax(s.width(), s.height()) <= 1280;
            }
        geom &= MpvWidget::renderSizeFor(QSize(720, 1280), 1) ==
                MpvWidget::renderSizeFor(QSize(1280, 720), 0);
        bool gate = !MpvWidget::hwSizeOk(2064, 1088) &&
                   !MpvWidget::hwSizeOk(720, 1280) &&
                    MpvWidget::hwSizeOk(1920, 1080) &&
                    !MpvWidget::hwSizeOk(32, 32);
        MpvWidget mpv;
        mpv.playFile(tmp.path() + "/nope.mp4");
        bool reset = mpv.videoSize().isEmpty();
        check(geom && gate && reset,
              "mpv render geometry clamped, hw gate, dims reset");
    }
    // Preview bounds toggle: window rect vs full screen, alpha
    // backing in both modes.
    {
        QString img = tmp.path() + "/big.png";
        QImage big(2400, 1600, QImage::Format_ARGB32);
        big.fill(QColor(200, 40, 40, 128));
        big.save(img);
        QWidget host;
        host.resize(640, 480);
        host.move(60, 60);
        host.show();
        QCoreApplication::processEvents();
        QRect winRect(host.mapToGlobal(QPoint(0, 0)), host.size());
        QRect screenRect = QGuiApplication::primaryScreen()->geometry();
        HoverPreview pv;
        bool saved = g_previewWindowBounds;
        g_previewWindowBounds = true;
        pv.attachTo(&host);
        pv.setAnchor(winRect);
        pv.showImage(img, QPixmap(), winRect.center());
        QCoreApplication::processEvents();
        QRect inWin(host.mapToGlobal(pv.pos()), pv.size());
        bool winOk = pv.parentWidget() == &host &&
                     pv.previewBounds() == winRect &&
                     winRect.contains(inWin) && pv.alphaBacking();
        pv.closePreview();
        g_previewWindowBounds = false;
        pv.attachTo(&host);
        pv.setAnchor(winRect);
        pv.showImage(img, QPixmap(), winRect.center());
        QCoreApplication::processEvents();
        bool scrOk = !pv.parentWidget() &&
                     pv.previewBounds() == screenRect &&
                     screenRect.contains(pv.geometry()) &&
                     pv.width() > winRect.width() && pv.alphaBacking() &&
                     pv.testAttribute(Qt::WA_TranslucentBackground);
        printf("[preview-bounds] window %dx%d preview %dx%d | "
               "screen %dx%d preview %dx%d\n",
               winRect.width(), winRect.height(),
               inWin.width(), inWin.height(),
               screenRect.width(), screenRect.height(),
               pv.width(), pv.height());
        pv.closePreview();
        bool cleared = !pv.hasContent() && !pv.isVisible() &&
                       pv.updatesEnabled();
        // Bound again after unbound: must recover fully (the
        // reported "no previews at all" sequence), and a video
        // shows its poster, never the previous file's frame.
        g_previewWindowBounds = true;
        pv.attachTo(&host);
        pv.setAnchor(winRect);
        pv.showImage(img, QPixmap(), winRect.center());
        for (int i = 0; i < 200 && !pv.hasContent(); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            QThread::msleep(5);
        }
        bool rebound = pv.parentWidget() == &host && pv.isVisible() &&
                       pv.hasContent() && pv.updatesEnabled() &&
                       winRect.contains(QRect(host.mapToGlobal(pv.pos()),
                                              pv.size()));
        QPixmap poster(320, 180); poster.fill(Qt::green);
        bool savedInfo = g_previewInfo;
        g_previewInfo = true;
        pv.showVideo(tmp.path() + "/nope.mp4", winRect.center(), poster);
        // Dims unknown: placeholder area + properties at once,
        // never a guessed-aspect frame; error -> poster.
        bool hiddenAwaiting = pv.placeholderShown() && pv.isActive() &&
                              pv.infoShown() && !pv.hasContent();
        g_previewInfo = savedInfo;
        for (int i = 0; i < 500 && pv.placeholderShown(); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            QThread::msleep(5);
        }
        bool posterFirst = hiddenAwaiting && pv.isVisible() &&
                           !pv.placeholderShown() &&
                           pv.hasContent();
        pv.closePreview();
        cleared = cleared && rebound && posterFirst;
        // Alpha follow warp: striped bg, 50% blue image. Move by
        // one stripe; sampled blend must flip with the bg under
        // the box, not carry the old composite (blit warp).
        {
            QWidget phost;
            phost.resize(640, 480);
            QLabel stripes(&phost);
            QPixmap sp(640, 480);
            { QPainter pp(&sp);
              for (int x = 0; x < 640; x += 32)
                  pp.fillRect(x, 0, 32, 480,
                              (x / 32) % 2 ? Qt::black : Qt::white); }
            stripes.setPixmap(sp);
            stripes.setGeometry(0, 0, 640, 480);
            phost.show();
            QString small = tmp.path() + "/small-alpha.png";
            QImage sm(160, 120, QImage::Format_ARGB32);
            sm.fill(QColor(0, 0, 255, 128));
            sm.save(small);
            HoverPreview apv;
            g_previewWindowBounds = true;
            bool savedFill = g_previewFill;
            g_previewFill = false;
            apv.attachTo(&phost);
            QRect pwin(phost.mapToGlobal(QPoint(0, 0)), phost.size());
            apv.setAnchor(pwin);
            apv.showImage(small, QPixmap(), pwin.topLeft() + QPoint(40, 40));
            for (int i = 0; i < 200 && !apv.hasContent(); ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                QThread::msleep(5);
            }
            auto sample = [&] {
                QCoreApplication::processEvents();
                QImage shot = phost.grab().toImage();
                QPoint c = apv.geometry().center();
                return shot.pixelColor(c);
            };
            QColor before = sample();
            QPoint cur = pwin.topLeft() + QPoint(72, 40);
            apv.followCursor(cur); // +32px: opposite stripe
            QColor after = sample();
            // 50% blue over white ~(127,127,255), over black
            // ~(0,0,127): red channel must flip sides of 64.
            bool warpOk = apv.isVisible() &&
                ((before.red() > 64) != (after.red() > 64));
            QElapsedTimer pt; pt.start();
            for (int i = 0; i < 50; ++i) {
                apv.followCursor(pwin.topLeft() +
                                 QPoint(40 + (i % 2) * 32, 40));
                QCoreApplication::processEvents();
            }
            printf("[alpha-warp] follow+paint %.2f ms/move\n",
                   pt.elapsed() / 50.0);
            printf("[alpha-warp] before %d,%d,%d after %d,%d,%d\n",
                   before.red(), before.green(), before.blue(),
                   after.red(), after.green(), after.blue());
            check(warpOk, "alpha follow samples bg at current pos");
            apv.closePreview();
            g_previewFill = savedFill;
        }
        g_previewWindowBounds = saved;
        FileView va, vb;
        bool shared = va.previewPtr() && va.previewPtr() == vb.previewPtr();
        check(winOk && scrOk && cleared && shared,
              "preview bounds toggle window vs screen, alpha kept");
    }

    // Split session restore + preview owner transfer crossing panes.
    {
        QString d1 = tmp.path() + "/sess1", d2 = tmp.path() + "/sess2";
        QDir().mkpath(d1); QDir().mkpath(d2);
        QImage im(64, 64, QImage::Format_RGB32); im.fill(Qt::red);
        im.save(d1 + "/a.png"); im.save(d2 + "/b.png");
        QSettings &st = appSettings();
        auto oldL = st.value("session/left"), oldR = st.value("session/right");
        auto oldSizes = st.value("session/splitSizes");
        auto oldHeroes = st.value("session/heroes");
        auto oldParents = st.value("session/parents");
        st.remove("session/heroes");
        st.remove("session/parents");
        st.setValue("session/left", QStringList{d1});
        st.setValue("session/right", QStringList{d2});
        st.remove("session/splitSizes");
        st.sync();
        bool splitRestored = false, ratioRestored = false;
        {
            MainWindow win(QDir::homePath());
            win.show();
            QCoreApplication::processEvents();
            splitRestored = win.currentParent() &&
                win.currentParent()->visibleLeaves().size() == 2;
            for (QSplitter *sp : win.findChildren<QSplitter *>())
                if (sp->orientation() == Qt::Horizontal)
                    sp->setSizes({900, 300});
            QCoreApplication::processEvents();
            // closeEvent hides the window BEFORE saveSession:
            // isVisible() is then false for every child, so the
            // split must be judged by isHidden(), not isVisible().
            win.hide();
            win.saveSession();
            QSettings &st2 = appSettings();
            splitRestored = splitRestored &&
                !st2.value("session/parents").toList().isEmpty();
        }
        {
            MainWindow win(QDir::homePath());
            win.show();
            QCoreApplication::processEvents();
            for (QSplitter *sp : win.findChildren<QSplitter *>())
                if (sp->orientation() == Qt::Horizontal &&
                    sp->sizes().size() == 2 && sp->sizes()[1] > 0)
                    ratioRestored = sp->sizes()[0] > sp->sizes()[1] * 3 / 2;
            win.hide();
        }
        if (oldL.isValid()) st.setValue("session/left", oldL);
        else st.remove("session/left");
        if (oldR.isValid()) st.setValue("session/right", oldR);
        else st.remove("session/right");
        if (oldSizes.isValid()) st.setValue("session/splitSizes", oldSizes);
        else st.remove("session/splitSizes");
        if (oldHeroes.isValid()) st.setValue("session/heroes", oldHeroes);
        else st.remove("session/heroes");
        if (oldParents.isValid()) st.setValue("session/parents", oldParents);
        else st.remove("session/parents");
        st.sync();
        // Crossing: preview owned by A, mouseMove on B swaps to B.
        QWidget host; host.resize(1200, 600); host.show();
        FileView va(&host), vb(&host);
        va.setGeometry(0, 0, 600, 600); vb.setGeometry(600, 0, 600, 600);
        va.show(); vb.show();
        va.navigate(d1); vb.navigate(d2);
        for (int i = 0; i < 200 && (va.entryCount() < 1 || vb.entryCount() < 1); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            QThread::msleep(5);
        }
        bool crossed = false;
        if (va.hoverPath(d1 + "/a.png") && va.previewPtr()->isVisible() &&
            FileView::previewOwnerView() == &va) {
            QCursor::setPos(vb.mapToGlobal(QPoint(75, 60)));
            QMouseEvent mv(QEvent::MouseMove, QPointF(75, 60),
                           QPointF(vb.mapToGlobal(QPoint(75, 60))),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&vb, &mv);
            QCoreApplication::processEvents();
            crossed = FileView::previewOwnerView() == &vb &&
                      vb.previewPtr()->isVisible() &&
                      vb.previewPtr()->path() == d2 + "/b.png";
        }
        // Real crossing fires leaveEvent on the owner first:
        // it must not kill the preview before the other pane's
        // mouseMove can transfer it (953 test sent move only).
        bool leaveKept = false;
        if (va.hoverPath(d1 + "/a.png") &&
            FileView::previewOwnerView() == &va) {
            QCursor::setPos(vb.mapToGlobal(QPoint(75, 60)));
            QEvent leave(QEvent::Leave);
            QCoreApplication::sendEvent(&va, &leave);
            QCoreApplication::processEvents();
            leaveKept = va.previewPtr()->isVisible();
            QMouseEvent mv(QEvent::MouseMove, QPointF(75, 60),
                           QPointF(vb.mapToGlobal(QPoint(75, 60))),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&vb, &mv);
            QCoreApplication::processEvents();
            leaveKept = leaveKept &&
                FileView::previewOwnerView() == &vb &&
                vb.previewPtr()->path() == d2 + "/b.png";
        }
        // Foreign preview must not linger over the other pane's
        // empty area, nor survive a scroll under a stationary
        // cursor already resting on that pane's cell.
        bool foreignCleared = false, scrollTransferred = false;
        if (crossed && va.hoverPath(d1 + "/a.png") &&
            FileView::previewOwnerView() == &va) {
            QCursor::setPos(vb.mapToGlobal(QPoint(75, 500)));
            QMouseEvent mv(QEvent::MouseMove, QPointF(75, 500),
                           QPointF(vb.mapToGlobal(QPoint(75, 500))),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&vb, &mv);
            QCoreApplication::processEvents();
            foreignCleared = !vb.previewPtr()->isVisible();
        }
        if (vb.hoverPath(d2 + "/b.png") &&
            va.hoverPath(d1 + "/a.png") &&
            FileView::previewOwnerView() == &va) {
            // vb.m_hover still points at b.png; wheel with no
            // scroll delta refreshes hover under a still cursor.
            QCursor::setPos(vb.mapToGlobal(QPoint(75, 60)));
            QWheelEvent wh(QPointF(75, 60),
                           QPointF(vb.mapToGlobal(QPoint(75, 60))),
                           QPoint(0, 0), QPoint(0, 0),
                           Qt::NoButton, Qt::NoModifier,
                           Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(&vb, &wh);
            QCoreApplication::processEvents();
            scrollTransferred = FileView::previewOwnerView() == &vb &&
                vb.previewPtr()->path() == d2 + "/b.png";
        }
        va.previewPtr()->closePreview();
        check(splitRestored && ratioRestored && crossed &&
              foreignCleared && scrollTransferred && leaveKept,
              "split session+ratio after hide, preview crosses/clears panes");
    }

    // Folder hover follows cursor like any file (preview path is
    // the inner file, entry path the dir), badge fixed at (6,6).
    {
        QString fd = tmp.path() + "/fold", sub = fd + "/sub";
        QDir().mkpath(sub);
        QImage im(160, 120, QImage::Format_RGB32); im.fill(Qt::blue);
        im.save(sub + "/one.png"); im.save(sub + "/two.png");
        QWidget host; host.resize(1200, 600); host.show();
        FileView v(&host); v.setGeometry(0, 0, 1200, 600); v.show();
        v.navigate(fd);
        for (int i = 0; i < 200 && v.entryCount() < 1; ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            QThread::msleep(5);
        }
        bool savedFill = g_previewFill; g_previewFill = false;
        bool savedFillW = g_fillWidth; g_fillWidth = false;
        bool followed = false, badgeFixed = false;
        if (v.hoverPath(sub) && v.previewPtr()->isVisible()) {
            for (int i = 0; i < 200 && v.previewPtr()->indexText() != "1/2"; ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                QThread::msleep(5);
            }
            QPoint before = v.previewPtr()->pos();
            QPoint c = v.mapToGlobal(QPoint(75, 60));
            QCursor::setPos(c + QPoint(24, 12));
            QMouseEvent mv(QEvent::MouseMove, QPointF(99, 72),
                           QPointF(c + QPoint(24, 12)),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&v, &mv);
            QCoreApplication::processEvents();
            QPoint d = v.previewPtr()->pos() - before;
            followed = qAbs(d.x() - 24) <= 2 && qAbs(d.y() - 12) <= 2;
            badgeFixed = v.previewPtr()->indexText() == "1/2" &&
                         v.previewPtr()->indexRect().topLeft() == QPoint(6, 6);
            printf("[folder-follow] before %d,%d after %d,%d badge %s %d,%d\n",
                   before.x(), before.y(), v.previewPtr()->pos().x(),
                   v.previewPtr()->pos().y(),
                   qPrintable(v.previewPtr()->indexText()),
                   v.previewPtr()->indexRect().x(),
                   v.previewPtr()->indexRect().y());
        }
        // Left/Right cycle; then hover state reset (fresh-open
        // async listing / leave) must not drop the next step.
        bool cycled = false;
        if (v.previewPtr()->isVisible() && v.previewKey(Qt::Key_Right))
            cycled = v.previewPtr()->path() == sub + "/two.png";
        if (cycled && v.previewKey(Qt::Key_Right))
            cycled = v.previewPtr()->path() == sub + "/one.png";
        else cycled = false;
        // New download since preview: stale list must refresh,
        // current file kept, next step lands on the new file.
        im.save(sub + "/three.png");
        QFile df(sub);
        df.open(QIODevice::ReadOnly);
        df.setFileTime(QDateTime::currentDateTime().addSecs(5),
                       QFileDevice::FileModificationTime);
        df.close();
        if (cycled && v.previewKey(Qt::Key_Right)) {
            for (int i = 0; i < 200 && v.previewPtr()->path() != sub + "/three.png"; ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                QThread::msleep(5);
            }
            cycled = v.previewPtr()->path() == sub + "/three.png" &&
                     v.previewPtr()->indexText() == "2/3";
        }
        else cycled = false;
        printf("[folder-cycle] cycled=%d path=%s badge=%s\n", cycled,
               qPrintable(v.previewPtr()->path()),
               qPrintable(v.previewPtr()->indexText()));
        // Badge shrink (10/10 -> 1/10) must not leave a ghost tail.
        bool badgeShrink = false;
        if (v.previewPtr()->isVisible()) {
            for (int i = 0; i < 200; ++i) { // decode landed?
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                QImage c = v.previewPtr()->grab().toImage();
                if (c.pixelColor(c.width() / 2, c.height() / 2).blue() > 200)
                    break;
                QThread::msleep(5);
            }
            v.previewPtr()->setIndex(10, 10);
            QCoreApplication::processEvents();
            int wide = v.previewPtr()->indexRect().width();
            v.previewPtr()->setIndex(1, 10);
            QCoreApplication::processEvents();
            QImage shot = v.previewPtr()->grab().toImage();
            int tailX = 6 + wide - 3;
            badgeShrink = tailX < shot.width() &&
                shot.pixelColor(tailX, 12).blue() > 150; // blue image
            printf("[badge-shrink] wide=%d tailX=%d px=%d,%d,%d size=%dx%d\n",
                   wide, tailX, shot.pixelColor(tailX, 12).red(),
                   shot.pixelColor(tailX, 12).green(),
                   shot.pixelColor(tailX, 12).blue(),
                   shot.width(), shot.height());
        }
        check(badgeShrink, "index badge shrink leaves no ghost");
        v.previewPtr()->closePreview();
        g_previewFill = savedFill; g_fillWidth = savedFillW;
        check(followed && badgeFixed && cycled,
              "folder preview follows cursor, badge fixed, cycle survives hover reset");
    }
    // Empty folder preview: Right must reach the grid neighbour,
    // not be eaten (and not rescan the empty dir per press).
    {
        QString ed = tmp.path() + "/emptycase";
        QDir().mkpath(ed + "/aaa-empty");
        QImage im(160, 120, QImage::Format_RGB32); im.fill(Qt::green);
        im.save(ed + "/zzz.png");
        QWidget host; host.resize(1200, 600); host.show();
        FileView v(&host); v.setGeometry(0, 0, 1200, 600); v.show();
        v.navigate(ed);
        for (int i = 0; i < 200 && v.entryCount() < 2; ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            QThread::msleep(5);
        }
        bool stepped = false;
        if (v.hoverPath(ed + "/aaa-empty") &&
            v.previewPtr()->isVisible() && v.previewKey(Qt::Key_Right)) {
            for (int i = 0; i < 200 && v.previewPtr()->path() != ed + "/zzz.png"; ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                QThread::msleep(5);
            }
            stepped = v.previewPtr()->path() == ed + "/zzz.png";
        }
        printf("[empty-folder] stepped=%d path=%s\n", stepped,
               qPrintable(v.previewPtr()->path()));
        v.previewPtr()->closePreview();
        check(stepped, "empty folder arrow reaches grid neighbour");
    }


    // Two tabs, same folder: tab 2 reuses tab 1's decoded thumbs
    // (no pack re-decode, no regeneration), closing tab 1 keeps
    // tab 2 working, a new file appears in both.
    {
        auto pumpUntil = [](auto pred, int ms) {
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                if (pred()) return true;
                QThread::msleep(5);
            }
            return pred();
        };
        QString media = tmp.path() + "/media";
        QDir().mkpath(media);
        for (int i = 0; i < 60; ++i) {
            QImage im(320, 240, QImage::Format_RGB32);
            im.fill(QColor(i * 4 % 256, i * 7 % 256, i * 11 % 256));
            im.save(QString("%1/img%2.jpg").arg(media).arg(i, 3, 10, QChar('0')));
        }
        auto *v1 = new FileView;
        v1->resize(900, 600); v1->show();
        v1->navigate(media);
        bool first = pumpUntil([&] {
            return v1->entryCount() == 60 && g_thumbPending.load() == 0 &&
                   v1->loadedThumbCount() > 0;
        }, 30000);
        pumpUntil([] { return false; }, 300);
        pumpUntil([&] { return g_thumbPending.load() == 0; }, 30000);
        qint64 dec0 = g_thumbPackDecodes.load();
        qint64 gen0 = g_thumbGenerated.load();
        qint64 hit0 = g_thumbCacheHits.load();
        auto *v2 = new FileView;
        v2->resize(900, 600); v2->show();
        v2->navigate(media);
        bool second = pumpUntil([&] {
            return v2->entryCount() == 60 && g_thumbPending.load() == 0 &&
                   v2->loadedThumbCount() > 0;
        }, 30000);
        pumpUntil([] { return false; }, 300);
        pumpUntil([&] { return g_thumbPending.load() == 0; }, 30000);
        bool shared = second && g_thumbCacheHits.load() > hit0 &&
                      g_thumbPackDecodes.load() == dec0 &&
                      g_thumbGenerated.load() == gen0;
        printf("[shared-thumbs] tab1 thumbs=%d tab2 thumbs=%d "
               "cacheHits=+%lld packDecodes=+%lld generated=+%lld\n",
               v1->loadedThumbCount(), v2->loadedThumbCount(),
               (long long)(g_thumbCacheHits.load() - hit0),
               (long long)(g_thumbPackDecodes.load() - dec0),
               (long long)(g_thumbGenerated.load() - gen0));
        // New file appears in both (watchers), then closing tab 1
        // leaves tab 2 fully working.
        QImage extra(320, 240, QImage::Format_RGB32);
        extra.fill(Qt::magenta);
        extra.save(media + "/img999.jpg");
        bool both = pumpUntil([&] {
            return v1->entryCount() == 61 && v2->entryCount() == 61;
        }, 10000);
        delete v1;
        QCoreApplication::processEvents();
        v2->navigate(tmp.path());
        bool away = pumpUntil([&] { return v2->dir() == tmp.path(); }, 5000);
        v2->navigate(media);
        bool back = pumpUntil([&] {
            return v2->dir() == media && v2->entryCount() == 61 &&
                   v2->loadedThumbCount() > 0;
        }, 30000);
        check(first && shared && both && away && back,
              "second tab shares decoded thumbs, close keeps other");
        delete v2;
    }

    // Listing-cache invalidation must clear every hidden-variant
    // key for the path, not just the plain one.
    {
        const QString dir = tmp.path() + "/listing-cache";
        const QString other = tmp.path() + "/listing-cache-other";
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        {
            QMutexLocker lock(&g_listingMutex);
            for (auto [hf, hd] : {std::pair{false, false},
                                  std::pair{true, false},
                                  std::pair{false, true},
                                  std::pair{true, true}})
                g_listingCache[listingCacheKey(dir, hf, hd)] = {now, 0, {}};
            g_listingCache[listingCacheKey(other, true, false)] =
                {now, 0, {}};
        }
        invalidateListingCache(dir);
        bool cleared, keptOther;
        {
            QMutexLocker lock(&g_listingMutex);
            cleared =
                !g_listingCache.contains(listingCacheKey(dir, false, false)) &&
                !g_listingCache.contains(listingCacheKey(dir, true, false)) &&
                !g_listingCache.contains(listingCacheKey(dir, false, true)) &&
                !g_listingCache.contains(listingCacheKey(dir, true, true));
            keptOther = g_listingCache.contains(
                listingCacheKey(other, true, false));
            g_listingCache.remove(listingCacheKey(other, true, false));
        }
        check(cleared && keptOther,
              "listing cache invalidation clears all variants");
    }

    // UI space batch 2026-12-24: no Places/address/arrows chrome,
    // nav keys act on the active pane only, Places + Go to Folder
    // live in the tab menu, scroll bars off by default.
    {
        auto pumpUntil = [](auto pred, int ms) {
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                if (pred()) return true;
                QThread::msleep(5);
            }
            return pred();
        };
        QString ui = tmp.path() + "/ui";
        QDir().mkpath(ui + "/left/inner");
        QDir().mkpath(ui + "/right/inner");
        write(ui + "/left/inner/a.txt", "a");
        write(ui + "/right/inner/b.txt", "b");
        appSettings().remove("scrollBars");
        g_scrollBars = false;
        MainWindow win(ui + "/left/inner");
        win.resize(1280, 820);
        win.show();
        QCoreApplication::processEvents();
        auto tabs = win.findChildren<QTabWidget *>();
        FileView *left = nullptr, *right = nullptr;
        for (QAction *a : win.findChildren<QAction *>())
            if (a->text() == "Split View") a->trigger();
        QCoreApplication::processEvents();
        tabs = win.findChildren<QTabWidget *>();
        {
            QList<FileView *> vis;
            for (FileView *fv : win.findChildren<FileView *>())
                if (fv->isVisible()) vis << fv;
            if (vis.size() >= 2) { left = vis[0]; right = vis[1]; }
        }
        bool splitOk = left && right;
        if (splitOk) {
            left->navigate(ui + "/left/inner", false);
            right->navigate(ui + "/right/inner", false);
            pumpUntil([&] { return left->dir() == ui + "/left/inner" &&
                                   right->dir() == ui + "/right/inner"; }, 5000);
            // Right pane active (mouse press), keyboard focus left
            // behind on the left: Backspace must move RIGHT up.
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(10, 10),
                              QPointF(10, 10), Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(right, &press);
            left->setFocus();
            QCoreApplication::processEvents();
            QKeyEvent bs(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
            QApplication::sendEvent(left, &bs);
            bool routed = pumpUntil([&] {
                return right->dir() == ui + "/right" &&
                       left->dir() == ui + "/left/inner";
            }, 5000);
            // Alt+Left back, Alt+Right forward, Alt+Up parent —
            // still the active (right) pane.
            auto altKey = [&](Qt::Key k) {
                QKeyEvent e(QEvent::KeyPress, k, Qt::AltModifier);
                QApplication::sendEvent(left, &e);
            };
            altKey(Qt::Key_Left);
            bool back = pumpUntil([&] { return right->dir() == ui + "/right/inner"; }, 5000);
            altKey(Qt::Key_Right);
            bool fwd = pumpUntil([&] { return right->dir() == ui + "/right"; }, 5000);
            altKey(Qt::Key_Up);
            bool up = pumpUntil([&] { return right->dir() == ui; }, 5000);
            check(routed && back && fwd && up &&
                  left->dir() == ui + "/left/inner",
                  "backspace/alt-arrows act on active pane only");
            // Text field keeps Backspace as editing.
            QLineEdit *filter = nullptr;
            for (QLineEdit *e : right->findChildren<QLineEdit *>()) filter = e;
            bool editOk = false;
            if (filter) {
                filter->setText("abc");
                filter->setFocus();
                filter->setCursorPosition(3);
                QCoreApplication::processEvents();
                QKeyEvent bs2(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
                QApplication::sendEvent(filter, &bs2);
                QCoreApplication::processEvents();
                editOk = filter->text() == "ab" && right->dir() == ui;
                filter->clear();
            }
            check(editOk, "backspace edits text in filter field");
        } else {
            check(false, "backspace/alt-arrows act on active pane only");
            check(false, "backspace edits text in filter field");
        }
        // Chrome gone, corner buttons emoji-only with tooltips.
        bool noPlaces = win.findChildren<PlacesPanel *>().isEmpty();
        bool emojiOnly = true;
        for (const char *name : {"indexBtn", "iconsBtn", "hwBtn", "soundBtn"}) {
            auto *b = win.findChild<QPushButton *>(name);
            emojiOnly &= b && !b->text().isEmpty() &&
                         !b->text().contains(QRegularExpression("[A-Za-z]")) &&
                         !b->toolTip().isEmpty();
        }
        bool noArrows = true;
        for (QAction *a : win.findChildren<QAction *>())
            if (a->text() == "←" || a->text() == "→" || a->text() == "↑")
                noArrows = false;
        check(noPlaces && emojiOnly && noArrows,
              "places bar/arrows gone, corner buttons emoji+tooltip");
        // Scroll bars: default off, toggle persists, narrow when on.
        QAction *scrollAct = nullptr;
        for (QAction *a : win.findChildren<QAction *>())
            if (a->text() == "Scroll Bars") scrollAct = a;
        bool scrollDefault = scrollAct && !scrollAct->isChecked() &&
                             left && !left->scrollBarsVisible();
        bool scrollOn = false;
        if (scrollAct && left) {
            scrollAct->setChecked(true);
            QCoreApplication::processEvents();
            scrollOn = left->scrollBarsVisible() &&
                       left->scrollBarWidth() == 8 &&
                       appSettings().value("scrollBars").toBool();
            scrollAct->setChecked(false);
            QCoreApplication::processEvents();
        }
        check(scrollDefault && scrollOn,
              "scroll bars off by default, toggle persists, 8px");
        // Palette button: no red border.
        bool noRed = left && left->paneColorBtn() &&
                     !left->paneColorBtn()->styleSheet().contains("red");
        check(noRed, "palette button has no red box");
        // Places menu destinations navigate the tab's pane.
        bool placesOk = false;
        if (left && !tabs.isEmpty()) {
            QMenu *places = win.buildPlacesMenu(left, tabs[0], &win);
            QAction *home = nullptr;
            for (QAction *a : places->actions())
                if (a->text().contains("Home")) home = a;
            if (home) {
                home->trigger();
                placesOk = pumpUntil([&] {
                    return left->dir() == QDir::homePath();
                }, 5000);
            }
            delete places;
        }
        check(placesOk, "places submenu navigates");
        // Go to Folder: dir, file->folder, ~, missing stays.
        QString err;
        bool resolveOk =
            MainWindow::resolveGoToFolder(ui + "/left") == ui + "/left" &&
            MainWindow::resolveGoToFolder(ui + "/left/inner/a.txt") ==
                ui + "/left/inner" &&
            MainWindow::resolveGoToFolder("~") == QDir::homePath() &&
            MainWindow::resolveGoToFolder(ui + "/nope", &err).isEmpty() &&
            !err.isEmpty();
        bool popupOk = false;
        if (left) {
            left->navigate(ui + "/left", false);
            pumpUntil([&] { return left->dir() == ui + "/left"; }, 5000);
            win.showGoToFolder(left);
            QCoreApplication::processEvents();
            auto *dlg = win.findChild<QDialog *>("goToFolderDialog");
            auto *edit = dlg ? dlg->findChild<QLineEdit *>("goToFolderEdit")
                             : nullptr;
            if (dlg && edit) {
                bool prefilled = edit->text() == ui + "/left" &&
                                 edit->selectedText() == edit->text();
                edit->setText(ui + "/missing-xyz");
                QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(edit, &enter);
                QCoreApplication::processEvents();
                auto *errLabel = dlg->findChild<QLabel *>("goToFolderError");
                bool stayed = dlg->isVisible() && errLabel &&
                              errLabel->isVisible() &&
                              left->dir() == ui + "/left";
                edit->setText(ui + "/right/inner");
                QApplication::sendEvent(edit, &enter);
                popupOk = prefilled && stayed &&
                    pumpUntil([&] { return left->dir() == ui + "/right/inner"; },
                              5000);
            }
        }
        check(resolveOk && popupOk, "go to folder popup resolves/stays");
        // Path submenu replaces the breadcrumb bar: ancestors
        // root->current, current checked+disabled, each pane's
        // menu reflects its own path, ancestor click navigates
        // only that pane, full path in the tab tooltip.
        bool pathOk = false;
        bool noBar = win.findChildren<QToolBar *>().isEmpty();
        if (left && right && !tabs.isEmpty()) {
            left->navigate(ui + "/left/inner", false);
            right->navigate(ui + "/right/inner", false);
            pumpUntil([&] { return left->dir() == ui + "/left/inner" &&
                                   right->dir() == ui + "/right/inner"; }, 5000);
            QMenu *lp = win.buildPathMenu(left, tabs[0], &win);
            QMenu *rp = win.buildPathMenu(right, tabs[0], &win);
            QAction *last = lp->actions().isEmpty()
                ? nullptr : lp->actions().last();
            bool shape = lp->title() == "Path" && last &&
                lp->actions().first()->text() == "/" &&
                lp->actions().first()->toolTip() == "/" &&
                last->text() == "inner" && last->isChecked() &&
                !last->isEnabled() &&
                last->toolTip() == ui + "/left/inner";
            bool splitPath = rp->actions().size() >= 2 &&
                rp->actions().at(rp->actions().size() - 2)->toolTip() ==
                    ui + "/right" &&
                rp->actions().last()->toolTip() == ui + "/right/inner" &&
                rp->actions().last()->isChecked();
            QAction *anc = nullptr;
            for (QAction *a : lp->actions())
                if (a->toolTip() == ui + "/left") anc = a;
            if (anc) anc->trigger();
            bool nav = pumpUntil([&] {
                return left->dir() == ui + "/left" &&
                       right->dir() == ui + "/right/inner";
            }, 5000);
            int li = win.parentIndexOf(left);
            bool tip = li >= 0 && tabs[0]->tabBar()->tabToolTip(li)
                                      .startsWith(ui + "/left");
            printf("[path] shape=%d split=%d nav=%d tip=%d '%s'\n",
                   int(shape), int(splitPath), int(nav), int(tip),
                   li >= 0 ? qPrintable(tabs[0]->tabBar()
                                            ->tabToolTip(li)) : "");
            pathOk = shape && splitPath && nav && tip;
            delete lp; delete rp;
            left->navigate(ui + "/left/inner", false);
            pumpUntil([&] { return left->dir() == ui + "/left/inner"; }, 5000);
        }
        check(pathOk && noBar,
              "path submenu ancestors, split-correct, no breadcrumb bar");
        // Title: folder names only (+RAM), never full paths.
        // Tabs: short bar, close button still present.
        bool titleOk =
            MainWindow::composeTitle({"/home/x/photos", "/tmp/photos"},
                                     "512 MB") ==
                "photos, photos — Photon · RAM 512 MB" &&
            MainWindow::composeTitle({"/"}) == "/ — Photon" &&
            MainWindow::composeTitle({QDir::homePath()}) ==
                QStringLiteral("🏠 — Photon") &&
            !win.windowTitle().contains(ui);
        int tabH = -1; // parent bar
        for (auto *tw : tabs)
            tabH = qMax(tabH, tw->tabBar()->height());
        printf("[title-tabs] title=%s tabBarH=%d\n",
               qPrintable(win.windowTitle()), tabH);
        check(titleOk && tabH > 0 && tabH <= 26,
              "title folders only, short tab bar");
        // Drop onto a tab moves there; tab name glows yellow
        // during drag-over and reverts after. Trash tab is red.
        bool tabDropOk = false, tabGlowOk = false, trashTabOk = false;
        if (left && !tabs.isEmpty()) {
            left->navigate(ui + "/left", false);
            pumpUntil([&] { return left->dir() == ui + "/left"; }, 5000);
            int li = win.parentIndexOf(left);
            write(ui + "/tabdrop.txt", "x");
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(ui + "/tabdrop.txt")});
            QPoint at = tabs[0]->tabBar()->tabRect(li).center();
            QDragMoveEvent mv(at, Qt::MoveAction, &mime,
                              Qt::LeftButton, Qt::NoModifier);
            win.handlePaneEvent(tabs[0]->tabBar(), &mv);
            tabGlowOk = tabs[0]->tabBar()->tabTextColor(li) ==
                        QColor(255, 215, 0);
            QDropEvent dr(QPointF(at), Qt::MoveAction, &mime,
                          Qt::LeftButton, Qt::NoModifier);
            win.handlePaneEvent(tabs[0]->tabBar(), &dr);
            tabDropOk = pumpUntil([&] {
                return QFile::exists(ui + "/left/tabdrop.txt") &&
                       !QFile::exists(ui + "/tabdrop.txt");
            }, 5000);
            tabGlowOk = tabGlowOk &&
                tabs[0]->tabBar()->tabTextColor(li) !=
                    QColor(255, 215, 0);
            FileView *tv = win.addTab(FileView::trashFilesDir(),
                                      tabs[0]);
            int ti = win.parentIndexOf(tv);
            auto *pbar = dynamic_cast<PhotonTabBar *>(
                tabs[0]->tabBar());
            trashTabOk = ti >= 0 && pbar &&
                pbar->tabFill(ti) == QColor(230, 40, 40) &&
                tabs[0]->tabText(ti) == QStringLiteral("🗑️");
        }
        check(tabDropOk, "drop onto tab moves file there");
        check(tabGlowOk, "tab name glows yellow on drag-over, reverts");
        check(trashTabOk, "trash tab red");
        // No bottom bar: no visible status bar, search is a
        // Ctrl+F popup (type searches, Esc clears+closes),
        // split button lives top-right, RAM in title.
        bool noBottom = true;
        for (QStatusBar *sb : win.findChildren<QStatusBar *>())
            if (sb->isVisible()) noBottom = false;
        auto *searchPopup = win.findChild<QFrame *>("searchPopup");
        auto *searchEdit = searchPopup
            ? searchPopup->findChild<QLineEdit *>() : nullptr;
        QAction *splitAct = nullptr;
        for (QAction *a : win.findChildren<QAction *>())
            if (a->text() == "Split View") splitAct = a;
        win.showSearchPopup();
        pumpUntil([&] { return searchPopup && searchPopup->isVisible(); }, 2000);
        bool popupOpen = searchPopup && searchPopup->isVisible() &&
                         searchEdit && searchEdit->hasFocus();
        if (searchEdit) searchEdit->setText("a.txt");
        pumpUntil([] { return false; }, 400);
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        if (searchEdit) QApplication::sendEvent(searchEdit, &esc);
        pumpUntil([] { return false; }, 200);
        bool escOk = searchPopup && !searchPopup->isVisible() &&
                     searchEdit && searchEdit->text().isEmpty();
        if (left) tabs[0]->setCurrentIndex(win.parentIndexOf(left));
        auto visibleLeaves = [&win] {
            int n = 0;
            if (auto *pp = win.currentParent())
                n = pp->visibleLeaves().size();
            return n;
        };
        pumpUntil([&] { return visibleLeaves() == 2; }, 2000);
        bool splitWas = visibleLeaves() == 2;
        if (splitAct) splitAct->trigger();
        pumpUntil([&] { return visibleLeaves() == 1; }, 2000);
        bool splitToggled = splitAct && splitWas &&
                            visibleLeaves() == 1;
        if (splitAct) splitAct->trigger();
        pumpUntil([&] { return visibleLeaves() == 2; }, 2000);
        splitToggled = splitToggled && visibleLeaves() == 2;
        bool ramTitle = win.windowTitle().contains("RAM");
        printf("[bottom-bar] noBottom=%d popup=%d esc=%d split=%d "
               "title=%s gridH=%d\n", noBottom, popupOpen, escOk,
               splitToggled, qPrintable(win.windowTitle() +
               QString(" leaves=%1 was=%2").arg(visibleLeaves()).arg(splitWas)),
               left ? left->height() : -1);
        check(noBottom && popupOpen && escOk && splitToggled && ramTitle,
              "no bottom bar, search popup, F3 split, RAM title");
        if (qEnvironmentVariableIsSet("PHOTON_UI_SHOT")) {
            QString shotDir = qEnvironmentVariable("PHOTON_UI_SHOT");
            QDir().mkpath(shotDir);
            win.showSearchPopup();
            pumpUntil([] { return false; }, 150);
            win.grab().save(shotDir + "/after.png");
            if (searchPopup) searchPopup->grab().save(
                shotDir + "/search-popup.png");
            QKeyEvent esc2(QEvent::KeyPress, Qt::Key_Escape,
                           Qt::NoModifier);
            if (searchEdit) QApplication::sendEvent(searchEdit, &esc2);
        }
        if (qEnvironmentVariableIsSet("PHOTON_UI_SHOT")) {
            QString dir = qEnvironmentVariable("PHOTON_UI_SHOT");
            QDir().mkpath(dir);
            win.grab().save(dir + "/after.png");
            if (left && !tabs.isEmpty()) {
                QMenu menu(&win);
                menu.addMenu(win.buildPathMenu(left, tabs[0], &menu));
                menu.addMenu(win.buildPlacesMenu(left, tabs[0], &menu));
                menu.addAction("Go to Folder…\tCtrl+L");
                menu.popup(win.mapToGlobal(QPoint(220, 90)));
                QCoreApplication::processEvents();
                menu.grab().save(dir + "/tab-menu.png");
                if (QAction *pathAct = menu.actions().value(0))
                    if (QMenu *sub = pathAct->menu()) {
                        sub->popup(menu.mapToGlobal(QPoint(menu.width(), 0)));
                        QCoreApplication::processEvents();
                        sub->grab().save(dir + "/path-menu.png");
                        sub->close();
                    }
                if (QAction *placesAct = menu.actions().value(1))
                    if (QMenu *sub = placesAct->menu()) {
                        sub->popup(menu.mapToGlobal(QPoint(menu.width(), 0)));
                        QCoreApplication::processEvents();
                        sub->grab().save(dir + "/places-menu.png");
                        sub->close();
                    }
                menu.close();
            }
            win.showGoToFolder(left);
            QCoreApplication::processEvents();
            if (auto *dlg = win.findChild<QDialog *>("goToFolderDialog")) {
                dlg->grab().save(dir + "/go-to-folder.png");
                dlg->close();
            }
            printf("[ui-space] shots in %s\n", qPrintable(dir));
        }
        printf("[ui-space] window 1280x820 placesW=185 addrMinW=220 "
               "arrows=3 scrollbar 14->8(off) tabY=%d gridH=%d\n",
               tabs.isEmpty() ? -1
                   : tabs[0]->mapTo(&win, QPoint(0, 0)).y(),
               left ? left->height() : -1);
    }
    // ---- Trash + folder-enter lag audit (Dec 27 ships) ----
    {
        auto pumpUntil = [](auto pred, int ms) {
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                if (pred()) return true;
                QThread::msleep(5);
            }
            return pred();
        };
        auto answerBox = [](QMessageBox::StandardButton btn) {
            QTimer::singleShot(80, [btn] {
                for (QWidget *w : QApplication::topLevelWidgets())
                    if (auto *mb = qobject_cast<QMessageBox *>(w))
                        if (auto *b = mb->button(btn)) b->click();
            });
        };
        const QString xdg = tmp.path() + "/xdg";
        qputenv("XDG_DATA_HOME", xdg.toUtf8());
        const QString trashFiles = FileView::trashFilesDir();
        const QString trashInfo = QDir::cleanPath(trashFiles + "/../info");
        QDir().mkpath(trashFiles); QDir().mkpath(trashInfo);
        auto mkTrash = [&](const QString &name, const QString &orig) {
            write(trashInfo + "/" + name + ".trashinfo",
                  "[Trash Info]\nPath=" +
                  QUrl::toPercentEncoding(orig, "/") +
                  "\nDeletionDate=2026-12-27T00:00:00\n");
        };
        printf("[trash] files=%s\n", qPrintable(trashFiles));
        check(trashFiles == xdg + "/Trash/files",
              "trash dir follows XDG_DATA_HOME (moveToTrash agrees)");

        // Symlink safety: delete-permanent must never follow links.
        QString outside = tmp.path() + "/outside";
        QDir().mkpath(outside);
        write(outside + "/precious.txt", "keep");
        if (::symlink(outside.toUtf8().constData(),
                  (trashFiles + "/linkdir").toUtf8().constData()) != 0) {}
        mkTrash("linkdir", tmp.path() + "/orig/linkdir");
        QDir().mkpath(trashFiles + "/realdir");
        write(trashFiles + "/realdir/inner.txt", "x");
        if (::symlink(outside.toUtf8().constData(),
                  (trashFiles + "/realdir/escape").toUtf8().constData()) != 0) {}
        mkTrash("realdir", tmp.path() + "/orig/realdir");
        check(removePathWithPerms(trashFiles + "/linkdir") &&
              QFile::exists(outside + "/precious.txt"),
              "delete trashed symlink-to-dir leaves target intact");
        check(removePathWithPerms(trashFiles + "/realdir") &&
              QFile::exists(outside + "/precious.txt"),
              "delete trashed dir with escaping symlink leaves target intact");

        // .trashinfo parsing
        write(trashFiles + "/a=b c.txt", "eq");
        write(trashInfo + "/a=b c.txt.trashinfo",
              "[Trash Info]\nPath=" + (tmp.path() + "/orig/a=b c.txt").toUtf8() +
              "\nDeletionDate=2026-12-27T00:00:00\n");
        check(FileView::trashOrig(trashFiles + "/a=b c.txt") ==
                  tmp.path() + "/orig/a=b c.txt",
              "trashinfo Path with = and space");
        write(trashFiles + "/uni.txt", "u");
        mkTrash("uni.txt", tmp.path() + "/orig/café ☃.txt");
        check(FileView::trashOrig(trashFiles + "/uni.txt") ==
                  tmp.path() + "/orig/café ☃.txt",
              "trashinfo percent-encoded unicode");
        write(trashFiles + "/empty.txt", "e");
        write(trashInfo + "/empty.txt.trashinfo",
              "[Trash Info]\nPath=\nDeletionDate=2026-12-27T00:00:00\n");
        check(FileView::trashOrig(trashFiles + "/empty.txt").isEmpty(),
              "trashinfo empty Path restores nowhere");
        write(trashFiles + "/self.txt", "s");
        mkTrash("self.txt", trashFiles + "/self.txt");
        check(FileView::trashOrig(trashFiles + "/self.txt").isEmpty(),
              "trashinfo Path inside Trash restores nowhere");
        write(trashFiles + "/orphan.txt", "o");
        check(FileView::trashOrig(trashFiles + "/orphan.txt").isEmpty(),
              "orphan trashed file has no original");

        // Restore through the view
        QWidget host; host.resize(1200, 600); host.show();
        FileView v(&host); v.setGeometry(0, 0, 1200, 600); v.show();
        v.navigate(trashFiles);
        pumpUntil([&] { return v.dir() == trashFiles && v.entryCount() >= 4; },
                  5000);
        QDir().mkpath(tmp.path() + "/orig");
        check(v.selectPath(trashFiles + "/a=b c.txt"), "select trashed eq");
        v.restoreSel();
        pumpUntil([&] { return QFile::exists(tmp.path() + "/orig/a=b c.txt"); },
                  3000);
        check(QFile::exists(tmp.path() + "/orig/a=b c.txt") &&
              !QFile::exists(trashInfo + "/a=b c.txt.trashinfo"),
              "restore =/space file, info removed");
        // Drag-drop onto Trash pane: trashes with .trashinfo,
        // not a paste-orphan / silent refusal.
        write(tmp.path() + "/orig/dropme.txt", "drop");
        // moveToTrash may land in the volume trash (src on /tmp),
        // not home Trash; either way .trashinfo must point home.
        QStringList dropped = v.dropForTest({tmp.path() + "/orig/dropme.txt"});
        check(!QFile::exists(tmp.path() + "/orig/dropme.txt") &&
              dropped.size() == 1 && QFile::exists(dropped.first()) &&
              FileView::trashOrig(dropped.first()) ==
                  tmp.path() + "/orig/dropme.txt",
              "drop on Trash trashes with .trashinfo");
        // Dropping an already-trashed item: no-op, stays put.
        if (dropped.size() == 1) {
            v.dropForTest({dropped.first()});
            check(QFile::exists(dropped.first()) &&
                  FileView::trashOrig(dropped.first()) ==
                      tmp.path() + "/orig/dropme.txt",
                  "drop already-trashed item is a no-op");
            // Undo drag-to-trash: label + restore + info gone.
            check(undoLabel() == "Revert trashing dropme.txt",
                  "undo label trashing");
            undoLastTransfer();
            check(QFile::exists(tmp.path() + "/orig/dropme.txt") &&
                  !QFile::exists(dropped.first()) &&
                  FileView::trashOrig(dropped.first()).isEmpty(),
                  "undo drag-to-trash restores file");
        }
        // Undo Del-trash (trashSelected) the same way.
        write(tmp.path() + "/orig/asafas.webp", "w");
        v.navigate(tmp.path() + "/orig");
        pumpUntil([&] {
            return v.selectPath(tmp.path() + "/orig/asafas.webp");
        }, 5000);
        v.trashSel();
        check(!QFile::exists(tmp.path() + "/orig/asafas.webp") &&
              undoLabel() == "Revert trashing asafas.webp",
              "trashSelected records undo");
        undoLastTransfer();
        check(QFile::exists(tmp.path() + "/orig/asafas.webp"),
              "undo trashSelected restores file");
        // Icon-only thumb: transparent corners, no white card.
        QImage iconThumb = makeSystemIconThumb(tmp.path() + "/x.zzq");
        printf("[icon] thumb null=%d cornerAlpha=%d\n",
               int(iconThumb.isNull()),
               iconThumb.isNull() ? -1 : qAlpha(iconThumb.pixel(0, 0)));
        check(iconThumb.isNull() || qAlpha(iconThumb.pixel(0, 0)) == 0,
              "icon thumb transparent backdrop");
        // Alt+wheel sign reversed Dec 29: up = advance, down = back.
        QString vid = QCoreApplication::applicationDirPath() +
                      "/../testdata/films/apple.mp4";
        if (QFile::exists(vid)) {
            double savedScrubSpeed = g_altScrubPercent;
            g_altScrubPercent = 10.0; // big steps for sign test below
            HoverPreview hp(&host);
            hp.showVideo(vid, QPoint(100, 100));
            pumpUntil([&] { return hp.mpv()->duration() > 0; }, 10000);
            hp.mpv()->seekFraction(0.5);
            pumpUntil([&] { return hp.mpv()->position() > 4; }, 5000);
            // Playing (not paused): rapid notches must accumulate.
            pumpUntil([] { return false; }, 400);
            double mid = hp.mpv()->position();
            for (int i = 0; i < 5; ++i) hp.altWheel(120, false);
            bool wentBack = pumpUntil(
                [&] { return hp.mpv()->position() < mid - 3.0; }, 5000);
            double back = hp.mpv()->position();
            hp.altWheel(-120, false); // wheel down
            bool wentFwd = pumpUntil(
                [&] { return hp.mpv()->position() > back + 0.5; }, 5000);
            printf("[alt-wheel] mid=%.2f back=%.2f fwd=%.2f\n",
                   mid, back, hp.mpv()->position());
            check(wentBack && wentFwd, "altWheel delta sign back/fwd");
            // Synthetic wheel events (not direct altWheel calls):
            // Ctrl+wheel must NOT scrub; Alt+wheel up advances,
            // Alt+wheel down backs (reversed Dec 29).
            double before = hp.mpv()->position();
            QWheelEvent cw(QPointF(10, 10), QPointF(10, 10),
                           QPoint(0, 0), QPoint(0, -120),
                           Qt::NoButton, Qt::ControlModifier,
                           Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(&hp, &cw);
            pumpUntil([] { return false; }, 300); // playback alone ~+0.3
            bool ctrlIdle = hp.mpv()->position() < before + 0.8;
            QWheelEvent dw(QPointF(10, 10), QPointF(10, 10),
                           QPoint(0, 0), QPoint(0, 120), // wheel up
                           Qt::NoButton, Qt::AltModifier,
                           Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(&hp, &dw);
            bool altFwd = pumpUntil(
                [&] { return hp.mpv()->position() > before + 0.5; },
                5000);
            double afterCtrl = hp.mpv()->position();
            for (int i = 0; i < 5; ++i) {
                QWheelEvent aw(QPointF(10, 10), QPointF(10, 10),
                               QPoint(0, 0), QPoint(0, -120), // down
                               Qt::NoButton, Qt::AltModifier,
                               Qt::NoScrollPhase, false);
                QCoreApplication::sendEvent(&hp, &aw);
            }
            // 5 notches from ~3s clamps at 0 then replays:
            // -3 threshold is unreachable at the clamp.
            bool altBack = pumpUntil(
                [&] { return hp.mpv()->position() < afterCtrl - 2.0; },
                5000);
            printf("[wheel-event] before=%.2f alt-fwd=%.2f alt=%.2f\n",
                   before, afterCtrl, hp.mpv()->position());
            check(ctrlIdle && altFwd && altBack,
                  "synthetic Ctrl+wheel idle, Alt+wheel fwd/back");
            // Vertical is primary even if horizontal also arrives;
            // horizontal alone: left advances, right backs.
            QWheelEvent both(QPointF(10, 10), QPointF(10, 10),
                             QPoint(0, 0), QPoint(120, -120),
                             Qt::NoButton, Qt::AltModifier,
                             Qt::NoScrollPhase, false);
            QWheelEvent right(QPointF(10, 10), QPointF(10, 10),
                              QPoint(0, 0), QPoint(120, 0),
                              Qt::NoButton, Qt::AltModifier,
                              Qt::NoScrollPhase, false);
            QWheelEvent left(QPointF(10, 10), QPointF(10, 10),
                             QPoint(0, 0), QPoint(-120, 0),
                             Qt::NoButton, Qt::AltModifier,
                             Qt::NoScrollPhase, false);
            check(wheelScrubDelta(&both) == 120 &&
                  wheelScrubDelta(&right) == 120 &&
                  wheelScrubDelta(&left) == -120,
                  "wheel delta vertical primary, horizontal fallback");
            hp.mpv()->seekFraction(0.5);
            pumpUntil([&] { return hp.mpv()->position() > 4; }, 5000);
            double beforeH = hp.mpv()->position();
            QCoreApplication::sendEvent(&hp, &left);
            bool horizFwd = pumpUntil(
                [&] { return hp.mpv()->position() > beforeH + 0.5; },
                5000);
            double afterH = hp.mpv()->position();
            for (int i = 0; i < 5; ++i)
                QCoreApplication::sendEvent(&hp, &right);
            bool horizBack = pumpUntil(
                [&] { return hp.mpv()->position() < afterH - 3.0; },
                5000);
            printf("[wheel-horiz] before=%.2f right=%.2f left=%.2f\n",
                   beforeH, afterH, hp.mpv()->position());
            check(horizFwd && horizBack,
                  "synthetic horizontal wheel left fwd, right back");
            hp.closePreview();
            // Scrolling: poster only, mpv start deferred until
            // settle; more scrolling pushes the start out.
            hp.noteScrolling();
            hp.showVideo(vid, QPoint(100, 100));
            bool deferred = hp.videoDeferred() &&
                            hp.mpv()->duration() == 0;
            pumpUntil([] { return false; }, 150);
            hp.noteScrolling(); // still scrolling
            pumpUntil([] { return false; }, 150);
            deferred = deferred && hp.videoDeferred() &&
                       hp.mpv()->duration() == 0;
            bool started = pumpUntil(
                [&] { return hp.mpv()->duration() > 0; }, 5000);
            printf("[scroll-defer] deferred=%d started=%d\n",
                   int(deferred), int(started));
            check(deferred && started && !hp.videoDeferred(),
                  "video start deferred while scrolling, starts on settle");
            // Already playing: pause for scroll, resume on settle.
            pumpUntil([&] { return !hp.mpv()->paused(); }, 5000);
            hp.noteScrolling();
            bool scrollPaused = pumpUntil(
                [&] { return hp.mpv()->paused(); }, 5000);
            bool resumed = pumpUntil(
                [&] { return !hp.mpv()->paused(); }, 5000);
            printf("[scroll-pause] paused=%d resumed=%d\n",
                   int(scrollPaused), int(resumed));
            check(scrollPaused && resumed,
                  "playing video pauses while scrolling, resumes on settle");
            // Cursor moving: fade instant on, instant off on stop
            // (no 0.5s linger; linger is scroll-only). Drain the
            // scroll linger above first or it overlaps this check.
            pumpUntil([&] { return !hp.dimmed(); }, 5000);
            hp.noteCursorMoving(QPoint(100, 100));
            hp.noteCursorMoving(QPoint(103, 102)); // jitter: no fade
            bool jitter = !hp.dimmed();
            hp.noteCursorMoving(QPoint(140, 100));
            bool moveDim = hp.dimmed() && jitter;
            pumpUntil([] { return false; }, 200);
            bool moveUndim = !hp.dimmed(); // already off, no linger
            hp.noteCursorMoving(QPoint(100, 100));
            hp.noteCursorMoving(QPoint(140, 100));
            moveDim = moveDim && hp.dimmed();
            moveUndim = moveUndim && pumpUntil(
                [&] { return !hp.dimmed(); }, 5000);
            printf("[move-fade] dim=%d undim=%d\n",
                   int(moveDim), int(moveUndim));
            check(moveDim && moveUndim,
                  "preview fades while cursor moving, instant off");
            // Scrub: % of duration per notch; 2% = double 1% step,
            // Shift x5, capped at 25% of duration.
            double dur = hp.mpv()->duration();
            g_altScrubPercent = 1.0;
            double step1 = hp.scrubStep(false);
            g_altScrubPercent = 2.0;
            double step2 = hp.scrubStep(false);
            g_altScrubPercent = 10.0;
            double stepShift = hp.scrubStep(true);
            check(dur > 0 && qAbs(step1 - dur * 0.01) < 0.01 &&
                  qAbs(step2 - step1 * 2) < 0.01 &&
                  qAbs(stepShift - dur * 0.25) < 0.01,
                  "alt scrub % of duration, shift capped 25%");
            g_altScrubPercent = 1.0;
            // Edit > Settings > Video tab persists speed.
            {
                bool hadKey = appSettings().contains("altScrubPercent");
                QVariant savedKey = appSettings().value("altScrubPercent");
                MainWindow swin(tmp.path());
                QAction *settingsAct = nullptr;
                for (QAction *a : swin.findChildren<QAction *>())
                    if (a->text() == "Settings…") settingsAct = a;
                bool dialogOk = false;
                QTimer::singleShot(0, [&] {
                    auto *dlg = swin.findChild<QDialog *>(
                        "settingsDialog");
                    auto *tabs = dlg ? dlg->findChild<QTabWidget *>()
                                     : nullptr;
                    auto *spin = dlg ? dlg->findChild<QDoubleSpinBox *>(
                                           "altScrubPercent")
                                     : nullptr;
                    auto *maxVid = dlg ? dlg->findChild<QSpinBox *>(
                                             "focusMaxVideos")
                                       : nullptr;
                    dialogOk = tabs && tabs->count() >= 4 &&
                               tabs->tabText(0) == "Video" &&
                               tabs->tabText(1) == "Focus" &&
                               tabs->tabText(2) == "Icon" &&
                               tabs->tabText(3) == "Folder" && spin &&
                               maxVid &&
                               qAbs(spin->value() - 1.0) < 0.001;
                    if (spin) spin->setValue(2.5);
                    if (maxVid) maxVid->setValue(9);
                    if (dlg) dlg->accept();
                });
                if (settingsAct) settingsAct->trigger();
                bool persisted = dialogOk &&
                    qAbs(g_altScrubPercent - 2.5) < 0.001 &&
                    g_focusMaxVideos == 9 &&
                    appSettings().value("focusMaxVideos").toInt() == 9 &&
                    qAbs(appSettings().value("altScrubPercent")
                             .toDouble() - 2.5) < 0.001;
                g_focusMaxVideos = 12;
                appSettings().remove("focusMaxVideos");
                printf("[settings] dialog=%d speed=%.2f\n",
                       int(dialogOk), g_altScrubPercent);
                check(persisted,
                      "Settings Video scrub % + Icon/Folder tabs persist");
                if (hadKey) appSettings().setValue("altScrubPercent",
                                                   savedKey);
                else appSettings().remove("altScrubPercent");
            }
            g_altScrubPercent = savedScrubSpeed;
            // Menus: no plain-letter mnemonics (letters type-
            // select in grid), Alt+letter opens, Ctrl+H toggles
            // hidden per folder.
            {
                QDir().mkpath(tmp.path() + "/keys");
                write(tmp.path() + "/keys/apple.txt", "a");
                write(tmp.path() + "/keys/fruit.txt", "f");
                write(tmp.path() + "/keys/.secret", "s");
                MainWindow kwin(tmp.path() + "/keys");
                kwin.show();
                pumpUntil([&] {
                    return kwin.view() &&
                           kwin.view()->entryCount() == 2;
                }, 5000);
                bool noAmp = true, altOk = false, ctrlH = false;
                for (QAction *a : kwin.menuBar()->actions()) {
                    if (a->text().contains('&')) noAmp = false;
                    if (a->text() == "File")
                        altOk = a->shortcut() ==
                                QKeySequence("Alt+F");
                }
                for (QAction *a : kwin.actions())
                    if (a->shortcut() == QKeySequence("Ctrl+H"))
                        ctrlH = true;
                QKeyEvent fKey(QEvent::KeyPress, Qt::Key_F,
                               Qt::NoModifier, "f");
                QCoreApplication::sendEvent(kwin.view(), &fKey);
                bool typed = kwin.view()->selectedPathsForTest()
                                 .join(" ").contains("fruit.txt") &&
                             !kwin.menuBar()->activeAction();
                for (QAction *a : kwin.actions())
                    if (a->shortcut() == QKeySequence("Ctrl+H"))
                        a->trigger();
                bool shown = pumpUntil([&] {
                    return kwin.view()->entryCount() == 3;
                }, 5000);
                printf("[keys] noAmp=%d alt=%d ctrlH=%d typed=%d "
                       "shown=%d\n", int(noAmp), int(altOk),
                       int(ctrlH), int(typed), int(shown));
                check(noAmp && altOk && ctrlH && typed && shown,
                      "plain letter type-selects, Alt menu, Ctrl+H");
            }
            // Split Space: union both panes' selections.
            {
                QDir().mkpath(tmp.path() + "/cmpA");
                QDir().mkpath(tmp.path() + "/cmpB");
                write(tmp.path() + "/cmpA/a1.txt", "a");
                write(tmp.path() + "/cmpA/a2.txt", "a");
                write(tmp.path() + "/cmpB/b1.txt", "b");
                MainWindow cwin(tmp.path() + "/cmpA");
                cwin.show();
                cwin.toggleSplit();
                QList<FileView *> views;
                for (FileView *fv : cwin.findChildren<FileView *>())
                    if (fv->isVisible()) views << fv;
                bool ok = views.size() >= 2;
                int count = -1;
                if (ok) {
                    FileView *left = views[0], *right = views[1];
                    left->navigate(tmp.path() + "/cmpA");
                    right->navigate(tmp.path() + "/cmpB");
                    ok = pumpUntil([&] {
                        return left->entryCount() == 2 &&
                               right->entryCount() == 1;
                    }, 5000);
                    left->selectPathsForTest(
                        {tmp.path() + "/cmpA/a1.txt",
                         tmp.path() + "/cmpA/a2.txt"});
                    right->selectPathsForTest(
                        {tmp.path() + "/cmpB/b1.txt"});
                    // Plain Space: this pane only (2). Shift+Space:
                    // union both panes (3).
                    left->focusHovered();
                    auto *canvas =
                        cwin.findChild<MultiFocusCanvas *>();
                    int plain = canvas ? canvas->count() : -1;
                    left->focusHovered(true);
                    count = canvas ? canvas->count() : -1;
                    // Folder pill on every child, no x.
                    auto *chip = cwin.findChild<QLabel *>(
                        "childChip");
                    bool chipOk = chip && chip->isVisible() &&
                        !chip->text().isEmpty() &&
                        !chip->text().contains("×");
                    // F3 split / Ctrl+F3 icons; no split button.
                    bool f3Ok = !cwin.findChild<QPushButton *>(
                        "splitBtn");
                    for (QAction *a : cwin.findChildren<QAction *>()) {
                        if (a->text() == "Split View")
                            f3Ok = f3Ok && a->shortcuts().contains(
                                QKeySequence("F3"));
                        if (a->text() == "Icons")
                            f3Ok = f3Ok && a->shortcut() ==
                                QKeySequence("Ctrl+F3");
                    }
                    // Split active child bottom: vertical splitter.
                    cwin.setSplitLayout(3);
                    bool vertOk = false;
                    for (QSplitter *sp :
                         cwin.findChildren<QSplitter *>())
                        if (sp->orientation() == Qt::Vertical &&
                            sp->count() == 2 &&
                            dynamic_cast<ChildPane *>(sp->widget(0)))
                            vertOk = true;
                    ok = ok && plain == 2 && count == 3 && chipOk &&
                         f3Ok && vertOk;
                    printf("[split-multi] plain=%d union=%d chip=%d "
                           "f3=%d vert=%d\n", plain, count, chipOk,
                           f3Ok, vertOk);
                }
                check(ok, "Space pane-only, Shift+Space union, "
                          "child chip, F3 split, bottom snap");
            }
            // Parent/children: recursive splits, pills on every
            // child, chopped parent label, ghost, exact snap.
            {
                QString hA = tmp.path() + "/parentA";
                QString hB = tmp.path() + "/parentB";
                QString hC = tmp.path() + "/parentC";
                QDir().mkpath(hA); QDir().mkpath(hB);
                QDir().mkpath(hC);
                write(hA + "/a.txt", "a");
                write(hB + "/b.txt", "b");
                write(hC + "/c.txt", "c");
                write(hC + "/.secret", "s");
                MainWindow wwin(hA);
                wwin.resize(1200, 700);
                wwin.show();
                wwin.addTab(hB);
                wwin.addTab(hC);
                auto tabs = wwin.findChildren<QTabWidget *>();
                bool ok = tabs.size() == 1 && tabs[0]->count() == 3;
                if (ok) {
                    QTabWidget *parent = tabs[0];
                    QWidget *pageA = parent->widget(0);
                    QWidget *pageC = parent->widget(2);
                    parent->setCurrentIndex(0);
                    wwin.makeChild(pageA, pageC, 1);
                    auto *ppA = dynamic_cast<ParentPage *>(
                        parent->widget(0));
                    ok = parent->count() == 2 && ppA &&
                         ppA->visibleLeaves().size() == 2;
                    // Parent tab must stay in the strip after a
                    // split (native movable drag hid it until a
                    // tab switch) and manual reorder must work.
                    QCoreApplication::processEvents();
                    bool tabAlive = !parent->tabBar()->isMovable() &&
                        parent->tabBar()->tabRect(0).width() > 0 &&
                        !parent->tabText(0).isEmpty();
                    auto dragTab = [&](int from, int to) {
                        QPoint a = parent->tabBar()
                                       ->tabRect(from).center();
                        QPoint b = parent->tabBar()
                                       ->tabRect(to).center();
                        QMouseEvent pr(QEvent::MouseButtonPress,
                                       QPointF(a), QPointF(a),
                                       Qt::LeftButton, Qt::LeftButton,
                                       Qt::NoModifier);
                        wwin.handlePaneEvent(parent->tabBar(), &pr);
                        QMouseEvent mv(QEvent::MouseMove, QPointF(b),
                                       QPointF(b), Qt::NoButton,
                                       Qt::LeftButton, Qt::NoModifier);
                        wwin.handlePaneEvent(parent->tabBar(), &mv);
                        QMouseEvent rl(QEvent::MouseButtonRelease,
                                       QPointF(b), QPointF(b),
                                       Qt::LeftButton, Qt::NoButton,
                                       Qt::NoModifier);
                        wwin.handlePaneEvent(parent->tabBar(), &rl);
                        QCoreApplication::processEvents();
                    };
                    QWidget *pageB = parent->widget(1);
                    dragTab(1, 0);
                    bool reordered = parent->widget(0) == pageB &&
                                     parent->widget(1) == pageA;
                    dragTab(0, 1); // restore A,B order
                    reordered = reordered &&
                                parent->widget(0) == pageA &&
                                parent->tabBar()->tabRect(0).width() > 0;
                    printf("[parent-tab] alive=%d reorder=%d\n",
                           int(tabAlive), int(reordered));
                    ok = ok && tabAlive && reordered;
                    // Parent B: one child, F3 splits copy.
                    parent->setCurrentIndex(1);
                    QCoreApplication::processEvents();
                    auto *ppB = wwin.currentParent();
                    ok = ok && ppB &&
                         ppB->visibleLeaves().size() == 1;
                    wwin.toggleSplit();
                    ok = ok && ppB->visibleLeaves().size() == 2 &&
                         pumpUntil([&] {
                             return ppB->visibleLeaves()[1]->view
                                        ->dir() == hB;
                         }, 5000);
                    // Back to A: children intact, pills unified.
                    parent->setCurrentIndex(0);
                    QCoreApplication::processEvents();
                    ok = ok && ppA->visibleLeaves().size() == 2 &&
                         ppA->visibleLeaves()[1]->view->dir() == hC;
                    bool within = pumpUntil([&] {
                        QRect pageRect(ppA->mapTo(&wwin, QPoint(0,0)),
                                       ppA->size());
                        ChildPane *leaf = ppA->visibleLeaves()[1];
                        QRect leafRect(leaf->mapTo(&wwin, QPoint(0,0)),
                                       leaf->size());
                        return pageRect.contains(leafRect) &&
                               leafRect.width() < pageRect.width() &&
                               parent->width() > wwin.width() * 9 / 10;
                    }, 5000);
                    ok = ok && within;
                    // Every child: folder pill; C also hidden pill
                    // beside it, same style, no outline.
                    bool pills = pumpUntil([&] {
                        bool all = true, hidden = false;
                        for (ChildPane *leaf : ppA->visibleLeaves()) {
                            all = all && leaf->folderPill->isVisible() &&
                                  !leaf->folderPill->text().isEmpty() &&
                                  leaf->folderPill->styleSheet()
                                      .contains("border:none");
                            if (leaf->view->dir() == hC)
                                hidden = leaf->hiddenPill->isVisible() &&
                                    leaf->hiddenPill->text() ==
                                        "Hidden: 1 files" &&
                                    leaf->hiddenPill->x() >=
                                        leaf->folderPill->x() +
                                        leaf->folderPill->width();
                        }
                        return all && hidden;
                    }, 5000);
                    // Parent label: first chopped +n rest.
                    QString label = parent->tabText(0);
                    bool labelOk = label == "par… +1";
                    // Filter bubble bottom-right, paint btn, no 🧠.
                    FileView *fv = ppA->visibleLeaves()[0]->view;
                    QWidget *bubble = fv->findChild<QWidget *>(
                        "filterBubble");
                    bool bubbleOk = bubble && bubble->isVisible() &&
                        bubble->x() + bubble->width() >= fv->width() - 20 &&
                        bubble->y() > fv->height() / 2 &&
                        bubble->width() < fv->width() &&
                        bubble->styleSheet().contains("rgba(40,40,40,175)") &&
                        !bubble->findChildren<QLabel *>().size() &&
                        fv->paneColorBtn()->parentWidget() == bubble;
                    printf("[filter-bubble] ok=%d label=%s\n",
                           int(bubbleOk), qPrintable(label));
                    ok = ok && bubbleOk;
                    // Selected child highlights parent tab.
                    wwin.activateView(ppA->visibleLeaves()[1]->view);
                    QCoreApplication::processEvents();
                    QRect hr = parent->tabBar()->tabRect(0);
                    QColor hpx = parent->tabBar()->grab().toImage()
                        .pixelColor(hr.left() + 3, hr.center().y());
                    bool highlightOk = parent->currentIndex() == 0 &&
                        hpx == parent->palette().highlight().color();
                    // Persisted tree.
                    wwin.saveSession();
                    bool persisted = false;
                    std::function<bool(const QVariantMap &)> hasC =
                        [&](const QVariantMap &m) {
                            if (m.value("dir").toString() == hC)
                                return true;
                            for (const QVariant &cv :
                                 m.value("children").toList())
                                if (hasC(cv.toMap())) return true;
                            return false;
                        };
                    for (const QVariant &pv :
                         appSettings().value("session/parents")
                             .toList())
                        if (hasC(pv.toMap().value("tree").toMap()))
                            persisted = true;
                    // Snap exact half of child under cursor + ghost.
                    SnapOverlay snap(&wwin);
                    snap.resize(1000, 600);
                    snap.zone = 1;
                    bool exact = snap.zoneRect(1) ==
                                 QRect(502, 0, 498, 600);
                    snap.show();
                    QCoreApplication::processEvents();
                    QImage img = snap.grab().toImage();
                    bool onlyHot = img.pixelColor(900, 300).blue() > 150 &&
                                   img.pixelColor(100, 300).blue() < 150;
                    wwin.showSnap(wwin.mapToGlobal(QPoint(900, 350)),
                                  "parentC");
                    SnapOverlay *liveSnap = nullptr;
                    for (QWidget *w : wwin.findChildren<QWidget *>())
                        if (auto *so = dynamic_cast<SnapOverlay *>(w))
                            if (so != &snap) liveSnap = so;
                    bool ghostOk = liveSnap &&
                        liveSnap->ghostText == "parentC" &&
                        liveSnap->geometry().width() <
                            ppA->width();
                    wwin.hideSnap();
                    printf("[parent] ok=%d within=%d pills=%d label=%s "
                           "highlight=%d persist=%d exact=%d onlyHot=%d "
                           "ghost=%d\n",
                           int(ok), int(within), int(pills),
                           qPrintable(label), int(highlightOk),
                           int(persisted), int(exact), int(onlyHot),
                           int(ghostOk));
                    ok = ok && pills && labelOk && highlightOk &&
                         persisted && exact && onlyHot && ghostOk;
                }
                check(ok, "parent children recursive, pills, label, "
                          "ghost, exact snap");
            }
            // 1 left + 3 stacked right.
            {
                QString rA = tmp.path() + "/stackA";
                QDir().mkpath(rA);
                write(rA + "/a.txt", "a");
                MainWindow rwin(rA);
                rwin.resize(1200, 700);
                rwin.show();
                QCoreApplication::processEvents();
                auto *pp = rwin.currentParent();
                bool ok = pp && pp->visibleLeaves().size() == 1;
                if (ok) {
                    rwin.splitCopy(pp->visibleLeaves()[0], 1);
                    auto leaves = pp->visibleLeaves();
                    rwin.splitCopy(leaves[1], 3);
                    leaves = pp->visibleLeaves();
                    rwin.splitCopy(leaves[2], 3);
                    leaves = pp->visibleLeaves();
                    pumpUntil([&] {
                        return leaves.size() == 4 &&
                               leaves[1]->height() > 100 &&
                             leaves[2]->height() > 100 &&
                             leaves[3]->height() > 100;
                    }, 5000);
                    ok = leaves.size() == 4;
                    if (ok) {
                        QRect left(leaves[0]->mapTo(&rwin, QPoint(0,0)),
                                   leaves[0]->size());
                        QRect r1(leaves[1]->mapTo(&rwin, QPoint(0,0)),
                                 leaves[1]->size());
                        QRect r2(leaves[2]->mapTo(&rwin, QPoint(0,0)),
                                 leaves[2]->size());
                        QRect r3(leaves[3]->mapTo(&rwin, QPoint(0,0)),
                                 leaves[3]->size());
                        ok = left.height() > r1.height() * 2 &&
                             r1.x() == r2.x() && r2.x() == r3.x() &&
                             r1.bottom() < r2.top() + 4 &&
                             r2.bottom() < r3.top() + 4 &&
                             r1.height() > 100 && r2.height() > 100 &&
                             r3.height() > 100;
                        printf("[stack] leaves=%d left=%dx%d right=%d/%d/%d\n",
                               int(leaves.size()), left.width(),
                               left.height(), r1.height(), r2.height(),
                               r3.height());
                    }
                    if (qEnvironmentVariableIsSet("PHOTON_UI_SHOT"))
                        rwin.grab().save(
                            qEnvironmentVariable("PHOTON_UI_SHOT") +
                            "/parent-stack.png");
                }
                check(ok, "recursive split 1 left + 3 stacked right");
            }
            // Self-drag copy split, pills under focus, SVG zoom.
            {
                QString hA = tmp.path() + "/selfA";
                QDir().mkpath(hA);
                write(hA + "/a.txt", "a");
                write(hA + "/t.svg",
                      "<svg xmlns=\"http://www.w3.org/2000/svg\" "
                      "viewBox=\"0 0 100 100\"><rect width=\"100\" "
                      "height=\"100\" fill=\"red\"/></svg>");
                MainWindow swin(hA);
                swin.resize(1200, 700);
                swin.show();
                QCoreApplication::processEvents();
                auto tabs = swin.findChildren<QTabWidget *>();
                QTabWidget *parent = tabs[0];
                swin.moveTabToOtherPane(parent, 0, 1);
                QCoreApplication::processEvents();
                auto *pp = swin.currentParent();
                bool selfCopy = parent->count() == 1 && pp &&
                    pp->visibleLeaves().size() == 2 &&
                    pp->visibleLeaves()[1]->view->dir() == hA;
                SnapOverlay *snap = nullptr;
                for (QWidget *w : swin.findChildren<QWidget *>())
                    if (auto *so = dynamic_cast<SnapOverlay *>(w))
                        snap = so;
                ChildPane *leaf = pp->visibleLeaves()[0];
                bool leafSnap = pumpUntil([&] {
                    QPoint g = leaf->mapToGlobal(
                        QPoint(leaf->width() - 5, leaf->height() / 2));
                    swin.showSnap(g, "selfA");
                    QRect want(leaf->mapTo(&swin, QPoint(0, 0)),
                               leaf->size());
                    return snap && snap->geometry() == want &&
                           snap->zone == 1;
                }, 5000);
                swin.hideSnap();
                swin.focusFile(hA + "/t.svg");
                QCoreApplication::processEvents();
                swin.updatePills();
                bool pillsUnder = swin.focusOverlay()->isVisible();
                for (ChildPane *l : pp->visibleLeaves())
                    pillsUnder = pillsUnder &&
                                 !l->folderPill->isVisible();
                FocusOverlay *fo = swin.focusOverlay();
                for (int i = 0; i < 40; ++i) {
                    QWheelEvent we(QPointF(600, 350),
                                   QPointF(600, 350), QPoint(),
                                   QPoint(0, 120), Qt::NoButton,
                                   Qt::NoModifier, Qt::NoScrollPhase,
                                   false);
                    QCoreApplication::sendEvent(fo, &we);
                }
                bool svgZoom = false;
                for (QLabel *l : fo->findChildren<QLabel *>())
                    if (l->text().endsWith('%') &&
                        l->text().chopped(1).toInt() > 2000)
                        svgZoom = true;
                fo->closeFocus();
                QCoreApplication::processEvents();
                bool pillsBack = true;
                for (ChildPane *l : pp->visibleLeaves())
                    pillsBack = pillsBack && l->folderPill->isVisible();
                printf("[selfsplit] copy=%d leafSnap=%d pills=%d/%d "
                       "svgZoom=%d\n", int(selfCopy), int(leafSnap),
                       int(pillsUnder), int(pillsBack), int(svgZoom));
                check(selfCopy && leafSnap && pillsUnder &&
                          pillsBack && svgZoom,
                      "self copy split, leaf snap, pills under "
                      "focus, svg infinite zoom");
            }
            // Light theme on a dark system palette: every role
            // light (black colour button / dark tooltip bug).
            {
                QVariant savedTheme = appSettings().value("theme");
                QPalette before = qApp->palette();
                QPalette darkSys = before;
                darkSys.setColor(QPalette::Window, QColor(30, 30, 30));
                darkSys.setColor(QPalette::Midlight, QColor(20, 20, 20));
                darkSys.setColor(QPalette::ToolTipBase,
                                 QColor(20, 20, 20));
                darkSys.setColor(QPalette::ToolTipText,
                                 QColor(230, 230, 230));
                qApp->setPalette(darkSys);
                appSettings().setValue("theme", "Light");
                MainWindow twin(tmp.path());
                QPalette pal = qApp->palette();
                bool lightOk =
                    pal.color(QPalette::Midlight).lightness() > 200 &&
                    pal.color(QPalette::ToolTipBase).lightness() > 200 &&
                    pal.color(QPalette::ToolTipText).lightness() < 60 &&
                    qApp->styleSheet().contains(
                        pal.color(QPalette::ToolTipBase).name());
                printf("[light-theme] midlight=%s tooltip=%s/%s ok=%d\n",
                       qPrintable(pal.color(QPalette::Midlight).name()),
                       qPrintable(pal.color(QPalette::ToolTipBase).name()),
                       qPrintable(pal.color(QPalette::ToolTipText).name()),
                       int(lightOk));
                check(lightOk, "light theme complete palette, tooltip");
                if (savedTheme.isValid())
                    appSettings().setValue("theme", savedTheme);
                else
                    appSettings().remove("theme");
                qApp->setPalette(before);
                qApp->setStyleSheet(QString());
            }
            // Disabled Undo paint: dim translucent in both
            // themes, never extra dark. Grab + pixel-check.
            for (int dark = 0; dark <= 1; ++dark) {
                QPalette pal;
                pal.setColor(QPalette::Window,
                             dark ? QColor(32, 32, 36)
                                  : QColor(245, 245, 245));
                pal.setColor(QPalette::WindowText,
                             dark ? QColor(230, 230, 230)
                                  : Qt::black);
                pal.setColor(QPalette::Base, pal.color(QPalette::Window));
                pal.setColor(QPalette::Text,
                             pal.color(QPalette::WindowText));
                pal.setColor(QPalette::Button,
                             pal.color(QPalette::Window));
                pal.setColor(QPalette::ButtonText,
                             pal.color(QPalette::WindowText));
                QMenu menu;
                menu.setPalette(pal);
                QAction *undoA = menu.addAction("Undo");
                undoA->setEnabled(false);
                QAction *openA = menu.addAction("Open");
                menu.show();
                QCoreApplication::processEvents();
                QImage shot = menu.grab().toImage();
                shot.save(QDir::tempPath() +
                          (dark ? "/photon-disabled-dark.png"
                                : "/photon-disabled-light.png"));
                auto rowDist = [&](QAction *a, int *dir) {
                    QRect r = menu.actionGeometry(a);
                    QColor bg = shot.pixelColor(2, r.center().y());
                    int best = 0; *dir = 0;
                    for (int y = r.top(); y <= r.bottom(); ++y)
                        for (int x = 0; x < shot.width(); ++x) {
                            QColor c = shot.pixelColor(x, y);
                            int d = qAbs(c.red() - bg.red()) +
                                    qAbs(c.green() - bg.green()) +
                                    qAbs(c.blue() - bg.blue());
                            if (d > best) {
                                best = d;
                                *dir = c.lightness() -
                                       bg.lightness();
                            }
                        }
                    return best;
                };
                int undoDir = 0, openDir = 0;
                int undoDist = rowDist(undoA, &undoDir);
                int openDist = rowDist(openA, &openDir);
                printf("[disabled-%s] undoDist=%d dir=%d "
                       "openDist=%d dir=%d\n",
                       dark ? "dark" : "light", undoDist, undoDir,
                       openDist, openDir);
                check(undoDist > 40 && undoDist < openDist * 0.75 &&
                      ((undoDir > 0) == (dark != 0)),
                      dark ? "disabled Undo dim translucent dark"
                           : "disabled Undo dim translucent light");
                menu.hide();
            }
            hp.closePreview();
            // Multi-select Space focus: packed grid default,
            // Overlap + bottom fade slider, pan/zoom, mixed
            // image/video, Space closes.
            {
                QString md = tmp.path() + "/multi";
                QDir().mkpath(md);
                QVector<Entry> mentries;
                const QSize dims[] = {{800, 400}, {400, 800},
                                      {600, 600}, {900, 300}};
                const QColor cols[] = {Qt::red, Qt::green,
                                       Qt::blue, Qt::yellow};
                for (int i = 0; i < 4; ++i) {
                    QImage im(dims[i], QImage::Format_RGB32);
                    im.fill(cols[i]);
                    QString fp = md + QString("/m%1.png").arg(i);
                    im.save(fp);
                    Entry e; e.path = fp;
                    e.name = QFileInfo(fp).fileName();
                    e.kind = Kind::Image;
                    mentries.push_back(e);
                }
                Entry ve; ve.path = vid;
                ve.name = QFileInfo(vid).fileName();
                ve.kind = Kind::Video;
                mentries.push_back(ve);
                FocusOverlay fo(&host);
                fo.openMulti(mentries);
                pumpUntil([&] {
                    return fo.multiOpen() &&
                           fo.multiCanvas()->count() == 5;
                }, 5000);
                pumpUntil([] { return false; }, 800); // decodes land
                auto *canvas = fo.multiCanvas();
                bool packed = true;
                for (int i = 0; i < canvas->count(); ++i)
                    for (int j = i + 1; j < canvas->count(); ++j) {
                        QRectF inter = canvas->itemRect(i)
                                           .intersected(
                                               canvas->itemRect(j));
                        if (inter.width() > 1 && inter.height() > 1)
                            packed = false;
                    }
                QPushButton *gridBtn = nullptr, *overBtn = nullptr;
                for (QPushButton *b : fo.findChildren<QPushButton *>()) {
                    if (b->text() == "Grid") gridBtn = b;
                    if (b->text() == "Overlap") overBtn = b;
                }
                auto *fade = fo.findChild<QSlider *>("multiFade");
                bool gridDefault = fo.multiOpen() && !canvas->overlap() &&
                                   gridBtn && gridBtn->isChecked() &&
                                   fade && !fade->isVisible();
                fo.grab().save(QDir::tempPath() +
                               "/photon-multi-grid.png");
                double zoom0 = canvas->zoom();
                QWheelEvent we(QPointF(300, 300), QPointF(300, 300),
                               QPoint(0, 0), QPoint(0, 120),
                               Qt::NoButton, Qt::NoModifier,
                               Qt::NoScrollPhase, false);
                QCoreApplication::sendEvent(canvas, &we);
                bool zoomed = canvas->zoom() > zoom0;
                if (overBtn) overBtn->click();
                QCoreApplication::processEvents();
                bool overlap = canvas->overlap() && fade &&
                               fade->isVisible() &&
                               fade->maximum() == 400;
                if (fade) fade->setValue(150);
                QCoreApplication::processEvents();
                bool faded = qAbs(canvas->fadePos() - 1.5) < 0.01;
                fo.grab().save(QDir::tempPath() +
                               "/photon-multi-overlap.png");
                if (gridBtn) gridBtn->click();
                QCoreApplication::processEvents();
                bool backGrid = !canvas->overlap() && fade &&
                                !fade->isVisible();
                QKeyEvent space(QEvent::KeyPress, Qt::Key_Space,
                                Qt::NoModifier);
                QCoreApplication::sendEvent(&fo, &space);
                printf("[multi] packed=%d grid=%d zoom=%d "
                       "overlap=%d fade=%d back=%d closed=%d\n",
                       int(packed), int(gridDefault), int(zoomed),
                       int(overlap), int(faded), int(backGrid),
                       int(!fo.isOpen()));
                check(packed && gridDefault && zoomed && overlap &&
                      faded && backGrid && !fo.isOpen(),
                      "multi focus packed grid, overlap fade, zoom");
            }
            // Multi pan uses snapshot cache; playing cap honoured
            // with staggered starts (8 videos, cap 3).
            {
                FocusOverlay fo2(&host);
                QVector<Entry> ventries;
                for (int i = 0; i < 8; ++i) {
                    Entry ve; ve.path = vid;
                    ve.name = QFileInfo(vid).fileName();
                    ve.kind = Kind::Video;
                    ventries.push_back(ve);
                }
                int savedCap = g_focusMaxVideos;
                g_focusMaxVideos = 3;
                fo2.openMulti(ventries);
                pumpUntil([&] {
                    return fo2.multiCanvas() &&
                           fo2.multiCanvas()->playingCount() == 3;
                }, 5000);
                pumpUntil([] { return false; }, 600);
                auto *c2 = fo2.multiCanvas();
                int mpvKids = c2 ? int(c2->findChildren<MpvWidget *>()
                                           .size()) : -1;
                bool capOk = c2 && c2->playingCount() == 3 &&
                             mpvKids >= 3 && mpvKids <= 4;
                bool panCache = false, panDone = false;
                if (c2) {
                    QMouseEvent press(QEvent::MouseButtonPress,
                                      QPointF(100, 100), QPointF(100, 100),
                                      Qt::LeftButton, Qt::LeftButton,
                                      Qt::NoModifier);
                    QCoreApplication::sendEvent(c2, &press);
                    QMouseEvent move(QEvent::MouseMove,
                                     QPointF(160, 130), QPointF(160, 130),
                                     Qt::NoButton, Qt::LeftButton,
                                     Qt::NoModifier);
                    QCoreApplication::sendEvent(c2, &move);
                    panCache = c2->panCached();
                    QMouseEvent rel(QEvent::MouseButtonRelease,
                                    QPointF(160, 130), QPointF(160, 130),
                                    Qt::LeftButton, Qt::NoButton,
                                    Qt::NoModifier);
                    QCoreApplication::sendEvent(c2, &rel);
                    panDone = !c2->panCached() &&
                              c2->playingCount() == 3;
                }
                printf("[multi-cap] playing=%d mpv=%d panCache=%d "
                       "panDone=%d\n",
                       c2 ? c2->playingCount() : -1, mpvKids,
                       int(panCache), int(panDone));
                check(capOk && panCache && panDone,
                      "multi cap 3 playing, pan snapshot cache");
                g_focusMaxVideos = savedCap;
                QKeyEvent space2(QEvent::KeyPress, Qt::Key_Space,
                                 Qt::NoModifier);
                QCoreApplication::sendEvent(&fo2, &space2);
            }
            // Split off->on preserves scrollbar place (top entry).
            {
                QString sd = tmp.path() + "/splitmany";
                QDir().mkpath(sd);
                for (int i = 0; i < 200; ++i)
                    write(sd + QString("/f%1.txt")
                                   .arg(i, 3, 10, QChar('0')), "x");
                MainWindow swin(sd);
                swin.resize(1200, 700);
                swin.show();
                FileView *sv = swin.view();
                pumpUntil([&] {
                    return sv && sv->entryCount() >= 200;
                }, 5000);
                QCoreApplication::processEvents();
                FileView::ScrollAnchor want;
                want.index = 80; want.intra = 0; want.offset = 0;
                if (sv) sv->restoreScrollAnchor(want);
                QCoreApplication::processEvents();
                int topBefore = sv ? sv->scrollAnchor().index : -1;
                swin.toggleSplit(); // split on
                pumpUntil([] { return false; }, 400);
                int topSplit = sv ? sv->scrollAnchor().index : -1;
                swin.toggleSplit(); // split off
                pumpUntil([] { return false; }, 400);
                int topBack = sv ? sv->scrollAnchor().index : -1;
                printf("[split-scroll] before=%d split=%d back=%d\n",
                       topBefore, topSplit, topBack);
                check(topBefore >= 64 && qAbs(topSplit - topBefore) <= 16 &&
                      qAbs(topBack - topBefore) <= 16,
                      "split off/on preserves scrollbar place");
            }
        }
        v.navigate(trashFiles);
        pumpUntil([&] { return v.dir() == trashFiles; }, 5000);
        // Conflict: original exists + broken symlink at (2)
        write(trashFiles + "/conf.txt", "new");
        mkTrash("conf.txt", tmp.path() + "/orig/conf.txt");
        write(tmp.path() + "/orig/conf.txt", "old");
        if (::symlink("/nonexistent-target",
                  (tmp.path() + "/orig/conf (2).txt").toUtf8().constData()) != 0) {}
        v.refresh();
        pumpUntil([&] { return v.selectPath(trashFiles + "/conf.txt"); }, 5000);
        v.restoreSel();
        check(QFile::exists(tmp.path() + "/orig/conf (3).txt") &&
              !QFile::exists(trashFiles + "/conf.txt"),
              "restore conflict skips broken-symlink (2) to (3)");
        write(trashFiles + "/.bashrc", "new");
        mkTrash(".bashrc", tmp.path() + "/orig/.bashrc");
        write(tmp.path() + "/orig/.bashrc", "old");
        v.refresh();
        pumpUntil([&] { return v.selectPath(trashFiles + "/.bashrc"); },
                  5000);
        // hidden files may be filtered out of the listing; restore
        // by selection only if visible, else check naming directly
        if (v.selectPath(trashFiles + "/.bashrc")) {
            v.restoreSel();
            check(QFile::exists(tmp.path() + "/orig/.bashrc (2)"),
                  "restore conflict hidden file keeps dot name");
        } else {
            printf("[trash] .bashrc hidden from listing, naming unprobed\n");
            check(autoRename(tmp.path() + "/orig/.bashrc") ==
                      tmp.path() + "/orig/.bashrc (2)",
                  "autoRename hidden file keeps dot name");
        }
        // Parent deleted -> recreated; dir tree restores
        QDir().mkpath(trashFiles + "/tree/sub");
        write(trashFiles + "/tree/sub/leaf.txt", "leaf");
        mkTrash("tree", tmp.path() + "/gone/deep/tree");
        v.refresh();
        pumpUntil([&] { return v.selectPath(trashFiles + "/tree"); }, 5000);
        v.restoreSel();
        check(QFile::exists(tmp.path() + "/gone/deep/tree/sub/leaf.txt"),
              "restore recreates deleted parent, tree intact");
        // Parent is now a file: fail, keep item + info
        write(tmp.path() + "/blocker", "file");
        write(trashFiles + "/blocked.txt", "b");
        mkTrash("blocked.txt", tmp.path() + "/blocker/blocked.txt");
        v.refresh();
        pumpUntil([&] { return v.selectPath(trashFiles + "/blocked.txt"); },
                  5000);
        v.restoreSel();
        check(QFile::exists(trashFiles + "/blocked.txt") &&
              QFile::exists(trashInfo + "/blocked.txt.trashinfo"),
              "restore under a file fails, item+info kept");
        // Orphan restore: stays put
        v.refresh();
        pumpUntil([&] { return v.selectPath(trashFiles + "/orphan.txt"); },
                  5000);
        v.restoreSel();
        check(QFile::exists(trashFiles + "/orphan.txt"),
              "orphan restore leaves item in Trash");
        // Delete permanently removes info; cancel keeps both
        write(trashFiles + "/del.txt", "d");
        mkTrash("del.txt", tmp.path() + "/orig/del.txt");
        v.refresh();
        pumpUntil([&] { return v.selectPath(trashFiles + "/del.txt"); }, 5000);
        answerBox(QMessageBox::No);
        v.deleteSel();
        check(QFile::exists(trashFiles + "/del.txt"),
              "delete-permanently cancel keeps item");
        answerBox(QMessageBox::Yes);
        v.deleteSel();
        check(!QFile::exists(trashFiles + "/del.txt") &&
              !QFile::exists(trashInfo + "/del.txt.trashinfo"),
              "delete-permanently removes item and info");
        // Del inside a trashed subfolder: permanent, not re-trash
        QDir().mkpath(trashFiles + "/subtrash");
        write(trashFiles + "/subtrash/inner.txt", "i");
        mkTrash("subtrash", tmp.path() + "/orig/subtrash");
        v.navigate(trashFiles + "/subtrash");
        pumpUntil([&] {
            return v.dir() == trashFiles + "/subtrash" &&
                   v.selectPath(trashFiles + "/subtrash/inner.txt");
        }, 5000);
        QKeyEvent delKey(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
        answerBox(QMessageBox::No);
        QApplication::sendEvent(&v, &delKey);
        pumpUntil([] { return false; }, 300);
        check(QFile::exists(trashFiles + "/subtrash/inner.txt"),
              "Del in trashed subfolder asks confirm, cancel keeps");
        v.selectPath(trashFiles + "/subtrash/inner.txt");
        answerBox(QMessageBox::Yes);
        QApplication::sendEvent(&v, &delKey);
        pumpUntil([] { return false; }, 300);
        printf("[trash] xdg trash after Del: %s\n",
               qPrintable(QDir(xdg + "/Trash/files").entryList(
                   QDir::AllEntries | QDir::NoDotAndDotDot).join(",")));
        check(!QFile::exists(trashFiles + "/subtrash/inner.txt") &&
              !QFile::exists(trashFiles + "/inner.txt") &&
              !QFile::exists(xdg + "/Trash/files/inner.txt"),
              "Del in trashed subfolder deletes, not re-trashes to root");
        v.goUp();
        pumpUntil([&] { return v.dir() == trashFiles; }, 5000);
        check(v.dir() == trashFiles, "go-up from trashed subfolder to Trash");
        // Paste into Trash root: refused (would orphan)
        write(tmp.path() + "/paste-me.txt", "p");
        auto *mime = new QMimeData;
        mime->setUrls({QUrl::fromLocalFile(tmp.path() + "/paste-me.txt")});
        QGuiApplication::clipboard()->setMimeData(mime);
        QKeyEvent pasteKey(QEvent::KeyPress, Qt::Key_V,
                           Qt::ControlModifier);
        QApplication::sendEvent(&v, &pasteKey);
        pumpUntil([] { return false; }, 500);
        check(!QFile::exists(trashFiles + "/paste-me.txt") &&
              QFile::exists(tmp.path() + "/paste-me.txt"),
              "paste into Trash refused");
        // Cut from Trash + paste elsewhere: info must not orphan
        write(trashFiles + "/cutme.txt", "c");
        mkTrash("cutme.txt", tmp.path() + "/orig/cutme.txt");
        v.refresh();
        pumpUntil([&] { return v.selectPath(trashFiles + "/cutme.txt"); },
                  5000);
        QKeyEvent cutKey(QEvent::KeyPress, Qt::Key_X, Qt::ControlModifier);
        QApplication::sendEvent(&v, &cutKey);
        QString cutDest = tmp.path() + "/cutdest";
        QDir().mkpath(cutDest);
        v.navigate(cutDest);
        pumpUntil([&] { return v.dir() == cutDest; }, 5000);
        QApplication::sendEvent(&v, &pasteKey);
        pumpUntil([&] { return QFile::exists(cutDest + "/cutme.txt"); },
                  5000);
        check(QFile::exists(cutDest + "/cutme.txt") &&
              !QFile::exists(trashInfo + "/cutme.txt.trashinfo"),
              "cut out of Trash removes info");
        undoLastTransfer();
        check(QFile::exists(trashFiles + "/cutme.txt") &&
              FileView::trashOrig(trashFiles + "/cutme.txt") ==
                  cutDest + "/cutme.txt",
              "undo cut back into Trash recreates info");
        v.navigate(trashFiles);
        pumpUntil([&] { return v.dir() == trashFiles; }, 5000);
        // Browsing Trash writes no sidecar packs
        QImage im(320, 240, QImage::Format_RGB32); im.fill(Qt::red);
        im.save(trashFiles + "/pic.png");
        mkTrash("pic.png", tmp.path() + "/orig/pic.png");
        QDir().mkpath(trashFiles + "/imgdir");
        im.save(trashFiles + "/imgdir/one.png");
        mkTrash("imgdir", tmp.path() + "/orig/imgdir");
        v.refresh();
        pumpUntil([&] { return v.loadedThumbCount() > 0; }, 10000);
        pumpUntil([] { return false; }, 1500); // deferred montage + appends
        check(!QFile::exists(trashFiles + "/.photon.pack") &&
              !QFile::exists(trashFiles + "/.previews.pack") &&
              !QFile::exists(trashFiles + "/imgdir/.photon.pack") &&
              !QFile::exists(trashFiles + "/imgdir/.previews.pack"),
              "browsing Trash writes no .photon.pack");
        // Empty Trash: symlink target safe, orphan info + pack + socket swept
        if (::symlink(outside.toUtf8().constData(),
                  (trashFiles + "/link2").toUtf8().constData()) != 0) {}
        mkTrash("link2", tmp.path() + "/orig/link2");
        write(trashInfo + "/ghost.txt.trashinfo",
              "[Trash Info]\nPath=/nowhere/ghost.txt\n");
        write(trashFiles + "/.photon.pack", "junk");
        int sfd2 = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (sfd2 >= 0) {
            sockaddr_un addr{};
            addr.sun_family = AF_UNIX;
            QByteArray sp = QFile::encodeName(trashFiles + "/sock");
            if (sp.size() < int(sizeof(addr.sun_path))) {
                memcpy(addr.sun_path, sp.constData(), size_t(sp.size() + 1));
                ::bind(sfd2, reinterpret_cast<sockaddr *>(&addr),
                       sizeof(addr));
            }
        }
        answerBox(QMessageBox::No);
        v.emptyTrashNow();
        check(QFile::exists(trashFiles + "/pic.png"),
              "empty-trash cancel keeps items");
        answerBox(QMessageBox::Yes);
        v.emptyTrashNow();
        pumpUntil([] { return false; }, 300);
        QStringList leftFiles = QDir(trashFiles).entryList(
            QDir::AllEntries | QDir::Hidden | QDir::System |
            QDir::NoDotAndDotDot);
        QStringList leftInfo = QDir(trashInfo).entryList(
            QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
        printf("[trash] after empty files=%s info=%s\n",
               qPrintable(leftFiles.join(",")),
               qPrintable(leftInfo.join(",")));
        check(leftFiles.isEmpty() && leftInfo.isEmpty() &&
              QFile::exists(outside + "/precious.txt"),
              "empty Trash sweeps files+info+pack+socket, target intact");
        if (sfd2 >= 0) ::close(sfd2);
        v.goUp();
        pumpUntil([&] { return v.dir() == QDir::homePath(); }, 5000);
        check(v.dir() == QDir::homePath(), "go-up from Trash to Home");
        qunsetenv("XDG_DATA_HOME");

        // Listing cache: external change in a closed folder must
        // show on re-enter (300s cache + dir mtime validation)
        QString bdir = tmp.path() + "/bdir", other = tmp.path() + "/other";
        QDir().mkpath(bdir); QDir().mkpath(other);
        write(bdir + "/one.zzq", "1");
        v.navigate(bdir);
        pumpUntil([&] { return v.dir() == bdir && v.entryCount() == 1; },
                  5000);
        v.navigate(other);
        pumpUntil([&] { return v.dir() == other; }, 5000);
        write(bdir + "/two.zzq", "2");
        v.navigate(bdir);
        bool freshListing = pumpUntil(
            [&] { return v.dir() == bdir && v.entryCount() == 2; }, 1500);
        printf("[listing] re-enter entries=%d\n", v.entryCount());
        check(freshListing,
              "re-enter folder sees external add (listing cache validated)");
        // Count cache: external add inside subfolder, re-enter
        QString cdir = tmp.path() + "/cdir";
        QDir().mkpath(cdir + "/sub");
        write(cdir + "/sub/a.txt", "a");
        v.navigate(cdir);
        bool counted = pumpUntil(
            [&] { return v.entryDirCount(cdir + "/sub") == 1; }, 10000);
        v.navigate(other);
        pumpUntil([&] { return v.dir() == other; }, 5000);
        write(cdir + "/sub/b.txt", "b");
        write(cdir + "/sub/c.txt", "c");
        v.navigate(cdir);
        bool recounted = pumpUntil(
            [&] { return v.entryDirCount(cdir + "/sub") == 3; }, 10000);
        check(counted && recounted,
              "folder count refreshes after external adds (count cache validated)");
        // Deferred folder work still lands; rapid away/back safe
        QString mdir = tmp.path() + "/mdir";
        QDir().mkpath(mdir + "/pics");
        QImage pim(160, 120, QImage::Format_RGB32); pim.fill(Qt::blue);
        pim.save(mdir + "/pics/p1.png"); pim.save(mdir + "/pics/p2.png");
        v.navigate(mdir);
        pumpUntil([&] { return v.dir() == mdir; }, 5000);
        v.navigate(other);
        v.navigate(mdir);
        bool montage = pumpUntil(
            [&] { return v.dir() == mdir && v.loadedThumbCount() > 0; },
            10000);
        check(montage, "deferred montage lands after rapid away/back");

        // Hover transform must not crush to cell size (prescale ship)
        QString hdir = tmp.path() + "/hdir";
        QDir().mkpath(hdir);
        QImage chk(1600, 1200, QImage::Format_RGB32);
        for (int y = 0; y < 1200; ++y)
            for (int x = 0; x < 1600; ++x)
                chk.setPixel(x, y, ((x / 4 + y / 4) % 2) ? 0xffffff
                                                          : 0x000000);
        chk.save(hdir + "/chk.png");
        bool savedFill2 = g_previewFill; g_previewFill = false;
        v.navigate(hdir);
        pumpUntil([&] { return v.dir() == hdir && v.entryCount() == 1; },
                  5000);
        bool sharp = false;
        bool hpOk = false;
        // Decode async + stray synthetic modifier/scroll events
        // from earlier sections can close the first hover:
        // re-hover until it sticks.
        for (int tries = 0; tries < 20 && !v.previewPtr()->isVisible();
             ++tries) {
            hpOk = v.hoverPath(hdir + "/chk.png");
            pumpUntil([&] { return v.previewPtr()->isVisible(); },
                      500);
        }
        if (hpOk && v.previewPtr()->isVisible()) {
            pumpUntil([&] {
                QImage s = v.previewPtr()->grab().toImage();
                return s.width() > 300;
            }, 10000);
            v.previewKey(Qt::Key_Q); // flip: applyImageTransform
            pumpUntil([] { return false; }, 400);
            QImage s = v.previewPtr()->grab().toImage();
            int mn = 255, mx = 0;
            for (int x = s.width() / 4; x < 3 * s.width() / 4; ++x) {
                int g = qGray(s.pixel(x, s.height() / 2));
                mn = qMin(mn, g); mx = qMax(mx, g);
            }
            printf("[hover-flip] size=%dx%d grey %d..%d\n",
                   s.width(), s.height(), mn, mx);
            sharp = s.width() > 300 && mn < 40 && mx > 215;
            v.previewPtr()->closePreview();
        }
        g_previewFill = savedFill2;
        check(sharp, "hover Q flip keeps full-res image (no cell prescale)");

        // New Tab opens Documents, falls back Home when missing
        {
            MainWindow win(tmp.path());
            win.show();
            pumpUntil([] { return false; }, 300);
            auto tabDirs = [&] {
                QStringList ds;
                for (FileView *fv : win.findChildren<FileView *>())
                    ds << fv->dir();
                return ds;
            };
            QKeyEvent ct(QEvent::KeyPress, Qt::Key_T, Qt::ControlModifier);
            QApplication::sendEvent(&win, &ct);
            pumpUntil([] { return false; }, 500);
            QString docs = QStandardPaths::writableLocation(
                QStandardPaths::DocumentsLocation);
            QString expect = QFileInfo(docs).isDir() ? docs
                             : QFileInfo(QDir::homePath() + "/Documents").isDir()
                                   ? QDir::homePath() + "/Documents"
                                   : QDir::homePath();
            printf("[newtab] expect=%s tabs=%s\n", qPrintable(expect),
                   qPrintable(tabDirs().join(" | ")));
            check(tabDirs().contains(expect),
                  "Ctrl+T opens Documents (Home fallback)");
        }
    }

    // ---- Dec 28 audit probes (Dec 27 ships, second round) ----
    {
        auto pumpUntil = [](auto pred, int ms) {
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                if (pred()) return true;
                QThread::msleep(5);
            }
            return pred();
        };
        auto answerBox = [](QMessageBox::StandardButton btn) {
            QTimer::singleShot(80, [btn] {
                for (QWidget *w : QApplication::topLevelWidgets())
                    if (auto *mb = qobject_cast<QMessageBox *>(w))
                        if (auto *b = mb->button(btn)) b->click();
            });
        };
        const QString xdg = tmp.path() + "/xdg2";
        qputenv("XDG_DATA_HOME", xdg.toUtf8());
        const QString trashFiles = FileView::trashFilesDir();
        const QString trashInfo = QDir::cleanPath(trashFiles + "/../info");
        QDir().mkpath(trashFiles); QDir().mkpath(trashInfo);
        auto mkTrash = [&](const QString &name, const QString &orig) {
            write(trashInfo + "/" + name + ".trashinfo",
                  "[Trash Info]\nPath=" +
                  QUrl::toPercentEncoding(orig, "/") +
                  "\nDeletionDate=2026-12-28T00:00:00\n");
        };
        QWidget host; host.resize(1200, 600); host.show();
        FileView v(&host); v.setGeometry(0, 0, 1200, 600); v.show();

        // Trashed dotfiles must be visible/restorable with hidden off
        write(trashFiles + "/.bashrc", "new");
        mkTrash(".bashrc", tmp.path() + "/orig2/.bashrc");
        QDir().mkpath(trashFiles + "/.hiddendir");
        write(trashFiles + "/.hiddendir/inner.txt", "i");
        mkTrash(".hiddendir", tmp.path() + "/orig2/.hiddendir");
        v.navigate(trashFiles);
        bool dotVisible = pumpUntil([&] {
            return v.dir() == trashFiles &&
                   v.selectPath(trashFiles + "/.bashrc");
        }, 5000);
        printf("[audit] trashed .bashrc visible=%d entries=%d\n",
               int(dotVisible), v.entryCount());
        check(dotVisible, "trashed dotfile visible in Trash (hidden off)");
        if (dotVisible) {
            v.restoreSel();
            check(QFile::exists(tmp.path() + "/orig2/.bashrc"),
                  "trashed dotfile restores");
        }
        check(pumpUntil([&] {
                  return v.selectPath(trashFiles + "/.hiddendir");
              }, 5000),
              "trashed dotfolder visible in Trash (hidden off)");

        // Multi-select restore, both claiming the same original
        write(trashFiles + "/dup1.txt", "one");
        write(trashFiles + "/dup2.txt", "two");
        mkTrash("dup1.txt", tmp.path() + "/orig2/dup.txt");
        mkTrash("dup2.txt", tmp.path() + "/orig2/dup.txt");
        v.refresh();
        pumpUntil([&] { return v.selectPath(trashFiles + "/dup2.txt"); },
                  5000);
        v.selectPathsForTest({trashFiles + "/dup1.txt",
                              trashFiles + "/dup2.txt"});
        v.restoreSel();
        check(QFile::exists(tmp.path() + "/orig2/dup.txt") &&
              QFile::exists(tmp.path() + "/orig2/dup (2).txt") &&
              !QFile::exists(trashInfo + "/dup1.txt.trashinfo") &&
              !QFile::exists(trashInfo + "/dup2.txt.trashinfo"),
              "multi restore same original keeps both, infos gone");

        // Filter inside Trash, restore the filtered item
        write(trashFiles + "/filterme.txt", "f");
        mkTrash("filterme.txt", tmp.path() + "/orig2/filterme.txt");
        write(trashFiles + "/other.txt", "o");
        mkTrash("other.txt", tmp.path() + "/orig2/other.txt");
        v.refresh();
        pumpUntil([&] { return v.selectPath(trashFiles + "/filterme.txt"); },
                  5000);
        v.setFilter("filterme");
        pumpUntil([&] { return v.entryCount() == 1; }, 5000);
        bool filt = v.entryCount() == 1 &&
                    v.selectPath(trashFiles + "/filterme.txt");
        if (filt) v.restoreSel();
        v.setFilter("");
        check(filt && QFile::exists(tmp.path() + "/orig2/filterme.txt"),
              "filter in Trash + restore filtered item");

        // Relative Path= resolves from the trash dir's parent
        write(trashFiles + "/rel.txt", "r");
        write(trashInfo + "/rel.txt.trashinfo",
              "[Trash Info]\nPath=orig2/rel.txt\n"
              "DeletionDate=2026-12-28T00:00:00\n");
        printf("[audit] relative Path -> %s\n",
               qPrintable(FileView::trashOrig(trashFiles + "/rel.txt")));
        check(FileView::trashOrig(trashFiles + "/rel.txt") ==
                  xdg + "/orig2/rel.txt",
              "relative trashinfo Path from trash parent dir");

        // External trash change while viewing Trash (watcher)
        v.refresh();
        pumpUntil([&] { return v.dir() == trashFiles; }, 5000);
        write(trashFiles + "/external.txt", "e");
        mkTrash("external.txt", tmp.path() + "/orig2/external.txt");
        check(pumpUntil([&] {
                  return v.selectPath(trashFiles + "/external.txt");
              }, 5000),
              "external add to Trash appears while viewing");

        // Trash entered via symlink is still Trash
        QString link = tmp.path() + "/trashlink";
        if (::symlink(trashFiles.toUtf8().constData(),
                      link.toUtf8().constData()) != 0) {}
        v.navigate(link);
        pumpUntil([&] { return v.dir() == link; }, 5000);
        printf("[audit] via symlink dir=%s isInTrash=%d\n",
               qPrintable(v.dir()), int(FileView::isInTrash(v.dir())));
        check(FileView::isInTrash(v.dir()),
              "Trash via symlink recognised as Trash");
        write(trashFiles + "/viadel.txt", "d");
        mkTrash("viadel.txt", tmp.path() + "/orig2/viadel.txt");
        v.refresh();
        pumpUntil([&] { return v.selectPath(link + "/viadel.txt"); },
                  5000);
        QKeyEvent delKey(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
        answerBox(QMessageBox::No);
        QApplication::sendEvent(&v, &delKey);
        pumpUntil([] { return false; }, 400);
        check(QFile::exists(trashFiles + "/viadel.txt"),
              "Del in symlinked Trash asks confirm, cancel keeps");
        write(tmp.path() + "/paste2.txt", "p");
        auto *mime = new QMimeData;
        mime->setUrls({QUrl::fromLocalFile(tmp.path() + "/paste2.txt")});
        QGuiApplication::clipboard()->setMimeData(mime);
        QKeyEvent pasteKey(QEvent::KeyPress, Qt::Key_V,
                           Qt::ControlModifier);
        QApplication::sendEvent(&v, &pasteKey);
        pumpUntil([] { return false; }, 500);
        check(!QFile::exists(trashFiles + "/paste2.txt"),
              "paste into symlinked Trash refused");

        write(trashFiles + "/evil.txt", "e");
        write(trashInfo + "/evil.txt.trashinfo",
              "[Trash Info]\nPath=" + (link + "/evil.txt").toUtf8() +
              "\nDeletionDate=2026-12-28T00:00:00\n");
        check(FileView::trashOrig(trashFiles + "/evil.txt").isEmpty(),
              "restore target via symlink into Trash refused");

        // Split: Trash in both panes, restore in one, other follows
        FileView v2(&host); v2.setGeometry(0, 0, 600, 600); v2.show();
        v.navigate(trashFiles); v2.navigate(trashFiles);
        pumpUntil([&] {
            return v.selectPath(trashFiles + "/other.txt") &&
                   v2.selectPath(trashFiles + "/other.txt");
        }, 5000);
        v.restoreSel();
        check(pumpUntil([&] {
                  return !v2.selectPath(trashFiles + "/other.txt");
              }, 5000),
              "second Trash pane follows restore in first");

        // Empty Trash with read-only tree
        QDir().mkpath(trashFiles + "/rodir");
        write(trashFiles + "/rodir/ro.txt", "ro");
        mkTrash("rodir", tmp.path() + "/orig2/rodir");
        ::chmod((trashFiles + "/rodir/ro.txt").toUtf8().constData(), 0444);
        ::chmod((trashFiles + "/rodir").toUtf8().constData(), 0555);
        answerBox(QMessageBox::Yes);
        v.emptyTrashNow();
        pumpUntil([] { return false; }, 500);
        QStringList left = QDir(trashFiles).entryList(
            QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
        printf("[audit] after empty left=%s\n",
               qPrintable(left.join(",")));
        check(left.isEmpty(), "empty Trash removes read-only tree");
        qunsetenv("XDG_DATA_HOME");

        // In-place edit while staying in folder (watcher path)
        QString sdir = tmp.path() + "/sdir", odir = tmp.path() + "/odir";
        QDir().mkpath(sdir); QDir().mkpath(odir);
        write(sdir + "/edit.zzq", "1");
        v.navigate(sdir);
        pumpUntil([&] { return v.entrySize(sdir + "/edit.zzq") == 1; },
                  5000);
        write(sdir + "/edit.zzq", QByteArray(100, 'x'));
        pumpUntil([] { return false; }, 2500);
        printf("[audit] in-place edit pre-activation size=%lld active=%d\n",
               (long long)v.entrySize(sdir + "/edit.zzq"),
               int(host.isActiveWindow()));
        QEvent act(QEvent::ActivationChange);
        QApplication::sendEvent(&v, &act);
        bool stayed = pumpUntil(
            [&] { return v.entrySize(sdir + "/edit.zzq") == 100; }, 5000);
        printf("[audit] in-place edit while open size=%lld\n",
               (long long)v.entrySize(sdir + "/edit.zzq"));
        check(stayed, "in-place edit + window reactivation refreshes size");

        // In-place edit while folder closed, then re-enter
        v.navigate(odir);
        pumpUntil([&] { return v.dir() == odir; }, 5000);
        write(sdir + "/edit.zzq", QByteArray(200, 'y'));
        pumpUntil([] { return false; }, 2500);
        v.navigate(sdir);
        bool reentered = pumpUntil(
            [&] { return v.entrySize(sdir + "/edit.zzq") == 200; }, 5000);
        printf("[audit] in-place edit + re-enter size=%lld\n",
               (long long)v.entrySize(sdir + "/edit.zzq"));
        check(reentered,
              "re-enter sees in-place edit made while away");

        // Selection survives a same-folder reload (watcher/SWR)
        write(sdir + "/aaa.zzq", "a");
        v.refresh();
        pumpUntil([&] { return v.selectPath(sdir + "/edit.zzq"); }, 5000);
        write(sdir + "/zzz.zzq", "z");
        pumpUntil([&] { return v.selectPath(sdir + "/zzz.zzq"); }, 5000);
        // watcher reload landed; selection was edit.zzq before it,
        // selectPath above moved it -- re-probe cleanly:
        v.selectPath(sdir + "/edit.zzq");
        write(sdir + "/yyy.zzq", "y");
        pumpUntil([&] { return v.entryCount() >= 4; }, 5000);
        pumpUntil([] { return false; }, 600);
        check(v.selectedPathsForTest() == QStringList{sdir + "/edit.zzq"},
              "selection survives watcher reload");

        // Deep count change (recorded, cosmetic label tradeoff)
        QString cdir = tmp.path() + "/cdir2";
        QDir().mkpath(cdir + "/sub/inner");
        write(cdir + "/sub/inner/a.txt", "a");
        v.navigate(cdir);
        pumpUntil([&] { return v.entryDirCount(cdir + "/sub") == 1; },
                  10000);
        v.navigate(odir);
        pumpUntil([&] { return v.dir() == odir; }, 5000);
        write(cdir + "/sub/inner/b.txt", "b");
        write(cdir + "/sub/inner/c.txt", "c");
        pumpUntil([] { return false; }, 2500);
        v.navigate(cdir);
        pumpUntil([] { return false; }, 3000);
        bool deepCount = pumpUntil(
            [&] { return v.entryDirCount(cdir + "/sub") == 3; }, 10000);
        printf("[audit] deep count after re-enter=%lld (true 3)\n",
               (long long)v.entryDirCount(cdir + "/sub"));
        check(deepCount, "deep count refreshes on re-enter validate");

        // Subfolder internal change: entry mtime/montage on re-enter
        QString mdir = tmp.path() + "/mdir2";
        QDir().mkpath(mdir + "/pics");
        write(mdir + "/.photon.pack", "");
        QImage pim(160, 120, QImage::Format_RGB32); pim.fill(Qt::red);
        pim.save(mdir + "/pics/p1.png");
        v.navigate(mdir);
        pumpUntil([&] { return v.loadedThumbCount() > 0; }, 10000);
        qint64 picsMtime = v.entryMtime(mdir + "/pics");
        v.navigate(odir);
        pumpUntil([&] { return v.dir() == odir; }, 5000);
        pumpUntil([] { return false; }, 1100); // cross 1s mtime grain
        pim.fill(Qt::blue);
        pim.save(mdir + "/pics/p2.png");
        qint64 trueMtime =
            QFileInfo(mdir + "/pics").lastModified().toSecsSinceEpoch();
        pumpUntil([] { return false; }, 2500);
        v.navigate(mdir);
        bool montageFresh = pumpUntil(
            [&] { return v.entryMtime(mdir + "/pics") == trueMtime; },
            5000);
        printf("[audit] pics mtime entry=%lld true=%lld was=%lld\n",
               (long long)v.entryMtime(mdir + "/pics"),
               (long long)trueMtime, (long long)picsMtime);
        check(montageFresh,
              "re-enter sees subfolder change (montage can refresh)");

        // Listing cache key collision: "x" vs sibling "x|hf"
        QString xdir = tmp.path() + "/x", xhf = tmp.path() + "/x|hf";
        QDir().mkpath(xdir); QDir().mkpath(xhf);
        write(xdir + "/a.zzq", "a");
        write(xhf + "/b.zzq", "b"); write(xhf + "/c.zzq", "c");
        struct timespec ts[2] = {{1700000000, 0}, {1700000000, 0}};
        ::utimensat(AT_FDCWD, xdir.toUtf8().constData(), ts, 0);
        ::utimensat(AT_FDCWD, xhf.toUtf8().constData(), ts, 0);
        v.navigate(xhf);
        pumpUntil([&] { return v.dir() == xhf && v.entryCount() == 2; },
                  5000);
        v.navigate(xdir);
        pumpUntil([&] { return v.dir() == xdir && v.entryCount() == 1; },
                  5000);
        v.setShowHiddenFiles(true);
        bool noCollision = pumpUntil(
            [&] { return v.selectPath(xdir + "/a.zzq"); }, 3000);
        printf("[audit] x|hf collision entries=%d xmtime=%lld xhfmtime=%lld\n",
               v.entryCount(),
               (long long)QFileInfo(xdir).lastModified().toMSecsSinceEpoch(),
               (long long)QFileInfo(xhf).lastModified().toMSecsSinceEpoch());
        check(noCollision && v.entryCount() == 1,
              "listing cache: x hidden-variant != sibling x|hf");
        v.setShowHiddenFiles(false);
        // Hidden: Settings default applies to folders never manually
        // set; per-folder manual override (xdir=false above) keeps.
        {
            bool savedDef = g_hiddenFilesDefault;
            g_hiddenFilesDefault = true;
            v.navigate(xhf);
            pumpUntil([&] { return v.dir() == xhf; }, 5000);
            bool defApplied = v.showHiddenFiles();
            v.navigate(xdir);
            pumpUntil([&] { return v.dir() == xdir; }, 5000);
            bool overrideKept = !v.showHiddenFiles();
            printf("[hidden] default=%d override=%d\n",
                   int(defApplied), int(overrideKept));
            check(defApplied && overrideKept,
                  "hidden default vs per-folder manual override");
            g_hiddenFilesDefault = savedDef;
        }

        // Names-first listing: big folder paints from readdir,
        // stat backfill merges, size sort + filter + hidden exact.
        {
            QString nd = tmp.path() + "/namesfirst";
            QDir().mkpath(nd + "/subdir");
            for (int i = 0; i < 300; ++i)
                write(nd + QString("/f%1.zzq").arg(i, 3, 10, QChar('0')),
                      QByteArray(i + 1, 'x'));
            write(nd + "/.secret.zzq", "s");
            QFile::link(nd + "/subdir", nd + "/linkdir");
            qputenv("PHOTON_NAMES_FIRST_MIN", "50");
            v.setSortModeForTest(4, true); // SizeBig
            v.navigate(nd);
            bool landed = pumpUntil(
                [&] { return v.dir() == nd && v.entryCount() == 302; },
                5000);
            bool backfilled = pumpUntil(
                [&] { return !v.statPending() &&
                             v.entrySize(nd + "/f299.zzq") == 300; },
                10000);
            const auto &snap = v.entriesSnapshot();
            bool sorted = snap.size() == 302 && snap[0].isDir &&
                snap[1].isDir && snap[2].name == "f299.zzq" &&
                snap[2].statKnown;
            bool hiddenOk = v.hiddenDotCount() >= 1;
            v.setFilter("f299");
            bool filtered = pumpUntil(
                [&] { return v.entryCount() == 1; }, 5000);
            v.setFilter("");
            pumpUntil([&] { return v.entryCount() == 302; }, 5000);
            printf("[names-first] landed=%d backfilled=%d sorted=%d "
                   "hidden=%d filtered=%d\n",
                   int(landed), int(backfilled), int(sorted),
                   int(hiddenOk), int(filtered));
            check(landed && backfilled && sorted && hiddenOk && filtered,
                  "names-first: backfill, size sort, hidden, filter");
            // Audit: in-place edit + filter-active reload. Carried
            // size must re-stat (was trusted forever), and entries
            // filtered out of m_entries must still backfill (were
            // stranded placeholder 0/0, then cached as such).
            write(nd + "/f010.zzq", QByteArray(999, 'y'));
            v.setFilter("f299");
            v.refresh();
            pumpUntil([&] { return v.entryCount() == 1 &&
                                   !v.statPending(); }, 10000);
            v.setFilter("");
            pumpUntil([&] { return v.entryCount() == 302; }, 5000);
            bool allKnown = true;
            for (const Entry &e : v.entriesSnapshot())
                if (!e.statKnown) allKnown = false;
            printf("[names-first-audit] f010=%lld f000=%lld known=%d\n",
                   (long long)v.entrySize(nd + "/f010.zzq"),
                   (long long)v.entrySize(nd + "/f000.zzq"),
                   int(allKnown));
            check(v.entrySize(nd + "/f010.zzq") == 999 &&
                      v.entrySize(nd + "/f000.zzq") == 1 && allKnown,
                  "names-first: edit re-statted, filtered-out backfilled");
            qputenv("PHOTON_NAMES_FIRST_MIN", "2000");
            v.setSortModeForTest(0, true); // Name
        }

        // Pinboard with a missing item: opens (async stat), no hang,
        // relink is one bounded walk on its own pool.
        {
            QString pbDir = tmp.path() + "/pinboards";
            qputenv("PHOTON_PINBOARD_DIR", pbDir.toUtf8());
            QJsonArray items;
            QJsonObject ok; ok["path"] = xdir + "/a.zzq";
            ok["size"] = QFileInfo(xdir + "/a.zzq").size();
            ok["sha256"] = fileSha256(xdir + "/a.zzq");
            QJsonObject gone; gone["path"] = tmp.path() + "/nope/gone.zzq";
            gone["size"] = 12345; gone["sha256"] = "deadbeef";
            items.append(ok); items.append(gone);
            savePinboard(items, "default");
            v.openPinboard("default");
            bool pbOk = pumpUntil(
                [&] { return v.pinboardName() == "default" &&
                             v.entryCount() == 1; }, 5000);
            printf("[pinboard] opened=%d entries=%d\n",
                   int(pbOk), v.entryCount());
            check(pbOk, "pinboard opens with missing item, no hang");
            savePinboard(QJsonArray{QJsonObject{{"path", tmp.path() + "/named-a.txt"}}}, "work");
            pinboardMoved(tmp.path() + "/named-a.txt", tmp.path() + "/named-b.txt");
            check(loadPinboard("work").first().toObject()["path"].toString() ==
                      tmp.path() + "/named-b.txt",
                  "named pinboard follows move");
            // refresh() reloads the board (was a no-op: searchMode
            // with empty query).
            QJsonObject extra; extra["path"] = xhf + "/b.zzq";
            extra["size"] = QFileInfo(xhf + "/b.zzq").size();
            extra["sha256"] = fileSha256(xhf + "/b.zzq");
            items.append(extra); savePinboard(items, "default");
            v.refresh();
            check(pumpUntil([&] { return v.entryCount() == 2; }, 5000),
                  "pinboard refresh reloads board");
            qunsetenv("PHOTON_PINBOARD_DIR");
            v.navigate(xdir);
            pumpUntil([&] { return v.dir() == xdir; }, 5000);
        }

        // Deferred folder work: hide before deferral, show after
        QString hdir = tmp.path() + "/hdir2";
        QDir().mkpath(hdir + "/pics");
        pim.save(hdir + "/pics/p1.png");
        v.navigate(hdir);
        pumpUntil([&] { return v.dir() == hdir; }, 5000);
        v.hide();
        pumpUntil([] { return false; }, 1600);
        v.show();
        check(pumpUntil([&] { return v.loadedThumbCount() > 0; }, 10000),
              "deferred montage lands after hide/show past deferral");

        // Close tab while a global-pool job (embedding scan)
        // still captures the view: deletion must wait for it.
        // Untracked, this was the boot/new-tab segfault.
        {
            QString docs = tmp.path() + "/docsBig";
            QDir().mkpath(docs);
            for (int i = 0; i < 300; ++i)
                write(docs + QString("/f%1.txt").arg(i), "x");
            MainWindow dwin(tmp.path());
            dwin.resize(1200, 700);
            dwin.show();
            FileView *dv = dwin.addTab(docs); // new tab
            bool ok = pumpUntil([&] {
                return dv->entryCount() == 300;
            }, 5000);
            // Mouse moving in the new tab.
            for (int i = 0; i < 20; ++i) {
                QMouseEvent mv(QEvent::MouseMove,
                               QPointF(50 + i * 20, 100),
                               QPointF(dv->mapToGlobal(
                                   QPoint(50 + i * 20, 100))),
                               Qt::NoButton, Qt::NoButton,
                               Qt::NoModifier);
                QCoreApplication::sendEvent(dv, &mv);
            }
            QPointer<FileView> guard = dv;
            std::atomic<bool> jobDone{false};
            dv->runGlobal([dv, &jobDone] {
                QThread::msleep(400);
                QMetaObject::invokeMethod(dv, [dv] {
                    dv->update();
                }, Qt::QueuedConnection);
                jobDone = true;
            });
            auto *dtabs = dwin.findChild<QTabWidget *>();
            emit dtabs->tabCloseRequested(dtabs->currentIndex());
            // View survives until the job finishes, then dies.
            QThread::msleep(100);
            QCoreApplication::processEvents();
            bool waited = !guard.isNull();
            ok = ok && waited && pumpUntil([&] {
                return jobDone.load() && guard.isNull();
            }, 5000);
            printf("[close-job] waited=%d done=%d gone=%d\n",
                   waited, jobDone.load(), guard.isNull());
            check(ok, "close tab waits global job, no UAF");
        }
        // New Tab with zero tabs, then split + Ctrl+T
        {
            MainWindow win(tmp.path());
            win.show();
            pumpUntil([] { return false; }, 400);
            QKeyEvent cw(QEvent::KeyPress, Qt::Key_W,
                         Qt::ControlModifier);
            for (int i = 0; i < 6; ++i) {
                QApplication::sendEvent(&win, &cw);
                pumpUntil([] { return false; }, 200);
            }
            int before = 0;
            for (QTabWidget *tw : win.findChildren<QTabWidget *>())
                before += tw->count();
            QKeyEvent ct(QEvent::KeyPress, Qt::Key_T,
                         Qt::ControlModifier);
            QApplication::sendEvent(&win, &ct);
            pumpUntil([] { return false; }, 600);
            QStringList ds;
            for (FileView *fv : win.findChildren<FileView *>())
                ds << fv->dir();
            QString docs = QStandardPaths::writableLocation(
                QStandardPaths::DocumentsLocation);
            QString expect = QFileInfo(docs).isDir() ? docs
                             : QFileInfo(QDir::homePath() + "/Documents").isDir()
                                   ? QDir::homePath() + "/Documents"
                                   : QDir::homePath();
            printf("[audit] zero-tab Ctrl+T before=%d tabs=%s expect=%s\n",
                   before, qPrintable(ds.join(" | ")),
                   qPrintable(expect));
            check(ds.contains(expect),
                  "Ctrl+T with zero tabs opens Documents");
        }
        // ===== AUDIT Dec30 regression checks =====
        {
            // Hidden label merges dot + category: was
            // "Hidden: 1 files, 1 files".
            QString hd = tmp.path() + "/hiddenDup";
            QDir().mkpath(hd);
            write(hd + "/.dot", "x"); write(hd + "/note.txt", "x");
            write(hd + "/pic.png", "x");
            FileView v; v.resize(900, 600); v.show();
            v.navigate(hd);
            pumpUntil([&] { return v.dir() == hd; }, 5000);
            v.setCategory(4, false);
            pumpUntil([&] {
                return v.hiddenLabel() == "Hidden: 2 files";
            }, 5000);
            check(v.hiddenLabel() == "Hidden: 2 files",
                  "hidden label merges dot+category files");
            v.setCategory(4, true);
            pumpUntil([] { return false; }, 400);
            // Filter bubble bottom-right, clear of scrollbar,
            // paint button fires.
            QWidget *bub = v.findChild<QWidget *>("filterBubble");
            auto *sb = v.findChild<QScrollBar *>();
            bool paintFired = false;
            QObject::connect(&v, &FileView::colorFilterRequested,
                             [&] { paintFired = true; });
            v.paneColorBtn()->click();
            bool bubOk = bub && sb &&
                bub->x() + bub->width() <= sb->x() &&
                bub->y() > v.height() / 2 && paintFired;
            printf("[audit30] bubble geo=%d,%d %dx%d sbx=%d paint=%d\n",
                   bub ? bub->x() : -1, bub ? bub->y() : -1,
                   bub ? bub->width() : -1, bub ? bub->height() : -1,
                   sb ? sb->x() : -1, int(paintFired));
            check(bubOk, "filter bubble bottom-right, paint fires");
        }
        {
            // Alt+M persists both ways + 🔊 button syncs.
            QString ad = tmp.path() + "/audioProbe";
            QDir().mkpath(ad);
            QByteArray wav;
            {
                int rate = 22050, n = rate * 2;
                QByteArray pcm; pcm.resize(n * 2);
                for (int i = 0; i < n; ++i) {
                    qint16 s = qint16(8000 * sin(2 * M_PI * 440 * i / rate));
                    memcpy(pcm.data() + i * 2, &s, 2);
                }
                QBuffer buf(&wav); buf.open(QIODevice::WriteOnly);
                QDataStream ds(&buf);
                ds.setByteOrder(QDataStream::LittleEndian);
                ds.writeRawData("RIFF", 4); ds << quint32(36 + pcm.size());
                ds.writeRawData("WAVEfmt ", 8); ds << quint32(16)
                    << quint16(1) << quint16(1) << quint32(rate)
                    << quint32(rate * 2) << quint16(2) << quint16(16);
                ds.writeRawData("data", 4); ds << quint32(pcm.size());
                ds.writeRawData(pcm.constData(), pcm.size());
            }
            write(ad + "/tone.wav", wav);
            bool savedSound = g_soundEnabled;
            g_soundEnabled = true;
            appSettings().setValue("sound", true);
            MainWindow awin(ad); awin.resize(1000, 650); awin.show();
            pumpUntil([] { return false; }, 400);
            auto *sbtn = awin.findChild<QPushButton *>("soundBtn");
            HoverPreview hp;
            hp.showAudio(ad + "/tone.wav", QPixmap(), QPoint(200, 200));
            pumpUntil([] { return false; }, 400);
            hp.toggleMute(); // Alt+M mute
            awin.refreshMemory();
            bool muteOk = hp.mpv()->muted() && !g_soundEnabled &&
                !appSettings().value("sound").toBool() && sbtn &&
                !sbtn->isChecked();
            hp.toggleMute(); // Alt+M unmute
            awin.refreshMemory();
            bool unmuteOk = !hp.mpv()->muted() && g_soundEnabled &&
                appSettings().value("sound").toBool() && sbtn &&
                sbtn->isChecked();
            printf("[audit30] altM mute=%d unmute=%d btn=%s\n",
                   int(muteOk), int(unmuteOk),
                   sbtn ? qPrintable(sbtn->text()) : "?");
            check(muteOk && unmuteOk,
                  "Alt+M persists both ways, sound button syncs");
            hp.closePreview();
            g_soundEnabled = savedSound;
            appSettings().setValue("sound", savedSound);
        }
        {
            // Eviction final state: throttled request retries.
            QVector<Entry> fake;
            QPixmap th(150, 118); th.fill(Qt::red);
            for (int i = 0; i < 1000; ++i) {
                Entry e; e.name = QString("e%1.zzq").arg(i);
                e.path = tmp.path() + "/" + e.name; e.kind = Kind::Other;
                e.thumb = th; fake.push_back(e);
            }
            FileView v; v.resize(900, 600); v.show();
            v.setVirtualEntries(fake, "audit30");
            bool evicted = pumpUntil([&] {
                return v.loadedThumbCount() <= 120;
            }, 3000);
            printf("[audit30] evict loaded=%d\n", v.loadedThumbCount());
            check(evicted, "offscreen eviction lands without scroll");
            // Duplicate-child memory accounting dedupes.
            FileView v2; v2.resize(900, 600); v2.show();
            v2.setVirtualEntries(fake, "audit30b");
            pumpUntil([] { return false; }, 400);
            QSet<qint64> sp; QSet<const void *> sv;
            qint64 first = v.memoryBytes(sp, sv);
            qint64 second = v2.memoryBytes(sp, sv);
            printf("[audit30] memBytes first=%lld second=%lld\n",
                   (long long)first, (long long)second);
            check(second < first, "duplicate child memory deduped");
        }
        {
            // Emb sharing: duplicate child shares owner's vectors.
            QString ed = tmp.path() + "/embShare";
            QDir().mkpath(ed);
            QImage pim(64, 64, QImage::Format_RGB32);
            pim.fill(Qt::green);
            for (int i = 0; i < 3; ++i) {
                QString name = QString("p%1.png").arg(i);
                pim.save(ed + "/" + name);
                QFileInfo fi(ed + "/" + name);
                PreviewPack::appendAsyncPrefix(
                    ed, PreviewPack::prefixFor(".embeddings-dino.pack"),
                    name, fi.lastModified().toSecsSinceEpoch(), fi.size(),
                    embToBytesFwd(QVector<float>(768, 0.05f)));
            }
            pumpUntil([] { return false; }, 600);
            FileView owner; owner.resize(900, 600); owner.show();
            owner.navigate(ed);
            pumpUntil([&] { return owner.entryCount() == 3; }, 5000);
            owner.queueEmbeddings();
            pumpUntil([&] {
                return owner.embTotal() == 3 && owner.embDone() == 3;
            }, 8000);
            FileView dup; dup.resize(900, 600); dup.show();
            dup.navigate(ed);
            pumpUntil([&] { return dup.entryCount() == 3; }, 5000);
            dup.queueEmbeddings();
            pumpUntil([] { return false; }, 2000);
            const void *oPtr = nullptr, *dPtr = nullptr;
            for (auto &e : owner.entriesSnapshot())
                if (e.name == "p0.png") oPtr = e.dinoEmb.constData();
            for (auto &e : dup.entriesSnapshot())
                if (e.name == "p0.png") dPtr = e.dinoEmb.constData();
            printf("[audit30] emb share ptr=%d dupDone=%d/%d\n",
                   int(oPtr && oPtr == dPtr), dup.embDone(),
                   dup.embTotal());
            check(oPtr && oPtr == dPtr,
                  "duplicate child shares embedding vectors");
        }
        {
            // Counts: scroll clearing queued validations must not
            // strand stale counts.
            QString cd = tmp.path() + "/countProbe";
            QDir().mkpath(cd);
            const int kSubs = 16, kFiles = 6000;
            for (int s = 0; s < kSubs; ++s) {
                QString sd = cd + QString("/sub%1")
                                 .arg(s, 2, 10, QChar('0'));
                QDir().mkpath(sd);
                write(sd + "/seed.txt", "x");
                for (int i = 0; i < kFiles; ++i) {
                    int linkRc = ::link(
                        QFile::encodeName(sd + "/seed.txt").constData(),
                        QFile::encodeName(sd + QString("/f%1.txt").arg(i))
                            .constData());
                    (void)linkRc;
                }
            }
            FileView v; v.resize(900, 600); v.show();
            v.navigate(cd);
            bool seeded = pumpUntil([&] {
                if (v.entryCount() != kSubs) return false;
                for (auto &e : v.entriesSnapshot())
                    if (e.dirCount != kFiles + 1) return false;
                return true;
            }, 30000);
            for (int s = 0; s < kSubs; ++s)
                write(cd + QString("/sub%1/new.txt")
                          .arg(s, 2, 10, QChar('0')), "y");
            v.navigate(tmp.path());
            pumpUntil([&] { return v.dir() == tmp.path(); }, 5000);
            v.navigate(cd);
            pumpUntil([&] { return v.entryCount() == kSubs; }, 5000);
            // Scroll as soon as validation starts (queue full).
            pumpUntil([&] {
                for (auto &e : v.entriesSnapshot())
                    if (e.dirCount == kFiles + 2) return true;
                return false;
            }, 10000);
            auto *sb = v.findChild<QScrollBar *>();
            if (sb) sb->setValue(sb->maximum());
            pumpUntil([] { return false; }, 300);
            if (sb) sb->setValue(0);
            bool updated = pumpUntil([&] {
                for (auto &e : v.entriesSnapshot())
                    if (e.dirCount != kFiles + 2) return false;
                return true;
            }, 15000);
            int stale = 0;
            for (auto &e : v.entriesSnapshot())
                if (e.dirCount != kFiles + 2) ++stale;
            printf("[audit30] count seeded=%d updated=%d stale=%d\n",
                   int(seeded), int(updated), stale);
            check(seeded && updated,
                  "counts requeue after scroll clears queue");
        }
        {
            // Thumbs: scroll away fast and back; cancelled jobs
            // must not negative-cache icons blank for 30s.
            QString td = tmp.path() + "/thumbProbe";
            QDir().mkpath(td);
            QImage big(800, 600, QImage::Format_RGB32);
            for (int y = 0; y < big.height(); ++y) {
                auto *row = reinterpret_cast<QRgb *>(big.scanLine(y));
                for (int x = 0; x < big.width(); ++x)
                    row[x] = qRgb(x & 255, y & 255, (x * y) & 255);
            }
            big.save(td + "/seed.png");
            const int kImgs = 240;
            for (int i = 0; i < kImgs; ++i) {
                int linkRc = ::link(
                    QFile::encodeName(td + "/seed.png").constData(),
                    QFile::encodeName(td + QString("/im%1.png")
                                          .arg(i, 3, 10, QChar('0')))
                        .constData());
                (void)linkRc;
            }
            QFile::remove(td + "/seed.png");
            FileView v; v.resize(900, 600); v.show();
            v.navigate(td);
            pumpUntil([&] { return v.entryCount() == kImgs; }, 8000);
            pumpUntil([] { return false; }, 60);
            auto *sb = v.findChild<QScrollBar *>();
            if (sb) sb->setValue(sb->maximum());
            pumpUntil([] { return false; }, 600);
            if (sb) sb->setValue(0);
            bool topLoaded = pumpUntil([&] {
                return v.loadedThumbCount() >= 25;
            }, 10000);
            printf("[audit30] thumb back loaded=%d\n",
                   v.loadedThumbCount());
            check(topLoaded,
                  "cancelled thumbs not negative-cached blank");
        }
    }

    {
        // Folder colour: shared, persisted, red reserved for Trash.
        QString cd = tmp.path() + "/colourdir";
        QDir().mkpath(cd);
        setFolderColour(cd, QColor(50, 90, 230));
        check(folderColour(cd) == QColor(50, 90, 230),
              "folder colour set/read");
        check(folderColour(photonTrashFilesDir()) == QColor(230, 40, 40),
              "trash colour red reserved");
        setFolderColour(cd, QColor());
        check(!folderColour(cd).isValid(), "folder colour cleared");
        check(!folderColour("").isValid() &&
                  !folderColour("Documents").isValid(),
              "folder colour empty/relative safe");
        {
            // Parent tab: colour is background fill, selected
            // full + deselected muted, never font colour.
            PhotonTabs tabs;
            tabs.resize(600, 200);
            tabs.addTab(new QWidget, "ColourDir");
            tabs.addTab(new QWidget, "Trash");
            tabs.photonBar()->setTabFill(0, QColor(50, 90, 230));
            tabs.photonBar()->setTabFill(1, QColor(230, 40, 40));
            tabs.setCurrentIndex(0);
            tabs.show();
            QCoreApplication::processEvents();
            QImage shot = tabs.photonBar()->grab().toImage();
            QRect r0 = tabs.photonBar()->tabRect(0);
            QRect r1 = tabs.photonBar()->tabRect(1);
            QColor selPx = shot.pixelColor(r0.left() + 3,
                                           r0.center().y());
            QColor desPx = shot.pixelColor(r1.left() + 3,
                                           r1.center().y());
            printf("[tabfill] sel=%s desel=%s\n",
                   qPrintable(selPx.name()), qPrintable(desPx.name()));
            check(selPx == QColor(50, 90, 230) &&
                      desPx.red() > desPx.green() &&
                      desPx != QColor(230, 40, 40) &&
                      !tabs.photonBar()->tabTextColor(0).isValid(),
                  "parent tab colour fill selected+deselected");
            tabs.setCurrentIndex(1);
            QCoreApplication::processEvents();
            shot = tabs.photonBar()->grab().toImage();
            check(shot.pixelColor(r1.left() + 3, r1.center().y()) ==
                      QColor(230, 40, 40),
                  "trash parent tab red fill selected");
        }
        {
            // Markdown focus: source until Preview pressed.
            QString mp = tmp.path() + "/note.md";
            write(mp, "# Title\n\n**bold** text\n");
            QWidget host; host.resize(900, 650); host.show();
            FocusOverlay fo(&host);
            Entry e; e.path = mp; e.name = "note.md";
            e.kind = Kind::Text;
            fo.openFocus(e);
            QPushButton *prev = nullptr;
            for (QPushButton *b : fo.findChildren<QPushButton *>())
                if (b->text() == "Preview") prev = b;
            auto *te = fo.findChild<QTextEdit *>();
            bool src = false;
            for (int i = 0; i < 500 && !src; ++i) {
                QCoreApplication::processEvents(
                    QEventLoop::AllEvents, 10);
                src = te && te->toPlainText().contains("# Title");
            }
            bool btn = prev && prev->isVisible() && !prev->isChecked();
            if (prev) prev->click();
            QCoreApplication::processEvents();
            bool rendered = te &&
                te->toPlainText().contains("Title") &&
                !te->toPlainText().contains("#") &&
                !te->toPlainText().contains("**");
            if (prev) prev->click();
            QCoreApplication::processEvents();
            bool back = te && te->toPlainText().contains("# Title");
            printf("[md] src=%d btn=%d rendered=%d back=%d\n",
                   int(src), int(btn), int(rendered), int(back));
            check(src && btn && rendered && back,
                  "markdown preview lazy on press, toggles source");
            fo.closeFocus();
        }
        {
            // Per-child scroll: resize keeps top item; away/back
            // restores this child's place. Common folder emoji.
            QString sd = tmp.path() + "/scrolldir";
            QDir().mkpath(sd + "/sub");
            for (int i = 0; i < 90; ++i)
                write(sd + QString("/f%1.txt").arg(i, 3, 10,
                                                   QChar('0')), "x");
            FileView v; v.resize(620, 420); v.show();
            v.navigate(sd);
            for (int i = 0; i < 300 && v.entryCount() < 90; ++i)
                QCoreApplication::processEvents(
                    QEventLoop::AllEvents, 10);
            auto *sb = v.findChild<QScrollBar *>();
            if (sb) sb->setValue(900);
            QCoreApplication::processEvents();
            int top0 = v.scrollAnchor().index;
            v.resize(980, 420);
            QCoreApplication::processEvents();
            int top1 = v.scrollAnchor().index;
            v.navigate(sd + "/sub");
            // Must actually land in sub first: navigating back
            // while still in sd is a same-dir reset to top.
            for (int i = 0; i < 1000; ++i) {
                QCoreApplication::processEvents(
                    QEventLoop::AllEvents, 10);
                if (v.dir() == sd + "/sub") break;
            }
            v.navigate(sd);
            for (int i = 0; i < 1000; ++i) {
                QCoreApplication::processEvents(
                    QEventLoop::AllEvents, 10);
                if (v.dir() == sd && v.entryCount() >= 90 &&
                    qAbs(v.scrollAnchor().index - top0) <= 6)
                    break;
            }
            QCoreApplication::processEvents();
            int top2 = v.scrollAnchor().index;
            printf("[scroll] top=%d resize=%d back=%d emoji=%s\n",
                   top0, top1, top2,
                   qPrintable(FileView::dirDisplayName(
                       QStandardPaths::writableLocation(
                           QStandardPaths::DownloadLocation))));
            check(top0 > 0 && qAbs(top1 - top0) <= 6 &&
                      qAbs(top2 - top0) <= 6,
                  "per-child scroll anchor resize + away/back");
            check(FileView::dirDisplayName(
                      QStandardPaths::writableLocation(
                          QStandardPaths::DownloadLocation)) ==
                      QStringLiteral("📥") &&
                  FileView::dirDisplayName(QDir::homePath()) ==
                      QStringLiteral("🏠"),
                  "common folders emoji names");
        }
        {
            // Minimise/restore: 5 children, same folder, distinct
            // scrolls. Intermediate column counts / clamped range
            // must not quantise or clamp any child's anchor;
            // original geometry restores every offset exact.
            // Narrow 1-col fill: cell fills width past old 1.5 cap.
            QString sd = tmp.path() + "/scrolldir";
            bool savedFill = g_fillWidth; g_fillWidth = true;
            QVector<FileView *> kids;
            QVector<int> wantOff, wantIdx;
            for (int k = 0; k < 5; ++k) {
                auto *v = new FileView;
                v->resize(760, 420); v->show(); v->navigate(sd);
                kids << v;
            }
            for (int i = 0; i < 500; ++i) {
                bool ready = true;
                for (auto *v : kids)
                    if (v->entryCount() < 90) ready = false;
                if (ready) break;
                QCoreApplication::processEvents(
                    QEventLoop::AllEvents, 10);
            }
            for (int k = 0; k < 5; ++k) {
                if (auto *sb = kids[k]->findChild<QScrollBar *>())
                    sb->setValue(1200 + k * 733);
                QCoreApplication::processEvents();
                wantOff << kids[k]->scrollOffset();
                wantIdx << kids[k]->scrollAnchor().index;
            }
            for (QSize sz : {QSize(460, 420), QSize(300, 420),
                             QSize(760, 20000), QSize(200, 300),
                             QSize(760, 420)}) {
                for (auto *v : kids) v->resize(sz);
                QCoreApplication::processEvents();
            }
            for (auto *v : kids) { v->hide(); v->show(); }
            QCoreApplication::processEvents();
            bool exact = true;
            for (int k = 0; k < 5; ++k) {
                exact = exact &&
                    kids[k]->scrollOffset() == wantOff[k] &&
                    kids[k]->scrollAnchor().index == wantIdx[k];
                printf("[minrestore] kid=%d off=%d want=%d idx=%d "
                       "wantIdx=%d size=%dx%d entries=%d dir=%s\n",
                       k, kids[k]->scrollOffset(), wantOff[k],
                       kids[k]->scrollAnchor().index, wantIdx[k],
                       kids[k]->width(), kids[k]->height(),
                       kids[k]->entryCount(),
                       qPrintable(kids[k]->dir()));
            }
            check(exact, "5 same-folder children scroll exact "
                         "through resize/minimise geometry");
            FileView nv; nv.resize(300, 420); nv.show();
            nv.navigate(sd);
            for (int i = 0; i < 500 && nv.entryCount() < 90; ++i)
                QCoreApplication::processEvents(
                    QEventLoop::AllEvents, 10);
            QMouseEvent press(QEvent::MouseButtonPress,
                              QPointF(280, 60), QPointF(280, 60),
                              Qt::LeftButton, Qt::LeftButton,
                              Qt::NoModifier);
            QCoreApplication::sendEvent(&nv, &press);
            QMouseEvent rel(QEvent::MouseButtonRelease,
                            QPointF(280, 60), QPointF(280, 60),
                            Qt::LeftButton, Qt::NoButton,
                            Qt::NoModifier);
            QCoreApplication::sendEvent(&nv, &rel);
            bool filled = nv.selectedPathsForTest().size() == 1;
            printf("[narrow-fill] selected=%d\n", int(filled));
            check(filled, "1-column fill-width past 1.5 cap");
            if (qEnvironmentVariableIsSet("PHOTON_UI_SHOT")) {
                QString dir = qEnvironmentVariable("PHOTON_UI_SHOT");
                QDir().mkpath(dir);
                nv.grab().save(dir + "/narrow-fill.png");
            }
            for (auto *v : kids) delete v;
            g_fillWidth = savedFill;
        }
        {
            // Reopen (not minimise): 5 children, same folder,
            // distinct scrolls, window bigger than the 1280x820
            // ctor default. Save session, destroy, fresh
            // MainWindow restores: window/pane geometry must
            // come back or cols/cellH differ and every scroll
            // readjusts to a different row.
            QString sd = tmp.path() + "/scrolldir";
            QSettings &st = appSettings();
            auto oldParents = st.value("session/parents");
            auto oldGeo = st.value("session/geometry");
            QVector<int> wantOff, wantIdx;
            QVector<QSize> wantLeaf;
            QSize wantWin;
            {
                MainWindow win(sd);
                // Bigger than ctor default, but must fit the
                // screen(s): restore clamps geometry to the
                // union of screens (offscreen here is 800x800,
                // so an 1800px window cannot come back exact).
                QRect avail =
                    QGuiApplication::primaryScreen()->availableGeometry();
                win.resize(qMin(1800, avail.width()),
                           qMin(1000, avail.height()));
                win.show();
                QCoreApplication::processEvents();
                auto *pp = win.currentParent();
                if (pp && pp->visibleLeaves().size() == 1) {
                    win.splitCopy(pp->visibleLeaves()[0], 1);
                    auto leaves = pp->visibleLeaves();
                    win.splitCopy(leaves[1], 3);
                    leaves = pp->visibleLeaves();
                    win.splitCopy(leaves[2], 3);
                    leaves = pp->visibleLeaves();
                    win.splitCopy(leaves[3], 3);
                }
                for (int i = 0; i < 500; ++i) {
                    bool ready = pp &&
                        pp->visibleLeaves().size() == 5;
                    if (ready)
                        for (auto *leaf : pp->visibleLeaves())
                            if (leaf->view->entryCount() < 90)
                                ready = false;
                    if (ready) break;
                    QCoreApplication::processEvents(
                        QEventLoop::AllEvents, 10);
                }
                QCoreApplication::processEvents();
                if (pp)
                    for (int k = 0;
                         k < pp->visibleLeaves().size(); ++k) {
                        FileView *v =
                            pp->visibleLeaves()[k]->view;
                        if (auto *sb =
                                v->findChild<QScrollBar *>())
                            sb->setValue(250 + k * 350);
                        QCoreApplication::processEvents();
                        wantOff << v->scrollOffset();
                        wantIdx << v->scrollAnchor().index;
                        wantLeaf << v->size();
                    }
                wantWin = win.size();
                win.hide(); // closeEvent hides before saveSession
                win.saveSession();
            }
            bool exact = wantOff.size() == 5;
            {
                MainWindow win(QDir::homePath());
                win.show();
                for (int i = 0; i < 500; ++i) {
                    auto *pp = win.currentParent();
                    bool ready = pp &&
                        pp->visibleLeaves().size() == 5;
                    if (ready)
                        for (auto *leaf : pp->visibleLeaves())
                            if (leaf->view->entryCount() < 90)
                                ready = false;
                    if (ready) break;
                    QCoreApplication::processEvents(
                        QEventLoop::AllEvents, 10);
                }
                // Splitter sizes land on a 0ms timer; let the
                // whole restore settle before judging.
                for (int i = 0; i < 50; ++i)
                    QCoreApplication::processEvents(
                        QEventLoop::AllEvents, 10);
                auto *pp = win.currentParent();
                exact = exact && pp &&
                    pp->visibleLeaves().size() == 5 &&
                    win.size() == wantWin;
                printf("[reopen] win=%dx%d want=%dx%d leaves=%d\n",
                       win.width(), win.height(),
                       wantWin.width(), wantWin.height(),
                       pp ? int(pp->visibleLeaves().size()) : -1);
                if (pp)
                    for (int k = 0;
                         k < pp->visibleLeaves().size() &&
                         k < wantOff.size(); ++k) {
                        FileView *v =
                            pp->visibleLeaves()[k]->view;
                        exact = exact &&
                            v->scrollOffset() == wantOff[k] &&
                            v->scrollAnchor().index ==
                                wantIdx[k] &&
                            v->size() == wantLeaf[k];
                        printf("[reopen] kid=%d off=%d want=%d "
                               "idx=%d wantIdx=%d size=%dx%d "
                               "wantSize=%dx%d entries=%d\n",
                               k, v->scrollOffset(), wantOff[k],
                               v->scrollAnchor().index, wantIdx[k],
                               v->width(), v->height(),
                               wantLeaf[k].width(),
                               wantLeaf[k].height(),
                               v->entryCount());
                    }
                win.hide();
            }
            if (oldParents.isValid())
                st.setValue("session/parents", oldParents);
            else st.remove("session/parents");
            if (oldGeo.isValid())
                st.setValue("session/geometry", oldGeo);
            else st.remove("session/geometry");
            st.sync();
            check(exact, "reopen: 5 same-folder children scroll "
                         "+ geometry exact");
        }
        {
            // Pill drag to own side = copy split child (like tab
            // into itself). One-tab minimise/restore: exact
            // offset/index/size, incl. activation revalidate.
            // Screenshots prove both (PHOTON_UI_SHOT).
            QString sd = tmp.path() + "/scrolldir";
            auto shot = [](QWidget *w, const char *name) {
                if (!qEnvironmentVariableIsSet("PHOTON_UI_SHOT"))
                    return;
                QString dir = qEnvironmentVariable("PHOTON_UI_SHOT");
                QDir().mkpath(dir);
                w->grab().save(dir + "/" + name);
            };
            auto pumpMs = [](int ms) {
                QElapsedTimer t; t.start();
                while (t.elapsed() < ms)
                    QCoreApplication::processEvents(
                        QEventLoop::AllEvents, 10);
            };
            {
                MainWindow win(sd);
                win.resize(1100, 750); win.show(); pumpMs(300);
                auto *pp = win.currentParent();
                ChildPane *leaf = pp && !pp->visibleLeaves().isEmpty()
                    ? pp->visibleLeaves()[0] : nullptr;
                bool ready = false;
                for (int i = 0; i < 500 && leaf; ++i) {
                    if (leaf->view->entryCount() >= 90) {
                        ready = true; break;
                    }
                    pumpMs(10);
                }
                int before = pp ? pp->visibleLeaves().size() : -1;
                if (leaf) {
                    QLabel *pill = leaf->folderPill;
                    QPoint start = pill->mapToGlobal(
                        pill->rect().center());
                    QPoint end = leaf->mapToGlobal(QPoint(
                        leaf->width() - 12, leaf->height() / 2));
                    auto send = [&](QEvent::Type ty, QPoint g,
                                    Qt::MouseButtons btns) {
                        QMouseEvent ev(ty,
                            QPointF(pill->mapFromGlobal(g)),
                            QPointF(g), Qt::LeftButton, btns,
                            Qt::NoModifier);
                        QCoreApplication::sendEvent(pill, &ev);
                        QCoreApplication::processEvents();
                    };
                    send(QEvent::MouseButtonPress, start,
                         Qt::LeftButton);
                    send(QEvent::MouseMove,
                         start + QPoint(80, 40), Qt::LeftButton);
                    send(QEvent::MouseMove, end, Qt::LeftButton);
                    shot(&win, "pill-drag-snap.png");
                    send(QEvent::MouseButtonRelease, end,
                         Qt::NoButton);
                    pumpMs(300);
                }
                int after = pp ? pp->visibleLeaves().size() : -1;
                shot(&win, "pill-drag-split.png");
                printf("[pilldrag] ready=%d leaves %d->%d\n",
                       int(ready), before, after);
                check(ready && before == 1 && after == 2,
                      "folder pill drag to side creates child");
                win.hide();
            }
            for (int big = 0; big < 2; ++big) {
                QString dir = sd;
                if (big) {
                    dir = tmp.path() + "/bigmtime";
                    QDir().mkpath(dir);
                    for (int i = 0; i < 2100; ++i) {
                        QString p = dir + QString("/f%1.txt")
                            .arg(i, 4, 10, QChar('0'));
                        write(p, "x");
                        // mtime order != name order.
                        struct timespec ts[2] = {};
                        ts[0].tv_sec = ts[1].tv_sec =
                            1700000000 + (2100 - i) * 10;
                        ::utimensat(AT_FDCWD,
                            QFile::encodeName(p).constData(),
                            ts, 0);
                    }
                }
                MainWindow win(dir);
                win.resize(1100, 750); win.show(); pumpMs(300);
                auto *pp = win.currentParent();
                FileView *v = pp ? pp->firstView() : nullptr;
                for (int i = 0; i < 1000 && v; ++i) {
                    if (v->entryCount() >= (big ? 2100 : 90))
                        break;
                    pumpMs(10);
                }
                if (big && v) {
                    v->setSortModeForTest(2, true); // ModifiedNew
                    pumpMs(1500); // listing + backfill resort
                }
                if (v)
                    if (auto *sb = v->findChild<QScrollBar *>())
                        sb->setValue(1234);
                pumpMs(2400); // revalidate armed (>2s load clock)
                int wantOff = v ? v->scrollOffset() : -1;
                int wantIdx = v ? v->scrollAnchor().index : -1;
                QSize wantSize = v ? v->size() : QSize();
                QString wantPath = v ? v->scrollAnchor().path
                                     : QString();
                shot(&win, big ? "min-big-before.png"
                               : "min-before.png");
                win.showMinimized(); pumpMs(400);
                // Files land while minimised (downloads/indexing):
                // restore reload must keep the same top file, not
                // the same index. Transient geometry too.
                if (big) {
                    QString p = dir + "/zz-new.txt";
                    write(p, "x");
                    struct timespec ts[2] = {};
                    ts[0].tv_sec = ts[1].tv_sec = 1900000000;
                    ::utimensat(AT_FDCWD,
                        QFile::encodeName(p).constData(), ts, 0);
                } else
                    for (int i = 0; i < 7; ++i)
                        write(dir + QString("/a-new%1.txt").arg(i),
                              "x");
                win.resize(700, 500); pumpMs(100);
                win.resize(1500, 900); pumpMs(100);
                win.resize(1100, 750);
                win.showNormal(); win.activateWindow();
                if (v) { // activation revalidate, as on KDE restore
                    QEvent act(QEvent::ActivationChange);
                    QCoreApplication::sendEvent(v, &act);
                    v->refresh();
                }
                pumpMs(3000); // revalidate reload lands
                shot(&win, big ? "min-big-after.png"
                               : "min-after.png");
                bool exact = v &&
                    v->scrollAnchor().path == wantPath &&
                    !wantPath.isEmpty() &&
                    v->size() == wantSize && wantOff > 0;
                printf("[minone] big=%d off=%d want=%d idx=%d "
                       "wantIdx=%d size=%dx%d wantSize=%dx%d "
                       "entries=%d top=%s wantTop=%s\n", big,
                       v ? v->scrollOffset() : -1, wantOff,
                       v ? v->scrollAnchor().index : -1, wantIdx,
                       v ? v->width() : -1, v ? v->height() : -1,
                       wantSize.width(), wantSize.height(),
                       v ? v->entryCount() : -1,
                       v ? qPrintable(QFileInfo(
                               v->scrollAnchor().path).fileName())
                         : "-",
                       qPrintable(QFileInfo(wantPath).fileName()));
                check(exact, big
                    ? "one-tab minimise exact (big, mtime sort)"
                    : "one-tab minimise exact");
                win.hide();
            }
        }
        {
            // KDE sequence (Savant 1.5): freeze, transient
            // geometry, activation revalidate + watcher reload
            // landing mid-restore, thaw. Exact OFFSET asserted
            // (old minone only checked anchor path, which stays
            // put even when offset clamps -- test was blind).
            QString kd = tmp.path() + "/kde-min-one";
            QDir().mkpath(kd);
            for (int i = 0; i < 300; ++i)
                write(kd + QString("/f%1.txt").arg(i, 3, 10,
                      QChar('0')), "x");
            auto pumpMs = [](int ms) {
                QElapsedTimer t; t.start();
                while (t.elapsed() < ms)
                    QCoreApplication::processEvents(
                        QEventLoop::AllEvents, 5);
            };
            MainWindow win(kd);
            win.resize(1100, 750); win.show(); pumpMs(300);
            FileView *v = win.view();
            for (int i = 0; i < 500 && v && v->entryCount() != 300; ++i)
                pumpMs(10);
            if (v) if (auto *sb = v->findChild<QScrollBar *>())
                sb->setValue(2400);
            pumpMs(2400); // revalidate armed
            int wantOff = v ? v->scrollOffset() : -1;
            QString wantPath = v ? v->scrollAnchor().path : QString();
            int wantIntra = v ? v->scrollAnchor().intra : -1;
            auto kdeShot = [](QWidget *w, const char *name) {
                if (!qEnvironmentVariableIsSet("PHOTON_UI_SHOT"))
                    return;
                QString dir = qEnvironmentVariable("PHOTON_UI_SHOT");
                QDir().mkpath(dir);
                w->grab().save(dir + "/" + name);
            };
            kdeShot(&win, "kde-min-before.png");
            if (v) v->freezeScroll();
            win.resize(300, 200); pumpMs(50);
            win.resize(1100, 20000); pumpMs(50); // transient clamp
            win.resize(1100, 750); pumpMs(50);
            if (v) { v->revalidate(); v->refresh(); }
            write(kd + "/zz-during.txt", "x"); // watcher reload
            pumpMs(400);
            if (v) v->thawScroll();
            QEvent act(QEvent::ActivationChange);
            QCoreApplication::sendEvent(&win, &act);
            if (v) QCoreApplication::sendEvent(v, &act);
            pumpMs(1500); // debounce commit + deferred revalidate
            kdeShot(&win, "kde-min-after.png");
            // User takeover: small scroll same top entry must
            // not snap back (old path-guard bug).
            int restoredOff = v ? v->scrollOffset() : -1;
            int userOff = -1;
            if (v) {
                v->freezeScroll(); v->thawScroll();
                if (auto *sb = v->findChild<QScrollBar *>())
                    sb->setValue(wantOff + 10);
                userOff = v->scrollOffset();
                pumpMs(600);
            }
            printf("[kde-min] off=%d want=%d userOff=%d now=%d "
                   "top=%s wantTop=%s\n",
                   restoredOff, wantOff, userOff,
                   v ? v->scrollOffset() : -1,
                   v ? qPrintable(QFileInfo(
                           v->scrollAnchor().path).fileName()) : "-",
                   qPrintable(QFileInfo(wantPath).fileName()));
            check(v && wantOff > 0 && restoredOff == wantOff &&
                  userOff == wantOff + 10 &&
                  v->scrollOffset() == userOff &&
                  !wantPath.isEmpty() && wantIntra >= 0,
                  "KDE minimise/restore exact offset + user takeover");
            win.hide();
        }
        {
            // Focus displays ALL selected: 2264, no 256 cap.
            // Zoom pill click resets 100%.
            QString md = tmp.path() + "/multi2264";
            QDir().mkpath(md);
            QImage im(QSize(64, 48), QImage::Format_RGB32);
            im.fill(Qt::red);
            QString fp = md + "/one.png";
            im.save(fp);
            QVector<Entry> many;
            for (int i = 0; i < 2264; ++i) {
                Entry e; e.path = fp;
                e.name = QString("f%1.png").arg(i);
                e.kind = Kind::Image;
                many.push_back(e);
            }
            QWidget host; host.resize(1200, 800); host.show();
            FocusOverlay fo(&host);
            fo.openMulti(many);
            for (int i = 0; i < 100; ++i)
                QCoreApplication::processEvents(
                    QEventLoop::AllEvents, 10);
            auto *canvas = fo.multiCanvas();
            QString title;
            for (QLabel *l : fo.findChildren<QLabel *>())
                if (l->text().contains("2264")) title = l->text();
            bool all = canvas && canvas->count() == 2264 &&
                       canvas->itemRect(2263).width() > 0 &&
                       title.contains("2264");
            QImage shot;
            int redPx = 0;
            for (int wait = 0; wait < 200 && redPx <= 50; ++wait) {
                QCoreApplication::processEvents(
                    QEventLoop::AllEvents, 50);
                shot = fo.grab().toImage();
                redPx = 0;
                for (int y = 0; y < shot.height(); y += 4)
                    for (int x = 0; x < shot.width(); x += 4)
                        if (shot.pixelColor(x, y).red() > 180 &&
                            shot.pixelColor(x, y).green() < 80)
                            ++redPx;
            }
            // Tight packing: 1-unit gaps, rows fill the width.
            double gapPx = -1, rowRight = 0;
            if (canvas && canvas->count() > 2) {
                QRectF r0 = canvas->itemRect(0);
                QRectF r1 = canvas->itemRect(1);
                gapPx = r1.x() - (r0.x() + r0.width());
                for (int i = 0; i < canvas->count(); ++i)
                    if (canvas->itemRect(i).y() == r0.y())
                        rowRight = qMax(rowRight,
                            canvas->itemRect(i).right());
            }
            printf("[multi2264] count=%d title=%s redPx=%d "
                   "gap=%.2f rowRight=%.1f\n",
                   canvas ? canvas->count() : -1,
                   qPrintable(title), redPx, gapPx, rowRight);
            check(all && redPx > 50 && gapPx >= 0 &&
                      gapPx <= 1.01 && rowRight > 1599.0,
                  "multi focus displays all 2264, tight packing");
            if (qEnvironmentVariableIsSet("PHOTON_UI_SHOT")) {
                QString dir = qEnvironmentVariable("PHOTON_UI_SHOT");
                QDir().mkpath(dir);
                shot.save(dir + "/multi-2264.png");
            }
            fo.closeFocus();
            Entry e; e.path = fp; e.name = "one.png";
            e.kind = Kind::Image;
            fo.openFocus(e);
            for (int i = 0; i < 100; ++i)
                QCoreApplication::processEvents(
                    QEventLoop::AllEvents, 10);
            for (int i = 0; i < 3; ++i) {
                QWheelEvent we(QPointF(600, 400), QPointF(600, 400),
                               QPoint(), QPoint(0, 120),
                               Qt::NoButton, Qt::NoModifier,
                               Qt::NoScrollPhase, false);
                QApplication::sendEvent(&fo, &we);
            }
            QCoreApplication::processEvents();
            QLabel *pill = nullptr;
            for (QLabel *l : fo.findChildren<QLabel *>())
                if (l->isVisible() && l->text().contains("%"))
                    pill = l;
            QString before = pill ? pill->text() : QString();
            if (pill) {
                QMouseEvent click(QEvent::MouseButtonPress,
                                  QPointF(5, 5), QPointF(5, 5),
                                  Qt::LeftButton, Qt::LeftButton,
                                  Qt::NoModifier);
                QApplication::sendEvent(pill, &click);
            }
            QCoreApplication::processEvents();
            QString after = pill ? pill->text() : QString();
            printf("[zoom-pill] before=%s after=%s\n",
                   qPrintable(before), qPrintable(after));
            check(before != "100%" && after == "100%",
                  "zoom pill click resets 100%");
            fo.closeFocus();
        }
        {
            // Audit: preview host death must not segfault the
            // surviving pane (QPointer null + unguarded deref).
            FileView pv2; pv2.resize(620, 420); pv2.show();
            bool savedBounds = g_previewWindowBounds;
            g_previewWindowBounds = true;
            auto *host2 = new QWidget;
            host2->resize(800, 600); host2->show();
            if (pv2.previewPtr()) pv2.previewPtr()->attachTo(host2);
            delete host2;
            QCoreApplication::processEvents();
            QKeyEvent key(QEvent::KeyPress, Qt::Key_Right,
                          Qt::NoModifier);
            QApplication::sendEvent(&pv2, &key);
            bool alive = pv2.previewPtr() != nullptr;
            printf("[preview-host-death] alive=%d\n", int(alive));
            check(alive, "preview host death: key event recreates");
            if (pv2.previewPtr()) pv2.previewPtr()->closePreview();
            g_previewWindowBounds = savedBounds;
            // Emoji only at the exact standard location.
            check(FileView::dirDisplayName(tmp.path() + "/Downloads") ==
                      "Downloads" &&
                  FileView::dirDisplayName(tmp.path() + "/Pictures") ==
                      "Pictures",
                  "common-folder emoji exact location only");
            // Yellow deselected tab: dark text on muted yellow.
            PhotonTabs yt; yt.resize(600, 200);
            yt.addTab(new QWidget, "YellowDir");
            yt.addTab(new QWidget, "Other");
            yt.photonBar()->setTabFill(0, QColor(240, 210, 40));
            yt.setCurrentIndex(1);
            yt.show(); QCoreApplication::processEvents();
            QImage yshot = yt.photonBar()->grab().toImage();
            QRect yr = yt.photonBar()->tabRect(0);
            int darkPx = 0;
            for (int y = yr.top() + 2; y < yr.bottom() - 1; ++y)
                for (int x = yr.left() + 8; x < yr.left() + 70; ++x) {
                    QColor c = yshot.pixelColor(x, y);
                    if (c.red() < 80 && c.green() < 80 && c.blue() < 80)
                        ++darkPx;
                }
            printf("[tabfill-yellow] darkTextPx=%d bg=%s\n", darkPx,
                   qPrintable(yshot.pixelColor(yr.left() + 3,
                                                yr.center().y()).name()));
            check(darkPx > 20, "yellow deselected tab dark text");
        }
        {
            // SVG zoom: crop re-render sharp + flipped/rotated label.
            QString sp = tmp.path() + "/stripes.svg";
            QString svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" "
                          "width=\"100\" height=\"100\" "
                          "viewBox=\"0 0 100 100\">"
                          "<rect width=\"100\" height=\"100\" "
                          "fill=\"white\"/>";
            for (int i = 0; i < 100; i += 2)
                svg += QString("<rect x=\"%1\" y=\"0\" width=\"1\" "
                               "height=\"100\" fill=\"black\"/>").arg(i);
            svg += "</svg>";
            write(sp, svg.toUtf8());
            QWidget host; host.resize(900, 650); host.show();
            FocusOverlay fo(&host);
            Entry e; e.path = sp; e.name = "stripes.svg";
            e.kind = Kind::Image;
            fo.openFocus(e);
            for (int i = 0; i < 300; ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                QThread::msleep(10);
            }
            for (int i = 0; i < 22; ++i) {
                QWheelEvent we(QPointF(450, 325), QPointF(450, 325),
                               QPoint(), QPoint(0, 120), Qt::NoButton,
                               Qt::NoModifier, Qt::NoScrollPhase, false);
                QApplication::sendEvent(&fo, &we);
            }
            for (int i = 0; i < 300; ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                QThread::msleep(10);
            }
            QImage shot = fo.grab().toImage();
            if (qEnvironmentVariableIsSet("PHOTON_UI_SHOT"))
                shot.save(qEnvironmentVariable("PHOTON_UI_SHOT") +
                          "/svg-zoom.png");
            int transitions = 0, midGrey = 0;
            for (int x = 100; x < 800; ++x) {
                int a = shot.pixelColor(x, 325).red();
                int b = shot.pixelColor(x + 1, 325).red();
                if ((a < 80) != (b < 80)) ++transitions;
                if (a > 80 && a < 175) ++midGrey;
            }
            QKeyEvent qk(QEvent::KeyPress, Qt::Key_Q, Qt::NoModifier);
            QApplication::sendEvent(&fo, &qk);
            QKeyEvent ek(QEvent::KeyPress, Qt::Key_E, Qt::NoModifier);
            QApplication::sendEvent(&fo, &ek);
            QCoreApplication::processEvents();
            QString label;
            for (QLabel *l : fo.findChildren<QLabel *>())
                if (l->text().contains("flipped")) label = l->text();
            printf("[svg-zoom] transitions=%d midGrey=%d label=%s\n",
                   transitions, midGrey, qPrintable(label));
            check(transitions >= 4 && midGrey < 40 &&
                      label.contains("90"),
                  "svg crop sharp at deep zoom, flipped/rotated label");
            fo.closeFocus();
        }
        {
            // Kernel copy: cross-filesystem fallback, cancel cleanup.
            QString shm = "/dev/shm/photon-audit-" +
                          QString::number(QCoreApplication::applicationPid());
            if (QFileInfo("/dev/shm").isDir()) {
                QDir().mkpath(shm);
                QString big = tmp.path() + "/bigcopy.bin";
                write(big, QByteArray(8 * 1024 * 1024, 'z'));
                ::chmod(QFile::encodeName(big).constData(), 0640);
                auto r = transferPaths({big}, shm, true);
                QFileInfo dst(shm + "/bigcopy.bin");
                bool xok = r.first == 1 && dst.size() == 8 * 1024 * 1024 &&
                           (dst.permissions() & QFile::ReadGroup) &&
                           !(dst.permissions() & QFile::ReadOther);
                TransferProgress prog;
                std::thread canceller([&prog] {
                    QThread::msleep(2);
                    prog.cancelled = true;
                });
                QString big2 = tmp.path() + "/bigcopy2.bin";
                write(big2, QByteArray(64 * 1024 * 1024, 'q'));
                auto r2 = transferPaths({big2}, shm, true, nullptr,
                                        false, nullptr, nullptr, &prog);
                canceller.join();
                bool noPartial = true;
                for (const QString &n : QDir(shm).entryList(
                         QDir::AllEntries | QDir::Hidden |
                         QDir::NoDotAndDotDot))
                    if (n.startsWith(".photon-partial-")) noPartial = false;
                printf("[kernel-copy] xfs=%d cancelDone=%d partial=%d\n",
                       int(xok), r2.first, int(noPartial));
                check(xok && noPartial &&
                          (r2.first == 0 ||
                           QFileInfo(shm + "/bigcopy2.bin").size() ==
                               64 * 1024 * 1024),
                      "kernel copy xfs fallback + cancel partial cleanup");
                QDir(shm).removeRecursively();
            }
        }
        // Raw listing: broken symlink + dotfile still listed.
        QString ld = tmp.path() + "/listdir";
        QDir().mkpath(ld);
        write(ld + "/real.txt", "x");
        write(ld + "/.hidden", "x");
        QFile::link(ld + "/gone.txt", ld + "/broken.txt");
        FileView v; v.resize(900, 600); v.show();
        v.navigate(ld);
        bool listed = false;
        for (int i = 0; i < 200 && !listed; ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            listed = v.entryCount() >= 2;
        }
        printf("[blodo] listed=%d\n", v.entryCount());
        check(listed, "raw listing keeps broken symlink");
    }

    {
        // Evening audit regressions (b1870a2 + 712a825).
        auto pump = [](auto pred, int ms) {
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                if (pred()) return true;
                QThread::msleep(5);
            }
            return pred();
        };
        QString pd = tmp.path() + "/probe200";
        QDir().mkpath(pd);
        for (int i = 0; i < 200; ++i)
            write(pd + QString("/f%1.txt").arg(i, 3, 10, QChar('0')), "x");
        FileView v; v.resize(760, 420); v.show(); v.navigate(pd);
        pump([&] { return v.entryCount() >= 200; }, 5000);
        auto *sb = v.findChild<QScrollBar *>();
        // 1 grid->list->grid top item
        sb->setValue(1200); QCoreApplication::processEvents();
        int idx0 = v.scrollAnchor().index, off0 = v.scrollOffset();
        v.setGridMode(false); QCoreApplication::processEvents();
        printf("[audit-eve-grid] grid idx=%d off=%d list idx=%d off=%d\n",
               idx0, off0, v.scrollAnchor().index, v.scrollOffset());
        check(v.scrollAnchor().index == idx0, "audit-eve grid->list keeps top item");
        v.setGridMode(true); QCoreApplication::processEvents();
        printf("[audit-eve-grid] back idx=%d off=%d want idx=%d off=%d\n",
               v.scrollAnchor().index, v.scrollOffset(), idx0, off0);
        check(v.scrollAnchor().index == idx0 && v.scrollOffset() == off0,
              "audit-eve list->grid restores exact");
        // 2 navigate same dir = reset to top
        sb->setValue(1200); QCoreApplication::processEvents();
        v.navigate(pd);
        pump([&] { return v.scrollOffset() == 0; }, 5000);
        for (int i = 0; i < 20; ++i)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        printf("[audit-eve-samedir] off=%d idx=%d\n", v.scrollOffset(),
               v.scrollAnchor().index);
        check(v.scrollOffset() == 0, "audit-eve navigate same dir resets top");
        // 3 filter + refresh keeps filtered scroll; clear restores
        sb->setValue(1200); QCoreApplication::processEvents();
        int preFilter = v.scrollOffset();
        v.setFilter("f1");
        pump([&] { return v.entryCount() == 100; }, 5000);
        sb->setValue(600); QCoreApplication::processEvents();
        int filtOff = v.scrollOffset();
        v.refresh();
        for (int i = 0; i < 100; ++i)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        printf("[audit-eve-filter] pre=%d filt=%d afterRefresh=%d entries=%d\n",
               preFilter, filtOff, v.scrollOffset(), v.entryCount());
        check(v.scrollOffset() == filtOff,
              "audit-eve filter scroll survives refresh");
        v.setFilter("");
        pump([&] { return v.entryCount() >= 200; }, 5000);
        printf("[audit-eve-filter] cleared off=%d want=%d\n",
               v.scrollOffset(), preFilter);
        check(v.scrollOffset() == preFilter,
              "audit-eve clear filter restores pre-filter scroll");
        // 4 virtual entries scroll must not leak into real dir
        sb->setValue(0); QCoreApplication::processEvents();
        QVector<Entry> fake;
        for (int i = 0; i < 200; ++i) {
            Entry e; e.path = pd + QString("/f%1.txt").arg(i, 3, 10, QChar('0'));
            e.name = QFileInfo(e.path).fileName(); e.kind = Kind::Text;
            fake.push_back(e);
        }
        v.setVirtualEntries(fake, "probe-virtual");
        QCoreApplication::processEvents();
        sb->setValue(1500); QCoreApplication::processEvents();
        int virtOff = v.scrollOffset();
        v.resize(460, 420); QCoreApplication::processEvents();
        v.resize(760, 420); QCoreApplication::processEvents();
        printf("[audit-eve-virtual] virt=%d afterResize=%d\n", virtOff,
               v.scrollOffset());
        check(v.scrollOffset() == virtOff,
              "audit-eve virtual scroll exact through resize");
        v.navigate(pd);
        pump([&] { return v.entryCount() >= 200 && !v.searchMode(); }, 5000);
        for (int i = 0; i < 20; ++i)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        printf("[audit-eve-virtual] backInDir off=%d\n", v.scrollOffset());
        check(v.scrollOffset() == 0,
              "audit-eve virtual scroll does not leak into folder");
        // 5 geometry corrupt / off-screen / huge
        QSettings &st = appSettings();
        auto oldGeo = st.value("session/geometry");
        auto oldParents = st.value("session/parents");
        st.remove("session/parents");
        QRect avail = QGuiApplication::primaryScreen()->availableGeometry();
        printf("[audit-eve-geo] avail=%d,%d %dx%d\n", avail.x(), avail.y(),
               avail.width(), avail.height());
        QWidget gw; gw.resize(900, 700); gw.move(10000, 10000);
        st.setValue("session/geometry", gw.saveGeometry()); st.sync();
        {
            MainWindow win(pd); win.show();
            QCoreApplication::processEvents();
            printf("[audit-eve-geo] offscreen -> pos=%d,%d size=%dx%d\n",
                   win.x(), win.y(), win.width(), win.height());
            check(avail.intersects(win.geometry()) &&
                  avail.contains(win.geometry().center()),
                  "audit-eve off-screen geometry restored on-screen");
            win.hide();
        }
        st.setValue("session/geometry", QByteArray("garbage!!")); st.sync();
        {
            MainWindow win(pd); win.show();
            QCoreApplication::processEvents();
            printf("[audit-eve-geo] corrupt -> pos=%d,%d size=%dx%d\n",
                   win.x(), win.y(), win.width(), win.height());
            check(win.width() >= 400 && win.height() >= 300 &&
                  avail.intersects(win.geometry()),
                  "audit-eve corrupt geometry falls back sane");
            win.hide();
        }
        gw.resize(20000, 20000); gw.move(0, 0);
        st.setValue("session/geometry", gw.saveGeometry()); st.sync();
        {
            MainWindow win(pd); win.show();
            QCoreApplication::processEvents();
            printf("[audit-eve-geo] huge -> pos=%d,%d size=%dx%d\n",
                   win.x(), win.y(), win.width(), win.height());
            check(win.width() <= avail.width() &&
                  win.height() <= avail.height(),
                  "audit-eve huge geometry clamped to screen");
            win.hide();
        }
        if (oldGeo.isValid()) st.setValue("session/geometry", oldGeo);
        else st.remove("session/geometry");
        if (oldParents.isValid()) st.setValue("session/parents", oldParents);
        st.sync();


        // 7 filter + changed entries refresh; search exit place
        {
            FileView v2; v2.resize(760, 420); v2.show(); v2.navigate(pd);
            pump([&] { return v2.entryCount() >= 200; }, 5000);
            auto *sb2 = v2.findChild<QScrollBar *>();
            sb2->setValue(1200); QCoreApplication::processEvents();
            v2.setFilter("f1");
            pump([&] { return v2.entryCount() > 50 &&
                               v2.entryCount() < 200; }, 5000);
            sb2->setValue(600); QCoreApplication::processEvents();
            int filtOff = v2.scrollOffset();
            int filtCount = v2.entryCount();
            QString filtTop = v2.scrollAnchor().path;
            write(pd + "/f150x.txt", "x"); // entries change under filter
            v2.refresh();
            // Wait until the changed listing actually lands in
            // the filtered view (fixed pump passed vacuously
            // when the reload had not arrived yet -- the
            // "rotating flake": landed = scroll clobbered to 0).
            bool landed = pump([&] {
                return v2.entryCount() == filtCount + 1;
            }, 8000);
            for (int i = 0; i < 50; ++i) // watcher reload too
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            printf("[audit-eve-filter2] filt=%d after=%d entries=%d "
                   "landed=%d top=%s wantTop=%s\n",
                   filtOff, v2.scrollOffset(), v2.entryCount(),
                   int(landed),
                   qPrintable(QFileInfo(v2.scrollAnchor().path)
                                  .fileName()),
                   qPrintable(QFileInfo(filtTop).fileName()));
            check(landed && v2.scrollOffset() == filtOff &&
                      v2.scrollAnchor().path == filtTop,
                  "audit-eve filter scroll survives changed refresh");
            v2.setFilter("");
            pump([&] { return v2.entryCount() >= 200; }, 5000);
            printf("[audit-eve-filter2] cleared=%d want=1200\n", v2.scrollOffset());
            check(v2.scrollOffset() == 1200,
                  "audit-eve clear filter after refresh restores place");
            QFile::remove(pd + "/f150x.txt");
            // search: scroll folder, search, scroll results, clear
            sb2->setValue(1200); QCoreApplication::processEvents();
            v2.search("f1");
            // Results landed, not just searchMode: count drops
            // below the folder's 200 (fixed pump raced this).
            pump([&] { return v2.searchMode() &&
                               v2.entryCount() > 50 &&
                               v2.entryCount() < 200; },
                 8000);
            sb2->setValue(900); QCoreApplication::processEvents();
            printf("[audit-eve-search] results off=%d entries=%d\n",
                   v2.scrollOffset(), v2.entryCount());
            v2.search("");
            pump([&] { return !v2.searchMode() && v2.entryCount() >= 200; },
                 5000);
            for (int i = 0; i < 20; ++i)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            printf("[audit-eve-search] cleared off=%d want=1200\n",
                   v2.scrollOffset());
            check(v2.scrollOffset() == 1200,
                  "audit-eve clear search restores folder place");
            // Delete above the anchor while filtered + refresh:
            // same top file/intra, offset shifts with content.
            v2.setFilter("f1");
            pump([&] { return v2.entryCount() > 50 &&
                               v2.entryCount() < 200; }, 5000);
            sb2->setValue(900); QCoreApplication::processEvents();
            QString delTop = v2.scrollAnchor().path;
            int delIntra = v2.scrollAnchor().intra;
            int delCount = v2.entryCount();
            QFile::remove(pd + "/f100.txt");
            v2.refresh();
            bool delLanded = pump([&] {
                return v2.entryCount() == delCount - 1;
            }, 8000);
            for (int i = 0; i < 50; ++i)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            printf("[audit-jan1-filter-del] off=%d top=%s wantTop=%s "
                   "intra=%d wantIntra=%d landed=%d\n",
                   v2.scrollOffset(),
                   qPrintable(QFileInfo(v2.scrollAnchor().path)
                                  .fileName()),
                   qPrintable(QFileInfo(delTop).fileName()),
                   v2.scrollAnchor().intra, delIntra, int(delLanded));
            check(delLanded && v2.scrollAnchor().path == delTop &&
                      v2.scrollAnchor().intra == delIntra &&
                      v2.scrollOffset() > 0,
                  "jan1 filter delete-above refresh keeps top file");
            write(pd + "/f100.txt", "x");
            // Minimise with filter active + changed refresh
            // landing while frozen: exact offset on restore.
            v2.refresh();
            pump([&] { return v2.entryCount() == delCount; }, 8000);
            sb2->setValue(900); QCoreApplication::processEvents();
            int frozenOff = v2.scrollOffset();
            QString frozenTop = v2.scrollAnchor().path;
            v2.freezeScroll();
            v2.resize(300, 200);
            QCoreApplication::processEvents();
            write(pd + "/f199x.txt", "x");
            v2.refresh();
            for (int i = 0; i < 80; ++i)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            v2.resize(760, 420);
            QCoreApplication::processEvents();
            v2.thawScroll();
            for (int i = 0; i < 80; ++i)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            printf("[audit-jan1-min-filter] off=%d want=%d top=%s "
                   "wantTop=%s entries=%d\n",
                   v2.scrollOffset(), frozenOff,
                   qPrintable(QFileInfo(v2.scrollAnchor().path)
                                  .fileName()),
                   qPrintable(QFileInfo(frozenTop).fileName()),
                   v2.entryCount());
            check(v2.scrollOffset() == frozenOff &&
                      v2.scrollAnchor().path == frozenTop,
                  "jan1 minimise+filter changed refresh exact");
            QFile::remove(pd + "/f199x.txt");
            v2.setFilter("");
            pump([&] { return v2.entryCount() >= 200; }, 5000);
        }
        // 6 decode churn: close/reopen mid-decode must not
        // stack a second batch on the first, and queued
        // decodes are cancelled, not run to completion.
        {
            QString md = tmp.path() + "/probe-decode";
            QDir().mkpath(md);
            QImage im(QSize(1600, 1200), QImage::Format_RGB32);
            for (int y = 0; y < im.height(); ++y) {
                auto *line = reinterpret_cast<quint32 *>(im.scanLine(y));
                for (int x = 0; x < im.width(); ++x)
                    line[x] = 0xff000000u | ((x * 255 / 1600) << 16) |
                              ((y * 255 / 1200) << 8);
            }
            QString fp = md + "/noise.png";
            im.save(fp);
            QVector<Entry> many;
            for (int i = 0; i < 600; ++i) {
                Entry e; e.path = fp;
                e.name = QString("n%1.png").arg(i);
                e.kind = Kind::Image;
                many.push_back(e);
            }
            QWidget host; host.resize(1200, 800); host.show();
            FocusOverlay fo(&host);
            fo.openMulti(many);
            auto *canvas = fo.multiCanvas();
            pump([&] { return canvas &&
                              canvas->decodeInFlightForTest() >= 32; },
                 5000);
            int inFlight1 = canvas ? canvas->decodeInFlightForTest() : -1;
            fo.closeFocus();
            pump([&] { return canvas &&
                              canvas->decodeInFlightForTest() == 0; },
                 30000);
            int ran1 = canvas ? canvas->decodeRanForTest() : -1;
            fo.openMulti(many);
            pump([&] { return canvas &&
                              canvas->decodeInFlightForTest() >= 32; },
                 5000);
            int inFlight2 = canvas ? canvas->decodeInFlightForTest() : -1;
            fo.closeFocus();
            pump([&] { return canvas &&
                              canvas->decodeInFlightForTest() == 0; },
                 30000);
            int ran2 = canvas ? canvas->decodeRanForTest() : -1;
            printf("[audit-eve-decode] inFlight=%d/%d ran=%d/%d\n",
                   inFlight1, inFlight2, ran1, ran2);
            check(inFlight1 == 32 && inFlight2 == 32 &&
                  ran1 >= 1 && ran1 <= 12 && ran2 <= ran1 + 12,
                  "audit-eve decode cap holds across close/reopen, "
                  "queued cancelled");
        }
    }

    // Ctrl+D quick editor: duplicate, crop/flip/box/annotate
    // apply + undo/redo, Done saves duplicate only, Discard
    // deletes it, gif converts to png duplicate.
    {
        auto pumpQ = [](auto pred, int ms) {
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                if (pred()) return true;
                QThread::msleep(5);
            }
            return pred();
        };
        QString qd = tmp.path() + "/quickedit";
        QDir().mkpath(qd);
        QImage src(400, 300, QImage::Format_RGB32);
        src.fill(QColor(30, 90, 160));
        for (int y = 0; y < 300; ++y)
            for (int x = 200; x < 400; ++x)
                src.setPixelColor(x, y, QColor(220, 40, 40));
        src.save(qd + "/pic.png");
        QByteArray srcBytes;
        { QFile f(qd + "/pic.png"); f.open(QIODevice::ReadOnly);
          srcBytes = f.readAll(); }
        check(QuickEditOverlay::duplicatePathFor(qd + "/pic.png") ==
                  qd + "/pic (2).png",
              "quickedit duplicate naming");
        check(QuickEditOverlay::duplicatePathFor(qd + "/anim.gif") ==
                  qd + "/anim (2).png",
              "quickedit gif duplicate is png");
        QWidget host; host.resize(1200, 800); host.show();
        QuickEditOverlay qe(&host);
        qe.resize(1200, 800);
        Entry e; e.path = qd + "/pic.png"; e.name = "pic.png";
        e.kind = Kind::Image;
        qe.openEdit(e);
        bool loaded = pumpQ([&] { return qe.loadedForTest(); }, 5000);
        QString dup = qe.dupPathForTest();
        check(loaded && dup == qd + "/pic (2).png" &&
                  QFile::exists(dup) &&
                  qe.imageSizeForTest() == QSize(400, 300),
              "quickedit duplicate created + loaded");
        qe.setCropForTest(QRect(50, 50, 200, 100));
        qe.applyForTest();
        check(qe.imageSizeForTest() == QSize(200, 100) &&
                  qe.undoDepthForTest() == 1,
              "quickedit crop apply");
        qe.undoForTest();
        check(qe.imageSizeForTest() == QSize(400, 300),
              "quickedit undo crop");
        qe.redoForTest();
        check(qe.imageSizeForTest() == QSize(200, 100),
              "quickedit redo crop");
        qe.undoForTest();
        qe.flipForTest(true);
        qe.applyForTest();
        check(qe.imageSizeForTest() == QSize(400, 300),
              "quickedit flip apply keeps size");
        qe.boxForTest(QRect(0, 0, 100, 100), false, 16);
        qe.applyForTest();
        qe.boxForTest(QRect(300, 200, 100, 100), true, 12);
        qe.applyForTest();
        qe.strokeForTest({QPointF(10, 10), QPointF(390, 290)});
        qe.applyForTest();
        check(qe.undoDepthForTest() == 4,
              "quickedit pixelise+blur+annotate stack");
        qe.doneForTest();
        QImage saved(dup);
        QByteArray afterBytes;
        { QFile f(qd + "/pic.png"); f.open(QIODevice::ReadOnly);
          afterBytes = f.readAll(); }
        check(!qe.isOpen() && saved.size() == QSize(400, 300) &&
                  afterBytes == srcBytes,
              "quickedit Done saves duplicate, original untouched");
        // Discard deletes the duplicate, original stays.
        qe.openEdit(e);
        pumpQ([&] { return qe.loadedForTest(); }, 5000);
        QString dup2 = qe.dupPathForTest();
        check(dup2 == qd + "/pic (3).png" && QFile::exists(dup2),
              "quickedit second duplicate numbered");
        qe.discardForTest();
        check(!QFile::exists(dup2) && QFile::exists(qd + "/pic.png"),
              "quickedit Discard deletes duplicate only");
        // Pure region helpers actually change pixels.
        QImage noisy(64, 64, QImage::Format_RGB32);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                noisy.setPixelColor(x, y, (x + y) % 2 ? Qt::white
                                                      : Qt::black);
        QImage pix = QuickEditOverlay::pixeliseRegion(
            noisy, QRect(0, 0, 64, 64), 16);
        QImage blr = QuickEditOverlay::blurRegion(
            noisy, QRect(0, 0, 64, 64), 8);
        auto midGrey = [](const QImage &i) {
            QColor c = i.pixelColor(32, 32);
            return c.red() > 60 && c.red() < 195;
        };
        check(midGrey(pix) && midGrey(blr),
              "quickedit pixelise/blur flatten checkerboard");
        printf("[quickedit] dup=%s saved=%dx%d\n", qPrintable(dup),
               saved.width(), saved.height());
        // Audit: converted duplicate name is reserved, so a
        // file already at the first candidate is never
        // overwritten by Done.
        { QFile f(qd + "/anim.gif"); f.open(QIODevice::WriteOnly);
          f.write(srcBytes); }
        write(qd + "/anim (2).png", "keep-me");
        Entry ge; ge.path = qd + "/anim.gif"; ge.name = "anim.gif";
        ge.kind = Kind::Image;
        qe.openEdit(ge);
        pumpQ([&] { return qe.loadedForTest(); }, 5000);
        QString gdup = qe.dupPathForTest();
        qe.flipForTest(true); qe.applyForTest();
        qe.doneForTest();
        QByteArray sentinel;
        { QFile f(qd + "/anim (2).png");
          f.open(QIODevice::ReadOnly); sentinel = f.readAll(); }
        check(gdup == qd + "/anim (3).png" &&
                  sentinel == "keep-me" &&
                  !QImage(gdup).isNull(),
              "quickedit converted dup reserved, no overwrite");
        // Audit: re-open during load orphans nothing.
        qe.openEdit(e);
        QString dupA = qe.dupPathForTest();
        qe.openEdit(e);
        QString dupB = qe.dupPathForTest();
        bool settled = pumpQ([&] {
            return qe.loadedForTest() && !QFile::exists(dupA);
        }, 5000);
        check(settled && dupA != dupB && QFile::exists(dupB),
              "quickedit re-open during load, no orphan");
        qe.discardForTest();
        // Audit: save failure keeps the editor (and edit) open.
        qe.openEdit(e);
        pumpQ([&] { return qe.loadedForTest(); }, 5000);
        QString fdup = qe.dupPathForTest();
        qe.flipForTest(true); qe.applyForTest();
        QFile::remove(fdup);
        QDir().mkpath(fdup); // QSaveFile cannot open a directory
        qe.doneForTest();
        bool stayedOpen = qe.isOpen();
        QDir().rmdir(fdup);
        qe.doneForTest();
        check(stayedOpen && !qe.isOpen() &&
                  !QImage(fdup).isNull(),
              "quickedit save failure stays open, retry saves");
        // Audit: .tif edits save (tiff format, or png duplicate
        // where the plugin is absent) instead of always failing.
        { QFile f(qd + "/scan.tif"); f.open(QIODevice::WriteOnly);
          f.write(srcBytes); }
        Entry te; te.path = qd + "/scan.tif"; te.name = "scan.tif";
        te.kind = Kind::Image;
        qe.openEdit(te);
        pumpQ([&] { return qe.loadedForTest(); }, 5000);
        QString tdup = qe.dupPathForTest();
        qe.flipForTest(true); qe.applyForTest();
        qe.doneForTest();
        check(!qe.isOpen() && QFile::exists(tdup) &&
                  !QImage(tdup).isNull(),
              "quickedit tif Done saves");
        printf("[quickedit-audit] gdup=%s dupA=%s dupB=%s "
               "tdup=%s\n", qPrintable(gdup), qPrintable(dupA),
               qPrintable(dupB), qPrintable(tdup));
        // Jan1 matrix: jpg/webp same-format, real animated
        // gif -> png first frame, huge image, read-only folder.
        auto editDone = [&](const QString &path) {
            Entry en; en.path = path;
            en.name = QFileInfo(path).fileName();
            en.kind = Kind::Image;
            QByteArray before;
            { QFile f(path); f.open(QIODevice::ReadOnly);
              before = f.readAll(); }
            qe.openEdit(en);
            pumpQ([&] { return qe.loadedForTest(); }, 15000);
            QString d = qe.dupPathForTest();
            qe.flipForTest(true); qe.applyForTest();
            qe.doneForTest();
            QByteArray after;
            { QFile f(path); f.open(QIODevice::ReadOnly);
              after = f.readAll(); }
            return qMakePair(d, before == after && !qe.isOpen() &&
                                     !QImage(d).isNull());
        };
        src.save(qd + "/photo.jpg", "JPG", 90);
        auto jpgR = editDone(qd + "/photo.jpg");
        check(jpgR.second && jpgR.first == qd + "/photo (2).jpg",
              "jan1 quickedit jpg duplicate, original untouched");
        src.save(qd + "/photo.webp", "WEBP", 90);
        if (QFile::exists(qd + "/photo.webp")) {
            auto webpR = editDone(qd + "/photo.webp");
            check(webpR.second,
                  "jan1 quickedit webp duplicate saves");
            printf("[quickedit-jan1] webpDup=%s\n",
                   qPrintable(webpR.first));
        }
        {   // 2-frame GIF89a, 64x48 red->blue
            QFile f(qd + "/anim2.gif");
            f.open(QIODevice::WriteOnly);
            f.write(QByteArray::fromBase64(
                "R0lGODlhQAAwAIEAAP8AAAAAAAAAAAAAACH/C05FVFNDQVBFMi4w"
                "AwEAAAAh+QQAFAAAACwAAAAAQAAwAAAIWgABCBxIsKDBgwgTKlzI"
                "sKHDhxAjSpxIsaLFixgzatzIsaPHjyBDihxJsqTJkyhTqlzJsqX"
                "LlzBjypxJs6bNmzhz6tzJs6fPn0CDCh1KtKjRo0iTKl3KtGnRgA"
                "Ah+QQBFAABACwAAAAAQAAwAIEAAP8AAAAAAAAAAAAIWgABCBxIsK"
                "DBgwgTKlzIsKHDhxAjSpxIsaLFixgzatzIsaPHjyBDihxJsqTJk"
                "yhTqlzJsqXLlzBjypxJs6bNmzhz6tzJs6fPn0CDCh1KtKjRo0iT"
                "Kl3KtGnRgAA7"));
        }
        auto gifR = editDone(qd + "/anim2.gif");
        check(gifR.second && gifR.first == qd + "/anim2 (2).png" &&
                  QImage(gifR.first).size() == QSize(64, 48),
              "jan1 quickedit animated gif -> png duplicate");
        {
            QImage big(4000, 3000, QImage::Format_RGB32);
            big.fill(QColor(40, 120, 60));
            big.save(qd + "/big.png");
            auto bigR = editDone(qd + "/big.png");
            check(bigR.second &&
                      QImage(bigR.first).size() == QSize(4000, 3000),
                  "jan1 quickedit 12MP duplicate saves");
        }
        if (::geteuid() != 0) { // root ignores mode bits
            QString ro = qd + "/ro";
            QDir().mkpath(ro);
            src.save(ro + "/pic.png");
            ::chmod(QFile::encodeName(ro).constData(), 0555);
            Entry re; re.path = ro + "/pic.png"; re.name = "pic.png";
            re.kind = Kind::Image;
            qe.openEdit(re);
            pumpQ([&] { return qe.loadedForTest(); }, 5000);
            qe.flipForTest(true); qe.applyForTest();
            qe.doneForTest();
            bool stayed = qe.isOpen();
            qe.discardForTest();
            ::chmod(QFile::encodeName(ro).constData(), 0755);
            check(stayed && !qe.isOpen() &&
                      QDir(ro).entryList(QDir::Files).size() == 1,
                  "jan1 quickedit read-only folder: Done warns, "
                  "no orphan");
        } else
            printf("[quickedit-jan1] read-only leg skipped (root)\n");
    }


    // Savant audit fixes: Home/End selection, similarity gen,
    // colour-worker image fallthrough, filter re-apply on reload,
    // names-first offset clamp, Go-to-Folder stale target.
    {
        auto pumpA = [](auto pred, int ms) {
            QElapsedTimer t; t.start();
            while (t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                if (pred()) return true;
                QThread::msleep(5);
            }
            return pred();
        };
        auto key = [](QWidget *w, int k) {
            QKeyEvent ev(QEvent::KeyPress, k, Qt::NoModifier);
            QCoreApplication::sendEvent(w, &ev);
        };
        QString kd = tmp.path() + "/auditkeys";
        QDir().mkpath(kd + "/empty");
        write(kd + "/a.txt", "a"); write(kd + "/b.txt", "b");
        write(kd + "/c.txt", "c");
        {
            FileView v; v.resize(900, 600); v.show();
            v.navigate(kd);
            pumpA([&] { return v.entryCount() == 4; }, 5000);
            key(&v, Qt::Key_End);
            bool endSel = v.selectedPathsForTest() ==
                          QStringList{kd + "/c.txt"};
            key(&v, Qt::Key_Home);
            bool homeSel = v.selectedPathsForTest() ==
                           QStringList{kd + "/empty"};
            v.navigate(kd + "/empty");
            pumpA([&] {
                return v.dir() == kd + "/empty" && v.entryCount() == 0;
            }, 5000);
            key(&v, Qt::Key_Home); key(&v, Qt::Key_End);
            key(&v, Qt::Key_Delete); key(&v, Qt::Key_Return);
            check(endSel && homeSel &&
                      v.selectedPathsForTest().isEmpty(),
                  "Home/End move selection; empty folder safe");
        }
        // Similarity: clear before queued result lands stays cleared.
        {
            QString sd = tmp.path() + "/auditsim";
            QDir().mkpath(sd);
            QImage red(64, 64, QImage::Format_RGB32);
            red.fill(QColor(220, 40, 40));
            red.save(sd + "/red.png");
            qputenv("PHOTON_MODELS", sd.toUtf8()); // no models there
            FileView v; v.resize(900, 600); v.show();
            v.navigate(sd);
            pumpA([&] { return v.entryCount() == 1; }, 5000);
            v.setSimilarityRef(sd + "/red.png");
            v.clearSimilarity(); // callback queued behind this
            pumpA([] { return false; }, 1500);
            check(!v.similarityActive(),
                  "cleared similarity does not resurrect");
            qunsetenv("PHOTON_MODELS");
        }
        // Colour worker: histogram known, image requested, pack has it.
        {
            QString cd = tmp.path() + "/auditcolor";
            QDir().mkpath(cd);
            QImage red(32, 32, QImage::Format_RGB32);
            red.fill(QColor(220, 40, 40));
            QByteArray png;
            QBuffer buf(&png); buf.open(QIODevice::WriteOnly);
            red.save(&buf, "PNG"); buf.close();
            PreviewPack pack; pack.load(cd);
            pack.append("red.png", 100, 5, png);
            Entry e; e.path = cd + "/red.png"; e.name = "red.png";
            e.mtime = 100; e.size = 5; e.colorKnown = true;
            e.colorHist = QVector<float>(16, 0.0f);
            QHash<QString, PreviewPack> cache;
            QImage out;
            bool ok = FileView::ensureColorWorker(
                e, {}, cache, &out, false, false);
            check(ok && !out.isNull() &&
                      out.pixelColor(16, 16).red() > 150,
                  "colour worker returns pack image when hist cached");
        }
        // Colour filter survives same-folder reload (watcher/refresh).
        {
            QString fd = tmp.path() + "/auditfilter";
            QDir().mkpath(fd);
            for (auto [name, col] : {qMakePair("red1.png", QColor(220, 40, 40)),
                                     qMakePair("red2.png", QColor(220, 40, 40)),
                                     qMakePair("blue1.png", QColor(40, 40, 220)),
                                     qMakePair("blue2.png", QColor(40, 40, 220))}) {
                QImage img(64, 64, QImage::Format_RGB32);
                img.fill(col); img.save(fd + "/" + name);
            }
            FileView v; v.resize(900, 600); v.show();
            v.navigate(fd);
            pumpA([&] { return v.entryCount() == 4; }, 5000);
            pumpA([&] { return v.loadedThumbCount() >= 4; }, 10000);
            v.setColorFilter(bucketForColor(QColor(220, 40, 40)),
                             0.15f, "Red");
            bool filtered = pumpA([&] { return v.entryCount() == 2; },
                                  10000);
            QImage blue(64, 64, QImage::Format_RGB32);
            blue.fill(QColor(40, 40, 220));
            blue.save(fd + "/blue3.png");
            v.refresh();
            pumpA([] { return false; }, 2000); // reload + re-filter land
            check(filtered && v.entryCount() == 2,
                  "colour filter re-applied after reload");
            v.setColorFilter(-1, 0.15f, "");
        }
        // Names-first resort: anchor to last row, offset clamped.
        {
            QString nd = tmp.path() + "/auditnames";
            QDir().mkpath(nd);
            for (int i = 0; i < 300; ++i) {
                QString f = nd + QString("/f%1.zzq")
                                .arg(i, 3, 10, QChar('0'));
                write(f, "x");
                struct timespec ts[2];
                ts[0].tv_sec = ts[1].tv_sec = 1700000000 + i * 60;
                ts[0].tv_nsec = ts[1].tv_nsec = 0;
                ::utimensat(AT_FDCWD,
                            QFile::encodeName(f).constData(), ts, 0);
            }
            qputenv("PHOTON_NAMES_FIRST_MIN", "50");
            FileView v; v.resize(400, 300); v.show();
            v.setSortModeForTest(2, true); // ModifiedNew
            v.navigate(nd);
            bool done = pumpA([&] {
                return v.dir() == nd && v.entryCount() == 300 &&
                       !v.statPending();
            }, 15000);
            auto *bar = v.findChild<QScrollBar *>();
            bool clamped = bar && v.scrollOffset() <= bar->maximum();
            bool sorted = !v.entriesSnapshot().isEmpty() &&
                          v.entriesSnapshot()[0].name == "f299.zzq";
            printf("[audit-names] done=%d off=%d max=%d sorted=%d\n",
                   int(done), v.scrollOffset(),
                   bar ? bar->maximum() : -1, int(sorted));
            check(done && clamped && sorted,
                  "names-first resort offset within scrollbar range");
            qputenv("PHOTON_NAMES_FIRST_MIN", "2000");
        }

        // Folder montage partial row: cells fill shrunk height.
        {
            QString md = tmp.path() + "/auditmontage";
            QDir().mkpath(md);
            QImage red(64, 64, QImage::Format_RGB32);
            red.fill(QColor(220, 40, 40));
            QByteArray png;
            QBuffer buf(&png); buf.open(QIODevice::WriteOnly);
            red.save(&buf, "PNG"); buf.close();
            PreviewPack pack; pack.load(md);
            for (int i = 0; i < 4; ++i) {
                QString name = QString("p%1.png").arg(i);
                red.save(md + "/" + name);
                QFileInfo fi(md + "/" + name);
                pack.append(name, fi.lastModified().toSecsSinceEpoch(),
                            fi.size(), png);
            }
            QImage mont = makeFolderThumb(md, 4, QSize(200, 200));
            check(mont.height() == 50 &&
                      mont.pixelColor(25, 25).red() > 150,
                  "folder montage partial row fills cell height");
        }
        // WebP decoder init raced from workers: concurrent calls safe.
        {
            std::atomic<int> nulls{0};
            std::vector<std::thread> th;
            for (int i = 0; i < 16; ++i)
                th.emplace_back([&] {
                    if (decodeWebpFast(tmp.path() + "/nope.webp",
                                       QSize(64, 64)).isNull())
                        ++nulls;
                });
            for (auto &x : th) x.join();
            check(nulls == 16, "decodeWebpFast concurrent init safe");
        }
        // Go to Folder: target tab closed while dialog open.
        {
            QString gd = tmp.path() + "/auditgoto";
            QDir().mkpath(gd + "/one"); QDir().mkpath(gd + "/two");
            MainWindow win(gd + "/one");
            win.show();
            pumpA([&] {
                return win.view() && win.view()->dir() == gd + "/one";
            }, 5000);
            FileView *second = win.addTab(gd + "/two");
            QPointer<FileView> secondPtr = second;
            win.showGoToFolder(second);
            QCoreApplication::processEvents();
            auto *dlg = win.findChild<QDialog *>("goToFolderDialog");
            auto *edit = dlg ? dlg->findChild<QLineEdit *>(
                                   "goToFolderEdit") : nullptr;
            bool closed = false, landed = false;
            if (dlg && edit) {
                int idx = win.parentIndexOf(second);
                auto *tabs = win.findChild<QTabWidget *>();
                if (tabs && idx >= 0)
                    emit tabs->tabCloseRequested(idx);
                closed = pumpA([&] { return secondPtr.isNull(); },
                               10000);
                edit->setText(gd + "/two");
                key(edit, Qt::Key_Return);
                landed = pumpA([&] {
                    return win.view() &&
                           win.view()->dir() == gd + "/two";
                }, 5000);
            }
            check(closed && landed,
                  "go to folder survives target tab closing");
        }
    }

    printf(fails ? "TRANSFER TESTS FAILED: %d\n" : "ALL TRANSFER TESTS PASS\n", fails);
    return fails ? 1 : 0;
}
