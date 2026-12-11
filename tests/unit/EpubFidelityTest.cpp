#include <gtest/gtest.h>

#include <QByteArray>
#include <QFile>
#include <QPair>
#include <QTemporaryDir>
#include <QVector>

#include "formats/archive/ZipArchive.h"
#include "formats/epub/EpubAdapter.h"

namespace averunie {
namespace {

// --- Minimal stored-only ZIP writer used by the EPUB fixtures ---------------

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

// --- Fixtures ---------------------------------------------------------------

QVector<QPair<QString, QByteArray>> epubFixture(bool includeNav)
{
    const QByteArray container =
        "<?xml version=\"1.0\"?>"
        "<container xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\" version=\"1.0\">"
        "<rootfiles>"
        "<rootfile full-path=\"OEBPS/missing.opf\" media-type=\"application/oebps-package+xml\"/>"
        "<rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>"
        "</rootfiles></container>";

    QByteArray opf =
        "<?xml version=\"1.0\"?>"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<dc:title>Fidelity book</dc:title><dc:creator>Fidelity author</dc:creator>"
        "<dc:language>en</dc:language><dc:identifier id=\"id\">urn:uuid:fidelity</dc:identifier>"
        "</metadata><manifest>";
    if (includeNav) {
        opf += "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" "
               "properties=\"nav\"/>";
    }
    opf +=
        "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>"
        // The hrefs are percent-encoded and one carries a fragment on purpose.
        "<item id=\"c2\" href=\"Text/chapter%202.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"c1\" href=\"Text/chapter1.xhtml#manifest\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"c3\" href=\"Text/chapter3.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"bad\" href=\"Text/broken.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"img\" href=\"Images/pic.png\" media-type=\"image/png\"/>"
        "</manifest>"
        // Deliberately not alphabetical, and one idref has no manifest item.
        "<spine toc=\"ncx\"><itemref idref=\"c2\"/><itemref idref=\"missing\"/>"
        "<itemref idref=\"c1\"/><itemref idref=\"bad\"/><itemref idref=\"c3\"/></spine>"
        "<guide><reference type=\"text\" title=\"Start reading\" "
        "href=\"Text/chapter1.xhtml#start\"/></guide></package>";

    const QByteArray chapter2 =
        "<?xml version=\"1.0\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Two</title>"
        "<style>p { color: red; }</style></head><body>"
        "<h1>Chapter 2</h1>"
        "<p>Intro with <strong>bold text</strong> and <em>italic text</em>.</p>"
        "<ul><li>Outer item<ul><li>Inner item</li></ul></li><li>Second item</li></ul>"
        "<table><caption>Sample table</caption>"
        "<tr><th>Header A</th><th>Header B</th></tr>"
        "<tr><td>A1</td><td>B2</td></tr></table>"
        "<p><img src=\"../Images/pic.png\" alt=\"A picture\"/></p>"
        "<p><a href=\"chapter1.xhtml#start\">Internal link</a> and "
        "<a href=\"https://example.org\">External link</a></p>"
        "<script>alert('never')</script>"
        "</body></html>";

    const QByteArray chapter1 =
        "<?xml version=\"1.0\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>One</title></head><body>"
        "<h2 id=\"start\">Chapter 1</h2>"
        "<blockquote><p>Quoted text.</p></blockquote>"
        "<pre>  preformatted\n    code line</pre>"
        "<p>Plain paragraph.</p>"
        "</body></html>";

    const QByteArray chapter3 =
        "<?xml version=\"1.0\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Three</title></head><body>"
        "<h3>Chapter 3</h3><p>Last chapter.</p></body></html>";

    // Deliberately malformed: unclosed elements and no end of document.
    const QByteArray broken =
        "<?xml version=\"1.0\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body><p>Broken chapter <b>text";

    const QByteArray nav =
        "<?xml version=\"1.0\"?>"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\" "
        "xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>Nav</title></head><body>"
        "<nav epub:type=\"toc\"><ol>"
        "<li><a href=\"Text/chapter%202.xhtml\">Two</a></li>"
        "<li><a href=\"Text/chapter1.xhtml#start\">One</a>"
        "<ol><li><a href=\"Text/chapter3.xhtml\">Three</a></li></ol></li>"
        "</ol></nav>"
        "<nav epub:type=\"landmarks\"><ol>"
        "<li><a epub:type=\"bodymatter\" href=\"Text/chapter1.xhtml#start\">Begin</a></li>"
        "</ol></nav></body></html>";

    const QByteArray ncx =
        "<?xml version=\"1.0\"?>"
        "<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\"><navMap>"
        "<navPoint id=\"n1\"><navLabel><text>NCX Two</text></navLabel>"
        "<content src=\"Text/chapter%202.xhtml\"/></navPoint>"
        "<navPoint id=\"n2\"><navLabel><text>NCX One</text></navLabel>"
        "<content src=\"Text/chapter1.xhtml\"/>"
        "<navPoint id=\"n3\"><navLabel><text>NCX Three</text></navLabel>"
        "<content src=\"Text/chapter3.xhtml\"/></navPoint></navPoint>"
        "</navMap></ncx>";

    QVector<QPair<QString, QByteArray>> entries;
    entries.append({QStringLiteral("mimetype"), QByteArray("application/epub+zip")});
    entries.append({QStringLiteral("META-INF/container.xml"), container});
    entries.append({QStringLiteral("OEBPS/content.opf"), opf});
    entries.append({QStringLiteral("OEBPS/Text/chapter 2.xhtml"), chapter2});
    entries.append({QStringLiteral("OEBPS/Text/chapter1.xhtml"), chapter1});
    entries.append({QStringLiteral("OEBPS/Text/chapter3.xhtml"), chapter3});
    entries.append({QStringLiteral("OEBPS/Text/broken.xhtml"), broken});
    entries.append({QStringLiteral("OEBPS/Images/pic.png"), QByteArray("\x89PNG\r\n", 6)});
    entries.append({QStringLiteral("OEBPS/toc.ncx"), ncx});
    if (includeNav) {
        entries.append({QStringLiteral("OEBPS/nav.xhtml"), nav});
    }
    return entries;
}

const LoadOptions kOptions{};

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

const OutlineItem *findOutline(const std::vector<OutlineItem> &items, const QString &title)
{
    for (const OutlineItem &item : items) {
        if (item.title == title) {
            return &item;
        }
        if (const OutlineItem *nested = findOutline(item.children, title)) {
            return nested;
        }
    }
    return nullptr;
}

TEST(EpubFidelity, FollowsSpineOrderAndPreservesStructure)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path =
        writePackage(directory, QStringLiteral("fidelity.epub"), epubFixture(true));
    ASSERT_FALSE(path.isEmpty());

    const EpubAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();
    const Document &document = *loaded;

    EXPECT_EQ(document.metadata.title, QStringLiteral("Fidelity book"));
    EXPECT_EQ(document.metadata.author, QStringLiteral("Fidelity author"));
    EXPECT_EQ(document.metadata.language, QStringLiteral("en"));

    // Spine order, not filename order. The missing idref is skipped and the
    // malformed chapter still occupies its spine position.
    ASSERT_EQ(document.pages.size(), 4);
    EXPECT_TRUE(document.pages.at(0).plainText.contains(QStringLiteral("Chapter 2")));
    EXPECT_TRUE(document.pages.at(1).plainText.contains(QStringLiteral("Chapter 1")));
    EXPECT_TRUE(document.pages.at(2).plainText.contains(QStringLiteral("Broken chapter")));
    EXPECT_TRUE(document.pages.at(3).plainText.contains(QStringLiteral("Chapter 3")));

    // Script and style content is never included.
    EXPECT_FALSE(document.pages.at(0).plainText.contains(QStringLiteral("never")));
    EXPECT_FALSE(document.pages.at(0).plainText.contains(QStringLiteral("color: red")));

    // Inline emphasis becomes TextSpan flags.
    const Block *intro = findBlock(document, BlockType::Paragraph, QStringLiteral("Intro with"));
    ASSERT_NE(intro, nullptr);
    bool sawBold = false;
    bool sawItalic = false;
    for (const TextSpan &span : intro->spans) {
        if (span.bold && span.text.contains(QStringLiteral("bold text"))) {
            sawBold = true;
        }
        if (span.italic && span.text.contains(QStringLiteral("italic text"))) {
            sawItalic = true;
        }
    }
    EXPECT_TRUE(sawBold);
    EXPECT_TRUE(sawItalic);

    // Nested lists keep their level.
    const Block *outer = findBlock(document, BlockType::List, QStringLiteral("Outer item"));
    ASSERT_NE(outer, nullptr);
    EXPECT_EQ(outer->listLevel, 0);
    const Block *inner = findBlock(document, BlockType::List, QStringLiteral("Inner item"));
    ASSERT_NE(inner, nullptr);
    EXPECT_EQ(inner->listLevel, 1);

    // Tables keep cells, headers, and dimensions.
    const Block *table = findBlock(document, BlockType::Table, QString());
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->table.rows, 2);
    EXPECT_EQ(table->table.columns, 2);
    EXPECT_EQ(table->table.caption, QStringLiteral("Sample table"));
    const TableCell *cell = table->table.cell(1, 1);
    ASSERT_NE(cell, nullptr);
    EXPECT_EQ(cell->text, QStringLiteral("B2"));
    const TableCell *header = table->table.cell(0, 0);
    ASSERT_NE(header, nullptr);
    EXPECT_TRUE(header->header);

    // Images keep alt text and a resolved part reference.
    const Block *image = findBlock(document, BlockType::Image, QString());
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->image.altText, QStringLiteral("A picture"));
    EXPECT_EQ(image->image.sourceReference, QStringLiteral("OEBPS/Images/pic.png"));

    // Links: internal links target the chapter page, external links do not.
    const Block *internal = findBlock(document, BlockType::Link, QStringLiteral("Internal link"));
    ASSERT_NE(internal, nullptr);
    EXPECT_EQ(internal->link.targetPage, 1);
    const Block *external = findBlock(document, BlockType::Link, QStringLiteral("External link"));
    ASSERT_NE(external, nullptr);
    EXPECT_EQ(external->link.targetPage, -1);

    // Preformatted text is preserved verbatim with a monospace span.
    const Block *pre = findBlock(document, BlockType::Paragraph, QStringLiteral("preformatted"));
    ASSERT_NE(pre, nullptr);
    EXPECT_TRUE(pre->text.contains(QStringLiteral("  preformatted")));
    ASSERT_FALSE(pre->spans.isEmpty());
    EXPECT_EQ(pre->spans.first().fontFamily, QStringLiteral("monospace"));

    // The EPUB 3 nav outline wins over NCX when both are present.
    const OutlineItem *two = findOutline(document.outline, QStringLiteral("Two"));
    ASSERT_NE(two, nullptr);
    EXPECT_EQ(two->pageIndex, 0);
    const OutlineItem *one = findOutline(document.outline, QStringLiteral("One"));
    ASSERT_NE(one, nullptr);
    EXPECT_EQ(one->pageIndex, 1);
    ASSERT_EQ(one->children.size(), 1u);
    EXPECT_EQ(one->children.front().title, QStringLiteral("Three"));
    EXPECT_EQ(one->children.front().pageIndex, 3);
    EXPECT_EQ(findOutline(document.outline, QStringLiteral("NCX Two")), nullptr);

    // Landmarks are mapped next to the table of contents.
    const OutlineItem *begin = findOutline(document.outline, QStringLiteral("Begin"));
    ASSERT_NE(begin, nullptr);
    EXPECT_EQ(begin->pageIndex, 1);
}

TEST(EpubFidelity, FallsBackToNcxOutline)
{
    if (!ZipArchive::isSupported()) {
        GTEST_SKIP() << "No ZIP backend is available in this build.";
    }
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path =
        writePackage(directory, QStringLiteral("ncx.epub"), epubFixture(false));
    ASSERT_FALSE(path.isEmpty());

    const EpubAdapter adapter;
    const Result<Document> loaded = adapter.load(path, kOptions);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().toString().toStdString();

    const OutlineItem *two = findOutline(loaded->outline, QStringLiteral("NCX Two"));
    ASSERT_NE(two, nullptr);
    EXPECT_EQ(two->pageIndex, 0);
    const OutlineItem *one = findOutline(loaded->outline, QStringLiteral("NCX One"));
    ASSERT_NE(one, nullptr);
    EXPECT_EQ(one->pageIndex, 1);
    ASSERT_EQ(one->children.size(), 1u);
    EXPECT_EQ(one->children.front().title, QStringLiteral("NCX Three"));
    EXPECT_EQ(one->children.front().pageIndex, 3);
}

} // namespace
} // namespace averunie
