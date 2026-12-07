#include "WorkerServer.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonValue>

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <memory>
#include <utility>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

// The shared document engines are only linked into the worker when its CMake
// target provides them. Without this definition the operations below report a
// structured "unavailable" error instead of pretending to run.
#if defined(AVERUNIE_WORKER_DOCUMENT_OPERATIONS)
#include "formats/DocumentAdapter.h"
#include "pdf/compression/PdfCompressor.h"
#include "processing/accessibility/AccessibilityEngine.h"
#include "processing/export/DocumentExporter.h"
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

} // namespace

void WorkerServer::registerHandler(const QString &operation, Handler handler)
{
    m_handlers.insert(operation, std::move(handler));
}

void WorkerServer::setMaxFrameSize(qsizetype maxFrameSize)
{
    m_maxFrameSize = maxFrameSize;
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

    FrameReader reader(m_maxFrameSize);
    std::array<char, 64 * 1024> buffer{};

    for (;;) {
        const qint64 read = input->read(buffer.data(), static_cast<qint64>(buffer.size()));
        if (read < 0) {
            logDiagnostic(diagnostics, QStringLiteral("Failed to read worker input"));
            return 1;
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
    if (!input.open(stdin, QIODevice::ReadOnly)) {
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
