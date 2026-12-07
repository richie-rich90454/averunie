#pragma once

#include "formats/DocumentAdapter.h"

namespace averunie {

/// Reads OpenDocument packages: text (ODT), spreadsheet (ODS), and
/// presentation (ODP) documents share the ZIP and XML infrastructure.
class OdfAdapter final : public DocumentAdapter
{
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("odf"); }
    [[nodiscard]] QString displayName() const override { return QStringLiteral("OpenDocument"); }
    [[nodiscard]] bool supports(DocumentFormat format) const override;
    [[nodiscard]] AdapterCapabilities capabilities() const override;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options) const override;
};

} // namespace averunie
