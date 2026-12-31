#pragma once
#include <QString>
#include <QVector>
#include <QImage>
#include <QRectF>
#include <atomic>
extern std::atomic<int> g_indexThreads;

// Local image/text embeddings (DINOv2 + MobileCLIP2-S0) via dlopen'd
// onnxruntime. Everything degrades gracefully when models/lib are absent.
// Models live in ~/.local/share/photon/models/ (see README), never in vaults.
namespace Embed {
enum class Model { Dino, Clip };
bool available();                 // ORT lib + at least one model present
bool modelAvailable(Model m);
void resetSessions();
void unloadTextSession(); // free CLIP text tower; reloads on demand
void unloadSessions();    // free ALL sessions + malloc_trim; reload lazily
bool sessionsLoaded();
qint64 lastUsedMs();      // last inference start/end (epoch ms), 0 = never
void warmup();                    // load sessions off the UI thread             // drop loaded sessions (model files replaced)
QString modelsDir();
QVector<float> image(const QImage &img, Model m);   // L2-normalized, empty on failure
QVector<float> text(const QString &query);          // MobileCLIP text tower
QVector<float> textEnsemble(const QString &query);  // averaged prompt phrasings
float cosine(const QVector<float> &a, const QVector<float> &b);
// YuNet detection + SFace recognition (yunet.onnx + sface.onnx in modelsDir).
// box is normalized to 0..1 relative to the input image; emb is the
// L2-normalized 128-d SFace identity vector (empty if SFace unavailable).
struct Face { QRectF box; QVector<float> emb; float score = 0; };
bool faceModelsAvailable();
QVector<Face> faces(const QImage &img);
} // namespace Embed
