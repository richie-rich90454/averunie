#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include "core/errors/Result.h"

namespace averunie {

/// The numbering styles a PDF page label range can use (/S).
enum class PageLabelStyle
{
    None,           ///< No visible number, only a prefix.
    Decimal,        ///< 1, 2, 3... (/S /D)
    RomanUppercase, ///< I, II, III... (/S /R)
    RomanLowercase, ///< i, ii, iii... (/S /r)
    LettersUppercase, ///< A, B, ... Z, AA... (/S /A)
    LettersLowercase  ///< a, b, ... z, aa... (/S /a)
};

[[nodiscard]] QString pageLabelStyleName(PageLabelStyle style);

/// Render one label number in the given style. Numbers below one render empty.
[[nodiscard]] QString formatPageLabelNumber(PageLabelStyle style, int number);

/// Parse a rendered number back to its integer value, or return -1 when the
/// text is not a number in that style.
[[nodiscard]] int parsePageLabelNumber(PageLabelStyle style, const QString &text);

/// One entry of the PDF page label number tree.
struct PageLabelRange
{
    /// Zero-based physical page index where the range starts.
    int startPageIndex = 0;
    PageLabelStyle style = PageLabelStyle::None;
    QString prefix;
    /// The number shown on `startPageIndex`.
    int startNumber = 1;
};

/// The page labels of one document, plus whether they could be read at all.
struct PageLabelMapping
{
    /// Sorted by `startPageIndex`.
    QVector<PageLabelRange> ranges;
    /// Zero when the backend could not report it.
    int pageCount = 0;
    bool inspected = false;
    /// Why the labels are empty, when they could not be inspected.
    QString reason;
    QStringList notes;

    [[nodiscard]] bool isEmpty() const { return ranges.isEmpty(); }
    /// The label a reader sees for a physical page. Falls back to decimal
    /// numbering when no range applies, as the PDF specification requires.
    [[nodiscard]] QString labelForPage(int pageIndex) const;
    /// The physical page index shown as `label`, or -1 when no page uses it.
    [[nodiscard]] int pageForLabel(const QString &label) const;
    [[nodiscard]] QString summary() const;
};

struct PageLabelRequest
{
    QString path;
    /// Password for an encrypted document. It is never logged or stored.
    QString password;

    [[nodiscard]] Status validate() const;
};

/// Reads page labels through qpdf.
///
/// Without qpdf it returns an empty mapping whose `reason` explains why,
/// instead of inventing labels from the page count.
class PageLabelReader
{
public:
    PageLabelReader() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    [[nodiscard]] static Result<PageLabelMapping> read(const PageLabelRequest &request);
};

} // namespace averunie
