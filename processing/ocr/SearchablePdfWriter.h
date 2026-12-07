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

/// Writes a one-page searchable PDF: the page image is kept as the visual
/// layer and the recognized words are drawn above it in PDF text render mode 3
/// (invisible), positioned from their normalized bounding boxes.
class SearchablePdfWriter
{
public:
    struct Options
    {
        QString title;
        QString creator = QStringLiteral("Averunie");
        QString producer = QStringLiteral("Averunie Searchable PDF Writer");
        /// Reject pages wider or taller than this, in pixels.
        int maxImageDimension = 10000;
        /// Reject pages with more total pixels than this.
        qint64 maxImagePixels = 100'000'000;
        /// Smallest font size used for a word, in points.
        double minimumFontSize = 1.0;
    };

    static Result<SearchablePdfResult> write(const QString &outputPath,
                                             const QImage &pageImage,
                                             const OcrPageResult &ocrPage,
                                             const Options &options = {});
};

} // namespace averunie
