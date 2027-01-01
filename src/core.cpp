#include "photon_internal.h"

std::atomic<int> g_thumbSize{168}, g_thumbQuality{75}, g_thumbFormat{0}, g_textDark{-1}, g_indexThreads{3};
void refreshWorkerConfig() {
    QSettings &st = appSettings();
    g_thumbSize.store(st.value("thumbSize", 168).toInt());
    g_thumbQuality.store(st.value("thumbQuality", 75).toInt());
    QString fmt = st.value("thumbFormat", "WEBP").toString();
    g_thumbFormat.store(fmt == "JPEG" ? 1 : fmt == "PNG" ? 2 : 0);
    QString mode = st.value("textPreviewTheme", "Auto").toString();
    QString theme = st.value("theme", "System").toString();
    // Resolve Auto/System here (GUI thread): workers must not
    // read the palette, and leaving -1 made them render light
    // text thumbs on dark system themes.
    bool dark = mode == "Dark" || (mode != "Light" && theme == "Dark") ||
                (mode != "Light" && theme != "Light" && qApp &&
                 qApp->palette().color(QPalette::Window).lightness() < 128);
    g_textDark.store(dark ? 1 : 0);
    g_indexThreads.store(st.value("indexThreads", 3).toInt());
}
QSettings &appSettings() {
    static QSettings *s = [] {
        auto *v = new PhotonSettings;
        v->setAtomicSyncRequired(false);
        return v;
    }();
    return *s;
}

const char *kPackName = ".photon.pack";
bool isPackFile(const char *name) {
    return !strcmp(name, ".photon.pack") || !strcmp(name, ".previews.pack") ||
           !strcmp(name, ".embeddings-dino.pack") || !strcmp(name, ".embeddings-clip.pack") ||
           !strcmp(name, ".ocr.pack") || !strcmp(name, ".face.pack") ||
           !strcmp(name, ".meta.pack");
}
bool isPackFile(const QString &name) {
    return name == ".photon.pack" || name == ".previews.pack" ||
           name == ".embeddings-dino.pack" || name == ".embeddings-clip.pack" ||
           name == ".ocr.pack" || name == ".face.pack" || name == ".meta.pack";
}
// Freedesktop trash (home trash; QFile::moveToTrash agrees, incl.
// XDG_DATA_HOME). Browsing it must never write sidecars or accept
// pastes: items there are owned by their .trashinfo.
QString photonTrashFilesDir() {
    QString xdg = qEnvironmentVariable("XDG_DATA_HOME");
    QString base = xdg.startsWith('/') ? xdg
                                       : QDir::homePath() + "/.local/share";
    return QDir::cleanPath(base + "/Trash/files");
}
QString canonicalPrefixPath(const QString &path) {
    // Canonicalise the longest existing prefix (symlinked Trash, or a
    // restore target under a symlink into Trash, must still match).
    QString clean = QDir::cleanPath(path);
    QString cur = clean, rest;
    while (!cur.isEmpty() && cur != "/") {
        QString canon = QFileInfo(cur).canonicalFilePath();
        if (!canon.isEmpty())
            return rest.isEmpty() ? canon : QDir::cleanPath(canon + rest);
        int slash = cur.lastIndexOf('/');
        rest = cur.mid(slash) + rest;
        cur = cur.left(slash);
    }
    return clean;
}
bool isInTrashPath(const QString &path) {
    QString clean = QDir::cleanPath(path);
    QString trash = photonTrashFilesDir();
    if (clean == trash || clean.startsWith(trash + "/")) return true;
    // Volume trash ($topdir/.Trash-$uid/files): moveToTrash lands
    // there for other mounts; treat as Trash too.
    const QStringList seg = clean.split('/');
    for (int i = 0; i + 1 < seg.size(); ++i) {
        const QString uid = seg[i].mid(7);
        bool digits = !uid.isEmpty();
        for (QChar c : uid) digits = digits && c.isDigit();
        if (seg[i].startsWith(".Trash-") && seg[i + 1] == "files" && digits)
            return true;
    }
    QString canon = canonicalPrefixPath(clean);
    QString canonTrash = canonicalPrefixPath(trash);
    return canon == canonTrash || canon.startsWith(canonTrash + "/");
}
bool g_sidecarEnabled = true;
bool g_soundEnabled = false;
bool g_iconsEnabled = true;
bool g_previewFill = true;
bool g_previewWindowBounds = true;
bool g_scrollBars = false;
bool g_fillWidth = true;
bool g_focusOpen = false;
bool g_previewDim = true;
bool g_hiddenFilesDefault = false;
bool g_hiddenFoldersDefault = false;
double g_altScrubPercent = 1.0; // % of duration per notch
int g_focusMaxVideos = 12;
int g_focusTileFps = 0;
int g_focusTileRes = 0;
int g_focusDecode = 0;
bool g_focusPausePan = true;
    void PhotonStyle::drawControl(ControlElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const {
        if ((element == CE_MenuItem || element == CE_PushButtonLabel) &&
            !(option->state & State_Enabled)) {
            // Copy the real subclass: a sliced QStyleOption loses
            // menu text/icon and draws a blank row.
            QStyleOptionMenuItem menuOpt;
            QStyleOptionButton buttonOpt;
            QStyleOption *opt = &menuOpt;
            if (element == CE_MenuItem)
                menuOpt = *static_cast<const QStyleOptionMenuItem *>(option);
            else {
                buttonOpt = *static_cast<const QStyleOptionButton *>(option);
                opt = &buttonOpt;
            }
            QColor bg = opt->palette.color(element == CE_MenuItem
                                               ? QPalette::Window
                                               : QPalette::Button);
            QColor fg = bg.lightness() < 128
                            ? QColor(255, 255, 255, 90)
                            : QColor(0, 0, 0, 90);
            for (auto group : {QPalette::Active, QPalette::Inactive,
                               QPalette::Disabled})
                for (auto role : {QPalette::WindowText, QPalette::Text,
                                  QPalette::ButtonText,
                                  QPalette::Light, QPalette::Midlight,
                                  QPalette::Dark, QPalette::Shadow})
                    opt->palette.setColor(group, role, fg);
            QProxyStyle::drawControl(element, opt, painter, widget);
            return;
        }
        QProxyStyle::drawControl(element, option, painter, widget);
    }
// Scrub delta: vertical wheel is primary. Direction reversed at
// user request Dec 29: up = advance, down = back (Qt angleDelta y
// positive = up, hence the negation). Horizontal (tilt wheel /
// axis-swapped drivers) is only a fallback when no vertical delta
// arrives: left = advance like wheel-up, right = back.
int wheelScrubDelta(QWheelEvent *e) {
    if (e->angleDelta().y()) return -e->angleDelta().y();
    if (e->pixelDelta().y()) return -e->pixelDelta().y() * 4;
    if (e->angleDelta().x()) return e->angleDelta().x();
    return e->pixelDelta().x() * 4;
}
bool g_indexingEnabled = true;
bool g_blurAdult = false;
bool g_thumbSmooth = true;
bool g_colorPopupOpen = false;
std::atomic<long long> g_indexMsTotal{0};
// Wall-clock indexing rate (job timers miss queue/GUI/pause contention
// and get diluted by cache hits, making ETA wildly optimistic).
double g_wallMsPerFile = 0;
qint64 g_wallLastMs = 0;
int g_wallLastDone = -1;
int g_wallTotal = -1;
QString g_wallDir;
std::atomic<long long> g_indexCount{0};
// Helper subprocesses (ffmpeg/tesseract/pdftoppm/unzip/...) run as stack
// QProcesses on worker threads, so findChildren<QProcess*>() on the main
// window never sees them: closing Photon orphaned them in htop. Register
// every helper pid here so exit can kill the lot.
QMutex g_helperMutex;
QSet<qint64> g_helperPids;
    HelperGuard::HelperGuard(QProcess &proc) {
        if (proc.waitForStarted(3000)) {
            pid = proc.processId();
            if (pid > 0) { QMutexLocker l(&g_helperMutex); g_helperPids.insert(pid); }
        }
    }
    HelperGuard::~HelperGuard() {
        if (pid > 0) { QMutexLocker l(&g_helperMutex); g_helperPids.remove(pid); }
    }
void killAllHelpers() {
    QSet<qint64> pids;
    { QMutexLocker l(&g_helperMutex); pids = g_helperPids; }
    for (qint64 pid : pids) ::kill(pid_t(pid), SIGKILL);
}
// ffmpeg/ffprobe resolution: Deckard build (median -49% on FX-6300 bench)
// wins over system. Order: $PHOTON_FFMPEG_DIR, <exe>/deckard-ffmpeg/,
// ~/.local/share/photon/deckard-ffmpeg/, then PATH. Cached per name;
// runCapture falls back to PATH if a bundled binary fails to start.
QString ffmpegHelper(const QString &name) {
    static QMutex mutex;
    static QMap<QString, QString> cache;
    QMutexLocker l(&mutex);
    auto it = cache.find(name);
    if (it != cache.end()) return it.value();
    QStringList dirs;
    const QString env = qEnvironmentVariable("PHOTON_FFMPEG_DIR");
    if (!env.isEmpty()) dirs << env;
    dirs << QCoreApplication::applicationDirPath() + "/deckard-ffmpeg"
         << QDir::homePath() + "/.local/share/photon/deckard-ffmpeg";
    QString chosen = name; // PATH
    for (const QString &d : dirs) {
        QFileInfo fi(d + "/" + name);
        if (fi.isFile() && fi.isExecutable()) { chosen = fi.absoluteFilePath(); break; }
    }
    if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
        qWarning() << "[ffmpeg]" << name << "->" << chosen;
    cache.insert(name, chosen);
    return chosen;
}
QString deckardFfmpegPath() {
    const QString p = ffmpegHelper("ffmpeg");
    return p.contains('/') ? p : QString(); // PATH = system, no badge
}
void startFfmpeg(QProcess &proc, const QStringList &args) {
    const QString r = ffmpegHelper("ffmpeg");
    proc.start(r, args);
    if (r != "ffmpeg" && !proc.waitForStarted(3000))
        proc.start("ffmpeg", args); // bundled failed: PATH fallback
}
// Decode via ffmpeg; if the bundled build returns nothing (codec it
// lacks, e.g. some WebP variants), retry system ffmpeg before giving up.
QImage ffmpegDecodeImage(const QStringList &args, int timeoutMs) {
    const QString r = ffmpegHelper("ffmpeg");
    for (const QString &bin : {r, QString("ffmpeg")}) {
        QProcess proc;
        proc.start(bin, args);
        HelperGuard guard(proc);
        if (!proc.waitForStarted(3000)) {
            // Failed start (bad-arch/corrupt bundled binary):
            // waitForFinished also returns false here, instantly --
            // that is not a timeout, retry system ffmpeg.
            if (bin == "ffmpeg") break;
            continue;
        }
        if (!proc.waitForFinished(timeoutMs)) {
            proc.kill(); proc.waitForFinished(500);
            // Timed out, not codec-missing: retrying the same decode
            // on system ffmpeg just doubles the worker block (6s)
            // and the heat, every negative-cache expiry.
            return {};
        }
        QImage img = QImage::fromData(proc.readAllStandardOutput());
        if (!img.isNull()) return img;
        if (bin == "ffmpeg") break;
        // Bundled resolved to the PATH binary itself: no second run.
        if (QFileInfo(bin).canonicalFilePath() ==
            QFileInfo(QStandardPaths::findExecutable("ffmpeg"))
                .canonicalFilePath())
            break;
    }
    return {};
}
// Tree-index progress for the brain tooltip (written on a worker thread).
QMutex g_treeMutex;
QString g_treeDir;
int g_treeDone = 0;
bool g_treeActive = false;
// Stable per-folder settings key (SHA-1 of the clean path). Shared by
// folder cats/sort and the indexing opt-out below.
QString folderSettingsKey(const QString &path) {
    return QString::fromLatin1(QCryptographicHash::hash(
        QDir::cleanPath(path).toUtf8(), QCryptographicHash::Sha1).toHex());
}
// Folder colour, shared by tab text, folder pill and selection.
// Trash is always red and pinboards pink; neither colour is
// pickable, so red/pink can never mean anything else.
static QHash<QString, QColor> &folderColourCache() {
    static QHash<QString, QColor> cache;
    return cache;
}
QColor folderColour(const QString &path) {
    if (!path.startsWith('/') && !path.startsWith("📌"))
        return QColor(); // empty/relative label: no colour, and
                         // canonicalPrefixPath would spin on it
    // Paint calls this per selected cell; Trash check canonicalises
    // paths, so cache by path (setFolderColour invalidates).
    auto &cache = folderColourCache();
    auto it = cache.find(path);
    if (it != cache.end()) return it.value();
    QColor c;
    if (path.startsWith("📌")) c = QColor(255, 80, 180);
    else if (isInTrashPath(path)) c = QColor(230, 40, 40);
    else {
        QString hex = appSettings()
                          .value("folderColour/" + folderSettingsKey(path))
                          .toString();
        if (!hex.isEmpty()) c = QColor(hex);
    }
    if (cache.size() > 512) cache.clear();
    cache.insert(path, c);
    return c;
}
void setFolderColour(const QString &path, const QColor &c) {
    QString key = "folderColour/" + folderSettingsKey(path);
    if (c.isValid()) appSettings().setValue(key, c.name());
    else appSettings().remove(key);
    folderColourCache().remove(path);
}
QMenu *folderColourMenu(QWidget *parent, const QString &path,
                        std::function<void()> onPicked) {
    auto *menu = new QMenu("Colour", parent);
    if (isInTrashPath(path)) { // red is Trash, not a choice
        menu->addAction("Red (Trash)")->setEnabled(false);
        return menu;
    }
    auto *grid = new QWidget(menu);
    auto *lay = new QGridLayout(grid);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->setSpacing(4);
    QColor cur = folderColour(path);
    int i = 0;
    for (const auto &entry : colorPalette()) {
        // No Red (Trash), Magenta/Pink (pinboard), Black/White/
        // Transparent (invisible as tab/selection colour).
        if (entry.first == "Red" || entry.first == "Magenta" ||
            entry.first == "Pink" || entry.first == "Black" ||
            entry.first == "White" || entry.first == "Transparent")
            continue;
        auto *b = new QPushButton(grid);
        b->setFixedSize(26, 26);
        b->setToolTip(entry.first);
        b->setStyleSheet(QString("QPushButton{border:none;border-radius:4px;"
                                 "background:%1;}"
                                 "QPushButton:hover{background:%2;}")
                             .arg(entry.second.name(),
                                  entry.second.lighter(125).name()));
        if (cur.isValid() && cur == entry.second)
            b->setText("✓");
        QColor c = entry.second;
        QObject::connect(b, &QPushButton::clicked, menu,
                         [path, c, onPicked, menu] {
                             setFolderColour(path, c);
                             if (onPicked) onPicked();
                             menu->close();
                         });
        lay->addWidget(b, i / 5, i % 5);
        ++i;
    }
    auto *act = new QWidgetAction(menu);
    act->setDefaultWidget(grid);
    menu->addAction(act);
    menu->addSeparator();
    QAction *none = menu->addAction("None");
    none->setCheckable(true);
    none->setChecked(!cur.isValid());
    QObject::connect(none, &QAction::triggered, menu,
                     [path, onPicked] {
                         setFolderColour(path, QColor());
                         if (onPicked) onPicked();
                     });
    return menu;
}
// Per-folder indexing opt-out (tab right-click). Default: index.
// Stored as indexOptOut/<sha1>=true only when the user opts out. The old
// indexOptIn/<qHash> key defaulted to false, so folders never indexed
// unless explicitly enabled; a stored old value is an explicit user
// choice (true=enable, false=disable after toggling) and is migrated
// verbatim, while an absent old value means "never chose" -> default on.
bool folderIndexingAllowed(const QString &dir) {
    static QRecursiveMutex settingsMutex;
    QMutexLocker settingsLock(&settingsMutex);
    QSettings &settings = appSettings();
    // Recursive: nearest explicit ancestor wins, so marking a folder
    // indexes its children (present and future) too.
    QString cur = QDir::cleanPath(dir);
    while (true) {
        const QString k = "indexOptOut/" + folderSettingsKey(cur);
        if (settings.contains(k)) return !settings.value(k).toBool();
        QString parent = QFileInfo(cur).absolutePath();
        if (parent == cur || parent.isEmpty()) break;
        cur = parent;
    }
    const QString key = "indexOptOut/" + folderSettingsKey(dir);
    if (settings.contains(key)) return !settings.value(key).toBool();
    const QString oldKey = "indexOptIn/" + QString::number(qHash(dir));
    if (settings.contains(oldKey)) {
        const bool allowed = settings.value(oldKey).toBool();
        settings.setValue(key, !allowed);
        settings.remove(oldKey);
        return allowed;
    }
    return false; // opt-in per folder (user decision Dec 18)
}
void setFolderIndexingAllowed(const QString &dir, bool allowed) {
    QSettings &settings = appSettings();
    settings.setValue("indexOptOut/" + folderSettingsKey(dir), !allowed);
    settings.remove("indexOptIn/" + QString::number(qHash(dir)));
}
QVector<QVector<float>> g_labelEmbs;
QVector<float> g_adultNsfw, g_adultSafe;
QMutex g_labelMutex;
std::atomic<bool> g_labelsStarted{false};
void precomputeLabels() {
    // Lazy: only on first semantic/label/indexing need, never at startup,
    // and only when the CLIP model that produces label embeddings exists.
    if (!Embed::modelAvailable(Embed::Model::Clip)) return;
    if (g_labelsStarted.exchange(true)) return;
    static const char *kLabels[] = {
        "person", "face", "dog", "cat", "animal", "bird", "car", "vehicle",
        "building", "house", "city", "street", "beach", "ocean", "forest",
        "mountain", "sky", "sunset", "food", "drink", "flower", "plant",
        "tree", "snow", "night", "indoor", "room", "screenshot", "text",
        "drawing", "cartoon", "landscape", "portrait", "group of people",
        "water", "fire", "weapon", "boat", "airplane", "train"};
    static QThreadPool *labelPool = [] {
        auto *pool = new QThreadPool;
        pool->setMaxThreadCount(1); // background: never compete with browsing
        pool->setExpiryTimeout(30000);
        return pool;
    }();
    labelPool->start([] {
        QVector<QVector<float>> embs;
        for (const char *l : kLabels) embs.push_back(Embed::textEnsemble(l));
        QVector<float> nsfw = Embed::textEnsemble("nude person");
        QVector<float> safe = Embed::textEnsemble("fully clothed person in public");
        QMutexLocker l(&g_labelMutex);
        if (!embs.isEmpty() && !embs[0].isEmpty()) g_labelEmbs = embs;
        g_adultNsfw = nsfw;
        g_adultSafe = safe;
        Embed::unloadTextSession(); // ~250MB tower, reloads on query
        malloc_trim(0);
    });
}
// One-shot lazy model warmup + label precompute. Called when a media
// folder is opened for indexing, or semantic search/similarity is used;
// a text-only session never pays session creation or ~126 label runs.
std::atomic<bool> g_embedWarmStarted{false};
void ensureEmbedWarmup() {
    if (!Embed::modelAvailable(Embed::Model::Dino) &&
        !Embed::modelAvailable(Embed::Model::Clip))
        return;
    if (!g_embedWarmStarted.exchange(true)) Embed::warmup();
    precomputeLabels();
}
void resetEmbedWarmup() { // models (re)downloaded / variant switch
    g_embedWarmStarted = false;
    g_labelsStarted = false;
    QMutexLocker l(&g_labelMutex);
    g_labelEmbs.clear(); g_adultNsfw.clear(); g_adultSafe.clear();
}
float adultScoreEmb(const QVector<float> &emb) {
    if (emb.isEmpty()) return 0;
    QMutexLocker l(&g_labelMutex);
    if (g_adultNsfw.isEmpty() || g_adultSafe.isEmpty()) return 0;
    return Embed::cosine(emb, g_adultNsfw) - Embed::cosine(emb, g_adultSafe);
}
float textLabelScore(const QVector<float> &emb) {
    // Max cosine to "screenshot"/"text" labels (indices 27/28); -1 unknown.
    if (emb.isEmpty()) return -1;
    QMutexLocker l(&g_labelMutex);
    if (g_labelEmbs.size() <= 28) return -1;
    return qMax(Embed::cosine(emb, g_labelEmbs[27]),
                Embed::cosine(emb, g_labelEmbs[28]));
}
bool adultLabelsReady() {
    QMutexLocker l(&g_labelMutex);
    return !g_adultNsfw.isEmpty() && !g_adultSafe.isEmpty();
}
QString facesRegistryPath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/faces.json";
}
QVector<FacePerson> loadFaceRegistry() {
    QVector<FacePerson> out;
    QFile f(facesRegistryPath());
    if (!f.open(QIODevice::ReadOnly)) return out;
    for (const QJsonValue &v : QJsonDocument::fromJson(f.readAll()).array()) {
        FacePerson p; p.name = v.toObject()["name"].toString();
        for (const QJsonValue &x : v.toObject()["emb"].toArray())
            p.emb.push_back(float(x.toDouble()));
        if (!p.name.isEmpty() && !p.emb.isEmpty()) out.push_back(p);
    }
    return out;
}
void saveFaceRegistry(const QVector<FacePerson> &people) {
    QDir().mkpath(QFileInfo(facesRegistryPath()).absolutePath());
    QJsonArray arr;
    for (const auto &p : people) {
        QJsonArray e; for (float x : p.emb) e.append(double(x));
        arr.append(QJsonObject{{"name", p.name}, {"emb", e}});
    }
    QFile f(facesRegistryPath());
    if (f.open(QIODevice::WriteOnly))
        f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}
bool g_faceRegistryDirty = true;
QString faceNameFor(const QVector<float> &emb, bool createFiller) {
    static QVector<FacePerson> cache;
    if (g_faceRegistryDirty) { cache = loadFaceRegistry(); g_faceRegistryDirty = false; }
    // Best match, not first match: a lookalike earlier in the registry
    // must not steal a face that matches someone else far better.
    QString best; float bestCos = 0.45f;
    for (const auto &p : cache) {
        float cos = Embed::cosine(emb, p.emb);
        if (cos > bestCos) { bestCos = cos; best = p.name; }
    }
    if (!best.isEmpty()) return best;
    if (!createFiller) return QString();
    QString name = QString("Person %1").arg(cache.size() + 1);
    cache.push_back({name, emb});
    saveFaceRegistry(cache);
    return name;
}
std::atomic<int> g_indexPauseMs{250};
std::atomic<int> g_ocrMode{0};
std::atomic<bool> g_forceFaceRecheck{false};
std::atomic<int> g_thumbPending{0};
std::atomic<int> g_thumbQueued{0};
std::atomic<qint64> g_thumbJobs{0}, g_thumbPackDecodes{0},
    g_thumbGenerated{0}, g_thumbCacheHits{0}, g_thumbCoalesced{0};
QElapsedTimer g_bootClock;
    bool PhotonApp::notify(QObject *o, QEvent *e) {
        static const bool debug = qEnvironmentVariableIsSet("PHOTON_DEBUG");
        if (!debug) return QApplication::notify(o, e);
        // Capture before notify: handler may delete o (watchers
        // deleteLater + deferred delete inside the same event),
        // dereferencing after was the PHOTON_DEBUG segfault.
        const char *cls = o->metaObject()->className();
        QString objName = o->objectName();
        int type = int(e->type());
        QElapsedTimer t; t.start();
        bool r = QApplication::notify(o, e);
        if (t.elapsed() >= 4)
            qWarning() << "[gui]" << g_bootClock.elapsed() << t.elapsed()
                       << "ms event" << type << cls << objName;
        return r;
    }
void dbgBoot(const char *what, const QString &extra) {
    if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
        qWarning() << "[boot]" << g_bootClock.elapsed() << "ms" << what << extra;
}
void yieldToThumbs() {
    for (int i = 0; i < 200 && g_thumbPending.load() > 0; ++i)
        QThread::msleep(50);
}
std::atomic<int> g_indexDecodeSize{256};
QString g_clipVariant = "s2";
QString g_dinoVariant = "b";
// Variant strings are written from the settings dialog while worker
// threads read them (pack prefixes, provenance): guard every access.
QMutex &variantMutex() { static QMutex m; return m; }
QString clipVariant() { QMutexLocker l(&variantMutex()); return g_clipVariant; }
QString dinoVariant() { QMutexLocker l(&variantMutex()); return g_dinoVariant; }
void setVariants(const QString &clip, const QString &dino) {
    QMutexLocker l(&variantMutex()); g_clipVariant = clip; g_dinoVariant = dino;
}
bool g_previewInfo = false;
// True only when the model file on disk is the selected variant. Marker
// absent = pre-marker download, which was always DINO-B + CLIP-S2. Without
// this, switching variant in Indexing Properties immediately indexes with
// the old model file and tags its vectors as the new variant.
bool downloadedVariantMatches(bool dino) {
    QFile marker(Embed::modelsDir() + (dino ? "/dino-variant.txt" : "/clip-variant.txt"));
    QString have = marker.open(QIODevice::ReadOnly)
        ? QString::fromUtf8(marker.readAll()).trimmed()
        : (dino ? "b" : "s2");
    return have == (dino ? dinoVariant() : clipVariant());
}
// toLower() without the Unicode machinery when the string is plain
// ASCII (the overwhelmingly common filename); identical result either
// way, non-ASCII falls back to QString::toLower().
QString lowerFast(const QString &s) {
    bool upper = false;
    for (QChar c : s) {
        if (c.unicode() >= 128) return s.toLower();
        if (c.unicode() >= 'A' && c.unicode() <= 'Z') upper = true;
    }
    if (!upper) return s;
    QString out = s;
    for (QChar &c : out)
        if (c.unicode() >= 'A' && c.unicode() <= 'Z') c = QChar(c.unicode() + 32);
    return out;
}
Kind kindOf(const QString &name, bool isDir) {
    if (isDir) return Kind::Dir;
    static const QHash<QString, Kind> byExt = [] {
        QHash<QString, Kind> m;
        auto add = [&](Kind k, std::initializer_list<const char *> exts) {
            for (auto e : exts) m.insert(QLatin1String(e), k);
        };
        add(Kind::Image, {"jpg","jpeg","png","gif","webp","bmp","avif","jxl","tif","tiff","svg","heic","heif"});
        add(Kind::Video, {"mp4","mkv","webm","mov","avi","wmv","flv","m4v","mpg","mpeg","ts","m2ts","ogv","3gp"});
        add(Kind::Text, {"txt","md","log","json","xml","csv","tsv","ini","cfg","conf",
            "sh","bash","py","js","ts","c","h","cpp","hpp","rs","go","java","html","css","yml","yaml",
            "toml","srt","nfo","gd","lua","pl","rb","php","sql","diff","patch","gitignore","env",
            "mjs","cjs","jsx","tsx","vue","svelte","scss","sass","less","kt","kts","swift","cs","fs","hs",
            "ml","ex","exs","erl","clj","scala","groovy","ps1","bat","cmd","asm","s","proto","graphql",
            "prisma","tf","hcl","nix","cmake","gradle","properties","desktop","service","reg"});
        add(Kind::Audio, {"mp3","flac","ogg","oga","wav","m4a","opus","aac","wma","aiff","mid","midi"});
        add(Kind::Pdf, {"pdf"});
        add(Kind::Archive, {"zip","kra","tar","gz","xz","bz2","7z","rar","cbz","epub","docx","odt","jar"});
        add(Kind::Font, {"ttf","otf","woff","woff2","ttc","otc"});
        return m;
    }();
    QString lowerName = lowerFast(name);
    int dot = lowerName.lastIndexOf('.');
    auto it = dot > 0 ? byExt.constFind(lowerName.mid(dot + 1)) : byExt.constEnd();
    // Image/Video/Text extensions win over the special names below,
    // Audio/Pdf/Archive lose to them (historical order, e.g. .git.mp3).
    if (it != byExt.constEnd() && it.value() <= Kind::Text) return it.value();
    if (lowerName == "makefile" || lowerName == "dockerfile" ||
        lowerName == "cmakelists.txt" || lowerName.startsWith(".git") ||
        lowerName == ".env" || lowerName == "license" || lowerName == "readme")
        return Kind::Text;
    return it != byExt.constEnd() ? it.value() : Kind::Other;
}
QString humanSize(qint64 n) {
    if (n < 1024) return QString::number(n) + " B";
    const char *u[] = {"KB","MB","GB","TB"};
    double v = n;
    for (auto s : u) { v /= 1024.0; if (v < 1024) return QString::number(v, 'f', v < 10 ? 1 : 0) + " " + s; }
    return QString::number(v, 'f', 1) + " PB";
}
// Bounded cache of open pack fds, read with pread (thread-safe, no seek,
// no open/close per record). Keyed by path+file size so an appended or
// replaced pack never serves bytes through a stale descriptor; compaction
// clears it explicitly (it can shrink back to a previously seen size).
QMutex &packFdMutex() { static QMutex m; return m; }
QHash<QString, QSharedPointer<int>> &packFdCache() { static QHash<QString, QSharedPointer<int>> c; return c; }
QStringList &packFdOrder() { static QStringList o; return o; }
void clearPackFdCache() {
    QMutexLocker lock(&packFdMutex());
    packFdCache().clear(); packFdOrder().clear(); // refcounted: in-flight preads keep fd
}
QByteArray packPread(const QString &path, qint64 fileSize, qint64 offset, quint32 len) {
    if (len == 0) return {};
    const QString key = path + QChar(0x1f) + QString::number(fileSize);
    QSharedPointer<int> holder;
    {
        QMutexLocker lock(&packFdMutex());
        auto it = packFdCache().find(key);
        // Generation check: same path+size but replaced inode
        // (compaction/external) must not serve stale bytes.
        struct stat pst{};
        bool pathOk = ::stat(QFile::encodeName(path).constData(), &pst) == 0;
        if (it != packFdCache().end() && pathOk) {
            struct stat fst{};
            if (::fstat(*it.value(), &fst) != 0 || fst.st_ino != pst.st_ino ||
                fst.st_dev != pst.st_dev || qint64(fst.st_size) < offset + len) {
                packFdCache().erase(it); packFdOrder().removeAll(key);
                it = packFdCache().end();
            }
        }
        if (it != packFdCache().end()) {
            holder = it.value();
            packFdOrder().removeAll(key); packFdOrder().append(key);
        } else {
            int raw = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
            if (raw < 0) return {};
            holder = QSharedPointer<int>(new int(raw), [](int *p) { ::close(*p); delete p; });
            while (packFdCache().size() >= 64 && !packFdOrder().isEmpty()) {
                const QString old = packFdOrder().takeFirst();
                packFdCache().remove(old); // refcount keeps in-flight fd alive
            }
            packFdCache().insert(key, holder); packFdOrder().append(key);
        }
    }
    int fd = *holder;
    QByteArray out(int(len), Qt::Uninitialized);
    qint64 done = 0;
    while (done < len) {
        ssize_t n = ::pread(fd, out.data() + done, size_t(len - done), off_t(offset + done));
        if (n < 0) { if (errno == EINTR) continue; return {}; }
        if (n == 0) break;
        done += n;
    }
    out.resize(int(done));
    return out;
}
QRecursiveMutex &packWriteMutex() {
    static QRecursiveMutex m; return m;
}
    PackDirLock::PackDirLock(const QString &dir, bool shared) {
        if (dir.isEmpty()) return;
        QByteArray p = QFile::encodeName(dir);
        fd = ::open(p.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) return;
        // Bounded wait: a wedged holder (crashed/old Photon, stuck writer)
        // must never hang folder opening forever.
        for (int i = 0; i < 100; ++i) {
            if (::flock(fd, (shared ? LOCK_SH : LOCK_EX) | LOCK_NB) == 0)
                return;
            if (errno != EWOULDBLOCK && errno != EINTR) break;
            struct timespec ts {0, 10 * 1000 * 1000};
            nanosleep(&ts, nullptr);
        }
        ::close(fd);
        fd = -1;
    }
    PackDirLock::~PackDirLock() {
        if (fd >= 0) {
            ::flock(fd, LOCK_UN);
            ::close(fd);
        }
    }
QMutex &packOverlayMutex() { static QMutex m; return m; }
QHash<QString, PackPendingEntry> &pendingPackRecords() {
    static QHash<QString, PackPendingEntry> h; return h;
}
QHash<QString, PackRecord> &committedPackRecords() {
    static QHash<QString, PackRecord> h; return h;
}
QString packOverlayKey(const QString &path, const QByteArray &key) {
    return path + QChar('\0') + QString::fromUtf8(key);
}
bool packOverlayGet(const QString &path, const QByteArray &key, qint64 mtime, qint64 size, QByteArray *out) {
    const QString k = packOverlayKey(path, key);
    PackPendingEntry pending;
    PackRecord rec;
    bool havePending = false, haveRec = false;
    {
        QMutexLocker lock(&packOverlayMutex());
        auto pit = pendingPackRecords().constFind(k);
        if (pit != pendingPackRecords().constEnd() &&
            pit->mtime == mtime && pit->size == size) {
            pending = *pit; havePending = true;
        } else {
            auto cit = committedPackRecords().constFind(k);
            if (cit != committedPackRecords().constEnd() &&
                cit->mtime == mtime && cit->size == size) {
                rec = *cit; haveRec = true;
            }
        }
    }
    if (havePending) { if (out) *out = pending.payload; return true; }
    if (!haveRec) return false;
    if (!out) return true;
    *out = packPread(rec.file, rec.fileSize, rec.offset, rec.len);
    return out->size() == int(rec.len);
}
bool packOverlayHas(const QString &path, const QByteArray &key, qint64 mtime, qint64 size) {
    return packOverlayGet(path, key, mtime, size, nullptr);
}
    PackWriter &PackWriter::instance() { static PackWriter w; return w; }
    void PackWriter::enqueue(const QString &path, const QByteArray &key, const QByteArray &record, int header, qint64 mtime, qint64 size) {
        {
            QMutexLocker lock(&packOverlayMutex());
            const QString k = packOverlayKey(path, key);
            if (pendingPackRecords().size() < 20000 ||
                !key.startsWith("thumb:")) // k is path\0thumb:name
                pendingPackRecords().insert(k, PackPendingEntry{record.mid(header), mtime, size});
            committedPackRecords().remove(k);
        }
        {
            QMutexLocker lock(&m_mutex);
            m_queue.push_back({path, key, record, header, mtime, size});
        }
        m_cv.wakeOne();
    }
    qint64 PackWriter::knownSize(const QString &path) {
        QMutexLocker lock(&m_mutex);
        return m_knownSize.value(path, -1);
    }
    // Block until everything enqueued so far is on disk (compaction/exit).
    
void PackWriter::flush(int timeoutMs) {
        QMutexLocker lock(&m_mutex);
        m_flushRequested = true;
        m_cv.wakeAll();
        QElapsedTimer t; t.start();
        while (m_flushRequested) {
            if (timeoutMs >= 0 && t.elapsed() >= timeoutMs) break;
            m_idleCv.wait(&m_mutex, timeoutMs >= 0 ? 50 : ULONG_MAX);
        }
    }
    void PackWriter::dropCommittedOverlay(const QString &path) {
        const QString prefix = path + QChar('\0');
        QMutexLocker lock(&packOverlayMutex());
        for (auto it = committedPackRecords().begin();
             it != committedPackRecords().end();) {
            if (it.key().startsWith(prefix))
                it = committedPackRecords().erase(it);
            else
                ++it;
        }
    }
    PackWriter::PackWriter() : m_thread([this] { run(); }) {}
    PackWriter::~PackWriter() {
        {
            QMutexLocker lock(&m_mutex);
            m_stop = true;
        }
        m_cv.wakeAll();
        if (m_thread.joinable()) m_thread.join();
    }
    void PackWriter::run() {
        for (;;) {
            QVector<PackWriteItem> batch;
            {
                QMutexLocker lock(&m_mutex);
                while (m_queue.isEmpty() && !m_stop && !m_flushRequested)
                    m_cv.wait(&m_mutex);
                if (m_queue.isEmpty()) {
                    if (m_flushRequested) {
                        m_flushRequested = false;
                        m_idleCv.wakeAll();
                    }
                    if (m_stop) break;
                    continue;
                }
                m_writing = true;
                batch.swap(m_queue);
            }
            QVector<QString> order;
            QHash<QString, QVector<PackWriteItem>> groups;
            for (const auto &it : batch) {
                if (!groups.contains(it.path)) order.push_back(it.path);
                groups[it.path].push_back(it);
            }
            for (const QString &path : order) writeBatch(path, groups[path]);
            {
                QMutexLocker lock(&m_mutex);
                m_writing = false;
                m_idleCv.wakeAll();
            }
        }
    }
    void PackWriter::writeBatch(const QString &path, const QVector<PackWriteItem> &items) {
        bool ok = false;
        qint64 newSize = 0;
        QVector<qint64> offsets;
        {
            QMutexLocker plock(&packWriteMutex());
            PackDirLock dirLock(QFileInfo(path).absolutePath());
            QFile f(path);
            if (f.open(QIODevice::ReadWrite)) {
                const qint64 start = f.size();
                QByteArray chunk;
                const bool magic = (start == 0);
                qint64 pos = start + (magic ? 10 : 0);
                if (magic) chunk.append("PHOTONPK1\n");
                offsets.reserve(items.size());
                for (const auto &it : items) {
                    offsets.push_back(pos);
                    chunk.append(it.record);
                    pos += it.record.size();
                }
                if (f.seek(start) && f.write(chunk) == chunk.size() && f.flush()) {
                    ok = true;
                    newSize = start + chunk.size();
                } else {
                    f.resize(start);
                    f.flush();
                }
            }
        }
        if (ok) {
            {
                QMutexLocker olock(&packOverlayMutex());
                for (int i = 0; i < items.size(); ++i) {
                    const auto &it = items[i];
                    const QString k = packOverlayKey(path, it.key);
                    pendingPackRecords().remove(k);
                    if (committedPackRecords().size() >= 10000)
                        committedPackRecords().clear();
                    committedPackRecords().insert(
                        k, PackRecord{offsets[i] + it.header,
                                      quint32(it.record.size() - it.header),
                                      it.mtime, it.size, path, newSize});
                }
            }
            QMutexLocker lock(&m_mutex);
            m_knownSize[path] = newSize;
        } else {
            QMutexLocker olock(&packOverlayMutex());
            for (const auto &it : items) {
                const QString k = packOverlayKey(path, it.key);
                auto pit = pendingPackRecords().find(k);
                if (pit != pendingPackRecords().end() &&
                    pit->payload == it.record.mid(it.header))
                    pendingPackRecords().erase(pit);
            }
        }
    }
    QString PreviewPack::filePath() const { return dir + "/" + kPackName; }
    QString PreviewPack::prefixFor(const QString &legacyFile) {
        if (legacyFile.contains("dino")) return "dino-" + dinoVariant() + ":";
        if (legacyFile.contains("clip")) return "clip-" + clipVariant() + ":";
        if (legacyFile.contains("ocr")) return "ocr:";
        if (legacyFile.contains("meta")) return "meta:";
        if (legacyFile.contains("face")) return "face:";
        return "thumb:";
    }
    // typed=false: legacy file, keys are bare names stored under legacyPrefix.
    // typed=true: unified file, key prefix selects the index; dino2:/clip2:
    // aliases also land in the dino-b:/clip-s2: index in file order, so
    // last-record-wins interleaving with current-variant records matches
    // the old per-type loader exactly.
    
void PreviewPack::parsePackFile(const QString &path, bool typed, const QString &legacyPrefix, IndexSet &set) {
        PackReader r;
        if (!r.open(path)) return;
        char magic[10] = {};
        if (!r.readExact(magic, 10) || memcmp(magic, "PHOTONPK1\n", 10) != 0) return;
        while (r.pos() < r.fileSize) {
            quint32 nameLen = 0;
            if (!r.readLE(&nameLen) || nameLen > 65536) break;
            QByteArray name(int(nameLen), Qt::Uninitialized);
            if (!r.readExact(name.data(), int(nameLen))) break;
            qint64 mtime = 0, size = 0; quint32 imgLen = 0;
            if (!r.readLE(&mtime) || !r.readLE(&size) || !r.readLE(&imgLen)) break;
            if (imgLen > 64u * 1024 * 1024) break;
            PackRecord rec;
            rec.offset = r.pos(); rec.len = imgLen; rec.mtime = mtime;
            rec.size = size; rec.file = path; rec.fileSize = r.fileSize;
            const QString key = QString::fromUtf8(name);
            if (!typed) {
                set.byPrefix[legacyPrefix].insert(key, rec);
                ++set.records;
            } else {
                const int colon = key.indexOf(':');
                if (colon > 0) {
                    const QString pfx = key.left(colon + 1);
                    const QString bare = key.mid(colon + 1);
                    set.byPrefix[pfx].insert(bare, rec);
                    ++set.records;
                    if (pfx == "dino2:") { set.byPrefix["dino-b:"].insert(bare, rec); ++set.records; }
                    else if (pfx == "clip2:") { set.byPrefix["clip-s2:"].insert(bare, rec); ++set.records; }
                }
            }
            if (!r.skip(imgLen)) break;
        }
    }
    const QVector<QPair<QString, QString>> &PreviewPack::legacyPacks() {
        static const QVector<QPair<QString, QString>> v = {
            {"thumb:", ".previews.pack"}, {"ocr:", ".ocr.pack"},
            {"face:", ".face.pack"}, {"meta:", ".meta.pack"}};
        return v;
    }
    void PreviewPack::load(const QString &d, const QString &file) {
        QMutexLocker lock(&packWriteMutex());
        dir = d; prefix = prefixFor(file); loaded = true;
        auto sizeOf = [](const QString &path) {
            struct stat st{};
            return ::stat(QFile::encodeName(path).constData(), &st) == 0
                       ? qint64(st.st_size) : qint64(0);
        };
        auto stampOf = [](const QString &path) {
            struct stat st{};
            if (::stat(QFile::encodeName(path).constData(), &st) != 0) return QString("0");
            return QString("%1:%2:%3").arg(qint64(st.st_size))
                .arg(quint64(st.st_ino)).arg(qint64(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec);
        };
        const qint64 packSize = sizeOf(filePath());
        QString stampKey = stampOf(filePath());
        for (const auto &lp : legacyPacks())
            stampKey += QChar(0x1f) + stampOf(dir + "/" + lp.second);
        {
            QMutexLocker clock(&packCacheMutex());
            auto it = packIndexCache().find(d);
            if (it != packIndexCache().end() && it.value()->stampKey == stampKey) {
                m_set = it.value();
                packCacheOrder().removeAll(d); packCacheOrder().append(d);
                index = m_set->byPrefix.value(prefix);
                stamp = packSize;
                return;
            }
        }
        auto set = QSharedPointer<IndexSet>::create();
        set->stampKey = stampKey;
        {
            PackDirLock dirLock(d, true);
            for (const auto &lp : legacyPacks())
                parsePackFile(dir + "/" + lp.second, false, lp.first, *set);
            parsePackFile(filePath(), true, QString(), *set);
        }
        stamp = sizeOf(filePath());
        // If the pack grew under us (async writer), stampKey no longer
        // describes the parse; cache only a self-consistent snapshot.
        m_set = set;
        index = set->byPrefix.value(prefix);
        if (stamp == packSize) {
            QMutexLocker clock(&packCacheMutex());
            auto old = packIndexCache().find(d);
            if (old != packIndexCache().end()) {
                packCacheRecords() -= old.value()->records;
                packCacheOrder().removeAll(d);
            }
            packIndexCache().insert(d, set);
            packCacheOrder().append(d);
            packCacheRecords() += set->records;
            // Bound by total records (~100 B/record in RAM), LRU eviction;
            // never evict the folder just loaded.
            const qint64 kMaxCachedRecords = 60000;
            while (packCacheRecords() > kMaxCachedRecords &&
                   packCacheOrder().size() > 1) {
                const QString victim = packCacheOrder().takeFirst();
                auto vit = packIndexCache().find(victim);
                if (vit != packIndexCache().end()) {
                    packCacheRecords() -= vit.value()->records;
                    packIndexCache().erase(vit);
                }
            }
        }
    }
    QMutex &PreviewPack::packCacheMutex() { static QMutex m; return m; }
    QHash<QString, QSharedPointer<PreviewPack::IndexSet>> &PreviewPack::packIndexCache() {
        static QHash<QString, QSharedPointer<IndexSet>> c;
        return c;
    }
    QStringList &PreviewPack::packCacheOrder() { static QStringList o; return o; }
    qint64 &PreviewPack::packCacheRecords() { static qint64 n = 0; return n; }
    void PreviewPack::clearPackIndexCache() {
        QMutexLocker clock(&packCacheMutex());
        packIndexCache().clear(); packCacheOrder().clear(); packCacheRecords() = 0;
    }
    bool PreviewPack::fileChanged() const {
        QFileInfo pf(filePath());
        const qint64 sz = pf.exists() ? pf.size() : 0;
        if (sz == stamp) return false;
        // Our async writer's own committed append is not an external change.
        return sz != PackWriter::instance().knownSize(filePath());
    }
    QImage PreviewPack::readThumb(const QString &name, qint64 mtime, qint64 size) const {
        return QImage::fromData(readRaw(name, mtime, size)); // auto-detect
    }
    QByteArray PreviewPack::readRaw(const QString &name, qint64 mtime, qint64 size) const {
        const QByteArray fullKey = (prefix + name).toUtf8();
        QByteArray pending;
        if (packOverlayGet(filePath(), fullKey, mtime, size, &pending))
            return pending;
        auto it = index.constFind(name);
        if (it == index.constEnd() || it->mtime != mtime || it->size != size) return {};
        return packPread(it->file, it->fileSize, it->offset, it->len);
    }
    QByteArray PreviewPack::readRawAs(const QString &pfx, const QString &name, qint64 mtime, qint64 size) const {
        QByteArray pending;
        if (packOverlayGet(filePath(), (pfx + name).toUtf8(), mtime, size, &pending))
            return pending;
        if (!m_set) return {};
        auto pit = m_set->byPrefix.constFind(pfx);
        if (pit == m_set->byPrefix.constEnd()) return {};
        auto it = pit->constFind(name);
        if (it == pit->constEnd() || it->mtime != mtime || it->size != size)
            return {};
        return packPread(it->file, it->fileSize, it->offset, it->len);
    }
    bool PreviewPack::has(const QString &name, qint64 mtime, qint64 size) const {
        if (packOverlayHas(filePath(), (prefix + name).toUtf8(), mtime, size))
            return true;
        auto it = index.constFind(name);
        return it != index.constEnd() && it->mtime == mtime && it->size == size;
    }
    QByteArray PreviewPack::makeRecord(const QByteArray &fullKey, qint64 mtime, qint64 size, const QByteArray &payload, int *headerLen) {
        QByteArray rec;
        {
            QDataStream out(&rec, QIODevice::WriteOnly);
            out.setByteOrder(QDataStream::LittleEndian);
            out << quint32(fullKey.size());
            out.writeRawData(fullKey.constData(), fullKey.size());
            out << mtime << size << quint32(payload.size());
        }
        if (headerLen) *headerLen = rec.size();
        rec.append(payload);
        return rec;
    }
    // UI-thread append: hand the record to the batched writer thread.
    
void PreviewPack::appendAsync(const QString &name, qint64 mtime, qint64 size, const QByteArray &payload) {
        if (!g_sidecarEnabled || payload.isEmpty()) return;
        const QByteArray fullKey = (prefix + name).toUtf8();
        int header = 0;
        const QByteArray rec = makeRecord(fullKey, mtime, size, payload, &header);
        PackWriter::instance().enqueue(filePath(), fullKey, rec, header, mtime, size);
    }
    void PreviewPack::appendAsyncPrefix(const QString &dir, const QString &pfx, const QString &name, qint64 mtime, qint64 size, const QByteArray &payload) {
        if (!g_sidecarEnabled || payload.isEmpty()) return;
        const QByteArray fullKey = (pfx + name).toUtf8();
        int header = 0;
        const QByteArray rec = makeRecord(fullKey, mtime, size, payload, &header);
        PackWriter::instance().enqueue(dir + "/" + kPackName, fullKey, rec,
                                       header, mtime, size);
    }
    void PreviewPack::appendAsyncTo(const QString &dir, const QString &file, const QString &name, qint64 mtime, qint64 size, const QByteArray &payload) {
        if (!g_sidecarEnabled || payload.isEmpty()) return;
        const QByteArray fullKey = (prefixFor(file) + name).toUtf8();
        int header = 0;
        const QByteArray rec = makeRecord(fullKey, mtime, size, payload, &header);
        PackWriter::instance().enqueue(dir + "/" + kPackName, fullKey, rec, header, mtime, size);
    }
    void PreviewPack::append(const QString &name, qint64 mtime, qint64 size, const QByteArray &jpeg) {
        if (!g_sidecarEnabled || jpeg.isEmpty()) return;
        QByteArray nameUtf8 = (prefix + name).toUtf8();
        QByteArray rec;
        {
            QDataStream out(&rec, QIODevice::WriteOnly);
            out.setByteOrder(QDataStream::LittleEndian);
            out << quint32(nameUtf8.size());
            out.writeRawData(nameUtf8.constData(), nameUtf8.size());
            out << mtime << size << quint32(jpeg.size());
        }
        int header = rec.size();
        rec.append(jpeg);
        QMutexLocker lock(&packWriteMutex());
        QString path = filePath();
        PackDirLock dirLock(QFileInfo(path).absolutePath());
        QFile f(path);
        if (!f.open(QIODevice::ReadWrite)) return;
        qint64 start = f.size();
        if (!f.seek(start)) return;
        QByteArray chunk = rec;
        qint64 recOff = start;
        if (start == 0) {
            chunk.prepend("PHOTONPK1\n");
            recOff = 10;
        }
        if (f.write(chunk) != chunk.size() || !f.flush()) {
            f.resize(start);
            f.flush();
            return;
        }
        stamp = recOff + rec.size();
        index.insert(name, PackRecord{recOff + header, quint32(jpeg.size()), mtime, size, path, stamp});
    }
// Legacy payloads compaction can shrink in place: fp32/fp16 embedding
// records (pre-int8, incl. tree-indexed fp32) and JSON face records
// (pre-binary). New writes are already int8/binary; without transcoding
// here those records never shrink, because has() blocks re-indexing.
bool isEmbeddingKey(const QString &key) {
    const int colon = key.indexOf(':');
    if (colon <= 0) return false;
    const QString pfx = key.left(colon);
    return pfx.startsWith("dino") || pfx.startsWith("clip");
}
qint64 transcodedLen(const QString &key, quint32 len) {
    if (isEmbeddingKey(key)) {
        // fp32 -> int8 is len/4+6; fp16 (H1) -> int8 is (len-2)/2+6.
        // Estimate with the fp32 figure; pass 2 writes the exact bytes.
        return qMin<qint64>(len, qint64(len) / 4 + 6);
    }
    if (key.startsWith("face:")) return qMin<qint64>(len, qint64(len) / 6 + 3);
    return len;
}
QByteArray transcodePayload(const QString &key, const QByteArray &payload) {
    if (isEmbeddingKey(key) && !payload.startsWith("I1")) {
        QVector<float> v = embFromBytesFwd(payload);
        if (v.size() >= 16) return embToBytesFwd(v);
        return payload;
    }
    if (key.startsWith("face:") && payload.startsWith("[")) {
        QJsonArray arr = QJsonDocument::fromJson(payload).array();
        QByteArray fb("F1", 2);
        fb.append(char(arr.size()));
        for (const QJsonValue &fv : arr) {
            QJsonArray va = fv.toArray();
            quint16 dim = quint16(va.size());
            fb.append(reinterpret_cast<const char *>(&dim), 2);
            for (const QJsonValue &x : va) {
                quint16 h = floatToHalf(float(x.toDouble()));
                fb.append(reinterpret_cast<const char *>(&h), 2);
            }
        }
        return fb;
    }
    return payload;
}
QPair<bool, QString> compactPackFile(const QString &path, bool autoMode) {
    PackWriter::instance().flush(); // include queued async appends in compaction
    QMutexLocker lock(&packWriteMutex());
    PackDirLock dirLock(QFileInfo(path).absolutePath());
    struct stat st;
    bool haveMode = ::stat(QFile::encodeName(path).constData(), &st) == 0;
    // Streaming compaction: pass 1 indexes latest record offsets only
    // (no payloads in RAM -- a multi-GB pack no longer OOMs), pass 2
    // copies each surviving payload straight from the old file.
    struct Rec { qint64 mtime, size, offset; quint32 len; };
    QHash<QString, Rec> latest;
    QStringList order;
    {
        PreviewPack::PackReader r;
        if (!r.open(path)) return {false, "No pack to compact"};
        char magic[10] = {};
        if (!r.readExact(magic, 10) || memcmp(magic, "PHOTONPK1\n", 10) != 0)
            return {false, "Pack compact failed — bad header"};
        while (r.pos() < r.fileSize) {
            quint32 nameLen = 0;
            if (!r.readLE(&nameLen) || nameLen > 65536) break;
            QByteArray name(int(nameLen), Qt::Uninitialized);
            if (!r.readExact(name.data(), int(nameLen))) break;
            qint64 mtime = 0, size = 0; quint32 len = 0;
            if (!r.readLE(&mtime) || !r.readLE(&size) || !r.readLE(&len)) break;
            if (len > 64u * 1024 * 1024) break;
            if (r.pos() + len > r.fileSize) break; // truncated tail: drop it
            QString key = QString::fromUtf8(name);
            if (!latest.contains(key)) order << key;
            latest[key] = {mtime, size, r.pos(), len};
            if (!r.skip(len)) break;
        }
    }
    qint64 before = haveMode ? qint64(st.st_size) : QFileInfo(path).size();
    // Prune records compaction used to keep forever: files deleted or
    // renamed away, records whose mtime/size no longer match the file
    // (already unusable -- every lookup checks both), and legacy alias
    // records superseded by a current-variant record for the same file.
    // This is why a manual compact could leave the size unchanged: the
    // pack was mostly live-looking orphans, not superseded appends.
    // One directory listing, not a stat per record. If the folder cannot
    // be listed (unmounted vault, permissions) prune nothing.
    int pruned = 0;
    {
        const QString dir = QFileInfo(path).absolutePath();
        QDir d(dir);
        if (d.exists() && d.isReadable()) {
            QHash<QString, QPair<qint64, qint64>> present;
            for (const QFileInfo &fi : d.entryInfoList(
                     QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden))
                present.insert(fi.fileName(),
                               {fi.lastModified().toSecsSinceEpoch(), fi.size()});
            QStringList keep;
            for (const QString &key : order) {
                const int colon = key.indexOf(':');
                bool drop = false;
                if (colon > 0) {
                    const QString pfx = key.left(colon + 1);
                    const QString bare = key.mid(colon + 1);
                    if (pfx == "meta:")
                        drop = true; // provenance records: no reader, no longer written
                    else if ((pfx == "dino2:" && latest.contains("dino-b:" + bare)) ||
                        (pfx == "clip2:" && latest.contains("clip-s2:" + bare)))
                        drop = true;
                    else {
                        auto it = present.constFind(bare);
                        if (it == present.constEnd())
                            drop = true; // file gone: record is dead weight
                        else if (it->first != latest[key].mtime ||
                                 it->second != latest[key].size)
                            drop = true; // stale version of the file
                    }
                }
                if (drop) { latest.remove(key); ++pruned; }
                else keep << key;
            }
            order = keep;
        }
    }
    // Waste check: rewriting a mostly-live pack on every launch is pure
    // HDD churn/heat for no gain. Projected size from surviving records;
    // auto-compaction only rewrites when the saving is real, and a manual
    // compact that would save ~nothing says so instead of rewriting.
    qint64 projected = 10;
    for (const QString &key : order)
        projected += 4 + key.toUtf8().size() + 20 + transcodedLen(key, latest[key].len);
    const qint64 saving = before - projected;
    if (autoMode ? (saving < qMax<qint64>(8 * 1024 * 1024, before / 10))
                 : (saving <= before / 100))
        return {true, QString("Pack already trim: %1 (%2 records, %3 dead)")
                          .arg(humanSize(before)).arg(latest.size()).arg(pruned)};
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly))
        return {false, "Pack compaction failed — original kept"};
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return {false, "Pack compaction failed — original kept"};
    if (out.write("PHOTONPK1\n", 10) != 10) {
        out.cancelWriting();
        return {false, "Pack compaction failed — original kept"};
    }
    bool ok = true;
    {
        QDataStream dout(&out);
        dout.setByteOrder(QDataStream::LittleEndian);
        QByteArray payload;
        for (const QString &key : order) {
            const Rec &r = latest[key];
            if (!in.seek(r.offset)) { ok = false; break; }
            payload = in.read(r.len);
            if (payload.size() != int(r.len)) { ok = false; break; }
            payload = transcodePayload(key, payload);
            QByteArray name = key.toUtf8();
            dout << quint32(name.size());
            if (out.write(name) != name.size()) { ok = false; break; }
            dout << r.mtime << r.size << quint32(payload.size());
            if (out.write(payload) != payload.size()) { ok = false; break; }
        }
    }
    in.close();
    if (!ok) {
        out.cancelWriting();
        return {false, "Pack compaction failed — original kept"};
    }
    if (!out.commit()) return {false, "Pack compaction failed — original kept"};
    if (haveMode)
        ::chmod(QFile::encodeName(path).constData(), st.st_mode & 07777);
    // Offsets of previously committed async records moved: drop their overlay
    // entries while still holding the pack write lock, and drop cached indexes
    // (compaction can shrink back to a previously cached size).
    PreviewPack::clearPackIndexCache();
    clearPackFdCache();
    PackWriter::instance().dropCommittedOverlay(path);
    return {true, QString("Pack compacted: %1 → %2 (%3 records, %4 dead pruned)")
                      .arg(humanSize(before))
                      .arg(humanSize(QFileInfo(path).size()))
                      .arg(latest.size()).arg(pruned)};
}
// ------------------------------------------------------------- thumb worker
bool isSvgPath(const QString &path) {
    return path.endsWith(".svg", Qt::CaseInsensitive) ||
           path.endsWith(".svgz", Qt::CaseInsensitive);
}
// SVG without the Qt qsvg plugin: Deckard ffmpeg has no librsvg, so
// rsvg-convert first, then system ffmpeg (distro builds usually link
// librsvg). Shared by thumb and hover decode -- hover used to skip
// this and show the icon on rsvg-only systems.
QImage decodeSvg(const QString &path, QSize box) {
    QProcess rp;
    rp.start("rsvg-convert", {"-w", QString::number(box.width()),
                              "-h", QString::number(box.height()),
                              "--keep-aspect-ratio", path});
    HelperGuard rg(rp);
    if (rp.waitForFinished(3000)) {
        QImage img = QImage::fromData(rp.readAllStandardOutput());
        if (!img.isNull()) return img;
    } else { rp.kill(); rp.waitForFinished(500); }
    QProcess sp;
    QString sscale = QString("scale='min(%1,iw)':'min(%2,ih)':"
                             "force_original_aspect_ratio=decrease")
                         .arg(box.width()).arg(box.height());
    sp.start("ffmpeg", {"-v", "quiet", "-threads", "1", "-i", path,
                        "-frames:v", "1", "-vf", sscale,
                        "-compression_level", "0", "-pred", "none",
                        "-f", "image2pipe", "-vcodec", "png", "-"});
    HelperGuard sg(sp);
    if (sp.waitForFinished(3000))
        return QImage::fromData(sp.readAllStandardOutput());
    sp.kill(); sp.waitForFinished(500);
    return {};
}
// WebP straight through libwebp (dlopen, no link dep): Qt webp
// plugin is often absent, and the ffmpeg fallback pays spawn +
// PNG-pipe encode/decode (thumb 154ms / hover 187ms on FX-6300).
// Animated WebP: simple API refuses -> caller falls through.
QImage decodeWebpFast(const QString &path, QSize box) {
    using GetInfoFn = int (*)(const uint8_t *, size_t, int *, int *);
    using DecodeFn = uint8_t *(*)(const uint8_t *, size_t, uint8_t *, int, int);
    // Function-local static: thread-safe init (workers race here;
    // a bool flag let one call decodeBGRA while still null).
    struct WebpFns { GetInfoFn getInfo; DecodeFn decodeBGRA; };
    static const WebpFns fns = [] {
        WebpFns r{nullptr, nullptr};
        for (const char *lib : {"libwebp.so.7", "libwebp.so"}) {
            void *h = dlopen(lib, RTLD_LAZY);
            if (!h) continue;
            r.getInfo = reinterpret_cast<GetInfoFn>(
                dlsym(h, "WebPGetInfo"));
            r.decodeBGRA = reinterpret_cast<DecodeFn>(
                dlsym(h, "WebPDecodeBGRAInto"));
            if (r.getInfo && r.decodeBGRA) break;
            r.getInfo = nullptr; r.decodeBGRA = nullptr;
        }
        return r;
    }();
    const GetInfoFn getInfo = fns.getInfo;
    const DecodeFn decodeBGRA = fns.decodeBGRA;
    if (!getInfo || !decodeBGRA) return {};
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 64 * 1024 * 1024)
        return {};
    QByteArray data = f.readAll();
    int w = 0, h = 0;
    if (!getInfo(reinterpret_cast<const uint8_t *>(data.constData()),
                 size_t(data.size()), &w, &h) || w <= 0 || h <= 0 ||
        qint64(w) * h > 64LL * 1024 * 1024)
        return {};
    QImage img(w, h, QImage::Format_ARGB32);
    if (!decodeBGRA(reinterpret_cast<const uint8_t *>(data.constData()),
                    size_t(data.size()), img.bits(), int(img.sizeInBytes()),
                    int(img.bytesPerLine())))
        return {};
    if (img.hasAlphaChannel())
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (w > box.width() || h > box.height())
        img = img.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return img;
}
bool isWebpPath(const QString &path) {
    return path.endsWith(".webp", Qt::CaseInsensitive);
}
QImage decodeImage(const QString &path, int maxDim) {
    if (isWebpPath(path)) {
        QImage img = decodeWebpFast(path, QSize(maxDim, maxDim));
        if (!img.isNull()) return img;
    }
    QImageReader r(path);
    r.setAutoTransform(true);
    QSize s = r.size();
    // In-process decode can't be timed out or killed, so huge rasters and
    // big SVGs (unbounded render complexity) go straight to the ffmpeg
    // subprocess below, where the 3s cap applies.
    bool huge = s.isValid() && qint64(s.width()) * s.height() > 64LL * 1024 * 1024;
    bool bigSvg = isSvgPath(path) &&
                  QFileInfo(path).size() > 2 * 1024 * 1024;
    if (!huge && !bigSvg) {
        if (s.isValid()) r.setScaledSize(s.scaled(maxDim, maxDim, Qt::KeepAspectRatio));
        QImage img = r.read();
        if (!img.isNull()) return img;
    }
    // SVG without the Qt qsvg plugin: Deckard ffmpeg has no librsvg.
    if (isSvgPath(path)) return decodeSvg(path, QSize(maxDim, maxDim));
    // Qt image-format plugins for webp/avif/heic/jxl are often not installed;
    // ffmpeg (already a dependency) decodes all of them.
    // Bound BOTH dims: width-only scale turned portrait WebP into a
    // 168x3360 PNG pipe -- slow enough to hit the timeout on a busy
    // disk, then the negative cache hid the icon all session.
    QString scale = QString("scale='min(%1,iw)':'min(%1,ih)':"
                            "force_original_aspect_ratio=decrease").arg(maxDim);
    return ffmpegDecodeImage({"-v", "quiet", "-threads", "1", "-i", path,
                              "-frames:v", "1", "-vf", scale,
                              "-compression_level", "0", "-pred", "none",
                              "-f", "image2pipe", "-vcodec", "png", "-"});
}
// Hover decode: exact fit box, not square maxDim (tall alpha decoded
// 1881 tall for a 1058 target, then smooth-rescaled again on the GUI
// thread = the 1-2 frame alpha delay). Premultiply here, worker-side:
// QPixmap::fromImage then copies instead of converting whole frame.
QImage decodeImageFit(const QString &path, QSize box) {
    if (isWebpPath(path)) {
        QImage img = decodeWebpFast(path, box);
        if (!img.isNull()) return img;
    }
    QImageReader r(path);
    r.setAutoTransform(true);
    QSize nat = r.size();
    bool huge = nat.isValid() && qint64(nat.width()) * nat.height() > 64LL * 1024 * 1024;
    bool bigSvg = isSvgPath(path) &&
                  QFileInfo(path).size() > 2 * 1024 * 1024;
    QImage img;
    if (!huge && !bigSvg && nat.isValid()) {
        QSize t = nat;
        if (r.transformation() >= QImageIOHandler::TransformationRotate90)
            t.transpose();
        r.setScaledSize(t.scaled(box, Qt::KeepAspectRatio));
        img = r.read();
    }
    if (img.isNull() && isSvgPath(path)) img = decodeSvg(path, box);
    else if (img.isNull()) {
        // No Qt plugin (webp/avif/...): ffmpeg, bounded BOTH dims,
        // fastest PNG pipe (default compression cost ~350ms extra).
        QString scale = QString("scale='min(%1,iw)':'min(%2,ih)':"
                                "force_original_aspect_ratio=decrease")
                            .arg(box.width()).arg(box.height());
        img = ffmpegDecodeImage({"-v", "quiet", "-threads", "1", "-i", path,
                                 "-frames:v", "1", "-vf", scale,
                                 "-compression_level", "0", "-pred", "none",
                                 "-f", "image2pipe", "-vcodec", "png", "-"});
    }
    if (!img.isNull() && img.hasAlphaChannel() &&
        img.format() != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    return img;
}
QImage makeImageThumb(const QString &path) {
    return decodeImage(path, thumbSizeSetting());
}
QImage makePdfThumb(const QString &path, int width, int page) {
    QTemporaryDir tmp;
    if (!tmp.isValid()) return {};
    QString prefix = tmp.path() + "/page";
    QString out = prefix + ".png";
    bool timedOut = false;
    auto run = [&](const QString &prog, const QStringList &args) {
        QFile::remove(out); // a failed attempt must not pass off a stale file
        QProcess proc;
        proc.start(prog, args);
        HelperGuard guard(proc);
        if (!proc.waitForFinished(4000)) {
            proc.kill(); proc.waitForFinished(1000);
            timedOut = true; return false;
        }
        // exitStatus alone is not success: pdftoppm exits 99 for a bad
        // page range, and a partial PNG must not block the fallback.
        return proc.exitStatus() == QProcess::NormalExit &&
               proc.exitCode() == 0 && !QImage(out).isNull();
    };
    // -scale-to-x bounds output whatever the page size (dpi assumed a
    // 612pt page: large-format PDFs rendered huge, timed out, or blew
    // Qt's image allocation limit and came back null).
    QStringList poppler = {"-png", "-f", QString::number(page), "-l",
        QString::number(page), "-scale-to-x", QString::number(width),
        "-scale-to-y", "-1", "-singlefile", path, prefix};
    // No fallback after a timeout: pdftocairo is the same poppler render
    // and gs a third 4s -- a wedged PDF must not hold a worker 12s+.
    if (run("pdftoppm", poppler) ||
        (!timedOut && run("pdftocairo", poppler)))
        return QImage(out);
    if (timedOut) return {};
    int dpi = qMax(10, width * 72 / 612);
    if (run("gs", {"-sDEVICE=png16m", "-dBATCH", "-dNOPAUSE", "-dSAFER",
                   QString("-r%1").arg(dpi),
                   QString("-dFirstPage=%1").arg(page),
                   QString("-dLastPage=%1").arg(page),
                   "-sOutputFile=" + out, path}))
        return QImage(out);
    return {};
}
int pdfPageCount(const QString &path) {
    QByteArray out = runCapture("pdfinfo", {path}, 3000, 64 * 1024);
    for (const QByteArray &line : out.split('\n'))
        if (line.startsWith("Pages:"))
            return line.mid(6).trimmed().toInt();
    return 0;
}
QStringList archiveListing(const QString &path) {
    // Only the tool that can actually read this extension: trying all three
    // tripled the worst case (3 x 2s) on formats none of them handle (7z/rar
    // get the generic icon instead). Listing output is capped too -- the
    // thumb shows a count and the first lines, never a million names.
    QString lower = path.toLower();
    QByteArray out;
    if (lower.endsWith(".tar") || lower.endsWith(".gz") || lower.endsWith(".xz") ||
        lower.endsWith(".bz2")) {
        out = runCapture("tar", {"-tf", path}, 2000, 256 * 1024);
    } else if (lower.endsWith(".zip") || lower.endsWith(".kra") || lower.endsWith(".cbz") ||
               lower.endsWith(".epub") || lower.endsWith(".docx") || lower.endsWith(".odt") ||
               lower.endsWith(".jar")) {
        out = runCapture("unzip", {"-Z1", path}, 2000, 256 * 1024);
        if (out.isEmpty())
            out = runCapture("python3", {"-c",
                "import zipfile,sys;print('\n'.join(zipfile.ZipFile(sys.argv[1]).namelist()[:2000]))",
                path}, 2000, 256 * 1024);
    }
    return QString::fromUtf8(out).split('\n', Qt::SkipEmptyParts);
}
QImage makeArchiveThumb(const QString &path, QSize size) {
    // Krita .kra (and cbz/epub) are zips with a built-in preview image.
    QString lower = path.toLower();
    bool zipLike = lower.endsWith(".kra") || lower.endsWith(".cbz") ||
                   lower.endsWith(".epub") || lower.endsWith(".zip");
    for (const char *member : {"preview.png", "mergedimage.png", "cover.jpg", "cover.png"}) {
        if (!zipLike) break;
        // Byte-capped and decoded scaled: a .kra mergedimage.png is the
        // full canvas (could be 8000x8000) and must not decode whole
        // in-process, where no timeout can kill it.
        QByteArray data = runCapture("unzip", {"-p", path, member}, 1500, 32 * 1024 * 1024);
        QBuffer buf(&data);
        buf.open(QIODevice::ReadOnly);
        QImageReader r(&buf);
        QSize s = r.size();
        if (s.isValid()) r.setScaledSize(s.scaled(size, Qt::KeepAspectRatio));
        QImage img = r.read();
        if (!img.isNull())
            return img.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QStringList names = archiveListing(path);
    if (names.isEmpty()) return {};
    QImage img(size, QImage::Format_RGB32);
    img.fill(QColor(28, 26, 22));
    QPainter p(&img);
    QFont font("monospace");
    font.setPixelSize(size.width() > 200 ? 13 : 7);
    p.setFont(font);
    p.setPen(QColor(240, 210, 150));
    int lineH = size.width() > 200 ? 16 : 9;
    int y = lineH;
    p.drawText(4, y, QString("🗜 %1 files").arg(names.size()));
    y += lineH;
    p.setPen(QColor(210, 215, 220));
    for (const QString &n : names) {
        p.drawText(4, y, n.left(90));
        y += lineH;
        if (y > size.height()) break;
    }
    return img;
}
// Every helper is bounded in time AND output bytes, and output is drained
// as it arrives: a timeout alone doesn't stop a helper streaming gigabytes
// into RAM (zip-bomb member, million-entry listing), and waiting without
// draining lets a full pipe wedge the helper until the timeout anyway.
// Over-cap output is truncated and the helper killed; callers that need
// whole output (image members) fail decode on the truncation, callers that
// sample it (listings) keep the head.
QByteArray runCapture(const QString &prog, const QStringList &args, int timeoutMs, int maxBytes) {
    QProcess p;
    if (prog == "tesseract") {
        // Tesseract's OpenMP build grabs 4 cores per image by default,
        // bypassing the indexing thread cap and heating the whole CPU.
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("OMP_THREAD_LIMIT", "1");
        p.setProcessEnvironment(env);
    }
    const QString resolved = (prog == "ffmpeg" || prog == "ffprobe")
                                 ? ffmpegHelper(prog) : prog;
    p.start(resolved, args);
    auto guard = std::make_unique<HelperGuard>(p); // waitForStarted inside
    if (p.state() == QProcess::NotRunning && guard->pid == 0) {
        if (resolved == prog) return {};
        // Bundled Deckard failed to start (bad arch/libs): PATH fallback.
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
            qWarning() << "[ffmpeg]" << resolved << "failed to start, using PATH";
        guard.reset();
        p.start(prog, args);
        guard = std::make_unique<HelperGuard>(p);
        if (p.state() == QProcess::NotRunning && guard->pid == 0) return {};
    }
    QByteArray out;
    QElapsedTimer clock;
    clock.start();
    while (p.state() != QProcess::NotRunning) {
        qint64 left = timeoutMs - clock.elapsed();
        if (left <= 0) { p.kill(); p.waitForFinished(3000); return {}; }
        if (p.waitForReadyRead(int(qMin<qint64>(left, 100))))
            out += p.readAllStandardOutput();
        if (out.size() > maxBytes) {
            p.kill();
            p.waitForFinished(3000); // reap: no "destroyed while running"
            return out.left(maxBytes);
        }
    }
    out += p.readAllStandardOutput();
    return out.left(maxBytes);
}
QImage makeVideoPoster(const QString &path) {
    // One poster frame only — no storyboard, no sampling database.
    double dur = 0;
    QByteArray probe = runCapture("ffprobe", {"-v","quiet","-show_entries","format=duration",
                                              "-of","csv=p=0", path}, 3000);
    dur = probe.trimmed().toDouble();
    double at = dur > 20 ? qMin(dur * 0.10, 60.0) : (dur > 2 ? dur * 0.25 : 0.5);
    int ts = thumbSizeSetting(); // fit poster in ts x ts, tall videos included
    QString scale = QString("scale=w=min(%1\\,iw):h=min(%1\\,ih)"
                            ":force_original_aspect_ratio=decrease").arg(ts);
    // Keyframe-only first: poster time is approximate anyway, and skipping
    // non-key decode is ~5x faster on long-GOP files (bench-ffmpeg.sh).
    for (bool nokey : {true, false})
    for (double t : {at, 1.0, 0.0}) {
        QStringList args{"-v","quiet","-threads","1"};
        if (nokey) args += {"-skip_frame","nokey"};
        args += {"-ss",QString::number(t,'f',2),"-i",path,"-an","-sn","-dn",
                 "-frames:v","1","-vf",scale,"-f","image2pipe","-vcodec","mjpeg","-"};
        QByteArray jpg = runCapture("ffmpeg", args, 4000);
        QImage img = QImage::fromData(jpg, "JPEG");
        if (!img.isNull()) return img;
    }
    return {};
}
bool tesseractAvailable() {
    static int avail = -1;
    if (avail < 0) avail = QStandardPaths::findExecutable("tesseract").isEmpty() ? 0 : 1;
    return avail == 1;
}
QString ocrImage(const QString &path) {
    if (!tesseractAvailable()) return {};
    QByteArray out = runCapture("tesseract",
        {path, "stdout", "--psm", "11", "-l", "eng"}, 20000);
    return QString::fromUtf8(out).toLower().simplified();
}
QImage makeAudioThumb(const QString &path, QSize size) {
    // Waveform of the first 30s (bounded decode cost), dark bg.
    QProcess proc;
    QString filter = QString("aformat=channel_layouts=mono,showwavespic=s=%1x%2:colors=0x7fd4ff")
                         .arg(size.width()).arg(size.height());
    startFfmpeg(proc, {"-v", "quiet", "-threads", "1", "-t", "30", "-i", path,
                          "-filter_complex", filter, "-frames:v", "1",
                          "-f", "image2pipe", "-vcodec", "png", "-"});
    HelperGuard guard(proc);
    if (!proc.waitForFinished(4000)) { proc.kill(); return {}; }
    QImage img = QImage::fromData(proc.readAllStandardOutput());
    if (img.isNull()) return {};
    QImage out(size, QImage::Format_RGB32);
    out.fill(QColor(20, 22, 28));
    QPainter p(&out);
    p.drawImage(0, 0, img.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    return out;
}
QIcon formatIconFor(const QString &path, bool isDir, Kind kind) {
    // Real desktop icon by format (Breeze etc). Offscreen/VM theme may be
    // empty/hicolor (no mimetypes); on Kubuntu Breeze is set. If current
    // theme can't resolve, try installed ones.
    if (!QIcon::themeSearchPaths().contains("/usr/share/icons"))
        QIcon::setThemeSearchPaths(QIcon::themeSearchPaths()
                                   << "/usr/share/icons"
                                   << QDir::homePath() + "/.local/share/icons");
    auto tryTheme = [](const QString &t) {
        return !t.isEmpty() && QFileInfo::exists("/usr/share/icons/" + t);
    };
    if (!tryTheme(QIcon::themeName()) || QIcon::themeName() == "hicolor")
        for (const char *t : {"breeze", "Adwaita", "Humanity"})
            if (tryTheme(t)) { QIcon::setThemeName(t); break; }
    QStringList names;
    if (isDir) names = {"folder", "inode-directory"};
    else {
        QMimeDatabase db;
        QMimeType mt = db.mimeTypeForFile(path, QMimeDatabase::MatchExtension);
        names = {mt.iconName(), mt.genericIconName()};
        switch (kind) {
        case Kind::Image: names << "image-x-generic"; break;
        case Kind::Video: names << "video-x-generic"; break;
        case Kind::Audio: names << "audio-x-generic"; break;
        case Kind::Text: names << "text-x-generic"; break;
        case Kind::Pdf: names << "application-pdf"; break;
        case Kind::Archive: names << "package-x-generic"; break;
        case Kind::Font: names << "font-x-generic"; break;
        default: break;
        }
        names << "application-x-executable" << "text-x-generic";
    }
    for (const QString &n : names) {
        if (n.isEmpty()) continue;
        QIcon icon = QIcon::fromTheme(n);
        if (!icon.isNull()) return icon;
    }
    return {};
}
QImage makeSystemIconThumb(const QString &path) {
    QPixmap pm = formatIconFor(path, false, Kind::Other).pixmap(96, 96);
    if (pm.isNull()) return {};
    // Transparent, like drawFormatIcon: a Base-filled canvas read as
    // a white card behind every icon-only file.
    QImage canvas(150, 118, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    QPainter cp(&canvas);
    cp.setRenderHint(QPainter::SmoothPixmapTransform);
    cp.drawPixmap((150 - pm.width()) / 2, (118 - pm.height()) / 2, pm);
    return canvas;
}
// Font preview: loaded on demand only (visible thumb / hover), removed
// after render. Zero startup cost. WOFF may fail in Qt -> caller falls
// back to system icon.
QImage makeFontThumb(const QString &path, QSize size, bool sample) {
    if (QFileInfo(path).size() > 32LL * 1024 * 1024)
        return sample ? QImage() : makeSystemIconThumb(path);
    // Hover sample cache: load+render is 20-90ms and serialized;
    // re-hovering the same font must not pay it again. Cap 8.
    static QMutex sampleMutex;
    static QHash<QString, QImage> sampleCache;
    static QStringList sampleOrder;
    QString sampleKey;
    if (sample) {
        QFileInfo fi(path);
        sampleKey = path + "|" + QString::number(fi.lastModified().toMSecsSinceEpoch())
                    + "|" + QString::number(fi.size())
                    + "|" + QString::number(size.width())
                    + "x" + QString::number(size.height());
        QMutexLocker sl(&sampleMutex);
        if (sampleCache.contains(sampleKey)) return sampleCache[sampleKey];
    }
    static QMutex fontMutex; // QFontDatabase: serialize load+render+remove
    QMutexLocker lock(&fontMutex);
    int id = QFontDatabase::addApplicationFont(path);
    if (id < 0) return sample ? QImage() : makeSystemIconThumb(path);
    QStringList fams = QFontDatabase::applicationFontFamilies(id);
    if (fams.isEmpty()) { QFontDatabase::removeApplicationFont(id);
        return sample ? QImage() : makeSystemIconThumb(path); }
    QString fam = fams.first();
    // Variant-blind otherwise: DejaVuSans-Bold.ttf previewed as
    // Regular when the family is installed. Match a style name
    // appearing in the filename.
    QString styleName;
    {
        QString fn = QFileInfo(path).completeBaseName().toLower()
                         .remove('-').remove('_').remove(' ');
        for (const QString &st : QFontDatabase::styles(fam)) {
            QString key = st.toLower().remove(' ');
            if (key.size() > 2 && key != "regular" && fn.contains(key))
                { styleName = st; break; }
        }
    }
    auto makeFont = [&](int px) {
        QFont f = styleName.isEmpty() ? QFont(fam)
                                      : QFontDatabase::font(fam, styleName, -1);
        f.setPixelSize(px);
        return f;
    };
    QImage img(size, QImage::Format_RGB32);
    img.fill(QColor(250, 250, 247));
    QPainter p(&img);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setPen(QColor(30, 32, 38));
    if (!sample) {
        QFont f = makeFont(64);
        p.setFont(f);
        p.drawText(img.rect(), Qt::AlignCenter, "Aa");
    } else {
        int x = 28, y = 18;
        auto line = [&](const QString &text, int px, const QColor &c) {
            QFont f = makeFont(px);
            p.setFont(f); p.setPen(c);
            QFontMetrics fm(f);
            y += fm.ascent();
            p.drawText(x, y, fm.elidedText(text, Qt::ElideRight, size.width() - 2 * x));
            y += fm.descent() + qMax(8, px / 3);
        };
        line(fam, 44, QColor(20, 22, 28));
        line("The quick brown fox jumps over the lazy dog", 36, QColor(30, 32, 38));
        line("Pack my box with five dozen liquor jugs!", 28, QColor(50, 54, 64));
        line("ABCDEFGHIJKLMNOPQRSTUVWXYZ", 30, QColor(30, 32, 38));
        line("abcdefghijklmnopqrstuvwxyz", 30, QColor(30, 32, 38));
        line("0123456789 !@#$%^&*()_+-=[]{};:,.<>?", 26, QColor(50, 54, 64));
        line("Sphinx of black quartz, judge my vow 1234567890", 20, QColor(80, 85, 95));
    }
    p.end();
    QFontDatabase::removeApplicationFont(id);
    if (sample) {
        QMutexLocker sl(&sampleMutex);
        sampleCache[sampleKey] = img;
        sampleOrder.removeAll(sampleKey); sampleOrder.append(sampleKey);
        while (sampleOrder.size() > 8)
            sampleCache.remove(sampleOrder.takeFirst());
    }
    return img;
}
bool textPreviewDark() {
    int v = g_textDark.load();
    if (v >= 0) return v;
    // Auto/System: palette is GUI state; workers use snapshot -1
    // resolved on GUI at refresh time if possible.
    return QThread::currentThread() == qApp->thread() &&
           qApp->palette().color(QPalette::Window).lightness() < 128;
}
QImage makeTextThumb(const QString &path, QSize size, int firstLine) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QByteArray data = f.read(firstLine > 0 ? 262144 : 16384);
    // Reject binary: NUL bytes in the head mean it isn't text.
    if (data.left(1024).contains('\0')) return {};
    QString text = QString::fromUtf8(data);
    if (size.width() > 200) {
        // Hover: shrink to content — a two-line file gets a two-line preview.
        QFont measure("monospace"); measure.setPixelSize(13);
        QFontMetrics fm(measure);
        QStringList lines = text.split('\n').mid(firstLine);
        if (firstLine > 0 && lines.isEmpty()) return {}; // scrolled past EOF
        int maxLines = qMax(1, size.height() / 16);
        int shown = qMin(int(lines.size()), maxLines);
        int longest = 0;
        for (int i = 0; i < shown; ++i)
            longest = qMax(longest, fm.horizontalAdvance(lines[i].left(120)));
        size.setWidth(qBound(220, longest + 16, size.width()));
        size.setHeight(qBound(40, shown * 16 + 10, size.height()));
    }
    bool dark = textPreviewDark();
    QImage img(size, QImage::Format_RGB32);
    img.fill(dark ? QColor(24, 24, 28) : QColor(250, 250, 247));
    QPainter p(&img);
    QFont font("monospace");
    font.setPixelSize(size.width() > 200 ? 13 : 7);
    p.setFont(font);
    p.setPen(dark ? QColor(210, 215, 220) : QColor(35, 38, 42));
    int lineH = size.width() > 200 ? 16 : 9;
    int y = lineH;
    QFontMetrics fm(font);
    static const QSet<QString> keywords = {
        "if","else","for","while","return","function","func","var","let","const",
        "class","struct","enum","import","from","include","public","private",
        "static","void","int","float","double","bool","true","false","null",
        "nullptr","new","delete","switch","case","break","continue","def",
        "print","extends","signal","await","async","yield","in","of","not","and","or"};
    for (const QString &rawLine : text.split('\n').mid(firstLine)) {
        QString line = rawLine.left(120);
        QString trimmed = line.trimmed();
        int x = 4;
        auto draw = [&](const QString &seg, const QColor &c) {
            if (seg.isEmpty()) return;
            p.setPen(c);
            p.drawText(x, y, seg);
            x += fm.horizontalAdvance(seg);
        };
        if (trimmed.startsWith('#') && !trimmed.startsWith("#include")) {
            bool heading = path.endsWith(".md", Qt::CaseInsensitive);
            draw(line, heading ? (dark ? QColor(130, 200, 255) : QColor(20, 90, 180)) : QColor(120, 130, 120));
        } else if (trimmed.startsWith("//") || trimmed.startsWith("/*") ||
                   trimmed.startsWith("*") || trimmed.startsWith("<!--")) {
            draw(line, QColor(120, 130, 120));
        } else {
            int i = 0;
            while (i < line.size()) {
                QChar c = line[i];
                if (c == '"' || c == '\'' || c == '`') {
                    int j = line.indexOf(c, i + 1);
                    if (j < 0) j = line.size() - 1;
                    draw(line.mid(i, j - i + 1), dark ? QColor(240, 200, 120) : QColor(160, 100, 10));
                    i = j + 1;
                } else if (c.isDigit()) {
                    int j = i;
                    while (j < line.size() && (line[j].isDigit() || line[j] == '.')) ++j;
                    draw(line.mid(i, j - i), dark ? QColor(255, 160, 120) : QColor(190, 80, 20));
                    i = j;
                } else if (c.isLetter() || c == '_' || c == '$') {
                    int j = i;
                    while (j < line.size() && (line[j].isLetterOrNumber() || line[j] == '_' || line[j] == '$')) ++j;
                    QString word = line.mid(i, j - i);
                    QColor col = keywords.contains(word)
                                     ? (dark ? QColor(200, 140, 255) : QColor(120, 40, 180))
                                 : (j < line.size() && line[j] == '(')
                                       ? (dark ? QColor(130, 200, 255) : QColor(20, 90, 180))
                                       : (dark ? QColor(210, 215, 220) : QColor(35, 38, 42));
                    draw(word, col);
                    i = j;
                } else {
                    draw(QString(c), QColor(160, 165, 175));
                    ++i;
                }
            }
        }
        y += lineH;
        if (y > size.height()) break;
    }
    return img;
}
// Folder mini-grid: 2x2 montage of the first image/video previews inside.
QImage makeFolderThumb(const QString &path, int cells, QSize size, const std::atomic<quint64> *cancelGen, quint64 gen) {
    // Unsorted iterator, stop as soon as enough candidates are decoded:
    // a 100k-file folder must not be enumerated+sorted for 4 previews.
    // Extension test (lexical) before any stat/decode. Order is now
    // directory order instead of name order -- montage only.
    QVector<QImage> thumbs;
    PreviewPack subPack;
    bool subPackLoaded = false;
    for (int pass = 0; pass < 2 && thumbs.size() < cells * cells; ++pass) {
        QDirIterator it(path, QDir::Files | QDir::NoDotAndDotDot);
        int scanned = 0;
        while (it.hasNext() && thumbs.size() < cells * cells && scanned < 2000) {
            ++scanned;
            if (cancelGen && cancelGen->load() != gen) return {};
            const QString fp = it.next();
            const QString name = QFileInfo(fp).fileName();
            Kind k = kindOf(name, false);
            if (pass == 0 && k != Kind::Image) continue;
            if (pass == 1 && k != Kind::Video) continue;
            QImage img;
            if (k == Kind::Image) {
                if (!subPackLoaded) { subPack.load(path); subPackLoaded = true; }
                QFileInfo fi(fp);
                img = subPack.readThumb(name, fi.lastModified().toSecsSinceEpoch(), fi.size());
                // Pack-only: no pack thumb = no montage cell. Never decode
                // folder contents for an icon (lag/heat).
            } else {
                if (!subPackLoaded) { subPack.load(path); subPackLoaded = true; }
                QFileInfo fi(fp);
                img = subPack.readThumb(name, fi.lastModified().toSecsSinceEpoch(), fi.size());
            }
            if (!img.isNull()) thumbs.push_back(img);
        }
    }
    // Light seeding: subfolder has no pack thumbs yet. Decode at most
    // 8 images, write them into that folder's pack, montage from them,
    // move on. Grid icons only (cells==2); hover 4x4 stays pack-only.
    // Runs on thumb pool after file thumbs (dirs queued last).
    if (thumbs.size() < cells * cells && cells == 2 && g_sidecarEnabled &&
        !isInTrashPath(path)) {
        // One seeding folder at a time: 4 thumb workers decoding
        // 8 images each in parallel saturated HDD/CPU on enter.
        static QSemaphore seedSem(1);
        while (!seedSem.tryAcquire(1, 50))
            if (cancelGen && cancelGen->load() != gen) return {};
        struct SeedGuard {
            QSemaphore *s;
            ~SeedGuard() { s->release(); }
        } seedGuard{&seedSem};
        QDirIterator it(path, QDir::Files | QDir::NoDotAndDotDot);
        int scanned = 0, seeded = 0;
        while (it.hasNext() && seeded < 4 && scanned < 2000) {
            ++scanned;
            if (cancelGen && cancelGen->load() != gen) return {};
            const QString fp = it.next();
            const QString name = QFileInfo(fp).fileName();
            if (kindOf(name, false) != Kind::Image) continue;
            QFileInfo fi(fp);
            if (!subPackLoaded) { subPack.load(path); subPackLoaded = true; }
            if (subPack.has(name, fi.lastModified().toSecsSinceEpoch(), fi.size()))
                continue;
            QImage img = makeImageThumb(fp);
            if (img.isNull()) continue;
            ++seeded;
            PreviewPack::appendAsyncTo(path, ".previews.pack", name,
                fi.lastModified().toSecsSinceEpoch(), fi.size(), toJpeg(img));
            if (thumbs.size() < cells * cells) thumbs.push_back(img);
        }
    }
    if (thumbs.isEmpty()) return {};
    int rowsUsed = (int(thumbs.size()) + cells - 1) / cells;
    if (cells > 2 && rowsUsed < cells) size.setHeight(size.height() * rowsUsed / cells);
    QImage out(size, QImage::Format_RGB32);
    out.fill(QColor(30, 30, 34));
    QPainter p(&out);
    int cw = size.width() / cells;
    // Height already shrunk to rowsUsed rows above: dividing by
    // cells again squashed partial montages into a top strip.
    int ch = size.height() / ((cells > 2 && rowsUsed < cells)
                                  ? qMax(1, rowsUsed) : cells);
    for (int i = 0; i < thumbs.size(); ++i) {
        QRect cell((i % cells) * cw, (i / cells) * ch, cw, ch);
        QSize sz = thumbs[i].size().scaled(cell.size(), Qt::KeepAspectRatioByExpanding);
        QRect tr(QPoint(cell.center().x() - sz.width() / 2, cell.center().y() - sz.height() / 2), sz);
        p.save();
        p.setClipRect(cell.adjusted(0, 0, -1, -1));
        p.drawImage(tr, thumbs[i]);
        p.restore();
    }
    return out;
}
int thumbSizeSetting() { return g_thumbSize.load(); }
bool hasRealAlpha(const QImage &img) {
    if (img.isNull() || !img.hasAlphaChannel()) return false;
    QImage a = img.format() == QImage::Format_ARGB32 ? img
               : img.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < a.height(); ++y) {
        const quint32 *row = reinterpret_cast<const quint32 *>(a.constScanLine(y));
        for (int x = 0; x < a.width(); ++x)
            if ((row[x] >> 24) != 0xff) return true;
    }
    return false;
}
// Cheap header check: could this source carry alpha? PNG colour type
// 4/6 or a tRNS chunk; WebP VP8X alpha flag / VP8L; others assumed yes.
bool sourceMayHaveAlpha(const QString &path) {
    QString ext = QFileInfo(path).suffix().toLower();
    if (ext == "jpg" || ext == "jpeg" || ext == "bmp" || ext == "ppm")
        return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    QByteArray h = f.read(65536);
    if (ext == "png") {
        if (h.size() < 26) return false;
        quint8 ct = quint8(h[25]); // IHDR colour type
        if (ct == 4 || ct == 6) return true;
        return h.contains("tRNS");
    }
    if (ext == "webp") {
        if (h.contains("VP8L")) return true;
        int i = h.indexOf("VP8X");
        return i >= 0 && h.size() > i + 8 && (quint8(h[i + 8]) & 0x10);
    }
    return true; // gif/svg/tif/avif/jxl/heic/kra/...
}
QByteArray toJpeg(const QImage &img) {
    QString fmt = g_thumbFormat.load() == 1 ? "JPEG" : g_thumbFormat.load() == 2 ? "PNG" : "WEBP";
    int quality = g_thumbQuality.load();
    QByteArray b; QBuffer buf(&b); buf.open(QIODevice::WriteOnly);
    // Real alpha always PNG: WebP save may be absent (fallback JPEG
    // flattened alpha) or drop alpha -- cached icons lost transparency.
    if (hasRealAlpha(img)) { img.save(&buf, "PNG"); return b; }
    if (!img.save(&buf, fmt.toLatin1().constData(), quality)) {
        b.clear(); buf.seek(0);
        img.save(&buf, "JPEG", quality);
    }
    return b;
}
// ------------------------------------------------------------------- search
// Ranked like a web search: exact > prefix > word-prefix > substring >
// subsequence fuzzy. Multi-token queries require every token to match.
int scoreMatchToken(const QString &nameLower, const QString &pathLower, const QString &tok) {
    if (nameLower == tok) return 1000;
    if (nameLower.startsWith(tok)) return 800;
    int pos = nameLower.indexOf(tok);
    if (pos > 0) {
        QChar before = nameLower[pos - 1];
        return (before == ' ' || before == '_' || before == '-' || before == '.')
                   ? 700 : 600 - qMin(pos, 100);
    }
    if (pathLower.contains(tok)) return 250;
    // subsequence fuzzy: a p p l e in order
    int ti = 0;
    for (QChar c : nameLower) if (ti < tok.size() && c == tok[ti]) ++ti;
    return ti == tok.size() ? 300 : 0;
}
int scoreMatch(const QString &nameLower, const QString &pathLower, const QStringList &tokens) {
    float total = 0;
    for (const QString &tok : tokens) {
        int s = scoreMatchToken(nameLower, pathLower, tok);
        if (s == 0) return 0;
        total += s;
    }
    return total - qMin(int(nameLower.size()), 60); // shorter names win ties
}
QVector<FilterToken> compileFilterTokens(const QStringList &tokens) {
    QVector<FilterToken> out;
    out.reserve(tokens.size());
    for (const QString &tok : tokens) {
        FilterToken ft;
        if (tok.startsWith("type:")) {
            ft.type = FilterToken::TypeFilter; ft.text = tok.mid(5);
        } else if (tok.startsWith("ext:")) {
            ft.type = FilterToken::Ext; ft.text = tok.mid(4);
        } else if (tok.startsWith("size:")) {
            ft.type = FilterToken::Size;
            QString v = tok.mid(5);
            ft.greater = v.startsWith('>');
            ft.less = v.startsWith('<');
            if (ft.greater || ft.less) v = v.mid(1);
            double mult = 1;
            if (v.endsWith("gb")) { mult = 1e9; v.chop(2); }
            else if (v.endsWith("mb")) { mult = 1e6; v.chop(2); }
            else if (v.endsWith("kb")) { mult = 1e3; v.chop(2); }
            ft.want = qint64(v.toDouble() * mult);
        } else if (tok.contains('*') || tok.contains('?')) {
            ft.type = FilterToken::Glob;
            ft.re = QRegularExpression(QRegularExpression::wildcardToRegularExpression(tok),
                                       QRegularExpression::CaseInsensitiveOption);
        } else {
            ft.type = FilterToken::Plain; ft.text = tok;
        }
        out.push_back(std::move(ft));
    }
    return out;
}
int scoreFilterTokens(const FilterMeta &m, bool isDir, Kind kind, qint64 size, const QVector<FilterToken> &compiled) {
    int total = 0;
    const int penalty = qMin(int(m.nameLower.size()), 60);
    for (const FilterToken &ft : compiled) {
        switch (ft.type) {
        case FilterToken::TypeFilter: {
            const QString &t = ft.text;
            bool ok = (t == "dir" && isDir) || (t == "video" && kind == Kind::Video) ||
                      (t == "image" && kind == Kind::Image) || (t == "text" && kind == Kind::Text) ||
                      (t == "audio" && kind == Kind::Audio) || (t == "pdf" && kind == Kind::Pdf) ||
                      (t == "file" && !isDir);
            if (!ok) return 0;
            total += 100;
            break;
        }
        case FilterToken::Ext:
            if (m.extLower != ft.text) return 0;
            total += 100;
            break;
        case FilterToken::Size:
            if (ft.greater && !(size > ft.want)) return 0;
            if (ft.less && !(size < ft.want)) return 0;
            if (!ft.greater && !ft.less && size != ft.want) return 0;
            total += 100;
            break;
        case FilterToken::Glob:
            if (!ft.re.match(m.nameLower).hasMatch()) return 0;
            total += 500;
            break;
        case FilterToken::Plain: {
            int sc = scoreMatchToken(m.nameLower, m.pathLower, ft.text);
            if (sc == 0) return 0;
            total += sc - penalty;
            break;
        }
        }
    }
    return total;
}
int filterScore(const QString &name, const QString &path, bool isDir, Kind kind, qint64 size, const QStringList &tokens) {
    FilterMeta meta{name.toLower(), path.toLower(), QFileInfo(name).suffix().toLower()};
    return scoreFilterTokens(meta, isDir, kind, size, compileFilterTokens(tokens));
}
float halfToFloat(quint16 h) {
    quint32 sign = quint32(h & 0x8000) << 16;
    quint32 exp = (h >> 10) & 0x1f;
    quint32 frac = h & 0x3ff;
    quint32 bits;
    if (exp == 0) bits = sign; // flush subnormal to zero: embeddings ~0 there
    else if (exp == 31) bits = sign | 0x7f800000 | (frac << 13);
    else bits = sign | ((exp + 112) << 23) | (frac << 13);
    float f; memcpy(&f, &bits, 4); return f;
}
quint16 floatToHalf(float f) {
    quint32 bits; memcpy(&bits, &f, 4);
    quint32 sign = (bits >> 16) & 0x8000;
    int exp = int((bits >> 23) & 0xff) - 112;
    quint32 frac = bits & 0x7fffff;
    if (exp <= 0) return quint16(sign);
    if (exp >= 31) return quint16(sign | 0x7c00);
    return quint16(sign | (quint32(exp) << 10) | (frac >> 13));
}
QVector<float> embFromBytesFwd(const QByteArray &b) {
    // Truncated int8/fp16 headers (e.g. an empty vector once stored in
    // the hash cache as bare "I1"+scale) must read as empty, not as a
    // 1-d garbage vector that blocks re-indexing forever.
    if (b.startsWith("I1") && b.size() <= 6) return {};
    if (b.startsWith("H1") && b.size() <= 2) return {};
    if (b.startsWith("I1") && b.size() > 6) { // int8 + scale (quarter size)
        float scale; memcpy(&scale, b.constData() + 2, 4);
        int n = b.size() - 6;
        QVector<float> v(n);
        const qint8 *p = reinterpret_cast<const qint8 *>(b.constData() + 6);
        for (int i = 0; i < n; ++i) v[i] = p[i] * scale;
        return v;
    }
    if (b.startsWith("H1")) { // fp16 records (half the pack size)
        int n = (b.size() - 2) / 2;
        QVector<float> v(n);
        const quint16 *p = reinterpret_cast<const quint16 *>(b.constData() + 2);
        for (int i = 0; i < n; ++i) v[i] = halfToFloat(p[i]);
        return v;
    }
    QVector<float> v(int(b.size() / sizeof(float)));
    memcpy(v.data(), b.constData(), v.size() * sizeof(float));
    return v;
}
QByteArray embToBytesFwd(const QVector<float> &v) {
    // int8 quantization: cosine error ~0.0004 (measured), 1/4 fp32 size.
    if (v.isEmpty()) return {};
    float mx = 0;
    for (float x : v) mx = qMax(mx, qAbs(x));
    float scale = mx > 0 ? mx / 127.0f : 1.0f;
    QByteArray b("I1", 2);
    b.append(reinterpret_cast<const char *>(&scale), 4);
    b.resize(6 + v.size());
    qint8 *p = reinterpret_cast<qint8 *>(b.data() + 6);
    for (int i = 0; i < v.size(); ++i)
        p[i] = qint8(qBound(-127.0f, v[i] / scale, 127.0f));
    return b;
}
// Name-only by default: CLIP embeddings + OCR text are attached lazily
// (attachSemanticData) only when a semantic/OCR query is actually made,
// so filename search never pays the memory or pack IO for them.
QVector<IndexEntry> buildIndex(const QString &root, bool showHidden, std::atomic<int> *progress, const std::atomic<bool> *cancel, const std::function<void(QVector<IndexEntry> &&)> &batchSink, bool wantSemantic) {
    QVector<IndexEntry> out;
    if (!batchSink) out.reserve(1024);
    QVector<IndexEntry> batch;
    if (batchSink) batch.reserve(128);
    // Raw readdir/fstatat walk: entryInfoList + QFileInfo +
    // relativeFilePath + two toLower() per entry cost ~4x the syscalls
    // (100k entries: ~1930ms -> ~500ms). Same traversal order (LIFO
    // stack, readdir order), same entries: QDir::AllEntries meant
    // regular files + dirs only, so broken symlinks and
    // fifos/sockets/devices are excluded, symlinks to dirs are listed
    // but not descended, hidden means dot-prefixed.
    struct Frame { QString abs; QString rel; };
    QVector<Frame> stack{{root, {}}};
    while (!stack.isEmpty()) {
        if (cancel && cancel->load()) return {};
        Frame fr = stack.takeLast();
        PreviewPack clipPack, ocrPack;
        if (wantSemantic) {
            clipPack.load(fr.abs, ".embeddings-clip.pack");
            ocrPack.load(fr.abs, ".ocr.pack");
        }
        DIR *d = ::opendir(QFile::encodeName(fr.abs).constData());
        if (!d) continue;
        const int dfd = ::dirfd(d);
        while (const dirent *de = ::readdir(d)) {
            if (cancel && cancel->load()) { ::closedir(d); return {}; }
            const char *name = de->d_name;
            if (name[0] == '.' &&
                (!name[1] || (name[1] == '.' && !name[2]))) continue;
            if (!showHidden && name[0] == '.') continue;
            if (isPackFile(name)) continue;
            struct stat st;
            if (::fstatat(dfd, name, &st, 0) != 0) continue;
            const bool isDir = S_ISDIR(st.st_mode);
            if (!isDir && !S_ISREG(st.st_mode)) continue;
            QString qname = QFile::decodeName(name);
            // entryInfoList dropped names that don't survive decode
            // (non-UTF8 bytes); a replacement-char rel would not open.
            for (const char *p = name; *p; ++p)
                if (uchar(*p) >= 128) {
                    if (QFile::encodeName(qname) != name) qname.clear();
                    break;
                }
            if (qname.isEmpty()) continue;
            QString rel = fr.rel.isEmpty() ? qname : fr.rel + '/' + qname;
            IndexEntry ie{rel, lowerFast(qname), lowerFast(rel), isDir,
                          qint64(st.st_size), qint64(st.st_mtime),
                          kindOf(qname, isDir), {}, {}};
            if (wantSemantic && !isDir) {
                ie.clipEmb = embFromBytesFwd(clipPack.readRaw(qname, ie.mtime, ie.size));
                ie.ocrText = QString::fromUtf8(ocrPack.readRaw(qname, ie.mtime, ie.size));
            }
            if (batchSink) {
                batch.push_back(std::move(ie));
                if (batch.size() >= 128) {
                    batchSink(std::move(batch));
                    batch = QVector<IndexEntry>();
                    batch.reserve(128);
                }
            } else {
                out.push_back(std::move(ie));
            }
            if (progress) progress->fetch_add(1);
            if (isDir) {
                bool link = de->d_type == DT_LNK;
                if (de->d_type == DT_UNKNOWN) {
                    struct stat lst;
                    link = ::fstatat(dfd, name, &lst, AT_SYMLINK_NOFOLLOW) == 0 &&
                           S_ISLNK(lst.st_mode);
                }
                if (!link) stack.push_back({fr.abs + '/' + qname, rel});
            }
        }
        ::closedir(d);
    }
    if (batchSink) {
        if (!batch.isEmpty()) batchSink(std::move(batch));
        return {};
    }
    return out;
}
// Attach CLIP + OCR to a name-only index, loading each folder's pack
// once (single-pass shared index). Runs on a worker; input is a copy.
QVector<IndexEntry> attachSemanticData(QVector<IndexEntry> index, const QString &root) {
    QHash<QString, QPair<PreviewPack, PreviewPack>> packs;
    for (IndexEntry &e : index) {
        if (e.isDir) continue;
        const QString relDir = QFileInfo(e.rel).path();
        const QString dir = relDir == "." ? root : root + "/" + relDir;
        auto it = packs.find(dir);
        if (it == packs.end()) {
            QPair<PreviewPack, PreviewPack> pr;
            pr.first.load(dir, ".embeddings-clip.pack");
            pr.second.load(dir, ".ocr.pack");
            it = packs.insert(dir, pr);
        }
        const QString name = QFileInfo(e.rel).fileName();
        e.clipEmb = embFromBytesFwd(it->first.readRaw(name, e.mtime, e.size));
        e.ocrText = QString::fromUtf8(it->second.readRaw(name, e.mtime, e.size));
    }
    return index;
}
