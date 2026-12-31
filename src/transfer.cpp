#include "photon_internal.h"

// ----------------------------------------------------------------- file view

// Colour histogram: 12 hue buckets + grey/black/white (indices 12/13/14).
// Computed from the small thumbnail, so it's nearly free.
// HSV from packed ARGB, same values as QColor::getHsvF (h=-1 grey)
// without constructing a QColor per pixel: histogram+stats run over
// every image in a folder on first colour/tag filter.
void hsvOf(QRgb px, float &h, float &sat, float &v) {
    int r = qRed(px), g = qGreen(px), b = qBlue(px);
    int mx = qMax(r, qMax(g, b)), mn = qMin(r, qMin(g, b));
    v = mx / 255.0f;
    sat = mx ? float(mx - mn) / mx : 0.0f;
    if (mx == mn) { h = -1.0f; return; }
    float d = float(mx - mn);
    if (mx == r) h = (g - b) / d + (g < b ? 6.0f : 0.0f);
    else if (mx == g) h = (b - r) / d + 2.0f;
    else h = (r - g) / d + 4.0f;
    h /= 6.0f;
}
QVector<float> colorHistogram(const QImage &img) {
    QVector<float> hist(16, 0.0f); // 15 = transparent fraction
    if (img.isNull()) return hist;
    QImage src = img;
    if (src.format() != QImage::Format_ARGB32 &&
        src.format() != QImage::Format_RGB32 &&
        src.format() != QImage::Format_ARGB32_Premultiplied)
        src = src.convertToFormat(QImage::Format_ARGB32);
    const bool premult = src.format() == QImage::Format_ARGB32_Premultiplied;
    // Strided sample ~48x48 straight from the thumb: scaled(48,48)
    // allocated + resampled every image (161ms of colour-first x2000).
    const int nx = qMin(48, src.width()), ny = qMin(48, src.height());
    float total = 0, transp = 0;
    for (int j = 0; j < ny; ++j) {
        const QRgb *line = reinterpret_cast<const QRgb *>(
            src.constScanLine((2 * j + 1) * src.height() / (2 * ny)));
        for (int i = 0; i < nx; ++i) {
            QRgb px = line[(2 * i + 1) * src.width() / (2 * nx)];
            int a8 = qAlpha(px);
            float a = a8 / 255.0f;
            transp += 1.0f - a;
            if (a < 0.05f) continue; // transparent: no colour
            if (premult && a8 < 255) // match old unpremultiplying convert
                px = qRgb(qMin(255, qRed(px) * 255 / a8),
                          qMin(255, qGreen(px) * 255 / a8),
                          qMin(255, qBlue(px) * 255 / a8));
            float h, sat, v;
            hsvOf(px, h, sat, v);
            int bucket;
            if (v < 0.14f) bucket = 13;                    // black
            else if (sat < 0.16f) bucket = v > 0.85f ? 14 : 12; // white / grey
            else bucket = qBound(0, int(h * 12), 11);
            hist[bucket] += a;
            total += a;
        }
    }
    if (total) for (int i = 0; i < 15; ++i) hist[i] /= total;
    hist[15] = transp / float(nx * ny);
    return hist;
}
float colorMatchScore(const QVector<float> &hist, int bucket) {
    if (hist.size() < 16 || bucket >= hist.size()) return 0;
    float score = hist[bucket];
    if (bucket < 12) { // neighbouring hues count half
        score += 0.5f * hist[(bucket + 11) % 12];
        score += 0.5f * hist[(bucket + 1) % 12];
    }
    return score;
}
const QVector<QPair<QString, QColor>> &colorPalette() {
    static QVector<QPair<QString, QColor>> pal = {
        {"Red", QColor(220, 40, 40)}, {"Orange", QColor(240, 130, 30)},
        {"Yellow", QColor(240, 210, 40)}, {"Lime", QColor(140, 210, 40)},
        {"Green", QColor(40, 180, 70)}, {"Teal", QColor(30, 190, 170)},
        {"Cyan", QColor(40, 190, 230)}, {"Blue", QColor(50, 90, 230)},
        {"Purple", QColor(130, 60, 220)}, {"Magenta", QColor(220, 50, 200)},
        {"Pink", QColor(245, 130, 180)}, {"Brown", QColor(140, 90, 50)},
        {"Grey", QColor(140, 140, 140)}, {"Black", QColor(20, 20, 20)},
        {"White", QColor(245, 245, 245)}, {"Transparent", QColor(0, 0, 0, 0)},
    };
    return pal;
}
int bucketForColor(const QColor &c) {
    float h, sat, v;
    c.getHsvF(&h, &sat, &v);
    if (v < 0.14f) return 13;
    if (sat < 0.16f) return v > 0.85f ? 14 : 12;
    // Brown/pink are dark/light orange/red: hue bucket handles them.
    return qBound(0, int(h * 12), 11);
}
ImageStats imageStats(const QImage &img) {
    ImageStats st;
    if (img.isNull()) return st;
    QImage src = img;
    if (src.format() != QImage::Format_RGB32 &&
        src.format() != QImage::Format_ARGB32 &&
        src.format() != QImage::Format_ARGB32_Premultiplied)
        src = src.convertToFormat(QImage::Format_RGB32);
    // Strided ~64x64 sample, no scaled() alloc (see colorHistogram).
    // Premultiplied rgb read raw = old convert-to-RGB32 semantics.
    const int nx = qMin(64, src.width()), ny = qMin(64, src.height());
    int total = 0, skin = 0, green = 0, sky = 0, skyTotal = 0;
    double brightSum = 0;
    float lum[64 * 64];
    for (int j = 0; j < ny; ++j) {
        const QRgb *line = reinterpret_cast<const QRgb *>(
            src.constScanLine((2 * j + 1) * src.height() / (2 * ny)));
        for (int i = 0; i < nx; ++i) {
            float h, sat, v;
            hsvOf(line[(2 * i + 1) * src.width() / (2 * nx)], h, sat, v);
            float hueDeg = h * 360.0f;
            if (hueDeg >= 5 && hueDeg <= 45 && sat >= 0.15f && sat <= 0.65f && v >= 0.35f) ++skin;
            if (hueDeg >= 60 && hueDeg <= 170 && sat > 0.25f && v > 0.15f) ++green;
            if (j < ny / 2) { ++skyTotal; if (hueDeg >= 185 && hueDeg <= 255 && sat > 0.2f && v > 0.3f) ++sky; }
            brightSum += v;
            lum[j * nx + i] = v;
            ++total;
        }
    }
    int edges = 0;
    for (int j = 0; j + 1 < ny; ++j)
        for (int i = 0; i + 1 < nx; ++i) {
            float d = qAbs(lum[j * nx + i] - lum[j * nx + i + 1]) +
                      qAbs(lum[j * nx + i] - lum[(j + 1) * nx + i]);
            if (d > 0.35f) ++edges;
        }
    st.skin = float(skin) / total;
    st.green = float(green) / total;
    st.sky = skyTotal ? float(sky) / skyTotal : 0;
    st.edge = (nx > 1 && ny > 1) ? float(edges) / ((nx - 1) * (ny - 1)) : 0;
    st.bright = float(brightSum / total);
    st.known = true;
    return st;
}
float tagScore(const ImageStats &st, const QString &tag) {
    if (!st.known) return 0;
    if (tag == "face" || tag == "people" || tag == "skin") return st.skin;
    if (tag == "plants" || tag == "nature" || tag == "green") return st.green;
    if (tag == "sky") return st.sky;
    if (tag == "busy" || tag == "buildings" || tag == "city" || tag == "detail") return st.edge;
    if (tag == "bright") return st.bright;
    if (tag == "dark") return 1.0f - st.bright;
    if (tag == "calm" || tag == "minimal") return 1.0f - st.edge;
    return -1; // unknown tag
}
QString entrySizeText(const Entry &e) {
    if (!e.statKnown) return QString();
    if (e.sizeCache.isEmpty()) e.sizeCache = humanSize(e.size);
    return e.sizeCache;
}
QString entryDateText(const Entry &e) {
    if (!e.statKnown) return QString();
    if (e.dateCache.isEmpty())
        e.dateCache = QDateTime::fromSecsSinceEpoch(e.mtime).toString("yyyy-MM-dd");
    return e.dateCache;
}
bool entryAdultBlur(const Entry &e) {
    if (e.adultCache >= 0) return e.adultCache > 0;
    if (e.clipEmb.isEmpty() || !adultLabelsReady()) return false;
    e.adultCache = adultScoreEmb(e.clipEmb) > 0.04f ? 1 : 0;
    return e.adultCache > 0;
}
void ensureFilterMeta(Entry &e) {
    if (e.filterMetaReady) return;
    QFileInfo fi(e.path);
    e.filterNameLower = fi.fileName().toLower();
    e.filterPathLower = e.name.toLower();
    e.filterExtLower = fi.suffix().toLower();
    e.filterMetaReady = true;
}
int filterScoreEntry(Entry &e, const QVector<FilterToken> &compiled) {
    ensureFilterMeta(e);
    FilterMeta meta{e.filterNameLower, e.filterPathLower, e.filterExtLower};
    return scoreFilterTokens(meta, e.isDir, e.kind, e.size, compiled);
}
QHash<QString, ListingCacheEntry> g_listingCache;
QMutex g_listingMutex;
QString listingCacheKey(const QString &path, bool hiddenFiles, bool hiddenFolders) {
    // NUL separator: a sibling folder literally named "x|hf" must not
    // collide with folder "x" shown with hidden files.
    return path + QChar(0) + (hiddenFiles ? "f" : "") +
           (hiddenFolders ? "d" : "");
}
// Recursive folder counts, shared across views (GUI thread only).
QHash<QString, std::tuple<qint64, qint64, qint64>> g_countCache;
void invalidateListingCache(const QString &path) {
    QMutexLocker lock(&g_listingMutex);
    for (auto it = g_listingCache.begin(); it != g_listingCache.end();)
        it = (it.key() == path || it.key().startsWith(path + QChar(0)))
                 ? g_listingCache.erase(it)
                 : std::next(it);
}
void pruneListingCacheLocked() {
    // Bound by total cached entries, not just folder count: 32 folders
    // of 100k entries is not a cache, it is a memory leak with a cap.
    const int kMaxFolders = 16;
    const qint64 kMaxEntries = 20000;
    auto totalEntries = [] {
        qint64 n = 0;
        for (const auto &v : g_listingCache) n += v.entries.size();
        return n;
    };
    while (g_listingCache.size() > 1 &&
           (g_listingCache.size() > kMaxFolders || totalEntries() > kMaxEntries)) {
        auto oldest = g_listingCache.begin();
        for (auto it = g_listingCache.begin(); it != g_listingCache.end(); ++it)
            if (it.value().ms < oldest.value().ms) oldest = it;
        g_listingCache.erase(oldest);
    }
}
QVector<QVector<UndoOp>> &undoStack() {
    static QVector<QVector<UndoOp>> s; return s;
}
void pushUndo(QVector<UndoOp> ops) {
    if (ops.isEmpty()) return;
    undoStack().push_back(std::move(ops));
    while (undoStack().size() > 50) undoStack().removeFirst();
}
QString undoLabel() {
    if (undoStack().isEmpty()) return "Undo";
    const QVector<UndoOp> &ops = undoStack().last();
    auto verb = [](const UndoOp &op) -> QString {
        return op.wasTrash ? "trashing"
             : !op.trashed.isEmpty() ? "replacing"
             : op.wasCopy ? "copying" : "moving";
    };
    if (ops.size() == 1)
        return QString("Revert %1 %2").arg(verb(ops[0]),
                                           QFileInfo(ops[0].src).fileName());
    bool same = true;
    for (const UndoOp &op : ops) same = same && verb(op) == verb(ops[0]);
    return same ? QString("Revert %1 %2 files").arg(verb(ops[0]))
                      .arg(ops.size())
                : QString("Revert %1 operations").arg(ops.size());
}
void makeTreeWritable(const QString &p) {
    QFileInfo fi(p);
    if (fi.isSymLink() || !fi.isDir()) return;
    QByteArray enc = QFile::encodeName(p);
    struct stat st;
    if (::lstat(enc.constData(), &st) == 0)
        ::chmod(enc.constData(), (st.st_mode & 07777) | S_IRWXU);
    for (const QFileInfo &c : QDir(p).entryInfoList(
             QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
        if (c.isDir() && !c.isSymLink()) makeTreeWritable(c.filePath());
}
bool removePath(const QString &p) {
    QFileInfo fi(p);
    if (fi.isDir() && !fi.isSymLink()) {
        for (const QFileInfo &c : QDir(p).entryInfoList(
                 QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
            if (!removePath(c.filePath())) return false;
        return QDir().rmdir(p);
    }
    return QFile::remove(p);
}
void restoreDirModes(const QVector<QPair<QString, mode_t>> &modes) {
    // Restore deepest dirs first while their parents are still writable.
    for (int i = modes.size() - 1; i >= 0; --i) {
        QByteArray enc = QFile::encodeName(modes[i].first);
        struct stat st;
        if (::lstat(enc.constData(), &st) == 0 && S_ISDIR(st.st_mode))
            ::chmod(enc.constData(), modes[i].second);
    }
}
void collectDirModes(const QString &p, QVector<QPair<QString, mode_t>> &out) {
    QByteArray enc = QFile::encodeName(p);
    struct stat st;
    if (::lstat(enc.constData(), &st) != 0 || !S_ISDIR(st.st_mode)) return;
    mode_t mode = st.st_mode & 07777;
    out.push_back({p, mode});
    // A 000/0400 directory cannot be listed before it is made searchable.
    // Parents stay writable until restoreDirModes() runs deepest-first.
    if ((mode & (S_IRUSR | S_IXUSR)) != (S_IRUSR | S_IXUSR)) {
        if (::chmod(enc.constData(), mode | S_IRWXU) != 0) return;
    }
    for (const QFileInfo &c : QDir(p).entryInfoList(
             QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
        if (c.isSymLink() || !c.isDir()) continue;
        collectDirModes(c.filePath(), out);
    }
}
bool removePathWithPerms(const QString &p) {
    QVector<QPair<QString, mode_t>> modes;
    collectDirModes(p, modes);
    makeTreeWritable(p);
    bool ok = removePath(p);
    if (!ok) restoreDirModes(modes);
    return ok;
}
bool removePartial(const QString &p) {
    return removePathWithPerms(p);
}
    void TransferProgress::setCurrent(const QString &p) {
        QMutexLocker l(&curMutex);
        current = QFileInfo(p).fileName();
    }
    QString TransferProgress::currentName() {
        QMutexLocker l(&curMutex);
        return current;
    }
    KdeJobView::~KdeJobView() { abandonPending(); disconnectCancel(); }
    // Async requestView: a blocking bus.call() here froze the GUI for
    // up to 1 s on every long transfer whenever Plasma was slow to
    // answer. onReady(true) once the view exists; onReady(false) on
    // error or after 1 s, so the caller can show the panel instead.
    // A view that arrives after the deadline is terminated at once,
    // never shown alongside the panel.
    
void KdeJobView::start(bool move, const QString &dest, std::function<void(bool)> onReady) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) { onReady(false); return; }
        QDBusMessage msg = QDBusMessage::createMethodCall(
            "org.kde.JobViewServer", "/JobViewServer",
            "org.kde.JobViewServer", "requestView");
        // appName, appIconName, capabilities (1 = killable)
        msg << QString("Photon") << QString("system-file-manager") << int(1);
        m_onReady = std::move(onReady);
        m_pending = new QDBusPendingCallWatcher(bus.asyncCall(msg, 1000), this);
        connect(m_pending, &QDBusPendingCallWatcher::finished, this,
                [this, move, dest](QDBusPendingCallWatcher *w) {
            QDBusMessage reply = w->reply();
            w->deleteLater();
            if (m_pending == w) m_pending = nullptr;
            QString path;
            if (reply.type() == QDBusMessage::ReplyMessage &&
                !reply.arguments().isEmpty())
                path = reply.arguments().first().value<QDBusObjectPath>().path();
            if (path.isEmpty()) { settle(false); return; }
            if (!m_onReady) { // deadline passed / transfer over: kill it
                QDBusMessage term = QDBusMessage::createMethodCall(
                    "org.kde.JobViewServer", path, "org.kde.JobViewV2",
                    "terminate");
                term << QString();
                QDBusConnection::sessionBus().asyncCall(term);
                return;
            }
            m_path = path;
            QDBusConnection::sessionBus().connect(
                "org.kde.JobViewServer", m_path, "org.kde.JobViewV2",
                "cancelRequested", this, SLOT(onCancelRequested()));
            call("setInfoMessage",
                 {move ? QString("Moving") : QString("Copying")});
            call("setDescriptionField",
                 {uint(0), QString("Destination"), dest});
            settle(true);
        });
        QTimer::singleShot(1000, this, [this] { settle(false); });
    }
    void KdeJobView::update() {
        if (m_path.isEmpty()) return;
        qint64 total = m_prog->totalBytes.load();
        qint64 done = m_prog->doneBytes.load();
        QString unit = "bytes";
        if (total <= 0) { // zero-byte files: count files instead
            total = m_prog->totalFiles.load();
            done = m_prog->doneFiles.load();
            unit = "files";
        }
        if (total > 0 && (total != m_lastTotal || unit != m_lastUnit)) {
            m_lastTotal = total; m_lastUnit = unit; m_lastDone = -1;
            call("setTotalAmount", {qulonglong(total), unit});
        }
        if (total > 0 && done != m_lastDone) {
            m_lastDone = done;
            call("setProcessedAmount", {qulonglong(qMin(done, total)), unit});
            uint pct = uint(qBound<qint64>(qint64(0), done * 100 / total, qint64(100)));
            if (pct != m_lastPct) {
                m_lastPct = pct;
                call("setPercent", {pct});
            }
        }
        QString cur = m_prog->currentName();
        if (!cur.isEmpty() && cur != m_lastCurrent) {
            m_lastCurrent = cur;
            call("setDescriptionField", {uint(1), QString("File"), cur});
        }
        qint64 df = m_prog->doneFiles.load(), tf = m_prog->totalFiles.load();
        if (tf > 0 && df != m_lastDoneFiles) {
            m_lastDoneFiles = df;
            call("setDescriptionField",
                 {uint(2), QString("Files"),
                  QString("%1/%2").arg(qMin(df, tf)).arg(tf)});
        }
    }
    void KdeJobView::finish(bool cancelled, int failed) {
        abandonPending();
        if (m_path.isEmpty()) return;
        // A partial failure must not read as a clean 100% success in
        // the notification: terminate with the error instead.
        if (!cancelled && failed == 0 && m_lastTotal > 0)
            call("setPercent", {uint(100)});
        call("terminate",
             {cancelled ? QString("Cancelled")
              : failed > 0
                  ? QString("%1 item(s) failed").arg(failed)
                  : QString()});
        disconnectCancel();
        m_path.clear();
    }
    void KdeJobView::onCancelRequested() {
        if (m_prog) m_prog->cancelled = true;
        if (!m_path.isEmpty())
            call("setInfoMessage", {QString("Cancelling\u2026")});
    }
    void KdeJobView::call(const QString &method, const QVariantList &args) {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            "org.kde.JobViewServer", m_path, "org.kde.JobViewV2", method);
        msg.setArguments(args);
        QDBusConnection::sessionBus().asyncCall(msg);
    }
    void KdeJobView::disconnectCancel() {
        if (!m_path.isEmpty())
            QDBusConnection::sessionBus().disconnect(
                "org.kde.JobViewServer", m_path, "org.kde.JobViewV2",
                "cancelRequested", this, SLOT(onCancelRequested()));
    }
    void KdeJobView::settle(bool ok) {
        if (!m_onReady) return;
        auto cb = std::move(m_onReady);
        m_onReady = nullptr;
        cb(ok);
    }
    // Transfer ended (or we are dying) while requestView is still in
    // flight: drop the callback so it never touches dead caller state;
    // the late-reply path above terminates any view that shows up.
    
void KdeJobView::abandonPending() {
        m_onReady = nullptr;
        if (!m_pending) return;
        // We may be destroyed before the reply lands; hand the watcher
        // to the app so a late view is terminated, not orphaned in
        // Plasma's notification area forever.
        auto *w = m_pending;
        m_pending = nullptr;
        disconnect(w, nullptr, this, nullptr);
        w->setParent(qApp);
        connect(w, &QDBusPendingCallWatcher::finished, qApp,
                [](QDBusPendingCallWatcher *ww) {
            QDBusMessage reply = ww->reply();
            ww->deleteLater();
            if (reply.type() != QDBusMessage::ReplyMessage ||
                reply.arguments().isEmpty())
                return;
            QString path =
                reply.arguments().first().value<QDBusObjectPath>().path();
            if (path.isEmpty()) return;
            QDBusMessage term = QDBusMessage::createMethodCall(
                "org.kde.JobViewServer", path, "org.kde.JobViewV2",
                "terminate");
            term << QString();
            QDBusConnection::sessionBus().asyncCall(term);
        });
    }
QByteArray readSymlinkRaw(const QString &path) {
    const QByteArray enc = QFile::encodeName(path);
    for (int size = 256; size <= (1 << 20); size *= 2) {
        QByteArray buf(size, '\0');
        ssize_t n = ::readlink(enc.constData(), buf.data(), size_t(buf.size()));
        if (n < 0) return {};
        if (n < buf.size()) return buf.left(int(n));
    }
    return {};
}
void setPathTimesFromStat(const QString &dst, const struct stat &st, bool noFollow) {
    struct timespec times[2] = {st.st_atim, st.st_mtim};
    ::utimensat(AT_FDCWD, QFile::encodeName(dst).constData(), times,
                noFollow ? AT_SYMLINK_NOFOLLOW : 0);
}
void setPathTimes(const QString &dst, const QString &src, bool noFollow) {
    struct stat st;
    if (::lstat(QFile::encodeName(src).constData(), &st) == 0)
        setPathTimesFromStat(dst, st, noFollow);
}
int renameNoReplace(const QString &from, const QString &to) {
    const QByteArray f = QFile::encodeName(from), t = QFile::encodeName(to);
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (::renameat2(AT_FDCWD, f.constData(), AT_FDCWD, t.constData(),
                    RENAME_NOREPLACE) == 0) return 0;
    if (errno != ENOSYS && errno != EINVAL) return -1;
#endif
    if (QFile::exists(to) || QFileInfo(to).isSymLink()) { errno = EEXIST; return -1; }
    return ::rename(f.constData(), t.constData());
}
bool sameFilePath(const QString &a, const QString &b) {
    if (QDir::cleanPath(a) == QDir::cleanPath(b)) return true;
    // Resolve parent directories only: canonicalFilePath() on a symlink
    // reads the link (updating its atime) and equates link with its target.
    auto ident = [](const QString &p) {
        QFileInfo fi(p);
        QString dir = fi.absolutePath();
        QString canonDir = QFileInfo(dir).canonicalFilePath();
        if (canonDir.isEmpty()) canonDir = dir;
        return QDir::cleanPath(canonDir + "/" + fi.fileName());
    };
    return ident(a) == ident(b);
}
bool isSameOrInside(const QString &child, const QString &parent) {
    QString c = QFileInfo(child).canonicalFilePath();
    QString p = QFileInfo(parent).canonicalFilePath();
    if (c.isEmpty()) c = QDir::cleanPath(QFileInfo(child).absoluteFilePath());
    if (p.isEmpty()) p = QDir::cleanPath(QFileInfo(parent).absoluteFilePath());
    if (p == "/") return c.startsWith('/');
    return c == p || c.startsWith(p + "/");
}
QString partialPathFor(const QString &destDir, const QString &src) {
    static std::atomic<quint64> seq{0};
    QString name = QFileInfo(src).fileName();
    if (name.isEmpty()) name = "item";
    for (;;) {
        QString cand = QDir(destDir).filePath(
            ".photon-partial-" + QString::number(QCoreApplication::applicationPid()) +
            "-" + QString::number(seq.fetch_add(1)) + "-" + name);
        if (!QFile::exists(cand) && !QFileInfo(cand).isSymLink()) return cand;
    }
}
bool copyRecursiveSafe(const QString &src, const QString &dst, TransferProgress *prog, QVector<DirMeta> *dirMeta, const struct stat *knownSrcStat, QVector<LinkMeta> *linkMeta) {
    QFileInfo fi(src);
    if (fi.isSymLink()) {
        // Capture lstat before any path-following lookup bumps symlink atime.
        struct stat st;
        if (knownSrcStat) st = *knownSrcStat;
        else if (::lstat(QFile::encodeName(src).constData(), &st) != 0) return false;
        QByteArray target = readSymlinkRaw(src);
        if (target.isEmpty()) return false;
        if (::symlink(target.constData(), QFile::encodeName(dst).constData()) != 0)
            return false;
        setPathTimesFromStat(dst, st, true);
        if (linkMeta) linkMeta->push_back({dst, st});
        if (prog) { prog->doneBytes += fi.size(); ++prog->doneFiles; }
        return true;
    }
    if (fi.isDir()) {
        if (!QDir().mkpath(dst)) return false;
        for (const QFileInfo &child : QDir(src).entryInfoList(
                 QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
            if (!copyRecursiveSafe(child.filePath(), QDir(dst).filePath(child.fileName()),
                                   prog, dirMeta, nullptr, linkMeta))
                return false;
        if (dirMeta) dirMeta->push_back({dst, src});
        return true;
    }
    struct stat st;
    if (::lstat(QFile::encodeName(src).constData(), &st) != 0) return false;
    if (S_ISFIFO(st.st_mode)) {
        if (::mkfifo(QFile::encodeName(dst).constData(), st.st_mode & 07777) != 0)
            return false;
        ::chmod(QFile::encodeName(dst).constData(), st.st_mode & 07777);
        setPathTimes(dst, src, false);
        return true;
    }
    if (!S_ISREG(st.st_mode)) return false;
    if (prog) prog->setCurrent(src);
    QFile in(src), out(dst);
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly)) return false;
    // Kernel copy (Blodo does the same): reflink/server-side where
    // the fs supports it, no user-space bounce otherwise. Chunked
    // so progress/cancel stay live; any refusal falls back to the
    // buffered loop at the current offset.
    qint64 remaining = qint64(st.st_size);
    bool kernel = true;
    while (kernel && remaining > 0) {
        if (prog && prog->cancelled) return false;
        ssize_t n = ::copy_file_range(int(in.handle()), nullptr,
                                      int(out.handle()), nullptr,
                                      size_t(qMin<qint64>(remaining,
                                                          64 * 1024 * 1024)),
                                      0);
        if (n > 0) {
            remaining -= n;
            if (prog) prog->doneBytes += n;
        } else if (n == 0) {
            break; // source shrank mid-copy
        } else if (errno == EINTR) {
            continue;
        } else {
            kernel = false;
            if (!in.seek(qint64(st.st_size) - remaining) ||
                !out.seek(qint64(st.st_size) - remaining))
                return false;
        }
    }
    if (!kernel) {
        char buf[1024 * 1024];
        while (true) {
            if (prog && prog->cancelled) return false;
            qint64 n = in.read(buf, sizeof(buf));
            if (n < 0) return false;
            if (n == 0) break;
            if (out.write(buf, n) != n) return false;
            if (prog) prog->doneBytes += n;
        }
    } else {
        // Source grew during the kernel copy (log/recording):
        // remaining was the size at open, so the tail is not in
        // dst yet. Buffered-copy it (reads to current EOF), or
        // verifyTree fails a copy the old loop completed.
        struct stat now;
        if (::fstat(int(in.handle()), &now) == 0 &&
            now.st_size > st.st_size) {
            if (!in.seek(st.st_size) || !out.seek(st.st_size))
                return false;
            char buf[1024 * 1024];
            while (true) {
                if (prog && prog->cancelled) return false;
                qint64 n = in.read(buf, sizeof(buf));
                if (n < 0) return false;
                if (n == 0) break;
                if (out.write(buf, n) != n) return false;
                if (prog) prog->doneBytes += n;
            }
        }
    }
    out.close();
    if (prog) ++prog->doneFiles;
    ::chmod(QFile::encodeName(dst).constData(), st.st_mode & 07777);
    setPathTimes(dst, src, false);
    return true;
}
void applyDirMeta(const QVector<DirMeta> &meta) {
    for (const DirMeta &m : meta) {
        struct stat st;
        if (::lstat(QFile::encodeName(m.src).constData(), &st) == 0)
            ::chmod(QFile::encodeName(m.dst).constData(), st.st_mode & 07777);
        setPathTimes(m.dst, m.src, false);
    }
}
void applyLinkMeta(const QVector<LinkMeta> &meta) {
    for (const LinkMeta &m : meta) setPathTimesFromStat(m.dst, m.st, true);
}
bool verifyTree(const QString &a, const QString &b) {
    struct stat sa, sb;
    if (::lstat(QFile::encodeName(a).constData(), &sa) != 0) return false;
    if (::lstat(QFile::encodeName(b).constData(), &sb) != 0) return false;
    if ((sa.st_mode & S_IFMT) != (sb.st_mode & S_IFMT)) return false;
    if (S_ISREG(sa.st_mode)) return sa.st_size == sb.st_size;
    if (S_ISLNK(sa.st_mode)) return readSymlinkRaw(a) == readSymlinkRaw(b);
    if (S_ISFIFO(sa.st_mode)) return true;
    if (!S_ISDIR(sa.st_mode)) return false;
    QStringList an = QDir(a).entryList(QDir::AllEntries | QDir::NoDotAndDotDot |
                                       QDir::Hidden | QDir::System);
    QStringList bn = QDir(b).entryList(QDir::AllEntries | QDir::NoDotAndDotDot |
                                       QDir::Hidden | QDir::System);
    an.sort(); bn.sort();
    if (an != bn) return false;
    for (const QString &n : an)
        if (!verifyTree(QDir(a).filePath(n), QDir(b).filePath(n))) return false;
    return true;
}
qint64 treeSize(const QString &p, const std::atomic<bool> *cancel, qint64 *filesOut) {
    if (cancel && cancel->load()) return 0;
    QFileInfo fi(p);
    if (fi.isSymLink() || !fi.isDir()) {
        if (filesOut) ++*filesOut;
        return fi.size();
    }
    qint64 total = 0;
    for (const QFileInfo &c : QDir(p).entryInfoList(
             QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
        total += treeSize(c.filePath(), cancel, filesOut);
    return total;
}
// Returns {done, skipped}; fills undo record for completed ops.
QString autoRename(const QString &dst) {
    QFileInfo fi(dst);
    QString base = fi.completeBaseName(), ext = fi.suffix();
    if (base.isEmpty()) { base = fi.fileName(); ext.clear(); } // ".bashrc"
    for (int n = 2;; ++n) {
        QString cand = QDir(fi.absolutePath()).filePath(
            base + " (" + QString::number(n) + ")" + (ext.isEmpty() ? "" : "." + ext));
        if (!QFile::exists(cand) && !QFileInfo(cand).isSymLink()) return cand;
    }
}
// Cached preview data follows the file: copy its pack record into the
// destination folder's pack (folders carry their whole pack inside them).
const char *kCachePacks[] = {".previews.pack", ".embeddings-dino.pack",
                                    ".embeddings-clip.pack", ".ocr.pack"};
PreviewPack *cachedPack(QHash<QString, std::shared_ptr<PreviewPack>> &cache, const QString &dir, const char *file) {
    const QString key = dir + "|" + QString::fromLatin1(file);
    auto it = cache.find(key);
    if (it == cache.end()) {
        auto p = std::make_shared<PreviewPack>();
        p->load(dir, file);
        it = cache.insert(key, p);
    }
    return it.value().get();
}
CachedData cachedDataFor(const QString &src, QHash<QString, std::shared_ptr<PreviewPack>> &cache) {
    CachedData out;
    QFileInfo sfi(src);
    if (sfi.isSymLink() || sfi.isDir()) return out;
    for (int i = 0; i < 4; ++i)
        out.payloads[i] = cachedPack(cache, sfi.absolutePath(), kCachePacks[i])
                              ->readRaw(sfi.fileName(),
                                        sfi.lastModified().toSecsSinceEpoch(), sfi.size());
    return out;
}
void storeCachedData(const QString &dst, const CachedData &data, QHash<QString, std::shared_ptr<PreviewPack>> &) {
    QFileInfo dfi(dst);
    if (dfi.isSymLink() || !dfi.exists() || dfi.isDir()) return;
    // Batched async appends (overlay keeps them readable immediately)
    // instead of four synchronous pack writes per transferred file.
    for (int i = 0; i < 4; ++i) {
        if (data.payloads[i].isEmpty()) continue;
        PreviewPack::appendAsyncTo(dfi.absolutePath(), kCachePacks[i],
                                   dfi.fileName(),
                                   dfi.lastModified().toSecsSinceEpoch(),
                                   dfi.size(), data.payloads[i]);
    }
}
bool movePathNoOverwrite(const QString &src, const QString &dst, TransferProgress *prog) {
    if (QFile::exists(dst) || QFileInfo(dst).isSymLink()) return false;
    if (renameNoReplace(src, dst) == 0) return true;
    if (errno != EXDEV) return false;
    const QString destDir = QFileInfo(dst).absolutePath();
    QString partial = partialPathFor(destDir, dst);
    QVector<DirMeta> dirMeta;
    QVector<LinkMeta> linkMeta;
    bool ok = copyRecursiveSafe(src, partial, prog, &dirMeta, nullptr, &linkMeta) &&
              verifyTree(src, partial);
    if (ok) {
        applyDirMeta(dirMeta);
        applyLinkMeta(linkMeta);
        ok = renameNoReplace(partial, dst) == 0;
    }
    if (!ok) { removePartial(partial); return false; }
    if (!removePathWithPerms(src)) {
        removePartial(dst);
        return false;
    }
    return true;
}
QPair<int, int> transferPaths(const QStringList &paths, const QString &destDir, bool copy, QVector<UndoOp> *undo, bool forceCopyPath, const QHash<QString, int> *decisions, QStringList *newConflicts, TransferProgress *prog, const QHash<QString, qint64> *knownSizes, const QHash<QString, qint64> *knownFiles) {
    int done = 0, skipped = 0;
    QString dest = QDir::cleanPath(destDir);
    if (!QFileInfo(dest).isDir()) return {0, int(paths.size())};
    QHash<QString, std::shared_ptr<PreviewPack>> packCache;
    for (const QString &rawSrc : paths) {
        if (prog && prog->cancelled) { ++skipped; continue; }
        QString src = QDir::cleanPath(rawSrc);
        QString dst = QDir(dest).filePath(QFileInfo(src).fileName());
        struct stat srcLstat{};
        bool haveSrcLstat = ::lstat(QFile::encodeName(src).constData(), &srcLstat) == 0;
        QFileInfo sfi(src);
        if (!sfi.exists() && !sfi.isSymLink()) { ++skipped; continue; }
        bool intoItself = sfi.isDir() && !sfi.isSymLink() && isSameOrInside(dest, src);
        if (sameFilePath(src, dst) || intoItself) { ++skipped; continue; }
        QString trashed;
        if (QFile::exists(dst) || QFileInfo(dst).isSymLink()) {
            int act = decisions ? decisions->value(src, -1) : -1;
            if (act == ConflictRename) {
                dst = autoRename(dst);
            } else if (act == ConflictReplace) {
                if (!QFile::moveToTrash(dst, &trashed)) { ++skipped; continue; }
            } else {
                if (act < 0 && newConflicts) newConflicts->push_back(src);
                ++skipped; continue;
            }
        }
        CachedData cached = cachedDataFor(src, packCache);
        bool ok = false;
        if (!copy && !forceCopyPath && renameNoReplace(src, dst) == 0) {
            ok = true;
            // Progress from the caller's precomputed size; never re-walk
            // the renamed tree just to move a progress bar.
            if (prog) {
                prog->setCurrent(src);
                prog->doneBytes += knownSizes ? knownSizes->value(src, 0)
                                               : (sfi.isDir() ? 0 : sfi.size());
                // Renamed tree: files counted in the caller's sizing
                // walk. (Walking src here counted nothing: it was
                // just renamed away.)
                prog->doneFiles += knownFiles ? knownFiles->value(src, 1) : 1;
            }
        } else if (QFile::exists(dst) || QFileInfo(dst).isSymLink()) {
            if (!trashed.isEmpty()) movePathNoOverwrite(trashed, dst);
        } else {
            QString partial = partialPathFor(dest, src);
            QVector<DirMeta> dirMeta;
            QVector<LinkMeta> linkMeta;
            bool copied = copyRecursiveSafe(src, partial, prog, &dirMeta,
                                            haveSrcLstat ? &srcLstat : nullptr,
                                            &linkMeta) &&
                          verifyTree(src, partial);
            if (copied) {
                applyDirMeta(dirMeta);
                applyLinkMeta(linkMeta);
                copied = renameNoReplace(partial, dst) == 0;
            }
            if (!copied) {
                removePartial(partial);
                if (!trashed.isEmpty()) movePathNoOverwrite(trashed, dst);
            } else if (copy) {
                ok = true;
            } else {
                ok = removePathWithPerms(src);
                if (!ok) {
                    removePartial(dst);
                    if (!trashed.isEmpty()) movePathNoOverwrite(trashed, dst);
                }
            }
        }
        if (ok) {
            ++done;
            storeCachedData(dst, cached, packCache);
            if (undo) undo->push_back({src, dst, copy, trashed});
        } else ++skipped;
    }
    return {done, skipped};
}
QString undoLastTransfer() {
    if (undoStack().isEmpty()) return "Nothing to undo";
    QVector<UndoOp> ops = undoStack().takeLast();
    int done = 0;
    for (int i = ops.size() - 1; i >= 0; --i) {
        const UndoOp &op = ops[i];
        if (op.wasTrash) { // restore: dst (in Trash) -> src (original)
            QDir().mkpath(QFileInfo(op.src).absolutePath());
            QString dst = op.src;
            if (QFile::exists(dst) || QFileInfo(dst).isSymLink())
                dst = autoRename(dst); // never overwrite
            if (movePathNoOverwrite(op.dst, dst)) {
                QFile::remove(QDir::cleanPath(
                    QFileInfo(op.dst).absolutePath() + "/../info/" +
                    QFileInfo(op.dst).fileName() + ".trashinfo"));
                pinboardMoved(op.dst, dst);
                invalidateListingCache(QFileInfo(dst).absolutePath());
                invalidateListingCache(QFileInfo(op.dst).absolutePath());
                ++done;
            }
            continue;
        }
        if (!op.trashed.isEmpty()) {
            if (op.wasCopy) {
                bool restored = false;
                if (!QFile::exists(op.dst) && !QFileInfo(op.dst).isSymLink()) {
                    restored = movePathNoOverwrite(op.trashed, op.dst);
                } else {
                    QString hold = partialPathFor(QFileInfo(op.dst).absolutePath(), op.dst);
                    if (renameNoReplace(op.dst, hold) == 0) {
                        restored = movePathNoOverwrite(op.trashed, op.dst);
                        if (!restored) renameNoReplace(hold, op.dst);
                        else removePartial(hold);
                    }
                }
                if (restored) { pinboardMoved(op.trashed, op.dst); ++done; }
            } else {
                // Move-replace undo: send the incoming item back to its
                // original path first (never delete it), then restore the
                // original destination from Trash.
                if (movePathNoOverwrite(op.dst, op.src) &&
                    movePathNoOverwrite(op.trashed, op.dst)) {
                    pinboardMoved(op.dst, op.src);
                    pinboardMoved(op.trashed, op.dst);
                    ++done;
                }
            }
        } else if (op.wasCopy) {
            if (removePartial(op.dst)) ++done;
        } else if (movePathNoOverwrite(op.dst, op.src)) {
            pinboardMoved(op.dst, op.src);
            // Undoing a cut out of Trash puts the item back: its
            // .trashinfo was removed on the way out, recreate it.
            if (QFileInfo(op.src).absolutePath() == photonTrashFilesDir()) {
                QString info = QDir::cleanPath(photonTrashFilesDir() +
                    "/../info/" + QFileInfo(op.src).fileName() + ".trashinfo");
                QDir().mkpath(QFileInfo(info).absolutePath());
                QFile f(info);
                if (f.open(QIODevice::WriteOnly))
                    f.write("[Trash Info]\nPath=" +
                            QUrl::toPercentEncoding(op.dst, "/") +
                            "\nDeletionDate=" +
                            QDateTime::currentDateTime()
                                .toString("yyyy-MM-ddThh:mm:ss").toUtf8() +
                            "\n");
            }
            ++done;
        }
    }
    return QString("Undid %1 of %2").arg(done).arg(ops.size());
}
// Pre-scan conflict dialog: decide everything BEFORE anything moves, so a
// long transfer never pauses halfway waiting on the user.
QString fileHash(const QString &p) {
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(&f);
    return QString::fromLatin1(h.result().toHex());
}
QString identicalVerdict(const QString &a, const QString &b) {
    QFileInfo fa(a), fb(b);
    if (fa.isDir() || fb.isDir()) return "folders";
    if (fa.size() != fb.size()) return "different size";
    if (fa.size() > (qint64(2) << 30)) return "same size (too big to hash quickly)";
    return fileHash(a) == fileHash(b) ? "IDENTICAL (same hash)" : "same size, different content";
}
QImage conflictThumb(const QString &p) {
    QFileInfo fi(p);
    if (fi.isDir()) return {};
    Kind k = kindOf(fi.fileName(), false);
    if (k == Kind::Image) return decodeImage(p, 96);
    if (k == Kind::Pdf) return makePdfThumb(p, 96);
    if (k == Kind::Video) return makeVideoPoster(p);
    return {};
}
QString conflictInfo(const QString &src, const QString &dst, const QString &verdict) {
    QFileInfo fs(src), fd(dst);
    return QString("<b>%1</b><br>incoming: %2 · %3<br>existing: %4 · %5<br><i>%6</i>")
        .arg(fs.fileName(), humanSize(fs.isDir() ? treeSize(src) : fs.size()),
             fs.lastModified().toString("yyyy-MM-dd hh:mm"),
             humanSize(fd.isDir() ? treeSize(dst) : fd.size()),
             fd.lastModified().toString("yyyy-MM-dd hh:mm"), verdict);
}
    ConflictDialog::ConflictDialog(const QStringList &srcs, const QString &destDir, bool copy, QWidget *parent) : QDialog(parent), m_job(QSharedPointer<ConflictJob>::create()) {
        setWindowTitle(QString("%1 conflicts — decide before anything %2")
                           .arg(srcs.size()).arg(copy ? "copies" : "moves"));
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(new QLabel(
            "These names already exist in the destination. Nothing has been "
            "moved yet. Replace sends the existing file to Trash (recoverable)."));
        auto *scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        auto *inner = new QWidget;
        auto *rows = new QVBoxLayout(inner);
        const int n = srcs.size();
        m_job->thumbsA.resize(n); m_job->thumbsB.resize(n);
        m_job->infos.resize(n); m_job->verdicts.resize(n);
        m_job->ready.resize(n);
        m_job->ready.fill(0);
        m_touched.fill(false, n);
        for (int i = 0; i < n; ++i) {
            const QString &src = srcs[i];
            QString dst = QDir(destDir).filePath(QFileInfo(src).fileName());
            m_dsts << dst;
            auto *ta = new QLabel, *tb = new QLabel;
            for (QLabel *l : {ta, tb}) {
                l->setFixedSize(84, 64);
                l->setAlignment(Qt::AlignCenter);
            }
            ta->setText(QFileInfo(src).isDir() ? "📁" : QFileInfo(src).suffix().toUpper());
            tb->setText(QFileInfo(dst).isDir() ? "📁" : QFileInfo(dst).suffix().toUpper());
            auto *row = new QHBoxLayout;
            row->addWidget(ta);
            row->addWidget(new QLabel("→"));
            row->addWidget(tb);
            auto *info = new QLabel(QString("<b>%1</b><br>checking…").arg(QFileInfo(src).fileName()));
            row->addWidget(info, 1);
            auto *combo = new QComboBox;
            combo->addItems({"Skip", "Replace (existing to Trash)", "Rename"});
            combo->setCurrentIndex(ConflictRename);
            connect(combo, QOverload<int>::of(&QComboBox::activated), this,
                    [this, i] { m_touched[i] = true; });
            row->addWidget(combo);
            rows->addLayout(row);
            m_srcs << src;
            m_thumbsA << ta;
            m_thumbsB << tb;
            m_infos << info;
            m_combos << combo;
        }
        scroll->setWidget(inner);
        layout->addWidget(scroll, 1);
        auto *bulk = new QHBoxLayout;
        for (auto [label, act] : {qMakePair("Skip all", 0), qMakePair("Replace all", 1),
                                  qMakePair("Rename all", 2)}) {
            auto *b = new QPushButton(label);
            connect(b, &QPushButton::clicked, this, [this, act] {
                for (int i = 0; i < m_combos.size(); ++i) {
                    m_touched[i] = true;
                    m_combos[i]->setCurrentIndex(act);
                }
            });
            bulk->addWidget(b);
        }
        bulk->addStretch();
        auto *cancel = new QPushButton("Cancel transfer");
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        bulk->addWidget(cancel);
        auto *go = new QPushButton(copy ? "Copy with these choices" : "Move with these choices");
        go->setDefault(true);
        connect(go, &QPushButton::clicked, this, &QDialog::accept);
        bulk->addWidget(go);
        layout->addLayout(bulk);
        resize(760, qMin(620, 180 + int(srcs.size()) * 96));
        m_poll.setInterval(100);
        connect(&m_poll, &QTimer::timeout, this, [this] { applyResults(); });
        m_poll.start();
        QStringList dsts = m_dsts;
        for (int shard = 0; shard < 2; ++shard) {
            QSharedPointer<ConflictJob> job = m_job;
            (void)QtConcurrent::run([job, srcs, dsts, shard] {
                for (int i = shard; i < srcs.size() && job->alive; i += 2) {
                    QImage a = conflictThumb(srcs[i]);
                    if (!job->alive) return;
                    QImage b = conflictThumb(dsts[i]);
                    if (!job->alive) return;
                    QString verdict = identicalVerdict(srcs[i], dsts[i]);
                    if (!job->alive) return;
                    QString info = conflictInfo(srcs[i], dsts[i], verdict);
                    if (!job->alive) return;
                    QMutexLocker lock(&job->mutex);
                    job->thumbsA[i] = a;
                    job->thumbsB[i] = b;
                    job->infos[i] = info;
                    job->verdicts[i] = verdict;
                    job->ready[i] = 1;
                }
            });
        }
    }
    ConflictDialog::~ConflictDialog() {
        m_poll.stop();
        if (m_job) m_job->alive = false;
    }
    QHash<QString, int> ConflictDialog::decisions() const {
        QHash<QString, int> out;
        for (int i = 0; i < m_srcs.size(); ++i) out[m_srcs[i]] = m_combos[i]->currentIndex();
        return out;
    }
    void ConflictDialog::applyResults() {
        QVector<Pending> pending;
        {
            QMutexLocker lock(&m_job->mutex);
            for (int i = 0; i < m_job->ready.size(); ++i) {
                if (!m_job->ready[i]) continue;
                pending.push_back({i, m_job->thumbsA[i], m_job->thumbsB[i],
                                   m_job->infos[i], m_job->verdicts[i]});
                m_job->ready[i] = 0;
            }
        }
        for (const Pending &p : pending) {
            if (!p.a.isNull())
                m_thumbsA[p.i]->setPixmap(QPixmap::fromImage(p.a).scaled(
                    84, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            if (!p.b.isNull())
                m_thumbsB[p.i]->setPixmap(QPixmap::fromImage(p.b).scaled(
                    84, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            m_infos[p.i]->setText(p.info);
            if (p.verdict.startsWith("IDENTICAL") && !m_touched[p.i] &&
                m_combos[p.i]->currentIndex() == ConflictRename)
                m_combos[p.i]->setCurrentIndex(ConflictReplace);
        }
    }
SimDesc simDescriptor(const QImage &src, const QVector<float> &hist) {
    SimDesc d;
    d.hist = hist;
    QImage g = src.scaled(32, 32, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                   .convertToFormat(QImage::Format_Grayscale8);
    double px[32][32];
    for (int y = 0; y < 32; ++y) {
        const uchar *line = g.constScanLine(y);
        for (int x = 0; x < 32; ++x) px[y][x] = line[x];
    }
    // Precomputed cosine tables (was 2 cos() per inner iteration) and
    // separable DCT: rows then columns, same coefficients.
    struct CosTable { double t[8][32]; };
    static const CosTable cosTable = [] {
        CosTable c{};
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 32; ++x)
                c.t[u][x] = std::cos((2 * x + 1) * u * M_PI / 64.0);
        return c;
    }();
    const auto &cosT = cosTable.t;
    double rows[32][8] = {};
    for (int y = 0; y < 32; ++y)
        for (int u = 0; u < 8; ++u) {
            double acc = 0;
            for (int x = 0; x < 32; ++x) acc += px[y][x] * cosT[u][x];
            rows[y][u] = acc;
        }
    double dct[8][8], sum = 0;
    for (int v = 0; v < 8; ++v)
        for (int u = 0; u < 8; ++u) {
            double acc = 0;
            for (int y = 0; y < 32; ++y) acc += rows[y][u] * cosT[v][y];
            dct[v][u] = acc;
            if (u || v) sum += acc;
        }
    double avg = sum / 63.0;
    quint64 h = 0;
    for (int v = 0; v < 8; ++v)
        for (int u = 0; u < 8; ++u)
            h = (h << 1) | (dct[v][u] > avg ? 1 : 0);
    d.phash = h;
    QImage small = src.scaled(4, 4, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                       .convertToFormat(QImage::Format_RGB32);
    for (int y = 0; y < 4; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(small.constScanLine(y));
        for (int x = 0; x < 4; ++x) {
            int i = (y * 4 + x) * 3;
            d.layout[i] = qRed(line[x]) / 255.0f;
            d.layout[i + 1] = qGreen(line[x]) / 255.0f;
            d.layout[i + 2] = qBlue(line[x]) / 255.0f;
        }
    }
    QImage e = src.scaled(64, 64, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                   .convertToFormat(QImage::Format_Grayscale8);
    double total = 0;
    for (int y = 1; y < 63; ++y) {
        const uchar *up = e.constScanLine(y - 1);
        const uchar *mid = e.constScanLine(y);
        const uchar *down = e.constScanLine(y + 1);
        for (int x = 1; x < 63; ++x) {
            double gx = mid[x + 1] - mid[x - 1];
            double gy = down[x] - up[x];
            double mag = std::hypot(gx, gy);
            if (mag < 24) continue;
            double ang = std::atan2(gy, gx);
            if (ang < 0) ang += M_PI;
            int bin = qMin(7, int(ang / M_PI * 8));
            d.edges[bin] += float(mag);
            total += mag;
        }
    }
    if (total > 0) for (float &v : d.edges) v /= float(total);
    return d;
}
float simDistance(const SimDesc &a, const SimDesc &b) {
    float ph = __builtin_popcountll(a.phash ^ b.phash) / 64.0f;
    float layout = 0;
    for (int i = 0; i < 48; ++i) layout += std::abs(a.layout[i] - b.layout[i]);
    layout /= 48.0f;
    float hist = 0;
    for (int i = 0; i < 15 && i < a.hist.size() && i < b.hist.size(); ++i)
        hist += std::abs(a.hist[i] - b.hist[i]);
    hist /= 2.0f;
    float edges = 0;
    for (int i = 0; i < 8; ++i) edges += std::abs(a.edges[i] - b.edges[i]);
    edges /= 2.0f;
    return 0.35f * ph + 0.35f * layout + 0.15f * hist + 0.15f * edges;
}
// Duplicate grouping over DINO embeddings (cosine > 0.92). Small n:
// exact brute force (original greedy seeding). Large n: random-projection
// LSH candidate generation (8 tables x 4 sign bits; at the 0.92 threshold
// a true pair shares a bucket with ~99.9% probability, nearer duplicates
// higher) + exact cosine verification of every candidate, union-find
// grouping. Recall risk is only for pairs sitting exactly at threshold.
QHash<QString, int> findDuplicateGroups(const QVector<Entry> &entries, const std::atomic<bool> *cancel) {
    QVector<int> idx;
    for (int i = 0; i < entries.size(); ++i)
        if (!entries[i].dinoEmb.isEmpty()) idx.push_back(i);
    QVector<int> parent(entries.size());
    for (int i = 0; i < parent.size(); ++i) parent[i] = i;
    std::function<int(int)> find = [&](int x) {
        return parent[x] == x ? x : parent[x] = find(parent[x]);
    };
    auto unite = [&](int a, int b) {
        a = find(a); b = find(b);
        if (a != b) parent[qMax(a, b)] = qMin(a, b);
    };
    auto verify = [&](int a, int b) {
        if (Embed::cosine(entries[a].dinoEmb, entries[b].dinoEmb) > 0.92f)
            unite(a, b);
    };
    const int n = idx.size();
    if (n < 2000) {
        for (int a = 0; a < n; ++a) {
            if (cancel && cancel->load()) return {};
            for (int b = a + 1; b < n; ++b) verify(idx[a], idx[b]);
        }
    } else {
        const int dim = entries[idx[0]].dinoEmb.size();
        const int kTables = 8, kBits = 4, kPlanes = kTables * kBits;
        // Deterministic Gaussian-ish hyperplanes (splitmix64 + Box-Muller
        // would be overkill; uniform[-1,1] signs work the same for LSH).
        QVector<QVector<float>> planes(kPlanes, QVector<float>(dim));
        quint64 state = 0x9E3779B97F4A7C15ull;
        auto nextRand = [&] {
            state += 0x9E3779B97F4A7C15ull;
            quint64 z = state;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        };
        for (auto &plane : planes)
            for (float &v : plane)
                v = float(nextRand() % 2000000) / 1000000.0f - 1.0f;
        QVector<QHash<int, QVector<int>>> buckets(kTables);
        for (int ii = 0; ii < n; ++ii) {
            if (cancel && (ii & 1023) == 0 && cancel->load()) return {};
            const QVector<float> &emb = entries[idx[ii]].dinoEmb;
            if (emb.size() != dim) continue;
            for (int t = 0; t < kTables; ++t) {
                int key = 0;
                for (int b = 0; b < kBits; ++b) {
                    const QVector<float> &plane = planes[t * kBits + b];
                    double dot = 0;
                    for (int d = 0; d < dim; ++d) dot += double(plane[d]) * emb[d];
                    if (dot >= 0) key |= (1 << b);
                }
                buckets[t][key].push_back(idx[ii]);
            }
        }
        QSet<quint64> seen;
        for (const auto &table : buckets)
            for (const QVector<int> &bucket : table) {
                if (cancel && cancel->load()) return {};
                for (int a = 0; a < bucket.size(); ++a)
                    for (int b = a + 1; b < bucket.size(); ++b) {
                        const quint64 pairKey =
                            (quint64(quint32(qMin(bucket[a], bucket[b]))) << 32) |
                            quint32(qMax(bucket[a], bucket[b]));
                        if (seen.contains(pairKey)) continue;
                        seen.insert(pairKey);
                        verify(bucket[a], bucket[b]);
                    }
            }
    }
    QHash<int, int> groupId;
    QHash<int, int> groupSize;
    for (int i : idx) groupSize[find(i)]++;
    QHash<QString, int> out;
    int groups = 0;
    for (int i : idx) {
        const int root = find(i);
        if (groupSize.value(root) < 2) continue;
        if (!groupId.contains(root)) groupId.insert(root, groups++);
        out[entries[i].path] = groupId.value(root);
    }
    return out;
}
// Pinboards: plain JSON in ~/.local/share/photon/pinboards/<name>.json
// Agent-accessible by design. Entries track path + sha256 + size so moves
// (Photon updates path; other tools -> hash relink search) survive.
QString pinboardDir() {
    const QString override = qEnvironmentVariable("PHOTON_PINBOARD_DIR");
    if (!override.isEmpty()) return QDir::cleanPath(override);
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           "/photon/pinboards";
}
// Global embedding cache: content/metadata key -> dino/clip records, so
// externally moved files never need re-indexing. Append-only JSON-lines
// log (hash-cache.log) with periodic compaction; the legacy whole-file
// hash-cache.json is read once as a migration source. OCR text and face
// embeddings are NOT stored globally (plaintext/biometric leak outside
// a vault): they live only in the per-folder pack, and legacy records
// carrying them are stripped on load. Lookup is metadata-first
// (dev/inode/size/mtime); full-file SHA-256 only on a metadata miss and
// only for files up to 256 MB -- a multi-GB video is never read whole
// just to find its poster embeddings.
QString hashCacheDir() {
    const QString override = qEnvironmentVariable("PHOTON_HASH_CACHE_DIR");
    if (!override.isEmpty()) return QDir::cleanPath(override);
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           "/photon";
}
QString hashCacheLogPath() { return hashCacheDir() + "/hash-cache.log"; }
QString hashCacheLegacyPath() { return hashCacheDir() + "/hash-cache.json"; }
QMutex &hashCacheMutex() { static QMutex m; return m; }
HashCacheState &hashCacheState() { static HashCacheState s; return s; }
QJsonObject hashCacheSanitize(QJsonObject rec) {
    rec.remove("ocr"); rec.remove("faces");
    return rec;
}
// By value: callers pass st.order.last(); removeAll would free
// the referenced QString's data before append reads it (UAF).
void hashCacheTouchLocked(HashCacheState &st, QString key) {
    st.order.removeAll(key);
    st.order.append(key);
    const int kMaxRecords = 8000;
    while (st.records.size() > kMaxRecords && !st.order.isEmpty()) {
        const QString victim = st.order.takeFirst();
        st.records.remove(victim);
        for (auto it = st.metaToKey.begin(); it != st.metaToKey.end();)
            it = it.value() == victim ? st.metaToKey.erase(it) : std::next(it);
    }
}
void hashCacheLoadLocked(HashCacheState &st) {
    if (st.loaded) return;
    st.loaded = true;
    QFile legacy(hashCacheLegacyPath());
    if (legacy.open(QIODevice::ReadOnly)) {
        const QJsonObject obj = QJsonDocument::fromJson(legacy.readAll()).object();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            st.records.insert(it.key(), hashCacheSanitize(it.value().toObject()));
            st.order.append(it.key());
        }
    }
    QFile log(hashCacheLogPath());
    if (log.open(QIODevice::ReadOnly)) {
        while (!log.atEnd()) {
            const QByteArray line = log.readLine().trimmed();
            if (line.isEmpty()) continue;
            ++st.logLines;
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            const QString key = o["k"].toString();
            if (!key.isEmpty() && o.contains("r")) {
                st.records.insert(key, hashCacheSanitize(o["r"].toObject()));
                st.order.removeAll(key); st.order.append(key);
            }
            const QString meta = o["m"].toString();
            if (!meta.isEmpty() && !key.isEmpty()) st.metaToKey.insert(meta, key);
        }
    }
    // Cap on load too: touch-eviction alone let a huge log
    // retain every record (embeddings as JSON) all session.
    if (!st.order.isEmpty()) hashCacheTouchLocked(st, st.order.last());
    while (st.metaToKey.size() > 16000 && !st.metaToKey.isEmpty())
        st.metaToKey.erase(st.metaToKey.begin());
}
void hashCacheAppendLocked(HashCacheState &st, const QString &key, const QJsonObject *rec, const QString &meta) {
    QDir().mkpath(hashCacheDir());
    QFile f(hashCacheLogPath());
    if (!f.open(QIODevice::Append)) return;
    QJsonObject o;
    o["k"] = key;
    if (rec) o["r"] = *rec;
    if (!meta.isEmpty()) o["m"] = meta;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
    f.write("\n");
    f.flush(); // append is the durability point; no whole-file rewrite
    ++st.logLines;
}
// Compact when the log is mostly superseded lines. Runs under the cache
// mutex on a worker thread; appends already made the data durable, so
// close never blocks on this.
void hashCacheCompactLocked(HashCacheState &st) {
    if (st.logLines <= qMax<qint64>(4096, st.records.size() * 2)) return;
    QDir().mkpath(hashCacheDir());
    QSaveFile f(hashCacheLogPath());
    if (!f.open(QIODevice::WriteOnly)) return;
    qint64 lines = 0;
    for (const QString &key : st.order) {
        auto it = st.records.constFind(key);
        if (it == st.records.constEnd()) continue;
        QJsonObject o; o["k"] = key; o["r"] = it.value();
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        f.write("\n"); ++lines;
    }
    for (auto it = st.metaToKey.constBegin(); it != st.metaToKey.constEnd(); ++it) {
        if (!st.records.contains(it.value())) continue;
        QJsonObject o; o["k"] = it.value(); o["m"] = it.key();
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        f.write("\n"); ++lines;
    }
    if (f.commit()) st.logLines = lines;
}
void hashCacheFlushAsync() {
    (void)QtConcurrent::run([] {
        QMutexLocker lock(&hashCacheMutex());
        HashCacheState &st = hashCacheState();
        hashCacheLoadLocked(st);
        hashCacheCompactLocked(st);
    });
}
QString hashCacheMetaKey(const QString &path) {
    struct stat st{};
    if (::stat(QFile::encodeName(path).constData(), &st) != 0) return {};
    return QString("meta:%1:%2:%3:%4.%5")
        .arg(qulonglong(st.st_dev)).arg(qulonglong(st.st_ino))
        .arg(qint64(st.st_size)).arg(qint64(st.st_mtim.tv_sec))
        .arg(qint64(st.st_mtim.tv_nsec));
}
QJsonObject hashCacheLookup(const QString &key) {
    if (key.isEmpty()) return {};
    QMutexLocker lock(&hashCacheMutex());
    HashCacheState &st = hashCacheState();
    hashCacheLoadLocked(st);
    auto it = st.records.constFind(key);
    if (it == st.records.constEnd()) return {};
    hashCacheTouchLocked(st, key);
    return it.value();
}
QJsonObject hashCacheLookupMeta(const QString &metaKey) {
    if (metaKey.isEmpty()) return {};
    QMutexLocker lock(&hashCacheMutex());
    HashCacheState &st = hashCacheState();
    hashCacheLoadLocked(st);
    const QString key = st.metaToKey.value(metaKey);
    auto it = key.isEmpty() ? st.records.constEnd() : st.records.constFind(key);
    if (it == st.records.constEnd()) return {};
    hashCacheTouchLocked(st, key);
    return it.value();
}
// Store under sha (or metaKey itself for large files never hashed) and
// remember the metadata mapping so the next lookup needs no file read.
void hashCacheStore(const QString &key, const QJsonObject &recIn, const QString &metaKey) {
    if (key.isEmpty()) return;
    QMutexLocker lock(&hashCacheMutex());
    HashCacheState &st = hashCacheState();
    hashCacheLoadLocked(st);
    // Merge: a job that computed only one model (or none) must never
    // erase the other model's cached vector with an empty value.
    QJsonObject rec = st.records.value(key);
    const QJsonObject clean = hashCacheSanitize(recIn);
    for (auto it = clean.constBegin(); it != clean.constEnd(); ++it)
        if (!it.value().toString().isEmpty()) rec[it.key()] = it.value();
    const bool isNew = !st.records.contains(key) ||
                       st.records.value(key) != rec;
    st.records.insert(key, rec);
    hashCacheTouchLocked(st, key);
    const bool metaNew = !metaKey.isEmpty() && st.metaToKey.value(metaKey) != key;
    if (!metaKey.isEmpty()) st.metaToKey.insert(metaKey, key);
    if (isNew || metaNew)
        hashCacheAppendLocked(st, key, isNew ? &rec : nullptr,
                              metaNew ? metaKey : QString());
}
void hashCacheResetForTest() {
    QMutexLocker lock(&hashCacheMutex());
    hashCacheState() = HashCacheState();
}
QString fileSha256(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f)) return {};
    return QString::fromLatin1(h.result().toHex());
}
QMutex &pinboardMutex() {
    static QMutex m; return m;
}
QJsonArray loadPinboard(const QString &name) {
    QFile f(pinboardDir() + "/" + name + ".json");
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object()["items"].toArray();
}
bool savePinboard(const QJsonArray &items, const QString &name) {
    QDir().mkpath(pinboardDir());
    QJsonObject root;
    root["name"] = name;
    root["items"] = items;
    QSaveFile f(pinboardDir() + "/" + name + ".json");
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return f.commit();
}
QStringList pinboardNames() {
    QStringList out;
    for (const QFileInfo &fi : QDir(pinboardDir()).entryInfoList({"*.json"}, QDir::Files))
        out << fi.completeBaseName();
    if (!out.contains("default")) out.prepend("default");
    out.sort();
    return out;
}
QString pinboardAdd(const QString &path, const QString &board) {
    QString abs = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    {
        QMutexLocker lock(&pinboardMutex());
        QJsonArray items = loadPinboard(board);
        for (const QJsonValue &v : items)
            if (v.toObject()["path"].toString() == abs) return "Already pinned";
    }
    // Hash large files outside the lock; re-check after re-acquiring so two
    // concurrent adds of the same path still leave one entry.
    QString sha256 = fileSha256(abs);
    qint64 size = QFileInfo(abs).size();
    QMutexLocker lock(&pinboardMutex());
    QJsonArray items = loadPinboard(board);
    for (const QJsonValue &v : items)
        if (v.toObject()["path"].toString() == abs) return "Already pinned";
    QJsonObject o;
    o["path"] = abs;
    o["sha256"] = sha256;
    o["size"] = size;
    o["added"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    items.append(o);
    if (!savePinboard(items, board)) return "Pin failed";
    return "Pinned " + QFileInfo(abs).fileName();
}
void pinboardMoved(const QString &from, const QString &to) {
    QMutexLocker lock(&pinboardMutex());
    for (const QString &board : pinboardNames()) {
        QJsonArray items = loadPinboard(board);
        bool changed = false;
        for (int i = 0; i < items.size(); ++i) {
            QJsonObject o = items[i].toObject();
            if (o["path"].toString() == QDir::cleanPath(from)) {
                o["path"] = QDir::cleanPath(to);
                items[i] = o;
                changed = true;
            }
        }
        if (changed) savePinboard(items, board);
    }
}
QStringList normalizedLocalPaths(const QStringList &in) {
    QStringList out;
    out.reserve(in.size());
    for (const QString &p : in)
        out << QDir::cleanPath(QFileInfo(p).absoluteFilePath());
    out.removeDuplicates();
    out.sort();
    return out;
}
    void CropLabel::mousePressEvent(QMouseEvent *e) { m_start = e->pos(); m_cur = e->pos(); }
    void CropLabel::mouseMoveEvent(QMouseEvent *e) { m_cur = e->pos(); update(); }
    void CropLabel::mouseReleaseEvent(QMouseEvent *e) {
        QRect r = QRect(m_start, e->pos()).normalized();
        if (r.width() < 8 || r.height() < 8) return;
        QRect src(int(r.x() * m_scale), int(r.y() * m_scale),
                  int(r.width() * m_scale), int(r.height() * m_scale));
        emit cropped(m_img.copy(src.intersected(m_img.rect())));
    }
    void CropLabel::paintEvent(QPaintEvent *e) {
        QLabel::paintEvent(e);
        if (!m_start.isNull()) {
            QPainter p(this);
            p.setPen(QPen(QColor(80, 200, 255), 2));
            p.drawRect(QRect(m_start, m_cur).normalized());
        }
    }
// ---- Face destination sorter: folder centroids only, no global DB.
// Root path persisted in QSettings; centroids recomputed from each
// subfolder's own .photon.pack face records on every run.
QString faceDestRoot() {
    return appSettings().value("faceDestRoot").toString();
}
void setFaceDestRoot(const QString &p) {
    QSettings &st = appSettings();
    if (p.isEmpty()) st.remove("faceDestRoot");
    else st.setValue("faceDestRoot", QDir::cleanPath(p));
}
QVector<QVector<float>> parseFacePayload(const QByteArray &raw) {
    QVector<QVector<float>> out;
    if (!raw.startsWith("F2") || raw.size() < 3) return out;
    int count = quint8(raw[2]), off = 3;
    for (int i = 0; i < count && off + 2 <= raw.size(); ++i) {
        quint16 dim; memcpy(&dim, raw.constData() + off, 2); off += 2;
        QVector<float> v;
        for (int k = 0; k < dim && off + 2 <= raw.size(); ++k) {
            quint16 h; memcpy(&h, raw.constData() + off, 2); off += 2;
            v.push_back(halfToFloat(h));
        }
        if (v.size() >= 16) out.push_back(v);
    }
    return out;
}
QVector<float> normalizedVec(QVector<float> v) {
    double n = 0; for (float x : v) n += double(x) * x;
    n = std::sqrt(n);
    if (n > 0) for (float &x : v) x = float(x / n);
    return v;
}
// All pack face vectors in a folder, tagged by file index.
QVector<QPair<int, QVector<float>>> folderPackFaces(const QString &dir) {
    QVector<QPair<int, QVector<float>>> out;
    PreviewPack pack; pack.load(dir, ".face.pack");
    const auto infos = QDir(dir).entryInfoList(QDir::Files | QDir::NoDotAndDotDot,
                                               QDir::Name);
    int scanned = 0;
    for (int i = 0; i < infos.size() && scanned < 20000; ++i, ++scanned) {
        const QFileInfo &fi = infos[i];
        if (kindOf(fi.fileName(), false) != Kind::Image &&
            kindOf(fi.fileName(), false) != Kind::Video) continue;
        auto faces = parseFacePayload(pack.readRaw(
            fi.fileName(), fi.lastModified().toSecsSinceEpoch(), fi.size()));
        for (auto &f : faces) out.push_back({i, f});
    }
    return out;
}
// Most common face in a folder: greedy best-match clusters (>=0.45,
// same threshold as face clustering), winner by distinct photos.
FaceDest faceDestFor(const QString &path) {
    FaceDest d; d.name = QFileInfo(path).fileName(); d.path = path;
    struct Cluster { QVector<float> sum; QSet<int> files; int faces = 0; };
    QVector<Cluster> clusters;
    for (const auto &fv : folderPackFaces(path)) {
        int best = -1; float bestCos = 0.45f;
        for (int i = 0; i < clusters.size(); ++i) {
            float c = Embed::cosine(fv.second, normalizedVec(clusters[i].sum));
            if (c > bestCos) { bestCos = c; best = i; }
        }
        if (best < 0) { clusters.push_back({fv.second, {fv.first}, 1}); continue; }
        Cluster &cl = clusters[best];
        if (cl.sum.size() != fv.second.size()) cl.sum.resize(fv.second.size());
        for (int i = 0; i < fv.second.size(); ++i) cl.sum[i] += fv.second[i];
        cl.files.insert(fv.first); ++cl.faces;
    }
    int best = -1;
    for (int i = 0; i < clusters.size(); ++i)
        if (best < 0 || clusters[i].files.size() > clusters[best].files.size() ||
            (clusters[i].files.size() == clusters[best].files.size() &&
             clusters[i].faces > clusters[best].faces)) best = i;
    if (best >= 0) {
        d.centroid = normalizedVec(clusters[best].sum);
        d.photos = int(clusters[best].files.size());
    }
    return d;
}
QPair<QVector<FaceDest>, QVector<FaceSortItem>> scanFaceSort(const QString &root, const QString &dir, const QHash<QString, QVector<QVector<float>>> &known) {
    QVector<FaceDest> dests;
    const auto subs = QDir(root).entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &fi : subs) {
        if (QDir::cleanPath(fi.absoluteFilePath()) == QDir::cleanPath(dir)) continue;
        FaceDest d = faceDestFor(fi.absoluteFilePath());
        if (!d.centroid.isEmpty()) dests.push_back(d);
    }
    QVector<FaceSortItem> items;
    if (dests.isEmpty()) return {dests, items};
    PreviewPack pack; pack.load(dir, ".face.pack");
    const auto infos = QDir(dir).entryInfoList(QDir::Files | QDir::NoDotAndDotDot,
                                               QDir::Name);
    for (const QFileInfo &fi : infos) {
        if (kindOf(fi.fileName(), false) != Kind::Image) continue;
        auto faces = parseFacePayload(pack.readRaw(
            fi.fileName(), fi.lastModified().toSecsSinceEpoch(), fi.size()));
        if (faces.isEmpty()) faces = known.value(fi.absoluteFilePath());
        FaceSortItem best; best.path = fi.absoluteFilePath();
        for (const auto &f : faces)
            for (const FaceDest &d : dests) {
                float c = Embed::cosine(f, d.centroid);
                if (c >= 0.45f && c > best.score) {
                    best.score = c; best.destPath = d.path; best.destName = d.name;
                }
            }
        if (!best.destPath.isEmpty()) items.push_back(best);
    }
    return {dests, items};
}
    FaceSortDialog::FaceSortDialog(QWidget *parent) : QDialog(parent) {
        setWindowTitle("👤");
        auto *lay = new QVBoxLayout(this);
        m_img = new QLabel(this);
        m_img->setAlignment(Qt::AlignCenter);
        m_img->setMinimumSize(480, 360);
        lay->addWidget(m_img, 1);
        m_label = new QLabel(this);
        m_label->setAlignment(Qt::AlignCenter);
        lay->addWidget(m_label);
        auto *row = new QHBoxLayout;
        auto *approve = new QPushButton("◀ Move", this);
        auto *skip = new QPushButton("Skip ▶", this);
        auto *stop = new QPushButton("✕", this);
        for (auto *b : {approve, skip, stop}) b->setFocusPolicy(Qt::NoFocus);
        connect(approve, &QPushButton::clicked, this, [this] { if (onApprove) onApprove(); });
        connect(skip, &QPushButton::clicked, this, [this] { if (onSkip) onSkip(); });
        connect(stop, &QPushButton::clicked, this, &QDialog::reject);
        row->addWidget(approve); row->addWidget(skip); row->addWidget(stop);
        lay->addLayout(row);
        resize(760, 620);
    }
    void FaceSortDialog::setItem(const QPixmap &pm, const QString &text) {
        m_img->setPixmap(pm.scaled(720, 520, Qt::KeepAspectRatio,
                                   Qt::SmoothTransformation));
        m_label->setText(text);
    }
    void FaceSortDialog::keyPressEvent(QKeyEvent *ev) {
        if (ev->key() == Qt::Key_Left) { if (onApprove) onApprove(); }
        else if (ev->key() == Qt::Key_Right) { if (onSkip) onSkip(); }
        else if (ev->key() == Qt::Key_X || ev->key() == Qt::Key_Escape) reject();
        else QDialog::keyPressEvent(ev);
    }
