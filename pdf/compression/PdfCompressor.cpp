#include "PdfCompressor.h"

#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QUuid>

#include <algorithm>
#include <exception>
#include <string>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/Pl_Flate.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace averunie {
namespace {

QString humanSize(qint64 bytes)
{
    constexpr qint64 kilobyte = 1024;
    constexpr qint64 megabyte = kilobyte * 1024;
    constexpr qint64 gigabyte = megabyte * 1024;
    const qint64 magnitude = bytes < 0 ? -bytes : bytes;
    if (magnitude >= gigabyte) {
        return QStringLiteral("%1 GB").arg(static_cast<double>(magnitude) / static_cast<double>(gigabyte), 0, 'f', 2);
    }
    if (magnitude >= megabyte) {
        return QStringLiteral("%1 MB").arg(static_cast<double>(magnitude) / static_cast<double>(megabyte), 0, 'f', 2);
    }
    if (magnitude >= kilobyte) {
        return QStringLiteral("%1 KB").arg(static_cast<double>(magnitude) / static_cast<double>(kilobyte), 0, 'f', 1);
    }
    return QStringLiteral("%1 B").arg(magnitude);
}

std::unexpected<Error> canceled()
{
    return fail(QStringLiteral("Operation canceled"),
                QStringLiteral("The output was not written."));
}

QString temporaryOutputPath(const QString &output)
{
    return output + QStringLiteral(".averunie-%1.tmp")
                        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

Status commitOutput(const QString &temporary, const QString &finalPath)
{
    if (QFileInfo::exists(finalPath) && !QFile::remove(finalPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not replace the existing output"),
                    finalPath);
    }
    if (!QFile::rename(temporary, finalPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not move the output into place"),
                    finalPath);
    }
    return {};
}

QStringList ghostscriptArguments(const CompressionRequest &request, const QString &output)
{
    const CompressionSettings &settings = request.settings;
    QStringList args;
    args << QStringLiteral("-sDEVICE=pdfwrite")
         << QStringLiteral("-dCompatibilityLevel=1.7")
         << QStringLiteral("-dNOPAUSE")
         << QStringLiteral("-dBATCH")
         << QStringLiteral("-dSAFER")
         << QStringLiteral("-sOutputFile=%1").arg(output)
         << QStringLiteral("-dJPEGQ=%1").arg(settings.jpegQuality);

    if (settings.optimizeImages) {
        if (settings.colorImageDpi > 0) {
            args << QStringLiteral("-dDownsampleColorImages=true")
                 << QStringLiteral("-dColorImageDownsampleType=/Bicubic")
                 << QStringLiteral("-dColorImageResolution=%1").arg(settings.colorImageDpi);
        } else {
            args << QStringLiteral("-dDownsampleColorImages=false");
        }
        if (settings.grayImageDpi > 0) {
            args << QStringLiteral("-dDownsampleGrayImages=true")
                 << QStringLiteral("-dGrayImageDownsampleType=/Bicubic")
                 << QStringLiteral("-dGrayImageResolution=%1").arg(settings.grayImageDpi);
        } else {
            args << QStringLiteral("-dDownsampleGrayImages=false");
        }
        if (settings.monoImageDpi > 0) {
            args << QStringLiteral("-dDownsampleMonoImages=true")
                 << QStringLiteral("-dMonoImageDownsampleType=/Subsample")
                 << QStringLiteral("-dMonoImageResolution=%1").arg(settings.monoImageDpi);
        } else {
            args << QStringLiteral("-dDownsampleMonoImages=false");
        }
    } else {
        args << QStringLiteral("-dDownsampleColorImages=false")
             << QStringLiteral("-dDownsampleGrayImages=false")
             << QStringLiteral("-dDownsampleMonoImages=false");
    }

    switch (settings.metadata) {
    case MetadataHandling::Preserve:
        args << QStringLiteral("-dPreserveDocInfo=true");
        break;
    case MetadataHandling::StripAll:
        args << QStringLiteral("-dOmitXMP=true")
             << QStringLiteral("-dOmitInfoDate=true")
             << QStringLiteral("-dOmitID=true");
        break;
    case MetadataHandling::RemoveXmp:
        args << QStringLiteral("-dOmitXMP=true");
        break;
    }

    if (settings.linearize) {
        args << QStringLiteral("-dFastWebView=true");
    }

    args << request.inputPath;
    return args;
}

} // namespace

Status CompressionRequest::validate() const
{
    if (inputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to compress."));
    }
    if (outputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No output path"),
                    QStringLiteral("Choose where to write the compressed PDF."));
    }
    const QString input = QFileInfo(inputPath).absoluteFilePath();
    const QString output = QFileInfo(outputPath).absoluteFilePath();
#ifdef Q_OS_WIN
    const bool samePath = input.compare(output, Qt::CaseInsensitive) == 0;
#else
    const bool samePath = input == output;
#endif
    if (samePath) {
        return fail(QStringLiteral("Output would overwrite the input"),
                    QStringLiteral("Choose a different output path; Averunie never overwrites the source document."));
    }
    return {};
}

QString CompressionReport::sizeSummary() const
{
    const QString direction = deltaBytes < 0
        ? QStringLiteral("smaller")
        : (deltaBytes > 0 ? QStringLiteral("larger") : QStringLiteral("unchanged"));
    return QStringLiteral("%1 -> %2 (%3 %4)")
        .arg(humanSize(originalSize), humanSize(newSize), humanSize(deltaBytes < 0 ? -deltaBytes : deltaBytes), direction);
}

QString CompressionReport::percentSummary() const
{
    if (percentChange < 0.0) {
        return QStringLiteral("%1% smaller").arg(QString::number(-percentChange, 'f', 1));
    }
    if (percentChange > 0.0) {
        return QStringLiteral("%1% larger").arg(QString::number(percentChange, 'f', 1));
    }
    return QStringLiteral("unchanged");
}

QString CompressionReport::imageSummary() const
{
    const QString optimized = imagesOptimized
        ? QStringLiteral("Images optimized: %1").arg(*imagesOptimized)
        : QStringLiteral("Images optimized: not reported by the engine");
    const QString resampled = imagesResampled
        ? QStringLiteral("Images resampled: %1").arg(*imagesResampled)
        : QStringLiteral("Images resampled: not reported by the engine");
    return optimized + QStringLiteral(". ") + resampled + QLatin1Char('.');
}

QString CompressionReport::toPlainText() const
{
    QStringList lines;
    lines << QStringLiteral("Input: %1").arg(inputPath);
    lines << QStringLiteral("Output: %1").arg(outputPath);
    lines << QStringLiteral("Size: %1").arg(sizeSummary());
    lines << QStringLiteral("Change: %1").arg(percentSummary());
    lines << QStringLiteral("Lossy: %1").arg(lossy ? QStringLiteral("yes") : QStringLiteral("no"));
    lines << imageSummary();
    lines << QStringLiteral("Settings: %1").arg(settingsSummary);
    lines << QStringLiteral("Validation: %1").arg(validation.summary());
    lines << preservation.summary();
    if (signatureInvalidated) {
        lines << QStringLiteral("Warning: the document was digitally signed and the rewrite invalidated the signature.");
    }
    if (!message.isEmpty()) {
        lines << message;
    }
    return lines.join(QLatin1Char('\n'));
}

bool PdfCompressor::isQpdfAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

bool PdfCompressor::isGhostscriptAvailable(const QString &executable)
{
    const QString trimmed = executable.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    if (trimmed.contains(QLatin1Char('/')) || trimmed.contains(QLatin1Char('\\'))) {
        const QFileInfo info(trimmed);
        return info.isFile() && info.isExecutable();
    }
    return !QStandardPaths::findExecutable(trimmed).isEmpty();
}

QString PdfCompressor::findGhostscript()
{
    const QStringList candidates{QStringLiteral("gswin64c"), QStringLiteral("gswin32c"),
                                 QStringLiteral("gs")};
    for (const QString &candidate : candidates) {
        const QString path = QStandardPaths::findExecutable(candidate);
        if (!path.isEmpty()) {
            return path;
        }
    }
    return {};
}

Result<CompressionReport> PdfCompressor::compress(const CompressionRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (const Status status = request.settings.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.inputPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
    }

    // Snapshot before touching anything: a signed document must not be
    // rewritten unless the caller explicitly accepted the invalidation.
    auto inputSnapshot = DocumentPreservation::snapshot(request.inputPath);
    if (!inputSnapshot) {
        return std::unexpected(inputSnapshot.error());
    }
    if (inputSnapshot->hasSignatureFields() && !request.allowSignatureInvalidation) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF is digitally signed"),
                    QStringLiteral("Compressing it would invalidate the existing signature (%1). Keep the original, or confirm that you want to invalidate it.")
                        .arg(inputSnapshot->signatureFieldNames.join(QStringLiteral(", "))));
    }

    PdfValidationExpectations expectations;
    if (const auto geometry = PdfValidator::readPageGeometry(request.inputPath); geometry) {
        expectations.pageCount = static_cast<int>(geometry->size());
        expectations.pageSizes.reserve(geometry->size());
        for (const PdfPageGeometry &page : *geometry) {
            expectations.pageSizes.append(page.sizePoints);
        }
    }

    try {
        switch (request.settings.backend()) {
        case CompressionBackend::QpdfWriter:
            if (!isQpdfAvailable()) {
                return fail(ErrorCode::ExternalToolUnavailable,
                            QStringLiteral("Compression is not available"),
                            QStringLiteral("This build was compiled without qpdf."));
            }
            return compressWithQpdf(request, expectations, *inputSnapshot);
        case CompressionBackend::Ghostscript:
            if (!isGhostscriptAvailable(request.ghostscriptExecutable)) {
                return fail(ErrorCode::ExternalToolUnavailable,
                            QStringLiteral("Ghostscript is not available"),
                            QStringLiteral("Choose an installed Ghostscript executable, or use a qpdf-based preset."));
            }
            return compressWithGhostscript(request, expectations, *inputSnapshot);
        }
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The PDF could not be compressed"),
                    QString::fromUtf8(exception.what()));
    }

    return fail(QStringLiteral("Unknown compression engine"),
                QStringLiteral("The selected compression configuration is not supported."));
}

CompressionReport PdfCompressor::makeReport(const CompressionRequest &request,
                                            const PdfValidationExpectations &expectations,
                                            const DocumentSnapshot &inputSnapshot, bool lossy,
                                            std::optional<int> imagesOptimized,
                                            std::optional<int> imagesResampled) const
{
    CompressionReport report;
    report.inputPath = request.inputPath;
    report.outputPath = request.outputPath;
    report.originalSize = QFileInfo(request.inputPath).size();
    report.newSize = QFileInfo(request.outputPath).size();
    report.deltaBytes = report.newSize - report.originalSize;
    report.percentChange = report.originalSize > 0
        ? 100.0 * static_cast<double>(report.deltaBytes) / static_cast<double>(report.originalSize)
        : 0.0;
    report.lossy = lossy;
    report.imagesOptimized = imagesOptimized;
    report.imagesResampled = imagesResampled;
    report.settingsSummary = request.settings.summary();
    report.validation = PdfValidator::validate(request.outputPath, expectations);

    // Re-inspect what was written and classify it against the input.
    auto outputSnapshot = DocumentPreservation::snapshot(request.outputPath);
    if (outputSnapshot) {
        report.preservation = DocumentPreservation::compare(inputSnapshot, *outputSnapshot);
    } else {
        report.preservation.checked = false;
        report.preservation.findings.append(PreservationFinding{
            QStringLiteral("Document"), PreservationState::Changed, QString(), QString(),
            QStringLiteral("The output could not be re-inspected: %1")
                .arg(outputSnapshot.error().toString())});
    }
    report.signatureInvalidated = inputSnapshot.hasSignatureFields();

    if (report.preservation.pagesLost()) {
        report.validation.problems
            << QStringLiteral("The output lost pages compared with the input; keep the original file.");
    }

    QStringList messages;
    if (report.deltaBytes > 0) {
        messages << QStringLiteral("The output is larger than the input. Keep the original file.");
    } else if (report.deltaBytes == 0) {
        messages << QStringLiteral("The output has the same size as the input.");
    } else {
        messages << QStringLiteral("The output is smaller than the input.");
    }
    if (report.signatureInvalidated) {
        messages << QStringLiteral("Warning: the input was digitally signed. The rewrite invalidated the signature; the signature fields alone do not make the output authentic.");
    }
    if (!report.preservation.checked) {
        messages << QStringLiteral("Warning: preservation could not be verified for the output.");
    } else if (report.preservation.hasLosses()) {
        messages << QStringLiteral("Warning: some document structure was lost; review the preservation report.");
    }
    report.message = messages.join(QLatin1Char(' '));
    return report;
}

Result<CompressionReport> PdfCompressor::compressWithQpdf(
    const CompressionRequest &request, const PdfValidationExpectations &expectations,
    const DocumentSnapshot &inputSnapshot)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    Q_UNUSED(expectations);
    Q_UNUSED(inputSnapshot);
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("Compression is not available"),
                QStringLiteral("This build was compiled without qpdf."));
#else
    const std::string input = request.inputPath.toStdString();
    QPDF pdf;
    pdf.processFile(input.c_str());

    switch (request.settings.metadata) {
    case MetadataHandling::Preserve:
        break;
    case MetadataHandling::StripAll:
        pdf.getTrailer().removeKey("/Info");
        pdf.getRoot().removeKey("/Metadata");
        break;
    case MetadataHandling::RemoveXmp:
        pdf.getRoot().removeKey("/Metadata");
        break;
    }

    if (m_cancelRequested.load()) {
        return canceled();
    }

    const QString temporary = temporaryOutputPath(request.outputPath);
    {
        const std::string filename = temporary.toStdString();
        QPDFWriter writer(pdf, filename.c_str());
        writer.setObjectStreamMode(request.settings.generateObjectStreams
                                       ? qpdf_o_generate
                                       : qpdf_o_preserve);
        Pl_Flate::setCompressionLevel(request.settings.flateCompressionLevel);
        writer.setStreamDataMode(qpdf_s_compress);
        writer.setRecompressFlate(request.settings.recompressStreams);
        writer.setLinearization(request.settings.linearize);
        writer.write();
    }
    if (const Status status = commitOutput(temporary, request.outputPath); !status) {
        return std::unexpected(status.error());
    }

    // qpdf's writer does not touch embedded images.
    return makeReport(request, expectations, inputSnapshot, false, 0, 0);
#endif
}

Result<CompressionReport> PdfCompressor::compressWithGhostscript(
    const CompressionRequest &request, const PdfValidationExpectations &expectations,
    const DocumentSnapshot &inputSnapshot)
{
    const QString temporary = temporaryOutputPath(request.outputPath);
    const QStringList arguments = ghostscriptArguments(request, temporary);

    QProcess process;
    process.setProgram(request.ghostscriptExecutable);
    process.setArguments(arguments);
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start();

    if (!process.waitForStarted(5000)) {
        QFile::remove(temporary);
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("Ghostscript did not start"),
                    process.errorString());
    }

    QByteArray standardErrorBytes;
    while (process.state() != QProcess::NotRunning) {
        if (m_cancelRequested.load()) {
            process.kill();
            process.waitForFinished(3000);
            QFile::remove(temporary);
            return canceled();
        }
        process.waitForFinished(200);
        standardErrorBytes += process.readAllStandardError();
        process.readAllStandardOutput();
        if (standardErrorBytes.size() > 65536) {
            standardErrorBytes = standardErrorBytes.right(65536);
        }
    }
    standardErrorBytes += process.readAllStandardError();

    const QString standardError = QString::fromLocal8Bit(standardErrorBytes).trimmed();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Ghostscript failed"),
                    standardError.isEmpty() ? QStringLiteral("Exit code %1.").arg(process.exitCode())
                                            : standardError);
    }
    if (!QFileInfo::exists(temporary) || QFileInfo(temporary).size() == 0) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Ghostscript produced no output"), standardError);
    }
    if (const Status status = commitOutput(temporary, request.outputPath); !status) {
        return std::unexpected(status.error());
    }

    // Ghostscript does not report how many images it touched.
    return makeReport(request, expectations, inputSnapshot, request.settings.isLossy(),
                      std::nullopt, std::nullopt);
}

} // namespace averunie

