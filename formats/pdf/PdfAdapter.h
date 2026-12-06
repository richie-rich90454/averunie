#pragma once

#include "formats/DocumentAdapter.h"

namespace averunie {

/// Reads PDF structure, metadata, and text through Qt PDF.
class PdfAdapter final : public DocumentAdapter
{
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("pdf"); }
    [[nodiscard]] QString displayName() const override { return QStringLiteral("PDF document"); }
    [[nodiscard]] bool supports(DocumentFormat format) const override
    {
        return format == DocumentFormat::Pdf;
    }
    [[nodiscard]] AdapterCapabilities capabilities() const override;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options) const override;
};

} // namespace averunie
