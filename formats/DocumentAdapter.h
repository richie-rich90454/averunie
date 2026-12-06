#pragma once

#include <QString>
#include <QStringList>

#include <memory>

#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"
#include "document/detection/FormatDetector.h"

namespace averunie {

struct LoadOptions
{
    QString password;
    bool extractText = true;
    int maximumPages = 0; ///< 0 means no limit.
};

/// Advertises what an adapter can actually do with a format. Adapters must not
/// overstate their capabilities.
struct AdapterCapabilities
{
    bool canReadStructure = false;
    bool canExtractText = false;
    bool canExtractImages = false;
    bool canWriteBack = false;
    bool canInspectAccessibility = false;
    bool canRender = false;
    QStringList notes;
};

/// A format adapter converts a source file into the canonical document model.
///
/// Adapters never modify their input. Format-specific capabilities are exposed
/// through `capabilities()` instead of being forced into a lowest common
/// denominator.
class DocumentAdapter
{
public:
    virtual ~DocumentAdapter() = default;

    [[nodiscard]] virtual QString id() const = 0;
    [[nodiscard]] virtual QString displayName() const = 0;
    [[nodiscard]] virtual bool supports(DocumentFormat format) const = 0;
    [[nodiscard]] virtual AdapterCapabilities capabilities() const = 0;
    [[nodiscard]] virtual Result<Document> load(const QString &path, const LoadOptions &options) const = 0;
};

/// Owns the available adapters and dispatches by detected format.
class FormatRegistry
{
public:
    FormatRegistry();
    ~FormatRegistry();

    FormatRegistry(const FormatRegistry &) = delete;
    FormatRegistry &operator=(const FormatRegistry &) = delete;

    void addAdapter(std::unique_ptr<DocumentAdapter> adapter);

    [[nodiscard]] const DocumentAdapter *adapterFor(DocumentFormat format) const;
    [[nodiscard]] const DocumentAdapter *adapterForFile(const QString &path) const;
    [[nodiscard]] Result<Document> load(const QString &path, const LoadOptions &options = {}) const;
    [[nodiscard]] QStringList supportedFormatIds() const;

private:
    std::vector<std::unique_ptr<DocumentAdapter>> m_adapters;
};

/// Creates the registry populated with the adapters compiled into this build.
[[nodiscard]] std::unique_ptr<FormatRegistry> createDefaultFormatRegistry();

} // namespace averunie
