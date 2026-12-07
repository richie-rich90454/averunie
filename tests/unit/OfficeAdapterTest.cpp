#include <gtest/gtest.h>

#include <QByteArray>
#include <QFile>
#include <QPair>
#include <QTemporaryDir>
#include <QVector>

#include "formats/archive/ZipArchive.h"
#include "formats/epub/EpubAdapter.h"
#include "formats/office/DocxAdapter.h"
#include "formats/office/OfficePackage.h"

namespace averunie {
namespace {

// --- Minimal stored-only ZIP writer used by the package fixtures -------------

quint32 crc32(const QByteArray &data)
{
    quint32 crc = 0xFFFFFFFFu;
    for (const char byte : data) {
        const quint32 value = static_cast<quint8>(byte);
        crc ^= value;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

void appendU16(QByteArray &out, unsigned int value)
{
    out.append(static_cast<char>(value & 0xFFu));
    out.append(static_cast<char>((value >> 8) & 0xFFu));
}

void appendU32(QByteArray &out, quint32 value)
{
    out.append(static_cast<char>(value & 0xFFu));
    out.append(static_cast<char>((value >> 8) & 0xFFu));
    out.append(static_cast<char>((value >> 16) & 0xFFu));
    out.append(static_cast<char>((value >> 24) & 0xFFu));
}

QByteArray buildZip(const QVector<QPair<QString, QByteArray>> &entries)
{
    QByteArray archive;
    QByteArray central;
    for (const auto &entry : entries) {
        const QByteArray name = entry.first.toUtf8();
        const QByteArray data = entry.second;
        const quint32 checksum = crc32(data);
        const quint32 offset = static_cast<quint32>(archive.size());

        appendU32(archive, 0x04034b50u);
        appendU16(archive, 20);
        appendU16(archive, 0x0800);
        appendU16(archive, 0);
        appendU16(archive, 0);
        appendU16(archive, 0);
        appendU32(archive, checksum);
        appendU32(archive, static_cast<quint32>(data.size()));
        appendU32(archive, static_cast<quint32>(data.size()));
        appendU16(archive, static_cast<quint16>(name.size()));
        appendU16(archive, 0);
        archive.append(name);
        archive.append(data);

        appendU32(central, 0x02014b50u);
        appendU16(central, 20);
        appendU16(central, 20);
        appendU16(central, 0x0800);
        appendU16(central, 0);
        appendU16(central, 0);
        appendU16(central, 0);
        appendU32(central, checksum);
        appendU32(central, static_cast<quint32>(data.size()));
        appendU32(central, static_cast<quint32>(data.size()));
        appendU16(central, static_cast<quint16>(name.size()));
        appendU16(central, 0);
        appendU16(central, 0);
        appendU16(central, 0);
        appendU16(central, 0);
        appendU32(central, 0);
        appendU32(central, offset);
        central.append(name);
    }
    const quint32 centralOffset = static_cast<quint32>(archive.size());
    archive.append(central);
    appendU32(archive, 0x06054b50u);
    appendU16(archive, 0);
    appendU16(archive, 0);
    appendU16(archive, static_cast<quint16>(entries.size()));
    appendU16(archive, static_cast<quint16>(entries.size()));
    appendU32(archive, static_cast<quint32>(central.size()));
    appendU32(archive, centralOffset);
    appendU16(archive, 0);
    return archive;
}

QString writePackage(const QTemporaryDir &directory, const QString &fileName,
                     const QVector<QPair<QString, QByteArray>> &entries)
{
    const QString path = directory.filePath(fileName);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return {};
    }
    file.write(buildZip(entries));
    return path;
}

const LoadOptions kOptions{};

// --- Secure XML --------------------------------------------------------------

TEST(SecureXmlReader, AcceptsPlainDocument)
{
    const QByteArray xml = "<?xml version=\"1.0\"?><root><child>text</child></root>";
    SecureXmlReader reader(xml);
    int elements = 0;
    while (reader.readNext()) {
        if (reader.stream().isStartElement()) {
            ++elements;
        }
    }
    EXPECT_FALSE(reader.hasError());
    EXPECT_EQ(elements, 2);
}

TEST(SecureXmlReader, RejectsOversizedDocument)
{
    XmlLimits limits;
    limits.maximumBytes = 8;
    SecureXmlReader reader(QByteArray("<root><child/></root>"), limits);
    EXPECT_FALSE(reader.readNext());
    EXPECT_TRUE(reader.hasError());
}

TEST(SecureXmlReader, RejectsDeepNesting)
{
    QByteArray xml;
    for (int depth = 0; depth < 12; ++depth) {
        xml += "<a>";
    }
    for (int depth = 0; depth < 12; ++depth) {
        xml += "</a>";
    }
    XmlLimits limits;
    limits.maximumDepth = 4;
    SecureXmlReader reader(xml, limits);
    while (reader.readNext()) {
    }
    EXPECT_TRUE(reader.hasError());
}

TEST(SecureXmlReader, RejectsDocumentTypeByDefault)
{
    const QByteArray xml = "<!DOCTYPE root><root/>";
    SecureXmlReader reader(xml);
    while (reader.readNext()) {
    }
    EXPECT_TRUE(reader.hasError());
}

TEST(SecureXmlReader, RejectsExternalEntityReference)
{
    const QByteArray xml =
        "<!DOCTYPE root [<!ENTITY ext SYSTEM \"file:///does-not-exist\">]><root>&ext;</root>";
    XmlLimits limits;
    limits.allowDocumentType = true;
    SecureXmlReader reader(xml, limits);
    while (reader.readNext()) {
    }
    EXPECT_TRUE(reader.hasError());
}

TEST(SecureXmlReader, ReadsElementTextAndKeepsDepth)
{
    const QByteArray xml = "<root><value>hello</value><other>x</other></root>";
    XmlLimits limits;
    limits.maximumDepth = 3;
    SecureXmlReader reader(xml, limits);
    QString value;
    while (reader.readNext()) {
        if (reader.stream().isStartElement() && reader.stream().name() == QLatin1String("value")) {
            value = reader.readElementText();
        }
    }
    EXPECT_FALSE(reader.hasError());
    EXPECT_EQ(value, QStringLiteral("hello"));
}

TEST(XmlAttribute, FindsByLocalNameAndPrefix)
{
    const QByteArray xml = "<root xmlns:r=\"urn:r\" r:id=\"target\" plain=\"value\"/>";
    QXmlStreamReader reader(xml);
    ASSERT_TRUE(reader.readNextStartElement());
    const QXmlStreamAttributes attributes = reader.attributes();
    EXPECT_EQ(xmlAttribute(attributes, QStringLiteral("id"), QStringLiteral("r")),
              QStringLiteral("target"));
    EXPECT_EQ(xmlAttribute(attributes, QStringLiteral("plain")), QStringLiteral("value"));
    EXPECT_TRUE(xmlAttribute(attributes, QStringLiteral("missing")).isEmpty());
}

// --- ZIP path safety ---------------------------------------------------------

TEST(ZipArchive, RejectsUnsafeEntryPaths)
{
    EXPECT_TRUE(ZipArchive::isSafeEntryPath(QStringLiteral("word/document.xml")));
    EXPECT_TRUE(ZipArchive::isSafeEntryPath(QStringLiteral("word/media/")));
    EXPECT_FALSE(ZipArchive::isSafeEntryPath(QStringLiteral("../evil")));
    EXPECT_FALSE(ZipArchive::isSafeEntryPath(QStringLiteral("word/../../evil")));
    EXPECT_FALSE(ZipArchive::isSafeEntryPath(QStringLiteral("/absolute")));
    EXPECT_FALSE(ZipArchive::isSafeEntryPath(QStringLiteral("C:/windows")));
    EXPECT_FALSE(ZipArchive::isSafeEntryPath(QStringLiteral("word//document.xml")));
    EXPECT_FALSE(ZipArchive::isSafeEntryPath(QString()));
}

TEST(OfficePackage, ResolvesRelativeParts)
{
    EXPECT_EQ(OfficePackage::resolvePart(QStringLiteral("word/document.xml"),
                                         QStringLiteral("media/image1.png")),
              QStringLiteral("word/media/image1.png"));
    EXPECT_EQ(OfficePackage::resolvePart(QStringLiteral("OEBPS/content.opf"),
                                         QStringLiteral("Text/chapter1.xhtml")),
              QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    EXPECT_EQ(OfficePackage::resolvePart(QStringLiteral("word/document.xml"),
                                         QStringLiteral("../custom.xml")),
              QStringLiteral("custom.xml"));
    EXPECT_EQ(OfficePackage::relationshipsPartFor(QStringLiteral("word/document.xml")),
              QStringLiteral("word/_rels/document.xml.rels"));
    EXPECT_EQ(OfficePackage::relationshipsPartFor(QString()), QStringLiteral("_rels/.rels"));
}

// --- Package fixtures --------------------------------------------------------

QVector<QPair<QString, QByteArray>> docxFixture()
{
    const QByteArray relationships =
        "<?xml version=\"1.0\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" "
        "Target=\"word/document.xml\"/>"
        "</Relationships>";
    const QByteArray documentRelationships =
        "<?xml version=\"1.0\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId2\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink\" "
        "Target=\"https://example.com\" TargetMode=\"External\"/>"
        "<Relationship Id=\"rId3\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" "
        "Target=\"media/image1.png\"/>"
        "</Relationships>";
    const QByteArray document =
        "<?xml version=\"1.0\"?>"
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
        "xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" "
        "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
        "xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
        "<w:body>"
        "<w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr><w:r><w:t>Title</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>First paragraph.</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:numPr><w:ilvl w:val=\"0\"/></w:numPr></w:pPr>"
        "<w:r><w:t>List item</w:t></w:r></w:p>"
        "<w:tbl>"
        "<w:tr><w:tc><w:p><w:r><w:t>A1</w:t></w:r></w:p></w:tc>"
        "<w:tc><w:p><w:r><w:t>B1</w:t></w:r></w:p></w:tc></w:tr>"
        "<w:tr><w:tc><w:p><w:r><w:t>A2</w:t></w:r></w:p></w:tc>"
        "<w:tc><w:p><w:r><w:t>B2</w:t></w:r></w:p></w:tc></w:tr>"
        "</w:tbl>"
        "<w:p><w:hyperlink r:id=\"rId2\"><w:r><w:t>Example</w:t></w:r></w:hyperlink>"
        "<w:r><w:drawing><wp:inline><wp:docPr id=\"1\" name=\"Picture\" descr=\"Alt text\"/>"
        "<a:graphic><a:graphicData><pic:pic><pic:blipFill><a:blip r:embed=\"rId3\"/>"
        "</pic:blipFill></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r></w:p>"
        "</w:body></w:document>";
    const QByteArray core =
        "<?xml version=\"1.0\"?>"
        "<cp:coreProperties "
        "xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
        "xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<dc:title>Fixture title</dc:title><dc:creator>Test Author</dc:creator>"
        "<dc:language>en-US</dc:language></cp:coreProperties>";

    const QByteArray contentTypes =
        "<?xml version=\"1.0\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" "
        "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Default Extension=\"png\" ContentType=\"image/png\"/>"
        "</Types>";

    QVector<QPair<QString, QByteArray>> entries;
    entries.append({QStringLiteral("[Content_Types].xml"), contentTypes});
    entries.append({QStringLiteral("_rels/.rels"), relationships});
    entries.append({QStringLiteral("word/document.xml"), document});
    entries.append({QStringLiteral("word/_rels/document.xml.rels"), documentRelationships});
    entries.append({QStringLiteral("docProps/core.xml"), core});
    entries.append({QStringLiteral("word/media/image1.png"), QByteArray("\x89PNG\r\n", 6)});
    return entries;
}

QVector<QPair<QString, QByteArray>> epubFixture()
{
    const QByteArray container =
        "<?xml version=\"1.0\"?>"
        "<container xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\" version=\"1.0\">"
        "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
        "media-type=\"application/oebps-package+xml\"/></rootfiles></container>";
    const QByteArray opf =
        "<?xml version=\"1.0\"?>"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<dc:title>Book title</dc:title><dc:creator>Book author</dc:creator>"
        "<dc:language>fr</dc:language><dc:identifier id=\"id\">urn:uuid:fixture</dc:identifier>"
        "</metadata>"
        "<manifest><item id=\"c1\" href=\"chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"img\" href=\"pic.png\" media-type=\"image/png\"/></manifest>"
        "<spine><itemref idref=\"c1\"/></spine></package>";
    const QByteArray chapter =
        "<?xml version=\"1.0\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Chapter</title></head>"
        "<body><h1>Chapter one</h1><p>Hello <a href=\"https://example.org\">world</a></p>"
        "<img src=\"pic.png\" alt=\"Picture\"/></body></html>";

    QVector<QPair<QString, QByteArray>> entries;
    entries.append({QStringLiteral("mimetype"), QByteArray("application/epub+zip")});
    entries.append({QStringLiteral("META-INF/container.xml"), container});
    entries.append({QStringLiteral("OEBPS/content.opf"), opf});
    entries.append({QStringLiteral("OEBPS/chapter1.xhtml"), chapter});
    entries.append({QStringLiteral("OEBPS/pic.png"), QByteArray("\x89PNG\r\n", 6)});
    return entries;
}

const Block *findBlock(const Document &document, BlockType type, const QString &text)
{
    for (const Page &page : document.pages) {
        for (const Block &block : page.blocks) {
            if (block.type == type && (text.isEmpty() || block.text.contains(text))) {
                return &block;
            }
        }
    }
    return nullptr;
}

TEST(DocxAdapter, ReadsStructureFromPackage)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePackage(directory, QStringLiteral("fixture.docx"), docxFixture());
    ASSERT_FALSE(path.isEmpty());

    const DocxAdapter adapter;
    const Result<Document> document = adapter.load(path, kOptions);
    ASSERT_TRUE(document.has_value()) << document.error().toString().toStdString();

    EXPECT_EQ(document->metadata.title, QStringLiteral("Fixture title"));
    EXPECT_EQ(document->metadata.author, QStringLiteral("Test Author"));
    EXPECT_EQ(document->metadata.language, QStringLiteral("en-US"));

    const Block *heading = findBlock(*document, BlockType::Heading, QStringLiteral("Title"));
    ASSERT_NE(heading, nullptr);
    EXPECT_EQ(heading->headingLevel, 1);

    EXPECT_NE(findBlock(*document, BlockType::Paragraph, QStringLiteral("First paragraph.")), nullptr);
    const Block *list = findBlock(*document, BlockType::List, QStringLiteral("List item"));
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->listLevel, 0);

    const Block *table = findBlock(*document, BlockType::Table, QString());
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->table.rows, 2);
    EXPECT_EQ(table->table.columns, 2);
    const TableCell *cell = table->table.cell(1, 0);
    ASSERT_NE(cell, nullptr);
    EXPECT_EQ(cell->text, QStringLiteral("A2"));

    const Block *link = findBlock(*document, BlockType::Link, QStringLiteral("Example"));
    ASSERT_NE(link, nullptr);
    EXPECT_EQ(link->link.uri, QStringLiteral("https://example.com"));

    const Block *image = findBlock(*document, BlockType::Image, QString());
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->image.sourceReference, QStringLiteral("word/media/image1.png"));
    EXPECT_EQ(image->image.altText, QStringLiteral("Alt text"));
}

TEST(EpubAdapter, ReadsSpineAndMetadata)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePackage(directory, QStringLiteral("fixture.epub"), epubFixture());
    ASSERT_FALSE(path.isEmpty());

    const EpubAdapter adapter;
    const Result<Document> document = adapter.load(path, kOptions);
    ASSERT_TRUE(document.has_value()) << document.error().toString().toStdString();

    EXPECT_EQ(document->metadata.title, QStringLiteral("Book title"));
    EXPECT_EQ(document->metadata.author, QStringLiteral("Book author"));
    EXPECT_EQ(document->metadata.language, QStringLiteral("fr"));

    const Block *heading = findBlock(*document, BlockType::Heading, QStringLiteral("Chapter one"));
    ASSERT_NE(heading, nullptr);
    EXPECT_EQ(heading->headingLevel, 1);
    EXPECT_NE(findBlock(*document, BlockType::Paragraph, QStringLiteral("Hello")), nullptr);

    const Block *link = findBlock(*document, BlockType::Link, QStringLiteral("world"));
    ASSERT_NE(link, nullptr);
    EXPECT_EQ(link->link.uri, QStringLiteral("https://example.org"));

    const Block *image = findBlock(*document, BlockType::Image, QString());
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->image.sourceReference, QStringLiteral("OEBPS/pic.png"));
    EXPECT_EQ(image->image.altText, QStringLiteral("Picture"));
}

} // namespace
} // namespace averunie
