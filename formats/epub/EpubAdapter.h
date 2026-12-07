#pragma once

#include "formats/DocumentAdapter.h"

namespace averunie {

/// Reads an EPUB publication through its container, OPF package, spine order,
/// and XHTML content documents.
class EpubAdapter final : public DocumentAdapter
{
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("epub"); }
    [[nodiscard]] QString displayName() const override { return QStringLiteral("EPUB book"); }
    [[nodiscard]] bool supports(DocumentFormat format) const override
    {
        return format == DocumentFormat::Epub;
    }
    [[nodiscard]] AdapterCapabilities capabilities() const override;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options) const override;
};

} // namespace averunie
