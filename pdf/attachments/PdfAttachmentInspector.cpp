#include "PdfAttachmentInspector.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QSaveFile>

#include <algorithm>
#include <exception>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/Buffer.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#endif

namespace averunie {
namespace {

constexpr int kMaxNameTreeDepth = 64;

bool hasAnyExtension(const QString &extension, std::initializer_list<const char *> candidates)
{
    for (const char *candidate : candidates) {
        if (extension == QLatin1String(candidate)) {
            return true;
        }
    }
    return false;
}

bool mimeContains(const QString &mime, std::initializer_list<const char *> candidates)
{
    for (const char *candidate : candidates) {
        if (mime.contains(QLatin1String(candidate))) {
            return true;
        }
    }
    return false;
}

bool isScript(const QString &extension, const QString &mime)
{
    if (hasAnyExtension(extension,
                        {"bat", "cmd", "ps1", "psm1", "vbs", "vbe", "js", "jse",
                         "wsf", "wsh", "hta", "sh", "bash", "py", "pl", "rb"})) {
        return true;
    }
    return mimeContains(mime, {"javascript", "ecmascript", "x-sh", "shellscript",
                               "powershell", "x-python", "x-perl", "x-ruby"});
}

bool isExecutable(const QString &extension, const QString &mime)
{
    if (hasAnyExtension(extension,
                        {"exe", "dll", "com", "scr", "msi", "msp", "cpl", "pif",
                         "sys", "drv", "ocx", "jar", "app", "run", "bin", "elf"})) {
        return true;
    }
    return mimeContains(mime, {"x-msdownload", "x-msdos-program", "x-executable",
                               "portable-executable", "x-mach-binary", "x-elf",
                               "x-sharedlib", "java-archive", "x-msi"});
}

#ifdef AVERUNIE_HAVE_QPDF

QString objectText(QPDFObjectHandle object)
{
    if (object.isString()) {
        try {
            return QString::fromStdString(object.getUTF8Value()).trimmed();
        } catch (const std::exception &) {
            return QString::fromStdString(object.getStringValue()).trimmed();
        }
    }
    return {};
}

/// PDF names escape bytes as #xx; a MIME subtype is stored as /text#2Fplain.
QString decodePdfName(QString name)
{
    if (name.startsWith(QLatin1Char('/'))) {
        name.remove(0, 1);
    }
    QString result;
    for (int index = 0; index < name.size(); ++index) {
        if (name.at(index) == QLatin1Char('#') && index + 2 < name.size()) {
            bool ok = false;
            const int value = name.mid(index + 1, 2).toInt(&ok, 16);
            if (ok) {
                result += QChar(value);
                index += 2;
                continue;
            }
        }
        result += name.at(index);
    }
    return result;
}

QString fileSpecName(QPDFObjectHandle fileSpec)
{
    QString name = objectText(fileSpec.getKey("/UF"));
    if (name.isEmpty()) {
        name = objectText(fileSpec.getKey("/F"));
    }
    return name;
}

QPDFObjectHandle embeddedStream(QPDFObjectHandle fileSpec)
{
    QPDFObjectHandle stream = fileSpec.getKey("/EF").getKey("/F");
    if (!stream.isStream()) {
        stream = fileSpec.getKey("/EF").getKey("/UF");
    }
    return stream;
}

void collectNameTree(QPDFObjectHandle node, int depth,
                     std::vector<QPDFObjectHandle> &fileSpecs)
{
    if (depth > kMaxNameTreeDepth || !node.isDictionary()) {
        return;
    }
    QPDFObjectHandle names = node.getKey("/Names");
    if (names.isArray()) {
        for (int index = 0; index + 1 < names.getArrayNItems(); index += 2) {
            QPDFObjectHandle fileSpec = names.getArrayItem(index + 1);
            if (fileSpec.isDictionary()) {
                fileSpecs.push_back(fileSpec);
            }
        }
    }
    QPDFObjectHandle kids = node.getKey("/Kids");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectNameTree(kids.getArrayItem(index), depth + 1, fileSpecs);
        }
    }
}

std::vector<QPDFObjectHandle> embeddedFileSpecs(QPDF &pdf)
{
    std::vector<QPDFObjectHandle> fileSpecs;
    collectNameTree(pdf.getRoot().getKey("/Names").getKey("/EmbeddedFiles"), 0, fileSpecs);

    // Portfolio documents may also list their files in /AF.
    QPDFObjectHandle associated = pdf.getRoot().getKey("/AF");
    if (associated.isArray()) {
        for (int index = 0; index < associated.getArrayNItems(); ++index) {
            QPDFObjectHandle fileSpec = associated.getArrayItem(index);
            if (fileSpec.isDictionary()) {
                fileSpecs.push_back(fileSpec);
            }
        }
    }
    return fileSpecs;
}

PdfAttachment attachmentFromFileSpec(QPDFObjectHandle fileSpec, bool portfolio)
{
    PdfAttachment attachment;
    attachment.name = fileSpecName(fileSpec);
    attachment.description = objectText(fileSpec.getKey("/Desc"));
    attachment.portfolioItem = portfolio || fileSpec.hasKey("/AFRelationship");

    QPDFObjectHandle stream = embeddedStream(fileSpec);
    if (stream.isStream()) {
        QPDFObjectHandle subtype = stream.getKey("/Subtype");
        if (subtype.isName()) {
            attachment.mimeType = decodePdfName(QString::fromStdString(subtype.getName()));
        }
        QPDFObjectHandle params = stream.getKey("/Params");
        QPDFObjectHandle size = params.getKey("/Size");
        if (!size.isInteger()) {
            size = stream.getKey("/Length");
        }
        if (size.isInteger()) {
            attachment.size = static_cast<qint64>(size.getIntValue());
        }
        attachment.creationDate = objectText(params.getKey("/CreationDate"));
        attachment.modificationDate = objectText(params.getKey("/ModDate"));
    }
    if (attachment.creationDate.isEmpty()) {
        attachment.creationDate = objectText(fileSpec.getKey("/CreationDate"));
    }
    if (attachment.modificationDate.isEmpty()) {
        attachment.modificationDate = objectText(fileSpec.getKey("/ModDate"));
    }
    if (attachment.mimeType.isEmpty()) {
        attachment.mimeType =
            QMimeDatabase().mimeTypeForFile(attachment.name, QMimeDatabase::MatchExtension).name();
    }
    return attachment;
}

void openPdf(QPDF &pdf, const QString &path, const QString &password)
{
    const std::string filename = path.toStdString();
    const std::string secret = password.toStdString();
    pdf.processFile(filename.c_str(), secret.c_str());
}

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

#endif // AVERUNIE_HAVE_QPDF

} // namespace

AttachmentKind classifyAttachment(const QString &name, const QString &mimeType)
{
    const QString extension = QFileInfo(name).suffix().toLower();
    const QString mime = mimeType.section(QLatin1Char(';'), 0, 0).trimmed().toLower();

    if (isScript(extension, mime)) {
        return AttachmentKind::Script;
    }
    if (isExecutable(extension, mime)) {
        return AttachmentKind::Executable;
    }
    if (hasAnyExtension(extension, {"zip", "rar", "7z", "tar", "gz", "bz2", "xz",
                                    "zst", "lz4", "iso"})
        || mimeContains(mime, {"zip", "rar", "tar", "gzip", "7z", "xz", "bzip", "compressed"})) {
        return AttachmentKind::Archive;
    }
    if (hasAnyExtension(extension, {"png", "jpg", "jpeg", "gif", "bmp", "svg",
                                    "webp", "tif", "tiff", "ico", "heic"})
        || mime.startsWith(QStringLiteral("image/"))) {
        return AttachmentKind::Image;
    }
    if (hasAnyExtension(extension, {"mp3", "wav", "ogg", "flac", "m4a", "aac", "opus"})
        || mime.startsWith(QStringLiteral("audio/"))) {
        return AttachmentKind::Audio;
    }
    if (hasAnyExtension(extension, {"mp4", "mkv", "avi", "mov", "webm", "wmv", "m4v"})
        || mime.startsWith(QStringLiteral("video/"))) {
        return AttachmentKind::Video;
    }
    if (hasAnyExtension(extension, {"pdf", "txt", "md", "csv", "tsv", "json", "xml",
                                    "html", "htm", "rtf", "doc", "docx", "odt", "xls",
                                    "xlsx", "ods", "ppt", "pptx", "odp", "epub"})
        || mime.startsWith(QStringLiteral("text/"))
        || mimeContains(mime, {"pdf", "json", "xml", "msword", "officedocument",
                               "ms-excel", "ms-powerpoint", "epub", "rtf"})) {
        return AttachmentKind::Document;
    }
    if (!extension.isEmpty() || !mime.isEmpty()) {
        return AttachmentKind::Other;
    }
    return AttachmentKind::Unknown;
}

QString attachmentKindName(AttachmentKind kind)
{
    switch (kind) {
    case AttachmentKind::Document:
        return QStringLiteral("Document");
    case AttachmentKind::Image:
        return QStringLiteral("Image");
    case AttachmentKind::Audio:
        return QStringLiteral("Audio");
    case AttachmentKind::Video:
        return QStringLiteral("Video");
    case AttachmentKind::Archive:
        return QStringLiteral("Archive");
    case AttachmentKind::Executable:
        return QStringLiteral("Executable");
    case AttachmentKind::Script:
        return QStringLiteral("Script");
    case AttachmentKind::Other:
        return QStringLiteral("Other");
    case AttachmentKind::Unknown:
        break;
    }
    return QStringLiteral("Unknown");
}

bool isExecutableAttachment(const QString &name, const QString &mimeType)
{
    const AttachmentKind kind = classifyAttachment(name, mimeType);
    return kind == AttachmentKind::Executable || kind == AttachmentKind::Script;
}

bool isSafeAttachmentFileName(const QString &name)
{
    if (name.isEmpty() || name.size() > 255 || name != name.trimmed()) {
        return false;
    }
    if (name == QStringLiteral(".") || name == QStringLiteral("..")) {
        return false;
    }
    for (QChar character : name) {
        const ushort code = character.unicode();
        if (code < 0x20 || code == 0x7F) {
            return false;
        }
        if (character == QLatin1Char('/') || character == QLatin1Char('\\')
            || character == QLatin1Char(':')) {
            return false;
        }
    }
    if (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        return false;
    }
    const QString base = name.section(QLatin1Char('.'), 0, 0).trimmed().toUpper();
    static const QStringList kReserved = {
        QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),
        QStringLiteral("NUL"),  QStringLiteral("COM1"), QStringLiteral("COM2"),
        QStringLiteral("COM3"), QStringLiteral("COM4"), QStringLiteral("COM5"),
        QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"),
        QStringLiteral("LPT3"), QStringLiteral("LPT4"), QStringLiteral("LPT5"),
        QStringLiteral("LPT6"), QStringLiteral("LPT7"), QStringLiteral("LPT8"),
        QStringLiteral("LPT9"),
    };
    return !kReserved.contains(base);
}

QString PdfAttachment::sizeText() const
{
    if (size < 0) {
        return QStringLiteral("Unknown");
    }
    if (size < 1024) {
        return QStringLiteral("%1 B").arg(size);
    }
    const double kilobytes = static_cast<double>(size) / 1024.0;
    if (kilobytes < 1024.0) {
        return QStringLiteral("%1 KB").arg(kilobytes, 0, 'f', 1);
    }
    const double megabytes = kilobytes / 1024.0;
    if (megabytes < 1024.0) {
        return QStringLiteral("%1 MB").arg(megabytes, 0, 'f', 1);
    }
    return QStringLiteral("%1 GB").arg(megabytes / 1024.0, 0, 'f', 1);
}

QString PdfAttachmentInspection::summary() const
{
    QStringList lines;
    lines << QStringLiteral("File: %1").arg(path);
    lines << (opened ? QStringLiteral("Opened: yes.") : QStringLiteral("Opened: no."));
    if (isPortfolio) {
        lines << QStringLiteral("This PDF is a portfolio collection.");
    }
    if (!checked) {
        lines << QStringLiteral("Attachments: not inspected.");
    } else if (attachments.isEmpty()) {
        lines << QStringLiteral("Attachments: none.");
    } else {
        lines << QStringLiteral("Attachments: %1.").arg(attachments.size());
    }
    for (const QString &note : notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

Status PdfAttachmentInspectionRequest::validate() const
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to inspect."));
    }
    return {};
}

Status PdfAttachmentExtractionRequest::validate() const
{
    if (pdfPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF with attachments."));
    }
    if (attachmentName.trimmed().isEmpty()) {
        return fail(QStringLiteral("No attachment selected"),
                    QStringLiteral("Choose an attachment to extract."));
    }
    if (!isSafeAttachmentFileName(attachmentName)) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("The attachment name is not safe"),
                    QStringLiteral("\"%1\" could escape the destination folder or is not a valid file name, so it is not extracted.")
                        .arg(attachmentName));
    }
    if (destinationDirectory.trimmed().isEmpty()) {
        return fail(QStringLiteral("No destination folder"),
                    QStringLiteral("Choose where to extract the attachment."));
    }
    if (maxBytes <= 0) {
        return fail(ErrorCode::ResourceLimit,
                    QStringLiteral("Invalid size limit"),
                    QStringLiteral("The extraction size limit must be positive."));
    }
    return {};
}

bool PdfAttachmentInspector::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfAttachmentInspector::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral("This build was compiled without qpdf, so PDF attachments cannot be listed or extracted. Install qpdf and rebuild.");
#endif
}

Result<PdfAttachmentInspection> PdfAttachmentInspector::inspect(
    const PdfAttachmentInspectionRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.path);
    }

#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request.password);
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF attachment inspection is not available"),
                unavailableReason());
#else
    PdfAttachmentInspection result;
    result.path = QFileInfo(request.path).absoluteFilePath();

    QPDF pdf;
    try {
        openPdf(pdf, request.path, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    try {
        result.opened = true;
        result.inspectedWithQpdf = true;
        result.checked = true;
        result.isPortfolio = pdf.getRoot().getKey("/Collection").isDictionary();

        const std::vector<QPDFObjectHandle> fileSpecs = embeddedFileSpecs(pdf);
        for (QPDFObjectHandle fileSpec : fileSpecs) {
            const PdfAttachment attachment = attachmentFromFileSpec(fileSpec, result.isPortfolio);
            if (attachment.name.isEmpty()) {
                continue;
            }
            const bool duplicate = std::any_of(
                result.attachments.cbegin(), result.attachments.cend(),
                [&attachment](const PdfAttachment &existing) {
                    return existing.name == attachment.name;
                });
            if (!duplicate) {
                result.attachments.append(attachment);
            }
        }

        if (result.isPortfolio) {
            result.notes << QStringLiteral(
                "Portfolio items are listed like ordinary attachments; extracting one only saves the file.");
        }
        if (result.attachments.isEmpty()) {
            result.notes << QStringLiteral("No embedded files were found.");
        }
        return result;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF attachments could not be inspected"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

Result<QString> PdfAttachmentInspector::extract(const PdfAttachmentExtractionRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.pdfPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.pdfPath);
    }
    const QFileInfo destination(request.destinationDirectory);
    if (!destination.isDir()) {
        return fail(ErrorCode::FileNotFound,
                    QStringLiteral("Destination folder not found"),
                    request.destinationDirectory);
    }

#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request.password);
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF attachment extraction is not available"),
                unavailableReason());
#else
    QPDF pdf;
    try {
        openPdf(pdf, request.pdfPath, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    try {
        QPDFObjectHandle fileSpec;
        for (QPDFObjectHandle candidate : embeddedFileSpecs(pdf)) {
            if (fileSpecName(candidate) == request.attachmentName) {
                fileSpec = candidate;
                break;
            }
        }
        if (!fileSpec.isDictionary()) {
            return fail(QStringLiteral("Attachment not found"),
                        QStringLiteral("No embedded file is named \"%1\".").arg(request.attachmentName));
        }

        QPDFObjectHandle stream = embeddedStream(fileSpec);
        if (!stream.isStream()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The attachment has no file data"),
                        QStringLiteral("Its embedded file stream is missing."));
        }

        qint64 declaredSize = -1;
        QPDFObjectHandle size = stream.getKey("/Params").getKey("/Size");
        if (!size.isInteger()) {
            size = stream.getKey("/Length");
        }
        if (size.isInteger()) {
            declaredSize = static_cast<qint64>(size.getIntValue());
        }
        if (declaredSize > request.maxBytes) {
            return fail(ErrorCode::ResourceLimit,
                        QStringLiteral("The attachment is too large"),
                        QStringLiteral("It is %1 bytes; the limit is %2 bytes.")
                            .arg(declaredSize)
                            .arg(request.maxBytes));
        }

        // Never trust the declared size alone: check the decoded data too.
        std::shared_ptr<Buffer> data = stream.getStreamData(qpdf_dl_all);
        if (!data) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The attachment could not be decoded"),
                        QStringLiteral("Its embedded file stream is unreadable."));
        }
        const qint64 actualSize = static_cast<qint64>(data->getSize());
        if (actualSize > request.maxBytes) {
            return fail(ErrorCode::ResourceLimit,
                        QStringLiteral("The attachment is too large"),
                        QStringLiteral("It is %1 bytes; the limit is %2 bytes.")
                            .arg(actualSize)
                            .arg(request.maxBytes));
        }

        // The name was validated, but re-check the resolved path so a future
        // change to name handling cannot escape the chosen directory.
        const QString target = QDir(destination.absoluteFilePath()).absoluteFilePath(request.attachmentName);
        const QString canonicalDirectory = destination.canonicalFilePath();
        const QString canonicalParent = QFileInfo(target).absoluteDir().canonicalFilePath();
#ifdef Q_OS_WIN
        const bool inside = canonicalParent.compare(canonicalDirectory, Qt::CaseInsensitive) == 0;
#else
        const bool inside = canonicalParent == canonicalDirectory;
#endif
        if (!inside) {
            return fail(ErrorCode::PermissionDenied,
                        QStringLiteral("The attachment would be written outside the chosen folder"),
                        request.attachmentName);
        }
        if (QFileInfo::exists(target)) {
            return fail(QStringLiteral("A file with that name already exists"),
                        QStringLiteral("Choose another folder or remove \"%1\" first.")
                            .arg(request.attachmentName));
        }

        QSaveFile output(target);
        if (!output.open(QIODevice::WriteOnly)) {
            return fail(ErrorCode::PermissionDenied,
                        QStringLiteral("The attachment could not be written"),
                        output.errorString());
        }
        if (output.write(reinterpret_cast<const char *>(data->getBuffer()), actualSize) != actualSize) {
            output.cancelWriting();
            return fail(QStringLiteral("The attachment could not be written"),
                        output.errorString());
        }
        if (!output.commit()) {
            return fail(QStringLiteral("The attachment could not be written"),
                        output.errorString());
        }
        return target;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The attachment could not be extracted"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

} // namespace averunie
