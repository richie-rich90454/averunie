#include <gtest/gtest.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QRectF>
#include <QTemporaryDir>

#if defined(AVERUNIE_HAVE_QT_PDF)
#include <QPdfDocument>
#endif

#include <algorithm>
#include <optional>

#include "core/domain/DocumentModel.h"
#include "formats/pdf/PdfAdapter.h"
#include "processing/export/DocumentExporter.h"

namespace averunie {
namespace {

QString writeTextPdf(const QString &path, int pages)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setTitle(QStringLiteral("Generated test document"));
    QPainter painter;
    if (!painter.begin(&writer)) {
        return {};
    }
    QFont font;
    font.setPointSize(24);
    painter.setFont(font);
    for (int index = 0; index < pages; ++index) {
        if (index > 0 && !writer.newPage()) {
            painter.end();
            return {};
        }
        painter.drawText(QRectF(40, 40, 480, 200), Qt::AlignLeft | Qt::AlignTop,
                         QStringLiteral("Page %1 extractable text").arg(index + 1));
    }
    painter.end();
    return path;
}

std::optional<Document> loadPdf(const QString &path)
{
    PdfAdapter adapter;
    const Result<Document> loaded = adapter.load(path, LoadOptions{});
    if (!loaded) {
        return std::nullopt;
    }
    return *loaded;
}

QString failureSummary(const ExportResult &result)
{
    return result.validation.failures.join(QStringLiteral("; "));
}

bool hasUnsupported(const ExportResult &result, const QString &feature)
{
    for (const UnsupportedFeature &item : result.unsupported) {
        if (item.feature == feature) {
            return true;
        }
    }
    return false;
}

QStringList filesIn(const QString &path)
{
    QDir directory(path);
    if (!directory.exists()) {
        return {};
    }
    return directory.entryList(QDir::Files, QDir::Name);
}

} // namespace
} // namespace averunie

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", QByteArray("offscreen"));
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

namespace averunie {
namespace {

TEST(ImageExportTest, OriginalImagePdfHasOnePagePerSourcePageAndNoText)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString sourcePath = writeTextPdf(directory.filePath(QStringLiteral("source.pdf")), 3);
    ASSERT_FALSE(sourcePath.isEmpty());

    const std::optional<Document> document = loadPdf(sourcePath);
    ASSERT_TRUE(document.has_value());

    DocumentExporter exporter;
    const QString outputPath = directory.filePath(QStringLiteral("image-only.pdf"));
    const ExportResult result =
        exporter.exportDocument(*document, ExportFormat::OriginalImagePdf, outputPath);

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    EXPECT_FALSE(result.errorCode.has_value());
    EXPECT_EQ(result.preserved.pages, 3);
    EXPECT_TRUE(hasUnsupported(result, QStringLiteral("Selectable text")));

    QFile file(outputPath);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_TRUE(file.read(5).startsWith("%PDF-"));

#if defined(AVERUNIE_HAVE_QT_PDF)
    QPdfDocument source;
    ASSERT_EQ(source.load(sourcePath), QPdfDocument::Error::None);
    QPdfDocument pdf;
    ASSERT_EQ(pdf.load(outputPath), QPdfDocument::Error::None);
    ASSERT_EQ(pdf.pageCount(), 3);
    for (int index = 0; index < pdf.pageCount(); ++index) {
        EXPECT_TRUE(pdf.getAllText(index).text().trimmed().isEmpty())
            << "page " << index << " has extractable text";
        const QSizeF expected = source.pagePointSize(index);
        const QSizeF actual = pdf.pagePointSize(index);
        EXPECT_NEAR(actual.width(), expected.width(), 2.0);
        EXPECT_NEAR(actual.height(), expected.height(), 2.0);
    }
#endif
}

TEST(ImageExportTest, PageImagesWritesOneBoundedImagePerPage)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString sourcePath = writeTextPdf(directory.filePath(QStringLiteral("source.pdf")), 2);
    ASSERT_FALSE(sourcePath.isEmpty());

    const std::optional<Document> document = loadPdf(sourcePath);
    ASSERT_TRUE(document.has_value());

    ExportOptions options;
    options.maximumImageDimension = 300;
    const QString outputDirectory = directory.filePath(QStringLiteral("pages"));
    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        *document, ExportFormat::PageImages, outputDirectory, options);

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    ASSERT_EQ(result.outputFiles.size(), 2);
    EXPECT_EQ(filesIn(outputDirectory).size(), 2);
    EXPECT_EQ(QFileInfo(result.outputFiles.at(0)).fileName(), QStringLiteral("page-001.png"));
    EXPECT_EQ(QFileInfo(result.outputFiles.at(1)).fileName(), QStringLiteral("page-002.png"));

    for (const QString &path : result.outputFiles) {
        const QImage image(path);
        ASSERT_FALSE(image.isNull()) << path.toStdString();
        EXPECT_LE(std::max(image.width(), image.height()), 300);
        EXPECT_GT(image.width(), 0);
        EXPECT_GT(image.height(), 0);
    }
}

TEST(ImageExportTest, UnsupportedSourceReturnsError)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString textPath = directory.filePath(QStringLiteral("notes.txt"));
    QFile file(textPath);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("This is not a PDF.");
    file.close();

    Document document;
    document.sourcePath = textPath;
    document.displayName = QStringLiteral("notes.txt");
    document.format = QStringLiteral("text");
    Page page;
    page.plainText = QStringLiteral("Some text");
    document.pages.append(page);

    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        document, ExportFormat::OriginalImagePdf, directory.filePath(QStringLiteral("out.pdf")));

    EXPECT_FALSE(result.succeeded());
    EXPECT_FALSE(result.written);
    EXPECT_FALSE(result.validation.failures.isEmpty());
    ASSERT_TRUE(result.errorCode.has_value());
    EXPECT_EQ(*result.errorCode, ErrorCode::UnsupportedFormat);
}

TEST(ImageExportTest, PageCapReturnsResourceLimit)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString sourcePath = writeTextPdf(directory.filePath(QStringLiteral("source.pdf")), 3);
    ASSERT_FALSE(sourcePath.isEmpty());

    const std::optional<Document> document = loadPdf(sourcePath);
    ASSERT_TRUE(document.has_value());

    ExportOptions options;
    options.maximumPages = 2;
    const QString outputDirectory = directory.filePath(QStringLiteral("pages"));
    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        *document, ExportFormat::PageImages, outputDirectory, options);

    EXPECT_FALSE(result.succeeded());
    EXPECT_FALSE(result.written);
    ASSERT_TRUE(result.errorCode.has_value());
    EXPECT_EQ(*result.errorCode, ErrorCode::ResourceLimit);
    EXPECT_TRUE(filesIn(outputDirectory).isEmpty());
}

TEST(ImageExportTest, ExtractedImagesCopiesProvidedImagesAndReportsSkipped)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    QImage provided(7, 5, QImage::Format_RGB32);
    provided.fill(Qt::red);
    const QString imagePath = directory.filePath(QStringLiteral("provided.png"));
    ASSERT_TRUE(provided.save(imagePath));

    Document document;
    document.sourcePath = directory.filePath(QStringLiteral("sample.txt"));
    document.format = QStringLiteral("text");
    Page page;
    Block available;
    available.type = BlockType::Image;
    available.image.sourceReference = imagePath;
    Block missing;
    missing.type = BlockType::Image;
    missing.image.sourceReference = QStringLiteral("images/missing.png");
    page.blocks = QVector<Block>{available, missing};
    document.pages.append(page);

    const QString outputDirectory = directory.filePath(QStringLiteral("images"));
    DocumentExporter exporter;
    const ExportResult result =
        exporter.exportDocument(document, ExportFormat::ExtractedImages, outputDirectory);

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    ASSERT_EQ(result.outputFiles.size(), 1);
    EXPECT_EQ(result.preserved.images, 1);
    EXPECT_TRUE(hasUnsupported(result, QStringLiteral("Unavailable image data")));

    const QImage exported(result.outputFiles.first());
    ASSERT_FALSE(exported.isNull());
    EXPECT_EQ(exported.size(), QSize(7, 5));
}

TEST(ImageExportTest, FormatsReportExtensionsAndMultiFile)
{
    EXPECT_TRUE(DocumentExporter::isMultiFile(ExportFormat::PageImages));
    EXPECT_TRUE(DocumentExporter::isMultiFile(ExportFormat::ExtractedImages));
    EXPECT_FALSE(DocumentExporter::isMultiFile(ExportFormat::OriginalImagePdf));
    EXPECT_EQ(DocumentExporter::defaultExtension(ExportFormat::OriginalImagePdf),
              QStringLiteral("pdf"));
    EXPECT_FALSE(DocumentExporter::formatName(ExportFormat::PageImages).isEmpty());
    EXPECT_FALSE(DocumentExporter::formatName(ExportFormat::ExtractedImages).isEmpty());
}

} // namespace
} // namespace averunie
