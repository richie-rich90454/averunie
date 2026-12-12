#include "BatchOperationProcessor.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QPainter>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#if defined(AVERUNIE_HAVE_QT_PDF)
#include <QPdfDocument>
#endif

#include "formats/DocumentAdapter.h"
#include "pdf/compression/PdfCompressor.h"
#include "pdf/operations/PdfOperations.h"
#include "pdf/validation/PdfValidator.h"
#include "processing/export/DocumentExporter.h"
#include "processing/ocr/OcrEngine.h"
#include "processing/ocr/SearchablePdfWriter.h"

namespace averunie {
namespace {

using ProgressCallback = BatchScheduler::ProgressCallback;

constexpr int kMinimumRenderDpi = 72;
constexpr int kMaximumRenderDpi = 600;
/// The searchable PDF writer rejects pages beyond this, so rendering is bounded
/// to it as well.
constexpr int kMaximumRenderDimension = 10000;

int boundedRenderDpi(int dpi)
{
    return std::clamp(dpi, kMinimumRenderDpi, kMaximumRenderDpi);
}

/// PDF pages are rendered with a transparent background, and a grayscale
/// conversion makes transparent pixels black. Composite onto white so text
/// stays dark on light before OCR and before it is embedded in the PDF.
QImage flattenOntoWhite(const QImage &source)
{
    if (source.isNull() || !source.hasAlphaChannel()) {
        return source;
    }
    QImage flattened(source.size(), QImage::Format_RGB32);
    flattened.fill(Qt::white);
    QPainter painter(&flattened);
    painter.drawImage(0, 0, source);
    painter.end();
    return flattened;
}

QString normalizePath(const QString &path)
{
    const QString absolute = QFileInfo(path).absoluteFilePath();
#ifdef Q_OS_WIN
    return absolute.toLower();
#else
    return absolute;
#endif
}

bool samePath(const QString &left, const QString &right)
{
    return normalizePath(left) == normalizePath(right);
}

std::unexpected<Error> cancelled()
{
    return fail(ErrorCode::General, QStringLiteral("Cancelled"));
}

QString uniqueOutputPath(const BatchOperation &operation, const QString &inputPath,
                         const QString &outputDirectory)
{
    const QFileInfo input(inputPath);
    QString base = input.completeBaseName();
    if (base.isEmpty()) {
        base = QStringLiteral("output");
    }
    const QString extension = operation.outputExtension;
    const QString directory =
        outputDirectory.isEmpty() ? input.absolutePath() : outputDirectory;

    for (int index = 0;; ++index) {
        const QString name = index == 0
            ? QStringLiteral("%1.%2").arg(base, extension)
            : QStringLiteral("%1 (%2).%3").arg(base).arg(index).arg(extension);
        const QString candidate = QDir(directory).filePath(name);
        if (samePath(candidate, inputPath)) {
            continue;
        }
        if (!QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
}

QString temporaryPathFor(const QString &outputPath)
{
    return outputPath + QStringLiteral(".part-")
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

/// Owns one temporary output and declares it to the scheduler.
///
/// The scheduler passes a const reference to the mutable BatchItem copy it
/// reads partialOutputs from after the processor returns, so the cast is safe
/// and is the only way to honor that contract with the current signature.
class PartialFile
{
public:
    PartialFile(BatchItem &item, QString path)
        : m_path(std::move(path))
    {
        item.partialOutputs.append(m_path);
    }

    ~PartialFile()
    {
        if (!m_committed && QFileInfo::exists(m_path)) {
            QFile::remove(m_path);
        }
    }

    PartialFile(const PartialFile &) = delete;
    PartialFile &operator=(const PartialFile &) = delete;

    [[nodiscard]] const QString &path() const { return m_path; }
    void commit() { m_committed = true; }

private:
    QString m_path;
    bool m_committed = false;
};

Result<QString> commitOutput(PartialFile &partial, const QString &outputPath)
{
    if (!QFileInfo::exists(partial.path())) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The output file was not created"), outputPath);
    }
    if (QFileInfo::exists(outputPath)) {
        return fail(QStringLiteral("The output name was taken while processing"),
                    outputPath);
    }
    if (!QFile::rename(partial.path(), outputPath)) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("Could not move the output into place"), outputPath);
    }
    partial.commit();
    return outputPath;
}

Status writeTextFile(const QString &path, const QString &text)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("Could not create the output file"),
                    file.errorString());
    }
    const QByteArray bytes = text.toUtf8();
    if (file.write(bytes) != bytes.size()) {
        return fail(QStringLiteral("Could not write the output file"), file.errorString());
    }
    return {};
}

Result<QString> validateOutput(const QString &path, const QString &extension,
                               int expectedPageCount = -1)
{
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The output file was not created"),
                    path);
    }
    if (info.size() <= 0) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The output file is empty"),
                    path);
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::PermissionDenied, QStringLiteral("Could not read back the output"),
                    file.errorString());
    }
    const QByteArray data = file.readAll();
    const QString lowerExtension = extension.toLower();

    if (lowerExtension == QStringLiteral("pdf")) {
        if (!data.startsWith("%PDF-")) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The output is not a PDF"), path);
        }
        PdfValidationExpectations expectations;
        expectations.pageCount = expectedPageCount;
        const PdfValidationResult validation = PdfValidator::validate(path, expectations);
        if (!validation.valid()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The output PDF failed validation"),
                        validation.summary());
        }
    } else if (lowerExtension == QStringLiteral("json")) {
        QJsonParseError error;
        const QJsonDocument json = QJsonDocument::fromJson(data, &error);
        if (error.error != QJsonParseError::NoError || !json.isObject()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The JSON output is malformed"), error.errorString());
        }
    } else if (lowerExtension == QStringLiteral("html")) {
        if (!data.contains("</html>")) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The HTML output is incomplete"), path);
        }
    } else if (QString::fromUtf8(data).trimmed().isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The output contains no readable text"), path);
    }

    return path;
}

/// Tries the configured worker for an OCR operation.
///
/// Returns the final result when the worker path decides the outcome (success,
/// cancellation, or an output that cannot be committed). Returns std::nullopt
/// when the caller should fall back to the in-process engine; `failure` then
/// explains why, for the fallback's status message.
std::optional<Result<QString>> tryWorkerOcr(
    const BatchOperation &operation, BatchItem &item, const QString &outputPath,
    const BatchOperationProcessor::Options &options, ProgressCallback progress,
    std::stop_token token, QString *failure)
{
    failure->clear();
    if (!options.workerOcr) {
        return std::nullopt;
    }

    std::optional<Result<QString>> outcome;
    {
        PartialFile partial(item, temporaryPathFor(outputPath));
        const Result<QString> workerResult = options.workerOcr(
            operation.id, item.inputPath, partial.path(), boundedRenderDpi(options.renderDpi),
            options.ocr.language, progress, token);

        if (token.stop_requested()) {
            outcome = cancelled();
        } else if (workerResult) {
            Result<QString> validated =
                validateOutput(partial.path(), operation.outputExtension);
            if (validated) {
                outcome = commitOutput(partial, outputPath);
            } else {
                *failure = validated.error().toString();
            }
        } else {
            *failure = workerResult.error().toString();
        }
        // The partial output is gone either way; do not leave it declared.
        item.partialOutputs.removeAll(partial.path());
        if (outcome && outcome->has_value()) {
            progress(100);
        }
    }
    return outcome;
}

Result<Document> loadDocument(const QString &path)
{
    const std::unique_ptr<FormatRegistry> registry = createDefaultFormatRegistry();
    if (!registry) {
        return fail(QStringLiteral("The format registry could not be created"));
    }
    LoadOptions options;
    options.extractText = true;
    return registry->load(path, options);
}

Status checkInput(const BatchOperation &operation, const QString &inputPath)
{
    const QFileInfo info(inputPath);
    if (!info.exists() || !info.isFile()) {
        return fail(ErrorCode::FileNotFound,
                    QStringLiteral("The input file was not found"), inputPath);
    }
    if (operation.inputKind == BatchInputKind::Pdf) {
        const FormatInfo detected = FormatDetector::detect(inputPath);
        if (detected.format != DocumentFormat::Pdf) {
            return fail(ErrorCode::UnsupportedFormat,
                        QStringLiteral("The operation needs a PDF input"),
                        QStringLiteral("%1 was detected as %2.")
                            .arg(info.fileName(), detected.displayName));
        }
    }
    return {};
}

std::optional<ExportFormat> exportFormatFor(const QString &operationId)
{
    if (operationId == QStringLiteral("extract-text")) {
        return ExportFormat::PlainText;
    }
    if (operationId == QStringLiteral("export-html")) {
        return ExportFormat::AccessibleHtml;
    }
    if (operationId == QStringLiteral("export-markdown")) {
        return ExportFormat::Markdown;
    }
    if (operationId == QStringLiteral("export-json")) {
        return ExportFormat::Json;
    }
    if (operationId == QStringLiteral("accessibility-report")) {
        return ExportFormat::AccessibilityReport;
    }
    return std::nullopt;
}

/// Renders PDF pages with Qt PDF (or loads an image input) and recognizes them
/// with OcrEngine.
class DefaultPageEngine final : public BatchPageEngine
{
public:
    explicit DefaultPageEngine(int renderDpi = 200)
        : m_renderDpi(boundedRenderDpi(renderDpi))
    {
    }

    Result<int> pageCount(const QString &inputPath) override
    {
        if (FormatDetector::detect(inputPath).format == DocumentFormat::Pdf) {
#if defined(AVERUNIE_HAVE_QT_PDF)
            QPdfDocument document;
            if (document.load(inputPath) != QPdfDocument::Error::None) {
                return fail(ErrorCode::InvalidDocument,
                            QStringLiteral("Could not open the PDF"), inputPath);
            }
            return document.pageCount();
#else
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("PDF rendering is not available in this build"),
                        QStringLiteral("This build was compiled without Qt PDF."));
#endif
        }

        QImageReader reader(inputPath);
        if (!reader.canRead()) {
            return fail(ErrorCode::UnsupportedFormat,
                        QStringLiteral("The input is neither an image nor a PDF"),
                        inputPath);
        }
        return 1;
    }

    Result<BatchPageContent> processPage(const QString &inputPath, int pageIndex,
                                         const OcrOptions &options,
                                         std::stop_token token) override
    {
        if (token.stop_requested()) {
            return cancelled();
        }

        QImage image;
        if (FormatDetector::detect(inputPath).format == DocumentFormat::Pdf) {
#if defined(AVERUNIE_HAVE_QT_PDF)
            QPdfDocument document;
            if (document.load(inputPath) != QPdfDocument::Error::None) {
                return fail(ErrorCode::InvalidDocument,
                            QStringLiteral("Could not open the PDF"), inputPath);
            }
            if (pageIndex < 0 || pageIndex >= document.pageCount()) {
                return fail(QStringLiteral("The page does not exist"),
                            QString::number(pageIndex + 1));
            }

            const QSizeF points = document.pagePointSize(pageIndex);
            const double scale = static_cast<double>(m_renderDpi) / 72.0;
            int width = std::max(1, static_cast<int>(std::lround(points.width() * scale)));
            int height = std::max(1, static_cast<int>(std::lround(points.height() * scale)));
            const int longest = std::max(width, height);
            if (longest > kMaximumRenderDimension) {
                const double shrink = static_cast<double>(kMaximumRenderDimension) / longest;
                width = std::max(1, static_cast<int>(std::lround(width * shrink)));
                height = std::max(1, static_cast<int>(std::lround(height * shrink)));
            }
            image = document.render(pageIndex, QSize(width, height));
#else
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("PDF rendering is not available in this build"),
                        QStringLiteral("This build was compiled without Qt PDF."));
#endif
        } else {
            if (pageIndex != 0) {
                return fail(QStringLiteral("The page does not exist"),
                            QString::number(pageIndex + 1));
            }
            QImageReader reader(inputPath);
            reader.setAutoTransform(true);
            image = reader.read();
            if (image.isNull()) {
                return fail(ErrorCode::InvalidDocument,
                            QStringLiteral("Could not read the image input"),
                            reader.errorString());
            }
        }

        if (image.isNull()) {
            return fail(QStringLiteral("Could not render the PDF page"),
                        QString::number(pageIndex + 1));
        }
        image = flattenOntoWhite(image);
        if (token.stop_requested()) {
            return cancelled();
        }

        Result<OcrPageResult> recognized = m_engine.recognize(image, options);
        if (!recognized) {
            return std::unexpected(recognized.error());
        }
        BatchPageContent content;
        content.image = std::move(image);
        content.ocr = std::move(*recognized);
        return content;
    }

private:
    int m_renderDpi;
    OcrEngine m_engine;
};

Result<QString> runExport(const BatchOperation &operation, BatchItem &item,
                          const QString &outputDirectory, ProgressCallback progress,
                          std::stop_token token)
{
    const std::optional<ExportFormat> format = exportFormatFor(operation.id);
    if (!format) {
        return fail(ErrorCode::UnsupportedFormat,
                    QStringLiteral("Unsupported batch operation"), operation.id);
    }

    const QString outputPath = uniqueOutputPath(operation, item.inputPath, outputDirectory);
    if (!QDir().mkpath(QFileInfo(outputPath).absolutePath())) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("Could not create the output folder"),
                    QFileInfo(outputPath).absolutePath());
    }
    if (token.stop_requested()) {
        return cancelled();
    }
    progress(5);

    Result<Document> document = loadDocument(item.inputPath);
    if (!document) {
        return std::unexpected(document.error());
    }
    progress(35);
    if (token.stop_requested()) {
        return cancelled();
    }

    PartialFile partial(item, temporaryPathFor(outputPath));
    DocumentExporter exporter;
    const ExportResult exported = exporter.exportDocument(*document, *format, partial.path());
    if (!exported.succeeded()) {
        QStringList problems = exported.validation.failures;
        problems += exported.warnings;
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The export did not produce a valid file"),
                    problems.join(QStringLiteral(" ")));
    }
    progress(90);

    Result<QString> validated = validateOutput(partial.path(), operation.outputExtension);
    if (!validated) {
        return std::unexpected(validated.error());
    }
    Result<QString> committed = commitOutput(partial, outputPath);
    if (!committed) {
        return std::unexpected(committed.error());
    }
    progress(100);
    return outputPath;
}

Result<QString> runCompress(const BatchOperation &operation, BatchItem &item,
                            const QString &outputDirectory,
                            const BatchOperationProcessor::Options &options,
                            ProgressCallback progress, std::stop_token token)
{
    const QString outputPath = uniqueOutputPath(operation, item.inputPath, outputDirectory);
    if (!QDir().mkpath(QFileInfo(outputPath).absolutePath())) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("Could not create the output folder"),
                    QFileInfo(outputPath).absolutePath());
    }
    if (token.stop_requested()) {
        return cancelled();
    }

    PartialFile partial(item, temporaryPathFor(outputPath));
    CompressionRequest request;
    request.inputPath = item.inputPath;
    request.outputPath = partial.path();
    request.settings = CompressionSettings::forPreset(options.compression);
    if (request.settings.backend() == CompressionBackend::Ghostscript) {
        request.ghostscriptExecutable = PdfCompressor::findGhostscript();
        if (request.ghostscriptExecutable.isEmpty()) {
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("Ghostscript is required for this compression preset"),
                        QStringLiteral("Install Ghostscript or choose a qpdf-only preset."));
        }
    }
    if (const Status valid = request.validate(); !valid) {
        return std::unexpected(valid.error());
    }

    progress(10);
    PdfCompressor compressor;
    Result<CompressionReport> report = compressor.compress(request);
    if (!report) {
        return std::unexpected(report.error());
    }
    progress(90);
    if (token.stop_requested()) {
        return cancelled();
    }
    if (!report->succeeded()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The compressed PDF failed validation"),
                    report->validation.summary());
    }

    Result<QString> validated = validateOutput(partial.path(), operation.outputExtension);
    if (!validated) {
        return std::unexpected(validated.error());
    }
    Result<QString> committed = commitOutput(partial, outputPath);
    if (!committed) {
        return std::unexpected(committed.error());
    }
    progress(100);
    return outputPath;
}

Result<QString> runOcrToText(const BatchOperation &operation, BatchItem &item,
                             const QString &outputDirectory,
                             const BatchOperationProcessor::Options &options,
                             std::shared_ptr<BatchPageEngine> engine,
                             ProgressCallback progress, std::stop_token token)
{
    const QString outputPath = uniqueOutputPath(operation, item.inputPath, outputDirectory);
    if (!QDir().mkpath(QFileInfo(outputPath).absolutePath())) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("Could not create the output folder"),
                    QFileInfo(outputPath).absolutePath());
    }

    QString workerFailure;
    if (std::optional<Result<QString>> workerOutcome = tryWorkerOcr(
            operation, item, outputPath, options, progress, token, &workerFailure)) {
        return *workerOutcome;
    }
    if (!workerFailure.isEmpty()) {
        qWarning() << "Batch OCR worker failed; using the in-process engine:"
                   << workerFailure;
    }

    if (!engine) {
        engine = std::make_shared<DefaultPageEngine>(options.renderDpi);
    }

    Result<int> count = engine->pageCount(item.inputPath);
    if (!count) {
        return std::unexpected(count.error());
    }
    if (*count <= 0) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The input has no pages"), item.inputPath);
    }

    PartialFile partial(item, temporaryPathFor(outputPath));
    QString text;
    for (int page = 0; page < *count; ++page) {
        if (token.stop_requested()) {
            return cancelled();
        }
        Result<BatchPageContent> content =
            engine->processPage(item.inputPath, page, options.ocr, token);
        if (!content) {
            return std::unexpected(content.error());
        }
        if (!content->ocr.text.isEmpty()) {
            text += content->ocr.text;
            if (!text.endsWith(QLatin1Char('\n'))) {
                text += QLatin1Char('\n');
            }
        }
        progress(std::min(99, (page + 1) * 100 / *count));
    }
    if (token.stop_requested()) {
        return cancelled();
    }

    if (const Status written = writeTextFile(partial.path(), text); !written) {
        return std::unexpected(written.error());
    }
    Result<QString> validated = validateOutput(partial.path(), operation.outputExtension);
    if (!validated) {
        return std::unexpected(validated.error());
    }
    Result<QString> committed = commitOutput(partial, outputPath);
    if (!committed) {
        return std::unexpected(committed.error());
    }
    progress(100);
    return outputPath;
}

Result<QString> runSearchablePdf(const BatchOperation &operation, BatchItem &item,
                                 const QString &outputDirectory,
                                 const BatchOperationProcessor::Options &options,
                                 std::shared_ptr<BatchPageEngine> engine,
                                 ProgressCallback progress, std::stop_token token)
{
    const QString outputPath = uniqueOutputPath(operation, item.inputPath, outputDirectory);
    if (!QDir().mkpath(QFileInfo(outputPath).absolutePath())) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("Could not create the output folder"),
                    QFileInfo(outputPath).absolutePath());
    }

    QString workerFailure;
    if (std::optional<Result<QString>> workerOutcome = tryWorkerOcr(
            operation, item, outputPath, options, progress, token, &workerFailure)) {
        return *workerOutcome;
    }
    if (!workerFailure.isEmpty()) {
        qWarning() << "Batch OCR worker failed; using the in-process engine:"
                   << workerFailure;
    }

    if (!engine) {
        engine = std::make_shared<DefaultPageEngine>(options.renderDpi);
    }

    Result<int> count = engine->pageCount(item.inputPath);
    if (!count) {
        return std::unexpected(count.error());
    }
    if (*count <= 0) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The input has no pages"), item.inputPath);
    }

    PartialFile partial(item, temporaryPathFor(outputPath));
    QVector<SearchablePdfWriter::PageInput> pages;
    pages.reserve(*count);
    for (int page = 0; page < *count; ++page) {
        if (token.stop_requested()) {
            return cancelled();
        }
        Result<BatchPageContent> content =
            engine->processPage(item.inputPath, page, options.ocr, token);
        if (!content) {
            return std::unexpected(content.error());
        }
        if (content->image.isNull()) {
            return fail(QStringLiteral("A rendered page had no image"),
                        QString::number(page + 1));
        }
        pages.append(SearchablePdfWriter::PageInput{content->image, content->ocr});
        progress(std::min(80, 80 * (page + 1) / *count));
    }
    if (token.stop_requested()) {
        return cancelled();
    }

    SearchablePdfWriter::Options writerOptions;
    writerOptions.title = QFileInfo(item.inputPath).completeBaseName();
    Result<SearchablePdfResult> written =
        SearchablePdfWriter::write(partial.path(), pages, writerOptions);
    if (!written) {
        return std::unexpected(written.error());
    }
    progress(90);

    if (written->validation.performed) {
        if (!written->validation.opened) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The searchable PDF could not be reopened"),
                        partial.path());
        }
        if (!written->validation.pageCountMatches) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The searchable PDF has the wrong page count"),
                        QStringLiteral("Expected %1 page(s), found %2.")
                            .arg(*count)
                            .arg(written->validation.actualPageCount));
        }
        if (!written->validation.textExtractionMatches) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The searchable PDF text layer cannot be extracted"),
                        written->validation.missingSamples.join(QStringLiteral(", ")));
        }
    }

    Result<QString> validated =
        validateOutput(partial.path(), operation.outputExtension, *count);
    if (!validated) {
        return std::unexpected(validated.error());
    }
    Result<QString> committed = commitOutput(partial, outputPath);
    if (!committed) {
        return std::unexpected(committed.error());
    }
    progress(100);
    return outputPath;
}

Result<QString> runOperation(const BatchOperation &operation, BatchItem &item,
                             const QString &outputDirectory,
                             const BatchOperationProcessor::Options &options,
                             std::shared_ptr<BatchPageEngine> engine,
                             ProgressCallback progress, std::stop_token token)
{
    if (const Status input = checkInput(operation, item.inputPath); !input) {
        return std::unexpected(input.error());
    }

    // A supplied page engine (or a worker that does the OCR itself) replaces
    // the OCR and rendering availability checks; qpdf-backed steps still need
    // the real qpdf.
    if (options.pageEngine == nullptr && !options.workerOcr) {
        QString reason;
        if (!BatchOperationCatalog::isAvailable(operation, &reason)) {
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("\"%1\" is not available in this build")
                            .arg(operation.displayName),
                        reason);
        }
    } else if (operation.requiresQpdf && !PdfOperations::isAvailable()) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("\"%1\" needs qpdf, which is not available")
                        .arg(operation.displayName),
                    PdfOperations::unavailableReason());
    }

    if (exportFormatFor(operation.id)) {
        return runExport(operation, item, outputDirectory, progress, token);
    }
    if (operation.id == QStringLiteral("compress-pdf")) {
        return runCompress(operation, item, outputDirectory, options, progress, token);
    }
    if (operation.id == QStringLiteral("ocr-to-text")) {
        return runOcrToText(operation, item, outputDirectory, options, std::move(engine),
                            progress, token);
    }
    if (operation.id == QStringLiteral("searchable-pdf")) {
        return runSearchablePdf(operation, item, outputDirectory, options, std::move(engine),
                                progress, token);
    }
    return fail(ErrorCode::UnsupportedFormat,
                QStringLiteral("Unsupported batch operation"), operation.id);
}

} // namespace

BatchScheduler::Processor BatchOperationProcessor::create(const QString &operationId,
                                                          const QString &outputDirectory,
                                                          const Options &options)
{
    const std::optional<BatchOperation> found = BatchOperationCatalog::find(operationId);
    if (!found) {
        return [operationId](BatchItem &, BatchScheduler::ProgressCallback,
                             std::stop_token) -> Result<QString> {
            return fail(ErrorCode::UnsupportedFormat,
                        QStringLiteral("Unknown batch operation"), operationId);
        };
    }

    const BatchOperation operation = *found;
    const std::shared_ptr<BatchPageEngine> engine = options.pageEngine;
    return [operation, outputDirectory, options, engine](
               BatchItem &item, BatchScheduler::ProgressCallback progress,
               std::stop_token token) -> Result<QString> {
        return runOperation(operation, item, outputDirectory, options, engine, progress,
                            token);
    };
}

QString BatchOperationProcessor::outputPathFor(const BatchOperation &operation,
                                               const QString &inputPath,
                                               const QString &outputDirectory)
{
    return uniqueOutputPath(operation, inputPath, outputDirectory);
}

BatchScheduler::Processor BatchOperationProcessor::create(const QString &operationId,
                                                          const QString &outputDirectory)
{
    return create(operationId, outputDirectory, Options{});
}

} // namespace averunie
