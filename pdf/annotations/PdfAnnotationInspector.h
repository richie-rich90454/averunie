#pragma once

#include <QDateTime>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"

namespace averunie {

/// Annotation flags from ISO 32000 (the /F entry).
inline constexpr int kAnnotationFlagInvisible = 1 << 0;
inline constexpr int kAnnotationFlagHidden = 1 << 1;
inline constexpr int kAnnotationFlagPrint = 1 << 2;
inline constexpr int kAnnotationFlagNoZoom = 1 << 3;
inline constexpr int kAnnotationFlagNoRotate = 1 << 4;
inline constexpr int kAnnotationFlagNoView = 1 << 5;
inline constexpr int kAnnotationFlagReadOnly = 1 << 6;
inline constexpr int kAnnotationFlagLocked = 1 << 7;
inline constexpr int kAnnotationFlagToggleNoView = 1 << 8;
inline constexpr int kAnnotationFlagLockedContents = 1 << 9;

/// The annotation subtypes Averunie can tell apart. Anything else stays
/// Unknown instead of being guessed.
enum class AnnotationSubtype
{
    Unknown,
    Text,
    Link,
    FreeText,
    Line,
    Square,
    Circle,
    Polygon,
    PolyLine,
    Highlight,
    Underline,
    Squiggly,
    StrikeOut,
    Stamp,
    Caret,
    Ink,
    Popup,
    FileAttachment,
    Sound,
    Movie,
    Widget,
    Screen,
    PrinterMark,
    TrapNet,
    Watermark,
    Model3D,
    Redact
};

/// Classify a PDF /Subtype name. A leading slash is optional.
[[nodiscard]] AnnotationSubtype classifyAnnotationSubtype(const QString &subtype);
[[nodiscard]] QString annotationSubtypeName(AnnotationSubtype subtype);
/// Human-readable list of the set flags, or "None".
[[nodiscard]] QString annotationFlagsDescription(int flags);

/// Parse a PDF date string such as "D:20240131120000+01'00'".
///
/// Missing components default to the start of their period, as the specification
/// allows. Returns an invalid QDateTime when the value is not a date.
[[nodiscard]] QDateTime parseAnnotationDate(const QString &value);

/// One annotation as discovered in a PDF.
struct PdfAnnotationInfo
{
    /// Raw subtype name without the leading slash, as stored.
    QString subtype;
    AnnotationSubtype kind = AnnotationSubtype::Unknown;
    int pageIndex = -1;
    QString contents;
    QString author;
    /// The raw /M value, plus the parsed form when it is a valid date.
    QString modifiedRaw;
    QDateTime modified;
    int flags = 0;
    /// The /Rect entry in PDF user space.
    QRectF rectangle;
    /// The page MediaBox, used to normalize `rectangle`.
    QRectF pageBox;
    /// Whether a normal appearance stream (/AP /N) exists.
    bool hasAppearance = false;

    /// True when the annotation is not meant to be shown: Invisible, Hidden,
    /// or NoView.
    [[nodiscard]] bool isHidden() const;
    [[nodiscard]] bool isPrinted() const;
    /// Page-relative rectangle with a top-left origin, or an empty rectangle
    /// when the page box or the rectangle is missing.
    [[nodiscard]] QRectF normalizedRectangle() const;
    /// Convert to the format-independent document model.
    [[nodiscard]] Annotation toDocumentAnnotation(ObjectId id = 0) const;
    [[nodiscard]] QString summaryLine() const;
};

/// Whether a modification can be expected to keep existing annotations.
enum class AnnotationPreservation
{
    NotInspected,
    NoAnnotations,
    /// A structural rewrite keeps them, with the usual caveats.
    Preserved,
    /// At least one annotation has no appearance stream, so a rewrite may
    /// change how it displays.
    AtRisk
};

/// The result of inspecting a PDF's annotations.
///
/// The `checked` flag distinguishes "checked and absent" from "the backend
/// could not tell". Without qpdf nothing is inspected.
struct PdfAnnotationInspection
{
    QString path;
    bool opened = false;
    bool inspectedWithQpdf = false;
    bool checked = false;
    QVector<PdfAnnotationInfo> annotations;
    QStringList notes;

    [[nodiscard]] bool hasAnnotations() const { return !annotations.isEmpty(); }
    [[nodiscard]] int count() const { return static_cast<int>(annotations.size()); }
    /// Annotations without a normal appearance stream.
    [[nodiscard]] int atRiskCount() const;
    [[nodiscard]] AnnotationPreservation preservation() const;
    /// The warning to show before modifying the document; empty when there is
    /// nothing to warn about.
    [[nodiscard]] QString preservationWarning() const;
    [[nodiscard]] QString summary() const;
};

struct PdfAnnotationInspectionRequest
{
    QString path;
    /// Password for an encrypted document. It is never logged or stored.
    QString password;

    [[nodiscard]] Status validate() const;
};

/// Enumerates PDF annotations through qpdf.
///
/// It only reports what the file contains; Averunie cannot author annotations
/// yet. Qt PDF can render annotations but exposes no API to enumerate them, so
/// without qpdf every inspection fails with ExternalToolUnavailable.
class PdfAnnotationInspector
{
public:
    PdfAnnotationInspector() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();
    /// Always false: annotation authoring is not implemented.
    [[nodiscard]] static bool canAuthorAnnotations() { return false; }

    [[nodiscard]] static Result<PdfAnnotationInspection> inspect(
        const PdfAnnotationInspectionRequest &request);
};

} // namespace averunie
