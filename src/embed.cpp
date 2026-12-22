#include <QThreadPool>
#include "embed.h"
#include "onnxruntime_c_api.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QMutex>
#include <QSettings>
#include <QRegularExpression>
#include <QStandardPaths>
#include <dlfcn.h>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <malloc.h>
#include <QDateTime>

namespace Embed {
static void ignoreStatus(OrtStatus *s) { if (s) { /* best-effort calls */ } }
static QMutex g_mutex;
static const OrtApi *g_api = nullptr;
static OrtEnv *g_env = nullptr;
static OrtSession *g_dino = nullptr, *g_clipVision = nullptr, *g_clipText = nullptr;
static OrtSession *g_yunet = nullptr, *g_sface = nullptr;
static bool g_triedLoad = false;
static std::atomic<qint64> g_lastUsedMs{0};
static void touchUsed() { g_lastUsedMs = QDateTime::currentMSecsSinceEpoch(); }
qint64 lastUsedMs() { return g_lastUsedMs.load(); }
bool sessionsLoaded() {
    return g_dino || g_clipVision || g_clipText || g_yunet || g_sface;
}
static int g_clipSize = -1;

QString modelsDir() {
    QString env = qEnvironmentVariable("PHOTON_MODELS");
    if (!env.isEmpty()) return env;
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           "/photon/models";
}
static QString modelPath(const QString &name) { return modelsDir() + "/" + name; }
bool modelAvailable(Model m) {
    return QFile::exists(modelPath(m == Model::Dino ? "dino.onnx" : "clip-vision.onnx"));
}
static bool loadOrt() {
    if (g_triedLoad) return g_api != nullptr;
    g_triedLoad = true;
    const char *candidates[] = {nullptr, "libonnxruntime.so.1", "libonnxruntime.so"};
    QString local = modelPath("libonnxruntime.so.1");
    QByteArray localUtf8 = local.toUtf8();
    candidates[0] = localUtf8.constData();
    void *handle = nullptr;
    for (const char *c : candidates) {
        handle = dlopen(c, RTLD_NOW | RTLD_LOCAL);
        if (handle) break;
    }
    if (!handle) return false;
    auto getBase = reinterpret_cast<const OrtApiBase *(*)()>(dlsym(handle, "OrtGetApiBase"));
    if (!getBase) return false;
    g_api = getBase()->GetApi(ORT_API_VERSION);
    if (!g_api) return false;
    if (g_api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "photon", &g_env)) return false;
    return true;
}
bool available() {
    QMutexLocker lock(&g_mutex);
    return loadOrt() && (modelAvailable(Model::Dino) || modelAvailable(Model::Clip));
}
// Per-session input/output names + the CPU memory info, queried once
// instead of on every inference. All callers hold g_mutex, so no extra
// locking; resetSessions() drops the cache with the sessions.
struct SessionIo {
    OrtSession *sess = nullptr;
    QByteArray inName;
    QVector<QByteArray> outNames;
};
static QVector<SessionIo> g_sessionIo;
static OrtMemoryInfo *g_cpuMem = nullptr;
static OrtMemoryInfo *cpuMemInfo() {
    if (!g_cpuMem)
        ignoreStatus(g_api->CreateCpuMemoryInfo(OrtArenaAllocator,
                                                OrtMemTypeDefault, &g_cpuMem));
    return g_cpuMem;
}
static const SessionIo &sessionIo(OrtSession *sess) {
    for (const SessionIo &io : g_sessionIo)
        if (io.sess == sess) return io;
    SessionIo io;
    io.sess = sess;
    OrtAllocator *alloc = nullptr;
    ignoreStatus(g_api->GetAllocatorWithDefaultOptions(&alloc));
    char *name = nullptr;
    ignoreStatus(g_api->SessionGetInputName(sess, 0, alloc, &name));
    if (name) { io.inName = name; alloc->Free(alloc, name); }
    size_t outCount = 0;
    ignoreStatus(g_api->SessionGetOutputCount(sess, &outCount));
    for (size_t i = 0; i < outCount; ++i) {
        name = nullptr;
        ignoreStatus(g_api->SessionGetOutputName(sess, i, alloc, &name));
        io.outNames.push_back(name ? QByteArray(name) : QByteArray());
        if (name) alloc->Free(alloc, name);
    }
    g_sessionIo.push_back(io);
    return g_sessionIo.last();
}
void resetSessions() {
    QMutexLocker lock(&g_mutex);
    if (!g_api) return;
    g_sessionIo.clear();
    if (g_cpuMem) { g_api->ReleaseMemoryInfo(g_cpuMem); g_cpuMem = nullptr; }
    for (OrtSession **slot : {&g_dino, &g_clipVision, &g_clipText, &g_yunet, &g_sface}) {
        if (*slot) g_api->ReleaseSession(*slot);
        *slot = nullptr;
    }
    g_clipSize = -1;
}
void unloadSessions() {
    if (!sessionsLoaded()) return;
    resetSessions(); // locks g_mutex: waits out any in-flight inference
    malloc_trim(0);
}
void unloadTextSession() {
    QMutexLocker lock(&g_mutex);
    if (!g_api || !g_clipText) return;
    g_sessionIo.erase(std::remove_if(g_sessionIo.begin(), g_sessionIo.end(),
        [](const SessionIo &io){ return io.sess == g_clipText; }), g_sessionIo.end());
    g_api->ReleaseSession(g_clipText);
    g_clipText = nullptr;
}
static OrtSession *session(OrtSession *&slot, const QString &file) {
    if (slot) return slot;
    if (!loadOrt() || !QFile::exists(modelPath(file))) return nullptr;
    OrtSessionOptions *opts = nullptr;
    ignoreStatus(g_api->CreateSessionOptions(&opts));
    // Silence ORT graph warnings (old SFace exporter initializers etc).
    if (g_api->SetSessionLogSeverityLevel)
        ignoreStatus(g_api->SetSessionLogSeverityLevel(opts, 3)); // ERROR
    int threads = QSettings("photon", "photon").value("indexThreads", 3).toInt();
    ignoreStatus(g_api->SetIntraOpNumThreads(opts, threads)); // 0 = all cores
    ignoreStatus(g_api->SetInterOpNumThreads(opts, 1));
    // RSS was ~2GB: ORT arenas hoard. Trade tiny speed for memory.
    if (g_api->DisableCpuMemArena) ignoreStatus(g_api->DisableCpuMemArena(opts));
    if (g_api->DisableMemPattern) ignoreStatus(g_api->DisableMemPattern(opts));
    if (g_api->SetSessionGraphOptimizationLevel)
        ignoreStatus(g_api->SetSessionGraphOptimizationLevel(opts, ORT_DISABLE_ALL));
    QByteArray path = modelPath(file).toUtf8();
    OrtStatus *st = g_api->CreateSession(g_env, path.constData(), opts, &slot);
    g_api->ReleaseSessionOptions(opts);
    if (st) { g_api->ReleaseStatus(st); slot = nullptr; }
    return slot;
}
// Resize shortest edge to `shortEdge`, center-crop to `crop`, NCHW float.
static QVector<float> preprocess(const QImage &src, int shortEdge, int crop,
                                 const float mean[3], const float stdv[3]) {
    QImage img = src.convertToFormat(QImage::Format_RGB888);
    double scale = double(shortEdge) / qMin(img.width(), img.height());
    img = img.scaled(qRound(img.width() * scale), qRound(img.height() * scale),
                     Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    int x0 = (img.width() - crop) / 2, y0 = (img.height() - crop) / 2;
    img = img.copy(x0, y0, crop, crop);
    QVector<float> out(3 * crop * crop);
    for (int y = 0; y < crop; ++y) {
        const uchar *line = img.constScanLine(y);
        for (int x = 0; x < crop; ++x)
            for (int c = 0; c < 3; ++c)
                out[c * crop * crop + y * crop + x] =
                    (line[x * 3 + c] / 255.0f - mean[c]) / stdv[c];
    }
    return out;
}
static QVector<float> runImage(OrtSession *sess, QVector<float> &input, int crop,
                               int takeFirst /*CLS token dim or 0=all*/) {
    if (!sess) return {};
    int64_t dims[4] = {1, 3, crop, crop};
    OrtValue *inVal = nullptr;
    ignoreStatus(g_api->CreateTensorWithDataAsOrtValue(cpuMemInfo(), input.data(),
                                          input.size() * sizeof(float), dims, 4,
                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inVal));
    const SessionIo &io = sessionIo(sess);
    const char *inNames[] = {io.inName.constData()};
    const char *outNames[] = {io.outNames.isEmpty() ? nullptr
                                                    : io.outNames[0].constData()};
    OrtValue *outVal = nullptr;
    OrtStatus *st = g_api->Run(sess, nullptr, inNames, &inVal, 1, outNames, 1, &outVal);
    QVector<float> result;
    if (!st && outVal) {
        float *data = nullptr;
        ignoreStatus(g_api->GetTensorMutableData(outVal, reinterpret_cast<void **>(&data)));
        OrtTensorTypeAndShapeInfo *info = nullptr;
        ignoreStatus(g_api->GetTensorTypeAndShape(outVal, &info));
        size_t count = 0;
        ignoreStatus(g_api->GetTensorShapeElementCount(info, &count));
        int n = takeFirst > 0 ? qMin<int>(takeFirst, int(count)) : int(count);
        result = QVector<float>(data, data + n);
        g_api->ReleaseTensorTypeAndShapeInfo(info);
    }
    if (st) { qWarning("photon embed run: %s", g_api->GetErrorMessage(st)); g_api->ReleaseStatus(st); }
    if (outVal) g_api->ReleaseValue(outVal);
    g_api->ReleaseValue(inVal);
    double norm = 0;
    for (float v : result) norm += double(v) * v;
    norm = std::sqrt(norm);
    if (norm > 0) for (float &v : result) v /= float(norm);
    return result;
}
QVector<float> image(const QImage &img, Model m) {
    touchUsed();
    if (img.isNull()) return {};
    QMutexLocker lock(&g_mutex);
    if (m == Model::Dino) {
        static const float mean[3] = {0.485f, 0.456f, 0.406f};
        static const float stdv[3] = {0.229f, 0.224f, 0.225f};
        auto input = preprocess(img, 256, 224, mean, stdv);
        return runImage(session(g_dino, "dino.onnx"), input, 224, 0); // CLS dim auto (768 ViT-B)
    }
    static const float mean[3] = {0, 0, 0};
    static const float stdv[3] = {1, 1, 1}; // MobileCLIP2: plain [0,1]
    // MobileCLIP2-B takes 224px, S0/S2 take 256px (marker from download).
    if (g_clipSize < 0) {
        QFile marker(modelsDir() + "/clip-variant.txt");
        g_clipSize = (marker.open(QIODevice::ReadOnly) &&
                    QString::fromUtf8(marker.readAll()).trimmed() == "b") ? 224 : 256;
    }
    auto input = preprocess(img, g_clipSize, g_clipSize, mean, stdv);
    return runImage(session(g_clipVision, "clip-vision.onnx"), input, g_clipSize, 0);
}
// ---- CLIP byte-level BPE tokenizer (vocab/merges from tokenizer.json)
struct Tokenizer {
    QHash<QString, int> vocab;
    QHash<QString, int> mergeRank;
    bool loaded = false;
    bool load() {
        if (loaded) return !vocab.isEmpty();
        loaded = true;
        QFile f(modelPath("tokenizer.json"));
        if (!f.open(QIODevice::ReadOnly)) return false;
        QJsonObject model = QJsonDocument::fromJson(f.readAll())
                                .object().value("model").toObject();
        QJsonObject v = model.value("vocab").toObject();
        for (auto it = v.begin(); it != v.end(); ++it) vocab[it.key()] = it.value().toInt();
        QJsonArray merges = model.value("merges").toArray();
        for (int i = 0; i < merges.size(); ++i)
            mergeRank[merges[i].toString()] = i;
        return !vocab.isEmpty();
    }
};
static QChar byteToUnicode(int b) {
    // GPT-2 byte encoder ranges.
    if ((b >= 33 && b <= 126) || (b >= 161 && b <= 172) || (b >= 174 && b <= 255))
        return QChar(b);
    static int extra = 0;
    // Map remaining bytes to 256+n in order; precompute via table.
    static int table[256];
    static bool init = false;
    if (!init) {
        init = true;
        int n = 0;
        for (int i = 0; i < 256; ++i) {
            if ((i >= 33 && i <= 126) || (i >= 161 && i <= 172) || (i >= 174 && i <= 255))
                table[i] = i;
            else
                table[i] = 256 + n++;
        }
    }
    (void)extra;
    return QChar(table[b]);
}
static QVector<int64_t> tokenize(const QString &query) {
    static Tokenizer tok;
    if (!tok.load()) return {};
    QString text = query.toLower().simplified();
    static QRegularExpression re(
        "'s|'t|'re|'ve|'m|'ll|'d|[\\p{L}]+|[\\p{N}]|[^\\s\\p{L}\\p{N}]+");
    QVector<int64_t> ids;
    ids.push_back(49406);
    auto it = re.globalMatch(text);
    while (it.hasNext() && ids.size() < 76) {
        QString piece = it.next().captured(0);
        QByteArray bytes = piece.toUtf8();
        QStringList symbols;
        for (int i = 0; i < bytes.size(); ++i)
            symbols << QString(byteToUnicode(uchar(bytes[i])));
        if (!symbols.isEmpty()) symbols.last() += "</w>";
        while (symbols.size() > 1) {
            int bestRank = INT_MAX, bestIdx = -1;
            for (int i = 0; i + 1 < symbols.size(); ++i) {
                int rank = tok.mergeRank.value(symbols[i] + " " + symbols[i + 1], INT_MAX);
                if (rank < bestRank) { bestRank = rank; bestIdx = i; }
            }
            if (bestIdx < 0 || bestRank == INT_MAX) break;
            symbols[bestIdx] += symbols[bestIdx + 1];
            symbols.removeAt(bestIdx + 1);
        }
        for (const QString &s : symbols) {
            int id = tok.vocab.value(s, -1);
            if (id >= 0 && ids.size() < 76) ids.push_back(id);
        }
    }
    ids.push_back(49407);
    while (ids.size() < 77) ids.push_back(0);
    return ids;
}
QVector<float> text(const QString &query) {
    touchUsed();
    QMutexLocker lock(&g_mutex);
    OrtSession *sess = session(g_clipText, "clip-text.onnx");
    if (!sess) return {};
    QVector<int64_t> ids = tokenize(query);
    if (ids.isEmpty()) return {};
    int64_t dims[2] = {1, 77};
    OrtValue *inVal = nullptr;
    ignoreStatus(g_api->CreateTensorWithDataAsOrtValue(cpuMemInfo(), ids.data(),
                                          ids.size() * sizeof(int64_t), dims, 2,
                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &inVal));
    // Input name varies by export; cached from the session (sessionIo).
    const SessionIo &io = sessionIo(sess);
    const char *inNames[] = {io.inName.constData()};
    const char *outNames[] = {io.outNames.isEmpty() ? nullptr
                                                    : io.outNames[0].constData()};
    OrtValue *outVal = nullptr;
    OrtStatus *st = g_api->Run(sess, nullptr, inNames, &inVal, 1, outNames, 1, &outVal);
    QVector<float> result;
    if (!st && outVal) {
        float *data = nullptr;
        ignoreStatus(g_api->GetTensorMutableData(outVal, reinterpret_cast<void **>(&data)));
        OrtTensorTypeAndShapeInfo *info = nullptr;
        ignoreStatus(g_api->GetTensorTypeAndShape(outVal, &info));
        size_t count = 0;
        ignoreStatus(g_api->GetTensorShapeElementCount(info, &count));
        result = QVector<float>(data, data + int(count));
        g_api->ReleaseTensorTypeAndShapeInfo(info);
    }
    if (st) g_api->ReleaseStatus(st);
    if (outVal) g_api->ReleaseValue(outVal);
    g_api->ReleaseValue(inVal);
    double norm = 0;
    for (float v : result) norm += double(v) * v;
    norm = std::sqrt(norm);
    if (norm > 0) for (float &v : result) v /= float(norm);
    return result;
}
QVector<float> textEnsemble(const QString &query) {
    // CLIP is phrasing/spelling sensitive; averaging caption-style prompts
    // stabilises matches ("forest" vs "forrest" weirdness).
    QVector<float> sum;
    for (const QString &p : {query, "a photo of " + query, "an image of " + query}) {
        QVector<float> v = text(p);
        if (v.isEmpty()) continue;
        if (sum.isEmpty()) sum = v;
        else for (int i = 0; i < sum.size(); ++i) sum[i] += v[i];
    }
    double norm = 0;
    for (float v : sum) norm += double(v) * v;
    norm = std::sqrt(norm);
    if (norm > 0) for (float &v : sum) v /= float(norm);
    return sum;
}
float cosine(const QVector<float> &a, const QVector<float> &b) {
    if (a.size() != b.size() || a.isEmpty()) return -1;
    double s = 0;
    for (int i = 0; i < a.size(); ++i) s += double(a[i]) * b[i];
    return float(s); // both L2-normalized
}
// ---- YuNet face detection + SFace recognition ---------------------------
// YuNet (OpenCV zoo 2023mar): input [1,3,640,640] BGR 0..255 (stretch
// resize) -- the exported model has FIXED 640
// dims; feeding 320 made every Run fail and detection silently return
// no faces. Outputs cls/obj/bbox/kps per stride 8/16/32.
// SFace: 112x112 landmark-aligned crop, RGB raw 0..255 (normalisation is
// baked into the model; (x-127.5)/128 made every identity vector nearly
// identical, cosine ~0.96 between different people), 128-d output.
bool faceModelsAvailable() {
    return QFile::exists(modelPath("yunet.onnx")) &&
           QFile::exists(modelPath("sface.onnx"));
}
// Multi-output variant of runImage: returns output name -> flat floats.
static QHash<QString, QVector<float>> runMulti(OrtSession *sess,
                                               QVector<float> &input,
                                               int w, int h) {
    QHash<QString, QVector<float>> results;
    if (!sess) return results;
    int64_t dims[4] = {1, 3, h, w};
    OrtValue *inVal = nullptr;
    ignoreStatus(g_api->CreateTensorWithDataAsOrtValue(
        cpuMemInfo(), input.data(), input.size() * sizeof(float), dims, 4,
        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inVal));
    const SessionIo &io = sessionIo(sess);
    const size_t outCount = size_t(io.outNames.size());
    QVector<const char *> outNames;
    for (const QByteArray &n : io.outNames) outNames.push_back(n.constData());
    const char *inNames[] = {io.inName.constData()};
    QVector<OrtValue *> outVals(int(outCount), nullptr);
    OrtStatus *st = g_api->Run(sess, nullptr, inNames, &inVal, 1,
                               outNames.data(), outCount, outVals.data());
    if (!st) {
        for (size_t i = 0; i < outCount; ++i) {
            if (!outVals[i]) continue;
            float *data = nullptr;
            ignoreStatus(g_api->GetTensorMutableData(
                outVals[i], reinterpret_cast<void **>(&data)));
            OrtTensorTypeAndShapeInfo *info = nullptr;
            ignoreStatus(g_api->GetTensorTypeAndShape(outVals[i], &info));
            size_t count = 0;
            ignoreStatus(g_api->GetTensorShapeElementCount(info, &count));
            if (data && !io.outNames[int(i)].isEmpty())
                results[QString::fromUtf8(io.outNames[int(i)])] =
                    QVector<float>(data, data + int(count));
            g_api->ReleaseTensorTypeAndShapeInfo(info);
        }
    } else {
        qWarning("photon yunet run: %s", g_api->GetErrorMessage(st));
        g_api->ReleaseStatus(st);
    }
    for (OrtValue *v : outVals) if (v) g_api->ReleaseValue(v);
    g_api->ReleaseValue(inVal);
    return results;
}
struct RawFace {
    QRectF box;          // pixels in original image
    QPointF kps[5];      // landmarks, original image pixels
    float score = 0;
};
static float iou(const QRectF &a, const QRectF &b) {
    QRectF inter = a.intersected(b);
    if (inter.isEmpty()) return 0;
    double u = a.width() * a.height() + b.width() * b.height() -
               inter.width() * inter.height();
    return u > 0 ? float(inter.width() * inter.height() / u) : 0;
}
// Similarity transform (scale+rotation+translation) src -> dst, least
// squares via complex arithmetic. Returns [a,b,tx,ty]: dst = (a*x-b*y+tx,
// b*x+a*y+ty). Identity-ish fallback on degenerate input.
static void similarityTransform(const QPointF src[5], const QPointF dst[5],
                                double out[4]) {
    double msx = 0, msy = 0, mdx = 0, mdy = 0;
    for (int i = 0; i < 5; ++i) {
        msx += src[i].x(); msy += src[i].y();
        mdx += dst[i].x(); mdy += dst[i].y();
    }
    msx /= 5; msy /= 5; mdx /= 5; mdy /= 5;
    double numRe = 0, numIm = 0, den = 0;
    for (int i = 0; i < 5; ++i) {
        double sx = src[i].x() - msx, sy = src[i].y() - msy;
        double dx = dst[i].x() - mdx, dy = dst[i].y() - mdy;
        // (dx + i dy) * conj(sx + i sy)
        numRe += dx * sx + dy * sy;
        numIm += dy * sx - dx * sy;
        den += sx * sx + sy * sy;
    }
    if (den < 1e-9) { out[0] = 1; out[1] = 0; out[2] = 0; out[3] = 0; return; }
    double a = numRe / den, b = numIm / den;
    out[0] = a; out[1] = b;
    out[2] = mdx - (a * msx - b * msy);
    out[3] = mdy - (b * msx + a * msy);
}
// Warp original RGB image into the 112x112 SFace template using landmarks.
static QVector<float> alignFace(const QImage &rgb, const QPointF kps[5]) {
    static const QPointF tmpl[5] = {
        {38.2946, 51.6963}, {73.5318, 51.5014}, {56.0252, 71.7366},
        {41.5493, 92.3655}, {70.7299, 92.2041}};
    double m[4];
    similarityTransform(kps, tmpl, m);
    double det = m[0] * m[0] + m[1] * m[1];
    if (det < 1e-12) return {};
    // Inverse: src = R^-1 (dst - t), R = [[a,-b],[b,a]]
    QVector<float> out(3 * 112 * 112);
    for (int y = 0; y < 112; ++y) {
        for (int x = 0; x < 112; ++x) {
            double dx = x - m[2], dy = y - m[3];
            double sx = (m[0] * dx + m[1] * dy) / det;
            double sy = (-m[1] * dx + m[0] * dy) / det;
            int x0 = qBound(0, int(std::floor(sx)), rgb.width() - 1);
            int y0 = qBound(0, int(std::floor(sy)), rgb.height() - 1);
            int x1 = qMin(x0 + 1, rgb.width() - 1);
            int y1 = qMin(y0 + 1, rgb.height() - 1);
            double fx = qBound(0.0, sx - x0, 1.0);
            double fy = qBound(0.0, sy - y0, 1.0);
            const uchar *r0 = rgb.constScanLine(y0);
            const uchar *r1 = rgb.constScanLine(y1);
            for (int c = 0; c < 3; ++c) {
                double v = (r0[x0 * 3 + c] * (1 - fx) + r0[x1 * 3 + c] * fx) * (1 - fy) +
                           (r1[x0 * 3 + c] * (1 - fx) + r1[x1 * 3 + c] * fx) * fy;
                out[c * 112 * 112 + y * 112 + x] = float(v); // SFace: raw RGB 0..255
            }
        }
    }
    return out;
}
QVector<Face> faces(const QImage &img) {
    touchUsed();
    QVector<Face> result;
    if (img.isNull()) return result;
    QMutexLocker lock(&g_mutex);
    OrtSession *det = session(g_yunet, "yunet.onnx");
    if (!det) return result;
    const int S = 640; // fixed input size of face_detection_yunet_2023mar
    QImage rgb = img.convertToFormat(QImage::Format_RGB888);
    // Letterbox (preserve aspect) instead of stretch: wide group photos
    // otherwise squash faces until YuNet misses them.
    double lbScale = qMin(double(S) / rgb.width(), double(S) / rgb.height());
    int lbW = qMax(1, qRound(rgb.width() * lbScale));
    int lbH = qMax(1, qRound(rgb.height() * lbScale));
    int lbX = (S - lbW) / 2, lbY = (S - lbH) / 2;
    QImage small(S, S, QImage::Format_RGB888);
    small.fill(Qt::black);
    {
        QImage scaled = rgb.scaled(lbW, lbH, Qt::IgnoreAspectRatio,
                                   Qt::SmoothTransformation);
        for (int y = 0; y < lbH; ++y)
            memcpy(small.scanLine(lbY + y) + lbX * 3, scaled.constScanLine(y), lbW * 3);
    }
    QVector<float> input(3 * S * S);
    for (int y = 0; y < S; ++y) {
        const uchar *line = small.constScanLine(y);
        for (int x = 0; x < S; ++x)
            for (int c = 0; c < 3; ++c) // BGR order, raw 0..255
                input[c * S * S + y * S + x] = line[x * 3 + (2 - c)];
    }
    auto outs = runMulti(det, input, S, S);
    if (outs.isEmpty()) return result;
    double sx = 1.0 / lbScale, sy = 1.0 / lbScale;
    QVector<RawFace> raw;
    for (int stride : {8, 16, 32}) {
        const QVector<float> &cls = outs.value(QString("cls_%1").arg(stride));
        const QVector<float> &obj = outs.value(QString("obj_%1").arg(stride));
        const QVector<float> &bbox = outs.value(QString("bbox_%1").arg(stride));
        const QVector<float> &kps = outs.value(QString("kps_%1").arg(stride));
        int grid = S / stride;
        int n = grid * grid;
        if (cls.size() < n || obj.size() < n || bbox.size() < n * 4 ||
            kps.size() < n * 10)
            continue;
        for (int i = 0; i < n; ++i) {
            float score = std::sqrt(qMax(0.0f, cls[i]) * qMax(0.0f, obj[i]));
            if (score < 0.6f) continue;
            int col = i % grid, row = i / grid;
            float cx = (col + bbox[i * 4 + 0]) * stride;
            float cy = (row + bbox[i * 4 + 1]) * stride;
            float w = std::exp(bbox[i * 4 + 2]) * stride;
            float h = std::exp(bbox[i * 4 + 3]) * stride;
            RawFace f;
            f.score = score;
            f.box = QRectF((cx - w / 2 - lbX) * sx, (cy - h / 2 - lbY) * sy,
                           w * sx, h * sy);
            for (int k = 0; k < 5; ++k)
                f.kps[k] = QPointF(((col + kps[i * 10 + k * 2]) * stride - lbX) * sx,
                                   ((row + kps[i * 10 + k * 2 + 1]) * stride - lbY) * sy);
            raw.push_back(f);
        }
    }
    std::sort(raw.begin(), raw.end(),
              [](const RawFace &a, const RawFace &b) { return a.score > b.score; });
    QVector<RawFace> kept;
    for (const RawFace &f : raw) {
        bool suppressed = false;
        for (const RawFace &k : kept)
            if (iou(f.box, k.box) > 0.3f) { suppressed = true; break; }
        if (!suppressed) kept.push_back(f);
    }
    OrtSession *rec = session(g_sface, "sface.onnx");
    for (const RawFace &f : kept) {
        // Small/low-confidence faces give noisy identity vectors:
        // skip them for recognition (they poison clusters).
        if (f.box.width() < 40 || f.score < 0.75f) continue;
        Face face;
        face.score = f.score;
        face.box = QRectF(f.box.x() / rgb.width(), f.box.y() / rgb.height(),
                          f.box.width() / rgb.width(),
                          f.box.height() / rgb.height());
        if (rec) {
            QVector<float> aligned = alignFace(rgb, f.kps);
            if (!aligned.isEmpty())
                face.emb = runImage(rec, aligned, 112, 0); // L2-normalized
        }
        result.push_back(face);
    }
    return result;
}
void warmup() {
    // Session creation (hundreds of MB) must never block the UI thread.
    QThreadPool::globalInstance()->start([] {
        QImage tiny(64, 64, QImage::Format_RGB32);
        tiny.fill(Qt::gray);
        if (modelAvailable(Model::Dino)) image(tiny, Model::Dino);
        if (modelAvailable(Model::Clip)) image(tiny, Model::Clip);
        // text tower loads lazily for labels/queries, then unloads
    });
}
} // namespace Embed
