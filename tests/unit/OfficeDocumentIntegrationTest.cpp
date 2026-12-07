// End-to-end tests for the office and EPUB adapters. Every package is generated
// at runtime by the small stored-only ZIP writer below, so the fixtures stay
// readable and no binary documents live in the repository.

#include <gtest/gtest.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QVector>

#include "core/domain/DocumentModel.h"
#include "formats/archive/ZipArchive.h"
#include "formats/epub/EpubAdapter.h"
#include "formats/office/DocxAdapter.h"
#include "formats/office/OdfAdapter.h"
#include "formats/office/PptxAdapter.h"
#include "formats/office/XlsxAdapter.h"

namespace averunie {
namespace {

// --- Stored-only ZIP writer used to synthesize the package fixtures ----------

struct TestEntry
{
    QString name;
    QByteArray data;
    /// When >= 0 the headers advertise this size instead of data.size(). Used to
    /// simulate a hostile entry without allocating hundreds of megabytes.
    qint64 declaredSize = -1;
};

quint32 crc32(const QByteArray &data)
{
    quint32 crc = 0xFFFFFFFFu;
    for (const char byte : data) {
        crc ^= static_cast<quint8>(byte);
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

QByteArray buildZip(const QVector<TestEntry> &entries)
{
    QByteArray archive;
    QByteArray central;
    for (const TestEntry &entry : entries) {
        const QByteArray name = entry.name.toUtf8();
        const QByteArray data = entry.data;
        const quint32 checksum = crc32(data);
        const quint32 uncompressed = entry.declaredSize >= 0
            ? static_cast<quint32>(entry.declaredSize)
            : static_cast<quint32>(data.size());
        const quint32 offset = static_cast<quint32>(archive.size());

        // Local file header. Bit 11 marks the name as UTF-8.
        appendU32(archive, 0x04034b50u);
        appendU16(archive, 20);
        appendU16(archive, 0x0800);
        appendU16(archive, 0); // stored
        appendU16(archive, 0);
        appendU16(archive, 0);
        appendU32(archive, checksum);
        appendU32(archive, uncompressed);
        appendU32(archive, uncompressed);
        appendU16(archive, static_cast<quint16>(name.size()));
        appendU16(archive, 0);
        archive.append(name);
        archive.append(data);

        // Central directory entry.
        appendU32(central, 0x02014b50u);
        appendU16(central, 20);
        appendU16(central, 20);
        appendU16(central, 0x0800);
        appendU16(central, 0);
        appendU16(central, 0);
        appendU16(central, 0);
        appendU32(central, checksum);
        appendU32(central, uncompressed);
        appendU32(central, uncompressed);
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

QString writePackage(const QString &path, const QVector<TestEntry> &entries)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return {};
    }
    file.write(buildZip(entries));
    return path;
}

QString writePackage(const QTemporaryDir &directory, const QString &name,
                     const QVector<TestEntry> &entries)
{
    return writePackage(directory.filePath(name), entries);
}

void replaceEntry(QVector<TestEntry> &entries, const QString &name, const QByteArray &data)
{
    for (TestEntry &entry : entries) {
        if (entry.name == name) {
            entry.data = data;
            entry.declaredSize = -1;
            return;
        }
    }
    entries.append({name, data});
}

void removeEntry(QVector<TestEntry> &entries, const QString &name)
{
    for (qsizetype index = 0; index < entries.size(); ++index) {
        if (entries.at(index).name == name) {
            entries.removeAt(index);
            return;
        }
    }
}

const LoadOptions kOptions{};

// --- Shared package parts ---------------------------------------------------

QByteArray rootRelationships(const QString &target)
{
    return "<?xml version=\"1.0\"?>"
           "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
           "<Relationship Id=\"rId1\" "
           "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" "
           "Target=\""
        + target.toUtf8()
        + "\"/></Relationships>";
}

QByteArray coreProperties(const QString &title, const QString &creator, const QString &language)
{
    return "<?xml version=\"1.0\"?>"
           "<cp:coreProperties "
           "xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
           "xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
           "<dc:title>"
        + title.toUtf8()
        + "</dc:title><dc:creator>"
        + creator.toUtf8()
        + "</dc:creator><dc:language>"
        + language.toUtf8()
        + "</dc:language></cp:coreProperties>";
}

QByteArray ooxmlContentTypes()
{
    return "<?xml version=\"1.0\"?>"
           "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
           "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
           "<Default Extension=\"rels\" "
           "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
           "</Types>";
}

const QByteArray kPng("\x89PNG\r\n\x1a\n", 8);

// --- Model helpers ----------------------------------------------------------

QVector<const Block *> blocksOfType(const Document &document, BlockType type)
{
    QVector<const Block *> result;
    for (const Page &page : document.pages) {
        for (const Block &block : page.blocks) {
            if (block.type == type) {
                result.append(&block);
            }
        }
    }
    return result;
}

const Block *findBlock(const Document &document, BlockType type, const QString &text = {})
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

// --- DOCX -------------------------------------------------------------------

QVector<TestEntry> docxEntries()
{
    const QByteArray documentRelationships =
        "<?xml version=\"1.0\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId2\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink\" "
        "Target=\"https://example.com/story\" TargetMode=\"External\"/>"
        "<Relationship Id=\"rId3\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" "
        "Target=\"media/image1.png\"/>"
        "</Relationships>";
    const QByteArray styles =
        "<?xml version=\"1.0\"?>"
        "<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
        "<w:style w:type=\"paragraph\" w:styleId=\"Heading1\">"
        "<w:name w:val=\"heading 1\"/></w:style></w:styles>";
    const QByteArray document =
        "<?xml version=\"1.0\"?>"
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
        "xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" "
        "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
        "xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
        "<w:body>"
        "<w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr>"
        "<w:r><w:t>Introduction</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>Normal body paragraph.</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:numPr><w:ilvl w:val=\"0\"/></w:numPr></w:pPr>"
        "<w:r><w:t>First bullet</w:t></w:r></w:p>"
        "<w:tbl>"
        "<w:tr><w:tc><w:tcPr><w:gridSpan w:val=\"2\"/></w:tcPr>"
        "<w:p><w:r><w:t>Merged header</w:t></w:r></w:p></w:tc></w:tr>"
        "<w:tr><w:tc><w:p><w:r><w:t>A2</w:t></w:r></w:p></w:tc>"
        "<w:tc><w:p><w:r><w:t>B2</w:t></w:r></w:p></w:tc></w:tr>"
        "</w:tbl>"
        "<w:p><w:hyperlink r:id=\"rId2\"><w:r><w:t>Read the story</w:t></w:r></w:hyperlink></w:p>"
        "<w:p><w:r><w:drawing><wp:inline>"
        "<wp:docPr id=\"1\" name=\"Picture 1\" descr=\"A diagram\"/>"
        "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
        "<pic:pic><pic:nvPicPr><pic:cNvPr id=\"0\" name=\"image1.png\"/></pic:nvPicPr>"
        "<pic:blipFill><a:blip r:embed=\"rId3\"/></pic:blipFill></pic:pic>"
        "</a:graphicData></a:graphic></wp:inline></w:drawing></w:r></w:p>"
        "</w:body></w:document>";

    QVector<TestEntry> entries;
    entries.append({QStringLiteral("[Content_Types].xml"), ooxmlContentTypes()});
    entries.append({QStringLiteral("_rels/.rels"), rootRelationships(QStringLiteral("word/document.xml"))});
    entries.append({QStringLiteral("word/document.xml"), document});
    entries.append({QStringLiteral("word/_rels/document.xml.rels"), documentRelationships});
    entries.append({QStringLiteral("word/styles.xml"), styles});
    entries.append({QStringLiteral("docProps/core.xml"),
                    coreProperties(QStringLiteral("Integration title"), QStringLiteral("Integration Author"),
                                   QStringLiteral("en-GB"))});
    entries.append({QStringLiteral("word/media/image1.png"), kPng});
    return entries;
}

TEST(OfficeDocumentIntegration, DocxReadsStructureMetadataAndRelationships)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePackage(directory, QStringLiteral("integration.docx"), docxEntries());
    ASSERT_FALSE(path.isEmpty());

    const DocxAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();

    EXPECT_EQ(loaded->metadata.title, QStringLiteral("Integration title"));
    EXPECT_EQ(loaded->metadata.author, QStringLiteral("Integration Author"));
    EXPECT_EQ(loaded->metadata.language, QStringLiteral("en-GB"));
    EXPECT_EQ(loaded->format, QStringLiteral("docx"));
    EXPECT_EQ(loaded->producerAdapter, QStringLiteral("docx"));

    const Block *heading = findBlock(*loaded, BlockType::Heading, QStringLiteral("Introduction"));
    ASSERT_NE(heading, nullptr);
    EXPECT_EQ(heading->headingLevel, 1);

    EXPECT_NE(findBlock(*loaded, BlockType::Paragraph, QStringLiteral("Normal body paragraph.")), nullptr);

    const Block *list = findBlock(*loaded, BlockType::List, QStringLiteral("First bullet"));
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->listLevel, 0);
    ASSERT_EQ(list->listItems.size(), 1);
    EXPECT_EQ(list->listItems.first().level, 0);

    const QVector<const Block *> tables = blocksOfType(*loaded, BlockType::Table);
    ASSERT_EQ(tables.size(), 1);
    const TableData &table = tables.first()->table;
    EXPECT_EQ(table.rows, 2);
    EXPECT_EQ(table.columns, 2);
    const TableCell *merged = table.cell(0, 0);
    ASSERT_NE(merged, nullptr);
    EXPECT_EQ(merged->text, QStringLiteral("Merged header"));
    EXPECT_EQ(merged->columnSpan, 2);
    const TableCell *a2 = table.cell(1, 0);
    ASSERT_NE(a2, nullptr);
    EXPECT_EQ(a2->text, QStringLiteral("A2"));
    const TableCell *b2 = table.cell(1, 1);
    ASSERT_NE(b2, nullptr);
    EXPECT_EQ(b2->text, QStringLiteral("B2"));

    const Block *link = findBlock(*loaded, BlockType::Link, QStringLiteral("Read the story"));
    ASSERT_NE(link, nullptr);
    EXPECT_EQ(link->link.uri, QStringLiteral("https://example.com/story"));

    const Block *image = findBlock(*loaded, BlockType::Image);
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->image.altText, QStringLiteral("A diagram"));
    EXPECT_EQ(image->image.sourceReference, QStringLiteral("word/media/image1.png"));
    EXPECT_EQ(image->image.mimeType, QStringLiteral("image/png"));
}

// --- XLSX -------------------------------------------------------------------

QVector<TestEntry> xlsxEntries()
{
    const QByteArray workbookRelationships =
        "<?xml version=\"1.0\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" "
        "Target=\"worksheets/sheet1.xml\"/>"
        "<Relationship Id=\"rId2\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" "
        "Target=\"worksheets/sheet2.xml\"/>"
        "</Relationships>";
    const QByteArray workbook =
        "<?xml version=\"1.0\"?>"
        "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<sheets><sheet name=\"Data\" sheetId=\"1\" r:id=\"rId1\"/>"
        "<sheet name=\"Hidden\" sheetId=\"2\" state=\"hidden\" r:id=\"rId2\"/></sheets></workbook>";
    const QByteArray sharedStrings =
        "<?xml version=\"1.0\"?>"
        "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        "count=\"2\" uniqueCount=\"2\"><si><t>Name</t></si><si><t>Alpha</t></si></sst>";
    const QByteArray sheet1 =
        "<?xml version=\"1.0\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<sheetData>"
        "<row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\"><v>42</v></c></row>"
        "<row r=\"2\"><c r=\"A2\"><f>SUM(B1,1)</f><v>43</v></c></row>"
        "<row r=\"3\"><c r=\"A3\" t=\"s\"><v>1</v></c></row>"
        "</sheetData>"
        "<mergeCells count=\"1\"><mergeCell ref=\"A3:B3\"/></mergeCells>"
        "<hyperlinks><hyperlink ref=\"A1\" r:id=\"rId1\"/></hyperlinks>"
        "</worksheet>";
    const QByteArray sheet1Relationships =
        "<?xml version=\"1.0\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink\" "
        "Target=\"https://example.org/sheet\" TargetMode=\"External\"/>"
        "</Relationships>";
    const QByteArray sheet2 =
        "<?xml version=\"1.0\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>Hidden data</t></is></c>"
        "</row></sheetData></worksheet>";

    QVector<TestEntry> entries;
    entries.append({QStringLiteral("[Content_Types].xml"), ooxmlContentTypes()});
    entries.append({QStringLiteral("_rels/.rels"), rootRelationships(QStringLiteral("xl/workbook.xml"))});
    entries.append({QStringLiteral("xl/workbook.xml"), workbook});
    entries.append({QStringLiteral("xl/_rels/workbook.xml.rels"), workbookRelationships});
    entries.append({QStringLiteral("xl/sharedStrings.xml"), sharedStrings});
    entries.append({QStringLiteral("xl/worksheets/sheet1.xml"), sheet1});
    entries.append({QStringLiteral("xl/worksheets/_rels/sheet1.xml.rels"), sheet1Relationships});
    entries.append({QStringLiteral("xl/worksheets/sheet2.xml"), sheet2});
    entries.append({QStringLiteral("docProps/core.xml"),
                    coreProperties(QStringLiteral("Workbook title"), QStringLiteral("Workbook Author"),
                                   QStringLiteral("nl"))});
    return entries;
}

TEST(OfficeDocumentIntegration, XlsxReadsSheetsSharedStringsFormulasAndMerges)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePackage(directory, QStringLiteral("integration.xlsx"), xlsxEntries());
    ASSERT_FALSE(path.isEmpty());

    const XlsxAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();

    EXPECT_EQ(loaded->metadata.title, QStringLiteral("Workbook title"));
    EXPECT_EQ(loaded->metadata.author, QStringLiteral("Workbook Author"));
    EXPECT_EQ(loaded->metadata.language, QStringLiteral("nl"));
    ASSERT_EQ(loaded->pages.size(), 2);
    EXPECT_EQ(loaded->metadata.pageCount, 2);

    const Page &first = loaded->pages.at(0);
    ASSERT_FALSE(first.blocks.isEmpty());
    EXPECT_EQ(first.blocks.first().type, BlockType::Heading);
    EXPECT_EQ(first.blocks.first().text, QStringLiteral("Data"));

    const Block *dataTable = findBlock(*loaded, BlockType::Table);
    ASSERT_NE(dataTable, nullptr);
    EXPECT_EQ(dataTable->table.caption, QStringLiteral("Data"));
    EXPECT_EQ(dataTable->table.rows, 3);
    EXPECT_EQ(dataTable->table.columns, 2);

    const TableCell *name = dataTable->table.cell(0, 0);
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(name->text, QStringLiteral("Name"));
    const TableCell *number = dataTable->table.cell(0, 1);
    ASSERT_NE(number, nullptr);
    EXPECT_EQ(number->text, QStringLiteral("42"));
    const TableCell *formula = dataTable->table.cell(1, 0);
    ASSERT_NE(formula, nullptr);
    EXPECT_EQ(formula->text, QStringLiteral("43 [=SUM(B1,1)]"));
    const TableCell *merged = dataTable->table.cell(2, 0);
    ASSERT_NE(merged, nullptr);
    EXPECT_EQ(merged->text, QStringLiteral("Alpha"));
    EXPECT_EQ(merged->columnSpan, 2);

    const Block *link = findBlock(*loaded, BlockType::Link, QStringLiteral("A1"));
    ASSERT_NE(link, nullptr);
    EXPECT_EQ(link->link.uri, QStringLiteral("https://example.org/sheet"));

    const Page &second = loaded->pages.at(1);
    ASSERT_FALSE(second.blocks.isEmpty());
    EXPECT_EQ(second.blocks.first().text, QStringLiteral("Hidden (hidden)"));
    bool foundHiddenValue = false;
    for (const Block &block : second.blocks) {
        if (block.type == BlockType::Table) {
            const TableCell *cell = block.table.cell(0, 0);
            if (cell != nullptr && cell->text == QStringLiteral("Hidden data")) {
                foundHiddenValue = true;
            }
        }
    }
    EXPECT_TRUE(foundHiddenValue);
}

// --- PPTX -------------------------------------------------------------------

QVector<TestEntry> pptxEntries()
{
    const QByteArray presentationRelationships =
        "<?xml version=\"1.0\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide\" "
        "Target=\"slides/slide1.xml\"/>"
        "<Relationship Id=\"rId2\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide\" "
        "Target=\"slides/slide2.xml\"/>"
        "</Relationships>";
    const QByteArray presentation =
        "<?xml version=\"1.0\"?>"
        "<p:presentation xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<p:sldIdLst><p:sldId id=\"256\" r:id=\"rId1\"/><p:sldId id=\"257\" r:id=\"rId2\"/>"
        "</p:sldIdLst><p:sldSz cx=\"9144000\" cy=\"6858000\"/></p:presentation>";
    const QByteArray slide1 =
        "<?xml version=\"1.0\"?>"
        "<p:sld xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "
        "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<p:cSld><p:spTree>"
        "<p:sp><p:nvSpPr><p:nvPr><p:ph type=\"title\"/></p:nvPr></p:nvSpPr>"
        "<p:txBody><a:p><a:r><a:t>Slide One Title</a:t></a:r></a:p></p:txBody></p:sp>"
        "<p:sp><p:nvSpPr><p:nvPr/></p:nvSpPr>"
        "<p:txBody><a:p><a:r><a:t>Body text</a:t></a:r></a:p></p:txBody></p:sp>"
        "</p:spTree></p:cSld></p:sld>";
    const QByteArray slide1Relationships =
        "<?xml version=\"1.0\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/notesSlide\" "
        "Target=\"../notesSlides/notesSlide1.xml\"/>"
        "</Relationships>";
    const QByteArray notes =
        "<?xml version=\"1.0\"?>"
        "<p:notes xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "
        "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"
        "<p:cSld><p:spTree><p:sp><p:txBody>"
        "<a:p><a:r><a:t>Remember this detail</a:t></a:r></a:p>"
        "</p:txBody></p:sp></p:spTree></p:cSld></p:notes>";
    const QByteArray slide2 =
        "<?xml version=\"1.0\"?>"
        "<p:sld xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "
        "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"
        "<p:cSld><p:spTree><p:sp><p:nvSpPr><p:nvPr><p:ph type=\"ctrTitle\"/></p:nvPr></p:nvSpPr>"
        "<p:txBody><a:p><a:r><a:t>Slide Two Title</a:t></a:r></a:p></p:txBody></p:sp>"
        "</p:spTree></p:cSld></p:sld>";

    QVector<TestEntry> entries;
    entries.append({QStringLiteral("[Content_Types].xml"), ooxmlContentTypes()});
    entries.append({QStringLiteral("_rels/.rels"), rootRelationships(QStringLiteral("ppt/presentation.xml"))});
    entries.append({QStringLiteral("ppt/presentation.xml"), presentation});
    entries.append({QStringLiteral("ppt/_rels/presentation.xml.rels"), presentationRelationships});
    entries.append({QStringLiteral("ppt/slides/slide1.xml"), slide1});
    entries.append({QStringLiteral("ppt/slides/_rels/slide1.xml.rels"), slide1Relationships});
    entries.append({QStringLiteral("ppt/notesSlides/notesSlide1.xml"), notes});
    entries.append({QStringLiteral("ppt/slides/slide2.xml"), slide2});
    entries.append({QStringLiteral("docProps/core.xml"),
                    coreProperties(QStringLiteral("Deck title"), QStringLiteral("Deck Author"),
                                   QStringLiteral("de-DE"))});
    return entries;
}

TEST(OfficeDocumentIntegration, PptxReadsSlidesTitlesTextBoxesAndNotes)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePackage(directory, QStringLiteral("integration.pptx"), pptxEntries());
    ASSERT_FALSE(path.isEmpty());

    const PptxAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();

    EXPECT_EQ(loaded->metadata.title, QStringLiteral("Deck title"));
    EXPECT_EQ(loaded->metadata.author, QStringLiteral("Deck Author"));
    EXPECT_EQ(loaded->metadata.language, QStringLiteral("de-DE"));
    ASSERT_EQ(loaded->pages.size(), 2);

    const Page &first = loaded->pages.at(0);
    EXPECT_EQ(first.sizePoints, QSizeF(720.0, 540.0));
    const Block *title = findBlock(*loaded, BlockType::Heading, QStringLiteral("Slide One Title"));
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->headingLevel, 1);
    EXPECT_NE(findBlock(*loaded, BlockType::Paragraph, QStringLiteral("Body text")), nullptr);

    const Block *notesHeading = findBlock(*loaded, BlockType::Heading, QStringLiteral("Speaker notes"));
    ASSERT_NE(notesHeading, nullptr);
    EXPECT_EQ(notesHeading->headingLevel, 2);
    EXPECT_NE(findBlock(*loaded, BlockType::Paragraph, QStringLiteral("Remember this detail")), nullptr);

    const Block *second = findBlock(*loaded, BlockType::Heading, QStringLiteral("Slide Two Title"));
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(second->headingLevel, 1);
}

// --- ODF --------------------------------------------------------------------

QVector<TestEntry> odfEntries(const QString &mimeType, const QByteArray &content)
{
    QVector<TestEntry> entries;
    entries.append({QStringLiteral("mimetype"), mimeType.toUtf8()});
    entries.append({QStringLiteral("content.xml"), content});
    return entries;
}

const char *kOdfNamespaces =
    "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
    "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" "
    "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
    "xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" "
    "xmlns:presentation=\"urn:oasis:names:tc:opendocument:xmlns:presentation:1.0\" "
    "xmlns:xlink=\"http://www.w3.org/1999/xlink\" ";

TEST(OfficeDocumentIntegration, OdtReadsParagraphsHeadingsListsAndTables)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    const QByteArray content =
        QByteArray("<?xml version=\"1.0\"?><office:document-content ")
        + kOdfNamespaces
        + "><office:body><office:text>"
          "<text:h text:outline-level=\"2\">ODT Section</text:h>"
          "<text:p>ODT paragraph.</text:p>"
          "<text:list><text:list-item><text:p>ODT list item</text:p></text:list-item></text:list>"
          "<table:table table:name=\"ODTTable\">"
          "<table:table-row><table:table-cell><text:p>H1</text:p></table:table-cell>"
          "<table:table-cell><text:p>H2</text:p></table:table-cell></table:table-row>"
          "<table:table-row><table:table-cell><text:p>C1</text:p></table:table-cell>"
          "<table:table-cell><text:p>C2</text:p></table:table-cell></table:table-row>"
          "</table:table>"
          "</office:text></office:body></office:document-content>";
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePackage(directory, QStringLiteral("integration.odt"),
                                      odfEntries(QStringLiteral("application/vnd.oasis.opendocument.text"),
                                                 content));
    ASSERT_FALSE(path.isEmpty());

    const OdfAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();
    EXPECT_EQ(loaded->format, QStringLiteral("odt"));

    const Block *heading = findBlock(*loaded, BlockType::Heading, QStringLiteral("ODT Section"));
    ASSERT_NE(heading, nullptr);
    EXPECT_EQ(heading->headingLevel, 2);
    EXPECT_NE(findBlock(*loaded, BlockType::Paragraph, QStringLiteral("ODT paragraph.")), nullptr);
    const Block *list = findBlock(*loaded, BlockType::List, QStringLiteral("ODT list item"));
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->listLevel, 0);

    const Block *table = findBlock(*loaded, BlockType::Table);
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->table.caption, QStringLiteral("ODTTable"));
    EXPECT_EQ(table->table.rows, 2);
    EXPECT_EQ(table->table.columns, 2);
    const TableCell *cell = table->table.cell(1, 1);
    ASSERT_NE(cell, nullptr);
    EXPECT_EQ(cell->text, QStringLiteral("C2"));
}

TEST(OfficeDocumentIntegration, OdsReadsTableValuesAndFormulas)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    const QByteArray content =
        QByteArray("<?xml version=\"1.0\"?><office:document-content ")
        + kOdfNamespaces
        + "><office:body><office:spreadsheet>"
          "<table:table table:name=\"Sheet One\">"
          "<table:table-row>"
          "<table:table-cell office:value-type=\"string\"><text:p>Label</text:p></table:table-cell>"
          "<table:table-cell office:value-type=\"float\" office:value=\"12.5\"/>"
          "</table:table-row>"
          "<table:table-row>"
          "<table:table-cell table:formula=\"of:=SUM(B1:B2)\" office:value=\"12.5\">"
          "<text:p>12.5</text:p></table:table-cell>"
          "</table:table-row>"
          "</table:table>"
          "</office:spreadsheet></office:body></office:document-content>";
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePackage(directory, QStringLiteral("integration.ods"),
                                      odfEntries(QStringLiteral("application/vnd.oasis.opendocument.spreadsheet"),
                                                 content));
    ASSERT_FALSE(path.isEmpty());

    const OdfAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();
    EXPECT_EQ(loaded->format, QStringLiteral("ods"));
    ASSERT_EQ(loaded->pages.size(), 1);
    EXPECT_EQ(loaded->pages.first().blocks.first().text, QStringLiteral("Sheet One"));

    const Block *table = findBlock(*loaded, BlockType::Table);
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->table.rows, 2);
    const TableCell *label = table->table.cell(0, 0);
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->text, QStringLiteral("Label"));
    const TableCell *value = table->table.cell(0, 1);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(value->text, QStringLiteral("12.5"));
    const TableCell *formula = table->table.cell(1, 0);
    ASSERT_NE(formula, nullptr);
    EXPECT_TRUE(formula->text.contains(QStringLiteral("SUM(B1:B2)")));
}

TEST(OfficeDocumentIntegration, OdpReadsTitleAndBodyFrames)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    const QByteArray content =
        QByteArray("<?xml version=\"1.0\"?><office:document-content ")
        + kOdfNamespaces
        + "><office:body><office:presentation>"
          "<draw:page draw:name=\"Slide 1\">"
          "<draw:frame presentation:class=\"title\"><draw:text-box>"
          "<text:p>ODP title</text:p></draw:text-box></draw:frame>"
          "<draw:frame presentation:class=\"outline\"><draw:text-box>"
          "<text:p>ODP body</text:p></draw:text-box></draw:frame>"
          "</draw:page>"
          "</office:presentation></office:body></office:document-content>";
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path =
        writePackage(directory, QStringLiteral("integration.odp"),
                     odfEntries(QStringLiteral("application/vnd.oasis.opendocument.presentation"), content));
    ASSERT_FALSE(path.isEmpty());

    const OdfAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();
    EXPECT_EQ(loaded->format, QStringLiteral("odp"));
    ASSERT_EQ(loaded->pages.size(), 1);

    const Block *title = findBlock(*loaded, BlockType::Heading, QStringLiteral("ODP title"));
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->headingLevel, 1);
    EXPECT_NE(findBlock(*loaded, BlockType::Paragraph, QStringLiteral("ODP body")), nullptr);
}

// --- EPUB -------------------------------------------------------------------

QVector<TestEntry> epubEntries()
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
        "<dc:title>Integration book</dc:title><dc:creator>Book Author</dc:creator>"
        "<dc:language>es</dc:language><dc:identifier id=\"id\">urn:uuid:integration</dc:identifier>"
        "</metadata>"
        "<manifest>"
        "<item id=\"c1\" href=\"Text/chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"c2\" href=\"Text/chapter2.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "</manifest>"
        "<spine><itemref idref=\"c1\"/><itemref idref=\"c2\"/></spine></package>";
    const QByteArray chapter1 =
        "<?xml version=\"1.0\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>One</title></head><body>"
        "<h1>Chapter One</h1><p>First chapter text.</p>"
        "<ul><li>Item one</li></ul>"
        "<p><a href=\"https://example.net/chapter1\">Chapter link</a></p>"
        "</body></html>";
    const QByteArray chapter2 =
        "<?xml version=\"1.0\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Two</title></head><body>"
        "<h2>Chapter Two</h2><p>Second chapter text.</p></body></html>";

    QVector<TestEntry> entries;
    entries.append({QStringLiteral("mimetype"), QByteArray("application/epub+zip")});
    entries.append({QStringLiteral("META-INF/container.xml"), container});
    entries.append({QStringLiteral("OEBPS/content.opf"), opf});
    entries.append({QStringLiteral("OEBPS/Text/chapter1.xhtml"), chapter1});
    entries.append({QStringLiteral("OEBPS/Text/chapter2.xhtml"), chapter2});
    return entries;
}

TEST(OfficeDocumentIntegration, EpubReadsContainerSpineChaptersAndMetadata)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePackage(directory, QStringLiteral("integration.epub"), epubEntries());
    ASSERT_FALSE(path.isEmpty());

    const EpubAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();

    EXPECT_EQ(loaded->metadata.title, QStringLiteral("Integration book"));
    EXPECT_EQ(loaded->metadata.author, QStringLiteral("Book Author"));
    EXPECT_EQ(loaded->metadata.language, QStringLiteral("es"));
    ASSERT_EQ(loaded->pages.size(), 2);

    const Block *firstHeading = findBlock(*loaded, BlockType::Heading, QStringLiteral("Chapter One"));
    ASSERT_NE(firstHeading, nullptr);
    EXPECT_EQ(firstHeading->headingLevel, 1);
    EXPECT_NE(findBlock(*loaded, BlockType::Paragraph, QStringLiteral("First chapter text.")), nullptr);
    const Block *list = findBlock(*loaded, BlockType::List, QStringLiteral("Item one"));
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->listLevel, 0);
    const Block *link = findBlock(*loaded, BlockType::Link, QStringLiteral("Chapter link"));
    ASSERT_NE(link, nullptr);
    EXPECT_EQ(link->link.uri, QStringLiteral("https://example.net/chapter1"));

    const Block *secondHeading = findBlock(*loaded, BlockType::Heading, QStringLiteral("Chapter Two"));
    ASSERT_NE(secondHeading, nullptr);
    EXPECT_EQ(secondHeading->headingLevel, 2);
    EXPECT_NE(findBlock(*loaded, BlockType::Paragraph, QStringLiteral("Second chapter text.")), nullptr);

    // Spine order is reading order: chapter one must come before chapter two.
    ASSERT_GE(loaded->pages.size(), 2);
    EXPECT_TRUE(loaded->pages.at(0).plainText.contains(QStringLiteral("Chapter One")));
    EXPECT_TRUE(loaded->pages.at(1).plainText.contains(QStringLiteral("Chapter Two")));
}

// --- Malformed packages -----------------------------------------------------

void expectStructuredError(const Result<Document> &result, ErrorCode expectedCode)
{
    ASSERT_FALSE(result.has_value());
    EXPECT_FALSE(result.error().message.isEmpty());
    EXPECT_EQ(result.error().code, expectedCode);
}

TEST(OfficeDocumentMalformed, TruncatedZipReturnsError)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QByteArray archive = buildZip(docxEntries());
    ASSERT_GT(archive.size(), 100);
    const QString path = directory.filePath(QStringLiteral("truncated.docx"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    // Cut inside the first local file header: the central directory and even
    // the first entry are gone, so nothing can be recovered from the file.
    file.write(archive.left(10));
    file.close();

    const DocxAdapter adapter;
    const Result<Document> result = adapter.load(path, kOptions);
    expectStructuredError(result, ErrorCode::InvalidDocument);
}

TEST(OfficeDocumentMalformed, PathTraversalEntryIsRejected)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    QVector<TestEntry> entries = docxEntries();
    entries.append({QStringLiteral("../evil.xml"), QByteArray("<evil/>")});
    const QString path = writePackage(directory, QStringLiteral("traversal.docx"), entries);
    ASSERT_FALSE(path.isEmpty());

    const DocxAdapter adapter;
    const Result<Document> result = adapter.load(path, kOptions);
    expectStructuredError(result, ErrorCode::InvalidDocument);
}

TEST(OfficeDocumentMalformed, OversizedEntryReturnsResourceLimit)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    QVector<TestEntry> entries = docxEntries();
    for (TestEntry &entry : entries) {
        if (entry.name == QLatin1String("word/document.xml")) {
            entry.declaredSize = 300LL * 1024 * 1024;
        }
    }
    const QString path = writePackage(directory, QStringLiteral("oversized.docx"), entries);
    ASSERT_FALSE(path.isEmpty());

    const DocxAdapter adapter;
    const Result<Document> result = adapter.load(path, kOptions);
    expectStructuredError(result, ErrorCode::ResourceLimit);
}

TEST(OfficeDocumentMalformed, XmlEntityDeclarationReturnsError)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    QVector<TestEntry> entries = docxEntries();
    replaceEntry(entries, QStringLiteral("word/document.xml"),
                 "<?xml version=\"1.0\"?>"
                 "<!DOCTYPE w:document [<!ENTITY boom \"boom\">]>"
                 "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
                 "<w:body><w:p><w:r><w:t>&boom;</w:t></w:r></w:p></w:body></w:document>");
    const QString path = writePackage(directory, QStringLiteral("entity.docx"), entries);
    ASSERT_FALSE(path.isEmpty());

    const DocxAdapter adapter;
    const Result<Document> result = adapter.load(path, kOptions);
    expectStructuredError(result, ErrorCode::InvalidDocument);
}

TEST(OfficeDocumentMalformed, MissingContentTypesReturnsError)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    QVector<TestEntry> entries = docxEntries();
    removeEntry(entries, QStringLiteral("[Content_Types].xml"));
    const QString path = writePackage(directory, QStringLiteral("no-content-types.docx"), entries);
    ASSERT_FALSE(path.isEmpty());

    const DocxAdapter adapter;
    const Result<Document> result = adapter.load(path, kOptions);
    expectStructuredError(result, ErrorCode::InvalidDocument);
}

// --- Paths and nested entries ----------------------------------------------

TEST(OfficeDocumentIntegration, LoadsNestedDirectoryEntries)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    QVector<TestEntry> entries = docxEntries();
    entries.prepend({QStringLiteral("word/media/"), QByteArray()});
    entries.append({QStringLiteral("word/media/nested/"), QByteArray()});
    const QString path = writePackage(directory, QStringLiteral("nested/package.docx"), entries);
    ASSERT_FALSE(path.isEmpty());

    const DocxAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();
    const Block *image = findBlock(*loaded, BlockType::Image);
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->image.sourceReference, QStringLiteral("word/media/image1.png"));
}

TEST(OfficeDocumentIntegration, LoadsUtf8PathWithNestedDirectoryEntries)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString nested = QDir(directory.path()).filePath(QStringLiteral("données partagées/été"));
    QVector<TestEntry> entries = docxEntries();
    // A directory entry followed by files below it, as real packages contain.
    entries.prepend({QStringLiteral("word/media/"), QByteArray()});
    entries.append({QStringLiteral("word/media/nested/"), QByteArray()});
    const QString path = writePackage(QDir(nested).filePath(QStringLiteral("rapport-final.docx")), entries);
    ASSERT_FALSE(path.isEmpty());

    const DocxAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();

    const Block *image = findBlock(*loaded, BlockType::Image);
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->image.sourceReference, QStringLiteral("word/media/image1.png"));
    EXPECT_FALSE(loaded->sourcePath.isEmpty());
    EXPECT_EQ(QFileInfo(loaded->sourcePath).fileName(), QStringLiteral("rapport-final.docx"));
}

} // namespace
} // namespace averunie
