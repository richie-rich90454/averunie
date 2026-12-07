#include "PdfMetadataEditor.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimeZone>
#include <QUuid>

#include <array>
#include <cstddef>
#include <exception>
#include <string>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/Buffer.hh>
#include <qpdf/Pl_Flate.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace averunie {
namespace {

bool pathsReferToSameFile(const QString &first, const QString &second)
{
    if (first.trimmed().isEmpty() || second.trimmed().isEmpty()) {
        return false;
    }
    const QString left = QFileInfo(first).absoluteFilePath();
    const QString right = QFileInfo(second).absoluteFilePath();
#ifdef Q_OS_WIN
    return left.compare(right, Qt::CaseInsensitive) == 0;
#else
    return left == right;
#endif
}

bool readDigits(const QString &text, int &index, int count, int &value)
{
    if (index + count > text.size()) {
        return false;
    }
    int result = 0;
    for (int offset = 0; offset < count; ++offset) {
        const QChar character = text.at(index + offset);
        if (character < QLatin1Char('0') || character > QLatin1Char('9')) {
            return false;
        }
        result = result * 10 + (character.unicode() - u'0');
    }
    index += count;
    value = result;
    return true;
}

#ifdef AVERUNIE_HAVE_QPDF

constexpr std::array<PdfInfoField, 8> allInfoFields{
    PdfInfoField::Title,      PdfInfoField::Author,
    PdfInfoField::Subject,    PdfInfoField::Keywords,
    PdfInfoField::Creator,    PdfInfoField::Producer,
    PdfInfoField::CreationDate, PdfInfoField::ModificationDate};

std::unexpected<Error> openError(const QString &password)
{
    if (password.isEmpty()) {
        return fail(ErrorCode::PasswordRequired,
                    QStringLiteral("The PDF could not be opened"),
                    QStringLiteral("It may be password protected or damaged. If it is protected, supply the document password."));
    }
    return fail(ErrorCode::InvalidDocument,
                QStringLiteral("The PDF could not be opened"),
                QStringLiteral("The password may be incorrect, or the file may be damaged."));
}

void openPdf(QPDF &pdf, const QString &path, const QString &password)
{
    const std::string filename = path.toStdString();
    const std::string secret = password.toStdString();
    pdf.processFile(filename.c_str(), secret.c_str());
}

QString objectString(const QPDFObjectHandle &object)
{
    if (!object.isString()) {
        return {};
    }
    try {
        return QString::fromStdString(object.getUTF8Value()).trimmed();
    } catch (const std::exception &) {
        return QString::fromStdString(object.getStringValue()).trimmed();
    }
}

PdfInfoMetadata readInfoDictionary(QPDF &pdf)
{
    PdfInfoMetadata metadata;
    const QPDFObjectHandle info = pdf.getTrailer().getKey("/Info");
    if (!info.isDictionary()) {
        return metadata;
    }
    metadata.title = objectString(info.getKey("/Title"));
    metadata.author = objectString(info.getKey("/Author"));
    metadata.subject = objectString(info.getKey("/Subject"));
    metadata.keywords = objectString(info.getKey("/Keywords"));
    metadata.creator = objectString(info.getKey("/Creator"));
    metadata.producer = objectString(info.getKey("/Producer"));
    metadata.creationDate = objectString(info.getKey("/CreationDate"));
    metadata.modificationDate = objectString(info.getKey("/ModDate"));
    return metadata;
}

std::optional<QString> readXmpPacket(QPDF &pdf)
{
    QPDFObjectHandle metadata = pdf.getRoot().getKey("/Metadata");
    if (!metadata.isStream()) {
        return std::nullopt;
    }
    const auto data = metadata.getStreamData(qpdf_dl_all);
    if (!data) {
        return QString();
    }
    return QString::fromUtf8(reinterpret_cast<const char *>(data->getBuffer()),
                            static_cast<int>(data->getSize()));
}

Status writeOutput(QPDF &pdf, const QString &outputPath)
{
    const QFileInfo info(outputPath);
    if (!info.absoluteDir().exists()) {
        return fail(QStringLiteral("Output folder does not exist"), info.absolutePath());
    }

    const QString temporary = outputPath
        + QStringLiteral(".averunie-%1.tmp")
              .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        const std::string filename = temporary.toStdString();
        QPDFWriter writer(pdf, filename.c_str());
        Pl_Flate::setCompressionLevel(9);
        writer.setStreamDataMode(qpdf_s_compress);
        writer.setObjectStreamMode(qpdf_o_generate);
        writer.write();
    }

    if (QFileInfo::exists(outputPath) && !QFile::remove(outputPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not replace the existing output"), outputPath);
    }
    if (!QFile::rename(temporary, outputPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not move the output into place"), outputPath);
    }
    return {};
}

QString xmlEscape(const QString &text)
{
    QString escaped;
    escaped.reserve(text.size());
    for (const QChar character : text) {
        switch (character.unicode()) {
        case u'&':
            escaped += QLatin1String("&amp;");
            break;
        case u'<':
            escaped += QLatin1String("&lt;");
            break;
        case u'>':
            escaped += QLatin1String("&gt;");
            break;
        case u'"':
            escaped += QLatin1String("&quot;");
            break;
        case u'\'':
            escaped += QLatin1String("&apos;");
            break;
        default:
            escaped += character;
            break;
        }
    }
    return escaped;
}

QString xmpDate(const QString &pdfDate)
{
    const QDateTime parsed = parsePdfDate(pdfDate);
    return parsed.isValid() ? parsed.toString(Qt::ISODate) : pdfDate.trimmed();
}

/// Rebuilds the XMP packet from the info fields.
///
/// shortcut: existing custom XMP properties are replaced, not merged; upgrade
/// to a property-level merge if preserving third-party XMP becomes required.
QString buildXmpPacket(const PdfInfoMetadata &metadata)
{
    QStringList lines;
    lines << QStringLiteral("<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>");
    lines << QStringLiteral("<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">");
    lines << QStringLiteral(" <rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">");
    lines << QStringLiteral("  <rdf:Description rdf:about=\"\"");
    lines << QStringLiteral("    xmlns:dc=\"http://purl.org/dc/elements/1.1/\"");
    lines << QStringLiteral("    xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\"");
    lines << QStringLiteral("    xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\">");

    if (!metadata.title.isEmpty()) {
        lines << QStringLiteral("   <dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">%1</rdf:li></rdf:Alt></dc:title>")
                     .arg(xmlEscape(metadata.title));
    }
    if (!metadata.author.isEmpty()) {
        lines << QStringLiteral("   <dc:creator><rdf:Seq><rdf:li>%1</rdf:li></rdf:Seq></dc:creator>")
                     .arg(xmlEscape(metadata.author));
    }
    if (!metadata.subject.isEmpty()) {
        lines << QStringLiteral("   <dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\">%1</rdf:li></rdf:Alt></dc:description>")
                     .arg(xmlEscape(metadata.subject));
    }
    if (!metadata.keywords.isEmpty()) {
        lines << QStringLiteral("   <pdf:Keywords>%1</pdf:Keywords>").arg(xmlEscape(metadata.keywords));
    }
    if (!metadata.creator.isEmpty()) {
        lines << QStringLiteral("   <xmp:CreatorTool>%1</xmp:CreatorTool>").arg(xmlEscape(metadata.creator));
    }
    if (!metadata.producer.isEmpty()) {
        lines << QStringLiteral("   <pdf:Producer>%1</pdf:Producer>").arg(xmlEscape(metadata.producer));
    }
    if (!metadata.creationDate.isEmpty()) {
        lines << QStringLiteral("   <xmp:CreateDate>%1</xmp:CreateDate>").arg(xmlEscape(xmpDate(metadata.creationDate)));
    }
    if (!metadata.modificationDate.isEmpty()) {
        lines << QStringLiteral("   <xmp:ModifyDate>%1</xmp:ModifyDate>").arg(xmlEscape(xmpDate(metadata.modificationDate)));
    }

    lines << QStringLiteral("  </rdf:Description>");
    lines << QStringLiteral(" </rdf:RDF>");
    lines << QStringLiteral("</x:xmpmeta>");
    lines << QStringLiteral("<?xpacket end=\"w\"?>");
    return lines.join(QLatin1Char('\n'));
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

bool PdfInfoMetadata::isEmpty() const
{
    return title.isEmpty() && author.isEmpty() && subject.isEmpty()
        && keywords.isEmpty() && creator.isEmpty() && producer.isEmpty()
        && creationDate.isEmpty() && modificationDate.isEmpty();
}

std::optional<QDateTime> PdfInfoMetadata::parsedCreationDate() const
{
    const QDateTime parsed = parsePdfDate(creationDate);
    if (!parsed.isValid()) {
        return std::nullopt;
    }
    return parsed;
}

std::optional<QDateTime> PdfInfoMetadata::parsedModificationDate() const
{
    const QDateTime parsed = parsePdfDate(modificationDate);
    if (!parsed.isValid()) {
        return std::nullopt;
    }
    return parsed;
}

void PdfInfoMetadata::trim()
{
    title = title.trimmed();
    author = author.trimmed();
    subject = subject.trimmed();
    keywords = keywords.trimmed();
    creator = creator.trimmed();
    producer = producer.trimmed();
    creationDate = creationDate.trimmed();
    modificationDate = modificationDate.trimmed();
}

PdfInfoMetadata PdfInfoMetadata::trimmed() const
{
    PdfInfoMetadata copy = *this;
    copy.trim();
    return copy;
}

QDateTime parsePdfDate(const QString &text)
{
    QString value = text.trimmed();
    if (value.isEmpty()) {
        return {};
    }
    if (value.startsWith(QLatin1String("D:"), Qt::CaseInsensitive)) {
        value.remove(0, 2);
    }

    int index = 0;
    int year = 0;
    if (!readDigits(value, index, 4, year)) {
        return {};
    }

    int month = 1;
    int day = 1;
    int hour = 0;
    int minute = 0;
    int second = 0;
    const std::array<int *, 5> fields{&month, &day, &hour, &minute, &second};
    for (int *field : fields) {
        if (index >= value.size() || !value.at(index).isDigit()) {
            break;
        }
        if (!readDigits(value, index, 2, *field)) {
            return {};
        }
    }

    int offsetSeconds = 0;
    if (index < value.size()) {
        const QChar sign = value.at(index);
        if (sign == QLatin1Char('Z') || sign == QLatin1Char('z')) {
            ++index;
        } else if (sign == QLatin1Char('+') || sign == QLatin1Char('-')) {
            ++index;
            int offsetHours = 0;
            int offsetMinutes = 0;
            if (!readDigits(value, index, 2, offsetHours)) {
                return {};
            }
            if (index < value.size() && value.at(index) == QLatin1Char('\'')) {
                ++index;
            }
            if (index < value.size() && value.at(index).isDigit()) {
                if (!readDigits(value, index, 2, offsetMinutes)) {
                    return {};
                }
            }
            const int magnitude = offsetHours * 3600 + offsetMinutes * 60;
            offsetSeconds = sign == QLatin1Char('-') ? -magnitude : magnitude;
        } else {
            return {};
        }
    }
    while (index < value.size() && value.at(index) == QLatin1Char('\'')) {
        ++index;
    }
    if (index < value.size()) {
        return {};
    }

    const QDate date(year, month, day);
    const QTime time(hour, minute, second);
    if (!date.isValid() || !time.isValid()) {
        return {};
    }
    return QDateTime(date, time, QTimeZone::fromSecondsAheadOfUtc(offsetSeconds));
}

QString formatPdfDate(const QDateTime &dateTime)
{
    if (!dateTime.isValid()) {
        return {};
    }
    QString result = QStringLiteral("D:%1").arg(dateTime.toString(QStringLiteral("yyyyMMddHHmmss")));
    const int offset = dateTime.offsetFromUtc();
    if (offset == 0) {
        result += QLatin1Char('Z');
        return result;
    }
    const int magnitude = offset < 0 ? -offset : offset;
    result += offset < 0 ? QLatin1Char('-') : QLatin1Char('+');
    result += QStringLiteral("%1'%2'")
                  .arg(magnitude / 3600, 2, 10, QLatin1Char('0'))
                  .arg((magnitude % 3600) / 60, 2, 10, QLatin1Char('0'));
    return result;
}

QString pdfInfoFieldKey(PdfInfoField field)
{
    switch (field) {
    case PdfInfoField::Title:
        return QStringLiteral("/Title");
    case PdfInfoField::Author:
        return QStringLiteral("/Author");
    case PdfInfoField::Subject:
        return QStringLiteral("/Subject");
    case PdfInfoField::Keywords:
        return QStringLiteral("/Keywords");
    case PdfInfoField::Creator:
        return QStringLiteral("/Creator");
    case PdfInfoField::Producer:
        return QStringLiteral("/Producer");
    case PdfInfoField::CreationDate:
        return QStringLiteral("/CreationDate");
    case PdfInfoField::ModificationDate:
        return QStringLiteral("/ModDate");
    }
    return {};
}

QString pdfInfoFieldName(PdfInfoField field)
{
    switch (field) {
    case PdfInfoField::Title:
        return QStringLiteral("Title");
    case PdfInfoField::Author:
        return QStringLiteral("Author");
    case PdfInfoField::Subject:
        return QStringLiteral("Subject");
    case PdfInfoField::Keywords:
        return QStringLiteral("Keywords");
    case PdfInfoField::Creator:
        return QStringLiteral("Creator");
    case PdfInfoField::Producer:
        return QStringLiteral("Producer");
    case PdfInfoField::CreationDate:
        return QStringLiteral("Creation date");
    case PdfInfoField::ModificationDate:
        return QStringLiteral("Modification date");
    }
    return {};
}

QString pdfInfoFieldValue(const PdfInfoMetadata &metadata, PdfInfoField field)
{
    switch (field) {
    case PdfInfoField::Title:
        return metadata.title;
    case PdfInfoField::Author:
        return metadata.author;
    case PdfInfoField::Subject:
        return metadata.subject;
    case PdfInfoField::Keywords:
        return metadata.keywords;
    case PdfInfoField::Creator:
        return metadata.creator;
    case PdfInfoField::Producer:
        return metadata.producer;
    case PdfInfoField::CreationDate:
        return metadata.creationDate;
    case PdfInfoField::ModificationDate:
        return metadata.modificationDate;
    }
    return {};
}

Status PdfMetadataEditRequest::validate() const
{
    if (inputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to edit."));
    }
    if (outputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No output path"),
                    QStringLiteral("Choose where to write the edited PDF."));
    }
    if (pathsReferToSameFile(inputPath, outputPath)) {
        return fail(QStringLiteral("Output would overwrite the input"),
                    QStringLiteral("Choose a different output path; Averunie never overwrites the source document."));
    }
    if (metadata.isEmpty()) {
        return fail(QStringLiteral("Nothing to change"),
                    QStringLiteral("Set at least one metadata field, or use Remove metadata to strip everything."));
    }
    return {};
}

Status PdfMetadataRemovalRequest::validate() const
{
    if (inputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to clean."));
    }
    if (outputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No output path"),
                    QStringLiteral("Choose where to write the cleaned PDF."));
    }
    if (pathsReferToSameFile(inputPath, outputPath)) {
        return fail(QStringLiteral("Output would overwrite the input"),
                    QStringLiteral("Choose a different output path; Averunie never overwrites the source document."));
    }
    return {};
}

QString PdfMetadataEditReport::toPlainText() const
{
    QStringList lines;
    lines << QStringLiteral("Input: %1").arg(inputPath);
    lines << QStringLiteral("Output: %1").arg(outputPath);
    if (!appliedFields.isEmpty()) {
        lines << QStringLiteral("Fields written: %1").arg(appliedFields.join(QStringLiteral(", ")));
    }
    if (infoRemoved) {
        lines << QStringLiteral("Information dictionary removed.");
    }
    if (xmpUpdated) {
        lines << QStringLiteral("XMP metadata updated.");
    }
    if (xmpRemoved) {
        lines << QStringLiteral("XMP metadata removed.");
    }
    if (!warning.isEmpty()) {
        lines << warning;
    }
    return lines.join(QLatin1Char('\n'));
}

QString metadataRemovalWarning()
{
    return QStringLiteral(
        "Removing metadata clears the document information dictionary and the XMP packet, "
        "but it does not guarantee that every embedded identifier or hidden item is gone. "
        "Embedded files, annotations, form data, digital signatures, object-level leftovers, "
        "and incremental-update history may still contain information. Inspect and sanitize "
        "the output before sharing it.");
}

bool PdfMetadataEditor::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfMetadataEditor::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral("This build was compiled without qpdf, so PDF metadata cannot be read or written.");
#endif
}

Result<PdfMetadataSnapshot> PdfMetadataEditor::read(const QString &path,
                                                    const QString &password) const
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to inspect."));
    }
    if (!QFileInfo(path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), path);
    }

#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(password);
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("Metadata reading is not available"),
                unavailableReason());
#else
    QPDF pdf;
    try {
        openPdf(pdf, path, password);
    } catch (const std::exception &) {
        return openError(password);
    }
    try {
        PdfMetadataSnapshot snapshot;
        snapshot.info = readInfoDictionary(pdf);
        snapshot.xmp = readXmpPacket(pdf);
        return snapshot;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The metadata could not be read"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

Result<PdfMetadataEditReport> PdfMetadataEditor::edit(const PdfMetadataEditRequest &request) const
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.inputPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.inputPath);
    }

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("Metadata editing is not available"),
                unavailableReason());
#else
    QPDF pdf;
    try {
        openPdf(pdf, request.inputPath, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    try {
        QPDFObjectHandle info = pdf.getTrailer().getKey("/Info");
        if (!info.isDictionary()) {
            info = QPDFObjectHandle::newDictionary();
            pdf.getTrailer().replaceKey("/Info", info);
        }

        PdfMetadataEditReport report;
        report.inputPath = request.inputPath;
        report.outputPath = request.outputPath;

        const PdfInfoMetadata metadata = request.metadata.trimmed();
        for (const PdfInfoField field : allInfoFields) {
            const std::string key = pdfInfoFieldKey(field).toStdString();
            const QString value = pdfInfoFieldValue(metadata, field);
            if (value.isEmpty()) {
                if (info.hasKey(key)) {
                    info.removeKey(key);
                }
            } else {
                info.replaceKey(key, QPDFObjectHandle::newUnicodeString(value.toStdString()));
                report.appliedFields << pdfInfoFieldName(field);
            }
        }

        if (request.updateXmp && pdf.getRoot().getKey("/Metadata").isStream()) {
            const QByteArray packet = buildXmpPacket(metadata).toUtf8();
            QPDFObjectHandle stream = QPDFObjectHandle::newStream(
                &pdf, std::string(packet.constData(), static_cast<std::size_t>(packet.size())));
            pdf.getRoot().replaceKey("/Metadata", stream);
            report.xmpUpdated = true;
        }

        if (const Status status = writeOutput(pdf, request.outputPath); !status) {
            return std::unexpected(status.error());
        }
        return report;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The metadata could not be written"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

Result<PdfMetadataEditReport> PdfMetadataEditor::removeMetadata(
    const PdfMetadataRemovalRequest &request) const
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.inputPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.inputPath);
    }

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("Metadata removal is not available"),
                unavailableReason());
#else
    QPDF pdf;
    try {
        openPdf(pdf, request.inputPath, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    try {
        PdfMetadataEditReport report;
        report.inputPath = request.inputPath;
        report.outputPath = request.outputPath;

        if (pdf.getTrailer().hasKey("/Info")) {
            pdf.getTrailer().removeKey("/Info");
            report.infoRemoved = true;
        }
        if (pdf.getRoot().hasKey("/Metadata")) {
            pdf.getRoot().removeKey("/Metadata");
            report.xmpRemoved = true;
        }

        if (const Status status = writeOutput(pdf, request.outputPath); !status) {
            return std::unexpected(status.error());
        }
        report.warning = metadataRemovalWarning();
        return report;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The metadata could not be removed"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

} // namespace averunie
