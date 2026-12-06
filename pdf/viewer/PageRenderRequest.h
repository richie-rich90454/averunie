#pragma once

#include <QDir>
#include <QFileInfo>
#include <QSize>
#include <QString>

#include <cmath>

namespace averunie {

/// Everything that identifies one rendered page image.
///
/// The cache key is derived from the document path, page index, target pixel
/// size, rotation, and a zoom bucket. Zoom is bucketed to thousandths so that
/// tiny floating-point differences from the same view state map to one key.
struct PageRenderRequest
{
    QString documentPath;
    int pageIndex = 0;
    QSize targetSize;
    int rotation = 0;
    double zoom = 1.0;

    [[nodiscard]] bool isValid() const
    {
        return !documentPath.isEmpty() && pageIndex >= 0 && targetSize.isValid()
            && std::isfinite(zoom) && zoom > 0.0;
    }

    [[nodiscard]] int normalizedRotation() const
    {
        int degrees = rotation % 360;
        if (degrees < 0) {
            degrees += 360;
        }
        return degrees;
    }

    [[nodiscard]] static int zoomBucket(double zoom)
    {
        return static_cast<int>(std::lround(zoom * 1000.0));
    }

    /// Stable, locale-independent key suitable for PageCache.
    [[nodiscard]] QString cacheKey() const
    {
        QString path = QDir::cleanPath(QFileInfo(documentPath).absoluteFilePath());
#ifdef Q_OS_WIN
        path = path.toLower();
#endif
        return QStringLiteral("page|%1|%2|%3x%4|r%5|z%6")
            .arg(path)
            .arg(pageIndex)
            .arg(targetSize.width())
            .arg(targetSize.height())
            .arg(normalizedRotation())
            .arg(zoomBucket(zoom));
    }

    [[nodiscard]] bool operator==(const PageRenderRequest &) const = default;
};

} // namespace averunie
