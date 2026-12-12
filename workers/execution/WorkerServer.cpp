#include "WorkerServer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonValue>
#include <QPainter>
#include <QScopeGuard>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <memory>
#include <thread>
#include <utility>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

// The shared document engines are only linked into the worker when its CMake
// target provides them. Without this definition the operations below report a
// structured "unavailable" error instead of pretending to run.
#if defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
#if defined(AVERUNIE_HAVE_QT_PDF)
#include <QPdfDocument>
#endif

#include "batch/operations/BatchOperationCatalog.h"
#include "batch/operations/BatchOperationProcessor.h"
#include "batch/queue/BatchQueue.h"
#include "formats/DocumentAdapter.h"
#include "pdf/compression/PdfCompressor.h"
#include "processing/accessibility/AccessibilityEngine.h"
#include "processing/export/DocumentExporter.h"
#include "processing/ocr/LanguagePacks.h"
#include "processing/ocr/OcrEngine.h"
#include "processing/ocr/SearchablePdfWriter.h"
#endif

namespace averunie {
namespace {

Result<QJsonObject> operationUnavailable(const Request &request, const QString &reason)
{
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("The '%1' operation is unavailable in this worker build")
                    .arg(request.operation),
                reason);
}

QString missingEnginesReason()
{
    return QStringLiteral(
        "This worker was built without the shared document engines. Link "
        "averunie_processing, averunie_formats and averunie_pdf into the worker and "
        "define AVERUNIE_WORKER_DOCUMENT_OPERATIONS to enable this operation.");
}

#if defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
QString confidenceLevelName(ConfidenceLevel level)
{
    switch (level) {
    case ConfidenceLevel::Certain:
        return QStringLiteral("certain");
    case ConfidenceLevel::Probable:
        return QStringLiteral("probable");
    case ConfidenceLevel::Uncertain:
        return QStringLiteral("uncertain");
    case ConfidenceLevel::HumanReviewed:
        return QStringLiteral("humanReviewed");
    }
    return QStringLiteral("certain");
}

Result<Document> loadDocument(const Request &request,
                              const WorkerServer::ProgressCallback &progress)
{
    if (request.inputPath.trimmed().isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The request has no input document"),
                    QStringLiteral("Set inputPath to a document the format registry can read."));
    }
    const QFileInfo info(request.inputPath);
    if (!info.exists() || !info.isFile()) {
        return fail(ErrorCode::FileNotFound,
                    QStringLiteral("The input document does not exist"),
                    info.absoluteFilePath());
    }

    progress(10);
    static const std::unique_ptr<FormatRegistry> registry = createDefaultFormatRegistry();
    Result<Document> document = registry->load(info.absoluteFilePath(), LoadOptions{});
    if (document) {
        progress(60);
    }
    return document;
}
#endif // AVERUNIE_WORKER_DOCUMENT_OPERATIONS

Result<QJsonObject> textExportOperation(const Request &request,
                                        WorkerServer::ProgressCallback progress)
{
#if !defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
    Q_UNUSED(progress);
    return operationUnavailable(request, missingEnginesReason());
#else
    if (request.outputPath.trimmed().isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The request has no output path"),
                    QStringLiteral("Set outputPath to where the plain-text export should be written."));
    }

    const Result<Document> document = loadDocument(request, progress);
    if (!document) {
        return std::unexpected(document.error());
    }

    const DocumentExporter exporter;
    const ExportResult exported =
        exporter.exportDocument(*document, ExportFormat::PlainText, request.outputPath);
    progress(100);

    QJsonArray unsupported;
    for (const UnsupportedFeature &feature : exported.unsupported) {
        unsupported.append(QJsonObject{
            {QStringLiteral("feature"), feature.feature},
            {QStringLiteral("reason"), feature.reason},
            {QStringLiteral("occurrences"), feature.occurrences},
        });
    }

    QJsonObject result;
    result.insert(QStringLiteral("outputPath"), exported.outputPath);
    result.insert(QStringLiteral("written"), exported.written);
    result.insert(QStringLiteral("byteCount"), static_cast<double>(exported.byteCount));
    result.insert(QStringLiteral("succeeded"), exported.succeeded());
    result.insert(QStringLiteral("pages"), exported.preserved.pages);
    result.insert(QStringLiteral("blocks"), exported.preserved.blocks);
    result.insert(QStringLiteral("warnings"), QJsonArray::fromStringList(exported.warnings));
    result.insert(QStringLiteral("unsupported"), unsupported);
    result.insert(QStringLiteral("validationPassed"), exported.validation.passed);
    result.insert(QStringLiteral("validationChecks"),
                  QJsonArray::fromStringList(exported.validation.checks));
    result.insert(QStringLiteral("validationFailures"),
                  QJsonArray::fromStringList(exported.validation.failures));

    if (!exported.succeeded()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The plain-text export did not succeed"),
                    exported.validation.failures.join(QStringLiteral("; ")));
    }
    return result;
#endif
}

Result<QJsonObject> accessibilityCheckOperation(const Request &request,
                                                WorkerServer::ProgressCallback progress)
{
#if !defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
    Q_UNUSED(progress);
    return operationUnavailable(request, missingEnginesReason());
#else
    const Result<Document> document = loadDocument(request, progress);
    if (!document) {
        return std::unexpected(document.error());
    }
    progress(75);

    const AccessibilityEngine engine;
    const QVector<AccessibilityFinding> findings = engine.evaluate(*document);

    QJsonObject counts{
        {QStringLiteral("failed"), 0},
        {QStringLiteral("needsReview"), 0},
        {QStringLiteral("passed"), 0},
        {QStringLiteral("notApplicable"), 0},
        {QStringLiteral("notChecked"), 0},
    };
    QJsonArray array;
    for (const AccessibilityFinding &finding : findings) {
        switch (finding.status) {
        case FindingStatus::Failed:
            counts.insert(QStringLiteral("failed"),
                          counts.value(QStringLiteral("failed")).toInt() + 1);
            break;
        case FindingStatus::NeedsReview:
            counts.insert(QStringLiteral("needsReview"),
                          counts.value(QStringLiteral("needsReview")).toInt() + 1);
            break;
        case FindingStatus::Passed:
            counts.insert(QStringLiteral("passed"),
                          counts.value(QStringLiteral("passed")).toInt() + 1);
            break;
        case FindingStatus::NotApplicable:
            counts.insert(QStringLiteral("notApplicable"),
                          counts.value(QStringLiteral("notApplicable")).toInt() + 1);
            break;
        case FindingStatus::NotChecked:
            counts.insert(QStringLiteral("notChecked"),
                          counts.value(QStringLiteral("notChecked")).toInt() + 1);
            break;
        }

        QJsonObject object;
        object.insert(QStringLiteral("ruleId"), finding.ruleId);
        object.insert(QStringLiteral("title"), finding.title);
        object.insert(QStringLiteral("description"), finding.description);
        object.insert(QStringLiteral("severity"), findingSeverityName(finding.severity));
        object.insert(QStringLiteral("status"), findingStatusName(finding.status));
        object.insert(QStringLiteral("pageIndex"), finding.pageIndex);
        object.insert(QStringLiteral("blockId"),
                      QString::number(static_cast<qulonglong>(finding.blockId)));
        object.insert(QStringLiteral("evidence"), finding.evidence);
        object.insert(QStringLiteral("explanation"), finding.explanation);
        object.insert(QStringLiteral("remediation"), finding.remediation);
        object.insert(QStringLiteral("confidence"),
                      QJsonObject{
                          {QStringLiteral("value"), finding.confidence.value},
                          {QStringLiteral("level"),
                           confidenceLevelName(finding.confidence.level)},
                      });
        object.insert(QStringLiteral("reviewStatus"), finding.reviewStatus);
        array.append(object);
    }

    progress(100);
    QJsonObject result;
    result.insert(QStringLiteral("findings"), array);
    result.insert(QStringLiteral("counts"), counts);
    result.insert(QStringLiteral("rules"),
                  QJsonArray::fromStringList(AccessibilityEngine::ruleIds()));
    result.insert(QStringLiteral("certified"), false);
    result.insert(QStringLiteral("note"),
                  QStringLiteral("Automated checks are advisory and do not certify PDF/UA compliance."));
    return result;
#endif
}

#if defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
CompressionPreset presetFromName(const QString &name, bool *ok)
{
    const QString key = name.trimmed().toLower();
    *ok = true;
    if (key.isEmpty() || key == QStringLiteral("lossless")) {
        return CompressionPreset::Lossless;
    }
    if (key == QStringLiteral("balanced")) {
        return CompressionPreset::Balanced;
    }
    if (key == QStringLiteral("smallfile") || key == QStringLiteral("small")) {
        return CompressionPreset::SmallFile;
    }
    if (key == QStringLiteral("maximum") || key == QStringLiteral("max")) {
        return CompressionPreset::Maximum;
    }
    if (key == QStringLiteral("custom")) {
        return CompressionPreset::Custom;
    }
    *ok = false;
    return CompressionPreset::Lossless;
}
#endif // AVERUNIE_WORKER_DOCUMENT_OPERATIONS

Result<QJsonObject> pdfCompressOperation(const Request &request,
                                         WorkerServer::ProgressCallback progress)
{
#if !defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
    Q_UNUSED(progress);
    return operationUnavailable(request, missingEnginesReason());
#elif !defined(AVERUNIE_HAVE_QPDF)
    Q_UNUSED(progress);
    return operationUnavailable(
        request,
        QStringLiteral("This build was compiled without qpdf, so PDF compression cannot run."));
#else
    if (!PdfCompressor::isQpdfAvailable()) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("qpdf is not available"),
                    QStringLiteral("The worker was built without a usable qpdf library."));
    }
    if (request.inputPath.trimmed().isEmpty() || request.outputPath.trimmed().isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("PDF compression needs an input and an output path"));
    }

    bool presetOk = false;
    const CompressionPreset preset =
        presetFromName(request.parameters.value(QStringLiteral("preset")).toString(), &presetOk);
    if (!presetOk) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Unknown compression preset"),
                    request.parameters.value(QStringLiteral("preset")).toString());
    }

    CompressionSettings settings = CompressionSettings::forPreset(preset);
    if (request.parameters.contains(QStringLiteral("jpegQuality"))) {
        settings.jpegQuality = request.parameters.value(QStringLiteral("jpegQuality"))
                                   .toInt(settings.jpegQuality);
    }
    if (request.parameters.contains(QStringLiteral("optimizeImages"))) {
        settings.optimizeImages = request.parameters.value(QStringLiteral("optimizeImages"))
                                      .toBool(settings.optimizeImages);
    }
    if (request.parameters.contains(QStringLiteral("linearize"))) {
        settings.linearize =
            request.parameters.value(QStringLiteral("linearize")).toBool(settings.linearize);
    }

    CompressionRequest compression;
    compression.inputPath = request.inputPath;
    compression.outputPath = request.outputPath;
    compression.settings = settings;
    compression.ghostscriptExecutable =
        request.parameters.value(QStringLiteral("ghostscriptExecutable")).toString();
    if (compression.ghostscriptExecutable.isEmpty()
        && settings.backend() == CompressionBackend::Ghostscript) {
        compression.ghostscriptExecutable = PdfCompressor::findGhostscript();
    }
    if (const Status valid = compression.validate(); !valid) {
        return std::unexpected(valid.error());
    }

    progress(5);
    PdfCompressor compressor;
    const Result<CompressionReport> compressed = compressor.compress(compression);
    progress(100);
    if (!compressed) {
        return std::unexpected(compressed.error());
    }

    const CompressionReport &report = *compressed;
    QJsonObject validation;
    validation.insert(QStringLiteral("valid"), report.validation.valid());
    validation.insert(QStringLiteral("summary"), report.validation.summary());
    validation.insert(QStringLiteral("problems"),
                      QJsonArray::fromStringList(report.validation.problems));
    validation.insert(QStringLiteral("notes"),
                      QJsonArray::fromStringList(report.validation.notes));

    QJsonObject result;
    result.insert(QStringLiteral("inputPath"), report.inputPath);
    result.insert(QStringLiteral("outputPath"), report.outputPath);
    result.insert(QStringLiteral("originalSize"), static_cast<double>(report.originalSize));
    result.insert(QStringLiteral("newSize"), static_cast<double>(report.newSize));
    result.insert(QStringLiteral("deltaBytes"), static_cast<double>(report.deltaBytes));
    result.insert(QStringLiteral("percentChange"), report.percentChange);
    result.insert(QStringLiteral("lossy"), report.lossy);
    result.insert(QStringLiteral("settingsSummary"), report.settingsSummary);
    result.insert(QStringLiteral("message"), report.message);
    result.insert(QStringLiteral("succeeded"), report.succeeded());
    result.insert(QStringLiteral("validation"), validation);
    return result;
#endif
}

using CancelCheck = std::function<bool()>;

#if defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)

// OCR operations reuse the shared engines and never fabricate text: every page
// reports exactly what OcrEngine recognized, and an empty page stays empty.
//
// Manual verification (Windows, TESSDATA_PREFIX=.deps/tessdata):
//   1. Send "ocr-text" with input tests/corpus/pdf/multipage-text.pdf and an
//      output .txt path: the response lists one object per page with text,
//      wordCount, confidence and engine, and the text file exists.
//   2. Send "ocr-searchable-pdf" with the same input and a .pdf output: the
//      response has validation.pageCountMatches and
//      validation.textExtractionMatches true plus a warnings array.
//   3. Repeat with a CancelCheck that turns true after the first page: the
//      worker answers "Cancelled" and writes no output file.
//   4. Unset TESSDATA_PREFIX (or request a language with no traineddata): the
//      worker answers ExternalToolUnavailable instead of guessing text.

constexpr int kMinimumRenderDpi = 72;
constexpr int kMaximumRenderDpi = 600;
constexpr int kDefaultRenderDpi = 200;
/// SearchablePdfWriter rejects pages beyond this, so rendering is bounded too.
constexpr int kMaximumRenderDimension = 10000;

int boundedRenderDpi(int dpi)
{
    return std::clamp(dpi, kMinimumRenderDpi, kMaximumRenderDpi);
}

QString normalizedPath(const QString &path)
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
    return normalizedPath(left) == normalizedPath(right);
}

std::unexpected<Error> ocrCancelled()
{
    return fail(ErrorCode::General, QStringLiteral("Cancelled"),
                QStringLiteral("The OCR job was cancelled between pages."));
}

/// PDF pages render with a transparent background, and grayscale conversion
/// turns transparent pixels black. Composite onto white before OCR and before
/// embedding the page image in a searchable PDF.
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

/// Renders the pages of a PDF (with Qt PDF) or the single page of an image.
class OcrPageSource
{
public:
    Result<void> open(const QString &path)
    {
        m_path = path;
        const QFileInfo info(path);
        if (!info.exists() || !info.isFile()) {
            return fail(ErrorCode::FileNotFound,
                        QStringLiteral("The OCR input does not exist"), path);
        }
        m_isPdf = FormatDetector::detect(path).format == DocumentFormat::Pdf;
        if (!m_isPdf) {
            QImageReader reader(path);
            if (!reader.canRead()) {
                return fail(ErrorCode::UnsupportedFormat,
                            QStringLiteral("The input is neither an image nor a PDF"), path);
            }
            return {};
        }
#if defined(AVERUNIE_HAVE_QT_PDF)
        m_document = std::make_unique<QPdfDocument>();
        if (m_document->load(path) != QPdfDocument::Error::None) {
            return fail(ErrorCode::InvalidDocument, QStringLiteral("Could not open the PDF"),
                        path);
        }
        return {};
#else
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("PDF rendering is not available in this build"),
                    QStringLiteral("This build was compiled without Qt PDF."));
#endif
    }

    Result<int> pageCount() const
    {
        if (!m_isPdf) {
            return 1;
        }
#if defined(AVERUNIE_HAVE_QT_PDF)
        if (!m_document) {
            return fail(ErrorCode::InvalidDocument, QStringLiteral("The PDF is not open"));
        }
        return m_document->pageCount();
#else
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("PDF rendering is not available in this build"));
#endif
    }

    Result<QImage> render(int pageIndex, int dpi)
    {
        QImage image;
        if (m_isPdf) {
#if defined(AVERUNIE_HAVE_QT_PDF)
            if (!m_document || pageIndex < 0 || pageIndex >= m_document->pageCount()) {
                return fail(QStringLiteral("The page does not exist"),
                            QString::number(pageIndex + 1));
            }
            const QSizeF points = m_document->pagePointSize(pageIndex);
            const double scale = static_cast<double>(dpi) / 72.0;
            int width = std::max(1, static_cast<int>(std::lround(points.width() * scale)));
            int height = std::max(1, static_cast<int>(std::lround(points.height() * scale)));
            const int longest = std::max(width, height);
            if (longest > kMaximumRenderDimension) {
                const double shrink = static_cast<double>(kMaximumRenderDimension) / longest;
                width = std::max(1, static_cast<int>(std::lround(width * shrink)));
                height = std::max(1, static_cast<int>(std::lround(height * shrink)));
            }
            image = m_document->render(pageIndex, QSize(width, height));
#else
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("PDF rendering is not available in this build"));
#endif
        } else {
            if (pageIndex != 0) {
                return fail(QStringLiteral("The page does not exist"),
                            QString::number(pageIndex + 1));
            }
            QImageReader reader(m_path);
            reader.setAutoTransform(true);
            image = reader.read();
            if (image.isNull()) {
                return fail(ErrorCode::InvalidDocument,
                            QStringLiteral("Could not read the image input"),
                            reader.errorString());
            }
            const int longest = std::max(image.width(), image.height());
            if (longest > kMaximumRenderDimension) {
                image = image.scaled(kMaximumRenderDimension, kMaximumRenderDimension,
                                     Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
        }

        if (image.isNull()) {
            return fail(QStringLiteral("Could not render the page"),
                        QString::number(pageIndex + 1));
        }
        return flattenOntoWhite(image);
    }

private:
    QString m_path;
    bool m_isPdf = false;
#if defined(AVERUNIE_HAVE_QT_PDF)
    std::unique_ptr<QPdfDocument> m_document;
#endif
};

OcrOptions ocrOptionsFrom(const QJsonObject &parameters)
{
    OcrOptions options;
    const QString language = parameters.value(QStringLiteral("language")).toString().trimmed();
    if (!language.isEmpty()) {
        options.language = language;
    }
    const QString mode =
        parameters.value(QStringLiteral("mode")).toString().trimmed().toLower();
    if (mode == QStringLiteral("fast")) {
        options.mode = OcrMode::Fast;
    } else if (mode == QStringLiteral("accuracy") || mode == QStringLiteral("accurate")) {
        options.mode = OcrMode::Accuracy;
    }
    const QString engine =
        parameters.value(QStringLiteral("engine")).toString().trimmed().toLower();
    if (engine == QStringLiteral("tesseract")) {
        options.engine = OcrEngineKind::Tesseract;
    } else if (engine == QStringLiteral("onnx")) {
        options.engine = OcrEngineKind::Onnx;
    }
    return options;
}

bool languageDataAvailable(const QString &language)
{
    QStringList directories;
    const QString prefix = QString::fromLocal8Bit(qgetenv("TESSDATA_PREFIX"));
    if (!prefix.isEmpty()) {
        directories.append(prefix);
        directories.append(QDir(prefix).filePath(QStringLiteral("tessdata")));
    }
    directories.append(LanguagePacks::searchDirectories());

    const QStringList codes = language.split(QLatin1Char('+'), Qt::SkipEmptyParts);
    if (codes.isEmpty()) {
        return false;
    }
    for (const QString &code : codes) {
        bool found = false;
        for (const QString &directory : directories) {
            if (QFileInfo::exists(
                    QDir(directory).filePath(code + QStringLiteral(".traineddata")))) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

Result<void> ensureOcrAvailable(const OcrEngine &engine, const OcrOptions &options)
{
    if (!engine.isAvailable(options.engine)) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("OCR is not available in this worker"),
                    engine.unavailableReason());
    }
    const bool tesseractWillRun = options.engine == OcrEngineKind::Tesseract
        || (options.engine == OcrEngineKind::Automatic
            && engine.isAvailable(OcrEngineKind::Tesseract));
    if (tesseractWillRun && !languageDataAvailable(options.language)) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("The OCR language data is missing"),
                    QStringLiteral("Install %1.traineddata where Tesseract can find it "
                                   "(for example TESSDATA_PREFIX).")
                        .arg(options.language));
    }
    return {};
}

/// Renders and recognizes every page in order. Cancellation is checked between
/// pages, so a cancelled job stops before doing more OCR work.
Result<void> recognizePages(
    OcrPageSource &source, int pageCount, int dpi, OcrEngine &engine,
    const OcrOptions &options, const CancelCheck &cancel,
    const WorkerServer::ProgressCallback &progress, int firstPercent, int lastPercent,
    const std::function<Result<void>(int, QImage, OcrPageResult)> &consume)
{
    for (int page = 0; page < pageCount; ++page) {
        if (cancel && cancel()) {
            return ocrCancelled();
        }
        Result<QImage> image = source.render(page, dpi);
        if (!image) {
            return std::unexpected(image.error());
        }
        Result<OcrPageResult> recognized = engine.recognize(*image, options);
        if (!recognized) {
            return std::unexpected(recognized.error());
        }
        if (Result<void> consumed =
                consume(page, std::move(*image), std::move(*recognized));
            !consumed) {
            return consumed;
        }
        const int span = lastPercent - firstPercent;
        progress(firstPercent + span * (page + 1) / std::max(1, pageCount));
    }
    if (cancel && cancel()) {
        return ocrCancelled();
    }
    return {};
}

Status writeTextOutput(const QString &path, const QString &text)
{
    const QString directory = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(directory)) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("Could not create the output folder"), directory);
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("Could not create the output file"), file.errorString());
    }
    const QByteArray bytes = text.toUtf8();
    if (file.write(bytes) != bytes.size()) {
        return fail(QStringLiteral("Could not write the output file"), file.errorString());
    }
    return {};
}

QString searchablePdfWarningCodeName(SearchablePdfWarningCode code)
{
    switch (code) {
    case SearchablePdfWarningCode::UnmappedText:
        return QStringLiteral("unmappedText");
    case SearchablePdfWarningCode::UnicodeFontUnavailable:
        return QStringLiteral("unicodeFontUnavailable");
    case SearchablePdfWarningCode::ValidationFailed:
        return QStringLiteral("validationFailed");
    case SearchablePdfWarningCode::ValidationSkipped:
        return QStringLiteral("validationSkipped");
    }
    return QStringLiteral("unknown");
}

#endif // AVERUNIE_WORKER_DOCUMENT_OPERATIONS

Result<QJsonObject> ocrTextOperation(const Request &request,
                                     WorkerServer::ProgressCallback progress,
                                     const CancelCheck &cancel)
{
#if !defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
    Q_UNUSED(progress);
    Q_UNUSED(cancel);
    return operationUnavailable(request, missingEnginesReason());
#else
    if (request.outputPath.trimmed().isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The request has no output path"),
                    QStringLiteral("Set outputPath to where the OCR text should be written."));
    }
    if (samePath(request.inputPath, request.outputPath)) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The output path is the input file"),
                    QStringLiteral("OCR never overwrites its input; choose another output path."));
    }

    OcrPageSource source;
    if (Result<void> opened = source.open(request.inputPath); !opened) {
        return std::unexpected(opened.error());
    }
    Result<int> count = source.pageCount();
    if (!count) {
        return std::unexpected(count.error());
    }
    if (*count <= 0) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The input has no pages"), request.inputPath);
    }

    OcrEngine engine;
    const OcrOptions options = ocrOptionsFrom(request.parameters);
    if (Result<void> ready = ensureOcrAvailable(engine, options); !ready) {
        return std::unexpected(ready.error());
    }
    const int dpi = boundedRenderDpi(
        request.parameters.value(QStringLiteral("dpi")).toInt(kDefaultRenderDpi));

    progress(5);
    QJsonArray pages;
    QString text;
    int totalWords = 0;
    double confidenceSum = 0.0;
    QString engineName;
    QString language = options.language;

    Result<void> run = recognizePages(
        source, *count, dpi, engine, options, cancel, progress, 5, 90,
        [&](int index, QImage, OcrPageResult ocr) -> Result<void> {
            if (!ocr.text.isEmpty()) {
                text += ocr.text;
                if (!text.endsWith(QLatin1Char('\n'))) {
                    text += QLatin1Char('\n');
                }
            }
            if (engineName.isEmpty()) {
                engineName = ocr.engineName;
            }
            if (!ocr.language.isEmpty()) {
                language = ocr.language;
            }
            totalWords += ocr.words.size();
            confidenceSum += ocr.meanConfidence * ocr.words.size();
            pages.append(QJsonObject{
                {QStringLiteral("page"), index + 1},
                {QStringLiteral("text"), ocr.text},
                {QStringLiteral("wordCount"), ocr.words.size()},
                {QStringLiteral("confidence"), ocr.meanConfidence},
                {QStringLiteral("engine"), ocr.engineName},
                {QStringLiteral("language"), ocr.language},
            });
            return {};
        });
    if (!run) {
        return std::unexpected(run.error());
    }

    if (Status written = writeTextOutput(request.outputPath, text); !written) {
        return std::unexpected(written.error());
    }
    progress(100);

    QJsonObject result;
    result.insert(QStringLiteral("outputPath"), request.outputPath);
    result.insert(QStringLiteral("pageCount"), *count);
    result.insert(QStringLiteral("wordCount"), totalWords);
    result.insert(QStringLiteral("meanConfidence"),
                  totalWords > 0 ? confidenceSum / totalWords : 0.0);
    result.insert(QStringLiteral("engine"), engineName);
    result.insert(QStringLiteral("language"), language);
    result.insert(QStringLiteral("dpi"), dpi);
    result.insert(QStringLiteral("pages"), pages);
    return result;
#endif
}

Result<QJsonObject> ocrSearchablePdfOperation(const Request &request,
                                              WorkerServer::ProgressCallback progress,
                                              const CancelCheck &cancel)
{
#if !defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
    Q_UNUSED(progress);
    Q_UNUSED(cancel);
    return operationUnavailable(request, missingEnginesReason());
#else
    if (request.outputPath.trimmed().isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The request has no output path"),
                    QStringLiteral("Set outputPath to the searchable PDF to create."));
    }
    if (samePath(request.inputPath, request.outputPath)) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The output path is the input file"),
                    QStringLiteral("OCR never overwrites its input; choose another output path."));
    }

    OcrPageSource source;
    if (Result<void> opened = source.open(request.inputPath); !opened) {
        return std::unexpected(opened.error());
    }
    Result<int> count = source.pageCount();
    if (!count) {
        return std::unexpected(count.error());
    }
    if (*count <= 0) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The input has no pages"), request.inputPath);
    }

    OcrEngine engine;
    const OcrOptions options = ocrOptionsFrom(request.parameters);
    if (Result<void> ready = ensureOcrAvailable(engine, options); !ready) {
        return std::unexpected(ready.error());
    }
    const int dpi = boundedRenderDpi(
        request.parameters.value(QStringLiteral("dpi")).toInt(kDefaultRenderDpi));

    progress(5);
    QVector<SearchablePdfWriter::PageInput> pages;
    pages.reserve(*count);
    Result<void> run = recognizePages(
        source, *count, dpi, engine, options, cancel, progress, 5, 80,
        [&](int, QImage image, OcrPageResult ocr) -> Result<void> {
            pages.append(SearchablePdfWriter::PageInput{std::move(image), std::move(ocr)});
            return {};
        });
    if (!run) {
        return std::unexpected(run.error());
    }

    const QString directory = QFileInfo(request.outputPath).absolutePath();
    if (!QDir().mkpath(directory)) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("Could not create the output folder"), directory);
    }

    SearchablePdfWriter::Options writerOptions;
    writerOptions.title = QFileInfo(request.inputPath).completeBaseName();
    Result<SearchablePdfResult> written =
        SearchablePdfWriter::write(request.outputPath, pages, writerOptions);
    if (!written) {
        return std::unexpected(written.error());
    }
    progress(90);

    const SearchablePdfResult &report = *written;
    QJsonArray warnings;
    for (const SearchablePdfWarning &warning : report.warnings) {
        warnings.append(QJsonObject{
            {QStringLiteral("code"), searchablePdfWarningCodeName(warning.code)},
            {QStringLiteral("message"), warning.message},
            {QStringLiteral("detail"), warning.detail},
        });
    }
    QJsonObject validation;
    validation.insert(QStringLiteral("performed"), report.validation.performed);
    validation.insert(QStringLiteral("opened"), report.validation.opened);
    validation.insert(QStringLiteral("pageCountMatches"),
                      report.validation.pageCountMatches);
    validation.insert(QStringLiteral("textExtractionMatches"),
                      report.validation.textExtractionMatches);
    validation.insert(QStringLiteral("actualPageCount"),
                      report.validation.actualPageCount);
    validation.insert(QStringLiteral("missingSamples"),
                      QJsonArray::fromStringList(report.validation.missingSamples));

    if (report.validation.performed) {
        if (!report.validation.opened) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The searchable PDF could not be reopened"),
                        request.outputPath);
        }
        if (!report.validation.pageCountMatches) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The searchable PDF has the wrong page count"),
                        QStringLiteral("Expected %1 page(s), found %2.")
                            .arg(*count)
                            .arg(report.validation.actualPageCount));
        }
        if (!report.validation.textExtractionMatches) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The searchable PDF text layer cannot be extracted"),
                        report.validation.missingSamples.join(QStringLiteral(", ")));
        }
    }
    progress(100);

    QJsonObject result;
    result.insert(QStringLiteral("outputPath"),
                  report.path.isEmpty() ? request.outputPath : report.path);
    result.insert(QStringLiteral("pageCount"), report.pageCount);
    result.insert(QStringLiteral("placedWords"), report.placedWords);
    result.insert(QStringLiteral("unmappedWords"), report.unmappedWords);
    result.insert(QStringLiteral("dpi"), dpi);
    result.insert(QStringLiteral("validation"), validation);
    result.insert(QStringLiteral("warnings"), warnings);
    return result;
#endif
}

/// Runs one catalog batch operation in this process.
///
/// The request carries the operation id and the processor options; the output
/// directory is taken from the request's output path. OCR is always done here,
/// so a recursive worker OCR request is refused. Cancellation is forwarded to
/// the processor through a stop token, which it checks between pages.
Result<QJsonObject> batchOperation(const Request &request,
                                   WorkerServer::ProgressCallback progress,
                                   const CancelCheck &cancel)
{
#if !defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
    Q_UNUSED(progress);
    Q_UNUSED(cancel);
    return operationUnavailable(request, missingEnginesReason());
#else
    const QJsonObject &parameters = request.parameters;
    const QString operationId =
        parameters.value(QStringLiteral("operationId")).toString().trimmed();
    if (operationId.isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The batch request has no operationId"),
                    QStringLiteral("Set parameters.operationId to a catalog operation."));
    }
    const std::optional<BatchOperation> operation = BatchOperationCatalog::find(operationId);
    if (!operation) {
        return fail(ErrorCode::UnsupportedFormat,
                    QStringLiteral("Unknown batch operation"), operationId);
    }
    if (parameters.value(QStringLiteral("workerOcr")).toBool(false)) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Recursive worker OCR is not allowed"),
                    QStringLiteral("batch-operation runs OCR in this process; "
                                   "set workerOcr to false."));
    }
    if (request.inputPath.trimmed().isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The request has no input path"));
    }
    if (cancel && cancel()) {
        return fail(ErrorCode::General, QStringLiteral("Cancelled"));
    }
    if (!request.outputPath.trimmed().isEmpty()
        && samePath(request.inputPath, request.outputPath)) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The output path is the input file"),
                    QStringLiteral("Batch operations never overwrite their input."));
    }

    BatchOperationProcessor::Options options;
    options.ocr = ocrOptionsFrom(parameters);
    options.renderDpi =
        parameters.value(QStringLiteral("renderDpi")).toInt(options.renderDpi);
    if (parameters.contains(QStringLiteral("preset"))) {
        bool presetOk = false;
        options.compression = presetFromName(
            parameters.value(QStringLiteral("preset")).toString(), &presetOk);
        if (!presetOk) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("Unknown compression preset"),
                        parameters.value(QStringLiteral("preset")).toString());
        }
    }

    // The processor looks Ghostscript up on PATH, so expose the requested
    // executable's folder for the duration of the run.
    const QString ghostscript =
        parameters.value(QStringLiteral("ghostscriptExecutable")).toString().trimmed();
    QByteArray previousPath;
    bool pathPatched = false;
    const auto restorePath = qScopeGuard([&] {
        if (pathPatched) {
            qputenv("PATH", previousPath);
        }
    });
    if (!ghostscript.isEmpty()) {
        const QFileInfo info(ghostscript);
        if (!info.exists() || !info.isFile()) {
            return fail(ErrorCode::FileNotFound,
                        QStringLiteral("Ghostscript was not found"), ghostscript);
        }
        previousPath = qgetenv("PATH");
        const QByteArray separator(1, static_cast<char>(QDir::listSeparator().toLatin1()));
        qputenv("PATH", info.absolutePath().toLocal8Bit() + separator + previousPath);
        pathPatched = true;
    }

    QString outputDirectory;
    if (request.outputPath.trimmed().isEmpty()) {
        outputDirectory = QFileInfo(request.inputPath).absolutePath();
    } else {
        const QFileInfo output(request.outputPath);
        const bool looksLikeDirectory =
            output.isDir() || request.outputPath.endsWith(QLatin1Char('/'))
            || request.outputPath.endsWith(QLatin1Char('\\'));
        outputDirectory = looksLikeDirectory ? output.absoluteFilePath()
                                             : output.absolutePath();
    }

    BatchItem item;
    item.id = request.jobId;
    item.inputPath = request.inputPath;
    item.outputPath = request.outputPath;
    item.operationId = operationId;

    const BatchScheduler::Processor processor =
        BatchOperationProcessor::create(operationId, outputDirectory, options);

    std::stop_source stop;
    if (cancel && cancel()) {
        stop.request_stop();
    }
    std::jthread watcher([&stop, cancel](std::stop_token watcherToken) {
        while (!watcherToken.stop_requested()) {
            if (cancel && cancel()) {
                stop.request_stop();
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });

    const Result<QString> output = processor(item, progress, stop.get_token());
    watcher.request_stop();
    if (!output) {
        return std::unexpected(output.error());
    }

    QJsonObject result;
    result.insert(QStringLiteral("operationId"), operationId);
    result.insert(QStringLiteral("inputPath"), request.inputPath);
    result.insert(QStringLiteral("outputPath"), *output);
    result.insert(QStringLiteral("outputDirectory"), outputDirectory);
    return result;
#endif
}

} // namespace

void WorkerServer::registerHandler(const QString &operation, Handler handler)
{
    m_handlers.insert(operation, std::move(handler));
}

void WorkerServer::setMaxFrameSize(qsizetype maxFrameSize)
{
    m_maxFrameSize = maxFrameSize;
}

void WorkerServer::requestCancellation()
{
    m_cancelRequested.store(true, std::memory_order_relaxed);
}

bool WorkerServer::isCancellationRequested() const
{
    return m_cancelRequested.load(std::memory_order_relaxed);
}

int WorkerServer::run(QIODevice *input, QIODevice *output, QIODevice *diagnostics)
{
    if (input == nullptr || output == nullptr || diagnostics == nullptr) {
        return 2;
    }

    // Document operations are registered here so the dispatcher works without
    // touching main(): a caller-provided handler of the same name still wins.
    if (!m_handlers.contains(QStringLiteral("text-export"))) {
        registerHandler(QStringLiteral("text-export"), &textExportOperation);
    }
    if (!m_handlers.contains(QStringLiteral("accessibility-check"))) {
        registerHandler(QStringLiteral("accessibility-check"), &accessibilityCheckOperation);
    }
    if (!m_handlers.contains(QStringLiteral("pdf-compress"))) {
        registerHandler(QStringLiteral("pdf-compress"), &pdfCompressOperation);
    }
    if (!m_handlers.contains(QStringLiteral("ocr-text"))) {
        registerHandler(QStringLiteral("ocr-text"),
                        [this](const Request &request, ProgressCallback progress) {
                            return ocrTextOperation(
                                request, std::move(progress),
                                [this] { return isCancellationRequested(); });
                        });
    }
    if (!m_handlers.contains(QStringLiteral("ocr-searchable-pdf"))) {
        registerHandler(QStringLiteral("ocr-searchable-pdf"),
                        [this](const Request &request, ProgressCallback progress) {
                            return ocrSearchablePdfOperation(
                                request, std::move(progress),
                                [this] { return isCancellationRequested(); });
                        });
    }
    if (!m_handlers.contains(QStringLiteral("batch-operation"))) {
        registerHandler(QStringLiteral("batch-operation"),
                        [this](const Request &request, ProgressCallback progress) {
                            return batchOperation(
                                request, std::move(progress),
                                [this] { return isCancellationRequested(); });
                        });
    }

    FrameReader reader(m_maxFrameSize);
    QByteArray buffer(64 * 1024, Qt::Uninitialized);

    for (;;) {
        const qint64 read = input->read(buffer.data(), static_cast<qint64>(buffer.size()));
        if (read < 0) {
            // A closed stdin pipe surfaces as a read error from the CRT on
            // Windows. That is an ordinary end of input, not a crash.
            logDiagnostic(diagnostics, QStringLiteral("Worker input closed"));
            break;
        }
        if (read == 0) {
            break;
        }

        reader.feed(QByteArray(buffer.data(), static_cast<qsizetype>(read)));
        for (;;) {
            const Result<std::optional<QJsonObject>> next = reader.next();
            if (!next) {
                logDiagnostic(diagnostics, next.error().toString());
                return 1;
            }
            if (!next->has_value()) {
                break;
            }
            handleMessage(next->value(), output);
        }
    }

    if (reader.hasPendingData()) {
        logDiagnostic(diagnostics,
                      QStringLiteral("Worker input ended in the middle of a frame"));
        return 1;
    }
    return 0;
}

int WorkerServer::run()
{
#ifdef Q_OS_WIN
    // The frame header is binary, so the CRT must not translate line endings.
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);
    (void)_setmode(_fileno(stderr), _O_BINARY);
#endif

    QFile input;
    // Unbuffered: a buffered read on a pipe waits for a full buffer, which
    // would delay every request until the caller closes its end.
    if (!input.open(stdin, QIODevice::ReadOnly | QIODevice::Unbuffered)) {
        return 2;
    }
    QFile output;
    if (!output.open(stdout, QIODevice::WriteOnly)) {
        return 2;
    }
    QFile diagnostics;
    if (!diagnostics.open(stderr, QIODevice::WriteOnly)) {
        return 2;
    }
    return run(&input, &output, &diagnostics);
}

void WorkerServer::handleMessage(const QJsonObject &message, QIODevice *output)
{
    const Result<Request> request = Request::fromJson(message);
    if (!request) {
        Response response;
        response.jobId = message.value(QStringLiteral("jobId")).toString();
        response.status = ResponseStatus::Error;
        response.errorCode = errorCodeName(request.error().code);
        response.errorMessage = request.error().toString();
        writeResponse(response, output);
        return;
    }

    const auto handlerIt = m_handlers.constFind(request->operation);
    if (handlerIt == m_handlers.constEnd()) {
        Response response;
        response.jobId = request->jobId;
        response.status = ResponseStatus::Error;
        response.errorCode = QStringLiteral("UnsupportedOperation");
        response.errorMessage =
            QStringLiteral("No worker handler is registered for '%1'").arg(request->operation);
        writeResponse(response, output);
        return;
    }

    const Handler handler = handlerIt.value();
    const QString jobId = request->jobId;
    const ProgressCallback progress = [this, output, jobId](int percent) {
        Response response;
        response.jobId = jobId;
        response.status = ResponseStatus::Progress;
        response.progress = std::clamp(percent, 0, 100);
        writeResponse(response, output);
    };

    Response response;
    response.jobId = jobId;
    try {
        const Result<QJsonObject> outcome = handler(*request, progress);
        if (outcome) {
            response.status = ResponseStatus::Ok;
            response.progress = 100;
            response.result = *outcome;
        } else {
            response.status = ResponseStatus::Error;
            response.errorCode = errorCodeName(outcome.error().code);
            response.errorMessage = outcome.error().toString();
        }
    } catch (const std::exception &exception) {
        response.status = ResponseStatus::Error;
        response.errorCode = QStringLiteral("InternalError");
        response.errorMessage = QString::fromUtf8(exception.what());
    } catch (...) {
        response.status = ResponseStatus::Error;
        response.errorCode = QStringLiteral("InternalError");
        response.errorMessage = QStringLiteral("The worker handler threw an unknown exception");
    }
    writeResponse(response, output);
}

void WorkerServer::writeResponse(const Response &response, QIODevice *output)
{
    if (output == nullptr) {
        return;
    }
    output->write(encodeFrame(response.toJson()));
}

void WorkerServer::logDiagnostic(QIODevice *diagnostics, const QString &message)
{
    if (diagnostics == nullptr) {
        return;
    }
    QByteArray line = QByteArrayLiteral("[worker] ") + message.toUtf8();
    if (!line.endsWith('\n')) {
        line.append('\n');
    }
    diagnostics->write(line);
}

} // namespace averunie
