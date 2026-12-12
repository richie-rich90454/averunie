#pragma once

#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/errors/Result.h"
#include "processing/ocr/OcrTypes.h"

namespace averunie {

/// Machine-readable reason attached to a searchable PDF export.
enum class SearchablePdfWarningCode
{
    /// Some recognized text could not be placed because no glyph exists.
    UnmappedText,
    /// Non-Latin text was found but no Unicode font is available to embed.
    UnicodeFontUnavailable,
    /// The output could not be reopened for validation.
    ValidationFailed,
    /// The build has no PDF reader, so the output was not reopened.
    ValidationSkipped
};

/// A structured, non-fatal problem. Nothing is dropped silently: every skipped
/// word is accounted for by one of these.
struct SearchablePdfWarning
{
    SearchablePdfWarningCode code = SearchablePdfWarningCode::UnmappedText;
    QString message;
    QString detail;
};

/// Outcome of reopening the generated file.
struct SearchablePdfValidation
{
    bool performed = false;
    bool opened = false;
    bool pageCountMatches = false;
    bool textExtractionMatches = false;
    int actualPageCount = 0;
    QStringList missingSamples;
};

/// Everything one export produced, including what could not be represented.
struct SearchablePdfResult
{
    QString path;
    int pageCount = 0;
    int placedWords = 0;
    int unmappedWords = 0;
    SearchablePdfValidation validation;
    QVector<SearchablePdfWarning> warnings;

    [[nodiscard]] bool isSuccess() const { return pageCount > 0; }
};

/// One page of a searchable PDF: the visual page image plus the text that was
/// recognized on it.
struct SearchablePdfPage
{
    QImage image;
    OcrPageResult ocr;
};

/// Writes a searchable PDF: every page image is kept as the visual layer and
/// the recognized words are drawn above it in PDF text render mode 3
/// (invisible), positioned from their normalized bounding boxes. All pages
/// share one page tree, one font resource set, and one cross-reference table.
class SearchablePdfWriter
{
public:
    using PageInput = SearchablePdfPage;

    struct Options
    {
        QString title;
        QString creator = QStringLiteral("Averunie");
        QString producer = QStringLiteral("Averunie Searchable PDF Writer");
        /// Reject pages wider or taller than this, in pixels.
        int maxImageDimension = 10000;
        /// Reject a page with more pixels than this.
        qint64 maxImagePixels = 100'000'000;
        /// Reject documents with more pages than this.
        int maxPages = 1000;
        /// Reject documents whose page images add up to more pixels than this.
        qint64 maxTotalPixels = 1'000'000'000;
        /// Reject documents whose encoded page images add up to more bytes.
        qint64 maxTotalBytes = 2'000'000'000;
        /// Smallest font size used for a word, in points.
        double minimumFontSize = 1.0;
    };

    /// Writes every page into one document. Fails with a ResourceLimit error
    /// when the page, pixel, or byte budgets are exceeded, and with an
    /// InvalidDocument error for empty input.
    static Result<SearchablePdfResult> write(const QString &outputPath,
                                             const QVector<PageInput> &pages,
                                             const Options &options);
    /// Same, with the default options. A separate overload is used instead of a
    /// default argument because GCC rejects a braced default for a nested type
    /// with default member initializers inside its own enclosing class.
    static Result<SearchablePdfResult> write(const QString &outputPath,
                                             const QVector<PageInput> &pages);

    /// Convenience overload for a single page.
    static Result<SearchablePdfResult> write(const QString &outputPath,
                                             const QImage &pageImage,
                                             const OcrPageResult &ocrPage,
                                             const Options &options);
    static Result<SearchablePdfResult> write(const QString &outputPath,
                                             const QImage &pageImage,
                                             const OcrPageResult &ocrPage);
};

} // namespace averunie

