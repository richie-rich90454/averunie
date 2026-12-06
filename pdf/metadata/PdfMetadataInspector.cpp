#include "PdfMetadataInspector.h"

#include <QFileInfo>
#include <QVariant>

#include <exception>
#include <string>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/Buffer.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#endif

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

namespace averunie {
namespace {

#ifdef AVERUNIE_HAVE_QPDF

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

QStringList embeddedFileNames(QPDF &pdf)
{
    QStringList names;
    const QPDFObjectHandle namesDictionary = pdf.getRoot().getKey("/Names");
    if (!namesDictionary.isDictionary()) {
        return names;
    }
    const QPDFObjectHandle embeddedFiles = namesDictionary.getKey("/EmbeddedFiles");
    if (!embeddedFiles.isDictionary()) {
        return names;
    }
    const QPDFObjectHandle array = embeddedFiles.getKey("/Names");
    if (!array.isArray()) {
        return names;
    }
    for (int index = 0; index + 1 < array.getArrayNItems(); index += 2) {
        const QPDFObjectHandle fileSpec = array.getArrayItem(index + 1);
        if (!fileSpec.isDictionary()) {
            continue;
        }
        QPDFObjectHandle name = fileSpec.getKey("/UF");
        if (!name.isString()) {
            name = fileSpec.getKey("/F");
        }
        if (name.isString()) {
            names.append(QString::fromStdString(name.getUTF8Value()));
        }
    }
    return names;
}

#endif // AVERUNIE_HAVE_QPDF

#ifdef AVERUNIE_HAVE_QT_PDF

QString qtMetadata(QPdfDocument &document, QPdfDocument::MetaDataField field)
{
    const QVariant value = document.metaData(field);
    if (!value.isValid()) {
        return {};
    }
    if (value.canConvert<QDateTime>()) {
        const QDateTime dateTime = value.toDateTime();
        if (dateTime.isValid()) {
            return formatPdfDate(dateTime);
        }
    }
    return value.toString().trimmed();
}

#endif // AVERUNIE_HAVE_QT_PDF

} // namespace

QString PdfMetadataInspection::summary() const
{
    QStringList lines;
    lines << QStringLiteral("File: %1").arg(path);
    lines << (opened ? QStringLiteral("Opened: yes.") : QStringLiteral("Opened: no."));
    if (inspectedWithQpdf) {
        lines << QStringLiteral("Inspected with qpdf.");
    }
    lines << QStringLiteral("Encryption: %1.").arg(pdfEncryptionStateName(encryption));
    if (pageCount >= 0) {
        lines << QStringLiteral("Pages: %1.").arg(pageCount);
    }
    if (!info.title.isEmpty()) {
        lines << QStringLiteral("Title: %1").arg(info.title);
    }
    if (!info.author.isEmpty()) {
        lines << QStringLiteral("Author: %1").arg(info.author);
    }
    if (!info.subject.isEmpty()) {
        lines << QStringLiteral("Subject: %1").arg(info.subject);
    }
    if (!info.keywords.isEmpty()) {
        lines << QStringLiteral("Keywords: %1").arg(info.keywords);
    }
    if (!info.creator.isEmpty()) {
        lines << QStringLiteral("Creator: %1").arg(info.creator);
    }
    if (!info.producer.isEmpty()) {
        lines << QStringLiteral("Producer: %1").arg(info.producer);
    }
    if (!info.creationDate.isEmpty()) {
        lines << QStringLiteral("Creation date: %1").arg(info.creationDate);
    }
    if (!info.modificationDate.isEmpty()) {
        lines << QStringLiteral("Modification date: %1").arg(info.modificationDate);
    }
    if (xmpChecked) {
        lines << (xmpPresent ? QStringLiteral("XMP metadata: present.")
                             : QStringLiteral("XMP metadata: absent."));
    }
    if (attachmentsChecked) {
        lines << (attachmentsPresent
                      ? QStringLiteral("Attachments: %1.").arg(embeddedFileNames.size())
                      : QStringLiteral("Attachments: none."));
    }
    for (const QString &note : notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

Status PdfInspectionRequest::validate() const
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to inspect."));
    }
    return {};
}

bool PdfMetadataInspector::isQpdfAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

bool PdfMetadataInspector::isQtPdfAvailable()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    return true;
#else
    return false;
#endif
}

Result<PdfMetadataInspection> PdfMetadataInspector::inspect(const PdfInspectionRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.path);
    }

    PdfMetadataInspection result;
    result.path = QFileInfo(request.path).absoluteFilePath();
    result.passwordSupplied = !request.password.isEmpty();

#ifdef AVERUNIE_HAVE_QPDF
    QPDF pdf;
    try {
        const std::string filename = request.path.toStdString();
        const std::string password = request.password.toStdString();
        pdf.processFile(filename.c_str(), password.c_str());
    } catch (const std::exception &) {
        if (request.password.isEmpty()) {
            return fail(ErrorCode::PasswordRequired,
                        QStringLiteral("The PDF could not be opened"),
                        QStringLiteral("It may be password protected or damaged. If it is protected, supply the document password."));
        }
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF could not be opened"),
                    QStringLiteral("The password may be incorrect, or the file may be damaged."));
    }

    try {
        result.opened = true;
        result.inspectedWithQpdf = true;
        result.encryption = pdf.isEncrypted() ? PdfEncryptionState::Encrypted
                                              : PdfEncryptionState::NotEncrypted;
        result.info = readInfoDictionary(pdf);

        const QPDFObjectHandle metadata = pdf.getRoot().getKey("/Metadata");
        result.xmpChecked = true;
        result.xmpPresent = metadata.isStream();
        if (request.includeXmp && result.xmpPresent) {
            const auto data = metadata.getStreamData(qpdf_dl_all);
            if (data) {
                result.xmp = QString::fromUtf8(
                    reinterpret_cast<const char *>(data->getBuffer()),
                    static_cast<int>(data->getSize()));
            } else {
                result.xmp = QString();
            }
        }

        result.attachmentsChecked = true;
        result.embeddedFileNames = embeddedFileNames(pdf);
        result.attachmentsPresent = !result.embeddedFileNames.isEmpty();

        const QPDFObjectHandle pages = pdf.getRoot().getKey("/Pages");
        if (pages.isDictionary() && pages.getKey("/Count").isInteger()) {
            result.pageCount = static_cast<int>(pages.getKey("/Count").getIntValue());
        }
        return result;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF could not be inspected"),
                    QString::fromUtf8(exception.what()));
    }
#else
    Q_UNUSED(request.includeXmp);

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    if (!request.password.isEmpty()) {
        document.setPassword(request.password);
    }
    const QPdfDocument::Error error = document.load(request.path);
    if (error == QPdfDocument::Error::None) {
        result.opened = true;
        result.pageCount = document.pageCount();
        result.info.title = qtMetadata(document, QPdfDocument::MetaDataField::Title);
        result.info.author = qtMetadata(document, QPdfDocument::MetaDataField::Author);
        result.info.subject = qtMetadata(document, QPdfDocument::MetaDataField::Subject);
        result.info.keywords = qtMetadata(document, QPdfDocument::MetaDataField::Keywords);
        result.info.creator = qtMetadata(document, QPdfDocument::MetaDataField::Creator);
        result.info.producer = qtMetadata(document, QPdfDocument::MetaDataField::Producer);
        result.info.creationDate = qtMetadata(document, QPdfDocument::MetaDataField::CreationDate);
        result.info.modificationDate = qtMetadata(document, QPdfDocument::MetaDataField::ModificationDate);
        result.notes << QStringLiteral(
            "Qt PDF does not expose encryption status, XMP metadata, or attachments; install qpdf to inspect them.");
    } else if (error == QPdfDocument::Error::IncorrectPassword
               || error == QPdfDocument::Error::UnsupportedSecurityScheme) {
        result.encryption = PdfEncryptionState::Encrypted;
        result.notes << QStringLiteral("The document is password protected or uses an unsupported security scheme.");
    } else {
        result.notes << QStringLiteral("Qt PDF could not open the document (error %1).")
                            .arg(static_cast<int>(error));
    }
    return result;
#else
    result.notes << QStringLiteral(
        "Neither qpdf nor Qt PDF is available in this build, so the PDF could not be inspected.");
    return result;
#endif
#endif
}

} // namespace averunie
