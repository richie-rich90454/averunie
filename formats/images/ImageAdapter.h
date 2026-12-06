#pragma once

#include "formats/DocumentAdapter.h"

namespace averunie {

/// Opens image documents. Multi-page TIFF files become multiple pages.
class ImageAdapter final : public DocumentAdapter
{
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("image"); }
    [[nodiscard]] QString displayName() const override { return QStringLiteral("Image document"); }
    [[nodiscard]] bool supports(DocumentFormat format) const override;
    [[nodiscard]] AdapterCapabilities capabilities() const override;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options) const override;
};

} // namespace averunie
