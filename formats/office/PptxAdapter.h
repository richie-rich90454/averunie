#pragma once

#include "formats/DocumentAdapter.h"

namespace averunie {

/// Reads a PresentationML deck: slides in presentation order, titles, text
/// boxes, images as references, and speaker notes.
class PptxAdapter final : public DocumentAdapter
{
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("pptx"); }
    [[nodiscard]] QString displayName() const override { return QStringLiteral("PowerPoint presentation"); }
    [[nodiscard]] bool supports(DocumentFormat format) const override
    {
        return format == DocumentFormat::Pptx;
    }
    [[nodiscard]] AdapterCapabilities capabilities() const override;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options) const override;
};

} // namespace averunie
