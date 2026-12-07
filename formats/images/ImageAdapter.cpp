#include "ImageAdapter.h"

#include <QFileInfo>
#include <QImageReader>

namespace averunie {

bool ImageAdapter::supports(DocumentFormat format) const
{
    switch (format) {
    case DocumentFormat::Png:
    case DocumentFormat::Jpeg:
    case DocumentFormat::Tiff:
    case DocumentFormat::Bmp:
        return true;
#ifdef AVERUNIE_HAVE_QT_SVG
    case DocumentFormat::Svg:
        return true;
#endif
    default:
        return false;
    }
}

AdapterCapabilities ImageAdapter::capabilities() const
{
    AdapterCapabilities capabilities;
    capabilities.canExtractImages = true;
    capabilities.canRender = true;
    capabilities.notes << QStringLiteral("Images can be recognized with OCR once an OCR engine is configured.");
    return capabilities;
}

Result<Document> ImageAdapter::load(const QString &path, const LoadOptions &options) const
{
    Q_UNUSED(options);
    QImageReader reader(path);
    reader.setAutoDetectImageFormat(true);
    if (!reader.canRead()) {
        return fail(QStringLiteral("Could not read the image"),
                    QStringLiteral("%1: %2").arg(path, reader.errorString()));
    }

    Document document;
    document.sourcePath = QFileInfo(path).absoluteFilePath();
    document.displayName = QFileInfo(path).fileName();
    document.format = QStringLiteral("image");
    document.mimeType = QString::fromLatin1(reader.format());
    document.producerAdapter = id();
    document.provenance = Provenance::Extracted;

    const int imageCount = qMax(1, reader.imageCount());
    for (int index = 0; index < imageCount; ++index) {
        if (index > 0 && !reader.jumpToImage(index)) {
            break;
        }
        const QSize size = reader.size();
        Page page;
        page.id = static_cast<ObjectId>(index + 1);
        page.index = index;
        page.sizePoints = QSizeF(size.width() * 0.75, size.height() * 0.75);

        Block block;
        block.id = page.id * 100;
        block.type = BlockType::Image;
        block.image.pixelSize = QSizeF(size);
        block.image.mimeType = document.mimeType;
        block.image.altText = QStringLiteral("Image from %1, page %2").arg(document.displayName).arg(index + 1);
        block.image.sourceReference = QStringLiteral("%1#page=%2").arg(path).arg(index + 1);
        block.provenance = Provenance::Extracted;
        page.blocks.append(block);
        document.pages.append(page);
    }

    document.metadata.pageCount = document.pages.size();
    return document;
}

} // namespace averunie
