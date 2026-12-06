#include "ImagePreprocessor.h"

#include <QPainter>
#include <QPoint>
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

    QImage image = source;
    if (options.maxDimension > 0) {
        image = normalizeResolution(image, options.maxDimension);
    }

    const bool needsGrayscale = options.preprocessGrayscale || options.preprocessThreshold
        || options.preprocessDeskew || options.preprocessDenoise || options.preprocessContrast;
    if (needsGrayscale) {
        image = toGrayscale(image);
    }
    if (options.preprocessDenoise) {
        image = medianDenoise(image);
    }
    if (options.preprocessContrast) {
        image = stretchContrast(image);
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
    return image;
}

} // namespace averunie
