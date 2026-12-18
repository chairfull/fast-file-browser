#pragma once
#include <QString>
#include <QVector>
#include <QImage>

// Local image/text embeddings (DINOv2 + MobileCLIP2-S0) via dlopen'd
// onnxruntime. Everything degrades gracefully when models/lib are absent.
// Models live in ~/.local/share/photon/models/ (see README), never in vaults.
namespace Embed {
enum class Model { Dino, Clip };
bool available();                 // ORT lib + at least one model present
bool modelAvailable(Model m);
void resetSessions();
void warmup();                    // load sessions off the UI thread             // drop loaded sessions (model files replaced)
QString modelsDir();
QVector<float> image(const QImage &img, Model m);   // L2-normalized, empty on failure
QVector<float> text(const QString &query);          // MobileCLIP text tower
QVector<float> textEnsemble(const QString &query);  // averaged prompt phrasings
float cosine(const QVector<float> &a, const QVector<float> &b);
} // namespace Embed
