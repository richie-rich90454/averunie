#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

#include "core/errors/Result.h"
#include "OcrTypes.h"

namespace averunie {

/// One interchangeable OCR backend.
class OcrProvider
{
public:
    virtual ~OcrProvider() = default;

    [[nodiscard]] virtual QString name() const = 0;
    [[nodiscard]] virtual bool isAvailable() const = 0;
    virtual Result<OcrPageResult> recognize(const QImage &image, const OcrOptions &options) = 0;
};

/// Owns the compiled-in providers and routes a request to the right one.
class OcrEngine
{
public:
    OcrEngine();
    ~OcrEngine();

    OcrEngine(const OcrEngine &) = delete;
    OcrEngine &operator=(const OcrEngine &) = delete;

    [[nodiscard]] bool isAvailable(OcrEngineKind kind = OcrEngineKind::Automatic) const;
    [[nodiscard]] QStringList availableProviderNames() const;
    /// Empty while at least one provider works.
    [[nodiscard]] QString unavailableReason() const;

    Result<OcrPageResult> recognize(const QImage &image, const OcrOptions &options);

private:
    [[nodiscard]] OcrProvider *selectProvider(OcrEngineKind kind) const;

    std::vector<std::unique_ptr<OcrProvider>> m_providers;
};

} // namespace averunie
