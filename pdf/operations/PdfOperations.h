#pragma once

#include <atomic>

#include "core/errors/Result.h"
#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/preservation/DocumentPreservation.h"

namespace averunie {

/// The preservation report produced by one operation output.
///
/// Page operations snapshot every input and every output and compare them with
/// the expectation documented on PdfOperations. `diff.operation` names the
/// operation; `summary()` is the display-ready roll-up a UI can show later.
struct OperationPreservation
{
    PageOperation operation = PageOperation::Merge;
    QStringList inputPaths;
    QStringList outputPaths;
    PreservationDiff diff;

    [[nodiscard]] PreservationSummary summary() const { return diff.summaryStruct(); }
    [[nodiscard]] QString summaryText() const { return summary().lines.join(QLatin1Char('\n')); }
};

/// qpdf-backed page operations.
///
/// Every operation writes to a separate output and refuses to overwrite its
/// input. Without qpdf each method fails with ExternalToolUnavailable.
///
/// Merge also carries document-level structure: the first declared /Lang, a
/// rebuilt Info dictionary (first title with a document count, joined and
/// de-duplicated author/subject/keywords, Averunie as creator and producer,
/// dates from the newest input), the XMP packet when exactly one input has
/// one, every embedded file (duplicate names get a numeric suffix), and the
/// merged /AcroForm field trees (duplicate fully qualified field names get a
/// numeric suffix, /DR resources are merged, /DA comes from the first input,
/// /NeedAppearances survives from any input, and /XFA is never carried).
///
/// Preservation expectations, one entry per output:
/// - Merge: the output page count equals the sum of the input page counts.
/// - Split: every chunk keeps exactly the pages it was given.
/// - Extract: exactly the selected pages survive.
/// - Reorder, Rotate, Reverse, Crop: the page count is unchanged.
/// - Delete: exactly the unselected pages survive.
/// - Duplicate: every page survives plus `copies` extra per selected page.
/// - Insert blank: every page survives plus `count` blanks per insertion point.
/// - Page labels: the page count is unchanged.
///
/// Operations that keep every page (Rotate, Reorder, Reverse, Crop, Duplicate,
/// Insert blank, Page labels) rewrite the document in place, so the outline,
/// links, forms, annotations, attachments, language and metadata are kept.
/// Merge, Split, Extract and Delete build a new page set; a planned page change
/// is classified Expected, and page-bound structure lost together with removed
/// pages is also classified Expected with a reason. Any other loss
/// (attachments, language, metadata) is classified Lost and listed in
/// OperationPreservation::summary().warnings.
class PdfOperations
{
public:
    PdfOperations() = default;

    PdfOperations(const PdfOperations &) = delete;
    PdfOperations &operator=(const PdfOperations &) = delete;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    /// Page count read through qpdf, independent of Qt PDF.
    [[nodiscard]] static Result<int> pageCount(const QString &path);

    [[nodiscard]] Status merge(const MergeRequest &request);
    [[nodiscard]] Result<QStringList> split(const SplitRequest &request);
    [[nodiscard]] Status extract(const ExtractRequest &request);
    [[nodiscard]] Status reorder(const ReorderRequest &request);
    [[nodiscard]] Status rotate(const RotateRequest &request);
    [[nodiscard]] Status removePages(const DeleteRequest &request);
    [[nodiscard]] Status duplicate(const DuplicateRequest &request);
    [[nodiscard]] Status insertBlank(const InsertBlankRequest &request);
    [[nodiscard]] Status reverse(const ReverseRequest &request);
    [[nodiscard]] Status crop(const CropRequest &request);
    [[nodiscard]] Status setPageLabels(const SetPageLabelsRequest &request);

    /// Reports from the most recent operation. Split writes one per output.
    [[nodiscard]] const QVector<OperationPreservation> &lastPreservationReports() const
    {
        return m_preservationReports;
    }
    /// The last report, or an unchecked one when the operation wrote nothing.
    [[nodiscard]] OperationPreservation lastPreservation() const
    {
        return m_preservationReports.isEmpty() ? OperationPreservation{}
                                               : m_preservationReports.last();
    }
    void clearPreservationReports() { m_preservationReports.clear(); }

    /// Cooperative cancellation. It is honored between pages and before the
    /// output is written; qpdf's final write cannot be interrupted.
    void requestCancel() { m_cancelRequested.store(true); }
    void resetCancel() { m_cancelRequested.store(false); }
    [[nodiscard]] bool isCancelRequested() const { return m_cancelRequested.load(); }

private:
    void recordPreservation(PageOperation operation,
                            const QVector<DocumentSnapshot> &inputs,
                            const QStringList &outputs,
                            const QVector<int> &expectedPageCounts);

    std::atomic<bool> m_cancelRequested{false};
    QVector<OperationPreservation> m_preservationReports;
};

} // namespace averunie
