#include "Commands.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QPainter>
#include <QSaveFile>
#include <QSet>
#include <QSize>
#include <QSizeF>
#include <QStringList>
#include <QTimer>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>

#include "CliOutput.h"
#include "batch/queue/BatchQueue.h"
#include "batch/reporting/BatchReport.h"
#include "batch/scheduling/BatchScheduler.h"
#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"
#include "document/detection/FormatDetector.h"
#include "formats/DocumentAdapter.h"
#include "pdf/compression/CompressionSettings.h"
#include "pdf/compression/PdfCompressor.h"
#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/operations/PdfOperations.h"
#include "processing/accessibility/AccessibilityEngine.h"
#include "processing/export/DocumentExporter.h"
#include "processing/export/ExportTypes.h"
#include "processing/ocr/OcrEngine.h"
#include "processing/ocr/OcrTypes.h"
#include "processing/ocr/SearchablePdfWriter.h"
#include "storage/filesystem/AppPaths.h"

namespace averunie::cli {
namespace {

// ---------------------------------------------------------------------------
// Interrupt handling
// ---------------------------------------------------------------------------

std::atomic<bool> g_interrupted{false};

void handleInterrupt(int)
{
    g_interrupted.store(true, std::memory_order_relaxed);
}

using SignalHandler = void (*)(int);

class InterruptScope
{
public:
    InterruptScope()
    {
        g_interrupted.store(false, std::memory_order_relaxed);
        m_previous = std::signal(SIGINT, handleInterrupt);
    }
    ~InterruptScope() { std::signal(SIGINT, m_previous); }

    InterruptScope(const InterruptScope &) = delete;
    InterruptScope &operator=(const InterruptScope &) = delete;

private:
    SignalHandler m_previous = SIG_DFL;
};

// ---------------------------------------------------------------------------
// Argument parsing
// ---------------------------------------------------------------------------

struct ParsedArgs
{
    QStringList positional;
    QHash<QString, QString> values;
    QSet<QString> flags;
    bool json = false;

    [[nodiscard]] QString value(const QString &name, const QString &fallback = {}) const
    {
        return values.value(name, fallback);
    }
};

std::optional<ParsedArgs> parseOptions(const QStringList &arguments,
                                      const QSet<QString> &valueOptions, QString *error,
                                      const QSet<QString> &flagOptions = {})
{
    ParsedArgs parsed;
    for (qsizetype index = 0; index < arguments.size(); ++index) {
        const QString &argument = arguments.at(index);
        if (argument == QStringLiteral("--")) {
            for (qsizetype rest = index + 1; rest < arguments.size(); ++rest) {
                parsed.positional.append(arguments.at(rest));
            }
            break;
        }
        if (!argument.startsWith(QStringLiteral("--"))) {
            parsed.positional.append(argument);
            continue;
        }

        QString name = argument.mid(2);
        QString inlineValue;
        bool hasInlineValue = false;
        const qsizetype equals = name.indexOf(QLatin1Char('='));
        if (equals >= 0) {
            inlineValue = name.mid(equals + 1);
            name = name.left(equals);
            hasInlineValue = true;
        }

        if (name == QStringLiteral("json")) {
            if (hasInlineValue) {
                *error = QStringLiteral("--json does not take a value.");
                return std::nullopt;
            }
            parsed.flags.insert(name);
            parsed.json = true;
        } else if (flagOptions.contains(name)) {
            if (hasInlineValue) {
                *error = QStringLiteral("--%1 does not take a value.").arg(name);
                return std::nullopt;
            }
            parsed.flags.insert(name);
        } else if (valueOptions.contains(name)) {
            QString value;
            if (hasInlineValue) {
                value = inlineValue;
            } else if (index + 1 < arguments.size()) {
                value = arguments.at(++index);
            } else {
                *error = QStringLiteral("Option --%1 needs a value.").arg(name);
                return std::nullopt;
            }
            parsed.values.insert(name, value);
        } else {
            *error = QStringLiteral("Unknown option: --%1").arg(name);
            return std::nullopt;
        }
    }
    return parsed;
}

// ---------------------------------------------------------------------------
// Result helpers
// ---------------------------------------------------------------------------

CommandResult makeResult(const QString &command, ExitCode exitCode, QJsonObject json,
                         QString text)
{
    json.insert(QStringLiteral("command"), command);
    json.insert(QStringLiteral("ok"), exitCode == ExitCode::Success);
    CommandResult result;
    result.exitCode = exitCode;
    result.json = std::move(json);
    result.text = std::move(text);
    return result;
}

CommandResult failure(const QString &command, ExitCode exitCode, const QString &message,
                      const QString &detail = {}, ErrorCode code = ErrorCode::General)
{
    QJsonObject error;
    error.insert(QStringLiteral("code"), errorCodeName(code));
    error.insert(QStringLiteral("message"), message);
    if (!detail.isEmpty()) {
        error.insert(QStringLiteral("detail"), detail);
    }
    QJsonObject json;
    json.insert(QStringLiteral("error"), error);
    return makeResult(command, exitCode, json,
                      detail.isEmpty() ? message : message + QStringLiteral(": ") + detail);
}

CommandResult fromError(const QString &command, const Error &error)
{
    const ExitCode exitCode =
        error.code == ErrorCode::UnsupportedFormat
                || error.code == ErrorCode::ExternalToolUnavailable
            ? ExitCode::Unsupported
            : ExitCode::Processing;
    return failure(command, exitCode, error.message, error.detail, error.code);
}

CommandResult unsupported(const QString &command, const QString &message,
                          const QString &detail)
{
    return failure(command, ExitCode::Unsupported, message, detail,
                   ErrorCode::ExternalToolUnavailable);
}

CommandResult interrupted(const QString &command)
{
    return failure(command, ExitCode::Interrupted, QStringLiteral("Interrupted"),
                   QStringLiteral("The operation was cancelled before it finished."));
}

// ---------------------------------------------------------------------------
// Path validation
// ---------------------------------------------------------------------------

bool validateInputFile(const QString &path, QString *message, QString *detail)
{
    if (path.trimmed().isEmpty()) {
        *message = QStringLiteral("No input file");
        *detail = QStringLiteral("Pass a document path.");
        return false;
    }
    const QFileInfo info(path);
    if (!info.exists()) {
        *message = QStringLiteral("Input file not found");
        *detail = path;
        return false;
    }
    if (!info.isFile()) {
        *message = QStringLiteral("Input is not a file");
        *detail = path;
        return false;
    }
    if (!info.isReadable()) {
        *message = QStringLiteral("Input file is not readable");
        *detail = path;
        return false;
    }
    return true;
}

bool samePath(const QString &first, const QString &second)
{
    const QString a = QFileInfo(first).absoluteFilePath();
    const QString b = QFileInfo(second).absoluteFilePath();
#ifdef Q_OS_WIN
    return a.compare(b, Qt::CaseInsensitive) == 0;
#else
    return a == b;
#endif
}

bool validateOutputFile(const QString &output, const QString &input, QString *message,
                        QString *detail)
{
    if (output.trimmed().isEmpty()) {
        *message = QStringLiteral("No output path");
        *detail = QStringLiteral("Pass where the result should be written.");
        return false;
    }
    const QFileInfo info(output);
    if (info.isDir()) {
        *message = QStringLiteral("Output path is a directory");
        *detail = output;
        return false;
    }
    if (!info.absoluteDir().exists()) {
        *message = QStringLiteral("Output directory does not exist");
        *detail = info.absolutePath();
        return false;
    }
    if (!input.isEmpty() && samePath(output, input)) {
        *message = QStringLiteral("Output would overwrite the input");
        *detail = QStringLiteral(
            "Choose a different output path; Averunie never overwrites the source document.");
        return false;
    }
    return true;
}

bool validateOutputDirectory(const QString &path, QString *message, QString *detail)
{
    if (path.trimmed().isEmpty()) {
        *message = QStringLiteral("No output folder");
        *detail = QStringLiteral("Pass a folder for the written files.");
        return false;
    }
    const QFileInfo info(path);
    if (!info.exists()) {
        *message = QStringLiteral("Output folder does not exist");
        *detail = path;
        return false;
    }
    if (!info.isDir()) {
        *message = QStringLiteral("Output path is not a folder");
        *detail = path;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Small shared helpers
// ---------------------------------------------------------------------------

Result<Document> loadDocument(const QString &path)
{
    const std::unique_ptr<FormatRegistry> registry = createDefaultFormatRegistry();
    if (!registry) {
        return fail(ErrorCode::General, QStringLiteral("No document formats are available."));
    }
    return registry->load(path);
}

Status writeBytes(const QString &path, const QByteArray &bytes)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(QStringLiteral("Could not open the output file"), file.errorString());
    }
    if (file.write(bytes) != static_cast<qint64>(bytes.size())) {
        const QString detail = file.errorString();
        file.cancelWriting();
        return fail(QStringLiteral("Could not write the output file"), detail);
    }
    if (!file.commit()) {
        return fail(QStringLiteral("Could not finish the output file"), file.errorString());
    }
    return {};
}

Status writeTextFile(const QString &path, const QString &text)
{
    return writeBytes(path, text.toUtf8());
}

QJsonArray toJsonArray(const QStringList &values)
{
    QJsonArray array;
    for (const QString &value : values) {
        array.append(value);
    }
    return array;
}

QJsonObject rectToJson(const QRectF &rect)
{
    QJsonObject object;
    object.insert(QStringLiteral("x"), rect.x());
    object.insert(QStringLiteral("y"), rect.y());
    object.insert(QStringLiteral("width"), rect.width());
    object.insert(QStringLiteral("height"), rect.height());
    return object;
}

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
        return QStringLiteral("human-reviewed");
    }
    return QStringLiteral("uncertain");
}

std::optional<ExportFormat> exportFormatFromName(const QString &name)
{
    const QString key = name.trimmed().toLower();
    if (key == QStringLiteral("txt") || key == QStringLiteral("text")) {
        return ExportFormat::PlainText;
    }
    if (key == QStringLiteral("md") || key == QStringLiteral("markdown")) {
        return ExportFormat::Markdown;
    }
    if (key == QStringLiteral("html")) {
        return ExportFormat::AccessibleHtml;
    }
    if (key == QStringLiteral("csv")) {
        return ExportFormat::Csv;
    }
    if (key == QStringLiteral("json")) {
        return ExportFormat::Json;
    }
    if (key == QStringLiteral("pdf")) {
        return ExportFormat::Pdf;
    }
    if (key == QStringLiteral("epub")) {
        return ExportFormat::Epub;
    }
    if (key == QStringLiteral("docx")) {
        return ExportFormat::Docx;
    }
    if (key == QStringLiteral("accessibility") || key == QStringLiteral("a11y")) {
        return ExportFormat::AccessibilityReport;
    }
    return std::nullopt;
}

std::optional<ExportFormat> exportFormatFromSuffix(const QString &suffix)
{
    return exportFormatFromName(suffix);
}

std::optional<CompressionPreset> compressionPresetFromName(const QString &name)
{
    const QString key = name.trimmed().toLower();
    if (key.isEmpty() || key == QStringLiteral("lossless")) {
        return CompressionPreset::Lossless;
    }
    if (key == QStringLiteral("balanced")) {
        return CompressionPreset::Balanced;
    }
    if (key == QStringLiteral("small") || key == QStringLiteral("small-file")) {
        return CompressionPreset::SmallFile;
    }
    if (key == QStringLiteral("maximum") || key == QStringLiteral("max")) {
        return CompressionPreset::Maximum;
    }
    return std::nullopt;
}

bool parseInt(const QString &text, int *value)
{
    bool ok = false;
    const int parsed = text.toInt(&ok);
    if (ok) {
        *value = parsed;
    }
    return ok;
}

QString defaultOutputPath(const QString &input, const QString &extension)
{
    const QFileInfo info(input);
    return QDir(info.absolutePath()).filePath(info.completeBaseName() + QLatin1Char('.')
                                             + extension);
}

// ---------------------------------------------------------------------------
// Cooperative cancellation for engines that expose requestCancel()
// ---------------------------------------------------------------------------

template <typename Cancelable, typename Function>
auto runCancelable(Cancelable &cancelable, Function &&function,
                   const std::stop_token *token = nullptr)
    -> std::invoke_result_t<Function>
{
    using Outcome = std::invoke_result_t<Function>;
    std::optional<Outcome> outcome;
    std::exception_ptr failure;
    std::atomic<bool> finished{false};

    std::thread worker([&] {
        try {
            outcome.emplace(function());
        } catch (...) {
            failure = std::current_exception();
        }
        finished.store(true, std::memory_order_release);
    });

    while (!finished.load(std::memory_order_acquire)) {
        const bool cancelled = g_interrupted.load(std::memory_order_relaxed)
            || (token != nullptr && token->stop_requested());
        if (cancelled) {
            cancelable.requestCancel();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    worker.join();

    if (failure) {
        std::rethrow_exception(failure);
    }
    return std::move(*outcome);
}

// ---------------------------------------------------------------------------
// inspect
// ---------------------------------------------------------------------------

CommandResult inspectCommand(const QStringList &arguments)
{
    const QString command = QStringLiteral("inspect");
    QString error;
    const std::optional<ParsedArgs> parsed = parseOptions(arguments, {}, &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() != 1) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("inspect expects exactly one file."));
    }

    const QString path = parsed->positional.first();
    QString message;
    QString detail;
    if (!validateInputFile(path, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    const std::unique_ptr<FormatRegistry> registry = createDefaultFormatRegistry();
    if (!registry) {
        return failure(command, ExitCode::Processing,
                       QStringLiteral("No document formats are available."));
    }

    const FormatInfo info = FormatDetector::detect(path);
    const Result<Document> loaded = registry->load(path);
    if (!loaded) {
        return fromError(command, loaded.error());
    }
    const Document &document = *loaded;

    QJsonObject object;
    object.insert(QStringLiteral("path"), document.sourcePath);
    object.insert(QStringLiteral("format"), document.format);
    object.insert(QStringLiteral("mimeType"), document.mimeType);
    object.insert(QStringLiteral("pages"), document.pageCount());
    QJsonObject metadata;
    metadata.insert(QStringLiteral("title"), document.metadata.title);
    metadata.insert(QStringLiteral("author"), document.metadata.author);
    metadata.insert(QStringLiteral("subject"), document.metadata.subject);
    metadata.insert(QStringLiteral("keywords"), document.metadata.keywords);
    metadata.insert(QStringLiteral("creator"), document.metadata.creator);
    metadata.insert(QStringLiteral("producer"), document.metadata.producer);
    metadata.insert(QStringLiteral("language"), document.metadata.language);
    object.insert(QStringLiteral("metadata"), metadata);
    object.insert(QStringLiteral("adapter"), document.producerAdapter);

    QJsonArray pages;
    for (const Page &page : document.pages) {
        QJsonObject pageObject;
        pageObject.insert(QStringLiteral("index"), page.index + 1);
        pageObject.insert(QStringLiteral("widthPoints"), page.sizePoints.width());
        pageObject.insert(QStringLiteral("heightPoints"), page.sizePoints.height());
        pageObject.insert(QStringLiteral("blocks"),
                          static_cast<qint64>(page.blocks.size()));
        pageObject.insert(QStringLiteral("characters"),
                          static_cast<qint64>(page.plainText.size()));
        pages.append(pageObject);
    }
    object.insert(QStringLiteral("pageDetails"), pages);

    QStringList lines;
    lines << QStringLiteral("File:        %1").arg(document.sourcePath);
    lines << QStringLiteral("Format:      %1 (%2)")
                 .arg(info.displayName, document.format);
    lines << QStringLiteral("Pages:       %1").arg(document.pageCount());
    lines << QStringLiteral("Title:       %1")
                 .arg(document.metadata.title.isEmpty() ? QStringLiteral("(none)")
                                                       : document.metadata.title);
    lines << QStringLiteral("Author:      %1")
                 .arg(document.metadata.author.isEmpty() ? QStringLiteral("(none)")
                                                        : document.metadata.author);
    lines << QStringLiteral("Language:    %1")
                 .arg(document.metadata.language.isEmpty() ? QStringLiteral("(none)")
                                                          : document.metadata.language);
    lines << QStringLiteral("Characters:  %1")
                 .arg(static_cast<qlonglong>(document.plainText().size()));

    return makeResult(command, ExitCode::Success, object, lines.join(QLatin1Char('\n')));
}

// ---------------------------------------------------------------------------
// text
// ---------------------------------------------------------------------------

CommandResult textCommand(const QStringList &arguments)
{
    const QString command = QStringLiteral("text");
    QString error;
    const std::optional<ParsedArgs> parsed =
        parseOptions(arguments, QSet<QString>{QStringLiteral("output")}, &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() != 1) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("text expects exactly one file."));
    }

    const QString path = parsed->positional.first();
    QString message;
    QString detail;
    if (!validateInputFile(path, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    const Result<Document> loaded = loadDocument(path);
    if (!loaded) {
        return fromError(command, loaded.error());
    }
    const QString text = loaded->plainText();
    const QString output = parsed->value(QStringLiteral("output"));

    if (output.isEmpty()) {
        QJsonObject json;
        json.insert(QStringLiteral("path"), path);
        json.insert(QStringLiteral("characters"), static_cast<qint64>(text.size()));
        json.insert(QStringLiteral("text"), text);
        return makeResult(command, ExitCode::Success, json, text);
    }

    if (!validateOutputFile(output, path, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }
    if (const Status written = writeTextFile(output, text); !written) {
        return fromError(command, written.error());
    }

    QJsonObject json;
    json.insert(QStringLiteral("path"), path);
    json.insert(QStringLiteral("output"), QFileInfo(output).absoluteFilePath());
    json.insert(QStringLiteral("characters"), static_cast<qint64>(text.size()));
    return makeResult(command, ExitCode::Success, json,
                      QStringLiteral("Wrote %1 characters to %2.")
                          .arg(static_cast<qlonglong>(text.size()))
                          .arg(QFileInfo(output).absoluteFilePath()));
}

// ---------------------------------------------------------------------------
// export
// ---------------------------------------------------------------------------

QJsonObject contentSummaryToJson(const ContentSummary &summary)
{
    QJsonObject object;
    object.insert(QStringLiteral("pages"), summary.pages);
    object.insert(QStringLiteral("blocks"), summary.blocks);
    object.insert(QStringLiteral("headings"), summary.headings);
    object.insert(QStringLiteral("paragraphs"), summary.paragraphs);
    object.insert(QStringLiteral("lists"), summary.lists);
    object.insert(QStringLiteral("listItems"), summary.listItems);
    object.insert(QStringLiteral("tables"), summary.tables);
    object.insert(QStringLiteral("tableRows"), summary.tableRows);
    object.insert(QStringLiteral("images"), summary.images);
    object.insert(QStringLiteral("links"), summary.links);
    object.insert(QStringLiteral("footnotes"), summary.footnotes);
    object.insert(QStringLiteral("formulas"), summary.formulas);
    object.insert(QStringLiteral("notes"), toJsonArray(summary.notes));
    return object;
}

QJsonObject exportResultToJson(const ExportResult &result)
{
    QJsonObject object;
    object.insert(QStringLiteral("format"), DocumentExporter::formatName(result.format));
    object.insert(QStringLiteral("output"), result.outputPath);
    object.insert(QStringLiteral("title"), result.documentTitle);
    object.insert(QStringLiteral("written"), result.written);
    object.insert(QStringLiteral("bytes"), result.byteCount);
    object.insert(QStringLiteral("preserved"), contentSummaryToJson(result.preserved));

    QJsonArray unsupported;
    for (const UnsupportedFeature &feature : result.unsupported) {
        QJsonObject entry;
        entry.insert(QStringLiteral("feature"), feature.feature);
        entry.insert(QStringLiteral("reason"), feature.reason);
        entry.insert(QStringLiteral("occurrences"), feature.occurrences);
        unsupported.append(entry);
    }
    object.insert(QStringLiteral("unsupported"), unsupported);
    object.insert(QStringLiteral("warnings"), toJsonArray(result.warnings));

    QJsonObject validation;
    validation.insert(QStringLiteral("passed"), result.validation.passed);
    validation.insert(QStringLiteral("checks"), toJsonArray(result.validation.checks));
    validation.insert(QStringLiteral("failures"), toJsonArray(result.validation.failures));
    object.insert(QStringLiteral("validation"), validation);
    object.insert(QStringLiteral("succeeded"), result.succeeded());
    return object;
}

CommandResult exportCommand(const QStringList &arguments)
{
    const QString command = QStringLiteral("export");
    QString error;
    const std::optional<ParsedArgs> parsed =
        parseOptions(arguments,
                     QSet<QString>{QStringLiteral("format"), QStringLiteral("output")},
                     &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() != 1) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("export expects exactly one file."));
    }
    if (parsed->value(QStringLiteral("format")).isEmpty()) {
        return failure(command, ExitCode::Usage, QStringLiteral("export requires --format."));
    }
    if (parsed->value(QStringLiteral("output")).isEmpty()) {
        return failure(command, ExitCode::Usage, QStringLiteral("export requires --output."));
    }

    const std::optional<ExportFormat> format =
        exportFormatFromName(parsed->value(QStringLiteral("format")));
    if (!format) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("Unknown export format: %1")
                           .arg(parsed->value(QStringLiteral("format"))),
                       QStringLiteral("Use txt, md, html, csv, or json."));
    }

    const QString path = parsed->positional.first();
    const QString output = parsed->value(QStringLiteral("output"));
    QString message;
    QString detail;
    if (!validateInputFile(path, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }
    if (!validateOutputFile(output, path, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    const Result<Document> loaded = loadDocument(path);
    if (!loaded) {
        return fromError(command, loaded.error());
    }

    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(*loaded, *format, output);
    QJsonObject json = exportResultToJson(result);

    QString text;
    if (result.succeeded()) {
        text = QStringLiteral("Exported %1 to %2 (%3 bytes).")
                   .arg(DocumentExporter::formatName(result.format),
                        QFileInfo(output).absoluteFilePath())
                   .arg(result.byteCount);
    } else {
        QStringList reasons = result.validation.failures;
        for (const QString &warning : result.warnings) {
            reasons.append(warning);
        }
        text = QStringLiteral("Export failed: %1").arg(reasons.join(QStringLiteral("; ")));
    }

    return makeResult(command,
                      result.succeeded() ? ExitCode::Success : ExitCode::Processing, json,
                      text);
}

// ---------------------------------------------------------------------------
// accessibility check
// ---------------------------------------------------------------------------

QJsonObject findingToJson(const AccessibilityFinding &finding)
{
    QJsonObject object;
    object.insert(QStringLiteral("ruleId"), finding.ruleId);
    object.insert(QStringLiteral("title"), finding.title);
    object.insert(QStringLiteral("description"), finding.description);
    object.insert(QStringLiteral("severity"), findingSeverityName(finding.severity));
    object.insert(QStringLiteral("status"), findingStatusName(finding.status));
    object.insert(QStringLiteral("page"),
                  finding.pageIndex >= 0 ? QJsonValue(finding.pageIndex + 1)
                                         : QJsonValue(QJsonValue::Null));
    object.insert(QStringLiteral("blockId"),
                  QJsonValue(static_cast<qint64>(finding.blockId)));
    object.insert(QStringLiteral("evidence"), finding.evidence);
    object.insert(QStringLiteral("explanation"), finding.explanation);
    object.insert(QStringLiteral("remediation"), finding.remediation);
    QJsonObject confidence;
    confidence.insert(QStringLiteral("value"), finding.confidence.value);
    confidence.insert(QStringLiteral("level"),
                      confidenceLevelName(finding.confidence.level));
    object.insert(QStringLiteral("confidence"), confidence);
    object.insert(QStringLiteral("reviewStatus"), finding.reviewStatus);
    return object;
}

QJsonArray findingsToJsonArray(const QVector<AccessibilityFinding> &findings)
{
    QJsonArray array;
    for (const AccessibilityFinding &finding : findings) {
        array.append(findingToJson(finding));
    }
    return array;
}

QJsonObject accessibilitySummary(const QVector<AccessibilityFinding> &findings)
{
    int failed = 0;
    int needsReview = 0;
    int passed = 0;
    int notApplicable = 0;
    int notChecked = 0;
    for (const AccessibilityFinding &finding : findings) {
        switch (finding.status) {
        case FindingStatus::Failed:
            ++failed;
            break;
        case FindingStatus::NeedsReview:
            ++needsReview;
            break;
        case FindingStatus::Passed:
            ++passed;
            break;
        case FindingStatus::NotApplicable:
            ++notApplicable;
            break;
        case FindingStatus::NotChecked:
            ++notChecked;
            break;
        }
    }
    QJsonObject summary;
    summary.insert(QStringLiteral("total"), static_cast<int>(findings.size()));
    summary.insert(QStringLiteral("failed"), failed);
    summary.insert(QStringLiteral("needsReview"), needsReview);
    summary.insert(QStringLiteral("passed"), passed);
    summary.insert(QStringLiteral("notApplicable"), notApplicable);
    summary.insert(QStringLiteral("notChecked"), notChecked);
    return summary;
}

CommandResult accessibilityCommand(const QStringList &arguments)
{
    const QString command = QStringLiteral("accessibility check");
    if (arguments.isEmpty() || arguments.first() != QStringLiteral("check")) {
        return failure(QStringLiteral("accessibility"), ExitCode::Usage,
                       QStringLiteral("Expected: accessibility check <file>."));
    }

    QString error;
    const std::optional<ParsedArgs> parsed = parseOptions(arguments.mid(1), {}, &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() != 1) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("accessibility check expects exactly one file."));
    }

    const QString path = parsed->positional.first();
    QString message;
    QString detail;
    if (!validateInputFile(path, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    const Result<Document> loaded = loadDocument(path);
    if (!loaded) {
        return fromError(command, loaded.error());
    }

    AccessibilityEngine engine;
    const QVector<AccessibilityFinding> findings = engine.evaluate(*loaded);

    QJsonObject json;
    json.insert(QStringLiteral("path"), path);
    json.insert(QStringLiteral("findings"), findingsToJsonArray(findings));
    const QJsonObject summary = accessibilitySummary(findings);
    json.insert(QStringLiteral("summary"), summary);

    QStringList lines;
    lines << QStringLiteral("Accessibility check: %1").arg(path);
    lines << QStringLiteral("Findings: %1 (failed %2, needs review %3, passed %4)")
                 .arg(summary.value(QStringLiteral("total")).toInt())
                 .arg(summary.value(QStringLiteral("failed")).toInt())
                 .arg(summary.value(QStringLiteral("needsReview")).toInt())
                 .arg(summary.value(QStringLiteral("passed")).toInt());
    for (const AccessibilityFinding &finding : findings) {
        if (finding.status != FindingStatus::Failed
            && finding.status != FindingStatus::NeedsReview) {
            continue;
        }
        const QString page = finding.pageIndex >= 0
            ? QStringLiteral(" (page %1)").arg(finding.pageIndex + 1)
            : QString();
        lines << QStringLiteral("[%1] %2 - %3%4")
                     .arg(findingStatusName(finding.status))
                     .arg(findingSeverityName(finding.severity))
                     .arg(finding.title)
                     .arg(page);
    }

    return makeResult(command, ExitCode::Success, json, lines.join(QLatin1Char('\n')));
}

// ---------------------------------------------------------------------------
// pdf commands
// ---------------------------------------------------------------------------

QJsonObject compressionReportToJson(const CompressionReport &report)
{
    QJsonObject object;
    object.insert(QStringLiteral("input"), report.inputPath);
    object.insert(QStringLiteral("output"), report.outputPath);
    object.insert(QStringLiteral("originalSize"), report.originalSize);
    object.insert(QStringLiteral("newSize"), report.newSize);
    object.insert(QStringLiteral("deltaBytes"), report.deltaBytes);
    object.insert(QStringLiteral("percentChange"), report.percentChange);
    object.insert(QStringLiteral("lossy"), report.lossy);
    object.insert(QStringLiteral("imagesOptimized"),
                  report.imagesOptimized ? QJsonValue(*report.imagesOptimized)
                                         : QJsonValue(QJsonValue::Null));
    object.insert(QStringLiteral("imagesResampled"),
                  report.imagesResampled ? QJsonValue(*report.imagesResampled)
                                         : QJsonValue(QJsonValue::Null));
    object.insert(QStringLiteral("settings"), report.settingsSummary);
    object.insert(QStringLiteral("message"), report.message);
    QJsonObject validation;
    validation.insert(QStringLiteral("valid"), report.validation.valid());
    validation.insert(QStringLiteral("summary"), report.validation.summary());
    object.insert(QStringLiteral("validation"), validation);
    object.insert(QStringLiteral("succeeded"), report.succeeded());
    return object;
}

CommandResult pdfCompressCommand(const QStringList &arguments, const CliOutput &out)
{
    const QString command = QStringLiteral("pdf compress");
    QString error;
    const std::optional<ParsedArgs> parsed =
        parseOptions(arguments, QSet<QString>{QStringLiteral("preset")}, &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() != 2) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("pdf compress expects <input> <output>."));
    }

    const QString input = parsed->positional.at(0);
    const QString output = parsed->positional.at(1);
    const std::optional<CompressionPreset> preset =
        compressionPresetFromName(parsed->value(QStringLiteral("preset")));
    if (!preset) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("Unknown compression preset: %1")
                           .arg(parsed->value(QStringLiteral("preset"))),
                       QStringLiteral("Use lossless, balanced, small, or maximum."));
    }

    QString message;
    QString detail;
    if (!validateInputFile(input, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }
    if (!validateOutputFile(output, input, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    const CompressionSettings settings = CompressionSettings::forPreset(*preset);
    CompressionRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.settings = settings;
    if (settings.backend() == CompressionBackend::Ghostscript) {
        request.ghostscriptExecutable = PdfCompressor::findGhostscript();
    }

    if (const Status valid = request.validate(); !valid) {
        return failure(command, ExitCode::Usage, valid.error().message,
                       valid.error().detail);
    }

    if (settings.backend() == CompressionBackend::QpdfWriter
        && !PdfCompressor::isQpdfAvailable()) {
        return unsupported(command,
                           QStringLiteral("PDF compression is not available"),
                           QStringLiteral("This build was compiled without qpdf. "
                                          "Install qpdf and rebuild to enable lossless, "
                                          "balanced, and small-file compression."));
    }
    if (settings.backend() == CompressionBackend::Ghostscript) {
        if (request.ghostscriptExecutable.isEmpty()) {
            return unsupported(
                command, QStringLiteral("Ghostscript is required for this preset"),
                QStringLiteral("Install Ghostscript, or use --preset lossless, balanced, "
                               "or small, which run on qpdf."));
        }
        if (!PdfCompressor::isGhostscriptAvailable(request.ghostscriptExecutable)) {
            return unsupported(command,
                               QStringLiteral("Ghostscript is not executable"),
                               request.ghostscriptExecutable);
        }
    }

    out.progress(QStringLiteral("Compressing %1 with %2...")
                     .arg(input, compressionPresetName(*preset)));

    PdfCompressor compressor;
    const Result<CompressionReport> outcome = runCancelable(
        compressor, [&compressor, &request] { return compressor.compress(request); });

    if (g_interrupted.load(std::memory_order_relaxed)) {
        return interrupted(command);
    }
    if (!outcome) {
        return fromError(command, outcome.error());
    }

    const CompressionReport &report = *outcome;
    return makeResult(command,
                      report.succeeded() ? ExitCode::Success : ExitCode::Processing,
                      compressionReportToJson(report), report.toPlainText());
}

CommandResult pdfSplitCommand(const QStringList &arguments, const CliOutput &out)
{
    const QString command = QStringLiteral("pdf split");
    QString error;
    const std::optional<ParsedArgs> parsed =
        parseOptions(arguments, QSet<QString>{QStringLiteral("pages-per-file")}, &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() != 2) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("pdf split expects <input> <output-folder>."));
    }

    const QString input = parsed->positional.at(0);
    const QString outputDirectory = parsed->positional.at(1);
    QString message;
    QString detail;
    if (!validateInputFile(input, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }
    if (!validateOutputDirectory(outputDirectory, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    int pagesPerFile = 1;
    if (parsed->values.contains(QStringLiteral("pages-per-file"))
        && (!parseInt(parsed->value(QStringLiteral("pages-per-file")), &pagesPerFile)
            || pagesPerFile < 1)) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("--pages-per-file needs a positive number."));
    }

    if (!PdfOperations::isAvailable()) {
        return unsupported(command, QStringLiteral("PDF page operations are not available"),
                           PdfOperations::unavailableReason());
    }

    SplitRequest request;
    request.inputPath = input;
    request.outputDirectory = outputDirectory;
    request.pagesPerFile = pagesPerFile;
    if (const Status valid = request.validate(); !valid) {
        return failure(command, ExitCode::Usage, valid.error().message,
                       valid.error().detail);
    }

    out.progress(QStringLiteral("Splitting %1...").arg(input));
    PdfOperations operations;
    const Result<QStringList> outcome = runCancelable(
        operations, [&operations, &request] { return operations.split(request); });

    if (g_interrupted.load(std::memory_order_relaxed)) {
        return interrupted(command);
    }
    if (!outcome) {
        return fromError(command, outcome.error());
    }

    QJsonObject json;
    json.insert(QStringLiteral("input"), input);
    json.insert(QStringLiteral("outputDirectory"), outputDirectory);
    json.insert(QStringLiteral("files"), toJsonArray(*outcome));
    json.insert(QStringLiteral("count"), static_cast<int>(outcome->size()));

    QStringList lines;
    lines << QStringLiteral("Split into %1 file(s):").arg(static_cast<int>(outcome->size()));
    for (const QString &file : *outcome) {
        lines << file;
    }
    return makeResult(command, ExitCode::Success, json, lines.join(QLatin1Char('\n')));
}

CommandResult pdfExtractCommand(const QStringList &arguments, const CliOutput &out)
{
    const QString command = QStringLiteral("pdf extract");
    QString error;
    const std::optional<ParsedArgs> parsed =
        parseOptions(arguments, QSet<QString>{QStringLiteral("pages")}, &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() != 2) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("pdf extract expects <input> <output>."));
    }
    if (parsed->value(QStringLiteral("pages")).isEmpty()) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("pdf extract requires --pages."));
    }

    const QString input = parsed->positional.at(0);
    const QString output = parsed->positional.at(1);
    QString message;
    QString detail;
    if (!validateInputFile(input, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }
    if (!validateOutputFile(output, input, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    if (!PdfOperations::isAvailable()) {
        return unsupported(command, QStringLiteral("PDF page operations are not available"),
                           PdfOperations::unavailableReason());
    }

    const Result<int> pageCount = PdfOperations::pageCount(input);
    if (!pageCount) {
        return fromError(command, pageCount.error());
    }
    const Result<PageRange> range =
        PageRange::parse(parsed->value(QStringLiteral("pages")), *pageCount);
    if (!range) {
        return failure(command, ExitCode::Usage, range.error().message,
                       range.error().detail);
    }

    ExtractRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.range = *range;
    if (const Status valid = request.validate(); !valid) {
        return failure(command, ExitCode::Usage, valid.error().message,
                       valid.error().detail);
    }

    out.progress(QStringLiteral("Extracting pages %1...").arg(range->toString()));
    PdfOperations operations;
    const Status outcome = runCancelable(
        operations, [&operations, &request] { return operations.extract(request); });

    if (g_interrupted.load(std::memory_order_relaxed)) {
        return interrupted(command);
    }
    if (!outcome) {
        return fromError(command, outcome.error());
    }

    QJsonObject json;
    json.insert(QStringLiteral("input"), input);
    json.insert(QStringLiteral("output"), output);
    json.insert(QStringLiteral("pages"), range->toString());
    json.insert(QStringLiteral("count"), range->count());
    return makeResult(command, ExitCode::Success, json,
                      QStringLiteral("Extracted %1 page(s) to %2.")
                          .arg(range->count())
                          .arg(QFileInfo(output).absoluteFilePath()));
}

CommandResult pdfMergeCommand(const QStringList &arguments, const CliOutput &out)
{
    const QString command = QStringLiteral("pdf merge");
    QString error;
    const std::optional<ParsedArgs> parsed = parseOptions(arguments, {}, &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() < 2) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("pdf merge expects <input...> <output>."));
    }

    QStringList inputs = parsed->positional;
    const QString output = inputs.takeLast();
    QString message;
    QString detail;
    for (const QString &input : inputs) {
        if (!validateInputFile(input, &message, &detail)) {
            return failure(command, ExitCode::Usage, message, detail);
        }
    }
    if (!validateOutputFile(output, {}, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    if (!PdfOperations::isAvailable()) {
        return unsupported(command, QStringLiteral("PDF page operations are not available"),
                           PdfOperations::unavailableReason());
    }

    MergeRequest request;
    request.inputs = inputs;
    request.outputPath = output;
    if (const Status valid = request.validate(); !valid) {
        return failure(command, ExitCode::Usage, valid.error().message,
                       valid.error().detail);
    }

    out.progress(QStringLiteral("Merging %1 file(s)...").arg(static_cast<int>(inputs.size())));
    PdfOperations operations;
    const Status outcome =
        runCancelable(operations, [&operations, &request] { return operations.merge(request); });

    if (g_interrupted.load(std::memory_order_relaxed)) {
        return interrupted(command);
    }
    if (!outcome) {
        return fromError(command, outcome.error());
    }

    QJsonObject json;
    json.insert(QStringLiteral("inputs"), toJsonArray(inputs));
    json.insert(QStringLiteral("output"), output);
    return makeResult(command, ExitCode::Success, json,
                      QStringLiteral("Merged %1 file(s) into %2.")
                          .arg(static_cast<int>(inputs.size()))
                          .arg(QFileInfo(output).absoluteFilePath()));
}

CommandResult pdfRotateCommand(const QStringList &arguments, const CliOutput &out)
{
    const QString command = QStringLiteral("pdf rotate");
    QString error;
    const std::optional<ParsedArgs> parsed = parseOptions(
        arguments, QSet<QString>{QStringLiteral("pages"), QStringLiteral("degrees")}, &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() != 2) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("pdf rotate expects <input> <output>."));
    }
    if (parsed->value(QStringLiteral("pages")).isEmpty()) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("pdf rotate requires --pages."));
    }

    int degrees = 90;
    if (parsed->values.contains(QStringLiteral("degrees"))
        && !parseInt(parsed->value(QStringLiteral("degrees")), &degrees)) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("--degrees needs a number."));
    }

    const QString input = parsed->positional.at(0);
    const QString output = parsed->positional.at(1);
    QString message;
    QString detail;
    if (!validateInputFile(input, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }
    if (!validateOutputFile(output, input, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    if (!PdfOperations::isAvailable()) {
        return unsupported(command, QStringLiteral("PDF page operations are not available"),
                           PdfOperations::unavailableReason());
    }

    const Result<int> pageCount = PdfOperations::pageCount(input);
    if (!pageCount) {
        return fromError(command, pageCount.error());
    }
    const Result<PageRange> range =
        PageRange::parse(parsed->value(QStringLiteral("pages")), *pageCount);
    if (!range) {
        return failure(command, ExitCode::Usage, range.error().message,
                       range.error().detail);
    }

    RotateRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.range = *range;
    request.degrees = degrees;
    if (const Status valid = request.validate(); !valid) {
        return failure(command, ExitCode::Usage, valid.error().message,
                       valid.error().detail);
    }

    out.progress(QStringLiteral("Rotating pages %1 by %2 degrees...")
                     .arg(range->toString())
                     .arg(degrees));
    PdfOperations operations;
    const Status outcome = runCancelable(
        operations, [&operations, &request] { return operations.rotate(request); });

    if (g_interrupted.load(std::memory_order_relaxed)) {
        return interrupted(command);
    }
    if (!outcome) {
        return fromError(command, outcome.error());
    }

    QJsonObject json;
    json.insert(QStringLiteral("input"), input);
    json.insert(QStringLiteral("output"), output);
    json.insert(QStringLiteral("pages"), range->toString());
    json.insert(QStringLiteral("degrees"), degrees);
    return makeResult(command, ExitCode::Success, json,
                      QStringLiteral("Rotated %1 page(s) by %2 degrees into %3.")
                          .arg(range->count())
                          .arg(degrees)
                          .arg(QFileInfo(output).absoluteFilePath()));
}

CommandResult pdfCommand(const QStringList &arguments, const CliOutput &out)
{
    if (arguments.isEmpty()) {
        return failure(QStringLiteral("pdf"), ExitCode::Usage,
                       QStringLiteral("pdf requires a subcommand."),
                       QStringLiteral("Use compress, split, extract, merge, or rotate."));
    }

    const QString subcommand = arguments.first();
    const QStringList rest = arguments.mid(1);
    if (subcommand == QStringLiteral("compress")) {
        return pdfCompressCommand(rest, out);
    }
    if (subcommand == QStringLiteral("split")) {
        return pdfSplitCommand(rest, out);
    }
    if (subcommand == QStringLiteral("extract")) {
        return pdfExtractCommand(rest, out);
    }
    if (subcommand == QStringLiteral("merge")) {
        return pdfMergeCommand(rest, out);
    }
    if (subcommand == QStringLiteral("rotate")) {
        return pdfRotateCommand(rest, out);
    }
    return failure(QStringLiteral("pdf"), ExitCode::Usage,
                   QStringLiteral("Unknown pdf subcommand: %1").arg(subcommand),
                   QStringLiteral("Use compress, split, extract, merge, or rotate."));
}

// ---------------------------------------------------------------------------
// OCR
// ---------------------------------------------------------------------------

struct OcrPages
{
    QString engineName;
    QString language;
    QVector<OcrPageResult> pages;
    QVector<QImage> images;
    QVector<int> pageNumbers;
    int dpi = 200;
};

struct RenderedOcrInput
{
    QVector<QImage> images;
    QVector<int> pageNumbers;
    int totalPages = 0;
    QString rangeText;
};

/// PDF pages are rendered with a transparent background, and a grayscale
/// conversion makes transparent pixels black. Composite onto white so the
/// text stays dark on light before it reaches the OCR preprocessor.
QImage flattenForOcr(const QImage &source)
{
    if (!source.hasAlphaChannel()) {
        return source;
    }
    QImage flattened(source.size(), QImage::Format_RGB32);
    flattened.fill(Qt::white);
    QPainter painter(&flattened);
    painter.drawImage(0, 0, source);
    painter.end();
    return flattened;
}

Result<RenderedOcrInput> loadOcrImages(const QString &path, int dpi, const QString &pagesSpec)
{
    // Qt can also hand a PDF to QImage through an image plugin, which would
    // silently read only page 1. Detect the format first so PDFs always go
    // through QPdfDocument.
    const FormatInfo info = FormatDetector::detect(path);
    const QImage image =
        info.format == DocumentFormat::Pdf ? QImage() : QImage(path);
    if (!image.isNull()) {
        if (!pagesSpec.trimmed().isEmpty()) {
            const Result<PageRange> range = PageRange::parse(pagesSpec, 1);
            if (!range) {
                return std::unexpected(range.error());
            }
        }
        RenderedOcrInput input;
        input.totalPages = 1;
        input.rangeText = QStringLiteral("1");
        input.images.append(flattenForOcr(image));
        input.pageNumbers.append(1);
        return input;
    }

    if (info.format == DocumentFormat::Pdf) {
#ifdef AVERUNIE_HAVE_QT_PDF
        QPdfDocument document;
        if (document.load(path) != QPdfDocument::Error::None) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("Could not open the PDF for OCR"), path);
        }
        const int pageCount = document.pageCount();
        if (pageCount <= 0) {
            return fail(ErrorCode::InvalidDocument, QStringLiteral("The PDF has no pages"),
                        path);
        }
        const Result<PageRange> range = pagesSpec.trimmed().isEmpty()
            ? PageRange::parse(QStringLiteral("1-%1").arg(pageCount), pageCount)
            : PageRange::parse(pagesSpec, pageCount);
        if (!range) {
            return std::unexpected(range.error());
        }

        RenderedOcrInput input;
        input.totalPages = pageCount;
        input.rangeText = range->toString();
        input.images.reserve(range->count());
        input.pageNumbers.reserve(range->count());
        const double scale = static_cast<double>(dpi) / 72.0;
        for (const int page : range->pages()) {
            if (g_interrupted.load(std::memory_order_relaxed)) {
                return fail(QStringLiteral("Cancelled"),
                            QStringLiteral("OCR stopped before the output was written."));
            }
            const QSizeF points = document.pagePointSize(page);
            const int width =
                std::max(1, static_cast<int>(std::lround(points.width() * scale)));
            const int height =
                std::max(1, static_cast<int>(std::lround(points.height() * scale)));
            const QImage rendered = document.render(page, QSize(width, height));
            if (rendered.isNull()) {
                return fail(QStringLiteral("Could not render PDF page"),
                            QString::number(page + 1));
            }
            input.images.append(flattenForOcr(rendered));
            input.pageNumbers.append(page + 1);
        }
        return input;
#else
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("PDF input requires Qt PDF"),
                    QStringLiteral("This build was compiled without Qt PDF. Use an image "
                                   "input, or rebuild with Qt PDF."));
#endif
    }

    return fail(ErrorCode::UnsupportedFormat, QStringLiteral("Unsupported OCR input"),
                QStringLiteral("%1 is not an image or a PDF.").arg(path));
}

Result<OcrPages> recognizeImages(const RenderedOcrInput &input, const OcrOptions &options,
                                 const std::function<void(int, int)> &progress,
                                 std::stop_token token = {})
{
    OcrEngine engine;
    if (!engine.isAvailable(options.engine)) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("OCR is not available."), engine.unavailableReason());
    }

    OcrPages result;
    result.language = options.language;
    result.images = input.images;
    result.pageNumbers = input.pageNumbers;
    const int total = static_cast<int>(input.images.size());
    for (int index = 0; index < total; ++index) {
        if (g_interrupted.load(std::memory_order_relaxed) || token.stop_requested()) {
            return fail(QStringLiteral("Cancelled"),
                        QStringLiteral("OCR stopped before the output was written."));
        }
        if (progress) {
            progress(index, total);
        }
        const Result<OcrPageResult> page = engine.recognize(input.images.at(index), options);
        if (!page) {
            return std::unexpected(page.error());
        }
        result.pages.append(*page);
    }
    if (!result.pages.isEmpty()) {
        result.engineName = result.pages.first().engineName;
    }
    return result;
}

Result<OcrPages> recognizeDocument(const QString &path, const OcrOptions &options,
                                   const std::function<void(int, int)> &progress,
                                   std::stop_token token = {})
{
    const Result<RenderedOcrInput> input = loadOcrImages(path, 200, {});
    if (!input) {
        return std::unexpected(input.error());
    }
    return recognizeImages(*input, options, progress, token);
}

QByteArray ocrJson(const OcrPages &pages)
{
    QJsonObject root;
    root.insert(QStringLiteral("engine"), pages.engineName);
    root.insert(QStringLiteral("language"), pages.language);
    root.insert(QStringLiteral("dpi"), pages.dpi);

    QJsonArray array;
    QStringList emptyPages;
    for (int index = 0; index < pages.pages.size(); ++index) {
        const OcrPageResult &page = pages.pages.at(index);
        const int pageNumber = pages.pageNumbers.value(index, index + 1);
        const bool recognized = !page.text.trimmed().isEmpty() || !page.words.isEmpty();

        QJsonObject object;
        object.insert(QStringLiteral("page"), pageNumber);
        object.insert(QStringLiteral("text"), page.text);
        object.insert(QStringLiteral("meanConfidence"), page.meanConfidence);
        object.insert(QStringLiteral("language"), page.language);
        object.insert(QStringLiteral("engine"), page.engineName);
        object.insert(QStringLiteral("wordCount"), static_cast<int>(page.words.size()));
        object.insert(QStringLiteral("lineCount"), static_cast<int>(page.lines.size()));
        object.insert(QStringLiteral("recognized"), recognized);
        if (!recognized) {
            emptyPages.append(QString::number(pageNumber));
        }

        QJsonArray lines;
        for (const OcrLine &line : page.lines) {
            QJsonObject lineObject;
            lineObject.insert(QStringLiteral("text"), line.text);
            lineObject.insert(QStringLiteral("confidence"), line.confidence);
            lineObject.insert(QStringLiteral("boundingBox"), rectToJson(line.boundingBox));

            QJsonArray words;
            for (const OcrWord &word : line.words) {
                QJsonObject wordObject;
                wordObject.insert(QStringLiteral("text"), word.text);
                wordObject.insert(QStringLiteral("confidence"), word.confidence);
                wordObject.insert(QStringLiteral("boundingBox"),
                                  rectToJson(word.boundingBox));
                words.append(wordObject);
            }
            lineObject.insert(QStringLiteral("words"), words);
            lines.append(lineObject);
        }
        object.insert(QStringLiteral("lines"), lines);
        array.append(object);
    }
    root.insert(QStringLiteral("pages"), array);
    root.insert(QStringLiteral("emptyPages"), toJsonArray(emptyPages));
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QString ocrText(const OcrPages &pages)
{
    QStringList texts;
    for (const OcrPageResult &page : pages.pages) {
        texts << page.text;
    }
    QString text = texts.join(QStringLiteral("\n\n"));
    if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n'))) {
        text += QLatin1Char('\n');
    }
    return text;
}

QStringList languageCodes(const QString &language)
{
    QStringList codes;
    for (const QString &part : language.split(QLatin1Char('+'), Qt::SkipEmptyParts)) {
        const QString code = part.trimmed();
        if (!code.isEmpty() && !codes.contains(code)) {
            codes.append(code);
        }
    }
    return codes;
}

struct LanguageDataLocation
{
    QString directory;
    QStringList searched;
};

/// Resolves the directory that holds <language>.traineddata. An explicit
/// --models directory wins, then TESSDATA_PREFIX, then the portable model
/// directory. Each location is also checked with a "tessdata" child because
/// Tesseract installations use both layouts.
Result<LanguageDataLocation> resolveLanguageData(const QString &language,
                                                 const QString &requestedModels)
{
    QStringList roots;
    if (!requestedModels.trimmed().isEmpty()) {
        roots.append(QFileInfo(requestedModels).absoluteFilePath());
    } else {
        const QString prefix = qEnvironmentVariable("TESSDATA_PREFIX");
        if (!prefix.trimmed().isEmpty()) {
            roots.append(QFileInfo(prefix).absoluteFilePath());
        } else {
            AppPaths::initialize();
            roots.append(QDir(AppPaths::modelDirectory()).filePath(QStringLiteral("tesseract")));
        }
    }

    LanguageDataLocation location;
    for (const QString &root : roots) {
        for (const QString &candidate :
             {root, QDir(root).filePath(QStringLiteral("tessdata"))}) {
            if (!location.searched.contains(candidate)) {
                location.searched.append(candidate);
            }
        }
    }

    QStringList codes = languageCodes(language);
    if (codes.isEmpty()) {
        codes.append(QStringLiteral("eng"));
    }
    for (const QString &candidate : location.searched) {
        bool complete = true;
        for (const QString &code : codes) {
            if (!QFileInfo::exists(
                    QDir(candidate).filePath(code + QStringLiteral(".traineddata")))) {
                complete = false;
                break;
            }
        }
        if (complete) {
            location.directory = candidate;
            return location;
        }
    }

    QStringList expected;
    for (const QString &code : codes) {
        expected.append(code + QStringLiteral(".traineddata"));
    }
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("No OCR language data found"),
                QStringLiteral("Looked for %1 in: %2. Set TESSDATA_PREFIX or pass "
                               "--models <directory>.")
                    .arg(expected.join(QStringLiteral(", ")),
                         location.searched.join(QStringLiteral(", "))));
}

QString searchableWarningName(SearchablePdfWarningCode code)
{
    switch (code) {
    case SearchablePdfWarningCode::UnmappedText:
        return QStringLiteral("unmapped-text");
    case SearchablePdfWarningCode::UnicodeFontUnavailable:
        return QStringLiteral("unicode-font-unavailable");
    case SearchablePdfWarningCode::ValidationFailed:
        return QStringLiteral("validation-failed");
    case SearchablePdfWarningCode::ValidationSkipped:
        return QStringLiteral("validation-skipped");
    }
    return QStringLiteral("unknown");
}

CommandResult ocrCommand(const QStringList &arguments, const CliOutput &out)
{
    const QString command = QStringLiteral("ocr");
    QString error;
    const std::optional<ParsedArgs> parsed = parseOptions(
        arguments,
        QSet<QString>{QStringLiteral("language"), QStringLiteral("models"),
                      QStringLiteral("dpi"), QStringLiteral("pages"),
                      QStringLiteral("engine")},
        &error, QSet<QString>{QStringLiteral("searchable-pdf")});
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    if (parsed->positional.size() != 2) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("ocr expects <input> <output>."));
    }

    const QString input = parsed->positional.at(0);
    const QString output = parsed->positional.at(1);
    QString message;
    QString detail;
    if (!validateInputFile(input, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }
    if (!validateOutputFile(output, input, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    int dpi = 200;
    if (parsed->values.contains(QStringLiteral("dpi"))
        && (!parseInt(parsed->value(QStringLiteral("dpi")), &dpi) || dpi < 72
            || dpi > 600)) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("--dpi must be a whole number between 72 and 600."),
                       parsed->value(QStringLiteral("dpi")));
    }

    const QString language = parsed->value(QStringLiteral("language"), QStringLiteral("eng"));
    if (languageCodes(language).isEmpty()) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("--language needs a language code."),
                       QStringLiteral("For example eng, or eng+deu."));
    }

    const QString suffix = QFileInfo(output).suffix().toLower();
    const bool searchablePdf = parsed->flags.contains(QStringLiteral("searchable-pdf"))
        || suffix == QStringLiteral("pdf");

    OcrEngineKind engine = OcrEngineKind::Automatic;
    const QString engineName = parsed->value(QStringLiteral("engine")).trimmed().toLower();
    if (!engineName.isEmpty() && engineName != QStringLiteral("automatic")) {
        if (engineName == QStringLiteral("onnx")) {
            engine = OcrEngineKind::Onnx;
        } else if (engineName == QStringLiteral("tesseract")) {
            engine = OcrEngineKind::Tesseract;
        } else {
            return failure(command, ExitCode::Usage,
                           QStringLiteral("--engine must be automatic, tesseract, or onnx."),
                           engineName);
        }
    }

    // The ONNX provider uses its own model pack, so Tesseract language data is
    // only resolved when the selected engine can use it.
    QString languageDirectory;
    if (engine != OcrEngineKind::Onnx) {
        const Result<LanguageDataLocation> languageData =
            resolveLanguageData(language, parsed->value(QStringLiteral("models")));
        if (!languageData) {
            return failure(command, ExitCode::Unsupported, languageData.error().message,
                           languageData.error().detail, languageData.error().code);
        }
        // OcrEngine reads TESSDATA_PREFIX directly, so point it at what was found.
        languageDirectory = languageData->directory;
        qputenv("TESSDATA_PREFIX", languageDirectory.toUtf8());
    }

    const Result<RenderedOcrInput> rendered =
        loadOcrImages(input, dpi, parsed->value(QStringLiteral("pages")));
    if (!rendered) {
        return fromError(command, rendered.error());
    }

    out.progress(QStringLiteral("Recognizing %1 page(s) at %2 dpi (%3)...")
                     .arg(rendered->images.size())
                     .arg(dpi)
                     .arg(language));

    OcrOptions options;
    options.language = language;
    options.engine = engine;
    const Result<OcrPages> pages = recognizeImages(
        *rendered, options, [&out](int index, int total) {
            out.progress(QStringLiteral("OCR page %1 of %2").arg(index + 1).arg(total));
        });

    if (g_interrupted.load(std::memory_order_relaxed)) {
        return interrupted(command);
    }
    if (!pages) {
        return fromError(command, pages.error());
    }
    OcrPages recognized = *pages;
    recognized.dpi = dpi;

    QStringList emptyPages;
    QJsonArray pageDetails;
    int words = 0;
    int characters = 0;
    double confidenceSum = 0.0;
    int confidenceWords = 0;
    for (int index = 0; index < recognized.pages.size(); ++index) {
        const OcrPageResult &page = recognized.pages.at(index);
        const int pageNumber = recognized.pageNumbers.value(index, index + 1);
        const bool hasText = !page.text.trimmed().isEmpty() || !page.words.isEmpty();
        if (!hasText) {
            emptyPages.append(QString::number(pageNumber));
        }
        words += static_cast<int>(page.words.size());
        characters += static_cast<int>(page.text.size());
        confidenceSum += page.meanConfidence * page.words.size();
        confidenceWords += static_cast<int>(page.words.size());

        QJsonObject entry;
        entry.insert(QStringLiteral("page"), pageNumber);
        entry.insert(QStringLiteral("words"), static_cast<int>(page.words.size()));
        entry.insert(QStringLiteral("lines"), static_cast<int>(page.lines.size()));
        entry.insert(QStringLiteral("confidence"), page.meanConfidence);
        entry.insert(QStringLiteral("engine"), page.engineName);
        entry.insert(QStringLiteral("recognized"), hasText);
        pageDetails.append(entry);
    }
    const double meanConfidence =
        confidenceWords > 0 ? confidenceSum / confidenceWords : 0.0;

    QJsonObject json;
    json.insert(QStringLiteral("input"), input);
    json.insert(QStringLiteral("output"), QFileInfo(output).absoluteFilePath());
    json.insert(QStringLiteral("pages"), static_cast<int>(recognized.pages.size()));
    json.insert(QStringLiteral("pageRange"), rendered->rangeText);
    json.insert(QStringLiteral("language"), recognized.language);
    json.insert(QStringLiteral("models"), languageDirectory);
    json.insert(QStringLiteral("dpi"), dpi);
    json.insert(QStringLiteral("engine"), recognized.engineName);
    json.insert(QStringLiteral("words"), words);
    json.insert(QStringLiteral("characters"), characters);
    json.insert(QStringLiteral("meanConfidence"), meanConfidence);
    json.insert(QStringLiteral("emptyPages"), toJsonArray(emptyPages));
    json.insert(QStringLiteral("pageDetails"), pageDetails);
    json.insert(QStringLiteral("searchablePdf"), searchablePdf);

    QStringList summary;
    ExitCode exitCode = ExitCode::Success;

    if (searchablePdf) {
        QVector<SearchablePdfWriter::PageInput> writerPages;
        writerPages.reserve(recognized.pages.size());
        for (int index = 0; index < recognized.pages.size(); ++index) {
            writerPages.append(SearchablePdfWriter::PageInput{
                recognized.images.value(index), recognized.pages.at(index)});
        }
        SearchablePdfWriter::Options writerOptions;
        writerOptions.title = QFileInfo(input).completeBaseName();
        const Result<SearchablePdfResult> written =
            SearchablePdfWriter::write(output, writerPages, writerOptions);
        if (!written) {
            return fromError(command, written.error());
        }

        QJsonObject validation;
        validation.insert(QStringLiteral("performed"), written->validation.performed);
        validation.insert(QStringLiteral("opened"), written->validation.opened);
        validation.insert(QStringLiteral("pageCountMatches"),
                          written->validation.pageCountMatches);
        validation.insert(QStringLiteral("textExtractionMatches"),
                          written->validation.textExtractionMatches);
        validation.insert(QStringLiteral("pages"), written->validation.actualPageCount);
        validation.insert(QStringLiteral("missingSamples"),
                          toJsonArray(written->validation.missingSamples));
        json.insert(QStringLiteral("outputValidation"), validation);
        json.insert(QStringLiteral("placedWords"), written->placedWords);
        json.insert(QStringLiteral("unmappedWords"), written->unmappedWords);

        QJsonArray warnings;
        for (const SearchablePdfWarning &warning : written->warnings) {
            QJsonObject entry;
            entry.insert(QStringLiteral("code"), searchableWarningName(warning.code));
            entry.insert(QStringLiteral("message"), warning.message);
            entry.insert(QStringLiteral("detail"), warning.detail);
            warnings.append(entry);
        }
        json.insert(QStringLiteral("warnings"), warnings);

        summary << QStringLiteral("OCR wrote %1 page(s) to %2 as a searchable PDF.")
                       .arg(static_cast<int>(recognized.pages.size()))
                       .arg(QFileInfo(output).absoluteFilePath());
        summary << QStringLiteral("Text layer: %1 word(s) placed, %2 unmapped.")
                       .arg(written->placedWords)
                       .arg(written->unmappedWords);
        if (written->validation.performed) {
            const bool valid = written->validation.opened
                && written->validation.pageCountMatches
                && written->validation.textExtractionMatches;
            if (valid) {
                summary << QStringLiteral("Output validation passed: the PDF reopens and its "
                                          "text is extractable.");
            } else {
                exitCode = ExitCode::Processing;
                summary << QStringLiteral(
                               "Output validation failed: reopened=%1, page count match=%2, "
                               "text extraction match=%3.")
                               .arg(written->validation.opened ? QStringLiteral("yes")
                                                               : QStringLiteral("no"),
                                    written->validation.pageCountMatches
                                        ? QStringLiteral("yes")
                                        : QStringLiteral("no"),
                                    written->validation.textExtractionMatches
                                        ? QStringLiteral("yes")
                                        : QStringLiteral("no"));
                if (!written->validation.missingSamples.isEmpty()) {
                    summary << QStringLiteral("Missing text samples: %1")
                                   .arg(written->validation.missingSamples.join(
                                       QStringLiteral(", ")));
                }
            }
        } else {
            summary << QStringLiteral(
                "Output validation was skipped because this build has no PDF reader.");
        }
        for (const SearchablePdfWarning &warning : written->warnings) {
            summary << QStringLiteral("Warning: %1 %2").arg(warning.message, warning.detail);
        }
    } else {
        const QByteArray bytes = suffix == QStringLiteral("json")
            ? ocrJson(recognized)
            : ocrText(recognized).toUtf8();
        if (const Status written = writeBytes(output, bytes); !written) {
            return fromError(command, written.error());
        }
        summary << QStringLiteral("OCR wrote %1 page(s) to %2 (%3 characters).")
                       .arg(static_cast<int>(recognized.pages.size()))
                       .arg(QFileInfo(output).absoluteFilePath())
                       .arg(characters);
    }

    if (!emptyPages.isEmpty()) {
        summary << QStringLiteral("No text was recognized on page(s): %1.")
                       .arg(emptyPages.join(QStringLiteral(", ")));
    }

    return makeResult(command, exitCode, json, summary.join(QLatin1Char('\n')));
}

// ---------------------------------------------------------------------------
// batch
// ---------------------------------------------------------------------------

struct BatchConfigItem
{
    QString input;
    QString output;
    QString operation;
    QJsonObject options;
};

struct BatchConfig
{
    int concurrency = 1;
    int maxRetries = 0;
    int delayMs = 0;
    QVector<BatchConfigItem> items;
};

QSet<QString> batchOperations()
{
    return {QStringLiteral("text"),   QStringLiteral("export"),
            QStringLiteral("accessibility"), QStringLiteral("compress"),
            QStringLiteral("split"),  QStringLiteral("extract"),
            QStringLiteral("rotate"), QStringLiteral("ocr")};
}

std::optional<BatchConfig> parseBatchConfig(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Could not read the batch configuration: %1")
                     .arg(file.errorString());
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        *error = QStringLiteral("Invalid batch configuration JSON: %1")
                     .arg(parseError.errorString());
        return std::nullopt;
    }
    if (!document.isObject()) {
        *error = QStringLiteral("The batch configuration must be a JSON object.");
        return std::nullopt;
    }

    const QJsonObject root = document.object();
    BatchConfig config;
    config.concurrency = std::clamp(root.value(QStringLiteral("concurrency")).toInt(1), 1, 64);
    const QJsonObject retry = root.value(QStringLiteral("retry")).toObject();
    config.maxRetries = std::max(0, retry.value(QStringLiteral("maxRetries")).toInt(0));
    config.delayMs = std::max(0, retry.value(QStringLiteral("delayMs")).toInt(0));

    int index = 0;
    const QJsonArray items = root.value(QStringLiteral("items")).toArray();
    for (const QJsonValue &value : items) {
        ++index;
        const QJsonObject object = value.toObject();
        BatchConfigItem item;
        item.input = object.value(QStringLiteral("input")).toString();
        if (item.input.isEmpty()) {
            item.input = object.value(QStringLiteral("inputPath")).toString();
        }
        item.output = object.value(QStringLiteral("output")).toString();
        if (item.output.isEmpty()) {
            item.output = object.value(QStringLiteral("outputPath")).toString();
        }
        item.operation = object.value(QStringLiteral("operation")).toString();
        if (item.operation.isEmpty()) {
            item.operation = object.value(QStringLiteral("operationId")).toString();
        }
        item.options = object.value(QStringLiteral("options")).toObject();
        if (item.input.isEmpty()) {
            *error = QStringLiteral("Batch item %1 has no input path.").arg(index);
            return std::nullopt;
        }
        if (item.operation.isEmpty()) {
            *error = QStringLiteral("Batch item %1 has no operation.").arg(index);
            return std::nullopt;
        }
        config.items.append(item);
    }

    if (config.items.isEmpty()) {
        *error = QStringLiteral("The batch configuration has no items.");
        return std::nullopt;
    }
    return config;
}

Result<QString> runBatchItem(const BatchItem &item, const QJsonObject &options,
                             const BatchScheduler::ProgressCallback &progress,
                             std::stop_token token)
{
    const QString operation = item.operationId.trimmed().toLower();
    const QString input = item.inputPath;
    QString output = item.outputPath;

    auto checkCancelled = [&token]() -> Status {
        if (token.stop_requested()) {
            return fail(QStringLiteral("Cancelled"),
                        QStringLiteral("The batch was cancelled."));
        }
        return {};
    };

    if (operation == QStringLiteral("text")) {
        if (output.isEmpty()) {
            output = defaultOutputPath(input, QStringLiteral("txt"));
        }
        if (const Status cancelled = checkCancelled(); !cancelled) {
            return std::unexpected(cancelled.error());
        }
        const Result<Document> document = loadDocument(input);
        if (!document) {
            return std::unexpected(document.error());
        }
        if (const Status written = writeTextFile(output, document->plainText()); !written) {
            return std::unexpected(written.error());
        }
        progress(100);
        return output;
    }

    if (operation == QStringLiteral("export")) {
        ExportFormat format = ExportFormat::PlainText;
        const QString formatName = options.value(QStringLiteral("format")).toString();
        if (!formatName.isEmpty()) {
            const std::optional<ExportFormat> parsed = exportFormatFromName(formatName);
            if (!parsed) {
                return fail(ErrorCode::UnsupportedFormat,
                            QStringLiteral("Unknown export format"), formatName);
            }
            format = *parsed;
        } else if (const std::optional<ExportFormat> parsed =
                       exportFormatFromSuffix(QFileInfo(output).suffix())) {
            format = *parsed;
        }
        if (output.isEmpty()) {
            output = defaultOutputPath(input, DocumentExporter::defaultExtension(format));
        }
        if (const Status cancelled = checkCancelled(); !cancelled) {
            return std::unexpected(cancelled.error());
        }
        const Result<Document> document = loadDocument(input);
        if (!document) {
            return std::unexpected(document.error());
        }
        DocumentExporter exporter;
        const ExportResult result = exporter.exportDocument(*document, format, output);
        if (!result.succeeded()) {
            return fail(QStringLiteral("Export failed"),
                        result.validation.failures.join(QStringLiteral("; ")));
        }
        progress(100);
        return output;
    }

    if (operation == QStringLiteral("accessibility")) {
        if (output.isEmpty()) {
            output = defaultOutputPath(input, QStringLiteral("accessibility.json"));
        }
        if (const Status cancelled = checkCancelled(); !cancelled) {
            return std::unexpected(cancelled.error());
        }
        const Result<Document> document = loadDocument(input);
        if (!document) {
            return std::unexpected(document.error());
        }
        AccessibilityEngine engine;
        const QVector<AccessibilityFinding> findings = engine.evaluate(*document);
        QJsonObject json;
        json.insert(QStringLiteral("input"), input);
        json.insert(QStringLiteral("findings"), findingsToJsonArray(findings));
        json.insert(QStringLiteral("summary"), accessibilitySummary(findings));
        if (const Status written =
                writeBytes(output, QJsonDocument(json).toJson(QJsonDocument::Indented));
            !written) {
            return std::unexpected(written.error());
        }
        progress(100);
        return output;
    }

    if (operation == QStringLiteral("compress")) {
        if (output.isEmpty()) {
            return fail(QStringLiteral("No output path"),
                        QStringLiteral("Compression needs an output path."));
        }
        const std::optional<CompressionPreset> preset =
            compressionPresetFromName(options.value(QStringLiteral("preset")).toString());
        if (!preset) {
            return fail(ErrorCode::UnsupportedFormat,
                        QStringLiteral("Unknown compression preset"),
                        options.value(QStringLiteral("preset")).toString());
        }
        const CompressionSettings settings = CompressionSettings::forPreset(*preset);
        CompressionRequest request;
        request.inputPath = input;
        request.outputPath = output;
        request.settings = settings;
        if (settings.backend() == CompressionBackend::Ghostscript) {
            request.ghostscriptExecutable = PdfCompressor::findGhostscript();
        }
        if (const Status valid = request.validate(); !valid) {
            return std::unexpected(valid.error());
        }
        if (settings.backend() == CompressionBackend::QpdfWriter
            && !PdfCompressor::isQpdfAvailable()) {
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("PDF compression is not available"),
                        QStringLiteral("This build was compiled without qpdf."));
        }
        if (settings.backend() == CompressionBackend::Ghostscript
            && (request.ghostscriptExecutable.isEmpty()
                || !PdfCompressor::isGhostscriptAvailable(
                    request.ghostscriptExecutable))) {
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("Ghostscript is required for this preset"),
                        QStringLiteral("Install Ghostscript or use a qpdf preset."));
        }

        PdfCompressor compressor;
        const Result<CompressionReport> outcome = runCancelable(
            compressor, [&compressor, &request] { return compressor.compress(request); },
            &token);
        if (!outcome) {
            return std::unexpected(outcome.error());
        }
        if (!outcome->succeeded()) {
            return fail(QStringLiteral("Compression did not produce a valid PDF"),
                        outcome->validation.summary());
        }
        progress(100);
        return output;
    }

    if (operation == QStringLiteral("split")) {
        if (output.isEmpty()) {
            return fail(QStringLiteral("No output folder"),
                        QStringLiteral("Splitting needs an output folder."));
        }
        if (!PdfOperations::isAvailable()) {
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("PDF page operations are not available"),
                        PdfOperations::unavailableReason());
        }
        SplitRequest request;
        request.inputPath = input;
        request.outputDirectory = output;
        request.pagesPerFile =
            std::max(1, options.value(QStringLiteral("pagesPerFile")).toInt(1));
        if (const Status valid = request.validate(); !valid) {
            return std::unexpected(valid.error());
        }
        PdfOperations operations;
        const Result<QStringList> outcome = runCancelable(
            operations, [&operations, &request] { return operations.split(request); },
            &token);
        if (!outcome) {
            return std::unexpected(outcome.error());
        }
        progress(100);
        return output;
    }

    if (operation == QStringLiteral("extract") || operation == QStringLiteral("rotate")) {
        if (output.isEmpty()) {
            return fail(QStringLiteral("No output path"),
                        QStringLiteral("This operation needs an output path."));
        }
        if (!PdfOperations::isAvailable()) {
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("PDF page operations are not available"),
                        PdfOperations::unavailableReason());
        }
        const Result<int> pageCount = PdfOperations::pageCount(input);
        if (!pageCount) {
            return std::unexpected(pageCount.error());
        }
        const Result<PageRange> range = PageRange::parse(
            options.value(QStringLiteral("pages")).toString(), *pageCount);
        if (!range) {
            return std::unexpected(range.error());
        }

        PdfOperations operations;
        if (operation == QStringLiteral("extract")) {
            ExtractRequest request;
            request.inputPath = input;
            request.outputPath = output;
            request.range = *range;
            if (const Status valid = request.validate(); !valid) {
                return std::unexpected(valid.error());
            }
            const Status outcome = runCancelable(
                operations,
                [&operations, &request] { return operations.extract(request); }, &token);
            if (!outcome) {
                return std::unexpected(outcome.error());
            }
        } else {
            RotateRequest request;
            request.inputPath = input;
            request.outputPath = output;
            request.range = *range;
            request.degrees = options.value(QStringLiteral("degrees")).toInt(90);
            if (const Status valid = request.validate(); !valid) {
                return std::unexpected(valid.error());
            }
            const Status outcome = runCancelable(
                operations,
                [&operations, &request] { return operations.rotate(request); }, &token);
            if (!outcome) {
                return std::unexpected(outcome.error());
            }
        }
        progress(100);
        return output;
    }

    if (operation == QStringLiteral("ocr")) {
        if (output.isEmpty()) {
            output = defaultOutputPath(input, QStringLiteral("txt"));
        }
        const QString suffix = QFileInfo(output).suffix().toLower();
        if (suffix == QStringLiteral("pdf")) {
            return fail(ErrorCode::UnsupportedFormat,
                        QStringLiteral("Searchable PDF output is not implemented"),
                        QStringLiteral("Write OCR output to .txt, .md, or .json."));
        }
        OcrOptions ocrOptions;
        ocrOptions.language =
            options.value(QStringLiteral("language")).toString(QStringLiteral("eng"));
        const Result<OcrPages> pages = recognizeDocument(
            input, ocrOptions,
            [&progress](int index, int total) {
                progress(total > 0 ? (index * 100) / total : 0);
            },
            token);
        if (!pages) {
            return std::unexpected(pages.error());
        }
        const QByteArray bytes =
            suffix == QStringLiteral("json") ? ocrJson(*pages) : ocrText(*pages).toUtf8();
        if (const Status written = writeBytes(output, bytes); !written) {
            return std::unexpected(written.error());
        }
        progress(100);
        return output;
    }

    return fail(ErrorCode::UnsupportedFormat,
                QStringLiteral("Unsupported batch operation"), operation);
}

CommandResult batchCommand(const QStringList &arguments, const CliOutput &out)
{
    const QString command = QStringLiteral("batch");
    QString error;
    const std::optional<ParsedArgs> parsed =
        parseOptions(arguments, QSet<QString>{QStringLiteral("config")}, &error);
    if (!parsed) {
        return failure(command, ExitCode::Usage, error);
    }
    const QString configPath = parsed->value(QStringLiteral("config"));
    if (configPath.isEmpty()) {
        return failure(command, ExitCode::Usage, QStringLiteral("batch requires --config."));
    }

    QString message;
    QString detail;
    if (!validateInputFile(configPath, &message, &detail)) {
        return failure(command, ExitCode::Usage, message, detail);
    }

    const std::optional<BatchConfig> config = parseBatchConfig(configPath, &error);
    if (!config) {
        return failure(command, ExitCode::Usage, error);
    }

    const QSet<QString> operations = batchOperations();
    for (const BatchConfigItem &item : config->items) {
        if (!validateInputFile(item.input, &message, &detail)) {
            return failure(command, ExitCode::Usage, message, detail);
        }
        const QString operation = item.operation.trimmed().toLower();
        if (!operations.contains(operation)) {
            return failure(command, ExitCode::Usage,
                           QStringLiteral("Unsupported batch operation: %1")
                               .arg(item.operation),
                           QStringLiteral("Use text, export, accessibility, compress, "
                                          "split, extract, rotate, or ocr."));
        }
        const bool needsOutput = operation == QStringLiteral("compress")
            || operation == QStringLiteral("split") || operation == QStringLiteral("extract")
            || operation == QStringLiteral("rotate");
        if (needsOutput && item.output.isEmpty()) {
            return failure(command, ExitCode::Usage,
                           QStringLiteral("Batch item %1 needs an output path.")
                               .arg(item.input));
        }
        if (!item.output.isEmpty()) {
            if (operation == QStringLiteral("split")) {
                if (!validateOutputDirectory(item.output, &message, &detail)) {
                    return failure(command, ExitCode::Usage, message, detail);
                }
            } else if (!validateOutputFile(item.output, item.input, &message, &detail)) {
                return failure(command, ExitCode::Usage, message, detail);
            }
        }
    }

    BatchQueue queue;
    QHash<QString, QJsonObject> optionsById;
    for (const BatchConfigItem &item : config->items) {
        const QString id = queue.addFile(item.input, item.operation, item.output);
        if (id.isEmpty()) {
            out.progress(QStringLiteral("Skipped duplicate or missing: %1").arg(item.input));
            continue;
        }
        optionsById.insert(id, item.options);
    }
    if (queue.isEmpty()) {
        return failure(command, ExitCode::Usage,
                       QStringLiteral("No batch items were queued."));
    }

    BatchScheduler scheduler(&queue);
    scheduler.setConcurrency(config->concurrency);
    BatchScheduler::RetryPolicy retry;
    retry.maxRetries = config->maxRetries;
    retry.delayMs = config->delayMs;
    scheduler.setRetryPolicy(retry);
    scheduler.setProcessor(
        [optionsById](BatchItem &item, BatchScheduler::ProgressCallback progress,
                      std::stop_token token) {
            return runBatchItem(item, optionsById.value(item.id), progress, token);
        });

    QObject::connect(&scheduler, &BatchScheduler::itemStarted, &scheduler,
                     [&queue, &out](const QString &id) {
                         const std::optional<BatchItem> item = queue.item(id);
                         out.progress(QStringLiteral("Started: %1")
                                          .arg(item ? item->inputPath : id));
                     });
    QObject::connect(&scheduler, &BatchScheduler::itemFinished, &scheduler,
                     [&queue, &out](const QString &id, BatchStatus status) {
                         const std::optional<BatchItem> item = queue.item(id);
                         out.progress(QStringLiteral("%1: %2")
                                          .arg(batchStatusToString(status),
                                               item ? item->inputPath : id));
                     });
    QObject::connect(&scheduler, &BatchScheduler::progress, &scheduler,
                     [&out](int completed, int total) {
                         out.progress(QStringLiteral("Progress: %1/%2")
                                          .arg(completed)
                                          .arg(total));
                     });

    QEventLoop loop;
    QObject::connect(&scheduler, &BatchScheduler::finished, &loop,
                     [&loop](bool) { loop.quit(); });

    QTimer interruptTimer;
    QObject::connect(&interruptTimer, &QTimer::timeout, &scheduler, [&scheduler]() {
        if (g_interrupted.load(std::memory_order_relaxed)) {
            scheduler.cancel();
        }
    });
    interruptTimer.start(100);

    scheduler.start();
    loop.exec();
    interruptTimer.stop();

    const BatchReport report = BatchReport::aggregate(queue.items());
    ExitCode exitCode = ExitCode::Success;
    if (scheduler.isCancelled() || g_interrupted.load(std::memory_order_relaxed)) {
        exitCode = ExitCode::Interrupted;
    } else if (report.failed > 0) {
        exitCode = ExitCode::Processing;
    }

    return makeResult(command, exitCode, report.toJson(), report.toMarkdown());
}

} // namespace

// ---------------------------------------------------------------------------
// Help and dispatch
// ---------------------------------------------------------------------------

QString helpText()
{
    QStringList lines;
    lines << QStringLiteral("averunie-cli - headless document inspection and processing");
    lines << QString();
    lines << QStringLiteral("Usage: averunie-cli <command> [options]");
    lines << QString();
    lines << QStringLiteral("Commands:");
    lines << QStringLiteral("  inspect <file> [--json]");
    lines << QStringLiteral("  text <file> [--output path] [--json]");
    lines << QStringLiteral(
        "  export <file> --format txt|md|html|csv|json|pdf|epub|docx --output path [--json]");
    lines << QStringLiteral("  accessibility check <file> [--json]");
    lines << QStringLiteral(
        "  pdf compress <input> <output> --preset lossless|balanced|small|maximum "
        "[--json]");
    lines << QStringLiteral(
        "  pdf split <input> <output-folder> [--pages-per-file N] [--json]");
    lines << QStringLiteral("  pdf extract <input> <output> --pages 1-3,7 [--json]");
    lines << QStringLiteral("  pdf merge <input...> <output> [--json]");
    lines << QStringLiteral(
        "  pdf rotate <input> <output> --pages 1-3 [--degrees 90] [--json]");
    lines << QStringLiteral(
        "  ocr <input> <output> --language eng [--engine automatic|tesseract|onnx]");
    lines << QStringLiteral(
        "      [--searchable-pdf] [--models directory] [--dpi 200] [--pages 1-3,7] [--json]");
    lines << QStringLiteral(
        "      output for a searchable PDF; language data is read from --models,");
    lines << QStringLiteral("      TESSDATA_PREFIX, or the model directory)");
    lines << QStringLiteral("  batch --config batch.json [--json]");
    lines << QString();
    lines << QStringLiteral("Global options:");
    lines << QStringLiteral("  -h, --help       Show this help.");
    lines << QStringLiteral("  -v, --version    Show the version.");
    lines << QStringLiteral(
        "  --json           Emit machine-readable JSON on standard output.");
    lines << QString();
    lines << QStringLiteral(
        "Batch configuration: {\"concurrency\": 1, \"items\": [{\"input\": \"a.pdf\", "
        "\"output\": \"a.txt\", \"operation\": \"text\", \"options\": {}}]}");
    lines << QString();
    lines << QStringLiteral("Exit codes:");
    lines << QStringLiteral(
        "  0 success, 1 usage error, 2 processing failure, 3 unsupported, "
        "130 interrupted");
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

int dispatch(const QStringList &arguments)
{
    InterruptScope interruptScope;
    const CliOutput out(arguments.contains(QStringLiteral("--json")));

    if (arguments.isEmpty()) {
        writeStderr(helpText());
        return static_cast<int>(ExitCode::Usage);
    }

    const QString first = arguments.first();
    if (first == QStringLiteral("--help") || first == QStringLiteral("-h")) {
        writeStdout(helpText());
        return static_cast<int>(ExitCode::Success);
    }
    if (first == QStringLiteral("--version") || first == QStringLiteral("-v")) {
        writeStdout(QStringLiteral("averunie-cli %1\n")
                        .arg(QCoreApplication::applicationVersion()));
        return static_cast<int>(ExitCode::Success);
    }

    const QStringList rest = arguments.mid(1);
    CommandResult result;
    if (first == QStringLiteral("inspect")) {
        result = inspectCommand(rest);
    } else if (first == QStringLiteral("text")) {
        result = textCommand(rest);
    } else if (first == QStringLiteral("export")) {
        result = exportCommand(rest);
    } else if (first == QStringLiteral("accessibility")) {
        result = accessibilityCommand(rest);
    } else if (first == QStringLiteral("pdf")) {
        result = pdfCommand(rest, out);
    } else if (first == QStringLiteral("ocr")) {
        result = ocrCommand(rest, out);
    } else if (first == QStringLiteral("batch")) {
        result = batchCommand(rest, out);
    } else {
        result = failure(first, ExitCode::Usage,
                         QStringLiteral("Unknown command: %1").arg(first),
                         QStringLiteral("Run averunie-cli --help."));
    }

    out.writeResult(result);
    return static_cast<int>(result.exitCode);
}

} // namespace averunie::cli
