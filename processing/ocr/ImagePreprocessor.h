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

    /// Result of a page-orientation estimate.
    struct OrientationEstimate
    {
        /// Clockwise rotation to apply to make the page upright: 0, 90, 180
        /// or 270. Matches Tesseract OSD's orient_deg. Left at 0 when the
        /// estimate is not confident enough to act on.
        int degrees = 0;
        /// 0.0 to 1.0. Callers must not rotate on a low value.
        double confidence = 0.0;
    };

    [[nodiscard]] static QImage toGrayscale(const QImage &source);
    [[nodiscard]] static QImage globalThreshold(const QImage &source, int threshold = 128);
    [[nodiscard]] static QImage adaptiveThreshold(const QImage &source, int windowRadius = 8,
                                                  int offset = 10);
    [[nodiscard]] static QImage medianDenoise(const QImage &source, int radius = 1);
    [[nodiscard]] static QImage stretchContrast(const QImage &source);

    /// Flattens uneven illumination or scanner shading by estimating the page
    /// background as the median of tiles and dividing it out. Returns a
    /// grayscale image; the input is never modified.
    [[nodiscard]] static QImage flattenBackground(const QImage &source);

    /// Removes connected ink components smaller than minComponentSize pixels,
    /// keeping text, punctuation and thin strokes intact.
    [[nodiscard]] static QImage removeSpeckles(const QImage &source, int minComponentSize = 4);

    /// Crops the empty border around the ink bounding box, keeping margin
    /// pixels of safety space. Never removes more than maxFractionPerSide of
    /// the page on any side, and returns the original image when no confident
    /// content is found.
    [[nodiscard]] static QImage cropToContent(const QImage &source, int margin = 8,
                                             double maxFractionPerSide = 0.25);

    /// Returns the angle, in degrees, that would make the text lines
    /// horizontal. Pass it to deskew() to correct the image.
    [[nodiscard]] static double estimateSkewAngle(const QImage &source);
    [[nodiscard]] static QImage deskew(const QImage &source, double angleDegrees);

    /// Detects 0/90/180/270 page orientation from ink run-length asymmetry
    /// and margin statistics. Deterministic; used when Tesseract OSD data is
    /// unavailable.
    [[nodiscard]] static OrientationEstimate detectOrientation(const QImage &source);

    /// Rotates by a multiple of 90 degrees, clockwise for positive values.
    [[nodiscard]] static QImage rotate(const QImage &source, int degrees);

    /// Scales the image down so its longest side is at most maxDimension.
    /// Images already within the limit are returned unchanged.
    [[nodiscard]] static QImage normalizeResolution(const QImage &source, int maxDimension);

    /// Runs the steps selected in options in a sensible order.
    [[nodiscard]] static QImage preprocess(const QImage &source, const OcrOptions &options);
};

} // namespace averunie
