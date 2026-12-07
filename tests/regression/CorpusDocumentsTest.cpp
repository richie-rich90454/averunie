#include <gtest/gtest.h>

#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QImageWriter>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>

#include <array>
#include <memory>
#include <utility>
#include <vector>

#include "document/detection/FormatDetector.h"
#include "formats/DocumentAdapter.h"
#include "processing/accessibility/AccessibilityEngine.h"

#ifndef AVERUNIE_CORPUS_DIR
#define AVERUNIE_CORPUS_DIR "tests/corpus"
#endif

namespace averunie {
namespace {

constexpr qint64 kOpenTimeLimitMs = 30000;

#if defined(AVERUNIE_HAVE_QT_PDF)
constexpr bool kPdfSupported = true;
#else
constexpr bool kPdfSupported = false;
#endif

/// One document in the regression corpus and what the test expects from it.
struct CorpusEntry
{
    QString path;
    DocumentFormat detected = DocumentFormat::Unknown;
    QString documentFormat;
    bool expectText = true;
    bool expectEmptyText = false;
    QString expectedTitle;
    QString expectedAuthor;
};

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

bool writeBytes(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

quint32 crc32(const QByteArray &data)
{
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> values{};
        for (quint32 index = 0; index < 256; ++index) {
            quint32 value = index;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 1u) ? (0xEDB88320u ^ (value >> 1)) : (value >> 1);
            }
            values[index] = value;
        }
        return values;
    }();
    quint32 crc = 0xFFFFFFFFu;
    for (const char byte : data) {
        crc = table[(crc ^ static_cast<quint8>(byte)) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

void appendLittleEndian(QByteArray &out, quint32 value, int bytes)
{
    for (int index = 0; index < bytes; ++index) {
        out.append(static_cast<char>((value >> (8 * index)) & 0xFFu));
    }
}

/// Writes a ZIP archive whose entries are all stored (method 0). This keeps the
/// fixture writer tiny while still producing packages the real ZIP reader
/// accepts; no third-party archiver is needed to regenerate the corpus.
bool writeStoredZip(const QString &path, const std::vector<std::pair<QByteArray, QByteArray>> &entries)
{
    struct Record
    {
        QByteArray name;
        quint32 crc = 0;
        quint32 size = 0;
        quint32 offset = 0;
    };

    QByteArray archive;
    std::vector<Record> records;
    records.reserve(entries.size());

    for (const auto &[name, data] : entries) {
        Record record;
        record.name = name;
        record.crc = crc32(data);
        record.size = static_cast<quint32>(data.size());
        record.offset = static_cast<quint32>(archive.size());

        appendLittleEndian(archive, 0x04034b50u, 4); // local file header
        appendLittleEndian(archive, 20, 2);           // version needed
        appendLittleEndian(archive, 0, 2);            // flags
        appendLittleEndian(archive, 0, 2);            // method: stored
        appendLittleEndian(archive, 0, 2);            // time
        appendLittleEndian(archive, 0, 2);            // date
        appendLittleEndian(archive, record.crc, 4);
        appendLittleEndian(archive, record.size, 4);
        appendLittleEndian(archive, record.size, 4);
        appendLittleEndian(archive, static_cast<quint32>(name.size()), 2);
        appendLittleEndian(archive, 0, 2); // extra length
        archive += name;
        archive += data;
        records.push_back(std::move(record));
    }

    const quint32 centralOffset = static_cast<quint32>(archive.size());
    for (const Record &record : records) {
        appendLittleEndian(archive, 0x02014b50u, 4); // central directory header
        appendLittleEndian(archive, 20, 2);           // version made by
        appendLittleEndian(archive, 20, 2);           // version needed
        appendLittleEndian(archive, 0, 2);            // flags
        appendLittleEndian(archive, 0, 2);            // method: stored
        appendLittleEndian(archive, 0, 2);            // time
        appendLittleEndian(archive, 0, 2);            // date
        appendLittleEndian(archive, record.crc, 4);
        appendLittleEndian(archive, record.size, 4);
        appendLittleEndian(archive, record.size, 4);
        appendLittleEndian(archive, static_cast<quint32>(record.name.size()), 2);
        appendLittleEndian(archive, 0, 2); // extra length
        appendLittleEndian(archive, 0, 2); // comment length
        appendLittleEndian(archive, 0, 2); // disk number
        appendLittleEndian(archive, 0, 2); // internal attributes
        appendLittleEndian(archive, 0, 4); // external attributes
        appendLittleEndian(archive, record.offset, 4);
        archive += record.name;
    }

    const quint32 centralSize = static_cast<quint32>(archive.size()) - centralOffset;
    appendLittleEndian(archive, 0x06054b50u, 4); // end of central directory
    appendLittleEndian(archive, 0, 2);
    appendLittleEndian(archive, 0, 2);
    appendLittleEndian(archive, static_cast<quint32>(records.size()), 2);
    appendLittleEndian(archive, static_cast<quint32>(records.size()), 2);
    appendLittleEndian(archive, centralSize, 4);
    appendLittleEndian(archive, centralOffset, 4);
    appendLittleEndian(archive, 0, 2);
    return writeBytes(path, archive);
}

QByteArray coreProperties(const char *title, const char *author)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
        + "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
          "xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
          "<dc:title>"
        + title + "</dc:title><dc:creator>" + author + "</dc:creator></cp:coreProperties>";
}

QByteArray contentTypes(const char *defaults, const char *overrides)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
        + "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        + defaults + overrides + "</Types>";
}

QByteArray rootRelationships(const char *target)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
        + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
          "<Relationship Id=\"rId1\" "
          "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" "
          "Target=\""
        + target + "\"/></Relationships>";
}

// ---------------------------------------------------------------------------
// Generated PDF fixtures
// ---------------------------------------------------------------------------

bool writeImageOnlyPdf(const QString &path)
{
    QImage image(600, 800, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter imagePainter(&image);
        imagePainter.setPen(Qt::black);
        QFont font = imagePainter.font();
        font.setPointSize(28);
        imagePainter.setFont(font);
        imagePainter.drawText(60, 120, QStringLiteral("Scanned page"));
        imagePainter.drawRect(60, 160, 480, 520);
        for (int line = 0; line < 12; ++line) {
            imagePainter.drawLine(80, 200 + line * 36, 500 - (line % 4) * 60, 200 + line * 36);
        }
    }

    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QSizeF(600, 800), QPageSize::Point));
    writer.setResolution(96);
    writer.setTitle(QStringLiteral("Averunie Corpus Scanned PDF"));

    QPainter painter(&writer);
    if (!painter.isActive()) {
        return false;
    }
    painter.drawImage(QRectF(0, 0, writer.width(), writer.height()), image);
    painter.end();
    return true;
}

// ---------------------------------------------------------------------------
// Generated image fixtures
// ---------------------------------------------------------------------------

bool writeRasterImage(const QString &path, const char *format)
{
    QImage image(96, 64, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        painter.setPen(Qt::darkBlue);
        painter.drawRect(8, 8, 80, 48);
        painter.drawText(16, 36, QStringLiteral("Averunie"));
    }
    return image.save(path, format);
}

// ---------------------------------------------------------------------------
// Generated OOXML / ODF / EPUB fixtures
// ---------------------------------------------------------------------------

bool writeDocx(const QString &path)
{
    const std::vector<std::pair<QByteArray, QByteArray>> entries = {
        {"[Content_Types].xml",
         contentTypes(
             "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
             "<Default Extension=\"xml\" ContentType=\"application/xml\"/>",
             "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-"
             "officedocument.wordprocessingml.document.main+xml\"/>"
             "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-"
             "package.core-properties+xml\"/>")},
        {"_rels/.rels",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
               "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/"
               "relationships/officeDocument\" Target=\"word/document.xml\"/>"
               "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/"
               "relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>"
               "</Relationships>"},
        {"docProps/core.xml", coreProperties("Averunie Corpus DOCX", "Averunie")},
        {"word/document.xml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
               "<w:body>"
               "<w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr><w:r><w:t>Averunie corpus DOCX</w:t></w:r></w:p>"
               "<w:p><w:r><w:t>Second paragraph with readable text.</w:t></w:r></w:p>"
               "<w:tbl><w:tr><w:tc><w:p><w:r><w:t>Header A</w:t></w:r></w:p></w:tc>"
               "<w:tc><w:p><w:r><w:t>Header B</w:t></w:r></w:p></w:tc></w:tr>"
               "<w:tr><w:tc><w:p><w:r><w:t>alpha</w:t></w:r></w:p></w:tc>"
               "<w:tc><w:p><w:r><w:t>1</w:t></w:r></w:p></w:tc></w:tr></w:tbl>"
               "</w:body></w:document>"},
        {"word/styles.xml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
               "<w:style w:type=\"paragraph\" w:styleId=\"Heading1\"><w:name w:val=\"heading 1\"/></w:style>"
               "</w:styles>"},
    };
    return writeStoredZip(path, entries);
}

bool writeXlsx(const QString &path)
{
    const std::vector<std::pair<QByteArray, QByteArray>> entries = {
        {"[Content_Types].xml",
         contentTypes(
             "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
             "<Default Extension=\"xml\" ContentType=\"application/xml\"/>",
             "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-"
             "officedocument.spreadsheetml.sheet.main+xml\"/>"
             "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-"
             "officedocument.spreadsheetml.worksheet+xml\"/>"
             "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-"
             "package.core-properties+xml\"/>")},
        {"_rels/.rels", rootRelationships("xl/workbook.xml")},
        {"docProps/core.xml", coreProperties("Averunie Corpus XLSX", "Averunie")},
        {"xl/workbook.xml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
               "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
               "<sheets><sheet name=\"Data\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>"},
        {"xl/_rels/workbook.xml.rels",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
               "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/"
               "relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/></Relationships>"},
        {"xl/worksheets/sheet1.xml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>"
               "<row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>Name</t></is></c>"
               "<c r=\"B1\" t=\"inlineStr\"><is><t>Value</t></is></c></row>"
               "<row r=\"2\"><c r=\"A2\" t=\"inlineStr\"><is><t>alpha</t></is></c><c r=\"B2\"><v>1</v></c></row>"
               "<row r=\"3\"><c r=\"A3\" t=\"inlineStr\"><is><t>beta</t></is></c><c r=\"B3\"><v>2</v></c></row>"
               "</sheetData></worksheet>"},
    };
    return writeStoredZip(path, entries);
}

bool writePptx(const QString &path)
{
    const std::vector<std::pair<QByteArray, QByteArray>> entries = {
        {"[Content_Types].xml",
         contentTypes(
             "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
             "<Default Extension=\"xml\" ContentType=\"application/xml\"/>",
             "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"application/vnd.openxmlformats-"
             "officedocument.presentationml.presentation.main+xml\"/>"
             "<Override PartName=\"/ppt/slides/slide1.xml\" ContentType=\"application/vnd.openxmlformats-"
             "officedocument.presentationml.slide+xml\"/>"
             "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-"
             "package.core-properties+xml\"/>")},
        {"_rels/.rels", rootRelationships("ppt/presentation.xml")},
        {"docProps/core.xml", coreProperties("Averunie Corpus PPTX", "Averunie")},
        {"ppt/presentation.xml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<p:presentation xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "
               "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
               "<p:sldIdLst><p:sldId id=\"256\" r:id=\"rId1\"/></p:sldIdLst>"
               "<p:sldSz cx=\"9144000\" cy=\"6858000\"/></p:presentation>"},
        {"ppt/_rels/presentation.xml.rels",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
               "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/"
               "relationships/slide\" Target=\"slides/slide1.xml\"/></Relationships>"},
        {"ppt/slides/slide1.xml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<p:sld xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "
               "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><p:cSld><p:spTree>"
               "<p:sp><p:nvSpPr><p:nvPr><p:ph type=\"title\"/></p:nvPr></p:nvSpPr>"
               "<p:txBody><a:p><a:r><a:t>Averunie corpus PPTX</a:t></a:r></a:p></p:txBody></p:sp>"
               "<p:sp><p:nvSpPr><p:nvPr/></p:nvSpPr>"
               "<p:txBody><a:p><a:r><a:t>Slide body text.</a:t></a:r></a:p></p:txBody></p:sp>"
               "</p:spTree></p:cSld></p:sld>"},
    };
    return writeStoredZip(path, entries);
}

bool writeOdt(const QString &path)
{
    const std::vector<std::pair<QByteArray, QByteArray>> entries = {
        {"mimetype", QByteArrayLiteral("application/vnd.oasis.opendocument.text")},
        {"content.xml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<office:document-content "
               "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
               "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\">"
               "<office:body><office:text>"
               "<text:h text:outline-level=\"1\">Averunie corpus ODT</text:h>"
               "<text:p>OpenDocument paragraph text.</text:p>"
               "</office:text></office:body></office:document-content>"},
        {"meta.xml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<office:document-meta "
               "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
               "xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" "
               "xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
               "<office:meta><dc:title>Averunie Corpus ODT</dc:title>"
               "<dc:creator>Averunie</dc:creator><dc:language>en</dc:language>"
               "</office:meta></office:document-meta>"},
    };
    return writeStoredZip(path, entries);
}

bool writeEpub(const QString &path)
{
    const std::vector<std::pair<QByteArray, QByteArray>> entries = {
        {"mimetype", QByteArrayLiteral("application/epub+zip")},
        {"META-INF/container.xml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<container xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\" version=\"1.0\">"
               "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
               "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"},
        {"OEBPS/content.opf",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
             + "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\">"
               "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
               "<dc:title>Averunie Corpus EPUB</dc:title><dc:creator>Averunie</dc:creator>"
               "<dc:language>en</dc:language></metadata>"
               "<manifest><item id=\"c1\" href=\"chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>"
               "<item id=\"c2\" href=\"chapter2.xhtml\" media-type=\"application/xhtml+xml\"/></manifest>"
               "<spine><itemref idref=\"c1\"/><itemref idref=\"c2\"/></spine></package>"},
        {"OEBPS/chapter1.xhtml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?><!DOCTYPE html>"
                           "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Chapter 1</title></head>"
                           "<body><h1>Averunie corpus EPUB</h1><p>First chapter text.</p></body></html>")},
        {"OEBPS/chapter2.xhtml",
         QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?><!DOCTYPE html>"
                           "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Chapter 2</title></head>"
                           "<body><p>Second chapter text.</p></body></html>")},
    };
    return writeStoredZip(path, entries);
}

// ---------------------------------------------------------------------------
// Corpus inventory
// ---------------------------------------------------------------------------

QTemporaryDir &generatedDirectory()
{
    static QTemporaryDir directory;
    return directory;
}

const std::vector<CorpusEntry> &corpusEntries()
{
    static const std::vector<CorpusEntry> entries = [] {
        const QString root = QStringLiteral(AVERUNIE_CORPUS_DIR);
        const QString generated = generatedDirectory().path();
        std::vector<CorpusEntry> result;

        if (kPdfSupported) {
            result.push_back({QDir(root).filePath(QStringLiteral("pdf/zlib-crc-doc.pdf")),
                              DocumentFormat::Pdf, QStringLiteral("pdf"), true, false, {}, {}});
            result.push_back({QDir(root).filePath(QStringLiteral("pdf/multipage-text.pdf")),
                              DocumentFormat::Pdf, QStringLiteral("pdf")});
        }
        result.push_back({QDir(root).filePath(QStringLiteral("text/sample.csv")),
                          DocumentFormat::Csv, QStringLiteral("csv")});
        result.push_back({QDir(root).filePath(QStringLiteral("text/sample.json")),
                          DocumentFormat::Json, QStringLiteral("json")});
        result.push_back({QDir(root).filePath(QStringLiteral("text/sample.xml")),
                          DocumentFormat::Xml, QStringLiteral("xml")});
        result.push_back({QDir(root).filePath(QStringLiteral("text/sample.md")),
                          DocumentFormat::Markdown, QStringLiteral("markdown")});

        const QString scannedPdf = QDir(generated).filePath(QStringLiteral("scanned-image-only.pdf"));
        if (kPdfSupported && writeImageOnlyPdf(scannedPdf)) {
            result.push_back({scannedPdf, DocumentFormat::Pdf, QStringLiteral("pdf"), false, true});
        }

        const QString png = QDir(generated).filePath(QStringLiteral("image.png"));
        if (writeRasterImage(png, "PNG")) {
            result.push_back({png, DocumentFormat::Png, QStringLiteral("image"), false, true});
        }
        if (QImageWriter::supportedImageFormats().contains(QByteArrayLiteral("tiff"))) {
            const QString tiff = QDir(generated).filePath(QStringLiteral("image.tiff"));
            if (writeRasterImage(tiff, "TIFF")) {
                result.push_back({tiff, DocumentFormat::Tiff, QStringLiteral("image"), false, true});
            }
        }

        const QString docx = QDir(generated).filePath(QStringLiteral("sample.docx"));
        if (writeDocx(docx)) {
            result.push_back({docx, DocumentFormat::Docx, QStringLiteral("docx"), true, false,
                              QStringLiteral("Averunie Corpus DOCX"), QStringLiteral("Averunie")});
        }
        const QString xlsx = QDir(generated).filePath(QStringLiteral("sample.xlsx"));
        if (writeXlsx(xlsx)) {
            result.push_back({xlsx, DocumentFormat::Xlsx, QStringLiteral("xlsx"), true, false,
                              QStringLiteral("Averunie Corpus XLSX"), {}});
        }
        const QString pptx = QDir(generated).filePath(QStringLiteral("sample.pptx"));
        if (writePptx(pptx)) {
            result.push_back({pptx, DocumentFormat::Pptx, QStringLiteral("pptx"), true, false,
                              QStringLiteral("Averunie Corpus PPTX"), {}});
        }
        const QString odt = QDir(generated).filePath(QStringLiteral("sample.odt"));
        if (writeOdt(odt)) {
            result.push_back({odt, DocumentFormat::Odt, QStringLiteral("odt"), true, false,
                              QStringLiteral("Averunie Corpus ODT"), QStringLiteral("Averunie")});
        }
        const QString epub = QDir(generated).filePath(QStringLiteral("sample.epub"));
        if (writeEpub(epub)) {
            result.push_back({epub, DocumentFormat::Epub, QStringLiteral("epub"), true, false,
                              QStringLiteral("Averunie Corpus EPUB"), QStringLiteral("Averunie")});
        }
        return result;
    }();
    return entries;
}

} // namespace

TEST(CorpusDocuments, InventoryCoversEverySupportedFamily)
{
    QSet<DocumentFormat> seen;
    for (const CorpusEntry &entry : corpusEntries()) {
        seen.insert(entry.detected);
    }
    const QSet<DocumentFormat> expected = {
        DocumentFormat::Png, DocumentFormat::Docx, DocumentFormat::Xlsx,
        DocumentFormat::Pptx, DocumentFormat::Odt, DocumentFormat::Epub, DocumentFormat::Csv,
        DocumentFormat::Json, DocumentFormat::Xml, DocumentFormat::Markdown,
    };
    for (const DocumentFormat format : expected) {
        EXPECT_TRUE(seen.contains(format)) << FormatDetector::infoFor(format).id.toStdString();
    }
    if (kPdfSupported) {
        EXPECT_TRUE(seen.contains(DocumentFormat::Pdf));
    }
}

TEST(CorpusDocuments, EveryFileOpensAsStructuredDocument)
{
    const std::unique_ptr<FormatRegistry> registry = createDefaultFormatRegistry();
    ASSERT_NE(registry, nullptr);
    ASSERT_FALSE(corpusEntries().empty());

    for (const CorpusEntry &entry : corpusEntries()) {
        SCOPED_TRACE(entry.path.toStdString());
        ASSERT_TRUE(QFileInfo::exists(entry.path));

        const FormatInfo detected = FormatDetector::detect(entry.path);
        EXPECT_EQ(detected.format, entry.detected);
        EXPECT_FALSE(detected.id.isEmpty());

        QElapsedTimer timer;
        timer.start();
        const Result<Document> document = registry->load(entry.path, LoadOptions{});
        const qint64 elapsed = timer.elapsed();

        ASSERT_TRUE(document) << document.error().toString().toStdString();
        EXPECT_LT(elapsed, kOpenTimeLimitMs) << "opening took " << elapsed << " ms";

        EXPECT_EQ(document->format, entry.documentFormat);
        EXPECT_GT(document->pageCount(), 0);
        EXPECT_LE(document->pageCount(), 1000);
        EXPECT_GT(document->metadata.pageCount, 0);
        EXPECT_FALSE(document->sourcePath.isEmpty());
        EXPECT_FALSE(document->producerAdapter.isEmpty());

        if (entry.expectText) {
            EXPECT_FALSE(document->plainText().trimmed().isEmpty());
        }
        if (entry.expectEmptyText) {
            EXPECT_TRUE(document->plainText().trimmed().isEmpty());
        }
        if (!entry.expectedTitle.isEmpty()) {
            EXPECT_EQ(document->metadata.title, entry.expectedTitle);
        }
        if (!entry.expectedAuthor.isEmpty()) {
            EXPECT_EQ(document->metadata.author, entry.expectedAuthor);
        }
    }
}

TEST(CorpusDocuments, AccessibilityEngineHandlesEveryPdf)
{
    if (!kPdfSupported) {
        GTEST_SKIP() << "This build has no Qt PDF support.";
    }
    EXPECT_FALSE(AccessibilityEngine::ruleIds().isEmpty());

    const std::unique_ptr<FormatRegistry> registry = createDefaultFormatRegistry();
    ASSERT_NE(registry, nullptr);
    const AccessibilityEngine engine;

    int pdfCount = 0;
    for (const CorpusEntry &entry : corpusEntries()) {
        if (entry.detected != DocumentFormat::Pdf) {
            continue;
        }
        ++pdfCount;
        SCOPED_TRACE(entry.path.toStdString());
        const Result<Document> document = registry->load(entry.path, LoadOptions{});
        ASSERT_TRUE(document) << document.error().toString().toStdString();

        QElapsedTimer timer;
        timer.start();
        const QVector<AccessibilityFinding> findings = engine.evaluate(*document);
        EXPECT_LT(timer.elapsed(), kOpenTimeLimitMs);

        for (const AccessibilityFinding &finding : findings) {
            EXPECT_FALSE(finding.ruleId.isEmpty());
            EXPECT_FALSE(finding.description.isEmpty());
        }
    }
    EXPECT_GT(pdfCount, 0);
}

} // namespace averunie

int main(int argc, char **argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
