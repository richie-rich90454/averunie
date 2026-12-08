#include "FormatDetector.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>

namespace averunie {
namespace {

struct FormatDescriptor
{
    DocumentFormat format;
    const char *id;
    const char *displayName;
    const char *mimeType;
    const char *extensions;
};

const FormatDescriptor kDescriptors[] = {
    {DocumentFormat::Pdf, "pdf", "PDF document", "application/pdf", "pdf"},
    {DocumentFormat::Png, "png", "PNG image", "image/png", "png"},
    {DocumentFormat::Jpeg, "jpeg", "JPEG image", "image/jpeg", "jpg,jpeg,jpe"},
    {DocumentFormat::Tiff, "tiff", "TIFF image", "image/tiff", "tif,tiff"},
    {DocumentFormat::Bmp, "bmp", "Bitmap image", "image/bmp", "bmp"},
    {DocumentFormat::Svg, "svg", "SVG image", "image/svg+xml", "svg"},
    {DocumentFormat::Docx, "docx", "Word document", "application/vnd.openxmlformats-officedocument.wordprocessingml.document", "docx"},
    {DocumentFormat::Xlsx, "xlsx", "Excel workbook", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", "xlsx"},
    {DocumentFormat::Pptx, "pptx", "PowerPoint presentation", "application/vnd.openxmlformats-officedocument.presentationml.presentation", "pptx"},
    {DocumentFormat::Odt, "odt", "OpenDocument text", "application/vnd.oasis.opendocument.text", "odt"},
    {DocumentFormat::Ods, "ods", "OpenDocument spreadsheet", "application/vnd.oasis.opendocument.spreadsheet", "ods"},
    {DocumentFormat::Odp, "odp", "OpenDocument presentation", "application/vnd.oasis.opendocument.presentation", "odp"},
    {DocumentFormat::Epub, "epub", "EPUB book", "application/epub+zip", "epub"},
    {DocumentFormat::Html, "html", "HTML document", "text/html", "html,htm,xhtml"},
    {DocumentFormat::Markdown, "markdown", "Markdown document", "text/markdown", "md,markdown"},
    {DocumentFormat::Text, "text", "Plain text", "text/plain", "txt,log"},
    {DocumentFormat::Csv, "csv", "CSV table", "text/csv", "csv"},
    {DocumentFormat::Tsv, "tsv", "TSV table", "text/tab-separated-values", "tsv"},
    {DocumentFormat::Xml, "xml", "XML document", "application/xml", "xml"},
    {DocumentFormat::Json, "json", "JSON document", "application/json", "json"},
    {DocumentFormat::Yaml, "yaml", "YAML document", "application/yaml", "yaml,yml"},
    {DocumentFormat::Rtf, "rtf", "Rich Text document", "application/rtf", "rtf"},
};

FormatInfo infoFromDescriptor(const FormatDescriptor &descriptor)
{
    FormatInfo info;
    info.format = descriptor.format;
    info.id = QString::fromLatin1(descriptor.id);
    info.displayName = QString::fromLatin1(descriptor.displayName);
    info.mimeType = QString::fromLatin1(descriptor.mimeType);
    info.extensions = QString::fromLatin1(descriptor.extensions).split(QLatin1Char(','), Qt::SkipEmptyParts);
    return info;
}

} // namespace

FormatInfo FormatDetector::infoFor(DocumentFormat format)
{
    for (const FormatDescriptor &descriptor : kDescriptors) {
        if (descriptor.format == format) {
            return infoFromDescriptor(descriptor);
        }
    }
    FormatInfo unknown;
    unknown.format = DocumentFormat::Unknown;
    unknown.id = QStringLiteral("unknown");
    unknown.displayName = QStringLiteral("Unknown document");
    unknown.mimeType = QStringLiteral("application/octet-stream");
    return unknown;
}

QString FormatDetector::displayNameForId(const QString &id)
{
    for (const FormatDescriptor &descriptor : kDescriptors) {
        if (id.compare(QString::fromLatin1(descriptor.id), Qt::CaseInsensitive) == 0) {
            return QString::fromLatin1(descriptor.displayName);
        }
    }
    return id;
}

DocumentFormat FormatDetector::fromExtension(const QString &extension)
{
    const QString normalized = extension.toLower();
    for (const FormatDescriptor &descriptor : kDescriptors) {
        const QStringList extensions = QString::fromLatin1(descriptor.extensions).split(QLatin1Char(','));
        if (extensions.contains(normalized)) {
            return descriptor.format;
        }
    }
    return DocumentFormat::Unknown;
}

FormatInfo FormatDetector::detect(const QString &path)
{
    QByteArray header;
    if (QFile file(path); file.open(QIODevice::ReadOnly)) {
        header = file.read(1024);
    }
    return detect(path, header);
}

FormatInfo FormatDetector::detect(const QString &path, const QByteArray &header)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    const DocumentFormat byExtension = fromExtension(suffix);

    auto startsWith = [&header](const char *magic) {
        const QByteArray magicBytes(magic);
        return header.startsWith(magicBytes);
    };

    if (startsWith("%PDF-")) {
        return infoFor(DocumentFormat::Pdf);
    }
    if (startsWith("\x89PNG\r\n\x1a\n")) {
        return infoFor(DocumentFormat::Png);
    }
    if (startsWith("\xFF\xD8\xFF")) {
        return infoFor(DocumentFormat::Jpeg);
    }
    if (header.startsWith(QByteArray("II*\0", 4)) || header.startsWith(QByteArray("MM\0*", 4))) {
        return infoFor(DocumentFormat::Tiff);
    }
    if (startsWith("BM")) {
        return infoFor(DocumentFormat::Bmp);
    }
    if (startsWith("PK\x03\x04")) {
        // ZIP-based packages are distinguished by the extension; the package
        // content is validated later by the adapter that opens it.
        switch (byExtension) {
        case DocumentFormat::Docx:
        case DocumentFormat::Xlsx:
        case DocumentFormat::Pptx:
        case DocumentFormat::Odt:
        case DocumentFormat::Ods:
        case DocumentFormat::Odp:
        case DocumentFormat::Epub:
            return infoFor(byExtension);
        default:
            return infoFor(DocumentFormat::Epub);
        }
    }
    if (header.contains("{\\rtf")) {
        return infoFor(DocumentFormat::Rtf);
    }
    return infoFor(byExtension);
}

QStringList FormatDetector::supportedExtensions()
{
    QStringList result;
    for (const FormatDescriptor &descriptor : kDescriptors) {
        result += QString::fromLatin1(descriptor.extensions).split(QLatin1Char(','));
    }
    result.removeDuplicates();
    return result;
}

QString FormatDetector::fileDialogFilter()
{
    QStringList patterns;
    for (const QString &extension : supportedExtensions()) {
        patterns << QStringLiteral("*.") + extension;
    }
    return QStringLiteral("Supported documents (") + patterns.join(QLatin1Char(' '))
        + QStringLiteral(");;All files (*)");
}

} // namespace averunie
