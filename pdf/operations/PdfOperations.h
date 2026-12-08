#pragma once

#include <atomic>

#include "core/errors/Result.h"
#include "pdf/operations/PdfOperationTypes.h"

namespace averunie {

/// qpdf-backed page operations.
///
/// Every operation writes to a separate output and refuses to overwrite its
/// input. Without qpdf each method fails with ExternalToolUnavailable.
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

    /// Cooperative cancellation. It is honored between pages and before the
    /// output is written; qpdf's final write cannot be interrupted.
    void requestCancel() { m_cancelRequested.store(true); }
    void resetCancel() { m_cancelRequested.store(false); }
    [[nodiscard]] bool isCancelRequested() const { return m_cancelRequested.load(); }

private:
    std::atomic<bool> m_cancelRequested{false};
};

} // namespace averunie
