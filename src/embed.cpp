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

namespace Embed {
static void ignoreStatus(OrtStatus *s) { if (s) { /* best-effort calls */ } }
static QMutex g_mutex;
static const OrtApi *g_api = nullptr;
static OrtEnv *g_env = nullptr;
static OrtSession *g_dino = nullptr, *g_clipVision = nullptr, *g_clipText = nullptr;
static bool g_triedLoad = false;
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
void resetSessions() {
    QMutexLocker lock(&g_mutex);
    if (!g_api) return;
    for (OrtSession **slot : {&g_dino, &g_clipVision, &g_clipText}) {
        if (*slot) g_api->ReleaseSession(*slot);
        *slot = nullptr;
    }
    g_clipSize = -1;
}
static OrtSession *session(OrtSession *&slot, const QString &file) {
    if (slot) return slot;
    if (!loadOrt() || !QFile::exists(modelPath(file))) return nullptr;
    OrtSessionOptions *opts = nullptr;
    ignoreStatus(g_api->CreateSessionOptions(&opts));
    int threads = QSettings("photon", "photon").value("indexThreads", 3).toInt();
    ignoreStatus(g_api->SetIntraOpNumThreads(opts, threads)); // 0 = all cores
    ignoreStatus(g_api->SetInterOpNumThreads(opts, 1));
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
    OrtMemoryInfo *mem = nullptr;
    ignoreStatus(g_api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem));
    int64_t dims[4] = {1, 3, crop, crop};
    OrtValue *inVal = nullptr;
    ignoreStatus(g_api->CreateTensorWithDataAsOrtValue(mem, input.data(),
                                          input.size() * sizeof(float), dims, 4,
                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inVal));
    OrtAllocator *alloc = nullptr;
    ignoreStatus(g_api->GetAllocatorWithDefaultOptions(&alloc));
    char *inName = nullptr, *outName = nullptr;
    ignoreStatus(g_api->SessionGetInputName(sess, 0, alloc, &inName));
    ignoreStatus(g_api->SessionGetOutputName(sess, 0, alloc, &outName));
    const char *inNames[] = {inName};
    const char *outNames[] = {outName};
    OrtValue *outVal = nullptr;
    OrtStatus *st = g_api->Run(sess, nullptr, inNames, &inVal, 1, outNames, 1, &outVal);
    if (inName) alloc->Free(alloc, inName);
    if (outName) alloc->Free(alloc, outName);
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
    g_api->ReleaseMemoryInfo(mem);
    double norm = 0;
    for (float v : result) norm += double(v) * v;
    norm = std::sqrt(norm);
    if (norm > 0) for (float &v : result) v /= float(norm);
    return result;
}
QVector<float> image(const QImage &img, Model m) {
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
    QMutexLocker lock(&g_mutex);
    OrtSession *sess = session(g_clipText, "clip-text.onnx");
    if (!sess) return {};
    QVector<int64_t> ids = tokenize(query);
    if (ids.isEmpty()) return {};
    OrtMemoryInfo *mem = nullptr;
    ignoreStatus(g_api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem));
    int64_t dims[2] = {1, 77};
    OrtValue *inVal = nullptr;
    ignoreStatus(g_api->CreateTensorWithDataAsOrtValue(mem, ids.data(),
                                          ids.size() * sizeof(int64_t), dims, 2,
                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &inVal));
    // Input name varies by export; ask the session.
    OrtAllocator *alloc = nullptr;
    ignoreStatus(g_api->GetAllocatorWithDefaultOptions(&alloc));
    char *inName = nullptr, *outName = nullptr;
    ignoreStatus(g_api->SessionGetInputName(sess, 0, alloc, &inName));
    ignoreStatus(g_api->SessionGetOutputName(sess, 0, alloc, &outName));
    const char *inNames[] = {inName};
    const char *outNames[] = {outName};
    OrtValue *outVal = nullptr;
    OrtStatus *st = g_api->Run(sess, nullptr, inNames, &inVal, 1, outNames, 1, &outVal);
    if (outName) alloc->Free(alloc, outName);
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
    if (inName) alloc->Free(alloc, inName);
    if (outVal) g_api->ReleaseValue(outVal);
    g_api->ReleaseValue(inVal);
    g_api->ReleaseMemoryInfo(mem);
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
} // namespace Embed

void warmup() {
    // Session creation (hundreds of MB) must never block the UI thread.
    QThreadPool::globalInstance()->start([] {
        QImage tiny(64, 64, QImage::Format_RGB32);
        tiny.fill(Qt::gray);
        if (modelAvailable(Model::Dino)) image(tiny, Model::Dino);
        if (modelAvailable(Model::Clip)) image(tiny, Model::Clip);
        text("warmup");
    });
}
