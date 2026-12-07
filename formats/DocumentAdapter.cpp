#include "DocumentAdapter.h"

#include "formats/epub/EpubAdapter.h"
#include "formats/images/ImageAdapter.h"
#include "formats/office/DocxAdapter.h"
#include "formats/office/OdfAdapter.h"
#include "formats/office/PptxAdapter.h"
#include "formats/office/XlsxAdapter.h"
#include "formats/pdf/PdfAdapter.h"
#include "formats/text/TextAdapter.h"

namespace averunie {

FormatRegistry::FormatRegistry() = default;
FormatRegistry::~FormatRegistry() = default;

void FormatRegistry::addAdapter(std::unique_ptr<DocumentAdapter> adapter)
{
    if (adapter != nullptr) {
        m_adapters.push_back(std::move(adapter));
    }
}

const DocumentAdapter *FormatRegistry::adapterFor(DocumentFormat format) const
{
    for (const auto &adapter : m_adapters) {
        if (adapter->supports(format)) {
            return adapter.get();
        }
    }
    return nullptr;
}

const DocumentAdapter *FormatRegistry::adapterForFile(const QString &path) const
{
    return adapterFor(FormatDetector::detect(path).format);
}

Result<Document> FormatRegistry::load(const QString &path, const LoadOptions &options) const
{
    const FormatInfo info = FormatDetector::detect(path);
    if (info.format == DocumentFormat::Unknown) {
        return fail(QStringLiteral("Unsupported document"),
                    QStringLiteral("No adapter recognizes the file %1.").arg(path));
    }
    const DocumentAdapter *adapter = adapterFor(info.format);
    if (adapter == nullptr) {
        return fail(QStringLiteral("Unsupported document"),
                    QStringLiteral("No adapter is available for %1 documents.").arg(info.displayName));
    }
    return adapter->load(path, options);
}

QStringList FormatRegistry::supportedFormatIds() const
{
    QStringList result;
    for (const auto &adapter : m_adapters) {
        result << adapter->id();
    }
    return result;
}

std::unique_ptr<FormatRegistry> createDefaultFormatRegistry()
{
    auto registry = std::make_unique<FormatRegistry>();
    registry->addAdapter(std::make_unique<PdfAdapter>());
    registry->addAdapter(std::make_unique<TextAdapter>());
    registry->addAdapter(std::make_unique<ImageAdapter>());
    registry->addAdapter(std::make_unique<DocxAdapter>());
    registry->addAdapter(std::make_unique<XlsxAdapter>());
    registry->addAdapter(std::make_unique<PptxAdapter>());
    registry->addAdapter(std::make_unique<OdfAdapter>());
    registry->addAdapter(std::make_unique<EpubAdapter>());
    return registry;
}

} // namespace averunie
