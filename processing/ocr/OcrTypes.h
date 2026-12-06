#pragma once

#include <QRectF>
#include <QString>
#include <QVector>

namespace averunie {

/// Which recognition backend to use. Automatic picks the best available
/// provider, preferring Tesseract on the CPU.
enum class OcrEngineKind
{
    Automatic,
    Tesseract,
    Onnx
};

/// Trade-off between speed and recognition effort.
enum class OcrMode
{
    Fast,
    Balanced,
    Accuracy
};

/// One recognized word. The bounding box is normalized to the page image
/// (0.0 to 1.0, top-left origin), so it survives resizing.
struct OcrWord
{
    QString text;
    QRectF boundingBox;
    double confidence = 0.0; ///< 0.0 to 1.0.
};

/// A recognized text line and the words that compose it.
struct OcrLine
{
    QString text;
    QRectF boundingBox;
    double confidence = 0.0;
    QVector<OcrWord> words;
};

/// Everything one engine produced for one page image.
struct OcrPageResult
{
    QVector<OcrWord> words;
    QVector<OcrLine> lines;
    QString text;
    QString language;
    double meanConfidence = 0.0;
    QString engineName;

    [[nodiscard]] bool isEmpty() const { return text.isEmpty() && words.isEmpty(); }
};

/// Inputs for a recognition run. The preprocess flags are deliberately
/// individual so the workspace can expose each step.
struct OcrOptions
{
    QString language = QStringLiteral("eng");
    OcrMode mode = OcrMode::Balanced;
    OcrEngineKind engine = OcrEngineKind::Automatic;

    bool preprocessGrayscale = true;
    bool preprocessThreshold = true;
    bool preprocessAdaptiveThreshold = true;
    bool preprocessDeskew = true;
    bool preprocessDenoise = false;
    bool preprocessContrast = true;
    int maxDimension = 4000;
};

} // namespace averunie
