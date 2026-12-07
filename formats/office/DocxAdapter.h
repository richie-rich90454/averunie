#pragma once

#include "formats/DocumentAdapter.h"

namespace averunie {

/// Reads the structure of a WordprocessingML document: paragraphs, heading
/// styles, lists, tables, hyperlinks, images as references, and core metadata.
/// It never renders the page layout.
class DocxAdapter final : public DocumentAdapter
{
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("docx"); }
    [[nodiscard]] QString displayName() const override { return QStringLiteral("Word document"); }
    [[nodiscard]] bool supports(DocumentFormat format) const override
    {
        return format == DocumentFormat::Docx;
    }
    [[nodiscard]] AdapterCapabilities capabilities() const override;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options) const override;
};

} // namespace averunie
