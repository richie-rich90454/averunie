#pragma once

#include <QString>

#include "formats/DocumentAdapter.h"
#include "formats/office/LibreOfficeConverter.h"

namespace averunie {

/// Office adapter that keeps two representations strictly separate.
///
/// - The structural representation describes headings, paragraphs, tables,
///   images and reading order. It is produced by the existing DOCX, XLSX, PPTX
///   and ODF adapters and never reconstructs page layout.
/// - The rendered representation is a PDF produced by a user-installed
///   LibreOffice, when one is configured. It preserves visual layout but is a
///   derived artifact: it never replaces the structural document or the
///   original file.
///
/// Rendering is an explicit, separate operation (`renderToPdf`); `load` only
/// performs structural extraction.
class OfficeRenderAdapter final : public DocumentAdapter
{
public:
    explicit OfficeRenderAdapter(LibreOfficeConverter converter = {});

    [[nodiscard]] QString id() const override;
    [[nodiscard]] QString displayName() const override;
    [[nodiscard]] bool supports(DocumentFormat format) const override;
    [[nodiscard]] AdapterCapabilities capabilities() const override;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options) const override;

    /// Renders the already-loaded `structural` document to a PDF at
    /// `outputPath` and returns that path. The structural document and the PDF
    /// are different representations of the same source; neither is modified
    /// by this call and the PDF is never fed back as structure.
    [[nodiscard]] Result<QString> renderToPdf(
        const Document &structural, const QString &outputPath,
        const LibreOfficeConversionOptions &options = {}) const;

    [[nodiscard]] const LibreOfficeConverter &converter() const { return m_converter; }

private:
    LibreOfficeConverter m_converter;
};

} // namespace averunie
