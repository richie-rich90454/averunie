#pragma once

#include <QImage>
#include <QString>

#include <functional>
#include <memory>
#include <stop_token>

#include "batch/operations/BatchOperationCatalog.h"
#include "batch/queue/BatchQueue.h"
#include "batch/scheduling/BatchScheduler.h"
#include "core/errors/Result.h"
#include "pdf/compression/CompressionSettings.h"
#include "processing/ocr/OcrTypes.h"

namespace averunie {

/// One page prepared for an OCR-based batch operation.
struct BatchPageContent
{
    QImage image;
    OcrPageResult ocr;
};

/// The per-page engine behind OCR operations.
///
/// The default implementation renders PDF pages with Qt PDF and recognizes
/// them with OcrEngine. Tests and embedders can supply their own so that
/// cancellation and progress can be exercised without a real OCR backend.
class BatchPageEngine
{
public:
    virtual ~BatchPageEngine() = default;

    [[nodiscard]] virtual Result<int> pageCount(const QString &inputPath) = 0;
    [[nodiscard]] virtual Result<BatchPageContent> processPage(
        const QString &inputPath, int pageIndex, const OcrOptions &options,
        std::stop_token token) = 0;
};

/// Builds the BatchScheduler::Processor for a catalog operation.
///
/// The processor owns its temporary file: content is written there first,
/// validated, and only then renamed onto the final, collision-free output name.
/// The temporary path is declared through BatchItem::partialOutputs so the
/// scheduler removes it when the item finally fails or is cancelled.
class BatchOperationProcessor
{
public:
    /// Runs one OCR operation in the isolated processing worker.
    ///
    /// Returning a value means the worker wrote a complete output at
    /// `outputPath`. Returning an error makes the processor remove any partial
    /// output and fall back to the in-process engine.
    using WorkerOcr = std::function<Result<QString>(
        const QString &operationId, const QString &inputPath, const QString &outputPath,
        int dpi, const QString &language, BatchScheduler::ProgressCallback progress,
        std::stop_token token)>;

    struct Options
    {
        OcrOptions ocr;
        CompressionPreset compression = CompressionPreset::Lossless;
        /// Resolution used to render PDF pages. Clamped to 72-600.
        int renderDpi = 200;
        /// Null selects the real PDF + OCR engine.
        std::shared_ptr<BatchPageEngine> pageEngine;
        /// When set, OCR text and searchable-PDF items try the worker first.
        WorkerOcr workerOcr;
    };

    [[nodiscard]] static BatchScheduler::Processor create(const QString &operationId,
                                                          const QString &outputDirectory,
                                                          const Options &options);
    /// Overload with the default options; GCC rejects a braced default for a
    /// nested type inside its own enclosing class.
    [[nodiscard]] static BatchScheduler::Processor create(const QString &operationId,
                                                          const QString &outputDirectory);

    /// Collision-free output path for an input. It never equals the input path,
    /// even when the input already uses the operation's extension.
    [[nodiscard]] static QString outputPathFor(const BatchOperation &operation,
                                              const QString &inputPath,
                                              const QString &outputDirectory);
};

} // namespace averunie
