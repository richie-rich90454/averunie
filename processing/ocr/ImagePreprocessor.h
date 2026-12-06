#pragma once

#include <QImage>

#include "OcrTypes.h"

namespace averunie {

/// Pure QImage-based preparation steps for OCR. Every function returns a new
/// image; the input is never modified.
class ImagePreprocessor
{
public:
    ImagePreprocessor() = delete;

    [[nodiscard]] static QImage toGrayscale(const QImage &source);
    [[nodiscard]] static QImage globalThreshold(const QImage &source, int threshold = 128);
    [[nodiscard]] static QImage adaptiveThreshold(const QImage &source, int windowRadius = 8,
                                                  int offset = 10);
    [[nodiscard]] static QImage medianDenoise(const QImage &source, int radius = 1);
    [[nodiscard]] static QImage stretchContrast(const QImage &source);

    /// Returns the angle, in degrees, that would make the text lines
    /// horizontal. Pass it to deskew() to correct the image.
    [[nodiscard]] static double estimateSkewAngle(const QImage &source);
    [[nodiscard]] static QImage deskew(const QImage &source, double angleDegrees);

    /// Scales the image down so its longest side is at most maxDimension.
    /// Images already within the limit are returned unchanged.
    [[nodiscard]] static QImage normalizeResolution(const QImage &source, int maxDimension);

    /// Runs the steps selected in options in a sensible order.
    [[nodiscard]] static QImage preprocess(const QImage &source, const OcrOptions &options);
};

} // namespace averunie
