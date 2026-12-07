#include "OfficeRenderAdapter.h"

#include <QFileInfo>

#include <memory>
#include <utility>

#include "document/detection/FormatDetector.h"
#include "formats/office/DocxAdapter.h"
#include "formats/office/OdfAdapter.h"
#include "formats/office/PptxAdapter.h"
#include "formats/office/XlsxAdapter.h"

namespace averunie {

OfficeRenderAdapter::OfficeRenderAdapter(LibreOfficeConverter converter)
    : m_converter(std::move(converter))
{
}

QString OfficeRenderAdapter::id() const
{
    return QStringLiteral("office-render");
}

QString OfficeRenderAdapter::displayName() const
{
    return QStringLiteral("Office document (structure and optional PDF render)");
}

bool OfficeRenderAdapter::supports(DocumentFormat format) const
{
    switch (format) {
    case DocumentFormat::Docx:
    case DocumentFormat::Xlsx:
    case DocumentFormat::Pptx:
    case DocumentFormat::Odt:
    case DocumentFormat::Ods:
    case DocumentFormat::Odp:
        return true;
    default:
        return false;
    }
}

AdapterCapabilities OfficeRenderAdapter::capabilities() const
{
    AdapterCapabilities capabilities;
    capabilities.canReadStructure = true;
    capabilities.canExtractText = true;
    capabilities.canExtractImages = true;
    capabilities.canInspectAccessibility = true;
    capabilities.canRender = m_converter.isAvailable();
    capabilities.notes << QStringLiteral(
        "Structural extraction is delegated to the DOCX, XLSX, PPTX and ODF adapters.");
    capabilities.notes << QStringLiteral(
        "PDF rendering is optional, uses a user-installed LibreOffice, and is a separate operation.");
    capabilities.notes << QStringLiteral(
        "The rendered PDF and the structural document are different representations; neither replaces the other.");
    if (!m_converter.isAvailable()) {
        capabilities.notes << QStringLiteral(
            "LibreOffice is not configured, so high-fidelity rendering is unavailable.");
    }
    return capabilities;
}

Result<Document> OfficeRenderAdapter::load(const QString &path, const LoadOptions &options) const
{
    if (!supports(FormatDetector::detect(path).format)) {
        return fail(ErrorCode::UnsupportedFormat, QStringLiteral("The file is not an Office document"),
                    path);
    }
    // A private registry keeps dispatch explicit and can never recurse into this adapter.
    FormatRegistry structural;
    structural.addAdapter(std::make_unique<DocxAdapter>());
    structural.addAdapter(std::make_unique<XlsxAdapter>());
    structural.addAdapter(std::make_unique<PptxAdapter>());
    structural.addAdapter(std::make_unique<OdfAdapter>());
    return structural.load(path, options);
}

Result<QString> OfficeRenderAdapter::renderToPdf(const Document &structural,
                                                 const QString &outputPath,
                                                 const LibreOfficeConversionOptions &options) const
{
    if (!structural.isValid()) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("No structural document was provided"));
    }
    if (!supports(FormatDetector::detect(structural.sourcePath).format)) {
        return fail(ErrorCode::UnsupportedFormat, QStringLiteral("The document is not an Office document"),
                    structural.format);
    }
    if (!QFileInfo::exists(structural.sourcePath)) {
        return fail(ErrorCode::FileNotFound,
                    QStringLiteral("The source document is no longer available"),
                    structural.sourcePath);
    }
    return m_converter.convertToPdf(structural.sourcePath, outputPath, options);
}

} // namespace averunie
