#include "LibreOfficeConverter.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>

#include "core/services/SettingsService.h"
#include "storage/filesystem/AppPaths.h"

namespace averunie {
namespace {

constexpr int kStartTimeoutMs = 5'000;
constexpr int kTerminateTimeoutMs = 3'000;
constexpr int kMaximumCapturedOutput = 64 * 1024;
constexpr int kMaximumDiagnosticLength = 2'000;

std::unexpected<Error> canceled()
{
    return fail(QStringLiteral("Conversion canceled"),
                QStringLiteral("The LibreOffice process was stopped and no output was written."));
}

QString sanitizedDiagnostics(const QByteArray &bytes)
{
    QByteArray captured = bytes;
    if (captured.size() > kMaximumCapturedOutput) {
        captured = captured.right(kMaximumCapturedOutput);
    }
    QString text = QString::fromLocal8Bit(captured);
    text.remove(QChar::Null);
    text.replace(QLatin1Char('\r'), QLatin1Char(' '));
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    text.replace(QLatin1Char('\t'), QLatin1Char(' '));
    while (text.contains(QStringLiteral("  "))) {
        text.replace(QStringLiteral("  "), QStringLiteral(" "));
    }
    return text.trimmed().left(kMaximumDiagnosticLength);
}

} // namespace

LibreOfficeConverter::LibreOfficeConverter(QString executablePath)
    : m_executablePath(executablePath.trimmed())
{
}

LibreOfficeConverter::LibreOfficeConverter(const SettingsService &settings)
{
    loadFromSettings(settings);
}

void LibreOfficeConverter::setExecutablePath(QString executablePath)
{
    m_executablePath = executablePath.trimmed();
}

void LibreOfficeConverter::loadFromSettings(const SettingsService &settings)
{
    m_executablePath =
        settings.stringValue(QLatin1String(SettingsService::kLibreOfficePath)).trimmed();
}

bool LibreOfficeConverter::isAvailable() const
{
    if (m_executablePath.isEmpty()) {
        return false;
    }
    const QFileInfo info(m_executablePath);
    return info.exists() && info.isFile();
}

QStringList LibreOfficeConverter::conversionArguments(const QString &inputPath,
                                                      const QString &outputDirectory,
                                                      const QString &profileDirectory)
{
    const QString profileUrl = QUrl::fromLocalFile(profileDirectory).toString();
    return {
        QStringLiteral("--headless"),
        QStringLiteral("--invisible"),
        QStringLiteral("--nodefault"),
        QStringLiteral("--nolockcheck"),
        QStringLiteral("--nologo"),
        QStringLiteral("--norestore"),
        QStringLiteral("--convert-to"),
        QStringLiteral("pdf"),
        QStringLiteral("--outdir"),
        outputDirectory,
        QStringLiteral("-env:UserInstallation=%1").arg(profileUrl),
        inputPath,
    };
}

Status LibreOfficeConverter::validatePdfOutput(const QString &pdfPath)
{
    if (pdfPath.isEmpty()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("The converted PDF path is empty"));
    }
    const QFileInfo info(pdfPath);
    if (!info.exists() || !info.isFile()) {
        return fail(ErrorCode::FileNotFound,
                    QStringLiteral("LibreOffice did not produce the expected PDF"), pdfPath);
    }
    if (info.size() <= 0) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The converted PDF is empty"),
                    pdfPath);
    }
    return {};
}

int LibreOfficeConverter::normalizedTimeoutMs(int requested)
{
    if (requested <= 0) {
        return LibreOfficeConversionOptions::kDefaultTimeoutMs;
    }
    return std::clamp(requested, LibreOfficeConversionOptions::kMinimumTimeoutMs,
                      LibreOfficeConversionOptions::kMaximumTimeoutMs);
}

Result<QString> LibreOfficeConverter::convertToPdf(const QString &inputPath,
                                                   const QString &outputPath,
                                                   const LibreOfficeConversionOptions &options) const
{
    if (options.cancelRequested != nullptr && options.cancelRequested->load()) {
        return canceled();
    }

    if (m_executablePath.isEmpty()) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("LibreOffice is not configured"),
                    QStringLiteral("Choose the LibreOffice executable in Settings before "
                                   "rendering Office documents."));
    }
    const QFileInfo executableInfo(m_executablePath);
    if (!executableInfo.exists() || !executableInfo.isFile()) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("The configured LibreOffice executable was not found"),
                    m_executablePath);
    }

    const QFileInfo inputInfo(inputPath);
    if (!inputInfo.exists() || !inputInfo.isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("The Office document was not found"),
                    inputPath);
    }
    if (inputInfo.size() <= 0) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The Office document is empty"),
                    inputPath);
    }

    if (outputPath.isEmpty()) {
        return fail(QStringLiteral("No output path was provided"));
    }
    const QFileInfo outputInfo(outputPath);
    if (outputInfo.isDir()) {
        return fail(QStringLiteral("The output path is a directory"), outputPath);
    }
    if (outputInfo.absoluteFilePath() == inputInfo.absoluteFilePath()) {
        return fail(QStringLiteral("The output would overwrite the source document"), outputPath);
    }
    if (!QDir().mkpath(outputInfo.absolutePath())) {
        return fail(QStringLiteral("Could not create the output directory"),
                    outputInfo.absolutePath());
    }

    const QString temporaryRoot = AppPaths::temporaryDirectory();
    if (temporaryRoot.isEmpty()) {
        return fail(QStringLiteral("The application temporary directory is not available"));
    }
    QTemporaryDir workDirectory(QDir(temporaryRoot).filePath(QStringLiteral("libreoffice-XXXXXX")));
    if (!workDirectory.isValid()) {
        return fail(QStringLiteral("Could not create a temporary directory"),
                    workDirectory.errorString());
    }

    const QString profileDirectory = workDirectory.filePath(QStringLiteral("profile"));
    const QString conversionDirectory = workDirectory.filePath(QStringLiteral("output"));
    if (!QDir().mkpath(profileDirectory) || !QDir().mkpath(conversionDirectory)) {
        return fail(QStringLiteral("Could not prepare the temporary LibreOffice profile"));
    }

    // Work on a copy so LibreOffice never creates lock files beside the user's document.
    const QString workingInput = workDirectory.filePath(inputInfo.fileName());
    if (!QFile::copy(inputInfo.absoluteFilePath(), workingInput)) {
        return fail(QStringLiteral("Could not copy the document into the temporary workspace"),
                    inputPath);
    }

    const QStringList arguments =
        conversionArguments(workingInput, conversionDirectory, profileDirectory);

    QProcess process;
    process.setProgram(m_executablePath);
    process.setArguments(arguments);
    process.setWorkingDirectory(conversionDirectory);
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start();

    if (!process.waitForStarted(kStartTimeoutMs)) {
        return fail(ErrorCode::ExternalToolUnavailable, QStringLiteral("LibreOffice did not start"),
                    process.errorString());
    }

    const int timeoutMs = normalizedTimeoutMs(options.timeoutMs);
    QElapsedTimer timer;
    timer.start();
    QByteArray diagnostics;
    bool canceledByUser = false;
    bool timedOut = false;
    while (process.state() != QProcess::NotRunning) {
        if (options.cancelRequested != nullptr && options.cancelRequested->load()) {
            canceledByUser = true;
            break;
        }
        if (timer.elapsed() >= timeoutMs) {
            timedOut = true;
            break;
        }
        process.waitForFinished(100);
        diagnostics += process.readAllStandardError();
        process.readAllStandardOutput();
        if (diagnostics.size() > kMaximumCapturedOutput) {
            diagnostics = diagnostics.right(kMaximumCapturedOutput);
        }
    }

    if (canceledByUser || timedOut) {
        process.kill();
        process.waitForFinished(kTerminateTimeoutMs);
        if (canceledByUser) {
            return canceled();
        }
        return fail(ErrorCode::ResourceLimit, QStringLiteral("LibreOffice conversion timed out"),
                    QStringLiteral("The process was stopped after %1 ms.").arg(timeoutMs));
    }

    diagnostics += process.readAllStandardError();
    const QString diagnosticText = sanitizedDiagnostics(diagnostics);
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        return fail(QStringLiteral("LibreOffice failed to convert the document"),
                    diagnosticText.isEmpty() ? QStringLiteral("Exit code %1.").arg(process.exitCode())
                                             : diagnosticText);
    }

    const QString producedPdf = QDir(conversionDirectory)
        .filePath(inputInfo.completeBaseName() + QStringLiteral(".pdf"));
    if (const Status validation = validatePdfOutput(producedPdf); !validation) {
        return std::unexpected(validation.error());
    }

    // Rename is atomic on one volume; copy covers the cross-volume case.
    if (QFileInfo::exists(outputPath) && !QFile::remove(outputPath)) {
        return fail(QStringLiteral("Could not replace the existing output file"), outputPath);
    }
    if (!QFile::rename(producedPdf, outputPath)) {
        if (!QFile::copy(producedPdf, outputPath)) {
            return fail(QStringLiteral("Could not move the converted PDF into place"), outputPath);
        }
        QFile::remove(producedPdf);
    }
    return outputPath;
}

} // namespace averunie
