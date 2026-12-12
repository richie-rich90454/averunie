#pragma once

#include <QRectF>
#include <QString>
#include <QVector>

#include "core/domain/DocumentModel.h"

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
    /// Canonical blocks in reading order, reconstructed from the recognized
    /// words. Empty when no words were recognized.
    QVector<Block> blocks;

    /// Clockwise rotation applied to make the page upright (0, 90, 180 or
    /// 270), matching Tesseract OSD's orient_deg. Zero when no correction ran
    /// or the estimate was not confident.
    int orientationDegrees = 0;
    /// Confidence of the orientation estimate, 0.0 to 1.0.
    double orientationConfidence = 0.0;

    [[nodiscard]] bool isEmpty() const { return text.isEmpty() && words.isEmpty(); }
};

/// Inputs for a recognition run. The preprocess flags are deliberately
/// individual so the workspace can expose each step.
struct OcrOptions
{
    QString language = QStringLiteral("eng");
    OcrMode mode = OcrMode::Balanced;
    OcrEngineKind engine = OcrEngineKind::Automatic;

    /// Detect 0/90/180/270 page orientation and rotate the page upright
    /// before recognition when the estimate is confident.
    bool correctOrientation = true;

    bool preprocessGrayscale = true;
    bool preprocessThreshold = true;
    bool preprocessAdaptiveThreshold = true;
    bool preprocessDeskew = true;
    bool preprocessDenoise = false;
    bool preprocessContrast = true;
    /// Crop away empty page borders around the detected content.
    /// Off by default: cropping changes the coordinate space, so recognized
    /// boxes would no longer be normalized to the page the caller supplied.
    /// Enable it only when the cropped image itself is the page of interest.
    bool preprocessCrop = false;
    /// Estimate and flatten the page background before thresholding.
    bool preprocessBackgroundCleanup = true;
    /// Remove connected ink components smaller than preprocessSpeckleSize.
    bool preprocessRemoveSpeckles = false;
    /// Maximum fraction of the page that cropping may remove per side.
    double preprocessCropMaxFraction = 0.25;
    /// Minimum connected-component size, in pixels, kept by speckle removal.
    int preprocessSpeckleSize = 4;
    int maxDimension = 4000;
    /// A prepared page longer than this on either side is recognized in
    /// overlapping tiles instead of one pass. 0 disables tiling.
    int tileThresholdDimension = 4000;
    /// Pixel overlap between adjacent tiles, so words on a tile edge are
    /// seen whole by at least one tile.
    int tileOverlap = 100;
};

} // namespace averunie
