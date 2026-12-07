#include <gtest/gtest.h>

#include <QDateTime>
#include <QFile>
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QTimeZone>

#if defined(AVERUNIE_HAVE_QT_PDF)
#include <QPdfDocument>
#endif

#include <optional>

#include "core/domain/DocumentModel.h"
#include "formats/archive/ZipArchive.h"
#include "formats/office/DocxAdapter.h"
#include "processing/export/DocumentExporter.h"

namespace averunie {
namespace {

TextSpan makeSpan(ObjectId id, const QString &text)
{
    TextSpan span;
    span.id = id;
    span.text = text;
    return span;
}

Document makeDocument()
{
    Document document;
    document.id = 42;
    document.sourcePath = QStringLiteral("C:/documents/sample.txt");
    document.displayName = QStringLiteral("Sample document");
    document.format = QStringLiteral("text");
    document.mimeType = QStringLiteral("text/plain");
    document.metadata.title = QStringLiteral("Sample title");
    document.metadata.author = QStringLiteral("Ada Lovelace");
    document.metadata.subject = QStringLiteral("Export tests");
    document.metadata.keywords = QStringLiteral("export, test");
    document.metadata.language = QStringLiteral("en");
    document.metadata.created = QDateTime(QDate(2024, 5, 1), QTime(10, 30), QTimeZone::UTC);
    document.metadata.modified = QDateTime(QDate(2024, 5, 2), QTime(11, 45), QTimeZone::UTC);
    document.metadata.pageCount = 1;

    Page page;
    page.id = 1;
    page.index = 0;
    page.plainText = QStringLiteral("Heading\nA paragraph.\nFirst item\nSecond item\nName, Value");

    Block heading;
    heading.id = 1;
    heading.type = BlockType::Heading;
    heading.headingLevel = 1;
    heading.text = QStringLiteral("Heading");

    Block paragraph;
    paragraph.id = 2;
    paragraph.type = BlockType::Paragraph;
    paragraph.text = QStringLiteral("A paragraph.");

    Block list;
    list.id = 3;
    list.type = BlockType::List;
    ListItem firstItem;
    firstItem.marker = QStringLiteral("-");
    firstItem.spans.append(makeSpan(4, QStringLiteral("First item")));
    ListItem secondItem;
    secondItem.marker = QStringLiteral("-");
    secondItem.spans.append(makeSpan(5, QStringLiteral("Second item")));
    list.listItems.append(firstItem);
    list.listItems.append(secondItem);

    Block table;
    table.id = 6;
    table.type = BlockType::Table;
    table.table.rows = 2;
    table.table.columns = 2;

    TableCell headerName;
    headerName.id = 7;
    headerName.row = 0;
    headerName.column = 0;
    headerName.header = true;
    headerName.text = QStringLiteral("Name");
    TableCell headerValue;
    headerValue.id = 8;
    headerValue.row = 0;
    headerValue.column = 1;
    headerValue.header = true;
    headerValue.text = QStringLiteral("Value");
    TableCell dataName;
    dataName.id = 9;
    dataName.row = 1;
    dataName.column = 0;
    dataName.text = QStringLiteral("Alice, Jr.");
    TableCell dataValue;
    dataValue.id = 10;
    dataValue.row = 1;
    dataValue.column = 1;
    dataValue.text = QStringLiteral("He said \"hello\"");
    table.table.cells = QVector<TableCell>{headerName, headerValue, dataName, dataValue};

    page.blocks = QVector<Block>{heading, paragraph, list, table};
    document.pages.append(page);
    return document;
}

std::optional<QByteArray> readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    return file.readAll();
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

int loadedBlockCount(const Document &document)
{
    int blocks = 0;
    for (const Page &page : document.pages) {
        blocks += static_cast<int>(page.blocks.size());
    }
    return blocks;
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

TEST(ExportFormatsTest, PdfIsWrittenAndReopens)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        makeDocument(), ExportFormat::Pdf, directory.filePath(QStringLiteral("sample.pdf")));

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    const std::optional<QByteArray> bytes = readFile(result.outputPath);
    ASSERT_TRUE(bytes.has_value());
    EXPECT_TRUE(bytes->startsWith("%PDF-"));
    EXPECT_EQ(result.format, ExportFormat::Pdf);
    EXPECT_EQ(result.preserved.headings, 1);
    EXPECT_EQ(result.preserved.tables, 1);

#if defined(AVERUNIE_HAVE_QT_PDF)
    QPdfDocument pdf;
    ASSERT_EQ(pdf.load(result.outputPath), QPdfDocument::Error::None);
    EXPECT_GE(pdf.pageCount(), 1);
#endif
}

TEST(ExportFormatsTest, EpubPackageHasRequiredEntriesAndEscapesText)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    Document document = makeDocument();
    document.pages[0].blocks[1].text = QStringLiteral("<script>alert(\"x\")</script> & more");

    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        document, ExportFormat::Epub, directory.filePath(QStringLiteral("sample.epub")));

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    ZipArchive archive;
    const Status opened = archive.open(result.outputPath);
    ASSERT_TRUE(opened) << opened.error().toString().toStdString();
    const QStringList names = archive.entryNames();
    ASSERT_FALSE(names.isEmpty());
    EXPECT_EQ(names.first(), QStringLiteral("mimetype"));

    const QStringList required{
        QStringLiteral("META-INF/container.xml"),
        QStringLiteral("OEBPS/content.opf"),
        QStringLiteral("OEBPS/nav.xhtml"),
        QStringLiteral("OEBPS/style.css"),
        QStringLiteral("OEBPS/chapter1.xhtml")};
    for (const QString &name : required) {
        EXPECT_TRUE(archive.contains(name)) << name.toStdString();
    }

    const Result<QByteArray> mimetype = archive.read(QStringLiteral("mimetype"));
    ASSERT_TRUE(mimetype);
    EXPECT_EQ(*mimetype, QByteArray("application/epub+zip"));

    const Result<QByteArray> chapter = archive.read(QStringLiteral("OEBPS/chapter1.xhtml"));
    ASSERT_TRUE(chapter);
    const QString chapterText = QString::fromUtf8(*chapter);
    EXPECT_TRUE(chapterText.contains(QStringLiteral("&lt;script&gt;")));
    EXPECT_FALSE(chapterText.contains(QStringLiteral("<script>")));
    EXPECT_TRUE(chapterText.contains(QStringLiteral("&amp; more")));
    EXPECT_TRUE(chapterText.contains(QStringLiteral("</html>")));

    const Result<QByteArray> opf = archive.read(QStringLiteral("OEBPS/content.opf"));
    ASSERT_TRUE(opf);
    EXPECT_TRUE(QString::fromUtf8(*opf).contains(QStringLiteral("<package")));
}

TEST(ExportFormatsTest, DocxRoundTripsThroughDocxAdapter)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    Document document = makeDocument();
    document.pages[0].blocks[1].text = QStringLiteral("A & B < C");

    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        document, ExportFormat::Docx, directory.filePath(QStringLiteral("sample.docx")));

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    ZipArchive archive;
    ASSERT_TRUE(archive.open(result.outputPath));
    EXPECT_TRUE(archive.contains(QStringLiteral("[Content_Types].xml")));
    EXPECT_TRUE(archive.contains(QStringLiteral("_rels/.rels")));
    EXPECT_TRUE(archive.contains(QStringLiteral("docProps/core.xml")));

    const Result<QByteArray> documentXml = archive.read(QStringLiteral("word/document.xml"));
    ASSERT_TRUE(documentXml);
    const QString xml = QString::fromUtf8(*documentXml);
    EXPECT_TRUE(xml.contains(QStringLiteral("w:pStyle w:val=\"Heading1\"")));
    EXPECT_TRUE(xml.contains(QStringLiteral("<w:tbl>")));
    EXPECT_TRUE(xml.contains(QStringLiteral("A &amp; B &lt; C")));
    EXPECT_FALSE(xml.contains(QStringLiteral("A & B < C")));

    DocxAdapter adapter;
    const Result<Document> loaded = adapter.load(result.outputPath, LoadOptions{});
    ASSERT_TRUE(loaded) << loaded.error().toString().toStdString();
    // heading + paragraph + two list items + table
    EXPECT_EQ(loadedBlockCount(*loaded), 5);
}

TEST(ExportFormatsTest, ReportsUnsupportedFeaturesHonestly)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    Document document = makeDocument();
    Block image;
    image.id = 20;
    image.type = BlockType::Image;
    image.image.altText = QStringLiteral("A diagram");
    image.image.sourceReference = QStringLiteral("images/diagram.png");
    Block formula;
    formula.id = 21;
    formula.type = BlockType::Formula;
    formula.text = QStringLiteral("E = mc^2");
    document.pages[0].blocks.append(image);
    document.pages[0].blocks.append(formula);

    DocumentExporter exporter;
    const QVector<ExportFormat> formats{ExportFormat::Pdf, ExportFormat::Epub,
                                       ExportFormat::Docx};
    for (const ExportFormat format : formats) {
        const ExportResult result = exporter.exportDocument(
            document, format,
            directory.filePath(QStringLiteral("sample.%1")
                                   .arg(DocumentExporter::defaultExtension(format))));
        ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
        EXPECT_TRUE(hasUnsupported(result, QStringLiteral("Embedded image data")))
            << DocumentExporter::formatName(format).toStdString();
        EXPECT_TRUE(hasUnsupported(result, QStringLiteral("Mathematical structure")))
            << DocumentExporter::formatName(format).toStdString();
        EXPECT_EQ(result.preserved.images, 1);
        EXPECT_EQ(result.preserved.formulas, 1);
    }
}

TEST(ExportFormatsTest, ExtensionsAndNamesAreDefined)
{
    EXPECT_EQ(DocumentExporter::defaultExtension(ExportFormat::Pdf), QStringLiteral("pdf"));
    EXPECT_EQ(DocumentExporter::defaultExtension(ExportFormat::Epub), QStringLiteral("epub"));
    EXPECT_EQ(DocumentExporter::defaultExtension(ExportFormat::Docx), QStringLiteral("docx"));
    EXPECT_EQ(DocumentExporter::formatName(ExportFormat::Pdf), QStringLiteral("PDF"));
    EXPECT_EQ(DocumentExporter::formatName(ExportFormat::Epub), QStringLiteral("EPUB"));
    EXPECT_FALSE(DocumentExporter::formatName(ExportFormat::Docx).isEmpty());
}

} // namespace
} // namespace averunie
