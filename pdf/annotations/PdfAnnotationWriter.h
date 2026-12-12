#pragma once

#include <QColor>
#include <QDateTime>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/errors/Result.h"
#include "pdf/preservation/DocumentPreservation.h"

namespace averunie {

/// The annotation kinds Averunie can author.
enum class AnnotationType
{
    Highlight,
    Underline,
    StrikeOut,
    TextNote,
    FreeText,
    Square,
    Circle,
    Ink
};

/// Human-readable name, for example "Text note".
[[nodiscard]] QString annotationTypeName(AnnotationType type);
/// The PDF /Subtype name without the leading slash, for example "FreeText".
[[nodiscard]] QString annotationTypeSubtype(AnnotationType type);

/// Whether a page-relative rectangle is usable for authoring.
///
/// A rectangle is valid when every coordinate is finite, the width and height
/// are positive, and it lies inside the unit square. Coordinates are normalized
/// to the page and use a top-left origin, matching the document model.
[[nodiscard]] bool isValidNormalizedRectangle(const QRectF &rectangle);

/// One annotation to create.
struct AnnotationSpec
{
    AnnotationType type = AnnotationType::Highlight;
    /// Zero-based page index.
    int pageIndex = 0;
    /// Page-relative rectangle in [0, 1] with a top-left origin.
    QRectF rectangle;
    QColor color = QColor(255, 221, 0);
    QString author;
    QString contents;
    /// Written as /M. The current time is used when it is invalid.
    QDateTime creationDate;
    /// A single ink stroke in normalized page coordinates (top-left origin).
    /// Ink annotations fall back to the rectangle's diagonal when it has fewer
    /// than two points.
    QVector<QPointF> inkPath;
    /// Border or stroke width in points.
    double borderWidth = 1.5;
};

/// A request to add annotations to a PDF and write the result elsewhere.
struct AnnotationWriteRequest
{
    QString inputPath;
    QString outputPath;
    /// Password for an encrypted input. It is never logged or stored.
    QString password;
    QVector<AnnotationSpec> annotations;
    /// A signed document is refused unless this is set explicitly.
    bool allowSignatureInvalidation = false;
    /// Validate the output with Qt PDF and re-inspect it (both when available).
    bool validateOutput = true;

    [[nodiscard]] Status validate() const;
};

/// The outcome of a successful write.
struct AnnotationWriteReport
{
    QString inputPath;
    QString outputPath;
    int annotationCount = 0;
    int pageCount = -1;
    /// Whether a signature was detected in the input.
    bool signaturePresent = false;
    /// Whether the caller allowed the write despite that signature.
    bool signatureInvalidated = false;
    /// The signature warning, when one applies.
    QString warning;
    /// Whether Qt PDF actually opened the output (false when unavailable).
    bool outputValidated = false;
    bool outputOpened = false;
    /// Whether the written annotations were found again by the inspector.
    bool reinspectionChecked = false;
    bool reinspectionMatches = false;
    /// Input-to-output structure comparison. Added annotations are Expected;
    /// a Lost finding means the write dropped something it should not have.
    PreservationDiff preservation;
    /// The unexplained losses, already formatted for display.
    QStringList preservationWarnings;
    QStringList notes;

    [[nodiscard]] QString summary() const;
};

/// Adds real PDF annotations (dictionaries plus appearance streams) to a copy
/// of a PDF.
///
/// Scope and limitations:
/// - Requires qpdf. Without it every call fails with ExternalToolUnavailable.
/// - Only creates annotations. Existing annotations, page content, and the
///   input file are never modified; the result goes to a different output path.
/// - Rectangles are normalized to the unrotated page box with a top-left
///   origin. Page /Rotate is not applied when placing the rectangle, so on a
///   rotated page the annotation may appear rotated with the page.
/// - Every visible annotation gets a simple /AP /N form XObject. Free-text
///   appearance text uses Helvetica with WinAnsi encoding: /Contents keeps the
///   full Unicode text, but glyphs outside Latin-1 may not render in the
///   appearance stream.
/// - Signed documents are detected through their signature structures and are
///   refused unless the caller explicitly allows invalidation. Certificate
///   trust and cryptographic validity are not checked.
/// - The output is validated with QPdfDocument when Qt PDF is part of the
///   build, then re-inspected with PdfAnnotationInspector to confirm subtype,
///   page, contents, and rectangle.
class PdfAnnotationWriter
{
public:
    PdfAnnotationWriter() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    [[nodiscard]] static Result<AnnotationWriteReport> write(
        const AnnotationWriteRequest &request);
};

} // namespace averunie
