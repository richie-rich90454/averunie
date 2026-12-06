#pragma once

#include <QFileInfo>
#include <QMarginsF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>

#include "core/errors/Result.h"

namespace averunie {

/// The page-level operations the PDF tools workspace can perform.
enum class PageOperation
{
    Merge,
    Split,
    Extract,
    Reorder,
    Rotate,
    Delete,
    Duplicate,
    InsertBlank,
    Reverse,
    Crop
};

[[nodiscard]] inline QString pageOperationName(PageOperation operation)
{
    switch (operation) {
    case PageOperation::Merge:
        return QStringLiteral("Merge");
    case PageOperation::Split:
        return QStringLiteral("Split");
    case PageOperation::Extract:
        return QStringLiteral("Extract pages");
    case PageOperation::Reorder:
        return QStringLiteral("Reorder pages");
    case PageOperation::Rotate:
        return QStringLiteral("Rotate pages");
    case PageOperation::Delete:
        return QStringLiteral("Delete pages");
    case PageOperation::Duplicate:
        return QStringLiteral("Duplicate pages");
    case PageOperation::InsertBlank:
        return QStringLiteral("Insert blank pages");
    case PageOperation::Reverse:
        return QStringLiteral("Reverse pages");
    case PageOperation::Crop:
        return QStringLiteral("Crop pages");
    }
    return QStringLiteral("Unknown operation");
}

[[nodiscard]] inline QString pageOperationDescription(PageOperation operation)
{
    switch (operation) {
    case PageOperation::Merge:
        return QStringLiteral("Combine several PDFs into one, keeping their page order.");
    case PageOperation::Split:
        return QStringLiteral("Write consecutive chunks of pages into separate files.");
    case PageOperation::Extract:
        return QStringLiteral("Keep only the selected pages.");
    case PageOperation::Reorder:
        return QStringLiteral("Rearrange pages into an explicit new order.");
    case PageOperation::Rotate:
        return QStringLiteral("Rotate the selected pages clockwise.");
    case PageOperation::Delete:
        return QStringLiteral("Remove the selected pages.");
    case PageOperation::Duplicate:
        return QStringLiteral("Insert extra copies of the selected pages.");
    case PageOperation::InsertBlank:
        return QStringLiteral("Insert blank pages before the given page numbers.");
    case PageOperation::Reverse:
        return QStringLiteral("Reverse the order of the selected pages.");
    case PageOperation::Crop:
        return QStringLiteral("Trim margins from the selected pages.");
    }
    return QString();
}

/// True when the operation selects pages through a PageRange.
[[nodiscard]] inline bool pageOperationUsesPageRange(PageOperation operation)
{
    switch (operation) {
    case PageOperation::Extract:
    case PageOperation::Rotate:
    case PageOperation::Delete:
    case PageOperation::Duplicate:
    case PageOperation::Reverse:
    case PageOperation::Crop:
        return true;
    case PageOperation::Merge:
    case PageOperation::Split:
    case PageOperation::Reorder:
    case PageOperation::InsertBlank:
        return false;
    }
    return false;
}

/// A normalized, 0-based page selection.
///
/// Parsing accepts "1-3,7,10-" (an omitted end means the last page and an
/// omitted start means the first page). Duplicates and out-of-order tokens are
/// normalized: the result is always sorted and unique.
class PageRange
{
public:
    PageRange() = default;

    [[nodiscard]] static Result<PageRange> parse(const QString &text, int pageCount);
    [[nodiscard]] static Result<PageRange> fromPages(QVector<int> oneBasedPages, int pageCount);

    [[nodiscard]] const QVector<int> &pages() const { return m_pages; }
    [[nodiscard]] QVector<int> oneBasedPages() const;
    [[nodiscard]] bool isEmpty() const { return m_pages.isEmpty(); }
    [[nodiscard]] int count() const { return static_cast<int>(m_pages.size()); }
    [[nodiscard]] bool contains(int zeroBasedPage) const { return m_pages.contains(zeroBasedPage); }
    [[nodiscard]] bool fits(int pageCount) const;

    /// Compact human-readable form, for example "1-3,7".
    [[nodiscard]] QString toString() const;

    [[nodiscard]] bool operator==(const PageRange &) const = default;

private:
    QVector<int> m_pages;
};

namespace pdf_detail {

inline bool parseDigits(const QString &text, int &value)
{
    if (text.isEmpty()) {
        return false;
    }
    for (const QChar character : text) {
        if (!character.isDigit()) {
            return false;
        }
    }
    bool ok = false;
    value = text.toInt(&ok);
    return ok;
}

inline QString normalizedPath(const QString &path)
{
    const QString absolute = QFileInfo(path).absoluteFilePath();
#ifdef Q_OS_WIN
    return absolute.toLower();
#else
    return absolute;
#endif
}

inline Status validateInputList(const QStringList &inputs)
{
    if (inputs.isEmpty()) {
        return fail(QStringLiteral("No input files"),
                    QStringLiteral("Choose at least one PDF."));
    }
    for (const QString &input : inputs) {
        if (input.trimmed().isEmpty()) {
            return fail(QStringLiteral("Empty input path"),
                        QStringLiteral("Remove the empty entry from the input list."));
        }
    }
    return {};
}

inline Status validateDistinctOutput(const QString &output, const QStringList &inputs)
{
    if (output.trimmed().isEmpty()) {
        return fail(QStringLiteral("No output path"),
                    QStringLiteral("Choose where to write the result."));
    }
    const QString normalizedOutput = normalizedPath(output);
    for (const QString &input : inputs) {
        if (!input.trimmed().isEmpty()
            && normalizedPath(input) == normalizedOutput) {
            return fail(QStringLiteral("Output would overwrite the input"),
                        QStringLiteral("Choose a different output path; Averunie never overwrites the source document."));
        }
    }
    return {};
}

inline Status validateSingleFile(const QString &input, const QString &output)
{
    if (input.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to operate on."));
    }
    return validateDistinctOutput(output, QStringList{input});
}

} // namespace pdf_detail

inline Result<PageRange> PageRange::parse(const QString &text, int pageCount)
{
    if (pageCount < 1) {
        return fail(QStringLiteral("Cannot read a page range"),
                    QStringLiteral("The document has no pages."));
    }
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return fail(QStringLiteral("Page range is empty"),
                    QStringLiteral("Enter pages such as 1-3,7,10-."));
    }

    QSet<int> selected;
    const QStringList tokens = trimmed.split(QLatin1Char(','));
    for (const QString &rawToken : tokens) {
        const QString token = rawToken.trimmed();
        if (token.isEmpty()) {
            return fail(QStringLiteral("Invalid page range"),
                        QStringLiteral("There is an empty entry in \"%1\".").arg(trimmed));
        }

        const qsizetype dash = token.indexOf(QLatin1Char('-'));
        int start = 0;
        int end = 0;
        if (dash < 0) {
            if (!pdf_detail::parseDigits(token, start)) {
                return fail(QStringLiteral("Invalid page number"),
                            QStringLiteral("\"%1\" is not a page number.").arg(token));
            }
            end = start;
        } else {
            if (token.indexOf(QLatin1Char('-'), dash + 1) >= 0) {
                return fail(QStringLiteral("Invalid page range"),
                            QStringLiteral("\"%1\" has more than one dash.").arg(token));
            }
            const QString startText = token.left(dash).trimmed();
            const QString endText = token.mid(dash + 1).trimmed();
            if (startText.isEmpty() && endText.isEmpty()) {
                return fail(QStringLiteral("Invalid page range"),
                            QStringLiteral("\"-\" does not select any page."));
            }
            start = 1;
            end = pageCount;
            if (!startText.isEmpty() && !pdf_detail::parseDigits(startText, start)) {
                return fail(QStringLiteral("Invalid page number"),
                            QStringLiteral("\"%1\" is not a page number.").arg(startText));
            }
            if (!endText.isEmpty() && !pdf_detail::parseDigits(endText, end)) {
                return fail(QStringLiteral("Invalid page number"),
                            QStringLiteral("\"%1\" is not a page number.").arg(endText));
            }
        }

        if (start < 1 || end < 1 || start > pageCount || end > pageCount) {
            return fail(QStringLiteral("Page range is out of bounds"),
                        QStringLiteral("Pages must be between 1 and %1.").arg(pageCount));
        }
        if (end < start) {
            return fail(QStringLiteral("Page range is reversed"),
                        QStringLiteral("\"%1\" ends before it starts.").arg(token));
        }
        for (int page = start; page <= end; ++page) {
            selected.insert(page - 1);
        }
    }

    PageRange range;
    range.m_pages.reserve(selected.size());
    for (const int page : selected) {
        range.m_pages.append(page);
    }
    std::sort(range.m_pages.begin(), range.m_pages.end());
    return range;
}

inline Result<PageRange> PageRange::fromPages(QVector<int> oneBasedPages, int pageCount)
{
    if (oneBasedPages.isEmpty()) {
        return fail(QStringLiteral("No pages selected"),
                    QStringLiteral("Select at least one page."));
    }
    QSet<int> selected;
    for (const int page : oneBasedPages) {
        if (page < 1 || page > pageCount) {
            return fail(QStringLiteral("Page is out of bounds"),
                        QStringLiteral("Page %1 does not exist; the document has %2 pages.")
                            .arg(page)
                            .arg(pageCount));
        }
        selected.insert(page - 1);
    }

    PageRange range;
    range.m_pages.reserve(selected.size());
    for (const int page : selected) {
        range.m_pages.append(page);
    }
    std::sort(range.m_pages.begin(), range.m_pages.end());
    return range;
}

inline QVector<int> PageRange::oneBasedPages() const
{
    QVector<int> pages;
    pages.reserve(m_pages.size());
    for (const int page : m_pages) {
        pages.append(page + 1);
    }
    return pages;
}

inline bool PageRange::fits(int pageCount) const
{
    return !m_pages.isEmpty() && m_pages.first() >= 0 && m_pages.last() < pageCount;
}

inline QString PageRange::toString() const
{
    QStringList parts;
    int index = 0;
    while (index < m_pages.size()) {
        const int start = m_pages.at(index);
        int end = start;
        while (index + 1 < m_pages.size() && m_pages.at(index + 1) == end + 1) {
            ++index;
            end = m_pages.at(index);
        }
        if (start == end) {
            parts << QString::number(start + 1);
        } else {
            parts << QStringLiteral("%1-%2").arg(start + 1).arg(end + 1);
        }
        ++index;
    }
    return parts.join(QLatin1Char(','));
}

/// Parse a comma-separated list of 1-based page numbers.
///
/// The order is preserved and duplicates are rejected, which is what Reorder
/// and InsertBlank need. Use PageRange for set-like selection with ranges.
[[nodiscard]] inline Result<QVector<int>> parsePageNumbers(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return fail(QStringLiteral("No page numbers"),
                    QStringLiteral("Enter page numbers such as 3,1,2."));
    }

    QVector<int> pages;
    QSet<int> seen;
    const QStringList tokens = trimmed.split(QLatin1Char(','));
    for (const QString &rawToken : tokens) {
        const QString token = rawToken.trimmed();
        int page = 0;
        if (!pdf_detail::parseDigits(token, page) || page < 1) {
            return fail(QStringLiteral("Invalid page number"),
                        QStringLiteral("\"%1\" is not a positive page number.").arg(token));
        }
        if (seen.contains(page)) {
            return fail(QStringLiteral("Duplicate page number"),
                        QStringLiteral("Page %1 appears more than once.").arg(page));
        }
        seen.insert(page);
        pages.append(page);
    }
    return pages;
}

struct MergeRequest
{
    QStringList inputs;
    QString outputPath;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateInputList(inputs); !status) {
            return status;
        }
        return pdf_detail::validateDistinctOutput(outputPath, inputs);
    }
};

struct SplitRequest
{
    QString inputPath;
    QString outputDirectory;
    int pagesPerFile = 1;

    [[nodiscard]] Status validate() const
    {
        if (inputPath.trimmed().isEmpty()) {
            return fail(QStringLiteral("No input file"),
                        QStringLiteral("Choose a PDF to split."));
        }
        if (outputDirectory.trimmed().isEmpty()) {
            return fail(QStringLiteral("No output folder"),
                        QStringLiteral("Choose a folder for the split files."));
        }
        if (pagesPerFile < 1) {
            return fail(QStringLiteral("Invalid chunk size"),
                        QStringLiteral("Each split file needs at least one page."));
        }
        return {};
    }
};

struct ExtractRequest
{
    QString inputPath;
    QString outputPath;
    PageRange range;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateSingleFile(inputPath, outputPath); !status) {
            return status;
        }
        if (range.isEmpty()) {
            return fail(QStringLiteral("No pages selected"),
                        QStringLiteral("Select at least one page to extract."));
        }
        return {};
    }
};

struct ReorderRequest
{
    QString inputPath;
    QString outputPath;
    /// 1-based page order. It must be a permutation of every page.
    QVector<int> order;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateSingleFile(inputPath, outputPath); !status) {
            return status;
        }
        if (order.isEmpty()) {
            return fail(QStringLiteral("No page order"),
                        QStringLiteral("Enter the new page order, for example 3,1,2."));
        }
        QSet<int> seen;
        for (const int page : order) {
            if (page < 1) {
                return fail(QStringLiteral("Invalid page number"),
                            QStringLiteral("Page numbers start at 1."));
            }
            if (seen.contains(page)) {
                return fail(QStringLiteral("Duplicate page number"),
                            QStringLiteral("Page %1 appears more than once in the order.").arg(page));
            }
            seen.insert(page);
        }
        return {};
    }
};

struct RotateRequest
{
    QString inputPath;
    QString outputPath;
    PageRange range;
    /// Clockwise rotation in degrees; a multiple of 90.
    int degrees = 90;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateSingleFile(inputPath, outputPath); !status) {
            return status;
        }
        if (range.isEmpty()) {
            return fail(QStringLiteral("No pages selected"),
                        QStringLiteral("Select at least one page to rotate."));
        }
        if (degrees % 90 != 0) {
            return fail(QStringLiteral("Invalid rotation"),
                        QStringLiteral("Rotation must be a multiple of 90 degrees."));
        }
        return {};
    }
};

struct DeleteRequest
{
    QString inputPath;
    QString outputPath;
    PageRange range;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateSingleFile(inputPath, outputPath); !status) {
            return status;
        }
        if (range.isEmpty()) {
            return fail(QStringLiteral("No pages selected"),
                        QStringLiteral("Select at least one page to delete."));
        }
        return {};
    }
};

struct DuplicateRequest
{
    QString inputPath;
    QString outputPath;
    PageRange range;
    /// Extra copies inserted after each selected page.
    int copies = 1;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateSingleFile(inputPath, outputPath); !status) {
            return status;
        }
        if (range.isEmpty()) {
            return fail(QStringLiteral("No pages selected"),
                        QStringLiteral("Select at least one page to duplicate."));
        }
        if (copies < 1 || copies > 100) {
            return fail(QStringLiteral("Invalid copy count"),
                        QStringLiteral("Copies must be between 1 and 100."));
        }
        return {};
    }
};

struct InsertBlankRequest
{
    QString inputPath;
    QString outputPath;
    /// 1-based page numbers the blank pages are inserted before. pageCount + 1
    /// appends at the end.
    QVector<int> beforePages;
    /// Number of blank pages inserted at each position.
    int count = 1;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateSingleFile(inputPath, outputPath); !status) {
            return status;
        }
        if (beforePages.isEmpty()) {
            return fail(QStringLiteral("No insertion points"),
                        QStringLiteral("Enter where to insert the blank pages."));
        }
        QSet<int> seen;
        for (const int page : beforePages) {
            if (page < 1) {
                return fail(QStringLiteral("Invalid page number"),
                            QStringLiteral("Insertion points start at page 1."));
            }
            if (seen.contains(page)) {
                return fail(QStringLiteral("Duplicate insertion point"),
                            QStringLiteral("Page %1 is listed more than once.").arg(page));
            }
            seen.insert(page);
        }
        if (count < 1 || count > 100) {
            return fail(QStringLiteral("Invalid blank page count"),
                        QStringLiteral("The count must be between 1 and 100."));
        }
        return {};
    }
};

struct ReverseRequest
{
    QString inputPath;
    QString outputPath;
    PageRange range;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateSingleFile(inputPath, outputPath); !status) {
            return status;
        }
        if (range.isEmpty()) {
            return fail(QStringLiteral("No pages selected"),
                        QStringLiteral("Select at least one page to reverse."));
        }
        return {};
    }
};

struct CropRequest
{
    QString inputPath;
    QString outputPath;
    PageRange range;
    /// Visual margins in PDF points, trimmed from each edge.
    QMarginsF margins;

    [[nodiscard]] Status validate() const
    {
        if (const Status status = pdf_detail::validateSingleFile(inputPath, outputPath); !status) {
            return status;
        }
        if (range.isEmpty()) {
            return fail(QStringLiteral("No pages selected"),
                        QStringLiteral("Select at least one page to crop."));
        }
        if (margins.left() < 0.0 || margins.top() < 0.0 || margins.right() < 0.0
            || margins.bottom() < 0.0) {
            return fail(QStringLiteral("Invalid crop margins"),
                        QStringLiteral("Margins cannot be negative."));
        }
        if (margins.isNull()) {
            return fail(QStringLiteral("Nothing to crop"),
                        QStringLiteral("Set at least one margin greater than zero."));
        }
        return {};
    }
};

} // namespace averunie
