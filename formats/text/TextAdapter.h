#pragma once

#include "formats/DocumentAdapter.h"

namespace averunie {

/// Reads text-based formats: plain text, Markdown, HTML, CSV, TSV, XML, JSON,
/// and YAML. Each format keeps its own structure where it is meaningful.
class TextAdapter final : public DocumentAdapter
{
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("text"); }
    [[nodiscard]] QString displayName() const override { return QStringLiteral("Text-based document"); }
    [[nodiscard]] bool supports(DocumentFormat format) const override;
    [[nodiscard]] AdapterCapabilities capabilities() const override;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options) const override;
};

} // namespace averunie
