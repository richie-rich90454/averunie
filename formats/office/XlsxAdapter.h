#pragma once

#include "formats/DocumentAdapter.h"

namespace averunie {

/// Reads a SpreadsheetML workbook: sheets, shared strings, cell values,
/// formulas as cell metadata text, merged ranges as spans, and hyperlinks.
class XlsxAdapter final : public DocumentAdapter
{
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("xlsx"); }
    [[nodiscard]] QString displayName() const override { return QStringLiteral("Excel workbook"); }
    [[nodiscard]] bool supports(DocumentFormat format) const override
    {
        return format == DocumentFormat::Xlsx;
    }
    [[nodiscard]] AdapterCapabilities capabilities() const override;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options) const override;
};

} // namespace averunie
