#include "ImagePreprocessor.h"

#include <QPainter>
#include <QPoint>
#include <QRect>
#include <QRectF>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace averunie {
namespace {

QImage rotateImage(const QImage &source, double degrees)
{
    if (source.isNull() || std::abs(degrees) < 1e-6) {
        return source;
    }

    const QTransform rotation = QTransform().rotate(degrees);
    const QRectF bounds = rotation.mapRect(QRectF(source.rect()));

    // Paint through a well-supported surface, then restore the source format,
    // so grayscale and indexed images rotate correctly too.
    QImage canvas(bounds.size().toSize(), QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::white);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    QTransform placement;
    placement.translate(-bounds.left(), -bounds.top());
    placement.rotate(degrees);
    painter.setTransform(placement);
    painter.drawImage(0, 0, source);
    painter.end();

    if (source.format() == QImage::Format_ARGB32_Premultiplied) {
        return canvas;
    }
    return canvas.convertToFormat(source.format());
}

struct OrientationStats
{
    /// Positive when vertical ink runs are longer than horizontal ones, which
    /// is what horizontal text lines produce. Rotated text flips the sign.
    double axis = 0.0;
    /// Positive when the left margin is narrower than the right one, which is
    /// what left-aligned upright text produces. Upside-down text flips it.
    double alignment = 0.0;
    double ink = 0.0; ///< Ink pixels measured.
};

/// Measures how much a binary image (ink == 0 on white) looks like upright,
/// left-aligned text. The run-length asymmetry tells horizontal text lines
/// from vertical ones; the margin asymmetry tells upright from upside down.
OrientationStats analyzeUpright(const QImage &binary)
{
    OrientationStats stats;
    const int width = binary.width();
    const int height = binary.height();
    if (width < 4 || height < 4) {
        return stats;
    }

    std::vector<int> lefts;
    std::vector<int> rights;
    int ink = 0;
    int horizontalRuns = 0;
    for (int y = 0; y < height; ++y) {
        const uchar *line = binary.constScanLine(y);
        bool inRun = false;
        int left = -1;
        int right = -1;
        for (int x = 0; x < width; ++x) {
            if (line[x] == 0) {
                ++ink;
                if (!inRun) {
                    ++horizontalRuns;
                    inRun = true;
                }
                if (left < 0) {
                    left = x;
                }
                right = x;
            } else {
                inRun = false;
            }
        }
        if (left >= 0) {
            lefts.push_back(left);
            rights.push_back(right);
        }
    }
    stats.ink = ink;
    if (ink < 10) {
        return stats;
    }

    int verticalRuns = 0;
    for (int x = 0; x < width; ++x) {
        bool inRun = false;
        for (int y = 0; y < height; ++y) {
            if (binary.constScanLine(y)[x] == 0) {
                if (!inRun) {
                    ++verticalRuns;
                    inRun = true;
                }
            } else {
                inRun = false;
            }
        }
    }

    const double horizontalMean =
        horizontalRuns > 0 ? static_cast<double>(ink) / horizontalRuns : 0.0;
    const double verticalMean =
        verticalRuns > 0 ? static_cast<double>(ink) / verticalRuns : 0.0;
    // Horizontal text lines give long vertical runs, so verticalMean is the
    // larger one when the lines are horizontal.
    stats.axis =
        (verticalMean - horizontalMean) / (horizontalMean + verticalMean + 1e-9);

    if (lefts.size() < 2) {
        return stats;
    }

    double leftMean = 0.0;
    double rightMean = 0.0;
    for (size_t index = 0; index < lefts.size(); ++index) {
        leftMean += lefts[index];
        rightMean += rights[index];
    }
    leftMean /= static_cast<double>(lefts.size());
    rightMean /= static_cast<double>(rights.size());

    // Left-aligned text keeps a narrow left margin and a wide right margin.
    // A 180-degree turn swaps the margins, so the difference changes sign.
    stats.alignment =
        (static_cast<double>(width) - rightMean - leftMean) / static_cast<double>(width);
    return stats;
}

} // namespace

QImage ImagePreprocessor::toGrayscale(const QImage &source)
{
    if (source.isNull()) {
        return {};
    }
    if (source.format() == QImage::Format_Grayscale8) {
        return source;
    }
    return source.convertToFormat(QImage::Format_Grayscale8);
}

QImage ImagePreprocessor::globalThreshold(const QImage &source, int threshold)
{
    const QImage gray = toGrayscale(source);
    if (gray.isNull()) {
        return {};
    }

    const int cutoff = std::clamp(threshold, 0, 255);
    QImage output(gray.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *in = gray.constScanLine(y);
        uchar *out = output.scanLine(y);
        for (int x = 0; x < gray.width(); ++x) {
            out[x] = static_cast<uchar>(in[x] < cutoff ? 0 : 255);
        }
    }
    return output;
}

QImage ImagePreprocessor::adaptiveThreshold(const QImage &source, int windowRadius, int offset)
{
    const QImage gray = toGrayscale(source);
    if (gray.isNull()) {
        return {};
    }

    const int width = gray.width();
    const int height = gray.height();
    const int radius = std::max(1, windowRadius);
    const size_t stride = static_cast<size_t>(width) + 1;

    // Summed-area table: each cell holds the sum of the rectangle above and to
    // the left, so a window mean costs four lookups.
    std::vector<quint64> integral(stride * (static_cast<size_t>(height) + 1), 0);
    for (int y = 0; y < height; ++y) {
        const uchar *row = gray.constScanLine(y);
        quint64 rowSum = 0;
        for (int x = 0; x < width; ++x) {
            rowSum += row[x];
            integral[static_cast<size_t>(y + 1) * stride + static_cast<size_t>(x + 1)] =
                integral[static_cast<size_t>(y) * stride + static_cast<size_t>(x + 1)] + rowSum;
        }
    }

    QImage output(gray.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        const uchar *in = gray.constScanLine(y);
        uchar *out = output.scanLine(y);
        const int top = std::max(0, y - radius);
        const int bottom = std::min(height - 1, y + radius);
        for (int x = 0; x < width; ++x) {
            const int left = std::max(0, x - radius);
            const int right = std::min(width - 1, x + radius);
            const quint64 sum =
                integral[static_cast<size_t>(bottom + 1) * stride + static_cast<size_t>(right + 1)]
                - integral[static_cast<size_t>(top) * stride + static_cast<size_t>(right + 1)]
                - integral[static_cast<size_t>(bottom + 1) * stride + static_cast<size_t>(left)]
                + integral[static_cast<size_t>(top) * stride + static_cast<size_t>(left)];
            const int count = (right - left + 1) * (bottom - top + 1);
            const int mean = static_cast<int>(sum / static_cast<quint64>(count));
            out[x] = static_cast<uchar>(in[x] < mean - offset ? 0 : 255);
        }
    }
    return output;
}

QImage ImagePreprocessor::medianDenoise(const QImage &source, int radius)
{
    const QImage gray = toGrayscale(source);
    if (gray.isNull()) {
        return {};
    }

    const int effectiveRadius = std::clamp(radius, 1, 3);
    const int width = gray.width();
    const int height = gray.height();
    constexpr int maxSamples = 7 * 7;

    QImage output(gray.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        uchar *out = output.scanLine(y);
        for (int x = 0; x < width; ++x) {
            std::array<uchar, maxSamples> samples{};
            int count = 0;
            for (int dy = -effectiveRadius; dy <= effectiveRadius; ++dy) {
                const int sampleY = std::clamp(y + dy, 0, height - 1);
                const uchar *row = gray.constScanLine(sampleY);
                for (int dx = -effectiveRadius; dx <= effectiveRadius; ++dx) {
                    const int sampleX = std::clamp(x + dx, 0, width - 1);
                    samples[count++] = row[sampleX];
                }
            }
            auto middle = samples.begin() + count / 2;
            std::nth_element(samples.begin(), middle, samples.begin() + count);
            out[x] = *middle;
        }
    }
    return output;
}

QImage ImagePreprocessor::stretchContrast(const QImage &source)
{
    const QImage gray = toGrayscale(source);
    if (gray.isNull()) {
        return {};
    }

    std::array<quint64, 256> histogram{};
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *row = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x) {
            ++histogram[row[x]];
        }
    }

    const quint64 total = static_cast<quint64>(gray.width()) * static_cast<quint64>(gray.height());
    if (total == 0) {
        return gray;
    }
    const quint64 cutoff = std::max<quint64>(1, total / 100);

    int low = 0;
    quint64 cumulative = 0;
    for (int value = 0; value < 256; ++value) {
        cumulative += histogram[value];
        if (cumulative >= cutoff) {
            low = value;
            break;
        }
    }

    int high = 255;
    cumulative = 0;
    for (int value = 255; value >= 0; --value) {
        cumulative += histogram[value];
        if (cumulative >= cutoff) {
            high = value;
            break;
        }
    }

    if (high <= low) {
        return gray;
    }

    std::array<uchar, 256> lookup{};
    const int span = high - low;
    for (int value = 0; value < 256; ++value) {
        lookup[value] = static_cast<uchar>(std::clamp((value - low) * 255 / span, 0, 255));
    }

    QImage output(gray.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *in = gray.constScanLine(y);
        uchar *out = output.scanLine(y);
        for (int x = 0; x < gray.width(); ++x) {
            out[x] = lookup[in[x]];
        }
    }
    return output;
}

QImage ImagePreprocessor::flattenBackground(const QImage &source)
{
    const QImage gray = toGrayscale(source);
    if (gray.isNull()) {
        return {};
    }

    const int width = gray.width();
    const int height = gray.height();
    if (width < 4 || height < 4) {
        return gray;
    }

    // Estimate the illumination in tiles: the median of a tile follows the
    // paper and ignores the sparse ink. The coarse map is then upscaled
    // smoothly, so text never bends the background estimate.
    const int tile = std::clamp(std::min(width, height) / 16, 8, 64);
    const int tilesX = (width + tile - 1) / tile;
    const int tilesY = (height + tile - 1) / tile;
    QImage coarse(tilesX, tilesY, QImage::Format_Grayscale8);

    std::array<int, 256> histogram{};
    for (int ty = 0; ty < tilesY; ++ty) {
        uchar *coarseRow = coarse.scanLine(ty);
        const int top = ty * tile;
        const int bottom = std::min(height, top + tile);
        for (int tx = 0; tx < tilesX; ++tx) {
            histogram.fill(0);
            const int left = tx * tile;
            const int right = std::min(width, left + tile);
            int count = 0;
            for (int y = top; y < bottom; ++y) {
                const uchar *row = gray.constScanLine(y);
                for (int x = left; x < right; ++x) {
                    ++histogram[row[x]];
                    ++count;
                }
            }
            int median = 255;
            int cumulative = 0;
            for (int value = 0; value < 256; ++value) {
                cumulative += histogram[value];
                if (cumulative * 2 >= count) {
                    median = value;
                    break;
                }
            }
            coarseRow[tx] = static_cast<uchar>(median);
        }
    }

    const QImage background =
        coarse.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_Grayscale8);

    QImage output(gray.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        const uchar *in = gray.constScanLine(y);
        const uchar *bg = background.constScanLine(y);
        uchar *out = output.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int level = std::max(1, static_cast<int>(bg[x]));
            out[x] = static_cast<uchar>(std::clamp(in[x] * 255 / level, 0, 255));
        }
    }
    return output;
}

QImage ImagePreprocessor::removeSpeckles(const QImage &source, int minComponentSize)
{
    const QImage gray = toGrayscale(source);
    if (gray.isNull()) {
        return {};
    }

    const int width = gray.width();
    const int height = gray.height();
    const int minimum = std::max(1, minComponentSize);
    if (width < 2 || height < 2 || minimum <= 1) {
        return gray;
    }

    auto isInk = [&gray](int x, int y) { return gray.constScanLine(y)[x] < 128; };

    QImage output = gray;
    std::vector<uchar> visited(static_cast<size_t>(width) * static_cast<size_t>(height), 0);
    std::vector<size_t> stack;
    std::vector<size_t> component;

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t start = static_cast<size_t>(y) * static_cast<size_t>(width)
                + static_cast<size_t>(x);
            if (visited[start] != 0 || !isInk(x, y)) {
                continue;
            }

            visited[start] = 1;
            stack.assign(1, start);
            component.clear();
            while (!stack.empty()) {
                const size_t index = stack.back();
                stack.pop_back();
                component.push_back(index);
                const int px = static_cast<int>(index % static_cast<size_t>(width));
                const int py = static_cast<int>(index / static_cast<size_t>(width));
                for (int dy = -1; dy <= 1; ++dy) {
                    const int ny = py + dy;
                    if (ny < 0 || ny >= height) {
                        continue;
                    }
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) {
                            continue;
                        }
                        const int nx = px + dx;
                        if (nx < 0 || nx >= width) {
                            continue;
                        }
                        const size_t next = static_cast<size_t>(ny)
                                * static_cast<size_t>(width) + static_cast<size_t>(nx);
                        if (visited[next] != 0 || !isInk(nx, ny)) {
                            continue;
                        }
                        visited[next] = 1;
                        stack.push_back(next);
                    }
                }
            }

            if (static_cast<int>(component.size()) < minimum) {
                for (const size_t index : component) {
                    output.scanLine(static_cast<int>(index / static_cast<size_t>(width)))
                        [index % static_cast<size_t>(width)] = 255;
                }
            }
        }
    }
    return output;
}

QImage ImagePreprocessor::cropToContent(const QImage &source, int margin, double maxFractionPerSide)
{
    const QImage gray = toGrayscale(source);
    if (gray.isNull()) {
        return {};
    }

    const int width = gray.width();
    const int height = gray.height();
    if (width < 4 || height < 4) {
        return source;
    }

    const QImage binary = globalThreshold(gray, 160);
    std::vector<int> rowInk(static_cast<size_t>(height), 0);
    std::vector<int> columnInk(static_cast<size_t>(width), 0);
    long long ink = 0;
    for (int y = 0; y < height; ++y) {
        const uchar *row = binary.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            if (row[x] == 0) {
                ++rowInk[static_cast<size_t>(y)];
                ++columnInk[static_cast<size_t>(x)];
                ++ink;
            }
        }
    }
    if (ink < 20) {
        return source;
    }

    // A projection line counts as content only when it holds more than a
    // stray pixel, so scanner noise cannot stretch the bounding box.
    const int rowThreshold = std::max(1, width / 200);
    const int columnThreshold = std::max(1, height / 200);
    int top = -1;
    int bottom = -1;
    int left = -1;
    int right = -1;
    for (int y = 0; y < height; ++y) {
        if (rowInk[static_cast<size_t>(y)] >= rowThreshold) {
            if (top < 0) {
                top = y;
            }
            bottom = y;
        }
    }
    for (int x = 0; x < width; ++x) {
        if (columnInk[static_cast<size_t>(x)] >= columnThreshold) {
            if (left < 0) {
                left = x;
            }
            right = x;
        }
    }
    if (top < 0 || left < 0) {
        return source;
    }

    const int safeMargin = std::max(0, margin);
    const double fraction = std::clamp(maxFractionPerSide, 0.0, 0.9);
    const int maxLeft = static_cast<int>(width * fraction);
    const int maxRight = maxLeft;
    const int maxTop = static_cast<int>(height * fraction);
    const int maxBottom = maxTop;

    left = std::min(std::max(0, left - safeMargin), maxLeft);
    top = std::min(std::max(0, top - safeMargin), maxTop);
    right = std::max(std::min(width, right + 1 + safeMargin), width - maxRight);
    bottom = std::max(std::min(height, bottom + 1 + safeMargin), height - maxBottom);

    const QRect rect(left, top, right - left, bottom - top);
    if (rect.width() <= 0 || rect.height() <= 0 || rect == source.rect()) {
        return source;
    }
    return source.copy(rect);
}

double ImagePreprocessor::estimateSkewAngle(const QImage &source)
{
    const QImage gray = toGrayscale(source);
    if (gray.isNull()) {
        return 0.0;
    }

    QImage sample = gray;
    constexpr int maxSampleWidth = 600;
    if (sample.width() > maxSampleWidth) {
        sample = sample.scaledToWidth(maxSampleWidth, Qt::SmoothTransformation);
    }

    const QImage binary = globalThreshold(sample, 160);
    const int width = binary.width();
    const int height = binary.height();

    std::vector<QPoint> ink;
    ink.reserve(static_cast<size_t>(width) * static_cast<size_t>(height) / 20);
    for (int y = 0; y < height; ++y) {
        const uchar *row = binary.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            if (row[x] == 0) {
                ink.emplace_back(x, y);
            }
        }
    }
    if (ink.size() < 20) {
        return 0.0;
    }

    // Project the ink onto the y axis for each candidate correction angle. Text
    // lines are horizontal when the projection is sharpest, which shows up as a
    // large variance of the row histogram.
    const int offset = width + height;
    const int bins = 2 * (width + height) + 2;
    std::vector<double> histogram(static_cast<size_t>(bins));

    auto scoreAt = [&](double degrees) {
        std::fill(histogram.begin(), histogram.end(), 0.0);
        const double radians = degrees * std::numbers::pi / 180.0;
        const double sine = std::sin(radians);
        const double cosine = std::cos(radians);
        for (const QPoint &point : ink) {
            const double projected = point.x() * sine + point.y() * cosine + offset;
            const int index = std::clamp(static_cast<int>(std::lround(projected)), 0, bins - 1);
            histogram[static_cast<size_t>(index)] += 1.0;
        }

        double mean = 0.0;
        for (double value : histogram) {
            mean += value;
        }
        mean /= bins;

        double variance = 0.0;
        for (double value : histogram) {
            const double delta = value - mean;
            variance += delta * delta;
        }
        const double count = static_cast<double>(ink.size());
        return variance / (count * count);
    };

    double bestAngle = 0.0;
    double bestScore = -1.0;
    for (double angle = -15.0; angle <= 15.0 + 1e-9; angle += 1.0) {
        const double score = scoreAt(angle);
        if (score > bestScore) {
            bestScore = score;
            bestAngle = angle;
        }
    }
    const double coarse = bestAngle;
    for (double angle = coarse - 1.0; angle <= coarse + 1.0 + 1e-9; angle += 0.25) {
        const double score = scoreAt(angle);
        if (score > bestScore) {
            bestScore = score;
            bestAngle = angle;
        }
    }
    return bestAngle;
}

QImage ImagePreprocessor::deskew(const QImage &source, double angleDegrees)
{
    if (source.isNull() || std::abs(angleDegrees) < 0.05) {
        return source;
    }
    return rotateImage(source, angleDegrees);
}

QImage ImagePreprocessor::rotate(const QImage &source, int degrees)
{
    if (source.isNull()) {
        return {};
    }
    const int angle = ((degrees % 360) + 360) % 360;
    if (angle == 0) {
        return source;
    }
    QImage rotated = source.transformed(QTransform().rotate(angle), Qt::FastTransformation);
    if (rotated.format() != source.format()) {
        rotated = rotated.convertToFormat(source.format());
    }
    return rotated;
}

ImagePreprocessor::OrientationEstimate ImagePreprocessor::detectOrientation(const QImage &source)
{
    OrientationEstimate estimate;
    const QImage gray = toGrayscale(source);
    if (gray.isNull()) {
        return estimate;
    }

    QImage sample = gray;
    constexpr int maxSample = 640;
    if (std::max(sample.width(), sample.height()) > maxSample) {
        sample = sample.scaled(maxSample, maxSample, Qt::KeepAspectRatio,
                               Qt::SmoothTransformation);
    }
    sample = stretchContrast(sample);
    const QImage binary = globalThreshold(sample, 160);

    // Index i holds the stats for the page rotated clockwise by i * 90. The
    // correct rotation makes the text upright, so it scores best.
    std::array<OrientationStats, 4> stats{};
    for (int index = 0; index < 4; ++index) {
        stats[static_cast<size_t>(index)] = analyzeUpright(rotate(binary, index * 90));
    }

    // The run-length axis score picks the 0/180 or 90/270 pair; the signed
    // edge alignment picks the direction within the pair.
    auto score = [](const OrientationStats &value) {
        if (value.ink < 10.0) {
            return 0.0;
        }
        const double direction = 1.0 + 4.0 * std::clamp(value.alignment, -1.0, 1.0);
        return std::max(0.0, value.axis) * std::max(0.0, direction);
    };

    std::array<double, 4> scores{};
    for (int index = 0; index < 4; ++index) {
        scores[static_cast<size_t>(index)] = score(stats[static_cast<size_t>(index)]);
    }

    int bestIndex = 0;
    int secondIndex = -1;
    for (int index = 1; index < 4; ++index) {
        if (scores[static_cast<size_t>(index)] > scores[static_cast<size_t>(bestIndex)]) {
            secondIndex = bestIndex;
            bestIndex = index;
        } else if (secondIndex < 0
                   || scores[static_cast<size_t>(index)]
                       > scores[static_cast<size_t>(secondIndex)]) {
            secondIndex = index;
        }
    }

    const double best = scores[static_cast<size_t>(bestIndex)];
    const double second =
        secondIndex < 0 ? 0.0 : scores[static_cast<size_t>(secondIndex)];
    const double margin =
        best <= 0.0 ? 0.0 : std::clamp((best - second) / (best + second + 1e-9), 0.0, 1.0);
    // A weak axis signal means there are no real text lines to orient, so the
    // margin alone must not be trusted.
    const double axisStrength =
        std::clamp(stats[static_cast<size_t>(bestIndex)].axis / 0.08, 0.0, 1.0);

    constexpr double confidentEnough = 0.5;
    const double confidence = margin * axisStrength;
    estimate.confidence = confidence;
    if (confidence >= confidentEnough) {
        estimate.degrees = bestIndex * 90;
    }
    return estimate;
}

QImage ImagePreprocessor::normalizeResolution(const QImage &source, int maxDimension)
{
    if (source.isNull() || maxDimension <= 0) {
        return source;
    }
    if (std::max(source.width(), source.height()) <= maxDimension) {
        return source;
    }
    return source.scaled(maxDimension, maxDimension, Qt::KeepAspectRatio,
                         Qt::SmoothTransformation);
}

QImage ImagePreprocessor::preprocess(const QImage &source, const OcrOptions &options)
{
    if (source.isNull()) {
        return {};
    }

    // Documented order: resolution normalization, grayscale, median denoise,
    // background cleanup, contrast stretch, border crop, deskew, threshold,
    // speckle removal. Cleanup runs before thresholding and cropping before
    // deskew so the rotation padding is not mistaken for content.
    QImage image = source;
    if (options.maxDimension > 0) {
        image = normalizeResolution(image, options.maxDimension);
    }

    const bool needsGrayscale = options.preprocessGrayscale || options.preprocessThreshold
        || options.preprocessDeskew || options.preprocessDenoise || options.preprocessContrast
        || options.preprocessBackgroundCleanup || options.preprocessCrop
        || options.preprocessRemoveSpeckles;
    if (needsGrayscale) {
        image = toGrayscale(image);
    }
    if (options.preprocessDenoise) {
        image = medianDenoise(image);
    }
    if (options.preprocessBackgroundCleanup) {
        image = flattenBackground(image);
    }
    if (options.preprocessContrast) {
        image = stretchContrast(image);
    }
    if (options.preprocessCrop) {
        image = cropToContent(image, 8, options.preprocessCropMaxFraction);
    }
    if (options.preprocessDeskew) {
        const double angle = estimateSkewAngle(image);
        if (std::abs(angle) >= 0.25) {
            image = deskew(image, angle);
        }
    }
    if (options.preprocessThreshold) {
        image = options.preprocessAdaptiveThreshold ? adaptiveThreshold(image)
                                                    : globalThreshold(image);
    }
    if (options.preprocessRemoveSpeckles) {
        image = removeSpeckles(image, options.preprocessSpeckleSize);
    }
    return image;
}

} // namespace averunie
