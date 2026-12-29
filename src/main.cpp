// Photon — a speed-of-light file browser prototype.
// Design targets: cached folder paints in one frame, search answers per
// keystroke, hover preview is a real player, previews live in a sidecar
// pack inside the directory (encrypted for free inside a gocryptfs vault,
// immune to mount-point changes, never leaked to ~/.cache).
#include <QApplication>
#include <dlfcn.h>
#include <sys/resource.h>
#include <QMainWindow>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QLineEdit>
#include <QLabel>
#include <QStatusBar>
#include <QMenuBar>
#include <QProxyStyle>
#include <QStyleOption>
#include <QWidget>
#include <QScrollBar>
#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QImageReader>
#include <QMovie>
#include <QFontDatabase>
#include <QBuffer>
#include <QProcess>
#include <QProgressDialog>
#include <QProgressBar>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QThreadPool>
#include <QThread>
#include <QSpinBox>
#include <QComboBox>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QRunnable>
#include <QTimer>
#include <QGraphicsOpacityEffect>
#include <QElapsedTimer>
#include <QDesktopServices>
#include <QUrl>
#include <QMimeData>
#include <QDrag>
#include <QClipboard>
#include <QInputDialog>
#include <QMessageBox>
#include <QSettings>
// One long-lived settings object: a temporary QSettings syncs the
// whole config file to disk when destroyed, and navigate/filter
// created one per call. Shared instance + periodic/close sync.
// QSettings also auto-syncs on every setValue: it posts itself an
// UpdateRequest event whose handler rewrites the whole config file
// on the GUI thread. Navigate setValue(folderScroll) therefore put
// a ~25ms (VM) / ~110ms (HDD) config rewrite in the event queue
// ahead of the listing-finished event -- the fixed listing floor.
// Swallow UpdateRequest; explicit sync() (timer/close) still writes.
struct PhotonSettings : QSettings {
    PhotonSettings() : QSettings("photon", "photon") {}
    bool event(QEvent *e) override {
        if (e->type() == QEvent::UpdateRequest) return true;
        return QSettings::event(e);
    }
};
static QSettings &appSettings() {
    static QSettings *s = [] {
        auto *v = new PhotonSettings;
        v->setAtomicSyncRequired(false);
        return v;
    }();
    return *s;
}
#include <QScreen>
#include <QGuiApplication>
#include <QFileSystemWatcher>
#include <QCollator>
#include <QPlainTextEdit>
#include <QSocketNotifier>
#include <QSplitter>
#include <QListWidget>
#include <QTableWidget>
#include <malloc.h>
#include <QtDBus/QDBusConnection>
#include <QtDBus/QDBusMessage>
#include <QtDBus/QDBusObjectPath>
#include <QtDBus/QDBusPendingCall>
#include <QtDBus/QDBusPendingCallWatcher>
#include <QHeaderView>
#include <QStorageInfo>
#include <QStandardPaths>
#include <QXmlStreamReader>
#include <QRegularExpression>
#include <QtEndian>
#include <QSlider>
#include <QLibrary>
#include <QActionGroup>
#include <QDirIterator>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QSharedPointer>
#include <QRegion>
#include <QMutex>
#include <QWaitCondition>
#include <cmath>
#include <QCryptographicHash>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTextEdit>
#include <QSyntaxHighlighter>
#include <QMimeDatabase>
#include <QIcon>
#include <QComboBox>
#include <QPushButton>
#include <QGridLayout>
#include <clocale>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QtConcurrent>
#include <QFutureWatcher>
#include <QPointer>
#include <functional>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <chrono>
#include <pty.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <signal.h>
#include "mpvwidget.h"
#include "embed.h"

static const char *kPackName = ".photon.pack"; // one pack per folder, typed records
static bool isPackFile(const char *name) {
    return !strcmp(name, ".photon.pack") || !strcmp(name, ".previews.pack") ||
           !strcmp(name, ".embeddings-dino.pack") || !strcmp(name, ".embeddings-clip.pack") ||
           !strcmp(name, ".ocr.pack") || !strcmp(name, ".face.pack") ||
           !strcmp(name, ".meta.pack");
}
static bool isPackFile(const QString &name) {
    return name == ".photon.pack" || name == ".previews.pack" ||
           name == ".embeddings-dino.pack" || name == ".embeddings-clip.pack" ||
           name == ".ocr.pack" || name == ".face.pack" || name == ".meta.pack";
}
// Freedesktop trash (home trash; QFile::moveToTrash agrees, incl.
// XDG_DATA_HOME). Browsing it must never write sidecars or accept
// pastes: items there are owned by their .trashinfo.
static QString photonTrashFilesDir() {
    QString xdg = qEnvironmentVariable("XDG_DATA_HOME");
    QString base = xdg.startsWith('/') ? xdg
                                       : QDir::homePath() + "/.local/share";
    return QDir::cleanPath(base + "/Trash/files");
}
static QString canonicalPrefixPath(const QString &path) {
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
static bool isInTrashPath(const QString &path) {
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
static bool g_sidecarEnabled = true;
static bool g_soundEnabled = false; // menu-bar toggle: load+play preview audio
static bool g_iconsEnabled = true;  // F3: thumbnails vs format icons only
static bool g_previewFill = true;   // View toggle: preview as big as fits the window
static bool g_previewWindowBounds = true; // View toggle: bound preview to window vs screen
static bool g_scrollBars = false;
static bool g_fillWidth = true;
static bool g_focusOpen = false;
static bool g_previewDim = true; // fade preview while scrolling/menu // Space focus up: no hover previews // scale cells to fill leftover width // View toggle: scroll bars (off = wheel/keys only)
static double g_altScrubSpeed = 0.5; // Settings > Video; 1.0 = old step
// Disabled menu/button text: stylesheet color + palette Disabled
// roles still drew extra dark on KDE/Breeze (System palette can
// disagree with the menu bg). Paint-time fix: derive a translucent
// foreground from the actual background lightness, every draw.
class PhotonStyle : public QProxyStyle {
public:
    using QProxyStyle::QProxyStyle;
    void drawControl(ControlElement element, const QStyleOption *option,
                     QPainter *painter, const QWidget *widget) const override {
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
};
// Scrub delta: vertical wheel is primary. Direction reversed at
// user request Dec 29: up = advance, down = back (Qt angleDelta y
// positive = up, hence the negation). Horizontal (tilt wheel /
// axis-swapped drivers) is only a fallback when no vertical delta
// arrives: left = advance like wheel-up, right = back.
static int wheelScrubDelta(QWheelEvent *e) {
    if (e->angleDelta().y()) return -e->angleDelta().y();
    if (e->pixelDelta().y()) return -e->pixelDelta().y() * 4;
    if (e->angleDelta().x()) return e->angleDelta().x();
    return e->pixelDelta().x() * 4;
}
static bool g_indexingEnabled = true;
bool g_blurAdult = false;
static bool g_thumbSmooth = true; // Preview Image Settings: bilinear grid paint
bool g_colorPopupOpen = false;
std::atomic<long long> g_indexMsTotal{0};
// Wall-clock indexing rate (job timers miss queue/GUI/pause contention
// and get diluted by cache hits, making ETA wildly optimistic).
static double g_wallMsPerFile = 0;
static qint64 g_wallLastMs = 0;
static int g_wallLastDone = -1;
static int g_wallTotal = -1;
static QString g_wallDir;
std::atomic<long long> g_indexCount{0};
// Helper subprocesses (ffmpeg/tesseract/pdftoppm/unzip/...) run as stack
// QProcesses on worker threads, so findChildren<QProcess*>() on the main
// window never sees them: closing Photon orphaned them in htop. Register
// every helper pid here so exit can kill the lot.
static QMutex g_helperMutex;
static QSet<qint64> g_helperPids;
struct HelperGuard {
    qint64 pid = 0;
    explicit HelperGuard(QProcess &proc) {
        if (proc.waitForStarted(3000)) {
            pid = proc.processId();
            if (pid > 0) { QMutexLocker l(&g_helperMutex); g_helperPids.insert(pid); }
        }
    }
    ~HelperGuard() {
        if (pid > 0) { QMutexLocker l(&g_helperMutex); g_helperPids.remove(pid); }
    }
};
static void killAllHelpers() {
    QSet<qint64> pids;
    { QMutexLocker l(&g_helperMutex); pids = g_helperPids; }
    for (qint64 pid : pids) ::kill(pid_t(pid), SIGKILL);
}
// ffmpeg/ffprobe resolution: Deckard build (median -49% on FX-6300 bench)
// wins over system. Order: $PHOTON_FFMPEG_DIR, <exe>/deckard-ffmpeg/,
// ~/.local/share/photon/deckard-ffmpeg/, then PATH. Cached per name;
// runCapture falls back to PATH if a bundled binary fails to start.
static QString ffmpegHelper(const QString &name) {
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
static QString deckardFfmpegPath() {
    const QString p = ffmpegHelper("ffmpeg");
    return p.contains('/') ? p : QString(); // PATH = system, no badge
}
static void startFfmpeg(QProcess &proc, const QStringList &args) {
    const QString r = ffmpegHelper("ffmpeg");
    proc.start(r, args);
    if (r != "ffmpeg" && !proc.waitForStarted(3000))
        proc.start("ffmpeg", args); // bundled failed: PATH fallback
}
// Decode via ffmpeg; if the bundled build returns nothing (codec it
// lacks, e.g. some WebP variants), retry system ffmpeg before giving up.
static QImage ffmpegDecodeImage(const QStringList &args, int timeoutMs = 3000) {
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
static QMutex g_treeMutex;
static QString g_treeDir;
static int g_treeDone = 0;
static bool g_treeActive = false;
// Stable per-folder settings key (SHA-1 of the clean path). Shared by
// folder cats/sort and the indexing opt-out below.
static QString folderSettingsKey(const QString &path) {
    return QString::fromLatin1(QCryptographicHash::hash(
        QDir::cleanPath(path).toUtf8(), QCryptographicHash::Sha1).toHex());
}
// Per-folder indexing opt-out (tab right-click). Default: index.
// Stored as indexOptOut/<sha1>=true only when the user opts out. The old
// indexOptIn/<qHash> key defaulted to false, so folders never indexed
// unless explicitly enabled; a stored old value is an explicit user
// choice (true=enable, false=disable after toggling) and is migrated
// verbatim, while an absent old value means "never chose" -> default on.
static bool folderIndexingAllowed(const QString &dir) {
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
static void setFolderIndexingAllowed(const QString &dir, bool allowed) {
    QSettings &settings = appSettings();
    settings.setValue("indexOptOut/" + folderSettingsKey(dir), !allowed);
    settings.remove("indexOptIn/" + QString::number(qHash(dir)));
}
static QVector<QVector<float>> g_labelEmbs;
static QVector<float> g_adultNsfw, g_adultSafe;
static QMutex g_labelMutex;
static std::atomic<bool> g_labelsStarted{false};
static void precomputeLabels() {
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
static std::atomic<bool> g_embedWarmStarted{false};
static void ensureEmbedWarmup() {
    if (!Embed::modelAvailable(Embed::Model::Dino) &&
        !Embed::modelAvailable(Embed::Model::Clip))
        return;
    if (!g_embedWarmStarted.exchange(true)) Embed::warmup();
    precomputeLabels();
}
static void resetEmbedWarmup() { // models (re)downloaded / variant switch
    g_embedWarmStarted = false;
    g_labelsStarted = false;
    QMutexLocker l(&g_labelMutex);
    g_labelEmbs.clear(); g_adultNsfw.clear(); g_adultSafe.clear();
}
static float adultScoreEmb(const QVector<float> &emb) {
    if (emb.isEmpty()) return 0;
    QMutexLocker l(&g_labelMutex);
    if (g_adultNsfw.isEmpty() || g_adultSafe.isEmpty()) return 0;
    return Embed::cosine(emb, g_adultNsfw) - Embed::cosine(emb, g_adultSafe);
}
static float textLabelScore(const QVector<float> &emb) {
    // Max cosine to "screenshot"/"text" labels (indices 27/28); -1 unknown.
    if (emb.isEmpty()) return -1;
    QMutexLocker l(&g_labelMutex);
    if (g_labelEmbs.size() <= 28) return -1;
    return qMax(Embed::cosine(emb, g_labelEmbs[27]),
                Embed::cosine(emb, g_labelEmbs[28]));
}
static bool adultLabelsReady() {
    QMutexLocker l(&g_labelMutex);
    return !g_adultNsfw.isEmpty() && !g_adultSafe.isEmpty();
}

// Face registry: named people, persisted globally (not in vaults).
struct FacePerson { QString name; QVector<float> emb; };
static QString facesRegistryPath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/faces.json";
}
static QVector<FacePerson> loadFaceRegistry() {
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
static void saveFaceRegistry(const QVector<FacePerson> &people) {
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
static bool g_faceRegistryDirty = true;
static QString faceNameFor(const QVector<float> &emb, bool createFiller = false) {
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
static std::atomic<int> g_indexPauseMs{250};
static std::atomic<int> g_ocrMode{0};
static std::atomic<bool> g_forceFaceRecheck{false};
static std::atomic<int> g_thumbPending{0}; // icons first-class priority
static std::atomic<int> g_thumbQueued{0}; // pending but not yet running
static std::atomic<qint64> g_thumbJobs{0}, g_thumbPackDecodes{0},
    g_thumbGenerated{0}, g_thumbCacheHits{0}, g_thumbCoalesced{0};
static QElapsedTimer g_bootClock; // started in main(), PHOTON_DEBUG timings
struct PhotonApp : QApplication {
    using QApplication::QApplication;
    bool notify(QObject *o, QEvent *e) override {
        static const bool debug = qEnvironmentVariableIsSet("PHOTON_DEBUG");
        if (!debug) return QApplication::notify(o, e);
        QElapsedTimer t; t.start();
        bool r = QApplication::notify(o, e);
        if (t.elapsed() >= 4)
            qWarning() << "[gui]" << g_bootClock.elapsed() << t.elapsed()
                       << "ms event" << int(e->type())
                       << o->metaObject()->className() << o->objectName();
        return r;
    }
};
static void dbgBoot(const char *what, const QString &extra = QString()) {
    if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
        qWarning() << "[boot]" << g_bootClock.elapsed() << "ms" << what << extra;
}
static void yieldToThumbs() {
    for (int i = 0; i < 200 && g_thumbPending.load() > 0; ++i)
        QThread::msleep(50);
} // 0 smart CLIP-gated, 1 exhaustive, 2 off // default cooldown, PC runs hot      // cooldown between indexed files
static std::atomic<int> g_indexDecodeSize{256}; // decode size fed to models
static QString g_clipVariant = "s2"; // s0 | s2 | b
static QString g_dinoVariant = "b";  // s | b
// Variant strings are written from the settings dialog while worker
// threads read them (pack prefixes, provenance): guard every access.
static QMutex &variantMutex() { static QMutex m; return m; }
static QString clipVariant() { QMutexLocker l(&variantMutex()); return g_clipVariant; }
static QString dinoVariant() { QMutexLocker l(&variantMutex()); return g_dinoVariant; }
static void setVariants(const QString &clip, const QString &dino) {
    QMutexLocker l(&variantMutex()); g_clipVariant = clip; g_dinoVariant = dino;
}
static bool g_previewInfo = false;  // View/P toggle: properties overlay on preview
// True only when the model file on disk is the selected variant. Marker
// absent = pre-marker download, which was always DINO-B + CLIP-S2. Without
// this, switching variant in Indexing Properties immediately indexes with
// the old model file and tags its vectors as the new variant.
static bool downloadedVariantMatches(bool dino) {
    QFile marker(Embed::modelsDir() + (dino ? "/dino-variant.txt" : "/clip-variant.txt"));
    QString have = marker.open(QIODevice::ReadOnly)
        ? QString::fromUtf8(marker.readAll()).trimmed()
        : (dino ? "b" : "s2");
    return have == (dino ? dinoVariant() : clipVariant());
}

enum class Kind { Dir, Image, Video, Text, Audio, Pdf, Archive, Font, Other };
// toLower() without the Unicode machinery when the string is plain
// ASCII (the overwhelmingly common filename); identical result either
// way, non-ASCII falls back to QString::toLower().
static QString lowerFast(const QString &s) {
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
static Kind kindOf(const QString &name, bool isDir) {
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
static QString humanSize(qint64 n) {
    if (n < 1024) return QString::number(n) + " B";
    const char *u[] = {"KB","MB","GB","TB"};
    double v = n;
    for (auto s : u) { v /= 1024.0; if (v < 1024) return QString::number(v, 'f', v < 10 ? 1 : 0) + " " + s; }
    return QString::number(v, 'f', 1) + " PB";
}

// ---------------------------------------------------------------- pack file
// Append-only record log: name, mtime, size, jpeg bytes. Last record wins.
// Scan reads only headers (seeking over image data), so opening a folder
// with 10k cached previews is one sequential pass over a single file.
struct PackRecord { qint64 offset = 0; quint32 len = 0; qint64 mtime = 0; qint64 size = 0; QString file; qint64 fileSize = -1; };
// Bounded cache of open pack fds, read with pread (thread-safe, no seek,
// no open/close per record). Keyed by path+file size so an appended or
// replaced pack never serves bytes through a stale descriptor; compaction
// clears it explicitly (it can shrink back to a previously seen size).
static QMutex &packFdMutex() { static QMutex m; return m; }
static QHash<QString, int> &packFdCache() { static QHash<QString, int> c; return c; }
static QStringList &packFdOrder() { static QStringList o; return o; }
static void clearPackFdCache() {
    QMutexLocker lock(&packFdMutex());
    for (int fd : packFdCache()) ::close(fd);
    packFdCache().clear(); packFdOrder().clear();
}
static QByteArray packPread(const QString &path, qint64 fileSize, qint64 offset, quint32 len) {
    if (len == 0) return {};
    const QString key = path + QChar(0x1f) + QString::number(fileSize);
    int fd = -1;
    {
        QMutexLocker lock(&packFdMutex());
        auto it = packFdCache().find(key);
        if (it != packFdCache().end()) {
            fd = it.value();
            packFdOrder().removeAll(key); packFdOrder().append(key);
        } else {
            fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) return {};
            while (packFdCache().size() >= 64 && !packFdOrder().isEmpty()) {
                const QString old = packFdOrder().takeFirst();
                auto oit = packFdCache().find(old);
                if (oit != packFdCache().end()) { ::close(oit.value()); packFdCache().erase(oit); }
            }
            packFdCache().insert(key, fd); packFdOrder().append(key);
        }
    }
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
static QRecursiveMutex &packWriteMutex() {
    static QRecursiveMutex m; return m;
}
// Cross-process serialization: flock on the containing directory, so no
// leftover lock file appears in the listing and compaction's rename cannot
// detach the lock from the pack inode.
struct PackDirLock {
    int fd = -1;
    explicit PackDirLock(const QString &dir, bool shared = false) {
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
    ~PackDirLock() {
        if (fd >= 0) {
            ::flock(fd, LOCK_UN);
            ::close(fd);
        }
    }
    PackDirLock(const PackDirLock &) = delete;
    PackDirLock &operator=(const PackDirLock &) = delete;
};
// Async pack appends: UI callers enqueue records; one writer thread batches
// them per pack file under a single open/flock/write/flush. Readers see
// queued and freshly committed records through an in-memory overlay, so
// caches stay coherent until the next full PreviewPack::load.
struct PackPendingEntry { QByteArray payload; qint64 mtime = 0, size = 0; };
struct PackWriteItem {
    QString path; QByteArray key; QByteArray record;
    int header = 0; qint64 mtime = 0, size = 0;
};
static QMutex &packOverlayMutex() { static QMutex m; return m; }
static QHash<QString, PackPendingEntry> &pendingPackRecords() {
    static QHash<QString, PackPendingEntry> h; return h;
}
static QHash<QString, PackRecord> &committedPackRecords() {
    static QHash<QString, PackRecord> h; return h;
}
static QString packOverlayKey(const QString &path, const QByteArray &key) {
    return path + QChar('\0') + QString::fromUtf8(key);
}
static bool packOverlayGet(const QString &path, const QByteArray &key,
                           qint64 mtime, qint64 size, QByteArray *out) {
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
static bool packOverlayHas(const QString &path, const QByteArray &key,
                           qint64 mtime, qint64 size) {
    return packOverlayGet(path, key, mtime, size, nullptr);
}
class PackWriter {
public:
    static PackWriter &instance() { static PackWriter w; return w; }
    void enqueue(const QString &path, const QByteArray &key, const QByteArray &record,
                 int header, qint64 mtime, qint64 size) {
        {
            QMutexLocker lock(&packOverlayMutex());
            const QString k = packOverlayKey(path, key);
            if (pendingPackRecords().size() < 20000 || !k.contains(":thumb:"))
                pendingPackRecords().insert(k, PackPendingEntry{record.mid(header), mtime, size});
            committedPackRecords().remove(k);
        }
        {
            QMutexLocker lock(&m_mutex);
            m_queue.push_back({path, key, record, header, mtime, size});
        }
        m_cv.wakeOne();
    }
    qint64 knownSize(const QString &path) {
        QMutexLocker lock(&m_mutex);
        return m_knownSize.value(path, -1);
    }
    // Block until everything enqueued so far is on disk (compaction/exit).
    void flush() {
        QMutexLocker lock(&m_mutex);
        m_flushRequested = true;
        m_cv.wakeAll();
        while (m_flushRequested) m_idleCv.wait(&m_mutex);
    }
    void dropCommittedOverlay(const QString &path) {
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
private:
    PackWriter() : m_thread([this] { run(); }) {}
    ~PackWriter() {
        {
            QMutexLocker lock(&m_mutex);
            m_stop = true;
        }
        m_cv.wakeAll();
        if (m_thread.joinable()) m_thread.join();
    }
    void run() {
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
    void writeBatch(const QString &path, const QVector<PackWriteItem> &items) {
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
    QMutex m_mutex;
    QWaitCondition m_cv, m_idleCv;
    QVector<PackWriteItem> m_queue;
    QHash<QString, qint64> m_knownSize;
    bool m_stop = false, m_flushRequested = false, m_writing = false;
    std::thread m_thread;
};
struct PreviewPack {
    QString dir;
    QString prefix = "thumb:"; // record type inside the unified pack
    QHash<QString, PackRecord> index;
    bool loaded = false;
    qint64 stamp = -1;
    QString filePath() const { return dir + "/" + kPackName; }
    static QString prefixFor(const QString &legacyFile) {
        if (legacyFile.contains("dino")) return "dino-" + dinoVariant() + ":";
        if (legacyFile.contains("clip")) return "clip-" + clipVariant() + ":";
        if (legacyFile.contains("ocr")) return "ocr:";
        if (legacyFile.contains("meta")) return "meta:";
        if (legacyFile.contains("face")) return "face:";
        return "thumb:";
    }
    // One parse of the unified pack builds every record-type index at
    // once (thumb/dino/clip/ocr/face/meta + aliases); all PreviewPack
    // views of a folder share it. Legacy fallback files are parsed first
    // (thumbs/OCR/face/meta only -- legacy embedding packs predate model
    // versioning and must not resurrect stale vectors), unified records
    // then override, last record wins, exactly as the old per-type loads.
    struct IndexSet {
        QString stampKey; // sizes of unified + legacy files
        QHash<QString, QHash<QString, PackRecord>> byPrefix;
        qint64 records = 0;
    };
    QSharedPointer<IndexSet> m_set;
    // Buffered sequential reader: headers are parsed from a 256 KB window
    // and payloads skipped, instead of several small QDataStream reads
    // plus a seek per record (brutal on gocryptfs / spinning disks).
    struct PackReader {
        int fd = -1; QByteArray buf; qint64 bufPos = 0; int cur = 0; qint64 fileSize = 0;
        bool open(const QString &path) {
            fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) return false;
            struct stat st{};
            fileSize = ::fstat(fd, &st) == 0 ? qint64(st.st_size) : 0;
            return true;
        }
        ~PackReader() { if (fd >= 0) ::close(fd); }
        qint64 pos() const { return bufPos + cur; }
        bool fill() {
            if (cur < buf.size()) return true;
            bufPos += buf.size(); cur = 0;
            buf.resize(256 * 1024);
            ssize_t n;
            do { n = ::read(fd, buf.data(), size_t(buf.size())); } while (n < 0 && errno == EINTR);
            if (n <= 0) { buf.clear(); return false; }
            buf.resize(int(n));
            return true;
        }
        bool readExact(char *dst, int n) {
            while (n > 0) {
                if (!fill()) return false;
                int take = qMin(n, int(buf.size()) - cur);
                memcpy(dst, buf.constData() + cur, size_t(take));
                cur += take; dst += take; n -= take;
            }
            return true;
        }
        bool skip(qint64 n) {
            qint64 avail = buf.size() - cur;
            if (n <= avail) { cur += int(n); return true; }
            qint64 target = pos() + n;
            if (::lseek(fd, off_t(target), SEEK_SET) < 0) return false;
            buf.clear(); cur = 0; bufPos = target;
            return true;
        }
        template <typename T> bool readLE(T *out) {
            char raw[sizeof(T)];
            if (!readExact(raw, int(sizeof(T)))) return false;
            T v; memcpy(&v, raw, sizeof(T));
            *out = qFromLittleEndian(v);
            return true;
        }
    };
    // typed=false: legacy file, keys are bare names stored under legacyPrefix.
    // typed=true: unified file, key prefix selects the index; dino2:/clip2:
    // aliases also land in the dino-b:/clip-s2: index in file order, so
    // last-record-wins interleaving with current-variant records matches
    // the old per-type loader exactly.
    static void parsePackFile(const QString &path, bool typed,
                              const QString &legacyPrefix, IndexSet &set) {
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
    static const QVector<QPair<QString, QString>> &legacyPacks() {
        static const QVector<QPair<QString, QString>> v = {
            {"thumb:", ".previews.pack"}, {"ocr:", ".ocr.pack"},
            {"face:", ".face.pack"}, {"meta:", ".meta.pack"}};
        return v;
    }
    void load(const QString &d, const QString &file = ".previews.pack") {
        QMutexLocker lock(&packWriteMutex());
        dir = d; prefix = prefixFor(file); loaded = true;
        auto sizeOf = [](const QString &path) {
            struct stat st{};
            return ::stat(QFile::encodeName(path).constData(), &st) == 0
                       ? qint64(st.st_size) : qint64(0);
        };
        const qint64 packSize = sizeOf(filePath());
        QString stampKey = QString::number(packSize);
        for (const auto &lp : legacyPacks())
            stampKey += QChar(0x1f) + QString::number(sizeOf(dir + "/" + lp.second));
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
            const qint64 kMaxCachedRecords = 120000;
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
    static QMutex &packCacheMutex() { static QMutex m; return m; }
    static QHash<QString, QSharedPointer<IndexSet>> &packIndexCache() {
        static QHash<QString, QSharedPointer<IndexSet>> c;
        return c;
    }
    static QStringList &packCacheOrder() { static QStringList o; return o; }
    static qint64 &packCacheRecords() { static qint64 n = 0; return n; }
    static void clearPackIndexCache() {
        QMutexLocker clock(&packCacheMutex());
        packIndexCache().clear(); packCacheOrder().clear(); packCacheRecords() = 0;
    }
    bool fileChanged() const {
        QFileInfo pf(filePath());
        const qint64 sz = pf.exists() ? pf.size() : 0;
        if (sz == stamp) return false;
        // Our async writer's own committed append is not an external change.
        return sz != PackWriter::instance().knownSize(filePath());
    }
    QImage readThumb(const QString &name, qint64 mtime, qint64 size) const {
        return QImage::fromData(readRaw(name, mtime, size)); // auto-detect
    }
    QByteArray readRaw(const QString &name, qint64 mtime, qint64 size) const {
        const QByteArray fullKey = (prefix + name).toUtf8();
        QByteArray pending;
        if (packOverlayGet(filePath(), fullKey, mtime, size, &pending))
            return pending;
        auto it = index.constFind(name);
        if (it == index.constEnd() || it->mtime != mtime || it->size != size) return {};
        return packPread(it->file, it->fileSize, it->offset, it->len);
    }
    QByteArray readRawAs(const QString &pfx, const QString &name,
                         qint64 mtime, qint64 size) const {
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
    bool has(const QString &name, qint64 mtime, qint64 size) const {
        if (packOverlayHas(filePath(), (prefix + name).toUtf8(), mtime, size))
            return true;
        auto it = index.constFind(name);
        return it != index.constEnd() && it->mtime == mtime && it->size == size;
    }
    static QByteArray makeRecord(const QByteArray &fullKey, qint64 mtime, qint64 size,
                                 const QByteArray &payload, int *headerLen = nullptr) {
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
    void appendAsync(const QString &name, qint64 mtime, qint64 size, const QByteArray &payload) {
        if (!g_sidecarEnabled || payload.isEmpty()) return;
        const QByteArray fullKey = (prefix + name).toUtf8();
        int header = 0;
        const QByteArray rec = makeRecord(fullKey, mtime, size, payload, &header);
        PackWriter::instance().enqueue(filePath(), fullKey, rec, header, mtime, size);
    }
    static void appendAsyncPrefix(const QString &dir, const QString &pfx,
                                  const QString &name, qint64 mtime,
                                  qint64 size, const QByteArray &payload) {
        if (!g_sidecarEnabled || payload.isEmpty()) return;
        const QByteArray fullKey = (pfx + name).toUtf8();
        int header = 0;
        const QByteArray rec = makeRecord(fullKey, mtime, size, payload, &header);
        PackWriter::instance().enqueue(dir + "/" + kPackName, fullKey, rec,
                                       header, mtime, size);
    }
    static void appendAsyncTo(const QString &dir, const QString &file, const QString &name,
                              qint64 mtime, qint64 size, const QByteArray &payload) {
        if (!g_sidecarEnabled || payload.isEmpty()) return;
        const QByteArray fullKey = (prefixFor(file) + name).toUtf8();
        int header = 0;
        const QByteArray rec = makeRecord(fullKey, mtime, size, payload, &header);
        PackWriter::instance().enqueue(dir + "/" + kPackName, fullKey, rec, header, mtime, size);
    }
    void append(const QString &name, qint64 mtime, qint64 size, const QByteArray &jpeg) {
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
};
static QVector<float> embFromBytesFwd(const QByteArray &b);
static QByteArray embToBytesFwd(const QVector<float> &v);
static quint16 floatToHalf(float f);
// Legacy payloads compaction can shrink in place: fp32/fp16 embedding
// records (pre-int8, incl. tree-indexed fp32) and JSON face records
// (pre-binary). New writes are already int8/binary; without transcoding
// here those records never shrink, because has() blocks re-indexing.
static bool isEmbeddingKey(const QString &key) {
    const int colon = key.indexOf(':');
    if (colon <= 0) return false;
    const QString pfx = key.left(colon);
    return pfx.startsWith("dino") || pfx.startsWith("clip");
}
static qint64 transcodedLen(const QString &key, quint32 len) {
    if (isEmbeddingKey(key)) {
        // fp32 -> int8 is len/4+6; fp16 (H1) -> int8 is (len-2)/2+6.
        // Estimate with the fp32 figure; pass 2 writes the exact bytes.
        return qMin<qint64>(len, qint64(len) / 4 + 6);
    }
    if (key.startsWith("face:")) return qMin<qint64>(len, qint64(len) / 6 + 3);
    return len;
}
static QByteArray transcodePayload(const QString &key, const QByteArray &payload) {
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
static QPair<bool, QString> compactPackFile(const QString &path, bool autoMode = false) {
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
static bool isSvgPath(const QString &path) {
    return path.endsWith(".svg", Qt::CaseInsensitive) ||
           path.endsWith(".svgz", Qt::CaseInsensitive);
}
// SVG without the Qt qsvg plugin: Deckard ffmpeg has no librsvg, so
// rsvg-convert first, then system ffmpeg (distro builds usually link
// librsvg). Shared by thumb and hover decode -- hover used to skip
// this and show the icon on rsvg-only systems.
static QImage decodeSvg(const QString &path, QSize box) {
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
static QImage decodeWebpFast(const QString &path, QSize box) {
    using GetInfoFn = int (*)(const uint8_t *, size_t, int *, int *);
    using DecodeFn = uint8_t *(*)(const uint8_t *, size_t, uint8_t *, int, int);
    static GetInfoFn getInfo = nullptr;
    static DecodeFn decodeBGRA = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        for (const char *lib : {"libwebp.so.7", "libwebp.so"}) {
            void *h = dlopen(lib, RTLD_LAZY);
            if (!h) continue;
            getInfo = reinterpret_cast<GetInfoFn>(dlsym(h, "WebPGetInfo"));
            decodeBGRA = reinterpret_cast<DecodeFn>(
                dlsym(h, "WebPDecodeBGRAInto"));
            if (getInfo && decodeBGRA) break;
            getInfo = nullptr; decodeBGRA = nullptr;
        }
    }
    if (!getInfo) return {};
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
static bool isWebpPath(const QString &path) {
    return path.endsWith(".webp", Qt::CaseInsensitive);
}
static QImage decodeImage(const QString &path, int maxDim) {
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
static QImage decodeImageFit(const QString &path, QSize box) {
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
static int thumbSizeSetting();
static QImage makeImageThumb(const QString &path) {
    return decodeImage(path, thumbSizeSetting());
}
static QByteArray runCapture(const QString &prog, const QStringList &args, int timeoutMs,
                             int maxBytes = 16 * 1024 * 1024);
static QImage makePdfThumb(const QString &path, int width = 168, int page = 1) {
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
static int pdfPageCount(const QString &path) {
    QByteArray out = runCapture("pdfinfo", {path}, 3000, 64 * 1024);
    for (const QByteArray &line : out.split('\n'))
        if (line.startsWith("Pages:"))
            return line.mid(6).trimmed().toInt();
    return 0;
}
static QStringList archiveListing(const QString &path) {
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
static QImage makeArchiveThumb(const QString &path, QSize size = QSize(150, 118)) {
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
static QByteArray runCapture(const QString &prog, const QStringList &args, int timeoutMs,
                             int maxBytes) {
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
static QImage makeVideoPoster(const QString &path) {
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


static bool tesseractAvailable() {
    static int avail = -1;
    if (avail < 0) avail = QStandardPaths::findExecutable("tesseract").isEmpty() ? 0 : 1;
    return avail == 1;
}
static QString ocrImage(const QString &path) {
    if (!tesseractAvailable()) return {};
    QByteArray out = runCapture("tesseract",
        {path, "stdout", "--psm", "11", "-l", "eng"}, 20000);
    return QString::fromUtf8(out).toLower().simplified();
}
static QImage makeAudioThumb(const QString &path, QSize size = QSize(150, 118)) {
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
static QIcon formatIconFor(const QString &path, bool isDir, Kind kind) {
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
static QImage makeSystemIconThumb(const QString &path) {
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
static QImage makeFontThumb(const QString &path, QSize size = QSize(150, 118),
                            bool sample = false) {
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
static bool textPreviewDark() {
    QSettings &st = appSettings();
    QString mode = st.value("textPreviewTheme", "Auto").toString();
    if (mode == "Dark") return true;
    if (mode == "Light") return false;
    QString theme = st.value("theme", "System").toString();
    if (theme == "Dark") return true;
    if (theme == "Light") return false;
    return qApp->palette().color(QPalette::Window).lightness() < 128;
}
static QImage makeTextThumb(const QString &path, QSize size = QSize(150, 118), int firstLine = 0) {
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
static QByteArray toJpeg(const QImage &img);
// Folder mini-grid: 2x2 montage of the first image/video previews inside.
static QImage makeFolderThumb(const QString &path, int cells = 2, QSize size = QSize(150, 118),
                              const std::atomic<quint64> *cancelGen = nullptr, quint64 gen = 0) {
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
        QDirIterator it(path, QDir::Files | QDir::NoDotAndDotDot);
        int scanned = 0, seeded = 0;
        while (it.hasNext() && seeded < 8 && scanned < 2000) {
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
    int cw = size.width() / cells, ch = size.height() / cells;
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
static std::atomic<int> g_thumbSize{-1};
static int thumbSizeSetting() {
    // Read per thumb key/decode: cache, refreshed by settings dialog.
    int v = g_thumbSize.load();
    if (v < 0) {
        v = appSettings().value("thumbSize", 168).toInt();
        g_thumbSize.store(v);
    }
    return v;
}
static bool hasRealAlpha(const QImage &img) {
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
static bool sourceMayHaveAlpha(const QString &path) {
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
static QByteArray toJpeg(const QImage &img) {
    QSettings &st = appSettings();
    QString fmt = st.value("thumbFormat", "WEBP").toString();
    int quality = st.value("thumbQuality", 75).toInt();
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
static int scoreMatchToken(const QString &nameLower, const QString &pathLower,
                           const QString &tok) {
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
static int scoreMatch(const QString &nameLower, const QString &pathLower, const QStringList &tokens) {
    float total = 0;
    for (const QString &tok : tokens) {
        int s = scoreMatchToken(nameLower, pathLower, tok);
        if (s == 0) return 0;
        total += s;
    }
    return total - qMin(int(nameLower.size()), 60); // shorter names win ties
}

// Ctrl+I filter scoring: every token must match, in any order. Tokens may be
// plain words (substring, then fuzzy subsequence), globs (*.mp4), or
// type:video|image|dir, ext:mkv, size:>100mb / size:<2gb.
// Parse/compile once per query, score precomputed metadata per entry.
struct FilterToken {
    enum Type { TypeFilter, Ext, Size, Glob, Plain } type = Plain;
    QString text;
    QRegularExpression re;
    bool greater = false, less = false;
    qint64 want = 0;
};
struct FilterMeta {
    QString nameLower, pathLower, extLower;
};
static QVector<FilterToken> compileFilterTokens(const QStringList &tokens) {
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
static int scoreFilterTokens(const FilterMeta &m, bool isDir, Kind kind, qint64 size,
                             const QVector<FilterToken> &compiled) {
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
static int filterScore(const QString &name, const QString &path, bool isDir,
                       Kind kind, qint64 size, const QStringList &tokens) {
    FilterMeta meta{name.toLower(), path.toLower(), QFileInfo(name).suffix().toLower()};
    return scoreFilterTokens(meta, isDir, kind, size, compileFilterTokens(tokens));
}
struct IndexEntry {
    QString rel; QString nameLower; QString pathLower; bool isDir = false;
    // Captured at index time so search results need no per-hit stat.
    qint64 size = 0, mtime = 0;
    Kind kind = Kind::Other;
    QVector<float> clipEmb; QString ocrText;
};
static float halfToFloat(quint16 h) {
    quint32 sign = quint32(h & 0x8000) << 16;
    quint32 exp = (h >> 10) & 0x1f;
    quint32 frac = h & 0x3ff;
    quint32 bits;
    if (exp == 0) bits = sign; // flush subnormal to zero: embeddings ~0 there
    else if (exp == 31) bits = sign | 0x7f800000 | (frac << 13);
    else bits = sign | ((exp + 112) << 23) | (frac << 13);
    float f; memcpy(&f, &bits, 4); return f;
}
static quint16 floatToHalf(float f) {
    quint32 bits; memcpy(&bits, &f, 4);
    quint32 sign = (bits >> 16) & 0x8000;
    int exp = int((bits >> 23) & 0xff) - 112;
    quint32 frac = bits & 0x7fffff;
    if (exp <= 0) return quint16(sign);
    if (exp >= 31) return quint16(sign | 0x7c00);
    return quint16(sign | (quint32(exp) << 10) | (frac >> 13));
}
static QVector<float> embFromBytesFwd(const QByteArray &b) {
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
static QByteArray embToBytesFwd(const QVector<float> &v) {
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
static QVector<IndexEntry> buildIndex(
    const QString &root, bool showHidden = false,
    std::atomic<int> *progress = nullptr,
    const std::atomic<bool> *cancel = nullptr,
    const std::function<void(QVector<IndexEntry> &&)> &batchSink = {},
    bool wantSemantic = false) {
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
static QVector<IndexEntry> attachSemanticData(QVector<IndexEntry> index,
                                              const QString &root) {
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

// ------------------------------------------------------------- hover preview
class ProgressBar : public QWidget {
    Q_OBJECT
public:
    explicit ProgressBar(QWidget *p = nullptr) : QWidget(p) { setFixedHeight(5); setMouseTracking(true); }
    double frac = 0;
signals:
    void seekTo(double frac);
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(0, 0, 0, 140));
        p.fillRect(0, 0, int(width() * qBound(0.0, frac, 1.0)), height(),
                   QColor(80, 180, 255));
    }
    void mousePressEvent(QMouseEvent *e) override { emit seekTo(qBound(0.0, e->position().x() / width(), 1.0)); }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (e->buttons() & Qt::LeftButton) emit seekTo(qBound(0.0, e->position().x() / width(), 1.0));
    }
};

class AlphaLabel : public QLabel {
public:
    using QLabel::QLabel;
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        // No background fill at all: this is a child overlay, the grid
        // painted beneath in the same backing store shows through the
        // image's alpha. (A top-level translucent window depended on the
        // compositor and showed a filled box when it didn't cooperate.)
        if (!pixmap().isNull())
            p.drawPixmap((width() - pixmap().width()) / 2,
                         (height() - pixmap().height()) / 2, pixmap());
        else if (!text().isEmpty()) {
            p.setPen(Qt::white);
            p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, text());
        }
    }
};
// Index/total badge painted inside a full-box overlay at a fixed
// (6,6): a separate small QLabel child repainted/blitted on its own
// schedule and jittered a few px behind the box on fast moves.
// Painting it in the preview's own paint pass moves it atomically.
class IndexOverlay : public QWidget {
public:
    explicit IndexOverlay(QWidget *p = nullptr) : QWidget(p) {
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAutoFillBackground(false);
    }
    QString text;
    QRect labelRect() const {
        QSize ts = fontMetrics().size(Qt::TextSingleLine, text);
        return QRect(6, 6, ts.width() + 12, ts.height() + 4);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        if (text.isEmpty()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 140));
        p.drawRoundedRect(labelRect(), 4, 4);
        p.setPen(Qt::white);
        p.drawText(labelRect(), Qt::AlignCenter, text);
    }
};
class HoverPreview : public QWidget {
    Q_OBJECT
public:
    explicit HoverPreview(QWidget *p = nullptr) : QWidget(p) {
        setAttribute(Qt::WA_NoSystemBackground, true);
        // The preview must never take mouseover events: the grid underneath
        // keeps receiving moves, so sweeping left/right swaps previews and
        // leaving the item/window simply hides it. Wheel scrub is handled
        // by the view; the progress bar is display-only.
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_ShowWithoutActivating); // never steal focus/activate
        setFocusPolicy(Qt::NoFocus);
        m_image = new AlphaLabel(this);
        m_image->setAutoFillBackground(false);
        setAutoFillBackground(false);
        m_image->setAlignment(Qt::AlignCenter);
        m_image->setAttribute(Qt::WA_NoSystemBackground, true);
        m_bar = new ProgressBar(this);
        connect(m_bar, &ProgressBar::seekTo, this,
                [this](double f) { if (m_mpv) m_mpv->seekFraction(f); });
        m_info = new QLabel(this);
        m_info->setAlignment(Qt::AlignRight | Qt::AlignBottom);
        m_info->setStyleSheet(
            "color:rgba(255,255,255,235);padding:22px 10px 22px 34px;border:none;"
            "background:qlineargradient(x1:0,y1:0,x2:1,y2:0,"
            "stop:0 rgba(0,0,0,0),stop:0.45 rgba(0,0,0,55),"
            "stop:1 rgba(0,0,0,95));");
        m_info->hide();
        m_indexLabel = new IndexOverlay(this);
        m_indexLabel->hide();
        for (QWidget *child : findChildren<QWidget *>())
            child->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_dimTimer.setSingleShot(true);
        connect(&m_dimTimer, &QTimer::timeout, this, [this] {
            m_scrollDim = false;
            applyDim();
        });
        m_videoStartTimer.setSingleShot(true);
        connect(&m_videoStartTimer, &QTimer::timeout, this, [this] {
            // Scroll settled: start the deferred video, or resume
            // the one paused for the scroll. Stale path/closed
            // preview: flags were cleared by show*/closePreview.
            if (!m_isVideo || !isActive()) return;
            if (m_videoDeferred) {
                m_videoDeferred = false;
                startVideoPlayback(m_path);
            } else if (m_scrollPausedVideo) {
                m_scrollPausedVideo = false;
                if (m_mpv) m_mpv->setPaused(false);
            }
        });
        hide();
    }
    // mpv handle + render context are created on first video/audio
    // hover, not per tab at startup. Software rendering unchanged.
    MpvWidget *ensureMpv() {
        if (m_mpv) return m_mpv;
        m_mpv = new MpvWidget(this);
        m_mpv->setAttribute(Qt::WA_TransparentForMouseEvents);
        connect(m_mpv, &MpvWidget::positionChanged, this, [this](double pos, double dur) {
            m_bar->frac = dur > 0 ? pos / dur : 0;
            if (m_bar->isVisible()) m_bar->update();
        });
        connect(m_mpv, &MpvWidget::mediaInfoChanged, this, [this] {
            if (isActive()) updateInfo();
        });
        connect(m_mpv, &MpvWidget::playbackFailed, this, [this] {
            // Decode error must not hide the preview: fall back to poster.
            if (!m_isVideo || (!isVisible() && !m_videoAwaiting)) return;
            beginSwap();
            m_videoAwaiting = false; m_videoPlaceholder = false;
            m_mpv->hide(); m_bar->hide(); m_image->show();
            if (!m_videoThumb.isNull())
                m_image->setPixmap(m_videoThumb.scaled(size(),
                    Qt::KeepAspectRatioByExpanding,
                    Qt::SmoothTransformation));
            else m_image->setText(m_name);
            placeAt(m_anchorCursor);
            show(); raise();
            endSwap();
        });
        connect(m_mpv, &MpvWidget::frameReady, this, [this] {
            // Paint only when ready: a frame arriving before the real
            // dims would show at the poster/guessed aspect, then snap
            // when dims land. Hold the poster (or stay hidden while
            // awaiting dims); videoSizeChanged does the atomic swap.
            if (!m_isVideo || m_vw <= 0 || m_vh <= 0) return;
            if (!isVisible() && !m_videoAwaiting) return;
            beginSwap();
            m_videoAwaiting = false; m_videoPlaceholder = false;
            m_image->hide(); m_mpv->show(); m_bar->show(); m_bar->raise();
            placeAt(m_anchorCursor);
            show(); raise();
            endSwap();
        });
        connect(m_mpv, &MpvWidget::videoSizeChanged, this, [this](int w, int h) {
            m_vw = w; m_vh = h;
            if (w <= 0 || h <= 0 || !m_isVideo) return;
            if (!isVisible() && !m_videoAwaiting) return;
            // One atomic paint at the final aspect: resize, rescale
            // poster or swap in the already-rendered frame, place,
            // show -- no intermediate setup frame in between.
            beginSwap();
            resizeToFit(m_rot % 2 ? h : w, m_rot % 2 ? w : h);
            if (m_mpv->hasFrame()) {
                m_image->hide(); m_mpv->show();
                m_bar->show(); m_bar->raise();
            } else if (!m_videoThumb.isNull()) {
                m_image->show();
                m_image->setPixmap(m_videoThumb.scaled(size(),
                    Qt::KeepAspectRatioByExpanding,
                    Qt::SmoothTransformation));
            } else { m_image->show(); m_image->setText(m_name); }
            m_videoAwaiting = false; m_videoPlaceholder = false;
            placeAt(m_anchorCursor);
            show(); raise();
            endSwap();
        });
        return m_mpv;
    }
    void setAnchor(const QRect &globalRect) { m_anchor = globalRect; }
    // Window bounds: child overlay, grid shows through unpainted alpha.
    // Screen bounds: top-level translucent window, same unpainted alpha
    // backing (WA_TranslucentBackground), sized/placed against the full
    // screen rect instead of the app window.
    void attachTo(QWidget *win) {
        m_host = win;
        setUpdatesEnabled(true); // never inherit a poisoned swap state
        if (!g_previewWindowBounds) {
            if (parentWidget() || !testAttribute(Qt::WA_TranslucentBackground)) {
                hide();
                setParent(nullptr);
                setWindowFlags(Qt::Tool | Qt::FramelessWindowHint |
                               Qt::WindowStaysOnTopHint |
                               Qt::WindowTransparentForInput |
                               Qt::WindowDoesNotAcceptFocus);
                setAttribute(Qt::WA_TranslucentBackground, true);
                setAttribute(Qt::WA_NoSystemBackground, true);
                setAttribute(Qt::WA_TransparentForMouseEvents, true);
                setAttribute(Qt::WA_ShowWithoutActivating, true);
            }
        } else if (win && (parentWidget() != win ||
                           testAttribute(Qt::WA_TranslucentBackground))) {
            hide();
            setWindowOpacity(1.0);
            setParent(win, Qt::Widget); // drop Tool/StaysOnTop flags
            setAttribute(Qt::WA_TranslucentBackground, false);
            setAttribute(Qt::WA_NoSystemBackground, true);
        }
    }
    QRect previewBounds() const { return bounds(); }
    bool alphaBacking() const {
        // Nothing painted behind the image in either mode: child mode
        // relies on no autofill, screen mode on the translucent window.
        return !autoFillBackground() &&
               (parentWidget() || testAttribute(Qt::WA_TranslucentBackground));
    }
protected:
    void paintEvent(QPaintEvent *) override {
        if (m_videoPlaceholder) {
            // Area only while dims/frame load: no guessed-aspect
            // poster, no stale frame. Properties/index paint above.
            QPainter p(this);
            p.fillRect(rect(), QColor(0, 0, 0, 45));
            p.setPen(QPen(QColor(255, 255, 255, 190), 2));
            p.drawRect(rect().adjusted(1, 1, -2, -2));
            p.setPen(QPen(QColor(0, 0, 0, 150), 1));
            p.drawRect(rect().adjusted(3, 3, -4, -4));
            return;
        }
        // Child overlay: paint nothing, grid shows through alpha.
        // Unbound video: opaque black backing -- a screen-sized
        // translucent window forces the compositor to blend the
        // whole screen every frame (R9 choked, video died).
        if (!parentWidget() && m_isVideo) {
            QPainter p(this); p.fillRect(rect(), Qt::black);
        }
    }
public:
    void followCursor(const QPoint &c) {
        if (isVisible() || m_videoAwaiting) placeAt(c);
    }
    // Alpha ~0.85 while scrolling / cursor moving (lingers 0.5s,
    // anti-flicker) and while a file context popup is open.
    // Toggle: tab Show menu.
    bool dimmed() const { return m_dimmed; }
    // Scrolling: poster/placeholder only. Starting mpv for every
    // video passing under the cursor (load+decode+SW render on
    // the GUI thread) hitches the scroll itself; defer the start
    // until 300ms after the last scroll step, and pause an
    // already-playing video for the duration.
    static constexpr int kScrollSettleMs = 300;
    bool scrollingRecently() const {
        return m_lastScrollMs &&
               QDateTime::currentMSecsSinceEpoch() - m_lastScrollMs <
                   kScrollSettleMs;
    }
    bool videoDeferred() const { return m_videoDeferred; }
    void noteScrolling() {
        m_lastScrollMs = QDateTime::currentMSecsSinceEpoch();
        if (m_isVideo && isActive()) {
            if (m_videoDeferred || m_scrollPausedVideo) {
                m_videoStartTimer.start(kScrollSettleMs); // push out
            } else if (!m_isAudio && m_mpv && !m_mpv->paused()) {
                // Playing or still loading: pause, resume on settle.
                // Audio shares m_isVideo machinery; leave it alone.
                m_scrollPausedVideo = true;
                m_mpv->setPaused(true);
                m_videoStartTimer.start(kScrollSettleMs);
            }
        }
        noteDimActivity();
    }
    void noteCursorMoving() { noteDimActivity(); }
    void noteDimActivity() {
        if (!g_previewDim || !isActive()) return;
        m_scrollDim = true;
        applyDim();
        m_dimTimer.start(500); // linger after last move/scroll
    }
    // Explicit intent (arrow step, Alt+wheel scrub) beats the
    // scroll deferral: start/resume now.
    void noteUserStep() {
        m_lastScrollMs = 0;
        if (!m_isVideo || !isActive()) return;
        m_videoStartTimer.stop();
        if (m_videoDeferred) {
            m_videoDeferred = false;
            startVideoPlayback(m_path);
        } else if (m_scrollPausedVideo) {
            m_scrollPausedVideo = false;
            if (m_mpv) m_mpv->setPaused(false);
        }
    }
    void cancelVideoDefer() {
        m_videoStartTimer.stop();
        m_videoDeferred = false;
        m_scrollPausedVideo = false;
    }
    void setMenuDim(bool on) {
        m_menuDim = on;
        applyDim();
    }
    void applyDim() {
        bool want = g_previewDim && (m_scrollDim || m_menuDim);
        if (want == m_dimmed) return;
        m_dimmed = want;
        if (!parentWidget()) { // unbound top-level
            setWindowOpacity(want ? 0.85 : 1.0);
            return;
        }
        if (want) {
            auto *fx = new QGraphicsOpacityEffect(this);
            fx->setOpacity(0.85);
            setGraphicsEffect(fx);
        } else {
            setGraphicsEffect(nullptr); // no offscreen pass at full
            if (parentWidget()) parentWidget()->update(geometry());
            update();
        }
    }
    // Q flip horizontal, W flip vertical, E rotate 90, I invert.
    // Reset on every new preview; never preserved.
    static QString relativeTime(const QDateTime &dt) {
        qint64 secs = dt.secsTo(QDateTime::currentDateTime());
        if (secs < 60) return "just now";
        if (secs < 3600) return QString("%1 minutes ago").arg(secs / 60);
        if (secs < 86400) return QString("%1 hours ago").arg(secs / 3600);
        if (secs < 86400 * 30) return QString("%1 days ago").arg(secs / 86400);
        if (secs < 86400 * 365) return QString("%1 months ago").arg(secs / (86400 * 30));
        double years = secs / (86400.0 * 365);
        return QString("%1 years ago").arg(years, 0, 'f', years < 2 ? 1 : 0);
    }
    void setIndex(int i, int total) {
        if (total <= 0) { m_indexLabel->text.clear(); m_indexLabel->hide(); return; }
        QString t = QString("%1/%2").arg(i).arg(total);
        if (m_indexLabel->text == t && m_indexLabel->isVisible()) return;
        // Shorter text (10/10 -> 1/10): repaint old+new rect or the
        // wider badge's tail stays in the backing store as a ghost.
        QRect oldRect = m_indexLabel->labelRect();
        m_indexLabel->text = t;
        m_indexLabel->setGeometry(rect());
        m_indexLabel->show(); m_indexLabel->raise();
        // No immediate repaint: callers set the index right before
        // show*(), whose endSwap paints badge+content in one frame.
        // Repainting here put the new index over the previous file
        // for a frame while arrow-cycling. Dirty old+new so the
        // wider badge's tail cannot ghost in that paint either.
        QRect dirty = oldRect.united(m_indexLabel->labelRect());
        update(dirty);
        if (m_image) m_image->update(dirty);
        m_indexLabel->update(dirty);
    }
    QString indexText() const { return m_indexLabel->text; }
    QRect indexRect() const { return m_indexLabel->labelRect(); }
    void setClipEmb(const QVector<float> &e) { m_clipEmb = e; }
    void setFaceEmbs(const QVector<QVector<float>> &f) { m_faceEmbs = f; }
    static QStringList zeroShotLabels(const QVector<float> &emb) {
        static const char *kLabels[] = {
            "person", "face", "dog", "cat", "animal", "bird", "car", "vehicle",
            "building", "house", "city", "street", "beach", "ocean", "forest",
            "mountain", "sky", "sunset", "food", "drink", "flower", "plant",
            "tree", "snow", "night", "indoor", "room", "screenshot", "text",
            "drawing", "cartoon", "landscape", "portrait", "group of people",
            "water", "fire", "weapon", "boat", "airplane", "train"};
        // Precomputed in background at startup; never compute on UI thread.
        QVector<QVector<float>> labelEmbs;
        { QMutexLocker l(&g_labelMutex); labelEmbs = g_labelEmbs; }
        if (labelEmbs.isEmpty() || labelEmbs[0].isEmpty()) return {};
        QVector<QPair<float, QString>> scored;
        for (int i = 0; i < labelEmbs.size(); ++i)
            if (!labelEmbs[i].isEmpty())
                scored.push_back({Embed::cosine(emb, labelEmbs[i]), kLabels[i]});
        std::sort(scored.begin(), scored.end(),
                  [](const auto &a, const auto &b) { return a.first > b.first; });
        QStringList out;
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG") && !scored.isEmpty())
            qWarning() << "[labels] top" << scored[0].second << scored[0].first;
        if (scored.isEmpty()) return out;
        if (scored[0].first < 0.08f) {
            out << QString("? %1 %2%").arg(scored[0].second)
                       .arg(int(scored[0].first * 100));
            return out;
        }
        for (int i = 0; i < qMin(3, int(scored.size())); ++i) {
            if (scored[i].first < scored[0].first - 0.05f) break;
            out << QString("%1 %2%").arg(scored[i].second)
                       .arg(int(scored[i].first * 100));
        }
        return out;
    }
    void toggleInfo() {
        g_previewInfo = !g_previewInfo;
        appSettings().setValue("previewInfo", g_previewInfo);
        updateInfo();
    }
    void updateInfo() {
        if (!m_info) return;
        // Properties toggle is absolute: off = never, any type.
        if (!g_previewInfo || m_path.isEmpty()) { m_info->hide(); m_infoKey.clear(); return; }
        QString key = m_path + "|" + QString::number(width()) + "x" +
            QString::number(height()) + "|" + QString::number(m_vw) + "x" +
            QString::number(m_vh) + "|" + QString::number(m_basePixmap.width()) +
            "|" + QString::number(m_clipEmb.size()) + "|" +
            QString::number(m_faceEmbs.size()) + "|" +
            QString::number(m_mpv ? int(m_mpv->duration()) : 0) +
            "|" + (m_mpv ? m_mpv->mediaInfo() : QString());
        if (key == m_infoKey && m_info->isVisible()) { positionInfo(); return; }
        m_infoKey = key;
        QFileInfo fi(m_path);
        QStringList lines;
        lines << fi.fileName();
        if (!fi.isDir()) lines << humanSize(fi.size());
        Kind k = kindOf(fi.fileName(), fi.isDir());
        bool visual = k == Kind::Image || k == Kind::Video;
        if (visual && m_vw > 0 && m_vh > 0) lines << QString("%1×%2").arg(m_vw).arg(m_vh);
        else if (visual && !m_basePixmap.isNull())
            lines << QString("%1×%2").arg(m_basePixmap.width()).arg(m_basePixmap.height());
        if (m_isVideo && m_mpv && m_mpv->duration() > 0) {
            int t = int(m_mpv->duration());
            lines << QString("%1:%2:%3").arg(t / 3600).arg((t / 60) % 60, 2, 10, QChar('0'))
                         .arg(t % 60, 2, 10, QChar('0'));
        }
        if (m_isVideo && m_mpv && !m_mpv->mediaInfo().isEmpty())
            lines << m_mpv->mediaInfo();
        if (visual) {
            QStringList labels = m_clipEmb.isEmpty()
                ? QStringList() : zeroShotLabels(m_clipEmb);
            lines << "🏷 " + (labels.isEmpty() ? QString("(none)") : labels.join(", "));
            if (!m_faceEmbs.isEmpty()) {
                QStringList names;
                for (const auto &f : m_faceEmbs) {
                    QString n = faceNameFor(f); // viewing must not create people
                    if (n.isEmpty()) n = "unnamed";
                    if (!names.contains(n)) names << n;
                }
                lines << "👤 " + names.join(", ");
            }
            lines << QString("clip dim %1 · norm %2")
                         .arg(m_clipEmb.size())
                         .arg(m_clipEmb.isEmpty() ? 0.0
                              : Embed::cosine(m_clipEmb, m_clipEmb), 0, 'f', 3);
        }
        lines << relativeTime(fi.lastModified()) + "  (" +
                     fi.lastModified().toString("yyyy-MM-dd") + ")";
        lines << fi.absolutePath();
        m_info->setText(lines.join("\n"));
        m_info->adjustSize();
        positionInfo();
        m_info->show();
        m_info->raise();
    }
    void resizeEvent(QResizeEvent *) override {
        // Synchronous child geometry: layout activation would lag a frame.
        if (m_image) m_image->setGeometry(0, 0, width(), height());
        if (m_mpv) m_mpv->setGeometry(0, 0, width(), height());
        if (m_bar) { m_bar->setGeometry(0, height() - 5, width(), 5); m_bar->raise(); }
        if (m_indexLabel) {
            m_indexLabel->setGeometry(0, 0, width(), height());
            if (m_indexLabel->isVisible()) m_indexLabel->raise();
        }
        positionInfo();
    }
    // One-frame swap: all mutations with updates off, single repaint.
    void beginSwap() { setUpdatesEnabled(false); }
    // Alpha child overlay: nothing is painted behind the image; the
    // grid beneath in the same backing store shows through. Moving
    // the visible box blits that composite (see placeAt).
    bool alphaContent() const {
        return parentWidget() && m_image && m_image->isVisible() &&
               !m_image->pixmap().isNull() &&
               m_image->pixmap().hasAlphaChannel();
    }
    void endSwap() {
        setUpdatesEnabled(true);
        if ((alphaContent() || (m_videoPlaceholder && parentWidget())) && isVisible()) {
            // Dirty the stack, not just us: grid first, then image.
            parentWidget()->update(geometry());
            update();
        } else
            repaint();
    }
    void positionInfo() {
        if (!m_info) return;
        QSize s = m_info->sizeHint();
        m_info->setGeometry(width() - s.width(), height() - s.height(),
                            s.width(), s.height());
    }
    void resetTransform() {
        m_flipH = m_flipV = m_invert = false; m_rot = 0;
        if (m_mpv) m_mpv->setTransform(false, false, 0, false);
    }
    void transformPreview(int key) {
        if (key == Qt::Key_Q) m_flipH = !m_flipH;
        else if (key == Qt::Key_W) m_flipV = !m_flipV;
        else if (key == Qt::Key_E) m_rot = (m_rot + 1) % 4;
        else if (key == Qt::Key_I) m_invert = !m_invert;
        else return;
        if (m_isVideo && m_mpv && m_mpv->isVisible()) {
            m_mpv->setTransform(m_flipH, m_flipV, m_rot, m_invert);
            if (key == Qt::Key_E && m_vw > 0)
                resizeToFit(m_rot % 2 ? m_vh : m_vw, m_rot % 2 ? m_vw : m_vh);
        } else if (!m_basePixmap.isNull()) {
            applyImageTransform();
        }
    }
    void applyImageTransform() {
        QImage img = m_basePixmap.toImage();
        if (m_invert) img.invertPixels();
        QPixmap pm = QPixmap::fromImage(img);
        QTransform t;
        t.rotate(m_rot * 90);
        t.scale(m_flipH ? -1 : 1, m_flipV ? -1 : 1);
        pm = pm.transformed(t, Qt::SmoothTransformation);
        QSize cap = capSize();
        pm = pm.scaled(fitSize(pm.size(), cap), Qt::IgnoreAspectRatio,
                       Qt::SmoothTransformation);
        m_image->setPixmap(pm);
        setFixedSize(pm.size());
        placeAt(m_anchorCursor);
    }
    // Bounds the preview is sized/placed within: the Photon window
    // (default), or the full screen under the cursor when unbound.
    QRect bounds() const {
        if (!g_previewWindowBounds) {
            QPoint at = m_anchorCursor.isNull() ? QCursor::pos()
                                                : m_anchorCursor;
            QScreen *scr = QGuiApplication::screenAt(at);
            if (!scr && m_host) scr = m_host->screen();
            if (!scr) scr = QGuiApplication::primaryScreen();
            return scr->geometry(); // total screen, not available area
        }
        if (m_anchor.isValid() && m_anchor.width() > 100) return m_anchor;
        if (m_host)
            return QRect(m_host->mapToGlobal(QPoint(0, 0)), m_host->size());
        return QGuiApplication::primaryScreen()->availableGeometry();
    }
    QSize capSize(int barH = 0) const {
        QRect b = bounds();
        double f = g_previewFill ? 0.98 : 0.88;
        return QSize(int(b.width() * f), int(b.height() * f) - barH);
    }
    QSize fitSize(QSize natural, QSize cap) const {
        if (natural.isEmpty()) return cap;
        QSize s = natural.scaled(cap, Qt::KeepAspectRatio);
        if (!g_previewFill && s.width() > natural.width()) s = natural;
        return s;
    }
    void showImage(const QString &path, const QPixmap &placeholder, const QPoint &cursor) {
        // Same animated file already playing: just follow cursor,
        // never restart animation on resize/place/re-hover.
        if (m_movie && m_path == path && isVisible()) { placeAt(cursor); return; }
        cancelVideoDefer();
        stopMovie();
        // Every show invalidates in-flight decodes, cached or not:
        // a stale watcher for this same path (close/re-hover, bounds
        // toggle) returns null by design and must not icon-ify the
        // current preview.
        const quint64 gen = ++m_previewGen;
        // Clear old before setup (same as video): resizing the
        // visible box presented the previous image one tick at the
        // new aspect before the repaint landed.
        if (isVisible() && m_path != path) {
            QRect oldGeo = geometry();
            hide();
            if (parentWidget()) parentWidget()->update(oldGeo);
        }
        setUpdatesEnabled(false);
        m_genMode = -1; m_isVideo = false; m_isAudio = false; m_path = path; m_name = QFileInfo(path).fileName();
        m_videoAwaiting = false; m_videoPlaceholder = false;
        resetTransform(); m_basePixmap = QPixmap();
        if (m_mpv) { m_mpv->stop(); m_mpv->hide(); } m_bar->hide(); m_image->show();
        QSize cap = capSize();
        m_image->setPixmap(QPixmap());
        m_image->setText(QString());
        // Geometry decided once, from the natural size (header only):
        // placeholder thumb aspect/size differs from the decoded image
        // (cropped/even-rounded/small), and recomputing fit on decode
        // finish shifted/re-centred the preview. Final decode is scaled
        // into this exact target, so nothing moves.
        QSize target, natSize;
        {
            QImageReader reader(path);
            reader.setAutoTransform(true);
            if (reader.size().isValid()) {
                // size() is pre-transform: EXIF-rotated photos report
                // landscape while decoding portrait. Swap for 90/270.
                QSize nat = reader.size();
                if (reader.transformation() >= QImageIOHandler::TransformationRotate90)
                    nat.transpose();
                natSize = nat;
                target = fitSize(nat, cap);
            }
        }
        if (target.isEmpty() && !placeholder.isNull())
            target = fitSize(placeholder.size(), cap);
        if (!target.isEmpty()) setFixedSize(target); // never inherit prev size
        {   // Animated (gif/webp): geometry settled above before first
            // paint; movie scaled once to target, started once.
            QImageReader ar(path);
            static QSet<QString> movieFailed;
            if (!movieFailed.contains(path) &&
                ar.supportsAnimation() && ar.imageCount() != 1 && !target.isEmpty()) {
                m_movie = new QMovie(path, QByteArray(), this);
                if (m_movie->isValid()) {
                    m_movie->setScaledSize(target);
                    // CacheAll at near-window size is unbounded RAM:
                    // 200 frames at 1600x900 is >1 GB. Only cache
                    // when the whole animation fits a 96 MB budget;
                    // bigger ones decode per loop, still play.
                    qint64 frameBytes = qint64(target.width()) * target.height() * 4;
                    int frames = ar.imageCount();
                    m_movie->setCacheMode(frames > 1 && frames * frameBytes <= 96 * 1024 * 1024
                                              ? QMovie::CacheAll : QMovie::CacheNone);
                    m_image->setMovie(m_movie);
                    placeAt(cursor);
                    show(); raise();
                    endSwap();
                    m_movie->start();
                    // Valid-but-frameless movie (odd gif variants)
                    // left a blank preview forever: fall back to a
                    // static decode if no frame lands promptly.
                    QTimer::singleShot(600, this, [this, path, placeholder, cursor, gen] {
                        if (gen != m_previewGen || !m_movie || m_path != path) return;
                        if (!m_movie->currentPixmap().isNull()) return;
                        movieFailed.insert(path);
                        stopMovie();
                        m_path.clear(); // bypass same-file early return
                        showImage(path, placeholder, cursor);
                    });
                    return;
                }
                delete m_movie; m_movie = nullptr;
            }
        }
        bool cached = m_hoverCache.contains(path);
        // Cache is exact-size now but keyed by path only: after a
        // bounds/fill toggle or window grow, a smaller cached decode
        // would upscale-blur forever. Show it as placeholder, then
        // re-decode at the new target (unless source is that small).
        bool cachedOk = cached && (target.isEmpty() ||
            (m_hoverCache[path].width() >= target.width() - 2 &&
             m_hoverCache[path].height() >= target.height() - 2) ||
            (!natSize.isEmpty() &&
             natSize.width() <= m_hoverCache[path].width() + 2 &&
             natSize.height() <= m_hoverCache[path].height() + 2));
        if (cached) {
            m_cacheOrder.removeAll(path); m_cacheOrder.append(path);
            m_basePixmap = m_hoverCache[path];
            QPixmap pm = (!target.isEmpty() && m_basePixmap.size() == target)
                ? m_basePixmap // exact-size hit: zero GUI rescale
                : m_basePixmap.scaled(
                      target.isEmpty() ? fitSize(m_basePixmap.size(), cap) : target,
                      Qt::KeepAspectRatio, Qt::SmoothTransformation);
            m_image->setPixmap(pm);
            if (target.isEmpty() || qAbs(pm.width()-target.width()) > 2 ||
                qAbs(pm.height()-target.height()) > 2) setFixedSize(pm.size());
        } else if (!placeholder.isNull() && !target.isEmpty())
            m_image->setPixmap(placeholder.scaled(target,
                Qt::KeepAspectRatio, Qt::FastTransformation)); // brief, unwarped
        placeAt(cursor);
        show(); raise();
        endSwap();
        if (cachedOk) return;
        // Decode full image scaled to fit, off the UI thread, on a
        // dedicated 2-thread preview pool; stale hovers drop out before
        // decoding instead of queueing full decodes on the global pool.
        QString p = path;
        auto *watcher = new QFutureWatcher<QImage>(this);
        connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, p, cursor, cap, target, gen] {
            QImage img = watcher->result();
            watcher->deleteLater();
            if (m_previewGen.load() != gen) return; // stale decode
            if (m_path != p || m_isVideo || !isVisible()) return;
            if (img.isNull()) { // uncached/undecodable: icon, not blank wedge
                showIcon(p, m_anchorCursor);
                return;
            }
            m_basePixmap = QPixmap::fromImage(img);
            cacheInsert(p, m_basePixmap);
            QPixmap pm = (!target.isEmpty() && img.size() == target)
                ? m_basePixmap
                : m_basePixmap.scaled(
                      target.isEmpty() ? fitSize(img.size(), cap) : target,
                      Qt::KeepAspectRatio, Qt::SmoothTransformation);
            beginSwap();
            m_image->setPixmap(pm);
            if (target.isEmpty() || qAbs(pm.width()-target.width()) > 2 ||
                qAbs(pm.height()-target.height()) > 2) setFixedSize(pm.size());
            placeAt(m_anchorCursor); // mouse may have followed since show
            endSwap();
        });
        QSize box = target.isEmpty() ? cap : target;
        watcher->setFuture(QtConcurrent::run(previewPool(), [this, gen, p, box] {
            if (m_previewGen.load() != gen) return QImage();
            return decodeImageFit(p, box);
        }));
    }
    void cacheInsert(const QString &path, const QPixmap &pm) {
        m_cacheOrder.removeAll(path); m_cacheOrder.append(path);
        m_hoverCache[path] = pm;
        // Byte cap, not count: 24 full-window pixmaps is ~200 MB at
        // 1080p (the Dec 21 RAM cap was 6). 96 MB keeps current +-2
        // neighbours plus a few back-steps at any window size.
        auto bytes = [this] {
            qint64 b = 0;
            for (const QPixmap &q : m_hoverCache)
                b += qint64(q.width()) * q.height() * 4;
            return b;
        };
        while (m_hoverCache.size() > 5 && bytes() > 96LL * 1024 * 1024 &&
               !m_cacheOrder.isEmpty())
            m_hoverCache.remove(m_cacheOrder.takeFirst());
    }
    // One batch per hover/step: only the latest batch's neighbours are
    // wanted. Queued tasks from older batches drop out before decoding
    // (sweeping the grid otherwise queues a full-window decode for
    // every cell crossed, on top of thumbs/indexing/video).
    void prefetchImages(const QStringList &paths) {
        const quint64 gen = ++m_prefetchGen;
        QSize cap = capSize();
        for (const QString &path : paths) {
            if (path.isEmpty() || m_hoverCache.contains(path) ||
                m_prefetching.value(path, 0) == gen) continue;
            m_prefetching[path] = gen;
            QSize box = cap; // exact hover target, so hit needs no rescale
            { QImageReader hr(path); hr.setAutoTransform(true);
              if (hr.size().isValid()) { QSize nat = hr.size();
                  if (hr.transformation() >= QImageIOHandler::TransformationRotate90)
                      nat.transpose();
                  box = fitSize(nat, cap); } }
            auto *watcher = new QFutureWatcher<QImage>(this);
            connect(watcher, &QFutureWatcher<QImage>::finished,
                    this, [this, watcher, path, gen] {
                QImage img = watcher->result(); watcher->deleteLater();
                if (m_prefetching.value(path, 0) == gen)
                    m_prefetching.remove(path);
                if (!img.isNull()) cacheInsert(path, QPixmap::fromImage(img));
            });
            watcher->setFuture(QtConcurrent::run(prefetchPool(),
                [this, gen, path, box] {
                    if (m_prefetchGen.load() != gen) return QImage();
                    return decodeImageFit(path, box);
                }));
        }
    }
    // Unknown/non-previewable: large system icon + properties, no fake
    // image. No icon resolvable = no preview at all.
    void showIcon(const QString &path, const QPoint &cursor) {
        QPixmap pm = formatIconFor(path, false, Kind::Other).pixmap(256, 256);
        if (pm.isNull()) { closePreview(); return; }
        cancelVideoDefer();
        stopMovie();
        ++m_previewGen; // drop any in-flight render for previous file
        beginSwap();
        m_genMode = 4;
        m_isVideo = false; m_isAudio = false; m_path = path; m_name = QFileInfo(path).fileName();
        m_videoAwaiting = false; m_videoPlaceholder = false;
        resetTransform(); m_basePixmap = QPixmap();
        if (m_mpv) { m_mpv->stop(); m_mpv->hide(); } m_bar->hide(); m_image->show();
        QSize cap = capSize();
        // Tight box around the icon: a fixed 440x340 transparent
        // box read as a black card (properties gradient + stale
        // backing) around a small icon. Properties overlay needs
        // room, so widen only when it is on.
        QSize is = pm.size().scaled(qMin(256, pm.width()),
                                     qMin(256, pm.height()),
                                     Qt::KeepAspectRatio);
        QSize box(qMin(cap.width(),
                       qMax(is.width() + 32, g_previewInfo ? 340 : 0)),
                  qMin(cap.height(),
                       qMax(is.height() + 32, g_previewInfo ? 210 : 0)));
        QImage canvas(box, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        QPainter cp(&canvas);
        cp.setRenderHint(QPainter::SmoothPixmapTransform);
        cp.drawPixmap(QPoint((box.width() - is.width()) / 2,
                             (box.height() - is.height()) / 2),
                      pm.scaled(is, Qt::KeepAspectRatio,
                                Qt::SmoothTransformation));
        m_image->setText(QString());
        m_image->setPixmap(QPixmap::fromImage(canvas));
        setFixedSize(box);
        placeAt(cursor);
        show(); raise();
        endSwap();
    }
    void showGenerated(const QString &path, const QPoint &cursor, int mode,
                       const QPixmap &thumb = QPixmap(), bool keepPage = false) {
        bool sameFile = path == m_path;
        if (!keepPage || !sameFile) { m_pdfPage = 1; m_textLine = 0; }
        m_genMode = mode;
        cancelVideoDefer();
        stopMovie();
        beginSwap();
        m_isVideo = false; m_isAudio = false; m_path = path; m_name = QFileInfo(path).fileName();
        m_videoAwaiting = false; m_videoPlaceholder = false;
        resetTransform(); m_basePixmap = QPixmap();
        if (m_mpv) { m_mpv->stop(); m_mpv->hide(); } m_bar->hide(); m_image->show();
        QSize cap = capSize();
        if (!g_previewFill) cap.setWidth(qMin(760, cap.width()));
        // Placeholder: entry thumb (PDF page/text/archive) scaled to the
        // expected final box, so first frame already has content+size;
        // no thumb + already visible: hold previous frame until ready.
        // Either way no blank half-cap box snapping to final size.
        QSize expect = mode == 5 ? QSize(qMin(cap.width(), 920), qMin(cap.height(), 620))
                     : mode == 4 ? QSize(360, 240)
                     : mode == 2 ? QSize(qMin(cap.width(), 900),
                                         qMin(cap.height(), qMin(cap.width(), 900) * 11 / 8))
                     : QSize(cap.width() / 2, cap.height() / 2);
        if (!thumb.isNull()) {
            QSize t = fitSize(thumb.size(), expect);
            // PDF thumb aspect is the page aspect: size box from it.
            if (mode == 2) expect = t;
            m_image->setPixmap(thumb.scaled(expect, Qt::IgnoreAspectRatio,
                                            Qt::SmoothTransformation));
            m_image->setText(QString());
            setFixedSize(expect);
            placeAt(cursor);
        } else if (!sameFile || !isVisible() || m_image->pixmap().isNull()) {
            // Never show the previous file while this one renders.
            m_image->setPixmap(QPixmap());
            m_image->setText(QString());
            setFixedSize(expect);
            placeAt(cursor);
        } else {
            placeAt(cursor); // same file, alt-wheel: hold frame
        }
        show(); raise();
        endSwap();
        const quint64 gen = ++m_previewGen;
        QString p = path;
        auto *watcher = new QFutureWatcher<QImage>(this);
        bool hadThumb = !thumb.isNull();
        int pg = m_pdfPage, tl = m_textLine;
        connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, p, cursor, cap, hadThumb, gen, mode, pg, tl, keepPage] {
            QImage img = watcher->result();
            watcher->deleteLater();
            if (m_previewGen.load() != gen) return; // stale alt-wheel render
            if (m_path != p || m_isVideo || !isVisible()) return;
            if (img.isNull() && keepPage && ((mode == 2 && pg > 1) || (mode == 0 && tl > 0))) {
                // Alt-wheeled past the end: step back and re-show
                // instead of blank "(no preview)" needing equal
                // notches back. Terminates at page 1 / line 0.
                if (mode == 2) m_pdfPage = pg - 1; else m_textLine = qMax(0, tl - 3);
                showGenerated(p, m_anchorCursor, mode, QPixmap(), true);
                return;
            }
            beginSwap();
            if (img.isNull() && mode == 5) { showIcon(p, m_anchorCursor); return; }
            if (img.isNull()) {
                // Render failed: keep this file's placeholder + info.
                // A held previous frame is NOT a placeholder -- keeping
                // it would show the wrong file under the new name/index.
                if (!hadThumb || m_image->pixmap().isNull()) {
                    m_image->setText(m_name + "\n(no preview)");
                    setFixedSize(320, 120);
                    placeAt(m_anchorCursor);
                }
                endSwap();
                return;
            }
            // Tall-page PDFs render width-bounded but height-unbounded
            // (200x5000pt at 900 wide = 900x22500): cap to the window.
            if (img.width() > cap.width() || img.height() > cap.height())
                img = img.scaled(cap, Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation);
            m_basePixmap = QPixmap::fromImage(img);
            m_image->setText(QString());
            m_image->setPixmap(m_basePixmap);
            setFixedSize(img.size());
            placeAt(m_anchorCursor);
            endSwap();
        });
        watcher->setFuture(QtConcurrent::run(previewPool(), [this, gen, p, cap, mode, pg, tl] {
            if (m_previewGen.load() != gen) return QImage();
            return mode == 1 ? makeFolderThumb(p, 4, QSize(qMin(cap.width(), cap.height()) / 2, qMin(cap.width(), cap.height()) / 2),
                                               &m_previewGen, gen)
                 : mode == 2 ? makePdfThumb(p, qMin(cap.width(), 900), pg)
                 : mode == 3 ? makeArchiveThumb(p, QSize(cap.width() / 2, cap.height() / 2))
                 : mode == 5 ? makeFontThumb(p, QSize(qMin(cap.width(), 920), qMin(cap.height(), 620)), true)
                 : mode == 4 ? QImage() // unknown: showIcon, never fake
                             : makeTextThumb(p, QSize(cap.width(), cap.height()), tl);
        }));
    }
    void showAudio(const QString &path, const QPixmap &thumb, const QPoint &cursor) {
        cancelVideoDefer();
        setUpdatesEnabled(false);
        stopMovie(); m_genMode = -1; m_isVideo = true; m_isAudio = true; // scrub/pause/progress machinery applies
        m_videoAwaiting = false; m_videoPlaceholder = false;
        m_path = path; m_name = QFileInfo(path).fileName();
        m_image->show(); ensureMpv()->hide();
        m_bar->frac = 0;
        if (!thumb.isNull())
            m_image->setPixmap(thumb.scaled(600, 300, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        else { m_image->setPixmap(QPixmap()); m_image->setText("♪ " + m_name); }
        int aw = qMin(600, capSize().width());
        setFixedSize(aw, aw / 2);
        m_bar->show();
        placeAt(cursor);
        show(); raise();
        endSwap();
        ensureMpv()->setMuted(!g_soundEnabled);
        m_mpv->playFile(path);
    }
    void showVideo(const QString &path, const QPoint &cursor,
                   const QPixmap &thumb = QPixmap()) {
        // Re-hover/dwell re-fire on the same video: never restart
        // the load (awaiting-dims is hidden, so mouse wiggle would
        // otherwise reload it every dwell tick).
        if (m_isVideo && m_path == path && isActive()) {
            placeAt(cursor); return;
        }
        cancelVideoDefer();
        ++m_previewGen; // stale hw probe/decode for previous file dies
        QRect oldGeo = geometry();
        beginSwap();
        stopMovie(); m_genMode = -1; m_isVideo = true; m_isAudio = false; m_path = path; m_name = QFileInfo(path).fileName();
        m_videoThumb = thumb;
        m_vw = m_vh = 0; // never carry previous video's dims (cycle)
        resetTransform();
        // Poster until first frame: mpv still holds the previous
        // file's frame until playFile clears it, and repainting
        // before that showed the old movie at the new size.
        ensureMpv()->clearFrame(); m_mpv->hide();
        m_image->show(); m_bar->show(); m_bar->raise();
        m_bar->frac = 0;
        // Real dims if learned/probed before, else poster aspect:
        // arrow-cycling must land on the same geometry as hover.
        // (Thumb alone can be cell-cropped, leaving black side bars
        // until/unless mpv re-emits a dimension pair.)
        QSize known0 = MpvWidget::knownDims(path);
        if (!known0.isEmpty()) { m_vw = known0.width(); m_vh = known0.height();
                                 resizeToFit(m_vw, m_vh); }
        else if (!thumb.isNull()) resizeToFit(thumb.width(), thumb.height());
        else resizeToFit(854, 480);
        if (!thumb.isNull())
            m_image->setPixmap(thumb.scaled(size(),
                Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        else { m_image->setPixmap(QPixmap()); m_image->setText(m_name); }
        placeAt(cursor);
        // Dims unknown: poster aspect is a guess (cell-cropped thumb
        // or 854x480), and showing it then snapping to the real
        // aspect is the arrow-cycle flicker. Stay hidden -- previous
        // frame cleared right now -- until videoSizeChanged paints
        // once at the final geometry. Known dims show immediately.
        m_videoAwaiting = known0.isEmpty();
        m_videoPlaceholder = m_videoAwaiting;
        if (m_videoAwaiting) {
            // Show the area + properties now; frame/poster swaps
            // in atomically at final aspect when ready. Previous
            // frame already cleared above; dirty its old rect so
            // a smaller placeholder cannot leave a ghost tail.
            m_image->hide();
            m_image->setPixmap(QPixmap()); m_image->setText(QString());
            if (parentWidget()) parentWidget()->update(oldGeo);
            show(); raise();
            if (m_indexLabel && m_indexLabel->isVisible()) m_indexLabel->raise();
            updateInfo();
            if (m_info && m_info->isVisible()) m_info->raise();
            endSwap();
        } else {
            show(); raise();
            endSwap();
        }
        if (scrollingRecently()) {
            // Poster/placeholder only until scroll settles; stop
            // the previous file too, or it keeps decoding hidden.
            m_videoDeferred = true;
            m_mpv->stop();
            qint64 wait = kScrollSettleMs -
                (QDateTime::currentMSecsSinceEpoch() - m_lastScrollMs);
            m_videoStartTimer.start(int(qMax<qint64>(wait, 1)));
            return;
        }
        startVideoPlayback(path);
    }
    void startVideoPlayback(const QString &path) {
        ensureMpv()->setMuted(!g_soundEnabled);
        QSize known = MpvWidget::knownDims(path);
        bool hwOn = appSettings().value("hwdec", false).toBool();
        if (hwOn && known.isEmpty()) {
            // Probe (Deckard ffprobe ~10ms) so tall video never starts
            // VAAPI: hwdec only inside 2048x1152, else software.
            const quint64 gen = ++m_previewGen;
            auto *w = new QFutureWatcher<QSize>(this);
            connect(w, &QFutureWatcher<QSize>::finished, this,
                    [this, w, path, gen] {
                QSize d = w->result(); w->deleteLater();
                if (m_previewGen.load() != gen || m_path != path ||
                    !m_isVideo || (!isVisible() && !m_videoAwaiting)) return;
                if (!d.isEmpty()) {
                    MpvWidget::rememberDims(path, d);
                    if (m_videoAwaiting) { // exact geometry, one paint
                        m_vw = d.width(); m_vh = d.height();
                        beginSwap();
                        resizeToFit(m_vw, m_vh);
                        if (!m_videoThumb.isNull())
                            m_image->setPixmap(m_videoThumb.scaled(size(),
                                Qt::KeepAspectRatioByExpanding,
                                Qt::SmoothTransformation));
                        m_videoAwaiting = false; m_videoPlaceholder = false;
                        m_image->show();
                        placeAt(m_anchorCursor);
                        show(); raise();
                        endSwap();
                    }
                }
                m_mpv->playFile(path, d);
            });
            w->setFuture(QtConcurrent::run(previewPool(), [path] {
                QProcess proc;
                proc.start(ffmpegHelper("ffprobe"),
                    {"-v", "error", "-select_streams", "v:0",
                     "-show_entries", "stream=width,height",
                     "-of", "csv=p=0", path});
                if (!proc.waitForFinished(3000)) { proc.kill(); return QSize(); }
                QStringList parts = QString::fromUtf8(proc.readAllStandardOutput())
                                        .trimmed().split(',');
                if (parts.size() != 2) return QSize();
                return QSize(parts[0].toInt(), parts[1].toInt());
            }));
        } else m_mpv->playFile(path, known);
    }
    bool hasContent() const {
        return !m_image->pixmap().isNull() || !m_image->text().isEmpty();
    }
    void closePreview() {
        cancelVideoDefer();
        stopMovie(); ++m_previewGen;
        if (m_mpv) { m_mpv->stop(); m_mpv->hide(); }
        setUpdatesEnabled(true);
        QRect oldGeo = geometry();
        bool wasVisible = isVisible();
        hide(); m_path.clear(); m_isVideo = false; m_genMode = -1;
        m_videoAwaiting = false; m_videoPlaceholder = false;
        m_dimTimer.stop(); m_scrollDim = false; m_menuDim = false;
        applyDim();
        // Previous frame absolutely cleared now, not next paint:
        // child overlay + WA_NoSystemBackground can leave the old
        // composite in the backing store until the grid repaints.
        if (wasVisible && parentWidget()) parentWidget()->repaint(oldGeo);
        m_image->show();
        m_image->setPixmap(QPixmap()); m_image->setText(QString());
        m_basePixmap = QPixmap(); m_videoThumb = QPixmap();
        m_bar->hide(); m_indexLabel->text.clear(); m_indexLabel->hide(); m_info->hide(); m_infoKey.clear();
        emit closed();
    }
protected:
    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        makeInputTransparent();
    }
    // Zero input blocking: on X11, give the window an empty input shape so
    // the pointer never sees it at all (WA_TransparentForMouseEvents alone
    // still generates leave events on the window underneath when the
    // preview appears over the cursor). Wayland uses the Qt attribute.
    void makeInputTransparent() {
        if (QGuiApplication::platformName() != "xcb") return;
        using ShapeFn = int (*)(void *, unsigned long, int, int, int, void *, int, int, int);
        using FlushFn = int (*)(void *);
        static ShapeFn shape = nullptr;
        static FlushFn flush = nullptr;
        static void *display = nullptr;
        if (!shape) {
            QLibrary xext("libXext.so.6");
            QLibrary x11("libX11.so.6");
            shape = reinterpret_cast<ShapeFn>(xext.resolve("XShapeCombineRectangles"));
            flush = reinterpret_cast<FlushFn>(x11.resolve("XFlush"));
            if (auto *native = qApp->nativeInterface<QNativeInterface::QX11Application>())
                display = native->display();
        }
        if (shape && display) {
            // ShapeInput=2, ShapeSet=0, no rectangles = empty input region
            shape(display, winId(), 2, 0, 0, nullptr, 0, 0, 0);
            if (flush) flush(display);
        }
    }
public:
    bool isVideo() const { return m_isVideo; }
    // Up (placeholder while loading): input still targets it.
    bool isActive() const { return isVisible() || m_videoAwaiting; }
    bool placeholderShown() const { return m_videoPlaceholder && isVisible(); }
    bool infoShown() const { return m_info && m_info->isVisible(); }
    int m_genMode = -1, m_pdfPage = 1, m_textLine = 0;
    QMovie *m_movie = nullptr;
    void stopMovie() { if (m_movie) { m_movie->stop(); m_image->setMovie(nullptr); delete m_movie; m_movie = nullptr; } }
    qint64 m_lastScrubMs = 0;
    bool scrubbingRecently() const {
        return m_lastScrubMs &&
               QDateTime::currentMSecsSinceEpoch() - m_lastScrubMs < 3000;
    }
    void altWheel(int deltaY, bool shift) {
        if (deltaY == 0) return;
        m_lastScrubMs = QDateTime::currentMSecsSinceEpoch();
        if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
            fprintf(stderr, "[scrub] deltaY=%d shift=%d video=%d gen=%d\n",
                    deltaY, int(shift), int(m_isVideo), m_genMode);
        // deltaY is wheelScrubDelta() output (already reversed):
        // negative advances, positive goes back (video/PDF/text).
        if (m_isVideo) {
            noteUserStep(); // scrub intent: start/resume now
            double step = scrubStep(shift);
            if (qEnvironmentVariableIsSet("PHOTON_DEBUG"))
                fprintf(stderr, "[alt-wheel] deltaY=%d step=%.2f pos=%.2f\n",
                        deltaY, step, m_mpv ? m_mpv->position() : -1.0);
            if (m_mpv) m_mpv->seekRelative(deltaY < 0 ? step : -step);
        } else if (m_genMode == 2) { // PDF page
            m_pdfPage = qMax(1, m_pdfPage + (deltaY > 0 ? -1 : 1));
            showGenerated(m_path, m_anchorCursor, 2, QPixmap(), true);
        } else if (m_genMode == 0) { // text scroll
            m_textLine = qMax(0, m_textLine + (deltaY > 0 ? -3 : 3));
            showGenerated(m_path, m_anchorCursor, 0, QPixmap(), true);
        }
    }
    QString path() const { return m_path; }
    MpvWidget *mpv() { return ensureMpv(); }
    double scrubStep(bool shift) const {
        double dur = m_mpv ? m_mpv->duration() : 0;
        double speed = qBound(0.1, g_altScrubSpeed, 3.0);
        if (dur <= 0) return (shift ? 30.0 : 5.0) * speed;
        // 1s floor at 100% (Settings > Video, default 50% slower).
        return (shift ? qBound(5.0, dur * 0.1, 60.0)
                      : qBound(1.0, dur * 0.02, 15.0)) * speed;
    }
signals:
    void stepFile(int delta);
    void closed();
protected:

    void wheelEvent(QWheelEvent *e) override {
        if (!(e->modifiers() & Qt::AltModifier))
            return;
        int dy = wheelScrubDelta(e);
        altWheel(dy, e->modifiers() & Qt::ShiftModifier);
        e->accept();
    }
    void keyPressEvent(QKeyEvent *e) override {
        // Space opens focus (handled by view), never pauses preview.
        if (e->key() == Qt::Key_M && m_isVideo && m_mpv) m_mpv->setMuted(!m_mpv->muted());
        else if (e->key() == Qt::Key_Escape) closePreview();
        else if (e->key() == Qt::Key_Right) emit stepFile(1);
        else if (e->key() == Qt::Key_Left) emit stepFile(-1);
        else QWidget::keyPressEvent(e);
    }
private:
    static QThreadPool *prefetchPool() {
        static QThreadPool *pool = [] {
            auto *pl = new QThreadPool;
            pl->setMaxThreadCount(2);
            pl->setExpiryTimeout(30000);
            return pl;
        }();
        return pool;
    }
    static QThreadPool *previewPool() {
        static QThreadPool *pool = [] {
            auto *pl = new QThreadPool;
            pl->setMaxThreadCount(2);
            pl->setExpiryTimeout(30000);
            return pl;
        }();
        return pool;
    }
    void resizeToFit(int w, int h) {
        QSize cap = capSize();
        QSize s = fitSize(QSize(w, h), cap);
        if (!g_previewFill && s.width() < 280) {
            QSize up = QSize(280, 280 * h / qMax(1, w));
            if (up.height() <= cap.height()) s = up;
        }
        ensureMpv()->setFixedSize(s);
        setFixedSize(s);
        if (isVisible()) placeAt(m_anchorCursor);
    }
    void placeAt(const QPoint &cursorGlobal) {
        QRect oldGeo = geometry();
        bool wasVisible = isVisible();
        m_anchorCursor = cursorGlobal;
        // Child overlay: work in parent (main window) coordinates.
        QPoint cursor = parentWidget() ? parentWidget()->mapFromGlobal(cursorGlobal)
                                       : cursorGlobal;
        QRect avail = bounds();
        if (parentWidget())
            avail = QRect(parentWidget()->mapFromGlobal(avail.topLeft()), avail.size());
        QPoint pos = cursor + QPoint(28, 20);
        if (pos.x() + width() > avail.right())
            pos.setX(cursor.x() - width() - 28); // flip to left of cursor
        if (pos.y() + height() > avail.bottom())
            pos.setY(cursor.y() - height() - 20); // flip above cursor
        pos.setX(qBound(avail.left(), pos.x(), qMax(avail.left(), avail.right() - width())));
        pos.setY(qBound(avail.top(), pos.y(), qMax(avail.top(), avail.bottom() - height())));
        QRect newGeo(pos, size());
        // Alpha follow: moving a visible child makes Qt blit its old
        // composite (image over OLD bg) to the new spot, and a parent
        // repaint clips the child out -- bg inside the box stays
        // shifted by the mouse delta (the warp). Hide-move-show has
        // no composite to blit; dirty old+new and let one paint pass
        // sample the grid at the current position. All synchronous
        // within the mouse event, so no intermediate frame presents.
        if (wasVisible && updatesEnabled() && (alphaContent() || m_videoPlaceholder) &&
            oldGeo != newGeo) {
            hide();
            parentWidget()->update(oldGeo);
            setGeometry(newGeo);
            show();
            raise();
            parentWidget()->update(newGeo);
            update();
        } else {
            setGeometry(newGeo); // move+size atomically, no align frame
        }
        if (m_indexLabel && m_indexLabel->isVisible()) {
            if (m_indexLabel->geometry() != rect())
                m_indexLabel->setGeometry(rect());
            m_indexLabel->raise();
            m_indexLabel->update(m_indexLabel->labelRect());
        }
        updateInfo();
    }
    QLabel *m_image;
    QLabel *m_info = nullptr;
    QString m_infoKey;
    IndexOverlay *m_indexLabel = nullptr;
    QVector<float> m_clipEmb;
    QVector<QVector<float>> m_faceEmbs;
    QHash<QString, QPixmap> m_hoverCache;
    QStringList m_cacheOrder;
    QHash<QString, quint64> m_prefetching;
    std::atomic<quint64> m_prefetchGen{0};
    MpvWidget *m_mpv = nullptr;
    std::atomic<quint64> m_previewGen{0};
    ProgressBar *m_bar;
    bool m_isVideo = false;
    bool m_isAudio = false;
    bool m_videoAwaiting = false;
    bool m_videoPlaceholder = false;
    bool m_dimmed = false, m_scrollDim = false, m_menuDim = false;
    QTimer m_dimTimer;
    bool m_videoDeferred = false, m_scrollPausedVideo = false;
    qint64 m_lastScrollMs = 0;
    QTimer m_videoStartTimer;
    bool m_flipH = false, m_flipV = false, m_invert = false;
    int m_rot = 0, m_vw = 0, m_vh = 0;
    QPixmap m_basePixmap;
    QPixmap m_videoThumb;
    QString m_path, m_name;
    QRect m_anchor;
    QPoint m_anchorCursor;
    QWidget *m_host = nullptr;
};

// --------------------------------------------------------------- F4 terminal
// Real PTY, minimal VT stripping. Fine for ls/git/make; not a vim host (v1).
class TerminalPanel : public QWidget {
    Q_OBJECT
public:
    explicit TerminalPanel(QWidget *p = nullptr) : QWidget(p) {
        auto *lay = new QVBoxLayout(this);
        lay->setContentsMargins(0, 0, 0, 0);
        m_out = new QPlainTextEdit(this);
        m_out->setReadOnly(true);
        m_out->setMaximumBlockCount(5000);
        QFont f("monospace"); f.setPointSize(10);
        m_out->setFont(f);
        m_out->setStyleSheet("background:#101014;color:#d8d8d8;border:none;");
        m_out->installEventFilter(this);
        lay->addWidget(m_out);
        hide();
    }
    ~TerminalPanel() override { if (m_shellPid > 0) ::kill(m_shellPid, SIGHUP); }
    void toggle(const QString &cwd) {
        if (isVisible()) { hide(); return; }
        show();
        if (m_master < 0) startShell(cwd);
        else cdTo(cwd);
        m_out->setFocus();
    }
    void cdTo(const QString &cwd) {
        if (m_master >= 0 && isVisible()) {
            QString cmd = "cd '" + QString(cwd).replace("'", "'\\''") + "'\n";
            ssize_t n = ::write(m_master, cmd.toUtf8().constData(), cmd.toUtf8().size()); (void)n;
        }
    }
protected:
    bool eventFilter(QObject *, QEvent *e) override {
        if (e->type() != QEvent::KeyPress || m_master < 0) return false;
        auto *k = static_cast<QKeyEvent *>(e);
        QByteArray bytes;
        if (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter) bytes = "\r";
        else if (k->key() == Qt::Key_Backspace) bytes = "\x7f";
        else if (k->key() == Qt::Key_Tab) bytes = "\t";
        else if (k->key() == Qt::Key_Up) bytes = "\x1b[A";
        else if (k->key() == Qt::Key_Down) bytes = "\x1b[B";
        else if (k->key() == Qt::Key_Right) bytes = "\x1b[C";
        else if (k->key() == Qt::Key_Left) bytes = "\x1b[D";
        else if (k->modifiers() & Qt::ControlModifier && k->key() >= Qt::Key_A && k->key() <= Qt::Key_Z)
            bytes = QByteArray(1, char(k->key() - Qt::Key_A + 1));
        else bytes = k->text().toUtf8();
        if (!bytes.isEmpty()) { ssize_t n = ::write(m_master, bytes.constData(), bytes.size()); (void)n; }
        return true;
    }
    void resizeEvent(QResizeEvent *) override {
        if (m_master >= 0) {
            winsize ws{};
            ws.ws_col = ushort(qMax(20, width() / 8));
            ws.ws_row = ushort(qMax(5, height() / 16));
            ioctl(m_master, TIOCSWINSZ, &ws);
        }
    }
private:
    void startShell(const QString &cwd) {
        int slave = -1;
        if (openpty(&m_master, &slave, nullptr, nullptr, nullptr) != 0) return;
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            ioctl(slave, TIOCSCTTY, 0);
            dup2(slave, 0); dup2(slave, 1); dup2(slave, 2);
            if (chdir(cwd.toUtf8().constData()) != 0) {}
            setenv("TERM", "xterm-256color", 1);
            const char *shell = getenv("SHELL");
            execl(shell ? shell : "/bin/bash", shell ? shell : "/bin/bash", "-i", nullptr);
            _exit(127);
        }
        m_shellPid = pid;
        ::close(slave);
        auto *notifier = new QSocketNotifier(m_master, QSocketNotifier::Read, this);
        connect(notifier, &QSocketNotifier::activated, this, [this] {
            char buf[8192];
            ssize_t n = ::read(m_master, buf, sizeof(buf));
            if (n <= 0) return;
            QString text = stripAnsi(QByteArray(buf, int(n)));
            m_out->moveCursor(QTextCursor::End);
            m_out->insertPlainText(text);
            m_out->moveCursor(QTextCursor::End);
        });
        resizeEvent(nullptr);
    }
    QString stripAnsi(const QByteArray &in) {
        QString out;
        for (int i = 0; i < in.size(); ++i) {
            unsigned char c = in[i];
            if (c == 0x1b) {
                if (i + 1 < in.size() && in[i + 1] == '[') {
                    i += 2;
                    while (i < in.size() && !(in[i] >= '@' && in[i] <= '~')) ++i;
                } else if (i + 1 < in.size() && in[i + 1] == ']') {
                    i += 2;
                    while (i < in.size() && in[i] != 0x07 && !(in[i] == 0x1b)) ++i;
                } else ++i;
                continue;
            }
            if (c == '\r') continue;
            if (c == 0x08) { if (!out.isEmpty()) out.chop(1); continue; }
            out += QChar(c);
        }
        return out;
    }
    QPlainTextEdit *m_out;
    int m_master = -1;
    pid_t m_shellPid = -1;
};

// ----------------------------------------------------------------- file view

// Colour histogram: 12 hue buckets + grey/black/white (indices 12/13/14).
// Computed from the small thumbnail, so it's nearly free.
// HSV from packed ARGB, same values as QColor::getHsvF (h=-1 grey)
// without constructing a QColor per pixel: histogram+stats run over
// every image in a folder on first colour/tag filter.
static inline void hsvOf(QRgb px, float &h, float &sat, float &v) {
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
static QVector<float> colorHistogram(const QImage &img) {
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
static float colorMatchScore(const QVector<float> &hist, int bucket) {
    if (hist.size() < 16 || bucket >= hist.size()) return 0;
    float score = hist[bucket];
    if (bucket < 12) { // neighbouring hues count half
        score += 0.5f * hist[(bucket + 11) % 12];
        score += 0.5f * hist[(bucket + 1) % 12];
    }
    return score;
}
static const QVector<QPair<QString, QColor>> &colorPalette() {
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
static int bucketForColor(const QColor &c) {
    float h, sat, v;
    c.getHsvF(&h, &sat, &v);
    if (v < 0.14f) return 13;
    if (sat < 0.16f) return v > 0.85f ? 14 : 12;
    // Brown/pink are dark/light orange/red: hue bucket handles them.
    return qBound(0, int(h * 12), 11);
}


// Cheap content stats from the thumbnail: no model, just colour/texture
// heuristics. skin=face-ish, green=plants, sky=blue upper half,
// edge=busy/detailed (buildings, crowds), bright/dark overall.
struct ImageStats {
    float skin = 0, green = 0, sky = 0, edge = 0, bright = 0;
    bool known = false;
};
static ImageStats imageStats(const QImage &img) {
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
static float tagScore(const ImageStats &st, const QString &tag) {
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

struct Entry {
    QString name, path;
    bool isDir = false;
    qint64 size = 0, mtime = 0;
    Kind kind = Kind::Other;
    QPixmap thumb;
    bool thumbRequested = false;
    QVector<float> colorHist;
    bool colorKnown = false;
    ImageStats stats;
    qint64 dirCount = -1; // recursive file count for folders, -1 unknown
    bool countRequested = false;
    QVector<float> dinoEmb, clipEmb;
    QVector<QVector<float>> faceEmbs; // SFace identity vectors
    bool faceChecked = false;
    QString ocrText; // lowercased OCR text, cached in .ocr.pack
    bool embRequested = false;
    // Paint-only caches (avoid per-frame QFileInfo/QImage work).
    mutable QString displayCache;
    mutable int displayCacheMode = -1;
    mutable QColor tintCache;
    mutable bool tintCached = false;
    // Formatted size/date (size/mtime never change in place) and the
    // adult-blur verdict (-1 unknown; only cached once clipEmb and the
    // label embeddings both exist, so it can't stick at a false 0).
    // QStrings are implicitly shared, so Entry copies stay cheap.
    mutable QString sizeCache, dateCache;
    // Baked cell (thumb cropped/rounded/checker/badge) + label strip
    // (shadow text): paint was 30ms/frame on FX-6300, mostly 6x
    // shadow drawText + smooth scale + rounded clip per cell.
    mutable QPixmap cellCache, labelCache;
    mutable quint64 cellCacheKey = 0, labelCacheKey = 0;
    mutable QString dirCountCache;
    mutable int dirCountCacheVal = -2;
    mutable int adultCache = -1;
    // Filter metadata, computed once per entry.
    QString filterNameLower, filterPathLower, filterExtLower;
    bool filterMetaReady = false;
};
static QString entrySizeText(const Entry &e) {
    if (e.sizeCache.isEmpty()) e.sizeCache = humanSize(e.size);
    return e.sizeCache;
}
static QString entryDateText(const Entry &e) {
    if (e.dateCache.isEmpty())
        e.dateCache = QDateTime::fromSecsSinceEpoch(e.mtime).toString("yyyy-MM-dd");
    return e.dateCache;
}
static bool entryAdultBlur(const Entry &e) {
    if (e.adultCache >= 0) return e.adultCache > 0;
    if (e.clipEmb.isEmpty() || !adultLabelsReady()) return false;
    e.adultCache = adultScoreEmb(e.clipEmb) > 0.04f ? 1 : 0;
    return e.adultCache > 0;
}
static void ensureFilterMeta(Entry &e) {
    if (e.filterMetaReady) return;
    QFileInfo fi(e.path);
    e.filterNameLower = fi.fileName().toLower();
    e.filterPathLower = e.name.toLower();
    e.filterExtLower = fi.suffix().toLower();
    e.filterMetaReady = true;
}
static int filterScoreEntry(Entry &e, const QVector<FilterToken> &compiled) {
    ensureFilterMeta(e);
    FilterMeta meta{e.filterNameLower, e.filterPathLower, e.filterExtLower};
    return scoreFilterTokens(meta, e.isDir, e.kind, e.size, compiled);
}
// Shared directory-listing cache: same folder in another tab is instant.
struct ListingCacheEntry { qint64 ms; qint64 dirMtimeMs; QVector<Entry> entries; };
static QHash<QString, ListingCacheEntry> g_listingCache;
static QMutex g_listingMutex;
static QString listingCacheKey(const QString &path, bool hiddenFiles,
                               bool hiddenFolders) {
    // NUL separator: a sibling folder literally named "x|hf" must not
    // collide with folder "x" shown with hidden files.
    return path + QChar(0) + (hiddenFiles ? "f" : "") +
           (hiddenFolders ? "d" : "");
}
// Recursive folder counts, shared across views (GUI thread only).
static QHash<QString, std::tuple<qint64, qint64, qint64>> g_countCache;
static void invalidateListingCache(const QString &path) {
    QMutexLocker lock(&g_listingMutex);
    for (auto it = g_listingCache.begin(); it != g_listingCache.end();)
        it = (it.key() == path || it.key().startsWith(path + QChar(0)))
                 ? g_listingCache.erase(it)
                 : std::next(it);
}
static void pruneListingCacheLocked() {
    // Bound by total cached entries, not just folder count: 32 folders
    // of 100k entries is not a cache, it is a memory leak with a cap.
    const int kMaxFolders = 32;
    const qint64 kMaxEntries = 60000;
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
// ---- safe transfer engine: the only code allowed to move/copy files.
// Rules: never overwrite; never move a folder into itself; same-device move
// is an atomic rename; cross-device (or copy) writes to a .photon-partial
// temp in the destination, verifies, renames into place, and only then
// (for moves) removes the source. Any failure leaves the source intact.
struct UndoOp { QString src, dst; bool wasCopy; QString trashed;
                bool wasTrash = false; }; // src=original, dst=in Trash
enum ConflictAction { ConflictSkip = 0, ConflictReplace = 1, ConflictRename = 2 };
static QVector<QVector<UndoOp>> &undoStack() {
    static QVector<QVector<UndoOp>> s; return s;
}
static void pushUndo(QVector<UndoOp> ops) {
    if (ops.isEmpty()) return;
    undoStack().push_back(std::move(ops));
    while (undoStack().size() > 50) undoStack().removeFirst();
}
static QString undoLabel() {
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
static void makeTreeWritable(const QString &p) {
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
static bool removePath(const QString &p) {
    QFileInfo fi(p);
    if (fi.isDir() && !fi.isSymLink()) {
        for (const QFileInfo &c : QDir(p).entryInfoList(
                 QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
            if (!removePath(c.filePath())) return false;
        return QDir().rmdir(p);
    }
    return QFile::remove(p);
}
static void restoreDirModes(const QVector<QPair<QString, mode_t>> &modes) {
    // Restore deepest dirs first while their parents are still writable.
    for (int i = modes.size() - 1; i >= 0; --i) {
        QByteArray enc = QFile::encodeName(modes[i].first);
        struct stat st;
        if (::lstat(enc.constData(), &st) == 0 && S_ISDIR(st.st_mode))
            ::chmod(enc.constData(), modes[i].second);
    }
}
static void collectDirModes(const QString &p, QVector<QPair<QString, mode_t>> &out) {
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
static bool removePathWithPerms(const QString &p) {
    QVector<QPair<QString, mode_t>> modes;
    collectDirModes(p, modes);
    makeTreeWritable(p);
    bool ok = removePath(p);
    if (!ok) restoreDirModes(modes);
    return ok;
}
static bool removePartial(const QString &p) {
    return removePathWithPerms(p);
}
struct TransferProgress {
    std::atomic<qint64> doneBytes{0};
    std::atomic<qint64> totalBytes{0};
    std::atomic<qint64> doneFiles{0};
    std::atomic<qint64> totalFiles{0};
    std::atomic<bool> cancelled{false};
    QMutex curMutex;
    QString current; // guarded by curMutex
    void setCurrent(const QString &p) {
        QMutexLocker l(&curMutex);
        current = QFileInfo(p).fileName();
    }
    QString currentName() {
        QMutexLocker l(&curMutex);
        return current;
    }
};
// KDE JobView (Plasma notifications) progress, like Dolphin: the shell
// owns the popup, we just report. Falls back to the in-window panel
// when no JobViewServer answers (non-KDE session, no session bus).
class KdeJobView : public QObject {
    Q_OBJECT
public:
    explicit KdeJobView(TransferProgress *prog) : m_prog(prog) {}
    ~KdeJobView() override { abandonPending(); disconnectCancel(); }
    // Async requestView: a blocking bus.call() here froze the GUI for
    // up to 1 s on every long transfer whenever Plasma was slow to
    // answer. onReady(true) once the view exists; onReady(false) on
    // error or after 1 s, so the caller can show the panel instead.
    // A view that arrives after the deadline is terminated at once,
    // never shown alongside the panel.
    void start(bool move, const QString &dest,
               std::function<void(bool)> onReady) {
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
    void update() {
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
    void finish(bool cancelled, int failed = 0) {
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
public slots:
    void onCancelRequested() {
        if (m_prog) m_prog->cancelled = true;
        if (!m_path.isEmpty())
            call("setInfoMessage", {QString("Cancelling\u2026")});
    }
private:
    void call(const QString &method, const QVariantList &args) {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            "org.kde.JobViewServer", m_path, "org.kde.JobViewV2", method);
        msg.setArguments(args);
        QDBusConnection::sessionBus().asyncCall(msg);
    }
    void disconnectCancel() {
        if (!m_path.isEmpty())
            QDBusConnection::sessionBus().disconnect(
                "org.kde.JobViewServer", m_path, "org.kde.JobViewV2",
                "cancelRequested", this, SLOT(onCancelRequested()));
    }
    void settle(bool ok) {
        if (!m_onReady) return;
        auto cb = std::move(m_onReady);
        m_onReady = nullptr;
        cb(ok);
    }
    // Transfer ended (or we are dying) while requestView is still in
    // flight: drop the callback so it never touches dead caller state;
    // the late-reply path above terminates any view that shows up.
    void abandonPending() {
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
    TransferProgress *m_prog;
    std::function<void(bool)> m_onReady;
    QDBusPendingCallWatcher *m_pending = nullptr;
    QString m_path, m_lastUnit, m_lastCurrent;
    qint64 m_lastTotal = -1, m_lastDone = -1, m_lastDoneFiles = -1;
    uint m_lastPct = uint(-1);
};
static QByteArray readSymlinkRaw(const QString &path) {
    const QByteArray enc = QFile::encodeName(path);
    for (int size = 256; size <= (1 << 20); size *= 2) {
        QByteArray buf(size, '\0');
        ssize_t n = ::readlink(enc.constData(), buf.data(), size_t(buf.size()));
        if (n < 0) return {};
        if (n < buf.size()) return buf.left(int(n));
    }
    return {};
}
static void setPathTimesFromStat(const QString &dst, const struct stat &st, bool noFollow) {
    struct timespec times[2] = {st.st_atim, st.st_mtim};
    ::utimensat(AT_FDCWD, QFile::encodeName(dst).constData(), times,
                noFollow ? AT_SYMLINK_NOFOLLOW : 0);
}
static void setPathTimes(const QString &dst, const QString &src, bool noFollow) {
    struct stat st;
    if (::lstat(QFile::encodeName(src).constData(), &st) == 0)
        setPathTimesFromStat(dst, st, noFollow);
}
static int renameNoReplace(const QString &from, const QString &to) {
    const QByteArray f = QFile::encodeName(from), t = QFile::encodeName(to);
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (::renameat2(AT_FDCWD, f.constData(), AT_FDCWD, t.constData(),
                    RENAME_NOREPLACE) == 0) return 0;
    if (errno != ENOSYS && errno != EINVAL) return -1;
#endif
    if (QFile::exists(to) || QFileInfo(to).isSymLink()) { errno = EEXIST; return -1; }
    return ::rename(f.constData(), t.constData());
}
static bool sameFilePath(const QString &a, const QString &b) {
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
static bool isSameOrInside(const QString &child, const QString &parent) {
    QString c = QFileInfo(child).canonicalFilePath();
    QString p = QFileInfo(parent).canonicalFilePath();
    if (c.isEmpty()) c = QDir::cleanPath(QFileInfo(child).absoluteFilePath());
    if (p.isEmpty()) p = QDir::cleanPath(QFileInfo(parent).absoluteFilePath());
    if (p == "/") return c.startsWith('/');
    return c == p || c.startsWith(p + "/");
}
static QString partialPathFor(const QString &destDir, const QString &src) {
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
struct DirMeta { QString dst, src; };
struct LinkMeta { QString dst; struct stat st; };
static bool copyRecursiveSafe(const QString &src, const QString &dst,
                              TransferProgress *prog, QVector<DirMeta> *dirMeta,
                              const struct stat *knownSrcStat = nullptr,
                              QVector<LinkMeta> *linkMeta = nullptr) {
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
    char buf[1024 * 1024];
    while (true) {
        if (prog && prog->cancelled) return false;
        qint64 n = in.read(buf, sizeof(buf));
        if (n < 0) return false;
        if (n == 0) break;
        if (out.write(buf, n) != n) return false;
        if (prog) prog->doneBytes += n;
    }
    out.close();
    if (prog) ++prog->doneFiles;
    ::chmod(QFile::encodeName(dst).constData(), st.st_mode & 07777);
    setPathTimes(dst, src, false);
    return true;
}
static void applyDirMeta(const QVector<DirMeta> &meta) {
    for (const DirMeta &m : meta) {
        struct stat st;
        if (::lstat(QFile::encodeName(m.src).constData(), &st) == 0)
            ::chmod(QFile::encodeName(m.dst).constData(), st.st_mode & 07777);
        setPathTimes(m.dst, m.src, false);
    }
}
static void applyLinkMeta(const QVector<LinkMeta> &meta) {
    for (const LinkMeta &m : meta) setPathTimesFromStat(m.dst, m.st, true);
}
static bool verifyTree(const QString &a, const QString &b) {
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
static qint64 treeSize(const QString &p, const std::atomic<bool> *cancel = nullptr,
                       qint64 *filesOut = nullptr) {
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
static QString autoRename(const QString &dst) {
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
static const char *kCachePacks[] = {".previews.pack", ".embeddings-dino.pack",
                                    ".embeddings-clip.pack", ".ocr.pack"};
struct CachedData { QByteArray payloads[4]; };
static PreviewPack *cachedPack(QHash<QString, std::shared_ptr<PreviewPack>> &cache,
                               const QString &dir, const char *file) {
    const QString key = dir + "|" + QString::fromLatin1(file);
    auto it = cache.find(key);
    if (it == cache.end()) {
        auto p = std::make_shared<PreviewPack>();
        p->load(dir, file);
        it = cache.insert(key, p);
    }
    return it.value().get();
}
static CachedData cachedDataFor(const QString &src,
                                QHash<QString, std::shared_ptr<PreviewPack>> &cache) {
    CachedData out;
    QFileInfo sfi(src);
    if (sfi.isSymLink() || sfi.isDir()) return out;
    for (int i = 0; i < 4; ++i)
        out.payloads[i] = cachedPack(cache, sfi.absolutePath(), kCachePacks[i])
                              ->readRaw(sfi.fileName(),
                                        sfi.lastModified().toSecsSinceEpoch(), sfi.size());
    return out;
}
static void storeCachedData(const QString &dst, const CachedData &data,
                            QHash<QString, std::shared_ptr<PreviewPack>> &) {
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
static bool movePathNoOverwrite(const QString &src, const QString &dst,
                                TransferProgress *prog = nullptr) {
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
static QPair<int, int> transferPaths(const QStringList &paths, const QString &destDir,
                                     bool copy, QVector<UndoOp> *undo = nullptr,
                                     bool forceCopyPath = false,
                                     const QHash<QString, int> *decisions = nullptr,
                                     QStringList *newConflicts = nullptr,
                                     TransferProgress *prog = nullptr,
                                     const QHash<QString, qint64> *knownSizes = nullptr,
                                     const QHash<QString, qint64> *knownFiles = nullptr) {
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
static void pinboardMoved(const QString &from, const QString &to);
static QString undoLastTransfer() {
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
                if (restored) ++done;
            } else {
                // Move-replace undo: send the incoming item back to its
                // original path first (never delete it), then restore the
                // original destination from Trash.
                if (movePathNoOverwrite(op.dst, op.src) &&
                    movePathNoOverwrite(op.trashed, op.dst))
                    ++done;
            }
        } else if (op.wasCopy) {
            if (removePartial(op.dst)) ++done;
        } else if (movePathNoOverwrite(op.dst, op.src)) {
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
static QString fileHash(const QString &p) {
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(&f);
    return QString::fromLatin1(h.result().toHex());
}
static QString identicalVerdict(const QString &a, const QString &b) {
    QFileInfo fa(a), fb(b);
    if (fa.isDir() || fb.isDir()) return "folders";
    if (fa.size() != fb.size()) return "different size";
    if (fa.size() > (qint64(2) << 30)) return "same size (too big to hash quickly)";
    return fileHash(a) == fileHash(b) ? "IDENTICAL (same hash)" : "same size, different content";
}
static QImage conflictThumb(const QString &p) {
    QFileInfo fi(p);
    if (fi.isDir()) return {};
    Kind k = kindOf(fi.fileName(), false);
    if (k == Kind::Image) return decodeImage(p, 96);
    if (k == Kind::Pdf) return makePdfThumb(p, 96);
    if (k == Kind::Video) return makeVideoPoster(p);
    return {};
}
static QString conflictInfo(const QString &src, const QString &dst, const QString &verdict) {
    QFileInfo fs(src), fd(dst);
    return QString("<b>%1</b><br>incoming: %2 · %3<br>existing: %4 · %5<br><i>%6</i>")
        .arg(fs.fileName(), humanSize(fs.isDir() ? treeSize(src) : fs.size()),
             fs.lastModified().toString("yyyy-MM-dd hh:mm"),
             humanSize(fd.isDir() ? treeSize(dst) : fd.size()),
             fd.lastModified().toString("yyyy-MM-dd hh:mm"), verdict);
}
struct ConflictJob {
    QMutex mutex;
    QVector<QImage> thumbsA, thumbsB;
    QVector<QString> infos, verdicts;
    QVector<char> ready;
    std::atomic<bool> alive{true};
};
class ConflictDialog : public QDialog {
public:
    ConflictDialog(const QStringList &srcs, const QString &destDir, bool copy,
                   QWidget *parent = nullptr)
        : QDialog(parent), m_job(QSharedPointer<ConflictJob>::create()) {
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
    ~ConflictDialog() override {
        m_poll.stop();
        if (m_job) m_job->alive = false;
    }
    QHash<QString, int> decisions() const {
        QHash<QString, int> out;
        for (int i = 0; i < m_srcs.size(); ++i) out[m_srcs[i]] = m_combos[i]->currentIndex();
        return out;
    }
private:
    struct Pending {
        int i;
        QImage a, b;
        QString info, verdict;
    };
    void applyResults() {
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
    QSharedPointer<ConflictJob> m_job;
    QTimer m_poll;
    QStringList m_srcs, m_dsts;
    QVector<QLabel *> m_thumbsA, m_thumbsB, m_infos;
    QVector<QComboBox *> m_combos;
    QVector<bool> m_touched;
};

// Visual similarity descriptor: pHash (DCT structure) + 4x4 colour layout
// (where colours are) + colour histogram + edge-orientation histogram.
// Much closer to human "looks like" than dHash+histogram alone, still
// microseconds per thumbnail, no model.
struct SimDesc {
    quint64 phash = 0;
    float layout[48] = {}; // 4x4 cells x RGB, 0..1
    float edges[8] = {};   // gradient orientation histogram, normalised
    QVector<float> hist;
};
static SimDesc simDescriptor(const QImage &src, const QVector<float> &hist) {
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
static float simDistance(const SimDesc &a, const SimDesc &b) {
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
static QHash<QString, int> findDuplicateGroups(
    const QVector<Entry> &entries,
    const std::atomic<bool> *cancel = nullptr) {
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
static QString pinboardDir() {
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
static QString hashCacheDir() {
    const QString override = qEnvironmentVariable("PHOTON_HASH_CACHE_DIR");
    if (!override.isEmpty()) return QDir::cleanPath(override);
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           "/photon";
}
static QString hashCacheLogPath() { return hashCacheDir() + "/hash-cache.log"; }
static QString hashCacheLegacyPath() { return hashCacheDir() + "/hash-cache.json"; }
static QMutex &hashCacheMutex() { static QMutex m; return m; }
struct HashCacheState {
    bool loaded = false;
    QHash<QString, QJsonObject> records; // sha or "meta:..." -> record
    QHash<QString, QString> metaToKey;   // metadata key -> record key
    QStringList order;                   // LRU, oldest first
    qint64 logLines = 0;
};
static HashCacheState &hashCacheState() { static HashCacheState s; return s; }
static QJsonObject hashCacheSanitize(QJsonObject rec) {
    rec.remove("ocr"); rec.remove("faces");
    return rec;
}
static void hashCacheTouchLocked(HashCacheState &st, const QString &key) {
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
static void hashCacheLoadLocked(HashCacheState &st) {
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
}
static void hashCacheAppendLocked(HashCacheState &st, const QString &key,
                                  const QJsonObject *rec, const QString &meta) {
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
static void hashCacheCompactLocked(HashCacheState &st) {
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
static void hashCacheFlushAsync() {
    (void)QtConcurrent::run([] {
        QMutexLocker lock(&hashCacheMutex());
        HashCacheState &st = hashCacheState();
        hashCacheLoadLocked(st);
        hashCacheCompactLocked(st);
    });
}
static QString hashCacheMetaKey(const QString &path) {
    struct stat st{};
    if (::stat(QFile::encodeName(path).constData(), &st) != 0) return {};
    return QString("meta:%1:%2:%3:%4.%5")
        .arg(qulonglong(st.st_dev)).arg(qulonglong(st.st_ino))
        .arg(qint64(st.st_size)).arg(qint64(st.st_mtim.tv_sec))
        .arg(qint64(st.st_mtim.tv_nsec));
}
static QJsonObject hashCacheLookup(const QString &key) {
    if (key.isEmpty()) return {};
    QMutexLocker lock(&hashCacheMutex());
    HashCacheState &st = hashCacheState();
    hashCacheLoadLocked(st);
    auto it = st.records.constFind(key);
    if (it == st.records.constEnd()) return {};
    hashCacheTouchLocked(st, key);
    return it.value();
}
static QJsonObject hashCacheLookupMeta(const QString &metaKey) {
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
static void hashCacheStore(const QString &key, const QJsonObject &recIn,
                           const QString &metaKey = QString()) {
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
static void hashCacheResetForTest() {
    QMutexLocker lock(&hashCacheMutex());
    hashCacheState() = HashCacheState();
}
static QString fileSha256(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f)) return {};
    return QString::fromLatin1(h.result().toHex());
}
static QMutex &pinboardMutex() {
    static QMutex m; return m;
}
static QJsonArray loadPinboard(const QString &name = "default") {
    QFile f(pinboardDir() + "/" + name + ".json");
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object()["items"].toArray();
}
static bool savePinboard(const QJsonArray &items, const QString &name = "default") {
    QDir().mkpath(pinboardDir());
    QJsonObject root;
    root["name"] = name;
    root["items"] = items;
    QSaveFile f(pinboardDir() + "/" + name + ".json");
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return f.commit();
}
static QStringList pinboardNames() {
    QStringList out;
    for (const QFileInfo &fi : QDir(pinboardDir()).entryInfoList({"*.json"}, QDir::Files))
        out << fi.completeBaseName();
    if (!out.contains("default")) out.prepend("default");
    out.sort();
    return out;
}
static QString pinboardAdd(const QString &path, const QString &board = "default") {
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
static void pinboardMoved(const QString &from, const QString &to) {
    QMutexLocker lock(&pinboardMutex());
    QJsonArray items = loadPinboard();
    bool changed = false;
    for (int i = 0; i < items.size(); ++i) {
        QJsonObject o = items[i].toObject();
        if (o["path"].toString() == QDir::cleanPath(from)) {
            o["path"] = QDir::cleanPath(to);
            items[i] = o;
            changed = true;
        }
    }
    if (changed) savePinboard(items);
}
static QStringList normalizedLocalPaths(const QStringList &in) {
    QStringList out;
    out.reserve(in.size());
    for (const QString &p : in)
        out << QDir::cleanPath(QFileInfo(p).absoluteFilePath());
    out.removeDuplicates();
    out.sort();
    return out;
}
class CropLabel : public QLabel {
    Q_OBJECT
public:
    explicit CropLabel(const QImage &img, QWidget *p = nullptr) : QLabel(p), m_img(img) {
        QImage scaled = img.scaled(900, 700, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        m_scale = double(img.width()) / scaled.width();
        setPixmap(QPixmap::fromImage(scaled));
        setFixedSize(scaled.size());
        setCursor(Qt::CrossCursor);
    }
signals:
    void cropped(const QImage &crop);
protected:
    void mousePressEvent(QMouseEvent *e) override { m_start = e->pos(); m_cur = e->pos(); }
    void mouseMoveEvent(QMouseEvent *e) override { m_cur = e->pos(); update(); }
    void mouseReleaseEvent(QMouseEvent *e) override {
        QRect r = QRect(m_start, e->pos()).normalized();
        if (r.width() < 8 || r.height() < 8) return;
        QRect src(int(r.x() * m_scale), int(r.y() * m_scale),
                  int(r.width() * m_scale), int(r.height() * m_scale));
        emit cropped(m_img.copy(src.intersected(m_img.rect())));
    }
    void paintEvent(QPaintEvent *e) override {
        QLabel::paintEvent(e);
        if (!m_start.isNull()) {
            QPainter p(this);
            p.setPen(QPen(QColor(80, 200, 255), 2));
            p.drawRect(QRect(m_start, m_cur).normalized());
        }
    }
private:
    QImage m_img;
    double m_scale = 1;
    QPoint m_start, m_cur;
};

// ---- Face destination sorter: folder centroids only, no global DB.
// Root path persisted in QSettings; centroids recomputed from each
// subfolder's own .photon.pack face records on every run.
static QString faceDestRoot() {
    return appSettings().value("faceDestRoot").toString();
}
static void setFaceDestRoot(const QString &p) {
    QSettings &st = appSettings();
    if (p.isEmpty()) st.remove("faceDestRoot");
    else st.setValue("faceDestRoot", QDir::cleanPath(p));
}
static QVector<QVector<float>> parseFacePayload(const QByteArray &raw) {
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
static QVector<float> normalizedVec(QVector<float> v) {
    double n = 0; for (float x : v) n += double(x) * x;
    n = std::sqrt(n);
    if (n > 0) for (float &x : v) x = float(x / n);
    return v;
}
// All pack face vectors in a folder, tagged by file index.
static QVector<QPair<int, QVector<float>>> folderPackFaces(const QString &dir) {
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
struct FaceDest { QString name, path; QVector<float> centroid; int photos = 0; };
struct FaceSortItem { QString path, destPath, destName; float score = 0; };
// Most common face in a folder: greedy best-match clusters (>=0.45,
// same threshold as face clustering), winner by distinct photos.
static FaceDest faceDestFor(const QString &path) {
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
static QPair<QVector<FaceDest>, QVector<FaceSortItem>> scanFaceSort(
        const QString &root, const QString &dir,
        const QHash<QString, QVector<QVector<float>>> &known) {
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
class FaceSortDialog : public QDialog {
public:
    std::function<void()> onApprove, onSkip;
    explicit FaceSortDialog(QWidget *parent = nullptr) : QDialog(parent) {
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
    void setItem(const QPixmap &pm, const QString &text) {
        m_img->setPixmap(pm.scaled(720, 520, Qt::KeepAspectRatio,
                                   Qt::SmoothTransformation));
        m_label->setText(text);
    }
protected:
    void keyPressEvent(QKeyEvent *ev) override {
        if (ev->key() == Qt::Key_Left) { if (onApprove) onApprove(); }
        else if (ev->key() == Qt::Key_Right) { if (onSkip) onSkip(); }
        else if (ev->key() == Qt::Key_X || ev->key() == Qt::Key_Escape) reject();
        else QDialog::keyPressEvent(ev);
    }
private:
    QLabel *m_img, *m_label;
};

class FileView : public QWidget {
    Q_OBJECT
    friend class MainWindow;
    struct ListedFolder {
        QVector<Entry> entries; PreviewPack pack;
        int hiddenCounts[5] = {0, 0, 0, 0, 0};
        int hiddenDotFiles = 0;
        int hiddenDotFolders = 0;
        QString error;
        bool fromCache = false;
        qint64 cacheAgeMs = 0;
        qint64 submitMs = 0, workerStartMs = 0, workerDoneMs = 0;
        qint64 readdirMs = 0, sortMs = 0;
    };
public:
    explicit FileView(QWidget *p = nullptr) : QWidget(p) {
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setAcceptDrops(true);
        m_filterBar = new QWidget(this);
        m_filterBar->setAutoFillBackground(true);
        m_filterBar->setStyleSheet("background:palette(window);border:none;");
        auto *barLay = new QHBoxLayout(m_filterBar);
        barLay->setContentsMargins(4, 2, 4, 2);
        barLay->setSpacing(4);
        m_brainLabel = new QLabel("🧠", m_filterBar);
        m_brainLabel->setToolTip("Indexing state for this pane's folder");
        m_paneColorBtn = new QPushButton("🎨", m_filterBar);
        m_paneColorBtn->setFixedWidth(34);
        m_paneColorBtn->setStyleSheet("background:transparent;border:2px solid palette(mid);padding:0;");
        m_paneColorBtn->setCheckable(true);
        m_paneColorBtn->setFocusPolicy(Qt::NoFocus);
        m_paneColorBtn->setToolTip("Colour filter for this pane");
        connect(m_paneColorBtn, &QPushButton::clicked, this,
                [this] { emit colorFilterRequested(); });
        m_paneFilter = new QLineEdit(m_filterBar);
        m_paneFilter->setPlaceholderText("Filter…");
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
        barLay->addWidget(m_brainLabel);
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
                if (e.dirCount < 0) e.countRequested = false;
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
        // Exactly ONE preview for all panes/tabs (was one per FileView:
        // stale transparent top-level from the other pane = ghost box).
        if (!sharedPreview()) {
            sharedPreview() = new HoverPreview(nullptr);
            connect(sharedPreview(), &HoverPreview::stepFile,
                    [](int d) { if (previewOwner()) previewOwner()->stepHover(d); });
            connect(sharedPreview(), &HoverPreview::closed,
                    [] { if (previewOwner()) previewOwner()->saveFolderIdx(); });
            // Bound mode parents preview to host window; if that host
            // dies the singleton dies with it — clear statics so the
            // next view recreates instead of dereferencing dangling.
            connect(sharedPreview(), &QObject::destroyed, [] {
                sharedPreview() = nullptr; previewOwner() = nullptr;
            });
        }
        m_preview = sharedPreview();
    }
    bool modelBusy() {
        return m_embIndexing || m_embPending.load() > 0 ||
               !m_textRunning.isEmpty() ||
               m_embPool.activeThreadCount() > 0 ||
               m_facePool.activeThreadCount() > 0 ||
               m_textPool.activeThreadCount() > 0;
    }
    bool m_transferActive = false; // non-modal panel: tab may close mid-transfer
    bool poolsIdle() {
        return !m_transferActive &&
               m_embPool.activeThreadCount() == 0 &&
               m_textPool.activeThreadCount() == 0 &&
               m_pool.activeThreadCount() == 0 &&
               m_queryPool.activeThreadCount() == 0 &&
               m_facePool.activeThreadCount() == 0 &&
               m_countPool.activeThreadCount() == 0;
    }
    void prepareClose() {
        if (m_indexCancel) m_indexCancel->store(true);
        ++m_embGen; ++m_generation;
        m_embPool.clear(); m_facePool.clear(); m_textPool.clear(); m_pool.clear(); m_countPool.clear(); m_queryPool.clear();
        closeOwnPreview();
    }
    ~FileView() override {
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
        if (previewOwner() == this) { m_preview->closePreview(); previewOwner() = nullptr; }
        // shared preview outlives views (app-lifetime singleton)
    }

    QString dir() const { return m_dir; }
    void autoFaceSort() {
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

    void setBrainText(const QString &t) { if (m_brainLabel) m_brainLabel->setText(t); }
    int faceCheckedCount() const {
        int n = 0;
        for (const auto &e : m_baseEntries)
            if ((e.kind == Kind::Image || e.kind == Kind::Video) && e.faceChecked) ++n;
        return n;
    }
    void setPaneColorState(bool on, const QString & /*name*/, const QString &css) {
        if (!m_paneColorBtn) return;
        m_paneColorBtn->setChecked(on);
        m_paneColorBtn->setText("🎨");
        m_paneColorBtn->setFixedWidth(34);
        // Swatch via background when a colour is active. (css carries
        // the actual colour; it must not overwrite the border.)
        m_paneColorBtn->setStyleSheet(on
            ? css + "border:2px solid palette(mid);padding:0;"
            : "background:transparent;border:2px solid palette(mid);padding:0;");
    }
    QPushButton *paneColorBtn() const { return m_paneColorBtn; }
    void setScrollBarsVisible(bool on) { g_scrollBars = on; updateScroll(); }
    bool scrollBarsVisible() const { return m_scroll->isVisible(); }
    int scrollBarWidth() const { return m_scroll->width(); }
    int entryCount() const { return m_entries.size(); }
    int loadedThumbCount() const {
        int n = 0;
        for (const auto &e : m_entries) if (!e.thumb.isNull()) ++n;
        return n;
    }
    int thumbPoolActive() const { return m_pool.activeThreadCount(); }
    bool packReady() const { return m_packReady.load(); }
    int hiddenDotCount() const { return m_hiddenDotFiles; }
    int embDone() const { return m_embDone; }
    int embTotal() const { return m_embTotal; }
    bool searchMode() const { return m_searchMode; }
    void setGridMode(bool g) { m_grid = g; updateScroll(); update(); requestVisibleThumbs(); }
    bool gridMode() const { return m_grid; }
    void setShowHidden(bool s) { // both, one reload (not two)
        m_showHiddenFiles = m_showHiddenFolders = s; reloadForHidden();
    }
    void setShowHiddenFiles(bool s) {
        if (m_showHiddenFiles == s && !m_dir.isEmpty()) { /* still reload below */ }
        m_showHiddenFiles = s; reloadForHidden();
    }
    void setShowHiddenFolders(bool s) {
        m_showHiddenFolders = s; reloadForHidden();
    }
    void reloadForHidden() {
        invalidateIndex();
        if (m_searchMode) {
            if (!m_searchQuery.isEmpty()) search(m_searchQuery);
        } else if (!m_dir.isEmpty()) {
            loadDir(m_dir, false);
        }
    }
    void setShowSize(bool s) { m_showSize = s; update(); }
    bool showHidden() const { return m_showHiddenFiles && m_showHiddenFolders; }
    bool showHiddenFiles() const { return m_showHiddenFiles; }
    bool showHiddenFolders() const { return m_showHiddenFolders; }
    // Category visibility (tab right-click): 0 folders 1 images 2 videos 3 audio 4 files
    bool categoryVisible(int cat) const { return m_cats[cat]; }
    void setCategory(int cat, bool on) {
        m_cats[cat] = on;
        if (!m_dir.isEmpty()) {
            int mask = 0;
            for (int i = 0; i < 5; ++i) if (m_cats[i]) mask |= (1 << i);
            appSettings().setValue("folderCats/" + folderKey(m_dir), mask);
        }
        if (!m_searchMode && !m_dir.isEmpty()) loadDir(m_dir, false);
    }
    static QString folderKey(const QString &path) { return folderSettingsKey(path); }
    static QString trashFilesDir() { return photonTrashFilesDir(); }
    static bool isTrashDir(const QString &path) {
        return QDir::cleanPath(path) == trashFilesDir() ||
               canonicalPrefixPath(path) ==
                   canonicalPrefixPath(trashFilesDir());
    }
    static bool isInTrash(const QString &path) { return isInTrashPath(path); }
    static QString dirDisplayName(const QString &path) {
        if (isTrashDir(path)) return "Trash";
        QString n = QFileInfo(path).fileName();
        return n.isEmpty() ? path : n;
    }
    void loadFolderCats(const QString &path) {
        int mask = appSettings().value("folderCats/" + folderKey(path), 31).toInt();
        for (int i = 0; i < 5; ++i) m_cats[i] = mask & (1 << i);
    }
    int hiddenTotal() const {
        int t = 0; for (int c : m_hiddenCounts) t += c; return t;
    }
    bool kindVisible(Kind k) const {
        switch (k) {
        case Kind::Dir: return m_cats[0];
        case Kind::Image: return m_cats[1];
        case Kind::Video: return m_cats[2];
        case Kind::Audio: return m_cats[3];
        default: return m_cats[4]; // text, pdf, other files
        }
    }
    void setHideExt(bool s) { m_hideExt = s; update(); }
    QString displayName(const Entry &e) const {
        if (!m_hideExt || e.isDir) return e.name;
        if (e.displayCacheMode != 1) {
            QString base = QFileInfo(e.name).completeBaseName();
            e.displayCache = base.isEmpty() ? e.name : base;
            e.displayCacheMode = 1;
        }
        return e.displayCache;
    }

    void navigate(const QString &path, bool pushHistory = true) {
        QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
        if (pushHistory && !m_dir.isEmpty() && clean != m_dir) {
            m_back.push_back(m_dir);
            m_forward.clear();
        }
        loadDir(clean, true);
    }
    void goBack() {
        if (m_back.isEmpty()) return;
        m_forward.push_back(m_dir);
        loadDir(m_back.takeLast(), true);
    }
    void goForward() {
        if (m_forward.isEmpty()) return;
        m_back.push_back(m_dir);
        loadDir(m_forward.takeLast(), true);
    }
    void goUp() { navigate(isTrashDir(m_dir) ? QDir::homePath()
                                             : QFileInfo(m_dir).absolutePath()); }
    void refresh() {
        invalidateIndex();
        invalidateListingCache(m_dir);
        if (m_searchMode) {
            if (!m_searchQuery.isEmpty()) search(m_searchQuery);
        } else {
            loadDir(m_dir, false, 2); // explicit: validate + recount
        }
    }

    // freshMode: 0 cache ok, 1 bypass cache, 2 bypass + recount folders
    void loadDir(const QString &path, bool resetScroll, int freshMode = 0) {
        const qint64 loadT0 = g_bootClock.elapsed();
        m_pinboardName.clear();
        const bool sameDir = path == m_dir;
        const bool wasSearch = m_searchMode;
        if (!sameDir && !m_dir.isEmpty() && !wasSearch)
            appSettings().setValue(
                "folderScroll/" + folderKey(m_dir), m_offset);
        if (resetScroll) m_pendingQuery.clear();
        if (!sameDir) invalidateIndex();
        loadFolderCats(path); // per-folder type hiding, default show all
        int sortVal = appSettings().value("folderSort/" + folderKey(path), -1).toInt();
        if (sortVal >= 0) {
            m_sortMode = SortMode(sortVal / 2);
            m_dirsFirst = sortVal % 2;
        }
        int token = ++m_loadToken;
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
                this, [this, watcher, path, resetScroll, sameDir, wasSearch, token, freshMode, loadT0] {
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
                    for (const Entry &e : m_baseEntries) oldSet.insert(keyOf(e));
                    for (const Entry &e : fresh) newSet.insert(keyOf(e));
                    entriesChanged = oldSet != newSet;
                    if (entriesChanged) invalidateIndex();
                    // Carry cached per-entry data across the reload so
                    // dots/embeddings/thumbs survive a watcher refresh.
                    QHash<QString, const Entry *> oldByKey;
                    for (const Entry &e : m_baseEntries) oldByKey.insert(keyOf(e), &e);
                    for (Entry &e : fresh) {
                        auto it = oldByKey.constFind(keyOf(e));
                        if (it == oldByKey.constEnd()) continue;
                        const Entry &o = *it.value();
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
                if (resetScroll && !sameDir)
                    m_offset = appSettings()
                        .value("folderScroll/" + folderKey(path), 0).toInt();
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
                QDir d(path);
                if (!d.exists())
                    res.error = "Folder does not exist: " + path;
                else if (!d.isReadable())
                    res.error = "Folder is not readable (permissions or "
                                "unmounted vault?): " + path;
                // Always list dotfiles so they can be counted and
                // announced instead of the folder looking fake-empty;
                // they are filtered out below when hidden are off.
                QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot |
                                        QDir::Hidden;
                QFileInfoList infos = d.entryInfoList(filters, QDir::NoSort);
                fresh.reserve(infos.size());
                for (const QFileInfo &fi : infos) {
                    if (isPackFile(fi.fileName())) continue;
                    Entry e;
                    e.name = fi.fileName(); e.path = fi.filePath();
                    e.isDir = fi.isDir(); e.size = fi.size();
                    e.mtime = fi.lastModified().toSecsSinceEpoch();
                    e.kind = kindOf(e.name, e.isDir);
                    e.filterNameLower = e.name.toLower();
                    e.filterPathLower = e.name.toLower();
                    e.filterExtLower = fi.suffix().toLower();
                    e.filterMetaReady = true;
                    fresh.push_back(std::move(e));
                }
                if (res.error.isEmpty()) {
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
                    continue;
                }
                int cat = e.kind == Kind::Dir ? 0 : e.kind == Kind::Image ? 1
                        : e.kind == Kind::Video ? 2 : e.kind == Kind::Audio ? 3 : 4;
                if (!(catMask & (1 << cat))) { res.hiddenCounts[cat]++; continue; }
                visible.push_back(std::move(e));
            }
            sortEntries(visible, sortMode, dirsFirst);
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

    // Text query embeddings are computed on a worker and cached, so typing
    // never blocks the UI thread on ONNX inference.
    bool textEmbeddingCached(const QString &query, QVector<float> *out = nullptr) {
        auto it = m_textCache.find(query);
        if (it == m_textCache.end()) return false;
        m_textCacheOrder.removeAll(query);
        m_textCacheOrder.append(query);
        if (out) *out = it.value();
        return true;
    }
    void pumpTextEmbedding() {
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
    struct FilterSpec {
        QStringList tokens, tagTokens;
        QString semQuery;
        bool indexedOnly = false;
        bool semExplicit = false;
    };
    FilterSpec parseFilterQuery() const {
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
    void search(const QString &query) {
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
    void ensureSemanticIndex() {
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
    void refreshSearchFromIndex() {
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
    void rerankSearch() {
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
    void showSearchResults(const QString &query, const QVector<float> &semEmb,
                           bool semPending, bool preserveSelection = false) {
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
    void invalidateIndex() {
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
    bool hoverPath(const QString &path) { // for --hover-shot diagnostics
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
    void focusPaneFilter() {
        if (m_paneFilter) { m_paneFilter->setFocus(); m_paneFilter->selectAll(); }
    }
    bool eventFilter(QObject *obj, QEvent *ev) override {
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
    void setFilter(const QString &query) {
        if (!m_searchMode && !m_dir.isEmpty())
            appSettings().setValue(
                "folderFilter/" + folderKey(m_dir), query.trimmed());
        if (query.trimmed().isEmpty()) { m_dupGroup.clear(); if (m_dupCancel) m_dupCancel->store(true); }
        m_filterQuery = query.trimmed();
        if (m_filterForceSem != m_filterQuery) m_filterForceSem.clear();
        applyFilters();
    }
    void setColorFilter(int bucket, float minFrac, const QString &name) {
        m_colorBucket = bucket;
        m_colorMinFrac = minFrac;
        m_colorName = name;
        m_colorTimer.start(); // coalesce hue/amount drags (16 ms)
    }
    // Colour/tag/similarity inputs for one entry, worker-thread safe:
    // never touches QPixmap. Uses the UI-captured thumb image when given,
    // otherwise reads the folder pack (shared single-pass index, pread).
    static bool ensureColorWorker(Entry &e, const QHash<QString, QImage> &thumbImages,
                                  QHash<QString, PreviewPack> &packCache,
                                  QImage *imgOut = nullptr,
                                  bool needStats = true,
                                  bool allowWrite = true) {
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
    void applyFilters() {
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
    void finishFilterApply(bool /*scored*/) {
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

static QVector<float> embFromBytes(const QByteArray &b) { return embFromBytesFwd(b); }
static QVector<float> embFromBytesOld(const QByteArray &b) {
        QVector<float> v(b.size() / int(sizeof(float)));
        if (!v.isEmpty()) memcpy(v.data(), b.constData(), v.size() * sizeof(float));
        return v;
    }
    static QByteArray embToBytes(const QVector<float> &v) {
        return embToBytesFwd(v);
    }
    struct EmbScanItem {
        int index = -1;
        QString path, name;
        qint64 mtime = 0, size = 0;
        Kind kind = Kind::Other;
        QVector<float> dino, clip;
        QString ocr;
        QVector<QVector<float>> faces;
        bool faceChecked = false; // record existed (even "[]")
    };
    bool m_embDeferred = false;
    // One view owns embedding scan/inference per folder; a second
    // tab on the same folder defers, then loads the cached records
    // instead of duplicating inference. GUI-thread only.
    static QHash<QString, QPointer<FileView>> &embOwners() {
        static QHash<QString, QPointer<FileView>> m; return m;
    }
    bool embBusy() const {
        return m_embIndexing || m_embPending.load() > 0 ||
               m_embScanDir == m_dir;
    }
    void queueEmbeddings(bool background = false) {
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
        (void)QtConcurrent::run([this, gen, dir, items, canDino, canClip, canOcr, canFace, haveModels, indexOn]() mutable {
            // One parse: load() builds every prefix index at once; the
            // old four loads re-parsed (or cache-raced) the same pack.
            PreviewPack pack;
            pack.load(dir);
            const QString dinoPfx = PreviewPack::prefixFor(".embeddings-dino.pack");
            const QString clipPfx = PreviewPack::prefixFor(".embeddings-clip.pack");
            for (auto &it : items) {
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
signals:
    void pathChanged(const QString &path);
    void status(const QString &text);
    void focusRequested(const Entry &e);
    void focusMultiRequested(const QVector<Entry> &entries);
    void openInNewTab(const QString &path);
    void similarityChanged(const QString &path, const QPixmap &thumb);
    void embedProgress(int done, int total);
    void personTabRequested(const QVector<Entry> &entries, const QString &label,
                            const QVector<float> &emb);
    void duplicatesReady(const QHash<QString, int> &groups,
                         const QVector<Entry> &entries);
    void colorFilterRequested();

protected:
    // ---- layout helpers
    int cols() const { return qMax(1, (width() - 4) / 152); }
    // Leftover width right of last column, spread over cells.
    double cellScale() const {
        if (!g_fillWidth || !m_grid) return 1.0;
        int c = cols();
        return qBound(1.0, double(width() - 4) / (c * 152), 1.5);
    }
    int cellW() const { return int(152 * cellScale() + 0.5); }
    int cellH() const { return m_grid ? int(120 * cellScale() + 0.5) : 25; }
    int contentHeight() const {
        int rows = m_grid ? int((m_entries.size() + cols() - 1) / cols()) * cellH()
                          : int(m_entries.size()) * 25;
        return rows + barHeight() + 20 + 32; // filter bar reserve
    }
    void visibleRange(int margin, int *first, int *last) const {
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
    void updateScroll() {
        m_scroll->setVisible(g_scrollBars);
        m_scroll->setGeometry(width() - 8, 0, 8, qMax(0, height() - 32));
        m_scroll->setRange(0, qMax(0, contentHeight() - height()));
        m_scroll->setPageStep(qMax(1, height() - 32));
        m_scroll->setSingleStep(cellH());
        m_scroll->setValue(m_offset);
    }
    int barHeight() const {
        return (!m_searchMode && (hiddenTotal() > 0 || m_hiddenDotFiles > 0 ||
                                  m_hiddenDotFolders > 0))
                   ? 24 : 0;
    }
    QRect cellRect(int i) const {
        int top = barHeight();
        if (m_grid) {
            int c = cols();
            return QRect(2 + (i % c) * cellW(), top + 2 + (i / c) * cellH() - m_offset,
                         cellW() - 2, cellH() - 2);
        }
        return QRect(2, top + 2 + i * 25 - m_offset, width() - 18, 24);
    }
    int indexAt(const QPoint &pos) const {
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
    enum class SortMode { Name, NameDesc, ModifiedNew, ModifiedOld, SizeBig, SizeSmall, Type };
    void setSortMode(SortMode mode, bool dirsFirst) {
        m_sortMode = mode;
        m_dirsFirst = dirsFirst;
        if (!m_dir.isEmpty())
            appSettings().setValue("folderSort/" + folderKey(m_dir),
                                 int(mode) * 2 + (dirsFirst ? 1 : 0));
        if (!m_searchMode) loadDir(m_dir, false);
    }
    SortMode sortMode() const { return m_sortMode; }
    bool dirsFirst() const { return m_dirsFirst; }
    // Static so the listing worker can sort off the UI thread. Collator
    // sort keys are precomputed once per entry instead of running a
    // locale-aware compare inside every comparator call.
    static void sortEntries(QVector<Entry> &entries, SortMode mode, bool dirsFirst) {
        if (entries.size() < 2) return;
        QCollator coll;
        coll.setNumericMode(true);
        coll.setCaseSensitivity(Qt::CaseInsensitive);
        QVector<QCollatorSortKey> keys;
        keys.reserve(entries.size());
        for (const Entry &e : entries) keys.push_back(coll.sortKey(e.name));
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
            case SortMode::Name: return keys[ia].compare(keys[ib]) < 0;
            case SortMode::NameDesc: return keys[ia].compare(keys[ib]) > 0;
            case SortMode::ModifiedNew: return a.mtime != b.mtime ? a.mtime > b.mtime
                                                                   : keys[ia].compare(keys[ib]) < 0;
            case SortMode::ModifiedOld: return a.mtime != b.mtime ? a.mtime < b.mtime
                                                                   : keys[ia].compare(keys[ib]) < 0;
            case SortMode::SizeBig: return a.size != b.size ? a.size > b.size
                                                             : keys[ia].compare(keys[ib]) < 0;
            case SortMode::SizeSmall: return a.size != b.size ? a.size < b.size
                                                               : keys[ia].compare(keys[ib]) < 0;
            case SortMode::Type:
                return exts[ia] != exts[ib] ? exts[ia] < exts[ib]
                                             : keys[ia].compare(keys[ib]) < 0;
            }
            return false;
        });
        QVector<Entry> sorted;
        sorted.reserve(entries.size());
        for (int i : order) sorted.push_back(std::move(entries[i]));
        entries = std::move(sorted);
    }

    void paintEvent(QPaintEvent *ev) override {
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
                p.setBrush(palette().highlight());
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
                    quint64 key = quint64(e.thumb.cacheKey()) * 1315423911u +
                        quint64(int(e.kind)) + (e.isDir ? 0x100 : 0) +
                        (blur ? 0x200 : 0) + (g_thumbSmooth ? 0x400 : 0);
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
                            cp.setBrush(QColor(196, 144, 44));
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
                            cp.setPen(QPen(QColor(240, 190, 80), 2));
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
                                : e.dirCount >= 100000 ? "100k+ files"
                                : QString("%1 file%2").arg(QLocale().toString(e.dirCount)).arg(e.dirCount == 1 ? "" : "s");
                        }
                        meta = e.dirCountCache;
                    } else meta = entrySizeText(e);
                }
                QColor nameFg = (sel && m_selection.size() > 1) ? QColor(255,255,255,255)
                    : !g_iconsEnabled ? QColor(255, 255, 255, 255)
                    : QColor(255, 255, 255, i == m_hover ? 255
                             : e.isDir ? 128 : 80); // half alpha, hover full
                QColor metaFg = (sel && m_selection.size() > 1) ? QColor(255,255,255,255)
                    : !g_iconsEnabled ? QColor(255, 255, 255, 255)
                    : QColor(255, 255, 255, e.isDir ? 230 : 180);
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
                    QColor hl = palette().highlight().color();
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
                p.setPen(QColor(fg.red(), fg.green(), fg.blue(), 170));
                p.drawText(QRect(r.right() - 210, r.y(), 90, r.height()),
                           Qt::AlignVCenter | Qt::AlignRight,
                           e.isDir
                               ? (e.dirCount < 0 ? "…" : QString("%1 files").arg(QLocale().toString(e.dirCount)))
                               : m_showSize ? entrySizeText(e) : "");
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
            QFont sf = p.font(); sf.setBold(true); sf.setPointSize(9); p.setFont(sf);
            int w = p.fontMetrics().horizontalAdvance(label) + 20;
            QRect pill(8, height() - 34, w, 26);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 190));
            p.drawRoundedRect(pill, 8, 8);
            p.setPen(palette().highlight().color());
            p.drawText(pill, Qt::AlignCenter, label);
        }
        if (m_dragOver) { // whole icon window glows yellow as drop target
            p.setPen(QPen(QColor(255, 215, 0, 80), 10));
            p.setBrush(Qt::NoBrush);
            p.drawRect(rect().adjusted(5, 5, -5, -5));
            p.setPen(QPen(QColor(255, 215, 0), 3));
            p.drawRect(rect().adjusted(1, 1, -1, -1));
        }
        if (barHeight() > 0) {
            // Constant safety bar: never let hidden items be invisible knowledge.
            p.fillRect(0, 0, width(), barHeight(), Qt::white);
            p.setPen(QColor(30, 30, 30));
            const char *names[5] = {"folders", "images", "videos", "audio", "files"};
            QStringList parts;
            for (int i = 0; i < 5; ++i)
                if (m_hiddenCounts[i] > 0)
                    parts << QString("%1 %2").arg(m_hiddenCounts[i]).arg(names[i]);
            if (m_hiddenDotFiles > 0)
                parts << QString("%1 hidden files").arg(m_hiddenDotFiles);
            if (m_hiddenDotFolders > 0)
                parts << QString("%1 hidden folders").arg(m_hiddenDotFolders);
            QFont bf = p.font(); bf.setBold(true); bf.setPointSize(9); p.setFont(bf);
            p.drawText(QRect(8, 0, width() - 16, barHeight()),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       "⚠ Hidden: " + parts.join(", ") +
                       "   —   click to show everything");
        }
    }
    static QString elideMiddle(const QString &s, int max) {
        if (s.size() <= max) return s;
        return s.left(max / 2 - 1) + "…" + s.right(max / 2 - 1);
    }
    void drawFormatIcon(QPainter &p, const QRect &box, const Entry &e) {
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
    void setIconsEnabled(bool on) {
        if (!on) { m_pool.clear(); closePreviewNow(); } // no previews either
        else {
            for (auto &e : m_entries) if (e.thumb.isNull()) e.thumbRequested = false;
            for (auto &e : m_baseEntries) if (e.thumb.isNull()) e.thumbRequested = false;
        }
        update();
        if (on) requestVisibleThumbs();
    }
    void drawGeneric(QPainter &p, const QRect &box, const Entry &e) {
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
    void evictOffscreenThumbs() {
        const int kThumbCap = 256;
        if (m_entries.size() <= kThumbCap) return;
        // The loaded-count scan is O(n): at most twice a second, not on
        // every arrow key / resize / filter application.
        if (m_evictClock.isValid() && m_evictClock.elapsed() < 500) return;
        m_evictClock.restart();
        int loaded = 0;
        for (const auto &e : m_entries) if (!e.thumb.isNull()) ++loaded;
        if (loaded <= kThumbCap) return;
        int vFirst = 0, vLast = 0;
        visibleRange(400, &vFirst, &vLast);
        QSet<QString> keep;
        keep.reserve(qMax(0, vLast - vFirst));
        for (int i = vFirst; i < vLast; ++i) keep.insert(m_entries[i].path);
        for (int i = 0; i < m_entries.size(); ++i) {
            if (i >= vFirst && i < vLast) continue;
            Entry &e = m_entries[i];
            if (e.thumb.isNull()) continue;
            e.thumb = QPixmap();
            e.thumbRequested = false;
            e.tintCached = false;
        }
        for (auto &e : m_baseEntries) {
            if (e.thumb.isNull() || keep.contains(e.path)) continue;
            e.thumb = QPixmap();
            e.thumbRequested = false;
            e.tintCached = false;
        }
    }

    // Decoded thumbs are shared across tabs: same folder in tab 2
    // must not re-decode what tab 1 already paid for. GUI-thread
    // only (QPixmap), LRU by bytes. In-flight jobs coalesce: later
    // requesters wait on the first job instead of queueing a twin.
    struct ThumbWaiter {
        QPointer<FileView> view;
        quint64 gen = 0;
        QString name, path;
        qint64 mtime = 0, size = 0;
        bool force = false, searchMode = false;
    };
    struct SharedThumbs {
        QHash<QString, QPixmap> cache;
        QStringList order;
        qint64 bytes = 0;
        QHash<QString, QVector<ThumbWaiter>> inFlight;
        QHash<QString, std::shared_ptr<std::atomic<int>>> waiters;
    };
    static SharedThumbs &sharedThumbs() { static SharedThumbs s; return s; }
    static bool sharedThumbsOff() {
        return qEnvironmentVariableIsSet("PHOTON_NO_SHARED_THUMBS");
    }
    static QString thumbKey(const QString &path, qint64 mtime, qint64 size,
                            bool force, bool searchMode) {
        return path + QChar(0x1f) + QString::number(mtime) + QChar(0x1f) +
               QString::number(size) + QChar(0x1f) +
               QString::number(thumbSizeSetting()) +
               (force ? "|f" : "") + (searchMode ? "|s" : "");
    }
    static void sharedThumbInsert(const QString &key, const QPixmap &pm) {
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
        const qint64 kCap = 128 * 1024 * 1024;
        while (st.bytes > kCap && st.order.size() > 1) {
            QString old = st.order.takeFirst();
            auto oit = st.cache.find(old);
            if (oit == st.cache.end()) continue;
            st.bytes -= qint64(oit->width()) * oit->height() * 4;
            st.cache.erase(oit);
        }
    }
    static void applyThumb(const ThumbWaiter &w, const QPixmap &pm,
                           const QByteArray &jpeg, bool generated,
                           bool appendPack) {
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
    static void finishThumbJob(const QString &key, const QImage &img,
                               const QByteArray &jpeg, bool generated) {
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
                if (!w.searchMode) {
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
    void requestVisibleThumbs() {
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
                                     m_loadClock.elapsed() > 700;
        bool folderWorkWaiting = false;
        // path -> (ms, count, dirMtimeMs): dir mtime moves on
        // direct add/remove, so external changes recount on
        // re-enter instead of showing a 2-min-stale count.
        auto &countCache = g_countCache;
        for (int i : order) {
            Entry &e = m_entries[i];
            if (e.isDir && e.dirCount < 0) {
                auto cit = countCache.constFind(e.path);
                if (cit != countCache.constEnd() &&
                    QDateTime::currentMSecsSinceEpoch() - std::get<0>(*cit) < 120000 &&
                    QFileInfo(e.path).lastModified().toMSecsSinceEpoch() ==
                        std::get<2>(*cit))
                    e.dirCount = std::get<1>(*cit);
            }
            if (e.isDir && !folderWorkReady &&
                (e.dirCount < 0 || (g_iconsEnabled && e.thumb.isNull() &&
                                    !e.thumbRequested)))
                folderWorkWaiting = true;
            if (e.isDir && folderWorkReady && e.dirCount < 0 && !e.countRequested) {
                e.countRequested = true;
                QString path = e.path;
                qint64 dirMtimeMs =
                    QFileInfo(path).lastModified().toMSecsSinceEpoch();
                m_countPool.start([this, gen, path, dirMtimeMs] {
                    // Cancellable + bounded: a recursive count is a
                    // nice-to-have label, never a reason to hog CPU/IO
                    // after the user scrolled/navigated away. Stale
                    // walks abort within 512 entries; queued stale
                    // walks are cleared on scroll/load (see below).
                    if (gen != m_generation) return;
                    qint64 count = 0;
                    qint64 visited = 0;
                    QDirIterator it(path, QDir::Files | QDir::Dirs |
                                              QDir::NoDotAndDotDot,
                                    QDirIterator::Subdirectories);
                    while (it.hasNext() && count < 100000 && visited < 250000) {
                        it.next();
                        ++visited;
                        if ((visited & 511) == 0 && gen != m_generation) return;
                        if (it.fileInfo().isFile()) ++count;
                    }
                    if (visited >= 250000 && count < 100000) count = 100000;
                    QMetaObject::invokeMethod(this, [this, gen, path, count, dirMtimeMs] {
                        if (countCache.size() > 4096) countCache.clear();
                        countCache.insert(path,
                            {QDateTime::currentMSecsSinceEpoch(), count,
                             dirMtimeMs});
                        if (gen != m_generation) return;
                        for (int j = 0; j < m_entries.size(); ++j)
                            if (m_entries[j].path == path) {
                                m_entries[j].dirCount = count;
                                QRect r = cellRect(j).adjusted(-2, -2, 2, 2).intersected(rect());
                                if (!r.isEmpty()) update(r);
                                break;
                            }
                        for (auto &b : m_baseEntries)
                            if (b.path == path) b.dirCount = count;
                    }, Qt::QueuedConnection);
                });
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
        if (folderWorkWaiting && !m_folderWorkDeferred) {
            m_folderWorkDeferred = true;
            QTimer::singleShot(750, this, [this] {
                m_folderWorkDeferred = false;
                requestVisibleThumbs();
            });
        }
    }

    // ---- hover / Imagus
    static FileView *&previewOwner() { static FileView *o = nullptr; return o; }
    static HoverPreview *&sharedPreview() { static HoverPreview *p = nullptr; return p; }
    void closeOwnPreview() { // never kill the other pane's preview
        if (!previewOwner() || previewOwner() == this) m_preview->closePreview();
    }
    // Cursor/key intent in THIS pane says no preview: kill it even
    // when the other pane owns it, else it lingers stale over here.
    void closeAnyPreview() {
        if (previewOwner() && previewOwner() != this)
            previewOwner()->closePreviewNow();
        else closeOwnPreview();
    }
    QStringList m_folderFiles;
    int m_folderIdx = 0;
    QString m_folderPreviewDir;
    qint64 m_folderDirMtime = -1;
    PreviewPack m_folderPack; // loaded once per folder, not per step
    QHash<QString, QPixmap> m_folderThumbs;
    void showPathPreview(const QString &path, Kind kind, const QPixmap &thumb) {
        if (kind == Kind::Image) m_preview->showImage(path, thumb, QCursor::pos());
        else if (kind == Kind::Video) m_preview->showVideo(path, QCursor::pos(), thumb);
        else if (kind == Kind::Text) m_preview->showGenerated(path, QCursor::pos(), 0, thumb);
        else if (kind == Kind::Audio) m_preview->showAudio(path, thumb, QCursor::pos());
        else if (kind == Kind::Pdf) m_preview->showGenerated(path, QCursor::pos(), 2, thumb);
        else if (kind == Kind::Archive) m_preview->showGenerated(path, QCursor::pos(), 3, thumb);
        else if (kind == Kind::Font) m_preview->showGenerated(path, QCursor::pos(), 5, thumb);
        else m_preview->showIcon(path, QCursor::pos());
    }
    void saveFolderIdx() {
        if (!m_folderPreviewDir.isEmpty() && !m_folderFiles.isEmpty())
            appSettings().setValue("folderPreviewIdx/" + folderKey(m_folderPreviewDir),
                                 m_folderIdx);
    }
    void scanFolderFiles(const QString &dir) {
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
    void refreshFolderFiles() {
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
    void showFolderFile() {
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
    void showHover() {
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
    void closePreviewNow() {
        saveFolderIdx();
        m_folderPreviewDir.clear(); m_folderFiles.clear();
        m_hoverTimer.stop();
        if (!previewOwner() || previewOwner() == this) m_preview->closePreview();
        if (previewOwner() == this) previewOwner() = nullptr;
    }
    void refreshHoverAtCursor() {
        // Filter focus alone must not kill previews while scrolling
        // icons; only cursor actually over the filter bar does.
        if (m_paneFilter &&
            m_paneFilter->geometry().contains(mapFromGlobal(QCursor::pos()))) {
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
    void stepHover(int delta) {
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
    void ensureVisible(int i) {
        QRect r = cellRect(i);
        m_suppressScrollNote = true; // arrow step, not user scroll
        if (r.top() < 0) m_scroll->setValue(m_offset + r.top() - 8);
        else if (r.bottom() > height()) m_scroll->setValue(m_offset + r.bottom() - height() + 8);
        m_suppressScrollNote = false;
    }

    QPixmap dragPixmap() {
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
    void mouseMoveEvent(QMouseEvent *ev) override {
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
        // Subtle fade while cursor moving, linger after it stops
        // (same toggle/alpha as scroll fade).
        if (m_preview->isActive() && previewOwner() == this)
            m_preview->noteCursorMoving();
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
    void mousePressEvent(QMouseEvent *ev) override {
        setFocus();
        m_pressPos = ev->pos();
        if (barHeight() > 0 && ev->pos().y() < barHeight() &&
            ev->button() == Qt::LeftButton) {
            for (int i = 0; i < 5; ++i) m_cats[i] = true;
            appSettings().remove("folderCats/" + folderKey(m_dir));
            if (m_hiddenDotFiles > 0) m_showHiddenFiles = true;
            if (m_hiddenDotFolders > 0) m_showHiddenFolders = true;
            loadDir(m_dir, false);
            return;
        }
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
    void mouseDoubleClickEvent(QMouseEvent *ev) override {
        int i = indexAt(ev->pos());
        if (i >= 0) openEntry(i, ev->modifiers() & Qt::ControlModifier);
    }
    void wheelEvent(QWheelEvent *ev) override {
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
    void leaveEvent(QEvent *) override {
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
    void resizeEvent(QResizeEvent *) override {
        if (m_filterBar) { m_filterBar->setGeometry(0, height()-32, width(), 32); m_filterBar->raise(); }
        updateScroll(); requestVisibleThumbs();
    }
    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        dbgBoot("view shown", m_dir);
        requestVisibleThumbs(); // deferred while hidden (session restore)
        queueEmbeddings();
    }
    void changeEvent(QEvent *e) override {
        QWidget::changeEvent(e);
        if (e->type() == QEvent::ActivationChange) revalidate();
    }
public:
    // Back from an external editor: in-place saves move no dir
    // mtime and fire no directory watcher, so revalidate.
    void revalidate() {
        if (isVisible() &&
            QGuiApplication::applicationState() == Qt::ApplicationActive &&
            !m_searchMode && !m_dir.isEmpty() && m_pinboardName.isEmpty() &&
            m_loadClock.isValid() && m_loadClock.elapsed() > 2000 &&
            m_loadingDir.isEmpty())
            loadDir(m_dir, false, 2);
    }
private:

    void openEntry(int i, bool newTab = false) {
        const Entry e = m_entries[i];
        closeOwnPreview();
        if (e.isDir) {
            if (newTab) emit openInNewTab(e.path);
            else navigate(e.path);
        } else {
            QDesktopServices::openUrl(QUrl::fromLocalFile(e.path));
        }
    }

    QSet<int> m_related;
    bool m_relatedHeld = false;
    bool m_rHeld = false, m_tHeld = false;
    QElapsedTimer m_rtTimer; int m_rtPending = 0;
    void computeRelated() {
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
    void keyReleaseEvent(QKeyEvent *ev) override {
        QWidget::keyReleaseEvent(ev);
    }
    void keyPressEvent(QKeyEvent *ev) override {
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
            if (ev->key() == Qt::Key_M && m_preview->isVideo()) {
                m_preview->mpv()->setMuted(!m_preview->mpv()->muted()); return;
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
        case Qt::Key_Space: focusHovered(); break;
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
    void typeAhead(const QString &text) {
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
    void pinTo(const Entry &e, const QString &board) {
        emit status("Pinning " + e.name + " to " + board + " …");
        auto *watcher = new QFutureWatcher<QString>(this);
        connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
            emit status(watcher->result());
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run(
            [path = e.path, board] { return pinboardAdd(path, board); }));
    }
    void contextMenu(const QPoint &globalPos) {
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
                (void)QtConcurrent::run([this, dir, path, name, mtime, size, kind] {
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
                (void)QtConcurrent::run([this, dir, path, name, mtime, size, kind] {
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
    void renameSelected() {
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
    void trashSelected() {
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
    static QString trashOriginalPath(const QString &trashedPath) {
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
    void restoreSelected() {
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
    void emptyTrash() {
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
    void deleteSelected() {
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
    static QStringList &clipPaths() { static QStringList p; return p; }
    static bool &clipCut() { static bool c = false; return c; }
    void copySelected(bool cut) {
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
    QPair<int, int> runTransfer(const QStringList &paths, bool move, const QString &dest,
                                const QHash<QString, int> &decisions,
                                QVector<UndoOp> &undo, QStringList &newConflicts,
                                bool *cancelledOut = nullptr) {
        TransferProgress prog;
        // Non-modal bottom-corner panel inside the window (Dolphin-like):
        // browsing stays usable while the transfer runs.
        QWidget *win = window();
        auto *panel = new QWidget(win);
        panel->setAutoFillBackground(true);
        panel->setStyleSheet("background:palette(window);border:1px solid palette(mid);");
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
    bool pastePaths(const QStringList &paths, bool move, const QString &destDir = QString(),
                    QPair<int, int> *resultOut = nullptr) {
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
    void pasteHere() {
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
    void dragEnterEvent(QDragEnterEvent *ev) override {
        if (ev->mimeData()->hasUrls()) {
            m_dragOver = true; update();
            m_dragScroll.start(16);
            ev->setDropAction(ev->modifiers() & Qt::ControlModifier
                                  ? Qt::CopyAction : Qt::MoveAction);
            ev->accept();
        }
    }
    void dragMoveEvent(QDragMoveEvent *ev) override {
        if (!ev->mimeData()->hasUrls()) return;
        if (!m_dragOver) { m_dragOver = true; update(); }
        ev->setDropAction(ev->modifiers() & Qt::ControlModifier
                              ? Qt::CopyAction : Qt::MoveAction);
        ev->accept();
        int i = indexAt(ev->position().toPoint());
        int target = (i >= 0 && m_entries[i].isDir) ? i : -1;
        if (target != m_dropTarget) { m_dropTarget = target; update(); }
    }
    void dragLeaveEvent(QDragLeaveEvent *) override {
        m_dragScroll.stop(); m_dropTarget = -1; m_dragOver = false; update();
    }
    // Drop on Trash = trash it (moveToTrash writes .trashinfo);
    // pastePaths refuses Trash dests, which made this a silent no-op.
    QStringList m_lastTrashed;
    void trashPaths(const QStringList &paths) {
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
    void dropPathsTo(const QStringList &paths, bool copy,
                     const QString &dest) {
        if (paths.isEmpty() || dest.isEmpty()) return;
        if (isInTrash(dest)) { trashPaths(paths); return; }
        invalidateListingCache(dest);
        for (const QString &p : paths)
            invalidateListingCache(QFileInfo(p).absolutePath());
        pastePaths(paths, !copy, dest);
    }
    void dropEvent(QDropEvent *ev) override {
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

private:
    QString m_dir;
    QVector<Entry> m_entries;
    QVector<Entry> m_baseEntries;
    QString m_filterQuery;
    QString m_filterForceSem; // single word that fell back to meaning
    int m_preserveFilterScroll = -1;
    int m_colorBucket = -1;
    QString m_simRefPath;
    SimDesc m_simDesc;
    QVector<float> m_simDino, m_simClip;
    bool m_simActive = false;
public:
    // Decode + descriptor + ONNX setup off the UI thread; only the
    // finished reference lands back for applyFilters().
    quint64 m_simGen = 0;
    void setSimilarityImage(const QImage &imgIn, const QString &path) {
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
    void searchByCrop(const QString &path) {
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
    void setSimilarityRef(const QString &path) {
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
    void clearSimilarity() {
        ++m_simGen;
        m_simActive = false; m_simRefPath.clear();
        emit similarityChanged(QString(), QPixmap());
        applyFilters();
    }
    bool similarityActive() const { return m_simActive; }
    void stopIndexing() {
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
    void indexTree() {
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
    void relinkPinboard() {
        // Other tools moved files: find by size + sha256 under home, update JSON.
        auto *watcher = new QFutureWatcher<int>(this);
        connect(watcher, &QFutureWatcher<int>::finished, this, [this, watcher] {
            if (watcher->result() > 0) {
                emit status(QString("Pinboard: relinked %1 moved files by hash")
                                .arg(watcher->result()));
                openPinboard();
            }
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run([] {
            QJsonArray items = loadPinboard();
            QVector<QPair<QString, QString>> fixes;
            for (const QJsonValue &v : items) {
                QJsonObject o = v.toObject();
                QString oldPath = o["path"].toString();
                if (QFile::exists(oldPath)) continue;
                qint64 size = o["size"].toVariant().toLongLong();
                QString hash = o["sha256"].toString();
                QVector<QString> stack{QDir::homePath()};
                QString found;
                while (!stack.isEmpty() && found.isEmpty()) {
                    QString dir = stack.takeLast();
                    for (const QFileInfo &fi : QDir(dir).entryInfoList(
                             QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
                             QDir::NoSort)) {
                        if (fi.isDir() && !fi.isSymLink()) stack.push_back(fi.filePath());
                        else if (fi.size() == size && fileSha256(fi.filePath()) == hash) {
                            found = fi.filePath();
                            break;
                        }
                    }
                }
                if (!found.isEmpty()) fixes.push_back({oldPath, found});
            }
            if (fixes.isEmpty()) return 0;
            QMutexLocker lock(&pinboardMutex());
            QJsonArray cur = loadPinboard();
            int fixed = 0;
            for (int i = 0; i < cur.size(); ++i) {
                QJsonObject o = cur[i].toObject();
                for (const auto &f : fixes)
                    if (o["path"].toString() == f.first) {
                        o["path"] = f.second;
                        cur[i] = o;
                        ++fixed;
                        break;
                    }
            }
            if (fixed) savePinboard(cur);
            return fixed;
        }));
    }
    QString m_pinboardName;
    int m_loadToken = 0;
    QElapsedTimer m_loadClock; // since listing landed: defer folder work
    bool m_folderWorkDeferred = false;
    bool m_packThumbDeferred = false;
    QString m_loadingDir; // in-flight loadDir target, empty when idle
    int m_hiddenDotFiles = 0;
    int m_hiddenDotFolders = 0;
    QString m_embLoadedDir, m_embScanDir;
    QString pinboardName() const { return m_pinboardName; }
    const QVector<Entry> &entriesSnapshot() const { return m_baseEntries; }
    void setPersonEmb(const QVector<float> &e) { m_personEmb = e; }
    QVector<float> personEmb() const { return m_personEmb; }
    void forceRescan() { m_embLoadedDir.clear(); m_embScanComplete = false; m_embIndexing = false; queueEmbeddings(); }
    // Stage 2 (idle/deep): sample video frames every ~5s for faces.
    // Stage 1 is the poster frame during normal indexing.
    void deepFaceScanVideos() {
        QVector<Entry> videos;
        for (const Entry &e : m_baseEntries)
            if (e.kind == Kind::Video) videos.push_back(e);
        if (videos.isEmpty()) { emit status("No videos in folder"); return; }
        emit status(QString("Deep face scan: %1 video(s), frame every 5s…").arg(videos.size()));
        QString dir = m_dir;
        (void)QtConcurrent::run([this, dir, videos] {
            int done = 0;
            for (const Entry &e : videos) {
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
    void setVirtualEntries(const QVector<Entry> &entries, const QString &label) {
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
    void openPinboard(const QString &name = "default") {
        m_pinboardName = name;
        QJsonArray items = loadPinboard(name);
        m_entries.clear();
        int missing = 0;
        for (const QJsonValue &v : items) {
            QJsonObject o = v.toObject();
            QString path = o["path"].toString();
            if (!QFile::exists(path)) { ++missing; continue; }
            QFileInfo fi(path);
            Entry e;
            e.path = path; e.name = fi.fileName(); e.isDir = fi.isDir();
            e.size = fi.size(); e.mtime = fi.lastModified().toSecsSinceEpoch();
            e.kind = kindOf(e.name, e.isDir);
            ensureFilterMeta(e);
            m_entries.push_back(e);
        }
        m_baseEntries = m_entries;
        m_searchMode = true; // virtual listing, no sidecar writes
        m_selected = m_entries.isEmpty() ? -1 : 0;
        m_selection.clear();
        if (m_selected >= 0) m_selection.insert(0);
        m_offset = 0;
        updateScroll(); update();
        requestVisibleThumbs();
        if (missing > 0) relinkPinboard();
        emit status(QString("Pinboard: %1 items%2 — %3")
                        .arg(m_entries.size())
                        .arg(missing ? QString(", %1 missing (hash relink pending)").arg(missing) : "")
                        .arg(pinboardDir() + "/" + name + ".json"));
        emit pathChanged("📌 " + name);
    }
    void findDuplicates() {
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
    void compactPack() {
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
    void regeneratePreviews(bool textOnly) {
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
    void smoothPage(int dir) {
        int page = qMax(120, height() - 80);
        if (!m_scrollAnim.isActive()) {
            m_scrollTarget = m_offset;
            m_scrollVel = 0;
            m_scrollAnim.start(16);
        }
        m_scrollTarget = qBound(0.0, m_scrollTarget + dir * page,
                                double(m_scroll->maximum()));
    }
    void closePreviewIfAny() { m_hoverTimer.stop(); closeAnyPreview(); }
    void resetPreviewState() { // bounds/fill toggle: clean slate
        m_hoverTimer.stop(); m_hover = -1;
        m_folderPreviewDir.clear(); m_folderFiles.clear();
        if (previewOwner() == this) previewOwner() = nullptr;
        m_preview->closePreview(); // regardless of owner
    }
    void modifierReleased() {
        QPoint pos = mapFromGlobal(QCursor::pos());
        if (!rect().contains(pos)) return;
        int i = indexAt(pos);
        if (i >= 0 && true) {
            m_hover = i;
            update();
            showHover();
        }
    }
    static FileView *previewOwnerView() { return previewOwner(); }
    HoverPreview *previewPtr() const { return m_preview; }
    // --test-transfer helpers
    bool selectPath(const QString &path) {
        for (int i = 0; i < m_entries.size(); ++i)
            if (m_entries[i].path == path) { setSingleSelection(i); return true; }
        return false;
    }
    // Scroll anchor = top visible entry + intra-row offset, so
    // split on/off (pane width halves/doubles, cols change)
    // keeps the same place instead of the same pixel offset.
    struct ScrollAnchor { int index = 0; int intra = 0; int offset = 0; };
    ScrollAnchor scrollAnchor() const {
        ScrollAnchor a;
        a.offset = m_offset;
        int colsN = m_grid ? cols() : 1;
        int row = qMax(0, (m_offset - barHeight() - 2) / cellH());
        a.index = row * colsN;
        a.intra = m_offset - (barHeight() + 2 + row * cellH());
        return a;
    }
    int scrollOffset() const { return m_offset; }
    void restoreScrollAnchor(const ScrollAnchor &a) {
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
    qint64 entryDirCount(const QString &path) const {
        for (const Entry &e : m_entries)
            if (e.path == path) return e.dirCount;
        return -2;
    }
    qint64 entrySize(const QString &path) const {
        for (const Entry &e : m_entries)
            if (e.path == path) return e.size;
        return -2;
    }
    qint64 entryMtime(const QString &path) const {
        for (const Entry &e : m_entries)
            if (e.path == path) return e.mtime;
        return -2;
    }
    int selectPathsForTest(const QStringList &paths) {
        m_selection.clear();
        for (int i = 0; i < m_entries.size(); ++i)
            if (paths.contains(m_entries[i].path)) {
                m_selection.insert(i); m_selected = i; m_anchor = i;
            }
        return m_selection.size();
    }
    QStringList selectedPathsForTest() const { return selectedPaths(); }
    void trashSel() { trashSelected(); }
    void restoreSel() { restoreSelected(); }
    void deleteSel() { deleteSelected(); }
    void emptyTrashNow() { emptyTrash(); }
    QStringList dropForTest(const QStringList &paths) {
        QMimeData mime;
        QList<QUrl> urls;
        for (const QString &p : paths) urls << QUrl::fromLocalFile(p);
        mime.setUrls(urls);
        QDropEvent ev(QPointF(width() - 20, height() - 20),
                      Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        dropEvent(&ev);
        return m_lastTrashed;
    }
    static QString trashOrig(const QString &p) { return trashOriginalPath(p); }
    void focusHovered() {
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
        // Multi-select Space: selection wins when hovered/selected
        // item is part of it; hover outside it stays single.
        if (m_selection.size() > 1 &&
            (m_hover < 0 || m_selection.contains(idx))) {
            QVector<int> idxs(m_selection.begin(), m_selection.end());
            std::sort(idxs.begin(), idxs.end());
            QVector<Entry> entries;
            for (int i : idxs)
                if (i >= 0 && i < m_entries.size())
                    entries.push_back(m_entries[i]);
            if (entries.size() > 1) {
                emit focusMultiRequested(entries);
                return;
            }
        }
        if (idx >= 0 && idx < m_entries.size()) {
            m_selected = idx; m_selection = {idx}; update();
            emit focusRequested(m_entries[idx]);
        }
    }
    bool previewKey(int key) {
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
        if (key == Qt::Key_Space) { focusHovered(); return true; }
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
        if (key == Qt::Key_M && m_preview->isVideo()) {
            m_preview->mpv()->setMuted(!m_preview->mpv()->muted()); return true;
        }
        // [ ] scrub fallback (KWin eats Alt+wheel for opacity on
        // some setups); { } = Shift, bigger step.
        if (key == Qt::Key_BracketLeft) { m_preview->altWheel(120, false); return true; }
        if (key == Qt::Key_BracketRight) { m_preview->altWheel(-120, false); return true; }
        if (key == Qt::Key_BraceLeft) { m_preview->altWheel(120, true); return true; }
        if (key == Qt::Key_BraceRight) { m_preview->altWheel(-120, true); return true; }
        return false;
    }
private:
    float m_colorMinFrac = 0.15f;
    QString m_colorName;
    SortMode m_sortMode = SortMode::Name;
    bool m_dirsFirst = true;
    PreviewPack m_pack;
    QMutex m_packMutex; // guards m_pack snapshot reads from thumb workers
    std::atomic<bool> m_packReady{false}; // pack index loaded for m_dir
    QThreadPool m_pool;
    QThreadPool m_countPool;
    QThreadPool m_embPool;
    QThreadPool m_facePool;
    int m_embDone = 0, m_embTotal = 0;
    bool m_embIndexing = false;
    bool m_menuOpen = false;
    bool m_forceHover = false;
    QVector<float> m_personEmb;
    bool m_embScanComplete = false; // cache scan finished (total may be 0)
    std::atomic<quint64> m_embGen{0}; // separate from thumb generation: scrolling must not kill indexing
    std::atomic<int> m_embPending{0};  // queued+running embedding jobs (this view)
    static void decPending(std::atomic<int> &c) {
        int v = c.load();
        while (v > 0 && !c.compare_exchange_weak(v, v - 1)) {}
    }
    std::atomic<quint64> m_generation{0};
    QScrollBar *m_scroll;
    QLineEdit *m_paneFilter = nullptr;
    QWidget *m_filterBar = nullptr;
    QLabel *m_brainLabel = nullptr;
    QPushButton *m_paneColorBtn = nullptr;
    int m_lastDeselected = -1;
    int m_offset = 0, m_selected = -1, m_hover = -1, m_anchor = -1;
    int m_savedScroll = -1; // scroll before filter/search, restored on clear
    ScrollAnchor m_pendingAnchor;
    bool m_hasPendingAnchor = false;
    bool m_filterWasActive = false;
    QSet<int> m_selection;
    int m_dropTarget = -1;
    bool m_dragOver = false; // yellow pane glow while dragging over
    static bool &anyDragging() { static bool d = false; return d; }
    QStringList selectedPaths() const {
        QStringList out;
        QVector<int> idx(m_selection.begin(), m_selection.end());
        std::sort(idx.begin(), idx.end());
        for (int i : idx) if (i >= 0 && i < m_entries.size()) out << m_entries[i].path;
        if (out.isEmpty() && m_selected >= 0) out << m_entries[m_selected].path;
        return out;
    }
    void setSingleSelection(int i) {
        m_selected = i; m_anchor = i;
        m_selection.clear();
        if (i >= 0) m_selection.insert(i);
    }
    bool m_grid = true, m_showHiddenFiles = false, m_showHiddenFolders = false,
         m_searchMode = false, m_dragging = false;
    bool m_showSize = true, m_hideExt = false;
    bool m_cats[5] = {true, true, true, true, true};
    int m_hiddenCounts[5] = {0, 0, 0, 0, 0};
    QPoint m_pressPos;
    QStringList m_back, m_forward;
    QTimer m_hoverTimer, m_reloadTimer, m_scrollDebounce, m_pulseTimer;
    QTimer m_scrollAnim, m_dragScroll;
    QSet<QString> m_forceRegen;
    QHash<QString, qint64> m_thumbFailed; // failKey -> ms; expires, see below
    QHash<QString, int> m_dupGroup;
    std::shared_ptr<std::atomic<bool>> m_dupCancel;
    double m_scrollTarget = 0, m_scrollVel = 0;
    QElapsedTimer m_pulseClock;
    QElapsedTimer m_evictClock;
    QElapsedTimer m_typeTimer;
    QElapsedTimer m_stepClock;
    QString m_typeBuffer;
    QFileSystemWatcher *m_watcher;
    HoverPreview *m_preview = nullptr;
    bool m_suppressScrollNote = false;
    QVector<IndexEntry> m_index;
    QElapsedTimer m_indexStreamClock;
    QString m_indexRoot, m_pendingQuery, m_searchQuery;
    bool m_indexBuilding = false, m_indexReady = false, m_compacting = false;
    quint64 m_indexGen = 0;
    std::shared_ptr<std::atomic<bool>> m_indexCancel;
    QThreadPool m_textPool;
    QThreadPool m_queryPool;
    QTimer m_colorTimer;
    quint64 m_searchGen = 0;
    std::atomic<quint64> m_filterGen{0}; // worker polls for cancel
    bool m_filterRunning = false, m_filterPending = false;
    bool m_indexSemanticReady = false, m_indexSemanticLoading = false;
    bool m_indexSemanticWant = false;
    QHash<QString, SimDesc> m_simCache; // path+mtime+size -> descriptor
    QHash<QString, QVector<float>> m_textCache;
    QList<QString> m_textCacheOrder;
    QString m_textRunning, m_searchSemWant, m_filterSemWant;
};


// ---------------------------------------------------------------- places
// Gathered fresh for the tab right-click Places submenu: standard
// places, KDE bookmarks (user-places.xbel), mounted drives, and
// SiriKali/FUSE encrypted mounts. (No sidebar.)
class PlacesPanel : public QListWidget {
    Q_OBJECT
public:
    explicit PlacesPanel(QWidget *p = nullptr) : QListWidget(p) {
        setMinimumWidth(110);
        setMaximumWidth(420);
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        connect(this, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            QString path = item->data(Qt::UserRole).toString();
            if (path.isEmpty()) return;
            if (QGuiApplication::keyboardModifiers() & Qt::ControlModifier) emit openInNewTab(path);
            else emit navigateTo(path);
        });
        m_watcher = new QFileSystemWatcher(this);
        QString user = qEnvironmentVariable("USER");
        for (const QString &d : {QString("/media"), QString("/run/media"),
                                 QDir::homePath() + "/.SiriKali.tmp",
                                 QDir::homePath() + "/.local/share"})
            if (QFileInfo(d).isDir()) m_watcher->addPath(d);
        connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { queueRefresh(); });
        // SiriKali mounts appear anywhere: poll mountinfo hash.
        auto *mountTimer = new QTimer(this);
        connect(mountTimer, &QTimer::timeout, this, [this] {
            QFile f("/proc/self/mountinfo");
            if (!f.open(QIODevice::ReadOnly)) return;
            QByteArray h = QCryptographicHash::hash(f.readAll(),
                                QCryptographicHash::Md5);
            if (h != m_mountHash) { m_mountHash = h; queueRefresh(); }
        });
        mountTimer->start(30000); // safety net only; mountinfo POLLPRI + D-Bus are primary
        // Kernel mount events, FUSE/SiriKali included: poll(POLLPRI) on
        // /proc/self/mountinfo fires on any mount-namespace change.
        // QSocketNotifier::Exception is POLLPRI on Unix. Zero polling.
        m_mountInfo.setFileName("/proc/self/mountinfo");
        if (m_mountInfo.open(QIODevice::ReadOnly)) {
            m_mountInfo.readAll(); // arm: must read before POLLPRI re-fires
            auto *mn = new QSocketNotifier(m_mountInfo.handle(),
                                           QSocketNotifier::Exception, this);
            connect(mn, &QSocketNotifier::activated, this, [this] {
                m_mountInfo.seek(0); m_mountInfo.readAll(); // re-arm
                queueRefresh();
            });
        }
        // UDisks2 event-driven mount detection (like Dolphin/Solid).
        QDBusConnection bus = QDBusConnection::systemBus();
        if (bus.isConnected()) {
            bus.connect("org.freedesktop.UDisks2", "/org/freedesktop/UDisks2",
                        "org.freedesktop.DBus.ObjectManager", "InterfacesAdded",
                        this, SLOT(queueRefresh()));
            bus.connect("org.freedesktop.UDisks2", "/org/freedesktop/UDisks2",
                        "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved",
                        this, SLOT(queueRefresh()));
            bus.connect("org.freedesktop.UDisks2", QString(),
                        "org.freedesktop.DBus.Properties", "PropertiesChanged",
                        this, SLOT(queueRefresh()));
        }
        QTimer::singleShot(0, this, [this] { refresh(); }); // after first paint
    }
    QByteArray m_mountHash;
    QFile m_mountInfo;
    bool m_refreshQueued = false;
    struct PlaceRow {
        bool header = false;
        QString text, path, icon;
    };
    static QVector<PlaceRow> gatherPlaces() {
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
    void populate(const QVector<PlaceRow> &rows) {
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
    void applyHighlight() {
        for (int i = 0; i < count(); ++i) {
            auto *it = item(i);
            if (it->data(Qt::UserRole).toString() == m_highlightPath) {
                setCurrentItem(it);
                return;
            }
        }
        clearSelection();
    }
public slots:
    // Coalesce event bursts (UDisks2 PropertiesChanged fires for SMART,
    // jobs, temps...): one gatherPlaces per burst, not one per signal.
    void queueRefresh() {
        if (m_refreshQueued) return;
        m_refreshQueued = true;
        QTimer::singleShot(200, this, [this] { m_refreshQueued = false; refresh(); });
    }
    void refresh() {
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
    void highlight(const QString &path) {
        m_highlightPath = path;
        applyHighlight();
    }
signals:
    void navigateTo(const QString &path);
    void openInNewTab(const QString &path);
private:
    QFileSystemWatcher *m_watcher;
    quint64 m_refreshGen = 0;
    QString m_highlightPath;
};


// ---------------------------------------------------------- colour picker
class HueStrip : public QWidget {
    Q_OBJECT
public:
    explicit HueStrip(QWidget *p = nullptr) : QWidget(p) { setFixedHeight(26); }
signals:
    void huePicked(float hue); // 0..1
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        for (int x = 0; x < width(); ++x) {
            p.setPen(QColor::fromHsvF(float(x) / qMax(1, width()), 0.85f, 0.95f));
            p.drawLine(x, 0, x, height());
        }
    }
    void mousePressEvent(QMouseEvent *e) override { pick(e); }
    void mouseMoveEvent(QMouseEvent *e) override { if (e->buttons()) pick(e); }
private:
    void pick(QMouseEvent *e) {
        emit huePicked(qBound(0.0f, float(e->pos().x()) / qMax(1, width()), 0.999f));
    }
};

class ColorPopup : public QWidget {
protected:
    void hideEvent(QHideEvent *e) override {
        g_colorPopupOpen = false;
        QWidget::hideEvent(e);
    }
public:
    Q_OBJECT
public:
    explicit ColorPopup(QWidget *p = nullptr)
        : QWidget(p, Qt::Popup | Qt::FramelessWindowHint) {
        auto *lay = new QVBoxLayout(this);
        lay->setContentsMargins(8, 8, 8, 8);
        lay->setSpacing(6);
        auto *title = new QLabel("Filter by colour", this);
        QFont f = title->font(); f.setBold(true); title->setFont(f);
        lay->addWidget(title);
        auto *grid = new QGridLayout;
        grid->setSpacing(4);
        int i = 0;
        for (auto &entry : colorPalette()) {
            auto *b = new QPushButton(this);
            b->setFixedSize(34, 26);
            b->setToolTip(entry.first);
            if (entry.first == "Transparent")
                b->setStyleSheet("background:qconicalgradient(cx:0.5,cy:0.5,angle:0,"
                                 "stop:0 #fff,stop:0.25 #fff,stop:0.25 #bbb,"
                                 "stop:0.5 #bbb,stop:0.5 #fff,stop:0.75 #fff,"
                                 "stop:0.75 #bbb,stop:1 #bbb);"
                                 "border:1px solid #888;border-radius:4px;");
            else
                b->setStyleSheet(QString("background:%1;border:1px solid #888;border-radius:4px;")
                                     .arg(entry.second.name()));
            QString name = entry.first;
            QColor col = entry.second;
            connect(b, &QPushButton::clicked, this, [this, name, col] {
                emit colorChosen(name == "Transparent" ? 15
                                                       : bucketForColor(col),
                                 name, col);
            });
            grid->addWidget(b, i / 5, i % 5);
            ++i;
        }
        lay->addLayout(grid);
        lay->addWidget(new QLabel("…or pick a hue:", this));
        auto *strip = new HueStrip(this);
        connect(strip, &HueStrip::huePicked, this, [this](float hue) {
            QColor col = QColor::fromHsvF(hue, 0.85f, 0.95f);
            emit colorChosen(qBound(0, int(hue * 12), 11),
                             QString("hue %1°").arg(int(hue * 360)), col);
        });
        lay->addWidget(strip);
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel("At least", this));
        m_amount = new QSlider(Qt::Horizontal, this);
        m_amount->setRange(3, 60);
        m_amount->setValue(15);
        m_amountLabel = new QLabel("15%", this);
        connect(m_amount, &QSlider::valueChanged, this, [this](int v) {
            m_amountLabel->setText(QString("%1%").arg(v));
            emit amountChanged(v / 100.0f);
        });
        row->addWidget(m_amount);
        row->addWidget(m_amountLabel);
        lay->addLayout(row);
        auto *clear = new QPushButton("Clear colour filter", this);
        connect(clear, &QPushButton::clicked, this, [this] { emit cleared(); hide(); });
        lay->addWidget(clear);
    }
    float amount() const { return m_amount->value() / 100.0f; }
signals:
    void colorChosen(int bucket, const QString &name, const QColor &col);
    void amountChanged(float frac);
    void cleared();
private:
    QSlider *m_amount;
    QLabel *m_amountLabel;
};

// Focus mode (Space): centred object, dark translucent backdrop.
// Image: wheel zoom, drag pan, Shift+drag region -> similarity search.
// Text: scroll + select. PDF: scroll pages. Video: controls + speed.
class PhotonHighlighter : public QSyntaxHighlighter {
public:
    bool dark = true;
    using QSyntaxHighlighter::QSyntaxHighlighter;
protected:
    void highlightBlock(const QString &text) override {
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
};
// Multi-select Space focus: infini pan/zoom canvas. Grid mode is
// justified rect-packed rows (selection order, no gaps beyond a
// hairline); Overlap mode stacks every item in one box and a
// bottom slider crossfades between neighbours. Videos play
// (muted, capped) in grid; in overlap the current pair plays and
// frames are painted with opacity for the fade. Rest: poster.
class MultiFocusCanvas : public QWidget {
    Q_OBJECT
public:
    explicit MultiFocusCanvas(QWidget *p = nullptr) : QWidget(p) {
        setMouseTracking(true);
        m_timer.setInterval(33);
        connect(&m_timer, &QTimer::timeout, this, [this] {
            if (m_overlap && isVisible()) update();
        });
    }
    void setItems(const QVector<Entry> &entries) {
        clearItems();
        const quint64 gen = ++m_gen;
        int n = qMin(int(entries.size()), 256);
        int maxDim = n <= 12 ? 1600 : n <= 48 ? 768 : 384;
        for (int i = 0; i < n; ++i) {
            Item it;
            it.e = entries[i];
            if (!it.e.thumb.isNull()) it.img = it.e.thumb.toImage();
            m_items.push_back(it);
            const QString path = it.e.path;
            const Kind kind = it.e.kind;
            auto *w = new QFutureWatcher<QImage>(this);
            connect(w, &QFutureWatcher<QImage>::finished, this,
                    [this, w, gen, i] {
                QImage img = w->result(); w->deleteLater();
                if (gen != m_gen || i >= m_items.size()) return;
                if (!img.isNull()) {
                    m_items[i].img = img;
                    layout();
                    if (!m_userMoved) fit();
                    layoutMpv();
                    update();
                }
            });
            w->setFuture(QtConcurrent::run(loadPool(), [path, kind, maxDim] {
                if (kind == Kind::Image) return decodeImage(path, maxDim);
                if (kind == Kind::Video || kind == Kind::Audio)
                    return makeVideoPoster(path);
                if (kind == Kind::Pdf) return makePdfThumb(path, 768);
                QImage img = decodeImage(path, maxDim);
                if (img.isNull()) img = makeArchiveThumb(path, QSize(768, 576));
                return img;
            }));
        }
        m_overlap = false;
        m_fade = 0;
        m_userMoved = false;
        layout();
        fit();
        layoutMpv();
        update();
    }
    void clearItems() {
        ++m_gen;
        m_timer.stop();
        for (auto &it : m_items)
            if (it.mpv) { it.mpv->stop(); delete it.mpv; it.mpv = nullptr; }
        m_items.clear();
    }
    int count() const { return m_items.size(); }
    bool overlap() const { return m_overlap; }
    double fadePos() const { return m_fade; }
    double zoom() const { return m_zoom; }
    QRectF itemRect(int i) const {
        return i >= 0 && i < m_items.size() ? m_items[i].rect : QRectF();
    }
    void setOverlap(bool on) {
        if (m_overlap == on) return;
        m_overlap = on;
        m_userMoved = false;
        fit();
        layoutMpv();
        if (on) m_timer.start(); else m_timer.stop();
        update();
    }
    void setFade(double pos) {
        m_fade = qBound(0.0, pos, double(qMax(0, int(m_items.size()) - 1)));
        layoutMpv();
        update();
    }
    void fit() {
        if (width() <= 0 || height() <= 0) return;
        QRectF b = m_overlap ? QRectF(0, 0, 1600, 1000) : m_bounds;
        if (b.isEmpty()) return;
        m_zoom = qMin(width() / b.width(), height() / b.height()) * 0.98;
        m_pan = QPointF(width() / 2.0, height() / 2.0) -
                b.center() * m_zoom;
    }
protected:
    void resizeEvent(QResizeEvent *) override {
        if (!m_userMoved) fit();
        layoutMpv();
    }
    void wheelEvent(QWheelEvent *e) override {
        double old = m_zoom;
        m_zoom = qBound(0.01, m_zoom * (e->angleDelta().y() > 0 ? 1.15 : 0.87),
                        20.0);
        QPointF cur = e->position();
        m_pan = cur - (cur - m_pan) * (m_zoom / old); // cursor anchored
        m_userMoved = true;
        layoutMpv();
        update();
        e->accept();
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton) {
            m_dragging = true;
            m_dragStart = e->pos();
            m_panStart = m_pan;
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (!m_dragging) return;
        m_pan = m_panStart + (e->pos() - m_dragStart);
        m_userMoved = true;
        layoutMpv();
        update();
    }
    void mouseReleaseEvent(QMouseEvent *) override { m_dragging = false; }
    void mouseDoubleClickEvent(QMouseEvent *) override {
        m_userMoved = false;
        fit();
        layoutMpv();
        update();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        if (m_overlap) {
            int i = qBound(0, int(m_fade), qMax(0, int(m_items.size()) - 1));
            double frac = m_fade - i;
            paintItem(p, i, 1.0);
            if (frac > 0.001 && i + 1 < m_items.size())
                paintItem(p, i + 1, frac);
            return;
        }
        for (int i = 0; i < m_items.size(); ++i) {
            // Playing videos paint themselves as child widgets.
            if (m_items[i].mpv && m_items[i].mpv->isVisible()) continue;
            paintItem(p, i, 1.0);
        }
    }
private:
    struct Item {
        Entry e;
        QImage img;
        QRectF rect;
        MpvWidget *mpv = nullptr;
    };
    static QThreadPool *loadPool() {
        static QThreadPool *pool = [] {
            auto *pl = new QThreadPool;
            pl->setMaxThreadCount(4);
            return pl;
        }();
        return pool;
    }
    double aspect(const Item &it) const {
        if (!it.img.isNull() && it.img.height() > 0)
            return double(it.img.width()) / it.img.height();
        return 4.0 / 3.0;
    }
    // Justified rows: pack at a target height, scale each full
    // row to exactly the layout width (rect-packed, no gaps).
    void layout() {
        const double W = 1600.0, gap = 8.0;
        double totalArea = 0;
        for (const auto &it : m_items) totalArea += aspect(it);
        // Row height so packed bounds aspect ~= canvas aspect:
        // a tall narrow stack wastes both sides of the window.
        double viewAspect = height() > 0 ? double(width()) / height() : 1.6;
        double targetH = m_items.isEmpty() ? 400
            : qBound(80.0,
                     std::sqrt(W * (W / qMax(0.5, viewAspect)) /
                               qMax(1.0, totalArea)),
                     700.0);
        double x = 0, y = 0;
        int rowStart = 0;
        double rowAspect = 0;
        auto flushRow = [&](int end, bool last) {
            if (end <= rowStart) return;
            double avail = W - gap * (end - rowStart - 1);
            double h = last ? qMin(targetH, avail / rowAspect)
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
            double w = aspect(m_items[i]) * targetH;
            if (x > 0 && x + w > W) flushRow(i, false);
            x += w + gap;
            rowAspect += aspect(m_items[i]);
        }
        flushRow(int(m_items.size()), true);
        m_bounds = QRectF(0, 0, W, qMax(0.0, y - gap));
    }
    QRectF screenRect(const Item &it) const {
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
    QImage itemImage(Item &it) {
        if (it.e.kind == Kind::Video && it.mpv && it.mpv->hasFrame())
            return it.mpv->currentFrame();
        return it.img;
    }
    void paintItem(QPainter &p, int i, double opacity) {
        if (i < 0 || i >= m_items.size()) return;
        Item &it = m_items[i];
        QRectF r = screenRect(it);
        if (!r.intersects(rect())) return;
        p.setOpacity(opacity);
        QImage img = itemImage(it);
        if (!img.isNull()) {
            // Visible crop only, sampled from source (zoom-safe).
            QRectF vis = r.intersected(rect());
            double sx = img.width() / r.width();
            double sy = img.height() / r.height();
            QRectF src((vis.x() - r.x()) * sx, (vis.y() - r.y()) * sy,
                       vis.width() * sx, vis.height() * sy);
            p.drawImage(vis, img, src);
        } else {
            p.fillRect(r, QColor(40, 40, 46));
            p.setPen(Qt::white);
            p.drawText(r, Qt::AlignCenter, it.e.name);
        }
        if (it.e.kind == Kind::Video &&
            !(it.mpv && it.mpv->isVisible())) {
            p.setPen(Qt::white);
            QFont f = p.font();
            f.setPixelSize(qBound(14, int(r.height() / 6), 64));
            p.setFont(f);
            p.drawText(r, Qt::AlignCenter, "▶");
        }
        p.setOpacity(1.0);
    }
    MpvWidget *ensureVideo(Item &it) {
        if (!it.mpv) {
            it.mpv = new MpvWidget(this);
            it.mpv->setAttribute(Qt::WA_TransparentForMouseEvents);
            it.mpv->setMuted(true); // multi: never a chorus
            it.mpv->playFile(it.e.path);
        }
        return it.mpv;
    }
    void layoutMpv() {
        int playing = 0;
        int cur = qBound(0, int(m_fade), qMax(0, int(m_items.size()) - 1));
        for (int i = 0; i < m_items.size(); ++i) {
            Item &it = m_items[i];
            if (it.e.kind != Kind::Video) continue;
            QRectF r = screenRect(it);
            bool want = false;
            if (m_overlap)
                want = (i == cur || i == cur + 1);
            else
                want = r.intersects(rect()) && playing < 6;
            if (want) {
                ++playing;
                MpvWidget *m = ensureVideo(it);
                m->setPaused(false);
                if (m_overlap) {
                    m->hide(); // frames painted with fade opacity
                } else {
                    m->setGeometry(r.toRect());
                    m->show();
                    m->raise();
                }
            } else if (it.mpv) {
                it.mpv->setPaused(true);
                it.mpv->hide();
            }
        }
    }
    QVector<Item> m_items;
    QRectF m_bounds;
    double m_zoom = 1.0, m_fade = 0;
    QPointF m_pan, m_panStart;
    QPoint m_dragStart;
    bool m_overlap = false, m_dragging = false, m_userMoved = false;
    quint64 m_gen = 0;
    QTimer m_timer;
};

class FocusOverlay : public QWidget {
    Q_OBJECT
public:
    explicit FocusOverlay(QWidget *p = nullptr) : QWidget(p) {
        setAttribute(Qt::WA_StyledBackground);
        // Scoped: unscoped background cascaded into child QMenus
        // (transparent over dark backdrop + black text).
        setStyleSheet("FocusOverlay{background: transparent;}");
        auto *lay = new QVBoxLayout(this);
        lay->setContentsMargins(12, 8, 12, 8);
        auto *titleRow = new QHBoxLayout();
        m_title = new QLabel(this);
        m_title->setStyleSheet("color: white; font-size: 15px;");
        titleRow->addWidget(m_title);
        titleRow->addStretch(1);
        m_gridBtn = new QPushButton("Grid", this);
        m_overlapBtn = new QPushButton("Overlap", this);
        for (QPushButton *b : {m_gridBtn, m_overlapBtn}) {
            b->setCheckable(true);
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet(
                "color:white;background:#333;border-radius:4px;"
                "padding:4px 12px;"
                ":checked{background:#2a6db0;color:white;}");
            b->hide();
            titleRow->addWidget(b);
        }
        m_gridBtn->setChecked(true);
        connect(m_gridBtn, &QPushButton::clicked, this,
                [this] { setMultiOverlap(false); });
        connect(m_overlapBtn, &QPushButton::clicked, this,
                [this] { setMultiOverlap(true); });
        lay->addLayout(titleRow);
        m_stack = new QStackedWidget(this);
        m_stack->setStyleSheet("QStackedWidget{background: transparent;}");
        lay->addWidget(m_stack, 1);
        m_zoomLabel = new QLabel(this);
        m_zoomLabel->setStyleSheet("color:white;background:rgba(0,0,0,140);"
                                    "border-radius:6px;padding:2px 8px;");
        m_zoomLabel->hide();
        m_hint = new QLabel(this);
        m_hint->setStyleSheet("color: #aaa;");
        lay->addWidget(m_hint);
        // image page
        m_selBox = new QWidget(this);
        m_selBox->setStyleSheet("background: rgba(80,200,255,40);"
                                "border: 2px solid rgb(80,200,255);");
        m_selBox->hide();
        m_imageLabel = new QLabel(this);
        m_imageLabel->setAlignment(Qt::AlignCenter);
        // No checkerboard fill: its tiling over the blurred backdrop
        // read as a glitchy texture (video page has none and looks
        // right). Transparent: backdrop shows through alpha.
        m_imageLabel->setMouseTracking(true);
        m_stack->addWidget(m_imageLabel);
        // text page
        m_text = new QTextEdit(this);
        m_text->setReadOnly(true);
        m_text->setStyleSheet("background:#1a1a1e;color:#e8e8e8;font-family:monospace;");
        m_text->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                        Qt::TextSelectableByKeyboard);
        m_text->installEventFilter(this); // Space exits; wheel scrolls natively
        m_highlighter = new PhotonHighlighter(m_text->document());
        m_stack->addWidget(m_text);
        // pdf page: one page at a time
        auto *pdfPage = new QWidget(this);
        auto *play2 = new QVBoxLayout(pdfPage);
        play2->setContentsMargins(0, 0, 0, 0);
        m_pdfLabel = new QLabel(this);
        m_pdfLabel->setAlignment(Qt::AlignCenter);
        m_pdfLabel->setMouseTracking(true);
        m_pdfLabel->installEventFilter(this);
        play2->addWidget(m_pdfLabel, 1);
        auto *pdfBar = new QHBoxLayout();
        pdfBar->addStretch(1);
        m_pdfPrev = new QPushButton("◀", this);
        m_pdfNext = new QPushButton("▶", this);
        m_pdfCount = new QLabel(this);
        m_pdfCount->setStyleSheet("color:white;");
        for (QPushButton *b : {m_pdfPrev, m_pdfNext}) {
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet("color:white;background:#333;border-radius:4px;padding:4px 12px;");
        }
        connect(m_pdfPrev, &QPushButton::clicked, this, [this] { pdfGo(m_pdfPage - 1); });
        connect(m_pdfNext, &QPushButton::clicked, this, [this] { pdfGo(m_pdfPage + 1); });
        pdfBar->addWidget(m_pdfPrev);
        pdfBar->addWidget(m_pdfCount);
        pdfBar->addWidget(m_pdfNext);
        pdfBar->addStretch(1);
        play2->addLayout(pdfBar);
        m_stack->addWidget(pdfPage);
        // video page
        auto *videoPage = new QWidget(this);
        auto *vlay = new QVBoxLayout(videoPage);
        m_mpv = new MpvWidget(this);
        m_mpv->installEventFilter(this);
        vlay->addWidget(m_mpv, 1);
        auto *controls = new QHBoxLayout();
        auto *playBtn = new QPushButton("⏯", this);
        playBtn->setStyleSheet("color:white;background:#333;border-radius:4px;padding:4px 10px;");
        connect(playBtn, &QPushButton::clicked, this, [this] { m_mpv->togglePause(); });
        controls->addWidget(playBtn);
        m_seek = new QSlider(Qt::Horizontal, this);
        m_seek->setRange(0, 1000);
        connect(m_seek, &QSlider::sliderMoved, this, [this](int v) {
            if (m_dur > 0) m_mpv->seekFraction(v / 1000.0);
        });
        controls->addWidget(m_seek, 1);
        auto *speed = new QComboBox(this);
        speed->addItems({"0.25×", "0.5×", "1×", "1.5×", "2×", "4×"});
        speed->setCurrentIndex(2);
        connect(speed, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_mpv->setSpeed(QVector<double>{0.25, 0.5, 1, 1.5, 2, 4}[i]);
        });
        controls->addWidget(speed);
        auto *areaBtn = new QPushButton("Search area…", this);
        areaBtn->setStyleSheet("color:white;background:#333;border-radius:4px;padding:4px 10px;");
        speed->setStyleSheet("color:white;background:#333;");
        connect(areaBtn, &QPushButton::clicked, this, [this] {
            emit cropSearchRequested(m_path);
            closeFocus();
        });
        controls->addWidget(areaBtn);
        vlay->addLayout(controls);
        for (QWidget *w : videoPage->findChildren<QWidget *>())
            w->setFocusPolicy(Qt::NoFocus);
        m_stack->addWidget(videoPage);
        connect(m_mpv, &MpvWidget::positionChanged, this, [this](double pos, double dur) {
            m_dur = dur;
            if (dur > 0 && !m_seek->isSliderDown())
                m_seek->setValue(int(pos / dur * 1000));
        });
        // multi-select page (index 4) + overlap fade slider
        m_multi = new MultiFocusCanvas(this);
        m_stack->addWidget(m_multi);
        m_fadeSlider = new QSlider(Qt::Horizontal, this);
        m_fadeSlider->setObjectName("multiFade");
        m_fadeSlider->setFocusPolicy(Qt::NoFocus);
        m_fadeSlider->hide();
        connect(m_fadeSlider, &QSlider::valueChanged, this, [this](int v) {
            m_multi->setFade(v / 100.0);
        });
        lay->addWidget(m_fadeSlider);
        hide();
    }
    void openFocus(const Entry &e) {
        ++m_loadGen;
        if (m_multi) m_multi->clearItems();
        if (m_gridBtn) m_gridBtn->hide();
        if (m_overlapBtn) m_overlapBtn->hide();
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
            m_highlighter->dark = dark;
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
                        m_text->setPlainText(text);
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
    void setMultiOverlap(bool on) {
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
    bool multiOpen() const {
        return isVisible() && m_stack->currentIndex() == 4;
    }
    MultiFocusCanvas *multiCanvas() const { return m_multi; }
    void openMulti(const QVector<Entry> &entries) {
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
    void applyTransform() {
        renderImage();
        m_mpv->setTransform(m_flipH, m_flipV, m_rot / 90, m_invert);
    }
    bool eventFilter(QObject *o, QEvent *e) override {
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
            m_zoomLabel->setText(QString("%1%").arg(int(m_zoom * 100)));
            m_zoomLabel->adjustSize();
            m_zoomLabel->move(width() - m_zoomLabel->width() - 16, 40);
            m_zoomLabel->show(); m_zoomLabel->raise();
            return true;
        }
        if (o == m_text && e->type() == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(e);
            if (ke->key() == Qt::Key_Space) { closeFocus(); return true; }
        }
        return QWidget::eventFilter(o, e);
    }
    void closeFocus() {
        g_focusOpen = false;
        ++m_loadGen;
        hide(); // vanish first; mpv stop after, off the close path
        if (m_multi) m_multi->clearItems();
        QTimer::singleShot(0, this, [this] { m_mpv->stop(); });
        emit closed();
    }
    bool isOpen() const { return isVisible(); }
signals:
    void closed();
    void cropSearchRequested(const QString &path);
    void regionSearch(const QImage &region, const QString &path);
protected:
    void keyPressEvent(QKeyEvent *e) override {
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
    void wheelEvent(QWheelEvent *e) override {
        if (m_stack->currentIndex() != 0) { QWidget::wheelEvent(e); return; }
        double old = m_zoom;
        m_zoom = qBound(0.1, m_zoom * (e->angleDelta().y() > 0 ? 1.15 : 0.87), 20.0);
        // Zoom centred on cursor, not image centre.
        QPointF c = QPointF(m_imageLabel->mapTo(this, QPoint(0, 0))) +
                    QPointF(m_imageLabel->width() / 2.0, m_imageLabel->height() / 2.0);
        QPointF cur = e->position();
        m_pan = (cur - c - (cur - c - QPointF(m_pan)) * (m_zoom / old)).toPoint();
        renderImage();
    }
    void mousePressEvent(QMouseEvent *e) override {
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
    void contextMenuEvent(QContextMenuEvent *e) override {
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
    QString sendTempPng(const QImage &img) {
        QString f = QDir::tempPath() + "/photon-send-" +
            QString::number(QCoreApplication::applicationPid()) + "-" +
            QString::number(QDateTime::currentMSecsSinceEpoch()) + ".png";
        return img.save(f, "PNG") ? f : QString();
    }
    void reverseSearch(const QString &engine, const QString &file) {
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
    void addSendTo(QMenu *menu, const QString &path, const QImage &img) {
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
    void showImageMenu(const QPoint &globalPos) {
        QMenu menu(this);
        // Video: send current frame; image: the file itself.
        QImage frame = m_mpv && m_mpv->isVisible()
                           ? m_mpv->currentFrame() : QImage();
        addSendTo(&menu, m_path, frame);
        menu.exec(globalPos);
    }
    void showSelMenu(const QPoint &globalPos) {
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
    void updateSelBox() {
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
    void mouseMoveEvent(QMouseEvent *e) override {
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
    bool videoSelGeometry(QImage &frame, QRect &dest) {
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
    void finishSel(const QRect &r, const QImage &srcImg,
                   QSize shown, QPoint origin) {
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
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (!m_selecting) return;
        m_selecting = false;
        // Just show the box; right-click it for Search/Copy.
        finishSel(QRect(m_selStart, e->pos()).normalized(),
                  m_xformImg.isNull() ? m_img : m_xformImg,
                  m_shownSize, m_shownOrigin);
    }
    void paintEvent(QPaintEvent *e) override {
        QPainter bg(this);
        if (!m_backdrop.isNull()) {
            bg.setRenderHint(QPainter::SmoothPixmapTransform);
            bg.drawPixmap(rect(), m_backdrop);
        }
        bg.fillRect(rect(), QColor(10, 10, 14, 170));
        QWidget::paintEvent(e);
        if (m_selecting) {
            QPainter p(this);
            p.setPen(QPen(QColor(80, 200, 255), 2));
            p.drawRect(QRect(m_selStart, m_selCur).normalized());
        }
    }
    void resizeEvent(QResizeEvent *) override { renderImage(); pdfRender(); }
private:
    void pdfUpdateCount() {
        m_pdfCount->setText(m_pdfTotal > 0
            ? QString("%1/%2").arg(m_pdfPage).arg(m_pdfTotal)
            : QString("%1/?").arg(m_pdfPage));
        m_pdfPrev->setEnabled(m_pdfPage > 1);
        m_pdfNext->setEnabled(m_pdfTotal == 0 || m_pdfPage < m_pdfTotal);
    }
    void pdfGo(int page) {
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
    void pdfPrefetch() {
        if (m_pdfPage > 1) pdfRequest(m_pdfPage - 1, false);
        if (m_pdfTotal == 0 || m_pdfPage < m_pdfTotal) pdfRequest(m_pdfPage + 1, false);
    }
    static QThreadPool *pdfPool() {
        static QThreadPool *pool = [] {
            auto *p = new QThreadPool; p->setMaxThreadCount(2); return p;
        }();
        return pool;
    }
    void pdfRequest(int page, bool current) {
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
    static void drawVisibleCrop(QPainter &p, const QImage &src,
                                QSize shown, QPoint origin, QSize avail) {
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
    void pdfRender() {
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
    void renderImage() {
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
        m_zoomLabel->setText(QString("%1%").arg(int(m_zoom * 100)));
        m_zoomLabel->adjustSize();
        m_zoomLabel->move(width() - m_zoomLabel->width() - 16, 40);
        m_zoomLabel->show();
        m_zoomLabel->raise();
        QPixmap canvas(avail);
        canvas.fill(Qt::transparent);
        QPainter p(&canvas);
        QPoint origin((avail.width() - shown.width()) / 2 + m_pan.x(),
                      (avail.height() - shown.height()) / 2 + m_pan.y());
        m_shownOrigin = m_imageLabel->mapTo(this, origin);
        drawVisibleCrop(p, m_xformImg, shown, origin, avail);
        m_imageLabel->setPixmap(canvas);
        updateSelBox();
    }
    QLabel *m_title, *m_hint, *m_imageLabel;
    QPushButton *m_gridBtn = nullptr, *m_overlapBtn = nullptr;
    MultiFocusCanvas *m_multi = nullptr;
    QSlider *m_fadeSlider = nullptr;
    QWidget *m_selBox = nullptr;
    QLabel *m_zoomLabel = nullptr;
    int m_rot = 0; bool m_flipH = false, m_flipV = false, m_invert = false;
    QPixmap m_backdrop;
    QPoint m_lastDrag;
    bool m_dragging = false;
    QStackedWidget *m_stack;
    QTextEdit *m_text;
    PhotonHighlighter *m_highlighter = nullptr;
    QLabel *m_pdfLabel = nullptr, *m_pdfCount = nullptr;
    QPushButton *m_pdfPrev = nullptr, *m_pdfNext = nullptr;
    int m_pdfPage = 1, m_pdfTotal = 0;
    double m_pdfZoom = 1.0;
    QPoint m_pdfPan, m_pdfPanStart, m_pdfDrag;
    bool m_pdfDragging = false;
    QImage m_pdfImg;
    int m_pdfImgPage = 0; // page m_pdfImg actually shows (0 = thumb)
    QMap<int, QImage> m_pdfCache;    // hi-res
    QMap<int, QImage> m_pdfCacheLo;  // fast first pass
    QSet<int> m_pdfInFlight;         // page*2 + (hi?1:0)
    MpvWidget *m_mpv;
    QSlider *m_seek;
    double m_dur = 0, m_zoom = 1.0;
    QImage m_img;
    QString m_path;
    QPoint m_pan, m_panStart, m_dragStart, m_selStart, m_selCur, m_shownOrigin;
    QSize m_shownSize;
    bool m_selecting = false;
    bool m_hasSel = false;
    QRect m_selRect, m_selSrcRect;
    QImage m_selRegion;
    QImage m_selSrcImg; // image or paused video frame, as shown
    quint64 m_loadGen = 0;
    qint64 m_renderImgKey = -1;
    int m_renderRot = 0;
    bool m_renderFlipH = false, m_renderFlipV = false, m_renderInvert = false;
    QImage m_xformImg; // flip/rot/invert applied once, cropped per paint
};

// ---------------------------------------------------------------- main window
class MainWindow : public QMainWindow {
    Q_OBJECT
protected:
    void changeEvent(QEvent *e) override {
        QMainWindow::changeEvent(e);
        if (e->type() == QEvent::ActivationChange)
            forEachView([](FileView *fv) { fv->revalidate(); });
    }
public:
    void hoverFile(const QString &path) { view()->hoverPath(path); }
    FocusOverlay *ensureFocusOverlay() {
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
                if (view()) view()->setFocus();
            });
        }
        return m_focus;
    }
    void focusFile(const QString &path) {
        Entry e; e.path = path; e.name = QFileInfo(path).fileName();
        e.kind = kindOf(e.name, false);
        ensureFocusOverlay()->openFocus(e);
    }
    FocusOverlay *focusOverlay() const { return m_focus; }
    // Palette above its button, clamped inside the app window
    // (button sits at the pane's right edge: unclamped it stuck
    // out of the window/screen and got cut off).
    ColorPopup *ensureColorPopup() {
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
    TerminalPanel *ensureTerminal() {
        if (!m_terminal) {
            m_terminal = new TerminalPanel(this);
            m_terminal->setMinimumHeight(180);
            m_vsplit->addWidget(m_terminal);
            m_vsplit->setStretchFactor(0, 1);
        }
        return m_terminal;
    }
    void showColorPopup(QWidget *anchor) {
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
    void clearColorFilter() {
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
    static QString resolveGoToFolder(QString input, QString *error = nullptr) {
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
    bool goToFolderPath(const QString &input, FileView *target = nullptr) {
        QString err;
        QString dest = resolveGoToFolder(input, &err);
        if (dest.isEmpty()) { QMessageBox::warning(this, "Photon", err); return false; }
        FileView *v = target ? target : view();
        m_activeTabs = (m_tabs->indexOf(v) >= 0) ? m_tabs : m_tabs2;
        m_activeTabs->setCurrentWidget(v);
        v->navigate(dest);
        v->setFocus();
        syncChrome();
        return true;
    }
    void showGoToFolder(FileView *target = nullptr) {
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
    void navigatePlace(const QString &path, FileView *v, QTabWidget *tw) {
        m_activeTabs = tw;
        if (path == "photon://pinboard") {
            addTab(QDir::homePath(), tw);
            if (view()) view()->openPinboard();
        } else if (QGuiApplication::keyboardModifiers() & Qt::ControlModifier) {
            addTab(path, tw);
        } else if (v && !v->pinboardName().isEmpty()) {
            addTab(path, tw);
        } else if (v) {
            tw->setCurrentWidget(v);
            v->navigate(path);
            v->setFocus();
        }
        syncChrome();
    }
    // Breadcrumb replacement: ancestors root->current in the tab
    // menu. Ctrl+click opens a new tab (Places precedent, via
    // navigatePlace). Current folder checked + disabled.
    QMenu *buildPathMenu(FileView *v, QTabWidget *tw, QWidget *parent) {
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
    QMenu *buildPlacesMenu(FileView *v, QTabWidget *tw, QWidget *parent) {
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
    explicit MainWindow(const QString &startDir) {
        setWindowTitle("Photon");
        resize(1280, 820);
        QSettings &settings = appSettings();
        g_sidecarEnabled = settings.value("sidecar", true).toBool();
        g_soundEnabled = settings.value("sound", false).toBool();
        g_iconsEnabled = settings.value("iconsEnabled", true).toBool();
        g_fillWidth = settings.value("fillWidth", true).toBool();
        g_previewDim = settings.value("previewDim", true).toBool();
        g_altScrubSpeed = qBound(0.1, settings.value("altScrubSpeed", 0.5).toDouble(), 3.0);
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
        m_showHiddenFiles = settings.value("showHiddenFiles",
            settings.value("showHidden", false)).toBool();
        m_showHiddenFolders = settings.value("showHiddenFolders",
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
            if (auto *v = qobject_cast<FileView *>(m_tabs->currentWidget()))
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
        m_paneSplit = new QSplitter(Qt::Horizontal, this);
        m_paneSplit->setHandleWidth(3);
        m_paneSplit->addWidget(m_tabs);
        m_paneSplit->addWidget(m_tabs2);

        auto *vsplit = new QSplitter(Qt::Vertical, this);
        m_vsplit = vsplit;
        vsplit->addWidget(m_paneSplit);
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
    bool restoreSession() {
        QSettings &settings = appSettings();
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
            if (sizes.size() == 2 && sizes[0] > 0 && sizes[1] > 0)
                m_paneSplit->setSizes(sizes);
        }
        m_activeTabs = m_tabs;
        syncChrome();
        return true;
    }
    void saveSession() {
        QSettings &settings = appSettings();
        settings.setAtomicSyncRequired(false); // close path: no fsync dance
        auto dirsOf = [](QTabWidget *tw) {
            QStringList out;
            for (int i = 0; i < tw->count(); ++i)
                if (auto *v = qobject_cast<FileView *>(tw->widget(i));
                    v && !v->dir().isEmpty())
                    out << v->dir();
            return out;
        };
        settings.setValue("session/left", dirsOf(m_tabs));
        settings.setValue("session/leftIdx", m_tabs->currentIndex());
        // isHidden, not isVisible: closeEvent hides the window first,
        // making every child "invisible" and saving split as empty.
        settings.setValue("session/right", m_tabs2->isHidden() ? QStringList() : dirsOf(m_tabs2));
        settings.setValue("session/rightIdx", m_tabs2->currentIndex());
        if (!m_tabs2->isHidden() && m_paneSplit->sizes().size() == 2)
            settings.setValue("session/splitSizes", QVariant::fromValue(m_paneSplit->sizes()));
        // _Exit bypasses QSettings destructor: without sync() the
        // session (incl. split) never reached disk.
        settings.sync();
    }
    void closeEvent(QCloseEvent *ev) override {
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
    FileView *view() {
        auto *v = static_cast<FileView *>(m_activeTabs->currentWidget());
        if (!v) v = static_cast<FileView *>(m_tabs->currentWidget());
        if (!v) { // all tabs closed: dummy keeps callers safe
            if (!m_dummyView) m_dummyView = new FileView(this);
            v = m_dummyView;
        }
        return v;
    }
    template <typename F> void forEachView(F fn) {
        for (QTabWidget *tw : {m_tabs, m_tabs2})
            for (int i = 0; i < tw->count(); ++i)
                fn(static_cast<FileView *>(tw->widget(i)));
    }
    // Models are the RAM: DINO-B ~347MB + CLIP vision ~143MB + text
    // ~254MB (already unloaded after labels) + SFace ~38MB + ORT
    // arenas. Unload when indexing off, or 5 min after last inference;
    // sessions reload lazily on next index/query/similarity/face use.
    void maybeUnloadModels() {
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
    static QColor tabColorFor(const QString &path) {
        if (path.startsWith("📌")) return QColor(255, 80, 180);
        if (FileView::isInTrash(path)) return QColor(230, 40, 40);
        return QColor();
    }
    // Drag-over tab glow: name yellow while hovered, restored after.
    QTabWidget *m_dragGlowTabs = nullptr;
    int m_dragGlowIndex = -1;
    QColor m_dragGlowSaved;
    void setDragTabGlow(QTabWidget *tw, int idx) {
        if (m_dragGlowTabs == tw && m_dragGlowIndex == idx) return;
        clearDragTabGlow();
        if (!tw || idx < 0) return;
        m_dragGlowTabs = tw; m_dragGlowIndex = idx;
        m_dragGlowSaved = tw->tabBar()->tabTextColor(idx);
        tw->tabBar()->setTabTextColor(idx, QColor(255, 215, 0));
    }
    void clearDragTabGlow() {
        if (m_dragGlowTabs && m_dragGlowIndex >= 0 &&
            m_dragGlowIndex < m_dragGlowTabs->count())
            m_dragGlowTabs->tabBar()->setTabTextColor(m_dragGlowIndex,
                                                      m_dragGlowSaved);
        m_dragGlowTabs = nullptr; m_dragGlowIndex = -1;
    }
    // Custom × per tab: Breeze's close button slides/fades on tab
    // swap while everything else snaps. Ours is instant, semi-
    // translucent, red circle on hover (Dolphin-style).
    void ensureCloseButtons(QTabWidget *tw) {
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
    void setupTabWidget(QTabWidget *tw) {
        tw->setTabsClosable(true);
        tw->setMovable(true);
        tw->tabBar()->setAcceptDrops(true); // drop files onto a tab
        tw->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
        tw->tabBar()->installEventFilter(this);
        connect(tw->tabBar(), &QTabBar::tabBarClicked, this, [this, tw](int idx) {
            m_activeTabs = tw;
            if (auto *v = qobject_cast<FileView *>(tw->widget(idx))) v->setFocus();
            syncChrome();
        });
        connect(tw->tabBar(), &QWidget::customContextMenuRequested, this, [this, tw](const QPoint &pos) {
            int idx = tw->tabBar()->tabAt(pos);
            if (idx < 0) return;
            auto *v = qobject_cast<FileView *>(tw->widget(idx));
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
            menu.addAction(tw == m_tabs ? "Split: move tab to right pane"
                                         : "Move tab to left pane",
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
            closeViewAsync(w);
            if (tw->count() == 0) {
                if (tw == m_tabs2) { m_tabs2->hide(); m_activeTabs = m_tabs; }
                syncChrome(); // zero tabs is allowed
            }
        });
        connect(tw, &QTabWidget::currentChanged, this, [this, tw] {
            if (tw->currentWidget()) {
                m_activeTabs = tw; syncChrome();
                if (auto *v = static_cast<FileView *>(tw->currentWidget()))
                    v->queueEmbeddings();
            }
        });
    }
    void moveTabToOtherPane(QTabWidget *from, int idx) {
        if (idx < 0 || idx >= from->count()) return;
        QTabWidget *to = (from == m_tabs) ? m_tabs2 : m_tabs;
        QWidget *w = from->widget(idx);
        QString label = from->tabText(idx);
        if (from->count() == 1 && to->count() == 0) {
            // Only tab anywhere: duplicate it into the other pane instead.
            addTab(static_cast<FileView *>(w)->dir(), to);
        } else {
            QColor tc = from->tabBar()->tabTextColor(idx);
            from->removeTab(idx);
            int i = to->addTab(w, label);
            to->tabBar()->setTabTextColor(i, tc);
            to->setCurrentIndex(i);
        }
        to->show();
        m_activeTabs = to;
        if (from == m_tabs2 && from->count() == 0) from->hide();
        m_paneSplit->setSizes({width() / 2, width() / 2});
        syncChrome();
    }
    void refreshMemory() {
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
                auto *v = qobject_cast<FileView *>(tw->widget(i));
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
    void toggleSplit() {
        // Preserve scrollbar place (top entry) across the width
        // change, both ways; a fresh right pane inherits it too.
        QHash<FileView *, FileView::ScrollAnchor> anchors;
        forEachView([&](FileView *fv) {
            anchors[fv] = fv->scrollAnchor();
        });
        auto restore = [this, anchors] {
            for (auto it = anchors.begin(); it != anchors.end(); ++it)
                it.key()->restoreScrollAnchor(it.value());
        };
        if (m_tabs2->isHidden()) {
            FileView *src = view();
            auto srcAnchor = src ? src->scrollAnchor()
                                 : FileView::ScrollAnchor();
            m_tabs2->show();
            if (m_tabs2->count() == 0 && src) {
                FileView *nv = addTab(src->dir(), m_tabs2);
                if (nv) nv->restoreScrollAnchor(srcAnchor);
            }
            m_paneSplit->setSizes({width() / 2, width() / 2});
            syncChrome(); // split button checked (Ctrl+\ path too)
        } else {
            while (m_tabs2->count() > 0) {
                QWidget *w = m_tabs2->widget(0);
                QString label = m_tabs2->tabText(0);
                m_tabs2->removeTab(0);
                m_tabs->addTab(w, label);
            }
            m_tabs2->hide();
            if (m_filterEdit2) m_filterEdit2->hide();
            m_activeTabs = m_tabs;
            syncChrome();
        }
        restore();
        QTimer::singleShot(0, this, restore); // after splitter layout
    }
    bool handlePaneEvent(QObject *obj, QEvent *ev) {
        // Dragging a tab down into the viewer splits: tab moves to other pane.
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
                    auto *v = idx >= 0 ? qobject_cast<FileView *>(
                                             tw->widget(idx)) : nullptr;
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
                } else if (ev->type() == QEvent::MouseButtonRelease && m_tabDragSource == tw) {
                    auto *me = static_cast<QMouseEvent *>(ev);
                    if (m_tabDragIndex >= 0 && me->pos().y() > tw->tabBar()->height() + 50) {
                        int idx = m_tabDragIndex;
                        m_tabDragIndex = -1; m_tabDragSource = nullptr;
                        moveTabToOtherPane(tw, idx);
                        return true;
                    }
                    m_tabDragIndex = -1; m_tabDragSource = nullptr;
                }
            }
        }
        if (ev->type() == QEvent::MouseButtonPress) {
            for (QWidget *w = qobject_cast<QWidget *>(obj); w; w = w->parentWidget())
                if (auto *v = qobject_cast<FileView *>(w)) {
                    m_activeTabs = (m_tabs->indexOf(v) >= 0) ? m_tabs : m_tabs2;
                    syncChrome();
                    break;
                }
        }
        return false;
    }
    void closeViewAsync(QWidget *w) {
        auto *v = static_cast<FileView *>(w);
        v->prepareClose();
        v->hide();
        v->setParent(this);
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [timer, v] {
            if (v->poolsIdle()) { timer->stop(); timer->deleteLater(); v->deleteLater(); }
        });
        timer->start(100);
    }
    FileView *addTab(const QString &dir, QTabWidget *tw = nullptr) {
        if (!tw) tw = m_activeTabs;
        auto *v = new FileView(this);
        v->setGridMode(m_grid);
        v->m_showHiddenFiles = m_showHiddenFiles;
        v->m_showHiddenFolders = m_showHiddenFolders;
        v->setShowSize(m_showSize);
        v->setHideExt(m_hideExt);
        v->installEventFilter(this);
        int i = tw->addTab(v, FileView::dirDisplayName(dir));
        ensureCloseButtons(tw);
        tw->tabBar()->setTabTextColor(i, tabColorFor(dir));
        connect(v, &FileView::pathChanged, this, [this, v](const QString &p) {
            QTabWidget *owner = (m_tabs->indexOf(v) >= 0) ? m_tabs : m_tabs2;
            int idx = owner->indexOf(v);
            owner->setTabText(idx, FileView::dirDisplayName(p));
            // Full path lives here now (no breadcrumb bar);
            // refreshMemory appends tab-data stats below it.
            owner->tabBar()->setTabToolTip(idx, p);
            if (!(m_dragGlowTabs == owner && m_dragGlowIndex == idx))
                owner->tabBar()->setTabTextColor(idx, tabColorFor(p));
            else m_dragGlowSaved = tabColorFor(p);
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
                [this, v](const QVector<Entry> &entries) {
            v->closePreviewIfAny();
            ensureFocusOverlay()->openMulti(entries);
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
            m_activeTabs = (m_tabs->indexOf(v) >= 0) ? m_tabs : m_tabs2;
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
            int idx = m_tabs->addTab(split, "⧉ Duplicates");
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
    FileView *addVirtualTab(const QVector<Entry> &entries, const QString &label) {
        FileView *v = addTab(QString());
        v->setVirtualEntries(entries, label);
        return v;
    }
private:
    void applyTheme(const QString &name) {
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
public:
    void showSearchPopup() {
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
    static QString titleFolderName(const QString &dir) {
        if (dir == "/") return "/";
        return FileView::dirDisplayName(dir);
    }
    static QString composeTitle(const QStringList &dirs,
                                const QString &ram = QString()) {
        QStringList names;
        for (const QString &d : dirs) names << titleFolderName(d);
        QString t = names.isEmpty() ? QString("Photon")
                                    : names.join(", ") + " — Photon";
        if (!ram.isEmpty()) t += " · RAM " + ram;
        return t;
    }
    void syncChrome() {
        // setStyleSheet repolishes the whole tab subtree; syncChrome
        // runs on every navigate, so only restyle on active-pane flip.
        static QTabWidget *styledActive = nullptr;
        const bool restyle = styledActive != m_activeTabs;
        if (restyle) styledActive = m_activeTabs;
        if (m_splitBtn && m_tabs2) {
            QSignalBlocker b(m_splitBtn);
            m_splitBtn->setChecked(!m_tabs2->isHidden());
        }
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
        if (!view()) return;
        QStringList dirs;
        for (QTabWidget *tw : {m_tabs, m_tabs2}) {
            if (!tw || !tw->isVisible()) continue;
            if (auto *v = static_cast<FileView *>(tw->currentWidget()))
                dirs << v->dir();
        }
        QString title = composeTitle(dirs, m_ramText);
        if (title != windowTitle()) setWindowTitle(title);
        if (dirs.isEmpty() && m_embLabel) m_embLabel->clear();
    }
protected:
    void refreshEmbTooltip() {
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
    bool eventFilter(QObject *obj, QEvent *ev) override {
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
                   !(k->isAutoRepeat() && k->key() == Qt::Key_Space) &&
                   ((FileView::previewOwnerView() &&
                     FileView::previewOwnerView()->previewKey(k->key())) ||
                    view()->previewKey(k->key()))) {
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
private:
    void setIconsEnabled(bool on) {
        g_iconsEnabled = on;
        appSettings().setValue("iconsEnabled", on);
        if (m_iconsBtn) {
            QSignalBlocker b(m_iconsBtn);
            m_iconsBtn->setChecked(on);
            m_iconsBtn->setText("🖼️");
            m_iconsBtn->setToolTip(on ? "Icons (F3)" : "Icons off (F3)");
        }
        if (m_iconsAct) {
            QSignalBlocker b(m_iconsAct);
            m_iconsAct->setChecked(on);
        }
        forEachView([on](FileView *fv) { fv->setIconsEnabled(on); });
    }
    void setHwDecode(bool on) {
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
    void buildMenus() {
        QMenu *file = menuBar()->addMenu("&File");
        QMenu *edit = menuBar()->addMenu("&Edit");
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
            auto *speed = new QSpinBox(video);
            speed->setObjectName("altScrubSpeed");
            speed->setRange(10, 300);
            speed->setSuffix(" %");
            speed->setValue(int(qRound(g_altScrubSpeed * 100)));
            auto *slider = new QSlider(Qt::Horizontal, video);
            slider->setRange(10, 300);
            slider->setValue(speed->value());
            connect(slider, &QSlider::valueChanged, speed,
                    &QSpinBox::setValue);
            connect(speed, &QSpinBox::valueChanged, slider,
                    &QSlider::setValue);
            form->addRow("Alt+scroll scrub speed:", speed);
            form->addRow(slider);
            tabs->addTab(video, "Video");
            lay->addWidget(tabs);
            auto *buttons = new QDialogButtonBox(
                QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
            lay->addWidget(buttons);
            connect(buttons, &QDialogButtonBox::accepted, &dlg,
                    &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dlg,
                    &QDialog::reject);
            if (dlg.exec() == QDialog::Accepted) {
                g_altScrubSpeed = speed->value() / 100.0;
                appSettings().setValue("altScrubSpeed", g_altScrubSpeed);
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
            int i = tw->currentIndex();
            QWidget *w = tw->widget(i);
            tw->removeTab(i);
            delete w;
            if (tw->count() == 0) {
                if (tw == m_tabs2) { m_tabs2->hide(); m_activeTabs = m_tabs; }
                syncChrome();
            }
        });
        file->addAction("Quit", QKeySequence("Ctrl+Q"), this, &QWidget::close);
        edit->addAction("Preview Image Settings…", this, [this] {
            QDialog dlg(this);
            dlg.setWindowTitle("Preview Image Settings");
            auto *form = new QFormLayout(&dlg);
            QSettings &st = appSettings();
            auto *size = new QSpinBox(&dlg);
            size->setRange(64, 512); size->setSuffix(" px");
            size->setValue(st.value("thumbSize", 168).toInt());
            form->addRow("Thumbnail size:", size);
            auto *fmt = new QComboBox(&dlg);
            fmt->addItems({"WEBP", "JPEG", "PNG"});
            fmt->setCurrentText(st.value("thumbFormat", "WEBP").toString());
            form->addRow("Format:", fmt);
            auto *quality = new QSpinBox(&dlg);
            quality->setRange(10, 100);
            quality->setValue(st.value("thumbQuality", 75).toInt());
            form->addRow("Quality:", quality);
            auto *textTheme = new QComboBox(&dlg);
            textTheme->addItems({"Auto (follow app theme)", "Dark", "Light"});
            QString tt = st.value("textPreviewTheme", "Auto").toString();
            textTheme->setCurrentIndex(tt == "Dark" ? 1 : tt == "Light" ? 2 : 0);
            form->addRow("Text preview theme:", textTheme);
            auto *smooth = new QCheckBox("Bilinear filtering", &dlg);
            smooth->setChecked(st.value("thumbSmooth", true).toBool());
            form->addRow(smooth);
            auto *buttons = new QDialogButtonBox(
                QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
            form->addRow(buttons);
            connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
            if (dlg.exec() == QDialog::Accepted) {
                st.setValue("thumbSize", size->value());
                g_thumbSize.store(size->value());
                st.setValue("thumbFormat", fmt->currentText());
                st.setValue("thumbQuality", quality->value());
                st.setValue("thumbSmooth", smooth->isChecked());
                st.setValue("textPreviewTheme",
                            textTheme->currentIndex() == 1 ? "Dark"
                            : textTheme->currentIndex() == 2 ? "Light" : "Auto");
                g_thumbSmooth = smooth->isChecked(); // filtering applies now
                forEachView([](FileView *fv) { fv->update(); });
                }
        });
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
        QMenu *pinView = edit->addMenu("📌 Pinboard");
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
        QMenu *viewMenu = menuBar()->addMenu("&View");
        auto *gridAct = viewMenu->addAction("Grid View", this, [this] {
            m_grid = !m_grid;
            appSettings().setValue("grid", m_grid);
            forEachView([this](FileView *fv) { fv->setGridMode(m_grid); });
        });
        gridAct->setCheckable(true); gridAct->setChecked(m_grid);
        auto *hiddenAct = viewMenu->addAction("Show Hidden Files + Folders\tCtrl+H");
        auto *hiddenDirAct = viewMenu->addAction("Show Hidden Folders");
        hiddenAct->setCheckable(true); hiddenAct->setChecked(m_showHiddenFiles && m_showHiddenFolders);
        hiddenDirAct->setCheckable(true); hiddenDirAct->setChecked(m_showHiddenFolders);
        // Ctrl+H toggles hidden files+folders together.
        hiddenAct->setShortcut(QKeySequence("Ctrl+H"));
        connect(hiddenAct, &QAction::triggered, this, [this, hiddenAct, hiddenDirAct] {
            bool on = !(m_showHiddenFiles && m_showHiddenFolders);
            m_showHiddenFiles = m_showHiddenFolders = on;
            appSettings().setValue("showHiddenFiles", on);
            appSettings().setValue("showHiddenFolders", on);
            hiddenAct->setChecked(on); hiddenDirAct->setChecked(on);
            forEachView([on](FileView *fv) { fv->setShowHidden(on); });
        });
        connect(hiddenDirAct, &QAction::triggered, this, [this, hiddenDirAct] {
            m_showHiddenFolders = !m_showHiddenFolders;
            appSettings().setValue("showHiddenFolders", m_showHiddenFolders);
            hiddenDirAct->setChecked(m_showHiddenFolders);
            forEachView([this](FileView *fv) { fv->setShowHiddenFolders(m_showHiddenFolders); });
        });
        auto *sizeAct = viewMenu->addAction("Show File Size", this, [this] {
            m_showSize = !m_showSize;
            appSettings().setValue("showSize", m_showSize);
            forEachView([this](FileView *fv) { fv->setShowSize(m_showSize); });
        });
        sizeAct->setCheckable(true); sizeAct->setChecked(m_showSize);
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
        m_iconsAct = viewMenu->addAction("Icons", QKeySequence("F3"));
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
        viewMenu->addAction("Split View", QKeySequence("Ctrl+\\"), this, [this] { toggleSplit(); });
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
        m_iconsBtn->setToolTip(g_iconsEnabled ? "Icons (F3)" : "Icons off (F3)");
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
        m_splitBtn = new QPushButton("🪟", this);
        auto *splitBtn = m_splitBtn;
        splitBtn->setObjectName("splitBtn");
        splitBtn->setCheckable(true);
        splitBtn->setChecked(m_tabs2 && !m_tabs2->isHidden());
        splitBtn->setToolTip("Split view (Ctrl+\\)");
        splitBtn->setFlat(true);
        splitBtn->setFocusPolicy(Qt::NoFocus);
        connect(splitBtn, &QPushButton::clicked, this,
                [this] { toggleSplit(); syncChrome(); });
        auto *corner = new QWidget(this);
        auto *cornerLay = new QHBoxLayout(corner);
        cornerLay->setContentsMargins(0, 0, 0, 0);
        cornerLay->setSpacing(2);
        // One spec for every corner toggle: same box, emoji font/size,
        // checked = highlight fill (flat theme checked state was invisible
        // or inconsistent per glyph/system emoji font).
        for (QPushButton *b : {splitBtn, indexBtn, m_iconsBtn, m_hwBtn, soundBtn}) {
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
        cornerLay->addWidget(splitBtn);
        cornerLay->addWidget(indexBtn);
        cornerLay->addWidget(m_iconsBtn);
        cornerLay->addWidget(m_hwBtn);
        cornerLay->addWidget(soundBtn);
        menuBar()->setCornerWidget(corner, Qt::TopRightCorner);
        QMenu *help = menuBar()->addMenu("&Help");
        help->addAction("About", this, [this] {
            QMessageBox::about(this, "Photon",
                "Photon\nMade with Muse.");
        });
    }
    QTabWidget *m_tabs;
    FileView *m_dummyView = nullptr;
    FocusOverlay *m_focus = nullptr;
    QTabWidget *m_tabs2 = nullptr;
    QTabWidget *m_activeTabs = nullptr;
    QSplitter *m_paneSplit = nullptr;
    QPoint m_tabDragStart;
    int m_tabDragIndex = -1;
    QTabWidget *m_tabDragSource = nullptr;
    QLineEdit *m_searchEdit, *m_filterEdit, *m_filterEdit2 = nullptr;
    QTimer m_searchDebounce, m_filterDebounce;
    TerminalPanel *m_terminal = nullptr;
    QSplitter *m_vsplit = nullptr;
    QPushButton *m_colorBtn = nullptr;
    QPushButton *m_iconsBtn = nullptr, *m_hwBtn = nullptr, *m_splitBtn = nullptr;
    QAction *m_iconsAct = nullptr, *m_hwAct = nullptr;
    FileView *m_colorTarget = nullptr;
    QString m_ramText;
    QPushButton *m_simChip = nullptr;
    QFrame *m_searchPopup = nullptr;
    QLabel *m_embLabel = nullptr;
    ColorPopup *m_colorPopup = nullptr;
    int m_colorBucket = -1;
    QString m_colorName;
    bool m_grid = true, m_showHiddenFiles = false, m_showHiddenFolders = false,
         m_showSize = true, m_hideExt = false;
};

static int runPackLockChild(int argc, char **argv, int i) {
    if (i + 1 >= argc) return 2;
    int fd = ::open(argv[i + 1], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return 3;
    int operation = (i + 2 < argc && std::strcmp(argv[i + 2], "shared") == 0)
                        ? LOCK_SH : LOCK_EX;
    while (::flock(fd, operation) != 0) {
        if (errno == EINTR) continue;
        ::close(fd);
        return 4;
    }
    const char ready[] = "LOCKED\n";
    if (::write(STDOUT_FILENO, ready, sizeof(ready) - 1) != ssize_t(sizeof(ready) - 1)) {
        ::close(fd);
        return 5;
    }
    char c = 0;
    while (::read(STDIN_FILENO, &c, 1) == 1 && c != '\n') {}
    ::flock(fd, LOCK_UN);
    ::close(fd);
    return 0;
}

// Bench modes must self-exit even if ctor/pump/destructors wedge
// (closeEvent _Exits for the same reason; return-from-main does not).
static void benchWatchdog(int secs, const char *what) {
    int env = qEnvironmentVariableIntValue("PHOTON_BENCH_TIMEOUT_S");
    if (env > 0) secs = env;
    std::thread([secs, what] {
        std::this_thread::sleep_for(std::chrono::seconds(secs));
        fprintf(stderr, "[bench] TIMEOUT %ds in %s, pending=%d\n", secs,
                what, g_thumbPending.load());
        fflush(stderr); fflush(stdout);
        std::_Exit(124);
    }).detach();
}
int main(int argc, char **argv) {
    g_bootClock.start();
    for (int i = 1; i < argc; ++i) // --verbose == PHOTON_DEBUG=1
        if (std::strcmp(argv[i], "--verbose") == 0)
            qputenv("PHOTON_DEBUG", "1");
    mallopt(M_ARENA_MAX, 2); // many pools: cap glibc arena retention
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--test-pack-lock-child") == 0)
            return runPackLockChild(argc, argv, i);
    PhotonApp app(argc, argv);
    {
        QString base = QApplication::style()->objectName();
        QApplication::setStyle(base.isEmpty() ? new PhotonStyle
                                              : new PhotonStyle(base));
    }
    dbgBoot("app created");
    QCoreApplication::setOrganizationName("photon");
    QCoreApplication::setApplicationName("photon");
    // libmpv requires C numeric locale; QApplication resets locale from the
    // environment in its constructor, so this must come after it.
    std::setlocale(LC_NUMERIC, "C");
    QApplication::setApplicationName("photon");
    QStringList args = app.arguments();
    QString startDir = QDir::homePath();
    for (int i = 1; i < args.size(); ++i)
        if (!args[i].startsWith('-') && QFileInfo(args[i]).isDir()) startDir = QDir::cleanPath(args[i]);

    if (args.contains("--test-face-sort")) {
        int i = args.indexOf("--test-face-sort");
        auto r = scanFaceSort(args.value(i + 1), args.value(i + 2), {});
        for (const auto &d : r.first)
            printf("DEST %s photos=%d\n", qPrintable(d.name), d.photos);
        for (const auto &it : r.second)
            printf("ITEM %s -> %s %.3f\n", qPrintable(QFileInfo(it.path).fileName()),
                   qPrintable(it.destName), double(it.score));
        return r.first.isEmpty() || r.second.isEmpty() ? 1 : 0;
    }
    if (args.contains("--test-transfer")) {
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
                    e.path = gui + "/" + e.name;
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
                FileView v;
                v.resize(900, 600);
                v.show();
                v.navigate(gui + "/dotonly");
                bool announced = pumpUntil([&] {
                    return v.dir() == gui + "/dotonly" &&
                           v.hiddenDotCount() == 1;
                }, 5000);
                check(announced && v.entryCount() == 0,
                      "dotfile-only folder announces hidden files");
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
            st.setValue("session/left", QStringList{d1});
            st.setValue("session/right", QStringList{d2});
            st.remove("session/splitSizes");
            st.sync();
            bool splitRestored = false, ratioRestored = false;
            {
                MainWindow win(QDir::homePath());
                win.show();
                QCoreApplication::processEvents();
                int visTabs = 0;
                for (QTabWidget *tw : win.findChildren<QTabWidget *>())
                    if (tw->isVisible() && tw->count() > 0) ++visTabs;
                splitRestored = visTabs >= 2;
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
                    st2.value("session/right").toStringList().contains(d2);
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
                QCoreApplication::processEvents();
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
            if (cycled && v.previewKey(Qt::Key_Right))
                cycled = v.previewPtr()->path() == sub + "/three.png" &&
                         v.previewPtr()->indexText() == "2/3";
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
                v.previewPtr()->isVisible() && v.previewKey(Qt::Key_Right))
                stepped = v.previewPtr()->path() == ed + "/zzz.png";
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
            if (tabs.size() >= 2) {
                left = qobject_cast<FileView *>(tabs[0]->currentWidget());
                right = qobject_cast<FileView *>(tabs[1]->currentWidget());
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
            if (left && tabs.size() >= 2) {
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
            if (left && right && tabs.size() >= 2) {
                left->navigate(ui + "/left/inner", false);
                right->navigate(ui + "/right/inner", false);
                pumpUntil([&] { return left->dir() == ui + "/left/inner" &&
                                       right->dir() == ui + "/right/inner"; }, 5000);
                QMenu *lp = win.buildPathMenu(left, tabs[0], &win);
                QMenu *rp = win.buildPathMenu(right, tabs[1], &win);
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
                int li = tabs[0]->indexOf(left);
                bool tip = li >= 0 && tabs[0]->tabBar()->tabToolTip(li)
                                          .startsWith(ui + "/left");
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
                    QFileInfo(QDir::homePath()).fileName() + " — Photon" &&
                !win.windowTitle().contains(ui);
            int tabH = tabs.isEmpty() ? -1 : tabs[0]->tabBar()->height();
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
                int li = tabs[0]->indexOf(left);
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
                int ti = tabs[0]->indexOf(tv);
                trashTabOk = ti >= 0 &&
                    tabs[0]->tabBar()->tabTextColor(ti) ==
                        QColor(230, 40, 40) &&
                    tabs[0]->tabText(ti) == "Trash";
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
            auto *splitBtn = win.findChild<QPushButton *>("splitBtn");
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
            bool splitWas = tabs.size() > 1 && tabs[0]->isVisible() &&
                            tabs[1]->isVisible();
            if (splitBtn) splitBtn->click();
            pumpUntil([&] { return tabs[0]->isVisible() !=
                                   tabs[1]->isVisible(); }, 2000);
            bool splitToggled = splitBtn && splitWas && tabs.size() > 1 &&
                                tabs[0]->isVisible() != tabs[1]->isVisible();
            if (splitBtn) splitBtn->click(); // restore split
            pumpUntil([&] { return tabs[0]->isVisible() &&
                                   tabs[1]->isVisible(); }, 2000);
            bool ramTitle = win.windowTitle().contains("RAM");
            printf("[bottom-bar] noBottom=%d popup=%d esc=%d split=%d "
                   "title=%s gridH=%d\n", noBottom, popupOpen, escOk,
                   splitToggled, qPrintable(win.windowTitle() +
                   QString(" t0=%1 t1=%2 was=%3").arg(tabs[0]->isVisible())
                       .arg(tabs[1]->isVisible()).arg(splitWas)),
                   left ? left->height() : -1);
            check(noBottom && popupOpen && escOk && splitToggled && ramTitle,
                  "no bottom bar, search popup, split top-right, RAM title");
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
                if (left && tabs.size() >= 2) {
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
                double savedScrubSpeed = g_altScrubSpeed;
                g_altScrubSpeed = 1.0; // old-step expectations below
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
                // Cursor moving: same fade, lingers then clears.
                hp.noteCursorMoving();
                bool moveDim = hp.dimmed();
                pumpUntil([] { return false; }, 150);
                hp.noteCursorMoving(); // still moving: linger pushes out
                pumpUntil([] { return false; }, 400);
                moveDim = moveDim && hp.dimmed();
                bool moveUndim = pumpUntil(
                    [&] { return !hp.dimmed(); }, 5000);
                printf("[move-fade] dim=%d undim=%d\n",
                       int(moveDim), int(moveUndim));
                check(moveDim && moveUndim,
                      "preview fades while cursor moving, linger then clear");
                // Scrub speed: default 50% is half the 100% step.
                double step100 = hp.scrubStep(false);
                g_altScrubSpeed = 0.5;
                double step50 = hp.scrubStep(false);
                check(step50 > 0 && qAbs(step50 * 2 - step100) < 0.01,
                      "alt scrub default 50% slower than old step");
                // Edit > Settings > Video tab persists speed.
                {
                    bool hadKey = appSettings().contains("altScrubSpeed");
                    QVariant savedKey = appSettings().value("altScrubSpeed");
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
                        auto *spin = dlg ? dlg->findChild<QSpinBox *>(
                                               "altScrubSpeed")
                                         : nullptr;
                        dialogOk = tabs && tabs->count() >= 1 &&
                                   tabs->tabText(0) == "Video" && spin &&
                                   spin->value() == 50;
                        if (spin) spin->setValue(125);
                        if (dlg) dlg->accept();
                    });
                    if (settingsAct) settingsAct->trigger();
                    bool persisted = dialogOk &&
                        qAbs(g_altScrubSpeed - 1.25) < 0.001 &&
                        qAbs(appSettings().value("altScrubSpeed")
                                 .toDouble() - 1.25) < 0.001;
                    printf("[settings] dialog=%d speed=%.2f\n",
                           int(dialogOk), g_altScrubSpeed);
                    check(persisted,
                          "Edit Settings Video tab scrub speed persists");
                    if (hadKey) appSettings().setValue("altScrubSpeed",
                                                       savedKey);
                    else appSettings().remove("altScrubSpeed");
                }
                g_altScrubSpeed = savedScrubSpeed;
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
                    auto *splitBtn2 =
                        swin.findChild<QPushButton *>("splitBtn");
                    if (splitBtn2) splitBtn2->click(); // split on
                    pumpUntil([] { return false; }, 400);
                    int topSplit = sv ? sv->scrollAnchor().index : -1;
                    if (splitBtn2) splitBtn2->click(); // split off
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
        }

        printf(fails ? "TRANSFER TESTS FAILED: %d\n" : "ALL TRANSFER TESTS PASS\n", fails);
        return fails ? 1 : 0;
    }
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

    MainWindow win(startDir);
    win.show();
    if (args.contains("--hover-shot")) {
        qputenv("PHOTON_HOVER_SHOT", "1");
        int i = args.indexOf("--hover-shot");
        QString file = QFileInfo(args.value(i + 1)).absoluteFilePath();
        QString out = args.value(i + 2);
        QTimer::singleShot(1600, &win, [&win, file] {
            QCursor::setPos(60, 60); fprintf(stderr, "hovering %s\n", qPrintable(file));
            win.hoverFile(file);
            fprintf(stderr, "hover shown\n");
        });
        QTimer::singleShot(3500, &app, [&win, out] {
            QPixmap pm = win.grab();
            pm.save(out);
            printf("hover shot saved: %s\n", qPrintable(out));
            QApplication::quit();
        });
    }
    if (args.contains("--focus-shot")) {
        int i = args.indexOf("--focus-shot");
        QString file = QFileInfo(args.value(i + 1)).absoluteFilePath();
        QString out = args.value(i + 2);
        QElapsedTimer ft;
        QTimer::singleShot(1200, &win, [&win, file, &ft] {
            ft.start(); win.focusFile(file);
            fprintf(stderr, "focus opened\n");
        });
        QTimer::singleShot(2000, &app, [&win, out, &ft] {
            win.grab().save(out);
            printf("focus shot saved: %s at %lld ms\n", qPrintable(out),
                   (long long)ft.elapsed());
            // PgDn then second shot
            QKeyEvent pg(QEvent::KeyPress, Qt::Key_PageDown, Qt::NoModifier);
            QApplication::sendEvent(win.focusOverlay(), &pg);
        });
        QTimer::singleShot(2800, &app, [&win, out] {
            win.grab().save(out + ".pg2.png");
            printf("focus pg2 saved\n");
            QApplication::quit();
        });
    }
    if (args.contains("--screenshot")) {
        int i = args.indexOf("--screenshot");
        QString out = args.value(i + 1, "photon.png");
        QTimer::singleShot(1500, &app, [&win, out] {
            win.grab().save(out);
            printf("screenshot saved: %s\n", qPrintable(out));
            QApplication::quit();
        });
    }
    return app.exec();
}
#include "main.moc"
