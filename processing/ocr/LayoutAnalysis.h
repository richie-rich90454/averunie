#pragma once

#include <QSizeF>
#include <QVector>

#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"
#include "processing/ocr/OcrTypes.h"

namespace averunie {

/// Reconstructs page structure and reading order from recognized words.
///
/// Only word boxes and text are used, never engine-specific line data, so the
/// result is the same for every OCR provider. Everything is deterministic:
/// the same words always produce the same blocks, whatever order they arrive
/// in.
class LayoutAnalysis
{
public:
    struct Options
    {
        /// Reject a page with more non-empty words than this.
        int maxWords = 200'000;
        /// Minimum vertical overlap, relative to the shorter word, for two
        /// words to share a text line.
        double lineOverlap = 0.5;
        /// Minimum whitespace gutter, as a fraction of the page width, that
        /// separates two columns.
        double columnGutter = 0.03;
        /// Maximum line gap, as a multiple of the median line height, inside
        /// one paragraph.
        double paragraphGap = 0.6;
        /// A line this much taller than the median line is a heading.
        double headingHeight = 1.25;
    };

    /// Groups words into lines, lines into columns and blocks, and returns
    /// canonical blocks in reading order (column by column, top to bottom
    /// inside a column). Boxes are normalized to the page, as in OcrWord.
    ///
    /// Empty words and boxes with no area after normalization are skipped.
    /// `pageImageSize` is in pixels; a non-positive or non-finite size falls
    /// back to a square so the layout is still deterministic. Returns a
    /// ResourceLimit error when the page exceeds Options::maxWords.
    static Result<QVector<Block>> analyze(const OcrPageResult &page,
                                         const QSizeF &pageImageSize,
                                         const Options &options);
    /// Overload with the default options, used instead of a default argument
    /// because GCC rejects braced defaults for nested types inside their own
    /// enclosing class.
    static Result<QVector<Block>> analyze(const OcrPageResult &page,
                                         const QSizeF &pageImageSize);
};

} // namespace averunie
