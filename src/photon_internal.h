// Photon internal declarations. Definitions live in the
// per-area .cpp files (core/preview/transfer/fileview/
// focus/mainwindow/main) so builds parallelise and a
// one-area edit recompiles one TU, not 18k lines.
#pragma once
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
#include <QMenu>
#include <QWidgetAction>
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
#include <QSemaphore>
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

class PhotonStyle;
struct HelperGuard;
struct FacePerson;
struct PhotonApp;
struct PackRecord;
struct PackDirLock;
struct PackPendingEntry;
struct PackWriteItem;
class PackWriter;
struct PreviewPack;
struct FilterToken;
struct FilterMeta;
struct IndexEntry;
class ProgressBar;
class AlphaLabel;
class IndexOverlay;
class HoverPreview;
class TerminalPanel;
struct ImageStats;
struct Entry;
struct ListingCacheEntry;
struct UndoOp;
struct TransferProgress;
class KdeJobView;
struct DirMeta;
struct LinkMeta;
struct CachedData;
struct ConflictJob;
class ConflictDialog;
struct SimDesc;
struct HashCacheState;
class CropLabel;
struct FaceDest;
struct FaceSortItem;
class FaceSortDialog;
class FileView;
class PlacesPanel;
class HueStrip;
class ColorPopup;
class PhotonHighlighter;
class MultiFocusCanvas;
class FocusOverlay;
class QuickEditOverlay;
class MainWindow;

struct PhotonSettings : QSettings {
    PhotonSettings() : QSettings("photon", "photon") {}
    bool event(QEvent *e) override {
        if (e->type() == QEvent::UpdateRequest) return true;
        return QSettings::event(e);
    }
};
QSettings &appSettings();

extern const char * kPackName;
bool isPackFile(const char *name);
bool isPackFile(const QString &name);
QString photonTrashFilesDir();
QString canonicalPrefixPath(const QString &path);
bool isInTrashPath(const QString &path);
extern bool g_sidecarEnabled;
extern bool g_soundEnabled;
extern bool g_iconsEnabled;
extern bool g_previewFill;
extern bool g_previewWindowBounds;
extern bool g_scrollBars;
extern bool g_fillWidth;
extern bool g_focusOpen;
extern bool g_previewDim;
extern bool g_hiddenFilesDefault;   // Settings > Folder
extern bool g_hiddenFoldersDefault; // per-folder manual overrides win
extern double g_altScrubPercent; // % of duration per Alt+scroll notch
extern int g_focusMaxVideos; // multi-focus playing cap (Settings > Focus)
extern int g_focusTileFps;   // 0 = auto frame budget
extern int g_focusTileRes;   // 0 = auto, else long-edge cap px
extern int g_focusDecode;    // 0 auto, 1 fast, 2 balanced, 3 full
extern bool g_focusPausePan; // pause tile videos while panning
// Disabled menu/button text: stylesheet color + palette Disabled
// roles still drew extra dark on KDE/Breeze (System palette can
// disagree with the menu bg). Paint-time fix: derive a translucent
// foreground from the actual background lightness, every draw.
class PhotonStyle : public QProxyStyle {
public:
    using QProxyStyle::QProxyStyle;
    void drawControl(ControlElement element, const QStyleOption *option,
                         QPainter *painter, const QWidget *widget) const override;
};
int wheelScrubDelta(QWheelEvent *e);
extern bool g_indexingEnabled;
extern bool g_blurAdult;
extern bool g_thumbSmooth;
extern bool g_colorPopupOpen;
extern std::atomic<long long> g_indexMsTotal;
extern double g_wallMsPerFile;
extern qint64 g_wallLastMs;
extern int g_wallLastDone;
extern int g_wallTotal;
extern QString g_wallDir;
extern std::atomic<long long> g_indexCount;
extern QMutex g_helperMutex;
extern QSet<qint64> g_helperPids;

struct HelperGuard {
    qint64 pid = 0;
    explicit HelperGuard(QProcess &proc);
    ~HelperGuard();
};
void killAllHelpers();
QString ffmpegHelper(const QString &name);
QString deckardFfmpegPath();
void startFfmpeg(QProcess &proc, const QStringList &args);
QImage ffmpegDecodeImage(const QStringList &args, int timeoutMs = 3000);
extern QMutex g_treeMutex;
extern QString g_treeDir;
extern int g_treeDone;
extern bool g_treeActive;
QString folderSettingsKey(const QString &path);
bool folderIndexingAllowed(const QString &dir);
void setFolderIndexingAllowed(const QString &dir, bool allowed);
extern QVector<QVector<float>> g_labelEmbs;
extern QVector<float> g_adultNsfw;
extern QVector<float> g_adultSafe;
extern QMutex g_labelMutex;
extern std::atomic<bool> g_labelsStarted;
void precomputeLabels();
extern std::atomic<bool> g_embedWarmStarted;
void ensureEmbedWarmup();
void resetEmbedWarmup();
float adultScoreEmb(const QVector<float> &emb);
float textLabelScore(const QVector<float> &emb);
bool adultLabelsReady();
// Face registry: named people, persisted globally (not in vaults).
struct FacePerson {
    QString name;
    QVector<float> emb;
};
QString facesRegistryPath();
QVector<FacePerson> loadFaceRegistry();
void saveFaceRegistry(const QVector<FacePerson> &people);
extern bool g_faceRegistryDirty;
QString faceNameFor(const QVector<float> &emb, bool createFiller = false);
extern std::atomic<int> g_indexPauseMs;
extern std::atomic<int> g_ocrMode;
extern std::atomic<bool> g_forceFaceRecheck;
extern std::atomic<int> g_thumbPending;
extern std::atomic<int> g_thumbQueued;
extern std::atomic<qint64> g_thumbJobs;
extern std::atomic<qint64> g_thumbPackDecodes;
extern std::atomic<qint64> g_thumbGenerated;
extern std::atomic<qint64> g_thumbCacheHits;
extern std::atomic<qint64> g_thumbCoalesced;
extern QElapsedTimer g_bootClock;

struct PhotonApp : QApplication {
    using QApplication::QApplication;
    bool notify(QObject *o, QEvent *e) override;
};
void dbgBoot(const char *what, const QString &extra = QString());
void yieldToThumbs();
extern std::atomic<int> g_indexDecodeSize;
extern QString g_clipVariant;
extern QString g_dinoVariant;
QMutex &variantMutex();
QString clipVariant();
QString dinoVariant();
void setVariants(const QString &clip, const QString &dino);
extern bool g_previewInfo;
bool downloadedVariantMatches(bool dino);

enum class Kind { Dir, Image, Video, Text, Audio, Pdf, Archive, Font, Other };
QString lowerFast(const QString &s);
Kind kindOf(const QString &name, bool isDir);
QString humanSize(qint64 n);
// ---------------------------------------------------------------- pack file
// Append-only record log: name, mtime, size, jpeg bytes. Last record wins.
// Scan reads only headers (seeking over image data), so opening a folder
// with 10k cached previews is one sequential pass over a single file.
struct PackRecord {
    qint64 offset = 0;
    quint32 len = 0;
    qint64 mtime = 0;
    qint64 size = 0;
    QString file;
    qint64 fileSize = -1;
};
QMutex &packFdMutex();
QHash<QString, QSharedPointer<int>> &packFdCache();
QStringList &packFdOrder();
void clearPackFdCache();
QByteArray packPread(const QString &path, qint64 fileSize, qint64 offset, quint32 len);
QRecursiveMutex &packWriteMutex();
// Cross-process serialization: flock on the containing directory, so no
// leftover lock file appears in the listing and compaction's rename cannot
// detach the lock from the pack inode.
struct PackDirLock {
    int fd = -1;
    explicit PackDirLock(const QString &dir, bool shared = false);
    ~PackDirLock();
    PackDirLock(const PackDirLock &) = delete;
    PackDirLock &operator=(const PackDirLock &) = delete;
};
// Async pack appends: UI callers enqueue records; one writer thread batches
// them per pack file under a single open/flock/write/flush. Readers see
// queued and freshly committed records through an in-memory overlay, so
// caches stay coherent until the next full PreviewPack::load.
struct PackPendingEntry {
    QByteArray payload;
    qint64 mtime = 0, size = 0;
};

struct PackWriteItem {
    QString path;
    QByteArray key;
    QByteArray record;
    int header = 0;
    qint64 mtime = 0, size = 0;
};
QMutex &packOverlayMutex();
QHash<QString, PackPendingEntry> &pendingPackRecords();
QHash<QString, PackRecord> &committedPackRecords();
QString packOverlayKey(const QString &path, const QByteArray &key);
bool packOverlayGet(const QString &path, const QByteArray &key,
                           qint64 mtime, qint64 size, QByteArray *out);
bool packOverlayHas(const QString &path, const QByteArray &key,
                           qint64 mtime, qint64 size);

class PackWriter {
public:
    static PackWriter &instance();
    void enqueue(const QString &path, const QByteArray &key, const QByteArray &record,
                     int header, qint64 mtime, qint64 size);
    qint64 knownSize(const QString &path);
    void flush(int timeoutMs = -1);
    void dropCommittedOverlay(const QString &path);
private:
    PackWriter();
    ~PackWriter();
    void run();
    void writeBatch(const QString &path, const QVector<PackWriteItem> &items);
    QMutex m_mutex;
    QWaitCondition m_cv, m_idleCv;
    QVector<PackWriteItem> m_queue;
    QHash<QString, qint64> m_knownSize;
    bool m_stop = false, m_flushRequested = false, m_writing = false;
    std::thread m_thread;
};

struct PreviewPack {
    QString dir;
    QString prefix = "thumb:";
    QHash<QString, PackRecord> index;
    bool loaded = false;
    qint64 stamp = -1;
    QString filePath() const;
    static QString prefixFor(const QString &legacyFile);
    struct IndexSet {
            QString stampKey; // sizes of unified + legacy files
            QHash<QString, QHash<QString, PackRecord>> byPrefix;
            qint64 records = 0;
        };
    QSharedPointer<IndexSet> m_set;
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
    static void parsePackFile(const QString &path, bool typed,
                                  const QString &legacyPrefix, IndexSet &set);
    static const QVector<QPair<QString, QString>> &legacyPacks();
    void load(const QString &d, const QString &file = ".previews.pack");
    static QMutex &packCacheMutex();
    static QHash<QString, QSharedPointer<IndexSet>> &packIndexCache();
    static QStringList &packCacheOrder();
    static qint64 &packCacheRecords();
    static void clearPackIndexCache();
    bool fileChanged() const;
    QImage readThumb(const QString &name, qint64 mtime, qint64 size) const;
    QByteArray readRaw(const QString &name, qint64 mtime, qint64 size) const;
    QByteArray readRawAs(const QString &pfx, const QString &name,
                             qint64 mtime, qint64 size) const;
    bool has(const QString &name, qint64 mtime, qint64 size) const;
    static QByteArray makeRecord(const QByteArray &fullKey, qint64 mtime, qint64 size,
                                     const QByteArray &payload, int *headerLen = nullptr);
    void appendAsync(const QString &name, qint64 mtime, qint64 size, const QByteArray &payload);
    static void appendAsyncPrefix(const QString &dir, const QString &pfx,
                                      const QString &name, qint64 mtime,
                                      qint64 size, const QByteArray &payload);
    static void appendAsyncTo(const QString &dir, const QString &file, const QString &name,
                                  qint64 mtime, qint64 size, const QByteArray &payload);
    void append(const QString &name, qint64 mtime, qint64 size, const QByteArray &jpeg);
};
QVector<float> embFromBytesFwd(const QByteArray &b);
QByteArray embToBytesFwd(const QVector<float> &v);
quint16 floatToHalf(float f);
bool isEmbeddingKey(const QString &key);
qint64 transcodedLen(const QString &key, quint32 len);
QByteArray transcodePayload(const QString &key, const QByteArray &payload);
QPair<bool, QString> compactPackFile(const QString &path, bool autoMode = false);
bool isSvgPath(const QString &path);
QImage decodeSvg(const QString &path, QSize box);
QImage decodeWebpFast(const QString &path, QSize box);
bool isWebpPath(const QString &path);
QImage decodeImage(const QString &path, int maxDim);
QImage decodeImageFit(const QString &path, QSize box);
int thumbSizeSetting();
QImage makeImageThumb(const QString &path);
QByteArray runCapture(const QString &prog, const QStringList &args, int timeoutMs,
                             int maxBytes = 16 * 1024 * 1024);
QImage makePdfThumb(const QString &path, int width = 168, int page = 1);
int pdfPageCount(const QString &path);
QStringList archiveListing(const QString &path);
QImage makeArchiveThumb(const QString &path, QSize size = QSize(150, 118));
QByteArray runCapture(const QString &prog, const QStringList &args, int timeoutMs,
                             int maxBytes);
QImage makeVideoPoster(const QString &path);
bool tesseractAvailable();
QString ocrImage(const QString &path);
QImage makeAudioThumb(const QString &path, QSize size = QSize(150, 118));
QIcon formatIconFor(const QString &path, bool isDir, Kind kind);
QImage makeSystemIconThumb(const QString &path);
QImage makeFontThumb(const QString &path, QSize size = QSize(150, 118),
                            bool sample = false);
bool textPreviewDark();
QImage makeTextThumb(const QString &path, QSize size = QSize(150, 118), int firstLine = 0);
QByteArray toJpeg(const QImage &img);
QImage makeFolderThumb(const QString &path, int cells = 2, QSize size = QSize(150, 118),
                              const std::atomic<quint64> *cancelGen = nullptr, quint64 gen = 0);
extern std::atomic<int> g_thumbSize;
extern std::atomic<int> g_thumbQuality, g_thumbFormat, g_textDark, g_indexThreads;
void refreshWorkerConfig(); // GUI thread only: snapshot QSettings for workers
bool hasRealAlpha(const QImage &img);
bool sourceMayHaveAlpha(const QString &path);
int scoreMatchToken(const QString &nameLower, const QString &pathLower,
                           const QString &tok);
int scoreMatch(const QString &nameLower, const QString &pathLower, const QStringList &tokens);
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
QVector<FilterToken> compileFilterTokens(const QStringList &tokens);
int scoreFilterTokens(const FilterMeta &m, bool isDir, Kind kind, qint64 size,
                             const QVector<FilterToken> &compiled);
int filterScore(const QString &name, const QString &path, bool isDir,
                       Kind kind, qint64 size, const QStringList &tokens);

struct IndexEntry {
    QString rel;
    QString nameLower;
    QString pathLower;
    bool isDir = false;
    qint64 size = 0, mtime = 0;
    Kind kind = Kind::Other;
    QVector<float> clipEmb;
    QString ocrText;
};
float halfToFloat(quint16 h);
QVector<IndexEntry> buildIndex(
    const QString &root, bool showHidden = false,
    std::atomic<int> *progress = nullptr,
    const std::atomic<bool> *cancel = nullptr,
    const std::function<void(QVector<IndexEntry> &&)> &batchSink = {},
    bool wantSemantic = false);
QVector<IndexEntry> attachSemanticData(QVector<IndexEntry> index,
                                              const QString &root);
// ------------------------------------------------------------- hover preview
class ProgressBar : public QWidget {
    Q_OBJECT
    public:
        explicit ProgressBar(QWidget *p = nullptr) : QWidget(p) { setFixedHeight(5); setMouseTracking(true); }
    double frac = 0;
signals:
    void seekTo(double frac);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
};

class AlphaLabel : public QLabel {
public:
    using QLabel::QLabel;
protected:
    void paintEvent(QPaintEvent *) override;
};
// Index/total badge painted inside a full-box overlay at a fixed
// (6,6): a separate small QLabel child repainted/blitted on its own
// schedule and jittered a few px behind the box on fast moves.
// Painting it in the preview's own paint pass moves it atomically.
class IndexOverlay : public QWidget {
public:
    explicit IndexOverlay(QWidget *p = nullptr);
    QString text;
    QRect labelRect() const;
protected:
    void paintEvent(QPaintEvent *) override;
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
            // Cursor-move fade is instant on/off: 60ms after the
            // last move event counts as stopped (no 0.5s linger;
            // linger is scroll-only).
            m_moveDimTimer.setSingleShot(true);
            connect(&m_moveDimTimer, &QTimer::timeout, this, [this] {
                m_moveDim = false;
                m_moveAnchor = QPoint(-1, -1);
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
    MpvWidget *ensureMpv();
    void setAnchor(const QRect &globalRect);
    void attachTo(QWidget *win);
    QRect previewBounds() const;
    bool alphaBacking() const;
protected:
    void paintEvent(QPaintEvent *) override;
public:
    void followCursor(const QPoint &c);
    bool dimmed() const;
    static constexpr int kScrollSettleMs = 300;
    bool scrollingRecently() const;
    bool videoDeferred() const;
    void noteScrolling();
    void noteCursorMoving(const QPoint &pos);
    void noteDimActivity();
    void noteUserStep();
    void cancelVideoDefer();
    void setMenuDim(bool on);
    void applyDim();
    static QString relativeTime(const QDateTime &dt);
    void setIndex(int i, int total);
    QString indexText() const;
    QRect indexRect() const;
    void setClipEmb(const QVector<float> &e);
    void setFaceEmbs(const QVector<QVector<float>> &f);
    static QStringList zeroShotLabels(const QVector<float> &emb);
    void toggleInfo();
    void updateInfo();
    void resizeEvent(QResizeEvent *) override;
    void beginSwap();
    bool alphaContent() const;
    void endSwap();
    void positionInfo();
    void resetTransform();
    void transformPreview(int key);
    void applyImageTransform();
    QRect bounds() const;
    QSize capSize(int barH = 0) const;
    QSize fitSize(QSize natural, QSize cap) const;
    void showImage(const QString &path, const QPixmap &placeholder, const QPoint &cursor);
    void cacheInsert(const QString &path, const QPixmap &pm);
    void prefetchImages(const QStringList &paths);
    void showIcon(const QString &path, const QPoint &cursor);
    void showGenerated(const QString &path, const QPoint &cursor, int mode,
                           const QPixmap &thumb = QPixmap(), bool keepPage = false);
    void showAudio(const QString &path, const QPixmap &thumb, const QPoint &cursor);
    void showVideo(const QString &path, const QPoint &cursor,
                       const QPixmap &thumb = QPixmap());
    void startVideoPlayback(const QString &path);
    bool hasContent() const;
    void closePreview();
protected:
    void showEvent(QShowEvent *e) override;
    void makeInputTransparent();
public:
    bool isVideo() const;
    bool isActive() const;
    bool placeholderShown() const;
    bool infoShown() const;
    int m_genMode = -1, m_pdfPage = 1, m_textLine = 0;
    QMovie *m_movie = nullptr;
    void stopMovie();
    qint64 m_lastScrubMs = 0;
    bool scrubbingRecently() const;
    void altWheel(int deltaY, bool shift);
    QString path() const;
    MpvWidget *mpv();
    void toggleMute(); // Alt+M; plain M type-selects
    double scrubStep(bool shift) const;
signals:
    void stepFile(int delta);
    void closed();
protected:
    void wheelEvent(QWheelEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
private:
    static QThreadPool *prefetchPool();
    static QThreadPool *previewPool();
    void resizeToFit(int w, int h);
    void placeAt(const QPoint &cursorGlobal);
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
    bool m_dimmed = false, m_scrollDim = false, m_menuDim = false, m_moveDim = false;
    QTimer m_dimTimer;
    QTimer m_moveDimTimer;
    QPoint m_moveAnchor{-1, -1};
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
    ~TerminalPanel() override;
    void toggle(const QString &cwd);
    void cdTo(const QString &cwd);
protected:
    bool eventFilter(QObject *, QEvent *e) override;
    void resizeEvent(QResizeEvent *) override;
private:
    void startShell(const QString &cwd);
    QString stripAnsi(const QByteArray &in);
    QPlainTextEdit *m_out;
    int m_master = -1;
    pid_t m_shellPid = -1;
};
void hsvOf(QRgb px, float &h, float &sat, float &v);
QVector<float> colorHistogram(const QImage &img);
float colorMatchScore(const QVector<float> &hist, int bucket);
const QVector<QPair<QString, QColor>> &colorPalette();
int bucketForColor(const QColor &c);
// One folder-colour system: tab text, folder pill, selection.
// Red is reserved for Trash, pink for pinboards, so neither is
// in the pickable palette. Invalid colour = no colour set.
QColor folderColour(const QString &path);
void setFolderColour(const QString &path, const QColor &c);
QMenu *folderColourMenu(QWidget *parent, const QString &path,
                        std::function<void()> onPicked);
// Cheap content stats from the thumbnail: no model, just colour/texture
// heuristics. skin=face-ish, green=plants, sky=blue upper half,
// edge=busy/detailed (buildings, crowds), bright/dark overall.
struct ImageStats {
    float skin = 0, green = 0, sky = 0, edge = 0, bright = 0;
    bool known = false;
};
ImageStats imageStats(const QImage &img);
float tagScore(const ImageStats &st, const QString &tag);

struct Entry {
    QString name, path;
    bool isDir = false;
    qint64 size = 0, mtime = 0;
    bool statKnown = true; // false: names-first, size/mtime pending
    bool statCarried = false; // size/mtime carried from last listing, unverified
    Kind kind = Kind::Other;
    QPixmap thumb;
    bool thumbRequested = false;
    QVector<float> colorHist;
    bool colorKnown = false;
    ImageStats stats;
    qint64 dirCount = -1;
    bool countRequested = false;
    bool countStale = false; // cached count, mtime unvalidated
    qint64 countCachedMtime = -1;
    QVector<float> dinoEmb, clipEmb;
    QVector<QVector<float>> faceEmbs;
    bool faceChecked = false;
    QString ocrText;
    bool embRequested = false;
    mutable QString displayCache;
    mutable int displayCacheMode = -1;
    mutable QColor tintCache;
    mutable bool tintCached = false;
    mutable QString sizeCache, dateCache;
    mutable QPixmap cellCache, labelCache;
    mutable quint64 cellCacheKey = 0, labelCacheKey = 0;
    mutable QString dirCountCache;
    mutable int dirCountCacheVal = -2;
    mutable int adultCache = -1;
    QString filterNameLower, filterPathLower, filterExtLower;
    bool filterMetaReady = false;
};
QString entrySizeText(const Entry &e);
QString entryDateText(const Entry &e);
bool entryAdultBlur(const Entry &e);
void ensureFilterMeta(Entry &e);
int filterScoreEntry(Entry &e, const QVector<FilterToken> &compiled);
// Shared directory-listing cache: same folder in another tab is instant.
struct ListingCacheEntry {
    qint64 ms;
    qint64 dirMtimeMs;
    QVector<Entry> entries;
};
extern QHash<QString, ListingCacheEntry> g_listingCache;
extern QMutex g_listingMutex;
QString listingCacheKey(const QString &path, bool hiddenFiles,
                               bool hiddenFolders);
extern QHash<QString, std::tuple<qint64, qint64, qint64>> g_countCache;
void invalidateListingCache(const QString &path);
void pruneListingCacheLocked();
// ---- safe transfer engine: the only code allowed to move/copy files.
// Rules: never overwrite; never move a folder into itself; same-device move
// is an atomic rename; cross-device (or copy) writes to a .photon-partial
// temp in the destination, verifies, renames into place, and only then
// (for moves) removes the source. Any failure leaves the source intact.
struct UndoOp {
    QString src, dst;
    bool wasCopy;
    QString trashed;
    bool wasTrash = false;
};

enum ConflictAction { ConflictSkip = 0, ConflictReplace = 1, ConflictRename = 2 };
QVector<QVector<UndoOp>> &undoStack();
void pushUndo(QVector<UndoOp> ops);
QString undoLabel();
void makeTreeWritable(const QString &p);
bool removePath(const QString &p);
void restoreDirModes(const QVector<QPair<QString, mode_t>> &modes);
void collectDirModes(const QString &p, QVector<QPair<QString, mode_t>> &out);
bool removePathWithPerms(const QString &p);
bool removePartial(const QString &p);

struct TransferProgress {
    std::atomic<qint64> doneBytes{0};
    std::atomic<qint64> totalBytes{0};
    std::atomic<qint64> doneFiles{0};
    std::atomic<qint64> totalFiles{0};
    std::atomic<bool> cancelled{false};
    QMutex curMutex;
    QString current;
    void setCurrent(const QString &p);
    QString currentName();
};
// KDE JobView (Plasma notifications) progress, like Dolphin: the shell
// owns the popup, we just report. Falls back to the in-window panel
// when no JobViewServer answers (non-KDE session, no session bus).
class KdeJobView : public QObject {
    Q_OBJECT
    public:
        explicit KdeJobView(TransferProgress *prog) : m_prog(prog) {}
    ~KdeJobView() override;
    void start(bool move, const QString &dest,
                   std::function<void(bool)> onReady);
    void update();
    void finish(bool cancelled, int failed = 0);
public slots:
    void onCancelRequested();
private:
    void call(const QString &method, const QVariantList &args);
    void disconnectCancel();
    void settle(bool ok);
    void abandonPending();
    TransferProgress *m_prog;
    std::function<void(bool)> m_onReady;
    QDBusPendingCallWatcher *m_pending = nullptr;
    QString m_path, m_lastUnit, m_lastCurrent;
    qint64 m_lastTotal = -1, m_lastDone = -1, m_lastDoneFiles = -1;
    uint m_lastPct = uint(-1);
};
QByteArray readSymlinkRaw(const QString &path);
void setPathTimesFromStat(const QString &dst, const struct stat &st, bool noFollow);
void setPathTimes(const QString &dst, const QString &src, bool noFollow);
int renameNoReplace(const QString &from, const QString &to);
bool sameFilePath(const QString &a, const QString &b);
bool isSameOrInside(const QString &child, const QString &parent);
QString partialPathFor(const QString &destDir, const QString &src);

struct DirMeta {
    QString dst, src;
};

struct LinkMeta {
    QString dst;
    struct stat st;
};
bool copyRecursiveSafe(const QString &src, const QString &dst,
                              TransferProgress *prog, QVector<DirMeta> *dirMeta,
                              const struct stat *knownSrcStat = nullptr,
                              QVector<LinkMeta> *linkMeta = nullptr);
void applyDirMeta(const QVector<DirMeta> &meta);
void applyLinkMeta(const QVector<LinkMeta> &meta);
bool verifyTree(const QString &a, const QString &b);
qint64 treeSize(const QString &p, const std::atomic<bool> *cancel = nullptr,
                       qint64 *filesOut = nullptr);
QString autoRename(const QString &dst);
extern const char * kCachePacks[];

struct CachedData {
    QByteArray payloads[4];
};
PreviewPack *cachedPack(QHash<QString, std::shared_ptr<PreviewPack>> &cache,
                               const QString &dir, const char *file);
CachedData cachedDataFor(const QString &src,
                                QHash<QString, std::shared_ptr<PreviewPack>> &cache);
void storeCachedData(const QString &dst, const CachedData &data,
                            QHash<QString, std::shared_ptr<PreviewPack>> &);
bool movePathNoOverwrite(const QString &src, const QString &dst,
                                TransferProgress *prog = nullptr);
QPair<int, int> transferPaths(const QStringList &paths, const QString &destDir,
                                     bool copy, QVector<UndoOp> *undo = nullptr,
                                     bool forceCopyPath = false,
                                     const QHash<QString, int> *decisions = nullptr,
                                     QStringList *newConflicts = nullptr,
                                     TransferProgress *prog = nullptr,
                                     const QHash<QString, qint64> *knownSizes = nullptr,
                                     const QHash<QString, qint64> *knownFiles = nullptr);
void pinboardMoved(const QString &from, const QString &to);
QString undoLastTransfer();
QString fileHash(const QString &p);
QString identicalVerdict(const QString &a, const QString &b);
QImage conflictThumb(const QString &p);
QString conflictInfo(const QString &src, const QString &dst, const QString &verdict);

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
                       QWidget *parent = nullptr);
    ~ConflictDialog() override;
    QHash<QString, int> decisions() const;
private:
    struct Pending {
            int i;
            QImage a, b;
            QString info, verdict;
        };
    void applyResults();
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
    float layout[48] = {};
    float edges[8] = {};
    QVector<float> hist;
};
SimDesc simDescriptor(const QImage &src, const QVector<float> &hist);
float simDistance(const SimDesc &a, const SimDesc &b);
QHash<QString, int> findDuplicateGroups(
    const QVector<Entry> &entries,
    const std::atomic<bool> *cancel = nullptr);
QString pinboardDir();
QString hashCacheDir();
QString hashCacheLogPath();
QString hashCacheLegacyPath();
QMutex &hashCacheMutex();

struct HashCacheState {
    bool loaded = false;
    QHash<QString, QJsonObject> records;
    QHash<QString, QString> metaToKey;
    QStringList order;
    qint64 logLines = 0;
};
HashCacheState &hashCacheState();
QJsonObject hashCacheSanitize(QJsonObject rec);
void hashCacheTouchLocked(HashCacheState &st, QString key);
void hashCacheLoadLocked(HashCacheState &st);
void hashCacheAppendLocked(HashCacheState &st, const QString &key,
                                  const QJsonObject *rec, const QString &meta);
void hashCacheCompactLocked(HashCacheState &st);
void hashCacheFlushAsync();
QString hashCacheMetaKey(const QString &path);
QJsonObject hashCacheLookup(const QString &key);
QJsonObject hashCacheLookupMeta(const QString &metaKey);
void hashCacheStore(const QString &key, const QJsonObject &recIn,
                           const QString &metaKey = QString());
void hashCacheResetForTest();
QString fileSha256(const QString &path);
QMutex &pinboardMutex();
QJsonArray loadPinboard(const QString &name = "default");
bool savePinboard(const QJsonArray &items, const QString &name = "default");
QStringList pinboardNames();
QString pinboardAdd(const QString &path, const QString &board = "default");
QStringList normalizedLocalPaths(const QStringList &in);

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
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
private:
    QImage m_img;
    double m_scale = 1;
    QPoint m_start, m_cur;
};
QString faceDestRoot();
void setFaceDestRoot(const QString &p);
QVector<QVector<float>> parseFacePayload(const QByteArray &raw);
QVector<float> normalizedVec(QVector<float> v);
QVector<QPair<int, QVector<float>>> folderPackFaces(const QString &dir);

struct FaceDest {
    QString name, path;
    QVector<float> centroid;
    int photos = 0;
};

struct FaceSortItem {
    QString path, destPath, destName;
    float score = 0;
};
FaceDest faceDestFor(const QString &path);
QPair<QVector<FaceDest>, QVector<FaceSortItem>> scanFaceSort(
        const QString &root, const QString &dir,
        const QHash<QString, QVector<QVector<float>>> &known);

class FaceSortDialog : public QDialog {
public:
    std::function<void()> onApprove, onSkip;
    explicit FaceSortDialog(QWidget *parent = nullptr);
    void setItem(const QPixmap &pm, const QString &text);
protected:
    void keyPressEvent(QKeyEvent *ev) override;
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
            // Names-first (big folders): entries shown from readdir
            // d_type alone; allEntries carries the filtered-out
            // names (hidden/category) for backfill + cache.
            bool namesOnly = false;
            QVector<Entry> allEntries;
            qint64 dirMtimeMs = 0;
        };
public:
    explicit FileView(QWidget *p = nullptr);
    bool modelBusy();
    bool m_transferActive = false;
    bool poolsIdle();
    void prepareClose();
    // Global-pool jobs capturing `this` must go through here:
    // closeViewAsync waits poolsIdle(), which counts these.
    // Untracked, a closed tab's view was deleted while its
    // embedding scan still called invokeMethod(this) -> segfault.
    template <typename F> void runGlobal(F fn) {
        auto jobs = m_globalJobs;
        ++(*jobs);
        (void)QtConcurrent::run([jobs, fn]() mutable {
            fn();
            --(*jobs);
        });
    }
    ~FileView() override;
    QString dir() const;
    void autoFaceSort();
    void setBrainText(const QString &t);
    int faceCheckedCount() const;
    void setPaneColorState(bool on, const QString & /*name*/, const QString &css);
    QPushButton *paneColorBtn() const;
    void setScrollBarsVisible(bool on);
    bool scrollBarsVisible() const;
    int scrollBarWidth() const;
    int entryCount() const;
    bool statPending() const { return m_statToken != 0; }
    void setSortModeForTest(int mode, bool dirsFirst);
    int loadedThumbCount() const;
    int thumbPoolActive() const;
    bool packReady() const;
    int hiddenDotCount() const;
    int embDone() const;
    int embTotal() const;
    bool searchMode() const;
    void setGridMode(bool g);
    bool gridMode() const;
    void setShowHidden(bool s);
    void setShowHiddenFiles(bool s);
    void setShowHiddenFolders(bool s);
    void reloadForHidden();
    void setShowSize(bool s);
    bool showHidden() const;
    bool showHiddenFiles() const;
    bool showHiddenFolders() const;
    bool categoryVisible(int cat) const;
    void setCategory(int cat, bool on);
    static QString folderKey(const QString &path);
    static QString trashFilesDir();
    static bool isTrashDir(const QString &path);
    static bool isInTrash(const QString &path);
    static QString dirDisplayName(const QString &path);
    void loadFolderCats(const QString &path);
    int hiddenTotal() const;
    QString hiddenLabel() const;
    void showEverything();
    QString displayLabel() const;
    QString pendingDir() const { return m_loadingDir; }
    void setDisplayLabel(const QString &l) { m_displayLabel = l; }
    bool kindVisible(Kind k) const;
    void setHideExt(bool s);
    QString displayName(const Entry &e) const;
    void navigate(const QString &path, bool pushHistory = true);
    void goBack();
    void goForward();
    void goUp();
    void refresh();
    void loadDir(const QString &path, bool resetScroll, int freshMode = 0);
    bool textEmbeddingCached(const QString &query, QVector<float> *out = nullptr);
    void pumpTextEmbedding();
    struct FilterSpec {
            QStringList tokens, tagTokens;
            QString semQuery;
            bool indexedOnly = false;
            bool semExplicit = false;
        };
    FilterSpec parseFilterQuery() const;
    void search(const QString &query);
    void ensureSemanticIndex();
    void refreshSearchFromIndex();
    void rerankSearch();
    void showSearchResults(const QString &query, const QVector<float> &semEmb,
                               bool semPending, bool preserveSelection = false);
    void invalidateIndex();
    bool hoverPath(const QString &path);
    void focusPaneFilter();
    bool eventFilter(QObject *obj, QEvent *ev) override;
    void setFilter(const QString &query);
    void setColorFilter(int bucket, float minFrac, const QString &name);
    static bool ensureColorWorker(Entry &e, const QHash<QString, QImage> &thumbImages,
                                      QHash<QString, PreviewPack> &packCache,
                                      QImage *imgOut = nullptr,
                                      bool needStats = true,
                                      bool allowWrite = true);
    bool filterActive() const {
        return !m_filterQuery.isEmpty() || m_colorBucket >= 0 ||
               m_simActive || !m_dupGroup.isEmpty();
    }
    void applyFilters();
    void finishFilterApply(bool /*scored*/);
    static QVector<float> embFromBytes(const QByteArray &b);
    static QVector<float> embFromBytesOld(const QByteArray &b);
    static QByteArray embToBytes(const QVector<float> &v);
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
    static QHash<QString, QPointer<FileView>> &embOwners();
    bool embBusy() const;
    void queueEmbeddings(bool background = false);
signals:
    void pathChanged(const QString &path);
    void hiddenChanged();
    void status(const QString &text);
    void focusRequested(const Entry &e);
    void quickEditRequested(const Entry &e);
    void focusMultiRequested(const QVector<Entry> &entries, bool unionSplit);
    void openInNewTab(const QString &path);
    void similarityChanged(const QString &path, const QPixmap &thumb);
    void embedProgress(int done, int total);
    void personTabRequested(const QVector<Entry> &entries, const QString &label,
                                const QVector<float> &emb);
    void duplicatesReady(const QHash<QString, int> &groups,
                             const QVector<Entry> &entries);
    void colorFilterRequested();
protected:
    int cols() const;
    double cellScale() const;
    int cellW() const;
    int cellH() const;
    int contentHeight() const;
    void visibleRange(int margin, int *first, int *last) const;
    void updateScroll();
    int barHeight() const;
    QRect cellRect(int i) const;
    int indexAt(const QPoint &pos) const;
    enum class SortMode { Name, NameDesc, ModifiedNew, ModifiedOld, SizeBig, SizeSmall, Type };
    void setSortMode(SortMode mode, bool dirsFirst);
    SortMode sortMode() const;
    bool dirsFirst() const;
    static void sortEntries(QVector<Entry> &entries, SortMode mode, bool dirsFirst);
    void paintEvent(QPaintEvent *ev) override;
    static QString elideMiddle(const QString &s, int max);
    void drawFormatIcon(QPainter &p, const QRect &box, const Entry &e);
    void setIconsEnabled(bool on);
    void drawGeneric(QPainter &p, const QRect &box, const Entry &e);
    void evictOffscreenThumbs();
    bool trimInactiveCaches(); // true if anything freed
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
    static SharedThumbs &sharedThumbs();
    static bool sharedThumbsOff();
    static QString thumbKey(const QString &path, qint64 mtime, qint64 size,
                                bool force, bool searchMode);
    static void sharedThumbInsert(const QString &key, const QPixmap &pm);
    static void applyThumb(const ThumbWaiter &w, const QPixmap &pm,
                               const QByteArray &jpeg, bool generated,
                               bool appendPack);
    static void finishThumbJob(const QString &key, const QImage &img,
                                   const QByteArray &jpeg, bool generated);
    void requestVisibleThumbs();
    // Names-first stat backfill: visible window first, then rest
    // in chunks; merge updates entries/base/all in place.
    struct StatResult { QString name; qint64 size = 0, mtime = 0;
                        bool isDir = false, ok = false; };
    void startStatBackfill(int token, const QString &path,
                           bool showHiddenFiles, bool showHiddenFolders);
    void mergeStats(const QVector<StatResult> &batch, bool finalBatch,
                    int token, const QString &path,
                    bool showHiddenFiles, bool showHiddenFolders);
    void statVisibleNow(const QStringList &names);
    static FileView *&previewOwner();
    static HoverPreview *&sharedPreview();
    static HoverPreview *ensureSharedPreview();
    HoverPreview *preview(); // ensure: host death nulls m_preview
    void closeOwnPreview();
    void closeAnyPreview();
    QStringList m_folderFiles;
    int m_folderIdx = 0;
    QString m_folderPreviewDir;
    qint64 m_folderDirMtime = -1;
    PreviewPack m_folderPack;
    QHash<QString, QPixmap> m_folderThumbs;
    quint64 m_folderScanGen = 0;
    bool m_folderScanPending = false;
    int m_folderPendingDelta = 0;
    QPoint m_stepCursor{-1, -1};
    void showPathPreview(const QString &path, Kind kind, const QPixmap &thumb);
    void saveFolderIdx();
    void startFolderScan(const QString &dir, const QString &keepPath = {});
    void refreshFolderFiles();
    void showFolderFile();
    void showHover();
    void closePreviewNow();
    void refreshHoverAtCursor();
    void stepHover(int delta);
    void ensureVisible(int i);
    QPixmap dragPixmap();
    void mouseMoveEvent(QMouseEvent *ev) override;
    void mousePressEvent(QMouseEvent *ev) override;
    void mouseDoubleClickEvent(QMouseEvent *ev) override;
    void wheelEvent(QWheelEvent *ev) override;
    void leaveEvent(QEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void showEvent(QShowEvent *e) override;
    void changeEvent(QEvent *e) override;
public:
    void revalidate();
private:
    void openEntry(int i, bool newTab = false);
    QSet<int> m_related;
    bool m_relatedHeld = false;
    bool m_rHeld = false, m_tHeld = false;
    QElapsedTimer m_rtTimer;
    int m_rtPending = 0;
    void computeRelated();
    void keyReleaseEvent(QKeyEvent *ev) override;
    void keyPressEvent(QKeyEvent *ev) override;
    void typeAhead(const QString &text);
    void pinTo(const Entry &e, const QString &board);
    void contextMenu(const QPoint &globalPos);
    void renameSelected();
    void trashSelected();
    static QString trashOriginalPath(const QString &trashedPath);
    void restoreSelected();
    void emptyTrash();
    void deleteSelected();
    static QStringList &clipPaths();
    static bool &clipCut();
    void copySelected(bool cut);
    QPair<int, int> runTransfer(const QStringList &paths, bool move, const QString &dest,
                                    const QHash<QString, int> &decisions,
                                    QVector<UndoOp> &undo, QStringList &newConflicts,
                                    bool *cancelledOut = nullptr);
    bool pastePaths(const QStringList &paths, bool move, const QString &destDir = QString(),
                        QPair<int, int> *resultOut = nullptr);
    void pasteHere();
    void dragEnterEvent(QDragEnterEvent *ev) override;
    void dragMoveEvent(QDragMoveEvent *ev) override;
    void dragLeaveEvent(QDragLeaveEvent *) override;
    QStringList m_lastTrashed;
    void trashPaths(const QStringList &paths);
    void dropPathsTo(const QStringList &paths, bool copy,
                         const QString &dest);
    void dropEvent(QDropEvent *ev) override;
private:
    QString m_dir;
    QVector<Entry> m_entries;
    QVector<Entry> m_baseEntries;
    QVector<Entry> m_statAll; // names-first: all names awaiting stat
    int m_statToken = 0;
    qint64 m_statDirMtimeMs = 0;
    std::shared_ptr<std::atomic<bool>> m_statCancel;
    QSet<QString> m_statInFlight;
    QString m_filterQuery;
    QString m_filterForceSem;
    int m_preserveFilterScroll = -1;
    QStringList m_filterKeepSelected; // merge-final re-filter only
    QString m_filterKeepCurrent;
    int m_colorBucket = -1;
    QString m_simRefPath;
    SimDesc m_simDesc;
    QVector<float> m_simDino, m_simClip;
    bool m_simActive = false;
public:
    quint64 m_simGen = 0;
    void setSimilarityImage(const QImage &imgIn, const QString &path);
    void searchByCrop(const QString &path);
    void setSimilarityRef(const QString &path);
    void clearSimilarity();
    bool similarityActive() const;
    void stopIndexing();
    void indexTree();
    void relinkPinboard(const QString &name);
    QString m_pinboardName;
    int m_loadToken = 0;
    QElapsedTimer m_loadClock;
    bool m_folderWorkDeferred = false;
    bool m_packThumbDeferred = false;
    bool m_evictDeferred = false;
    std::atomic<bool> m_closing{false};
    QString m_loadingDir;
    int m_hiddenDotFiles = 0;
    int m_hiddenDotFolders = 0;
    QString m_embLoadedDir, m_embScanDir;
    QString pinboardName() const;
    const QVector<Entry> &entriesSnapshot() const;
    // Approx retained bytes; seen sets dedupe shared pixmaps /
    // vectors across duplicate children of the same folder.
    qint64 memoryBytes(QSet<qint64> &seenPix,
                       QSet<const void *> &seenVec) const;
    static qint64 sharedThumbBytes();
    static void seedSharedThumbKeys(QSet<qint64> &seenPix);
    void setPersonEmb(const QVector<float> &e);
    QVector<float> personEmb() const;
    void forceRescan();
    void deepFaceScanVideos();
    void setVirtualEntries(const QVector<Entry> &entries, const QString &label);
    void openPinboard(const QString &name = "default", bool allowRelink = true);
    void findDuplicates();
    void compactPack();
    void regeneratePreviews(bool textOnly);
    void smoothPage(int dir);
    void closePreviewIfAny();
    void resetPreviewState();
    void modifierReleased();
    static FileView *previewOwnerView();
    HoverPreview *previewPtr() const;
    bool selectPath(const QString &path);
    // Path is the truth: index alone shifts content when a
    // reload inserts/resorts above the viewport (minimise
    // restore revalidate, downloads landing, mtime resort).
    struct ScrollAnchor {
        int index = 0; int intra = 0; int offset = 0;
        QString path;
    };
    ScrollAnchor scrollAnchor() const;
    int scrollOffset() const;
    void restoreScrollAnchor(const ScrollAnchor &a);
    void freezeScroll(); // minimise/deactivate: snapshot exact
    void thawScroll();   // restore: commit once geometry stable
    void commitScrollRestore();
    bool windowMinimized() const {
        return window() &&
               (window()->windowState() & Qt::WindowMinimized);
    }
    void applyScrollAnchor();
    qint64 entryDirCount(const QString &path) const;
    qint64 entrySize(const QString &path) const;
    qint64 entryMtime(const QString &path) const;
    int selectPathsForTest(const QStringList &paths);
    QStringList selectedPathsForTest() const;
    QVector<Entry> selectedEntries() const; // explicit selection only
    void trashSel();
    void restoreSel();
    void deleteSel();
    void emptyTrashNow();
    QStringList dropForTest(const QStringList &paths);
    static QString trashOrig(const QString &p);
    void focusHovered(bool unionSplit = false);
    bool previewKey(int key, Qt::KeyboardModifiers mods = Qt::NoModifier);
private:
    float m_colorMinFrac = 0.15f;
    QString m_colorName;
    SortMode m_sortMode = SortMode::Name;
    bool m_dirsFirst = true;
    PreviewPack m_pack;
    QMutex m_packMutex;
    std::atomic<bool> m_packReady{false};
    std::shared_ptr<std::atomic<int>> m_globalJobs =
        std::make_shared<std::atomic<int>>(0);
    QThreadPool m_pool;
    QThreadPool m_countPool;
    QThreadPool m_embPool;
    QThreadPool m_facePool;
    int m_embDone = 0, m_embTotal = 0;
    bool m_embIndexing = false;
    bool m_menuOpen = false;
    bool m_forceHover = false;
    QVector<float> m_personEmb;
    bool m_embScanComplete = false;
    std::atomic<quint64> m_embGen{0};
    std::atomic<int> m_embPending{0};
    static void decPending(std::atomic<int> &c);
    std::atomic<quint64> m_generation{0};
    QScrollBar *m_scroll;
    QLineEdit *m_paneFilter = nullptr;
    QWidget *m_filterBar = nullptr;
    QLabel *m_brainLabel = nullptr;
    QPushButton *m_paneColorBtn = nullptr;
    int m_lastDeselected = -1;
    int m_offset = 0, m_selected = -1, m_hover = -1, m_anchor = -1;
    int m_savedScroll = -1;
    ScrollAnchor m_pendingAnchor;
    bool m_hasPendingAnchor = false;
    QString m_pendingAnchorDir;
    // Per-child scroll memory: this view's anchor per folder.
    // Global folderScroll pixels are only a new-child fallback;
    // duplicate children must not overwrite each other.
    QHash<QString, ScrollAnchor> m_scrollByDir;
    int m_lastCols = 0, m_lastCellH = 0;
    // Exact per-child scroll anchor: captured on user scroll /
    // explicit restore only, never recaptured from a resize-
    // derived offset (row-start quantisation at intermediate
    // column counts drifted scrolls on minimise/restore,
    // worst with several children on the same folder).
    ScrollAnchor m_scrollAnchor;
    QString m_scrollAnchorDir;
    int m_scrollAnchorCellH = 0;
    bool m_scrollAnchorValid = false, m_restoringScroll = false;
    ScrollAnchor m_frozenAnchor;
    QString m_frozenDir;
    int m_frozenCellH = 0, m_frozenOffset = 0, m_frozenCols = 0;
    int m_frozenGeomCellH = 0;
    bool m_frozenValid = false, m_frozenThawed = false;
    // Restore-pending (Savant 1.5 trace): while true, nothing
    // may capture/clamp/revalidate scroll -- KDE restore runs
    // activation+reload+transient geometry together, and
    // Wayland minimise may send no WindowStateChange at all.
    bool m_scrollRestorePending = false;
    bool m_revalidateAfterRestore = false;
    QTimer m_scrollRestoreTimer;
    void captureScrollAnchor();
    QString scrollAnchorKey() const;
    bool m_filterWasActive = false;
    QSet<int> m_selection;
    int m_dropTarget = -1;
    bool m_dragOver = false;
    static bool &anyDragging();
    QStringList selectedPaths() const;
    void setSingleSelection(int i);
    QString m_displayLabel;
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
    QHash<QString, qint64> m_thumbFailed;
    QHash<QString, int> m_dupGroup;
    std::shared_ptr<std::atomic<bool>> m_dupCancel;
    double m_scrollTarget = 0, m_scrollVel = 0;
    QElapsedTimer m_pulseClock;
    QElapsedTimer m_evictClock;
    QElapsedTimer m_typeTimer;
    QElapsedTimer m_stepClock;
    QString m_typeBuffer;
    QFileSystemWatcher *m_watcher;
    QPointer<HoverPreview> m_preview; // shared; host may die first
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
    std::atomic<quint64> m_filterGen{0};
    bool m_filterRunning = false, m_filterPending = false;
    bool m_indexSemanticReady = false, m_indexSemanticLoading = false;
    bool m_indexSemanticWant = false;
    QHash<QString, SimDesc> m_simCache;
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
    static QVector<PlaceRow> gatherPlaces();
    void populate(const QVector<PlaceRow> &rows);
    void applyHighlight();
public slots:
    void queueRefresh();
    void refresh();
    void highlight(const QString &path);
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
    void huePicked(float hue);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
private:
    void pick(QMouseEvent *e);
};

class ColorPopup : public QWidget {
protected:
    void hideEvent(QHideEvent *e) override;
public:
    Q_OBJECT
    public:
        explicit ColorPopup(QWidget *p = nullptr)
            : QWidget(p, Qt::Popup | Qt::FramelessWindowHint) {
            setAttribute(Qt::WA_StyledBackground);
            setStyleSheet("ColorPopup{background:palette(window);"
                          "color:palette(window-text);}");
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
                                     "border:none;border-radius:4px;");
                else
                    b->setStyleSheet(QString("background:%1;border:none;border-radius:4px;")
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
    float amount() const;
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
    void highlightBlock(const QString &text) override;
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
            m_settleTimer.setSingleShot(true);
            m_settleTimer.setInterval(140);
            connect(&m_settleTimer, &QTimer::timeout, this,
                    [this] { if (!m_dragging) endViewCache(); });
        }
    void setItems(const QVector<Entry> &entries);
    void clearItems();
    int count() const;
    bool overlap() const;
    double fadePos() const;
    double zoom() const;
    int playingCount() const { return m_playingCount; }
    int decodeInFlightForTest() const { return m_decodeInFlight; }
    int decodeRanForTest() const { return m_decodeRan->load(); }
    bool panCached() const { return m_cacheMode; }
    QRectF itemRect(int i) const;
    void setOverlap(bool on);
    void setFade(double pos);
    void fit();
protected:
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void paintEvent(QPaintEvent *) override;
private:
    struct Item {
            Entry e;
            QImage img;
            QRectF rect;
            MpvWidget *mpv = nullptr;
            QPixmap cache;      // img pre-scaled to screen size
            QSize cacheFor;     // screen size cache was made for
            QSize cacheSrc;     // img size cache was made from
            QRect appliedGeom;
            bool appliedVisible = false;
            bool appliedPaused = true;
            bool want = false;
            qint64 lastWantMs = 0;
            bool decodeReq = false;
            int decodedDim = 0; // 0 = not decoded (lazy, huge sets)
            quint64 lastUsed = 0;
        };
    static QThreadPool *loadPool();
    double aspect(const Item &it) const;
    void layout();
    QRectF screenRect(const Item &it) const;
    QImage itemImage(Item &it);
    void paintItem(QPainter &p, int i, double opacity,
                   const QRect &clip);
    MpvWidget *ensureVideo(Item &it);
    void layoutMpv();
    void decodeItem(int i, int maxDim);
    void queueDecodeCheck();
    void requestVisibleDecodes();
    void evictDecoded();
    // Pan/zoom: snapshot the view (+margin) into one pixmap and
    // blit it while moving. No per-item repaint, no child-widget
    // geometry churn, videos hidden (and paused) until settle.
    void beginViewCache();
    void endViewCache();
    QVector<Item> m_items;
    QRectF m_bounds;
    double m_zoom = 1.0, m_fade = 0;
    QPointF m_pan, m_panStart;
    QPoint m_dragStart;
    bool m_overlap = false, m_dragging = false, m_userMoved = false;
    quint64 m_gen = 0;
    QTimer m_timer;
    QTimer m_settleTimer;
    QPixmap m_viewCache;
    bool m_cacheMode = false;
    double m_cacheZoom = 1.0;
    QPointF m_cachePan, m_cacheOrigin;
    int m_playingCount = 0;
    qint64 m_startWindowMs = 0;
    int m_startsInWindow = 0;
    bool m_startQueued = false;
    int m_decodeInFlight = 0;
    QVector<QFutureWatcher<QImage> *> m_decodeWatchers;
    std::shared_ptr<std::atomic<int>> m_decodeRan =
        std::make_shared<std::atomic<int>>(0);
    bool m_decodeQueued = false;
    bool m_repackQueued = false;
    quint64 m_useSeq = 0;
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
            m_mdBtn = new QPushButton("Preview", this);
            m_mdBtn->setCheckable(true);
            m_mdBtn->setFocusPolicy(Qt::NoFocus);
            m_mdBtn->setStyleSheet(
                "color:white;background:#333;border-radius:4px;"
                "padding:4px 12px;");
            m_mdBtn->hide();
            titleRow->addWidget(m_mdBtn);
            connect(m_mdBtn, &QPushButton::toggled, this,
                    [this](bool on) { setMarkdownPreview(on); });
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
            m_zoomLabel->setCursor(Qt::PointingHandCursor);
            m_zoomLabel->installEventFilter(this); // click = 100%
            m_zoomLabel->hide();
            m_hint = new QLabel(this);
            m_hint->setStyleSheet("color: #aaa;");
            lay->addWidget(m_hint);
            // image page
            m_selBox = new QWidget(this);
            m_selBox->setStyleSheet("background: rgba(80,200,255,70);border:none;");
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
    void openFocus(const Entry &e);
    void setMultiOverlap(bool on);
    bool multiOpen() const;
    MultiFocusCanvas *multiCanvas() const;
    void openMulti(const QVector<Entry> &entries);
    void applyTransform();
    void setMarkdownPreview(bool on);
    bool eventFilter(QObject *o, QEvent *e) override;
    void closeFocus();
    bool isOpen() const;
signals:
    void closed();
    void cropSearchRequested(const QString &path);
    void regionSearch(const QImage &region, const QString &path);
protected:
    void keyPressEvent(QKeyEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    QString sendTempPng(const QImage &img);
    void reverseSearch(const QString &engine, const QString &file);
    void addSendTo(QMenu *menu, const QString &path, const QImage &img);
    void showImageMenu(const QPoint &globalPos);
    void showSelMenu(const QPoint &globalPos);
    void updateSelBox();
    void mouseMoveEvent(QMouseEvent *e) override;
    bool videoSelGeometry(QImage &frame, QRect &dest);
    void finishSel(const QRect &r, const QImage &srcImg,
                       QSize shown, QPoint origin);
    void mouseReleaseEvent(QMouseEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *) override;
private:
    void pdfUpdateCount();
    void pdfGo(int page);
    void pdfPrefetch();
    static QThreadPool *pdfPool();
    void pdfRequest(int page, bool current);
    static void drawVisibleCrop(QPainter &p, const QImage &src,
                                    QSize shown, QPoint origin, QSize avail);
    void pdfRender();
    void renderImage();
    void updateZoomLabel();
    void scheduleSvgCrop(const QRectF &frac, QSize out);
    void requestSvgCrop();
    QLabel *m_title, *m_hint, *m_imageLabel;
    QPushButton *m_gridBtn = nullptr, *m_overlapBtn = nullptr;
    QPushButton *m_mdBtn = nullptr;
    QString m_mdSource; // markdown only; rendered on Preview press
    bool m_mdLoaded = false;
    bool m_textDark = true;
    MultiFocusCanvas *m_multi = nullptr;
    QSlider *m_fadeSlider = nullptr;
    QWidget *m_selBox = nullptr;
    QLabel *m_zoomLabel = nullptr;
    int m_rot = 0;
    bool m_flipH = false, m_flipV = false, m_invert = false;
    QPixmap m_backdrop;
    QPixmap m_backdropScaled; // backdrop+tint at window size
    qint64 m_backdropKey = 0;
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
    int m_pdfImgPage = 0;
    QMap<int, QImage> m_pdfCache;
    QMap<int, QImage> m_pdfCacheLo;
    QSet<int> m_pdfInFlight;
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
    QImage m_selSrcImg;
    quint64 m_loadGen = 0;
    qint64 m_renderImgKey = -1;
    int m_renderRot = 0;
    bool m_renderFlipH = false, m_renderFlipV = false, m_renderInvert = false;
    QImage m_xformImg;
    // SVG infinite zoom: vector re-render of visible crop only.
    QImage m_svgCrop;
    QRectF m_svgCropFrac;
    QRectF m_svgWantFrac;
    QSize m_svgWantOut;
    bool m_svgCropLimited = false; // cap/fallback: re-render gains 0
    quint64 m_svgGen = 0;
    QTimer *m_svgTimer = nullptr;
};
// Ctrl+D: duplicate an image, quick-edit the copy. Modelled on
// FocusOverlay (blurred backdrop, wheel zoom, drag pan) with a
// toolbar. One pending op at a time (crop/flip/annotate/box);
// Apply bakes it onto the undo stack, Done saves the duplicate,
// Discard deletes it. Images only; video later.
class QuickEditOverlay : public QWidget {
    Q_OBJECT
public:
    explicit QuickEditOverlay(QWidget *p = nullptr);
    void openEdit(const Entry &e);
    bool isOpen() const { return isVisible(); }
    // Test hooks / pure helpers.
    static QString duplicatePathFor(const QString &src);
    static QImage pixeliseRegion(QImage img, QRect r, int block);
    static QImage blurRegion(QImage img, QRect r, int radius);
    bool loadedForTest() const { return !m_img.isNull(); }
    QString dupPathForTest() const { return m_dupPath; }
    QSize imageSizeForTest() const { return m_img.size(); }
    int undoDepthForTest() const { return m_pos; }
    void setCropForTest(QRect r);
    void applyForTest() { applyPending(); }
    void undoForTest() { undo(); }
    void redoForTest() { redo(); }
    void flipForTest(bool horiz);
    void boxForTest(QRect r, bool blur, int amount);
    void strokeForTest(QVector<QPointF> pts);
    void doneForTest() { finish(true); }
    void discardForTest() { finish(false); }
signals:
    void closed(const QString &dupPath, bool kept);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void resizeEvent(QResizeEvent *) override;
private:
    enum class Tool { Pan, Crop, Draw, Text, Box };
    struct TextItem { QPointF pos; QString text; };
    void setTool(Tool t);
    void refreshBar();
    bool hasPending() const;
    void cancelPending();
    void applyPending();
    void pushHistory(QImage img);
    void undo();
    void redo();
    void finish(bool keep);
    void updateBoxPreview();
    QRectF shownRect() const; // image rect in overlay coords
    QPointF toImage(QPointF screen) const;
    QPointF toScreen(QPointF image) const;
    int cropHandleAt(QPointF screen) const; // 0-7, 8=inside, -1
    QWidget *m_bar = nullptr, *m_row2 = nullptr;
    QLabel *m_title = nullptr, *m_zoomLabel = nullptr;
    QLabel *m_sliderLabel = nullptr;
    QSlider *m_slider = nullptr;
    QVector<QPushButton *> m_toolBtns;
    QVector<QWidget *> m_drawWidgets, m_boxWidgets;
    QPushButton *m_applyBtn = nullptr, *m_cancelBtn = nullptr;
    QPushButton *m_undoBtn = nullptr, *m_redoBtn = nullptr;
    QPushButton *m_doneBtn = nullptr, *m_discardBtn = nullptr;
    QPushButton *m_pixelBtn = nullptr, *m_blurBtn = nullptr;
    QString m_srcPath, m_dupPath;
    bool m_copied = false; // dup holds a byte copy of the source
    bool m_reserved = false; // dup name is our O_EXCL placeholder
    bool m_active = false;   // a session owns m_dupPath
    QMessageBox *m_warnBox = nullptr;
    QImage m_img;
    QVector<QImage> m_history;
    int m_pos = 0, m_dropped = 0;
    QPixmap m_backdrop;
    double m_zoom = 1.0;
    QPointF m_pan;
    Tool m_tool = Tool::Pan;
    // Pending op (exactly one kind live at a time).
    QRectF m_crop;                 // image coords, Crop tool
    bool m_flipH = false, m_flipV = false;
    QVector<QVector<QPointF>> m_strokes;
    QVector<TextItem> m_texts;
    QRectF m_box;                  // image coords, Box tool
    bool m_boxBlur = false;
    QImage m_boxPreview;           // effected region only
    QColor m_penColor = QColor(255, 60, 60);
    int m_penSize = 6;
    // Drag state.
    bool m_dragging = false, m_panning = false, m_drawing = false;
    int m_cropDrag = -1;
    QPointF m_dragStart, m_panStart, m_cropStart;
    quint64 m_loadGen = 0;
    bool m_loading = false, m_discardOnLoad = false;
};
// Drag-a-tab snap segments: blue edge zones over the panes.
// Zone: 0 left, 1 right, 2 top, 3 bottom, -1 none.
class SnapOverlay : public QWidget {
public:
    int zone = -1;
    QString ghostText;
    QPoint ghostPos;
    explicit SnapOverlay(QWidget *parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        hide();
    }
    // Exact final child-pane size: splitter half minus handle.
    QRect zoneRect(int z) const {
        int w = width(), h = height();
        int cw = qMax(0, (w - 3) / 2), ch = qMax(0, (h - 3) / 2);
        switch (z) {
        case 0: return QRect(0, 0, cw, h);
        case 1: return QRect(w - cw, 0, cw, h);
        case 2: return QRect(0, 0, w, ch);
        default: return QRect(0, h - ch, w, ch);
        }
    }
    int zoneAt(QPoint p) const {
        if (!rect().contains(p)) return -1;
        double dl = double(p.x()) / width(), dr = 1 - dl;
        double dt = double(p.y()) / height(), db = 1 - dt;
        double m = qMin(qMin(dl, dr), qMin(dt, db));
        if (m > 0.2) return -1;
        return m == dl ? 0 : m == dr ? 1 : m == dt ? 2 : 3;
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        if (zone >= 0) // only the cursor's zone, exact size
            p.fillRect(zoneRect(zone), QColor(60, 140, 255, 110));
        if (!ghostText.isEmpty()) { // in-hand drag ghost
            QFont f = p.font(); f.setBold(true); p.setFont(f);
            int w = p.fontMetrics().horizontalAdvance(ghostText) + 24;
            QRect g(ghostPos + QPoint(14, 14), QSize(w, 28));
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(60, 140, 255, 170));
            p.drawRoundedRect(g, 6, 6);
            p.setPen(Qt::white);
            p.drawText(g, Qt::AlignCenter, ghostText);
        }
    }
};
// One child pane. EVERY pane is a child: a parent tab starts
// with one child and splits add more, recursively. The folder
// pill + hidden pill live here, one code path for all panes.
class ChildPane : public QWidget {
public:
    FileView *view = nullptr;
    QLabel *folderPill = nullptr;
    QLabel *hiddenPill = nullptr;
    bool pillsSuppressed = false;
    std::function<void(ChildPane *)> onActivate;
    std::function<void(ChildPane *, QPoint)> onMenu;
    std::function<void(ChildPane *, QPoint)> onDragMove;
    std::function<void(ChildPane *, QPoint, bool)> onDragRelease;
    explicit ChildPane(FileView *v) : view(v) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMinimumSize(0, 0);
        view->setMinimumSize(0, 0);
        view->setParent(this);
        folderPill = new QLabel(this);
        folderPill->setObjectName("childChip");
        folderPill->setFocusPolicy(Qt::NoFocus);
        folderPill->setContextMenuPolicy(Qt::CustomContextMenu);
        folderPill->installEventFilter(this);
        hiddenPill = new QLabel(this);
        hiddenPill->setObjectName("hiddenChip");
        hiddenPill->setFocusPolicy(Qt::NoFocus);
        hiddenPill->installEventFilter(this);
        connect(folderPill, &QWidget::customContextMenuRequested,
                this, [this](const QPoint &pos) {
                    if (onMenu) onMenu(this, folderPill->mapToGlobal(pos));
                });
        refreshPills();
    }
    void refreshPills() {
        if (!view) return;
        QString name = view->displayLabel();
        folderPill->setText(name);
        folderPill->setToolTip(view->dir());
        QString hidden = view->hiddenLabel();
        hiddenPill->setText(hidden);
        bool hot = folderPill->underMouse() || m_dragging;
        QString style = QString(
            "QLabel{border:none;border-radius:4px;padding:1px 8px;"
            "background:rgba(40,40,40,%1);color:rgba(255,255,255,%2);}")
            .arg(hot ? 225 : 175).arg(hot ? 255 : 235);
        folderPill->setStyleSheet(style); // colour = parent tab fill
        hiddenPill->setStyleSheet(style);
        layoutPills();
        folderPill->setVisible(!pillsSuppressed && !name.isEmpty());
        hiddenPill->setVisible(!pillsSuppressed && !hidden.isEmpty());
        folderPill->raise();
        hiddenPill->raise();
    }
    void layoutPills() {
        auto fit = [](QLabel *l) {
            l->adjustSize();
            l->resize(qMax(l->width(),
                l->fontMetrics().horizontalAdvance(l->text()) + 22),
                qMax(l->height(), 22));
        };
        fit(folderPill);
        fit(hiddenPill);
        folderPill->move(10, 8);
        hiddenPill->move(10 + folderPill->width() + 6, 8);
    }
protected:
    void resizeEvent(QResizeEvent *) override {
        if (view) view->setGeometry(rect());
        layoutPills();
        folderPill->raise();
        hiddenPill->raise();
    }
    bool eventFilter(QObject *obj, QEvent *ev) override {
        if (obj == hiddenPill &&
            ev->type() == QEvent::MouseButtonRelease) {
            auto *me = static_cast<QMouseEvent *>(ev);
            if (me->button() == Qt::LeftButton && view)
                view->showEverything();
            return true;
        }
        if (obj == folderPill) {
            if (ev->type() == QEvent::Enter ||
                ev->type() == QEvent::Leave) {
                QTimer::singleShot(0, this, [this] { refreshPills(); });
            } else if (ev->type() == QEvent::MouseButtonPress) {
                auto *me = static_cast<QMouseEvent *>(ev);
                if (me->button() == Qt::LeftButton) {
                    m_dragStart = me->globalPosition().toPoint();
                    m_dragging = false;
                    if (onActivate) onActivate(this);
                }
            } else if (ev->type() == QEvent::MouseMove) {
                auto *me = static_cast<QMouseEvent *>(ev);
                QPoint g = me->globalPosition().toPoint();
                if ((me->buttons() & Qt::LeftButton) &&
                    (g - m_dragStart).manhattanLength() > 12) {
                    m_dragging = true;
                    refreshPills();
                    if (onDragMove) onDragMove(this, g);
                }
            } else if (ev->type() == QEvent::MouseButtonRelease) {
                auto *me = static_cast<QMouseEvent *>(ev);
                if (me->button() == Qt::LeftButton) {
                    bool was = m_dragging;
                    m_dragging = false;
                    refreshPills();
                    if (onDragRelease)
                        onDragRelease(this,
                                      me->globalPosition().toPoint(), was);
                    return was;
                }
            }
        }
        return QWidget::eventFilter(obj, ev);
    }
private:
    QPoint m_dragStart;
    bool m_dragging = false;
};
// A parent tab: a recursive split tree of child panes.
// Root is one ChildPane, or a QSplitter of nodes (ChildPane /
// QSplitter), any hor/ver combination. Stashed = subtree hidden
// by F3 toggle, restored on next toggle.
class ParentPage : public QWidget {
public:
    QWidget *root = nullptr;
    QWidget *stashed = nullptr;
    explicit ParentPage(QWidget *r) {
        auto *lay = new QVBoxLayout(this);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(0);
        setRoot(r);
    }
    void setRoot(QWidget *r) {
        if (root && root != r) {
            layout()->removeWidget(root);
            // Hide old root only if new root is null or unrelated;
            // if one contains the other (split/collapse), the old
            // root is still part of the live tree.
            if (!r || (!root->isAncestorOf(r) &&
                       !r->isAncestorOf(root))) {
                root->setParent(this);
                root->hide();
            }
        }
        root = r;
        if (root) {
            root->setParent(this);
            root->setSizePolicy(QSizePolicy::Expanding,
                                QSizePolicy::Expanding);
            static_cast<QVBoxLayout *>(layout())->addWidget(root, 1);
            root->show();
        }
    }
    static void collect(QWidget *node, QList<ChildPane *> &out) {
        if (!node) return;
        if (auto *leaf = dynamic_cast<ChildPane *>(node)) {
            out << leaf;
            return;
        }
        if (auto *sp = qobject_cast<QSplitter *>(node))
            for (int i = 0; i < sp->count(); ++i)
                collect(sp->widget(i), out);
    }
    QList<ChildPane *> leaves() const {
        QList<ChildPane *> out;
        collect(root, out);
        collect(stashed, out);
        return out;
    }
    QList<ChildPane *> visibleLeaves() const {
        QList<ChildPane *> out;
        collect(root, out);
        return out;
    }
    FileView *firstView() const {
        auto ls = visibleLeaves();
        return ls.isEmpty() ? nullptr : ls.first()->view;
    }
    bool contains(FileView *v) const {
        for (ChildPane *leaf : leaves())
            if (leaf->view == v) return true;
        return false;
    }
};
// Parent tab bar: folder colour is the tab BACKGROUND fill,
// selected (full) and deselected (blended toward window), not
// font colour. QTabBar has no per-tab background API, so paint
// tabs ourselves: fill + text, no outlines. Close buttons are
// child widgets and paint on top as before.
class PhotonTabBar : public QTabBar {
public:
    explicit PhotonTabBar(QWidget *parent = nullptr)
        : QTabBar(parent) {
        connect(this, &QTabBar::tabMoved, this,
                [this](int from, int to) {
                    if (from >= 0 && from < m_fills.size() &&
                        to >= 0 && to < m_fills.size())
                        m_fills.move(from, to);
                });
    }
    void setTabFill(int i, const QColor &c) {
        if (i < 0) return;
        if (m_fills.size() <= i) m_fills.resize(i + 1);
        if (m_fills[i] == c) return;
        m_fills[i] = c;
        update(tabRect(i));
    }
    QColor tabFill(int i) const {
        return i >= 0 && i < m_fills.size() ? m_fills[i] : QColor();
    }
protected:
    void tabInserted(int i) override {
        if (i <= m_fills.size()) m_fills.insert(i, QColor());
    }
    void tabRemoved(int i) override {
        if (i >= 0 && i < m_fills.size()) m_fills.removeAt(i);
    }
    void paintEvent(QPaintEvent *ev) override {
        QPainter p(this);
        p.fillRect(rect(), palette().window());
        p.setRenderHint(QPainter::Antialiasing, true);
        for (int i = 0; i < count(); ++i) {
            QRect r = tabRect(i);
            if (!r.intersects(ev->rect())) continue;
            bool sel = i == currentIndex();
            QColor fill = tabFill(i);
            QRect box = r.adjusted(1, 1, -1, 0);
            p.setPen(Qt::NoPen);
            if (fill.isValid()) {
                QColor bg = fill;
                if (!sel) { // deselected: same colour, muted
                    QColor win = palette().window().color();
                    bg = QColor((fill.red() * 45 + win.red() * 55) / 100,
                                (fill.green() * 45 + win.green() * 55) / 100,
                                (fill.blue() * 45 + win.blue() * 55) / 100);
                }
                p.setBrush(bg);
                p.drawRoundedRect(box, 4, 4);
            } else if (sel) {
                p.setBrush(palette().highlight());
                p.drawRoundedRect(box, 4, 4);
            } else if (r.contains(mapFromGlobal(QCursor::pos()))) {
                QColor hov = palette().midlight().color();
                hov.setAlpha(120);
                p.setBrush(hov);
                p.drawRoundedRect(box, 4, 4);
            }
            QFont f = font();
            f.setBold(sel);
            p.setFont(f);
            QColor tc = tabTextColor(i); // drag glow yellow wins
            if (!tc.isValid()) {
                if (fill.isValid()) {
                    // Luminance of the painted bg (muted when
                    // deselected): yellow/lime stay light muted,
                    // palette text (white, dark theme) unreadable.
                    QColor bg = fill;
                    if (!sel) {
                        QColor win = palette().window().color();
                        bg = QColor((fill.red() * 45 + win.red() * 55) / 100,
                                    (fill.green() * 45 + win.green() * 55) / 100,
                                    (fill.blue() * 45 + win.blue() * 55) / 100);
                    }
                    double lum = 0.299 * bg.red() +
                                 0.587 * bg.green() +
                                 0.114 * bg.blue();
                    tc = lum > 150 ? QColor(20, 20, 20)
                                   : QColor(255, 255, 255);
                } else if (sel)
                    tc = palette().highlightedText().color();
                else
                    tc = palette().text().color();
            }
            QRect tr = r.adjusted(8, 0, -6, 0);
            if (tabButton(i, QTabBar::RightSide))
                tr.setRight(tr.right() - 16);
            QIcon icon = tabIcon(i);
            if (!icon.isNull()) {
                icon.paint(&p, QRect(tr.x(), r.y() + (r.height() - 16) / 2,
                                     16, 16));
                tr.setLeft(tr.left() + 20);
            }
            p.setPen(tc);
            p.drawText(tr, Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(tabText(i),
                                                   Qt::ElideRight,
                                                   tr.width()));
        }
    }
private:
    QVector<QColor> m_fills;
};
class PhotonTabs : public QTabWidget {
public:
    explicit PhotonTabs(QWidget *parent = nullptr)
        : QTabWidget(parent) {
        setTabBar(new PhotonTabBar(this));
    }
    PhotonTabBar *photonBar() {
        return static_cast<PhotonTabBar *>(tabBar());
    }
};
// ---------------------------------------------------------------- main window
class MainWindow : public QMainWindow {
    Q_OBJECT
    protected:
        void changeEvent(QEvent *e) override {
            QMainWindow::changeEvent(e);
            if (e->type() == QEvent::WindowStateChange) {
                auto *wse = static_cast<QWindowStateChangeEvent *>(e);
                bool wasMin = wse->oldState() & Qt::WindowMinimized;
                bool isMin = windowState() & Qt::WindowMinimized;
                if (isMin && !wasMin)
                    forEachView([](FileView *fv) {
                        fv->freezeScroll();
                    });
                else if (wasMin && !isMin)
                    forEachView([](FileView *fv) { fv->thawScroll(); });
            }
            if (e->type() == QEvent::ActivationChange) {
                // Wayland: compositor minimise may deliver only
                // deactivation, no WindowStateChange. Freeze is
                // idempotent; thaw debounces to stable geometry.
                // No immediate revalidate: it reloads mid-restore
                // and clamps/recaptures scroll (deferred to commit).
                if (isActiveWindow())
                    forEachView([](FileView *fv) { fv->thawScroll(); });
                else
                    forEachView([](FileView *fv) { fv->freezeScroll(); });
            }
        }
public:
    void hoverFile(const QString &path);
    FocusOverlay *ensureFocusOverlay();
    void focusFile(const QString &path);
    FocusOverlay *focusOverlay() const;
    QuickEditOverlay *ensureQuickEdit();
    ColorPopup *ensureColorPopup();
    TerminalPanel *ensureTerminal();
    void showColorPopup(QWidget *anchor);
    void clearColorFilter();
    static QString resolveGoToFolder(QString input, QString *error = nullptr);
    bool goToFolderPath(const QString &input, FileView *target = nullptr);
    void showGoToFolder(FileView *target = nullptr);
    void navigatePlace(const QString &path, FileView *v, QTabWidget *tw);
    QMenu *buildPathMenu(FileView *v, QTabWidget *tw, QWidget *parent);
    QMenu *buildPlacesMenu(FileView *v, QTabWidget *tw, QWidget *parent);
    explicit MainWindow(const QString &startDir);
    bool restoreSession();
    void saveSession();
    void closeEvent(QCloseEvent *ev) override;
    FileView *view();
    static FileView *pageView(QWidget *w) {
        if (auto *fv = qobject_cast<FileView *>(w)) return fv;
        if (auto *leaf = dynamic_cast<ChildPane *>(w)) return leaf->view;
        if (auto *pp = dynamic_cast<ParentPage *>(w)) return pp->firstView();
        return nullptr;
    }
    ParentPage *parentPageOf(FileView *v) const {
        for (int i = 0; m_tabs && i < m_tabs->count(); ++i) {
            auto *pp = dynamic_cast<ParentPage *>(m_tabs->widget(i));
            if (pp && pp->contains(v)) return pp;
        }
        return nullptr;
    }
    int parentIndexOf(FileView *v) const {
        auto *pp = parentPageOf(v);
        return pp ? m_tabs->indexOf(pp) : -1;
    }
    ParentPage *currentParent() const {
        return m_tabs ? dynamic_cast<ParentPage *>(
                            m_tabs->currentWidget()) : nullptr;
    }
    static ChildPane *leafOf(FileView *v) {
        for (QWidget *w = v; w; w = w->parentWidget())
            if (auto *leaf = dynamic_cast<ChildPane *>(w)) return leaf;
        return nullptr;
    }
    void activateView(FileView *v);
    template <typename F> void forEachView(F fn) {
            for (int i = 0; m_tabs && i < m_tabs->count(); ++i)
                if (auto *pp = dynamic_cast<ParentPage *>(
                        m_tabs->widget(i)))
                    for (ChildPane *leaf : pp->leaves())
                        if (leaf->view) fn(leaf->view);
        }
    void maybeUnloadModels();
    static QColor tabColorFor(const QString &path);
    QTabWidget *m_dragGlowTabs = nullptr;
    int m_dragGlowIndex = -1;
    QColor m_dragGlowSaved;
    void setDragTabGlow(QTabWidget *tw, int idx);
    void clearDragTabGlow();
    void ensureCloseButtons(QTabWidget *tw);
    void setupTabWidget(QTabWidget *tw);
    void moveTabToOtherPane(QTabWidget *from, int idx, int zone = 1);
    // Parent/children recursive splits. Zone: 0L 1R 2T 3B.
    ChildPane *wrapLeaf(FileView *v);
    FileView *makeView(const QString &dir);
    bool splitLeaf(ParentPage *pp, ChildPane *target,
                   QWidget *node, int zone);
    FileView *splitCopy(ChildPane *target, int zone);
    void makeChild(QWidget *parent, QWidget *page, int zone = 1,
                   ChildPane *target = nullptr);
    void promoteLeaf(ChildPane *leaf);
    void closeLeaf(ChildPane *leaf);
    void closeParent(QWidget *page);
    void detachNode(ParentPage *pp, QWidget *node);
    int nodeDepth(QWidget *node) const;
    QString parentLabel(ParentPage *pp) const;
    void refreshParentTabs();
    void updatePills();
    QVariantMap serializeNode(QWidget *node) const;
    QWidget *restoreNode(const QVariantMap &m, int depth = 0);
    ChildPane *leafAtGlobal(QPoint globalPos) const;
    int snapZoneAt(QPoint globalPos);
    void showSnap(QPoint globalPos, const QString &ghost = QString());
    void hideSnap();
    void refreshMemory();
    void toggleSplit();
    void setSplitLayout(int zone); // split active leaf copy
    bool handlePaneEvent(QObject *obj, QEvent *ev);
    void closeViewAsync(QWidget *w);
    FileView *addTab(const QString &dir, QTabWidget *tw = nullptr);
    FileView *addVirtualTab(const QVector<Entry> &entries, const QString &label);
private:
    void applyTheme(const QString &name);
public:
    void showSearchPopup();
    static QString titleFolderName(const QString &dir);
    static QString composeTitle(const QStringList &dirs,
                                    const QString &ram = QString());
    void syncChrome();
protected:
    void refreshEmbTooltip();
    bool eventFilter(QObject *obj, QEvent *ev) override;
private:
    void setIconsEnabled(bool on);
    void setHwDecode(bool on);
    void buildMenus();
    PhotonTabs *m_tabs = nullptr;
    FileView *m_dummyView = nullptr;
    FileView *m_activeView = nullptr;
    FocusOverlay *m_focus = nullptr;
    QuickEditOverlay *m_quickEdit = nullptr;
    QPoint m_tabDragStart;
    int m_tabDragIndex = -1;
    QTabWidget *m_tabDragSource = nullptr;
    int m_splitZone = 1;
    SnapOverlay *m_snap = nullptr;
    ChildPane *m_snapTarget = nullptr;
    QWidget *m_tabDragPage = nullptr;
    QWidget *m_tabDragPrevParent = nullptr;
    QWidget *m_tabDropParent = nullptr;
    QWidget *m_tabDropCandidate = nullptr;
    qint64 m_tabDropSince = 0;
    bool m_pillDragging = false;
    QLineEdit *m_searchEdit, *m_filterEdit;
    QTimer m_searchDebounce, m_filterDebounce;
    TerminalPanel *m_terminal = nullptr;
    QSplitter *m_vsplit = nullptr;
    QPushButton *m_colorBtn = nullptr;
    QPushButton *m_iconsBtn = nullptr, *m_hwBtn = nullptr;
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
int runPackLockChild(int argc, char **argv, int i);
void benchWatchdog(int secs, const char *what);
int main(int argc, char **argv);

// CLI modes (tests.cpp / bench.cpp)
int runTransferTests();
int runFaceSortTest(const QStringList &args);
int runBenchModes(const QStringList &args);
