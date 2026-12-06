#include "PdfAdapter.h"

#include <QFileInfo>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfSelection>
#endif

namespace averunie {

AdapterCapabilities PdfAdapter::capabilities() const
{
    AdapterCapabilities capabilities;
#ifdef AVERUNIE_HAVE_QT_PDF
    capabilities.canReadStructure = true;
    capabilities.canExtractText = true;
    capabilities.canRender = true;
    capabilities.notes << QStringLiteral("Password-protected documents require the document password.");
#else
    capabilities.notes << QStringLiteral("Qt PDF is not available in this build.");
#endif
    return capabilities;
}

Result<Document> PdfAdapter::load(const QString &path, const LoadOptions &options) const
{
#ifndef AVERUNIE_HAVE_QT_PDF
    Q_UNUSED(path);
    Q_UNUSED(options);
    return fail(QStringLiteral("PDF support is not available"),
                QStringLiteral("This build was compiled without Qt PDF."));
#else
    QPdfDocument pdf;
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if (!options.password.isEmpty()) {
        pdf.setPassword(options.password);
    }
#endif
    const QPdfDocument::Error error = pdf.load(path);
    if (error == QPdfDocument::Error::IncorrectPassword
        || error == QPdfDocument::Error::UnsupportedSecurityScheme) {
        return fail(ErrorCode::PasswordRequired, QStringLiteral("This PDF is password protected"),
                    QStringLiteral("Enter the document password to open %1.").arg(QFileInfo(path).fileName()));
    }
    if (error != QPdfDocument::Error::None) {
        return fail(QStringLiteral("Could not open the PDF"),
                    QStringLiteral("The file may be damaged or use an unsupported PDF feature."));
    }

    Document document;
    document.sourcePath = QFileInfo(path).absoluteFilePath();
    document.displayName = QFileInfo(path).fileName();
    document.format = QStringLiteral("pdf");
    document.mimeType = QStringLiteral("application/pdf");
    document.producerAdapter = id();
    document.provenance = Provenance::Extracted;

    auto meta = [&pdf](QPdfDocument::MetaDataField field) {
        return pdf.metaData(field).toString();
    };
    document.metadata.title = meta(QPdfDocument::MetaDataField::Title);
    document.metadata.author = meta(QPdfDocument::MetaDataField::Author);
    document.metadata.subject = meta(QPdfDocument::MetaDataField::Subject);
    document.metadata.keywords = meta(QPdfDocument::MetaDataField::Keywords);
    document.metadata.creator = meta(QPdfDocument::MetaDataField::Creator);
    document.metadata.producer = meta(QPdfDocument::MetaDataField::Producer);
    document.metadata.created = QDateTime::fromString(meta(QPdfDocument::MetaDataField::CreationDate), Qt::ISODate);
    document.metadata.modified = QDateTime::fromString(meta(QPdfDocument::MetaDataField::ModificationDate), Qt::ISODate);

    int pageCount = pdf.pageCount();
    if (options.maximumPages > 0) {
        pageCount = qMin(pageCount, options.maximumPages);
    }
    document.metadata.pageCount = pageCount;
    document.pages.reserve(pageCount);

    for (int index = 0; index < pageCount; ++index) {
        Page page;
        page.id = static_cast<ObjectId>(index + 1);
        page.index = index;
        page.sizePoints = pdf.pagePointSize(index);
        if (options.extractText) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
            page.plainText = pdf.getAllText(index).text();
#else
            page.plainText = pdf.getSelection(index, QPointF(0, 0), page.sizePoints).text();
#endif
            QString current;
            const QStringList lines = page.plainText.split(QLatin1Char('\n'));
            int blockIndex = 0;
            auto flush = [&]() {
                const QString trimmed = current.trimmed();
                if (!trimmed.isEmpty()) {
                    Block block;
                    block.id = page.id * 1000 + static_cast<ObjectId>(++blockIndex);
                    block.type = BlockType::Paragraph;
                    block.text = trimmed;
                    block.readingOrder = blockIndex;
                    block.provenance = Provenance::Extracted;
                    page.blocks.append(block);
                }
                current.clear();
            };
            for (const QString &line : lines) {
                if (line.trimmed().isEmpty()) {
                    flush();
                } else {
                    if (!current.isEmpty()) {
                        current += QLatin1Char(' ');
                    }
                    current += line.trimmed();
                }
            }
            flush();
        }
        document.pages.append(page);
    }

    return document;
#endif
}

} // namespace averunie
