#pragma once

#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cmath>

#include "core/errors/Result.h"
#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/validation/PdfValidator.h"

namespace averunie {

/// One area to redact.
///
/// `rect` is normalized to the visible page area: every component is in
/// [0, 1], the origin is the top-left corner of the page as the user sees it
/// (after /Rotate), and x grows right while y grows down. The redactor converts
/// this into the unrotated PDF user space of the page's CropBox.
struct RedactionRegion
{
    /// 0-based page index.
    int page = 0;
    QRectF rect;

    [[nodiscard]] bool operator==(const RedactionRegion &) const = default;
};

struct RedactionRequest
{
    QString inputPath;
    QString outputPath;
    QVector<RedactionRegion> regions;
    /// Password for an encrypted input. It is never logged or stored.
    QString password;
    /// Also remove /Info and XMP metadata from the output.
    bool removeMetadata = false;
    /// Extra strings that must not appear in the output text. This lets a
    /// caller verify a known sentinel even when it is not covered by a region.
    /// If one is still found, the operation fails and the output is deleted.
    QStringList mustBeAbsentText;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateSingleFile(inputPath, outputPath); !status) {
            return status;
        }
        if (regions.isEmpty()) {
            return fail(QStringLiteral("No redaction regions"),
                        QStringLiteral("Mark at least one area to redact."));
        }
        for (const RedactionRegion &region : regions) {
            if (region.page < 0) {
                return fail(QStringLiteral("Invalid redaction page"),
                            QStringLiteral("Page indexes start at 0."));
            }
            const QRectF rect = region.rect.normalized();
            if (!std::isfinite(rect.x()) || !std::isfinite(rect.y())
                || !std::isfinite(rect.width()) || !std::isfinite(rect.height())) {
                return fail(QStringLiteral("Invalid redaction region"),
                            QStringLiteral("The region has a non-finite coordinate."));
            }
            if (rect.width() <= 0.0 || rect.height() <= 0.0) {
                return fail(QStringLiteral("Empty redaction region"),
                            QStringLiteral("The region must have a positive width and height."));
            }
            if (rect.left() < 0.0 || rect.top() < 0.0 || rect.right() > 1.0
                || rect.bottom() > 1.0) {
                return fail(QStringLiteral("Redaction region is outside the page"),
                            QStringLiteral("Normalized coordinates must stay between 0 and 1."));
            }
        }
        return {};
    }
};

/// What a redaction did, including whether the result was independently
/// verified. A successful result always has `verified == true`.
struct RedactionReport
{
    int regionsRequested = 0;
    /// Regions that intersected and removed at least one content item.
    int regionsApplied = 0;
    int textOperatorsRemoved = 0;
    int textBytesRemoved = 0;
    int imagesRemoved = 0;
    int vectorPathsRemoved = 0;
    int annotationsRemoved = 0;
    int formFieldsRemoved = 0;
    int outlineItemsRemoved = 0;
    bool metadataRemoved = false;
    bool verified = false;
    QStringList warnings;
    PdfValidationResult validation;

    [[nodiscard]] QString summary() const
    {
        QStringList parts;
        parts << QStringLiteral("Regions: %1 requested, %2 applied.")
                     .arg(regionsRequested)
                     .arg(regionsApplied);
        parts << QStringLiteral(
            "Removed: %1 text operators (%2 bytes), %3 images, %4 vector paths, "
            "%5 annotations, %6 form fields, %7 outline entries.")
                     .arg(textOperatorsRemoved)
                     .arg(textBytesRemoved)
                     .arg(imagesRemoved)
                     .arg(vectorPathsRemoved)
                     .arg(annotationsRemoved)
                     .arg(formFieldsRemoved)
                     .arg(outlineItemsRemoved);
        if (metadataRemoved) {
            parts << QStringLiteral("Metadata removed.");
        }
        parts << (verified ? QStringLiteral("Output verified.") : QStringLiteral("Output not verified."));
        for (const QString &warning : warnings) {
            parts << QStringLiteral("Warning: %1").arg(warning);
        }
        return parts.join(QLatin1Char(' '));
    }
};

} // namespace averunie
