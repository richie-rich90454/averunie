#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

#include "core/errors/Result.h"

namespace averunie {

/// Output formats supported by DocumentExporter.
enum class ExportFormat
{
    PlainText,
    Markdown,
    AccessibleHtml,
    Csv,
    Json,
    AccessibilityReport,
    Pdf,
    Epub,
    Docx,
    OriginalImagePdf, ///< One image-only PDF page per source page, no text layer.
    PageImages,       ///< One image file per source page, written into a directory.
    ExtractedImages   ///< Image blocks the source actually provides, written into a directory.
};

/// Bounds and choices for exports that render pages or write many files.
struct ExportOptions
{
    /// Maximum number of pages to render; 0 means no limit.
    int maximumPages = 1000;
    /// Longest side of a rendered page image, in pixels; 0 means no limit.
    int maximumImageDimension = 8192;
};

/// A document feature that an export could not carry over.
struct UnsupportedFeature
{
    QString feature;
    QString reason;
    int occurrences = 1;
};

/// What the export actually preserved. Counts describe the output, not the
/// source document, so a format that drops content never inflates this.
struct ContentSummary
{
    int pages = 0;
    int blocks = 0;
    int headings = 0;
    int paragraphs = 0;
    int lists = 0;
    int listItems = 0;
    int tables = 0;
    int tableRows = 0;
    int images = 0;
    int links = 0;
    int footnotes = 0;
    int formulas = 0;
    QStringList notes;
};

/// Result of checking a written file before it is reported as successful.
struct ValidationStatus
{
    bool passed = false;
    QStringList checks;
    QStringList failures;
};

/// Everything a caller needs to decide whether an export really succeeded and
/// what it lost along the way.
struct ExportResult
{
    ExportFormat format = ExportFormat::PlainText;
    QString outputPath;
    QString documentTitle;
    bool written = false;
    qint64 byteCount = 0;
    ContentSummary preserved;
    QVector<UnsupportedFeature> unsupported;
    QStringList warnings;
    ValidationStatus validation;
    /// Files written by a multi-file export; empty for single-file formats.
    QStringList outputFiles;
    /// Set when the export failed for a machine-readable reason.
    std::optional<ErrorCode> errorCode;

    [[nodiscard]] bool succeeded() const { return written && validation.passed; }
};

} // namespace averunie
