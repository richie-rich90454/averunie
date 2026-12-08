#include <gtest/gtest.h>

#include <QDate>
#include <QDateTime>
#include <QTimeZone>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTime>
#include <QTemporaryDir>

#include <optional>

#include "core/domain/DocumentModel.h"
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
    table.text = QStringLiteral("Name | Value");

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

std::optional<QString> readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    return QString::fromUtf8(file.readAll());
}

QString failureSummary(const ExportResult &result)
{
    return result.validation.failures.join(QStringLiteral("; "));
}

} // namespace

TEST(ExportTest, PlainTextPreservesReadingOrder)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        makeDocument(), ExportFormat::PlainText, directory.filePath(QStringLiteral("sample.txt")));

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    const std::optional<QString> content = readFile(result.outputPath);
    ASSERT_TRUE(content.has_value());
    EXPECT_TRUE(content->contains(QStringLiteral("Heading")));
    EXPECT_TRUE(content->contains(QStringLiteral("A paragraph.")));
    EXPECT_TRUE(content->contains(QStringLiteral("First item")));
    EXPECT_EQ(result.preserved.headings, 1);
    EXPECT_EQ(result.preserved.tables, 1);
}

TEST(ExportTest, MarkdownKeepsHeadingsListsAndTables)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        makeDocument(), ExportFormat::Markdown, directory.filePath(QStringLiteral("sample.md")));

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    const std::optional<QString> content = readFile(result.outputPath);
    ASSERT_TRUE(content.has_value());
    EXPECT_TRUE(content->contains(QStringLiteral("# Heading")));
    EXPECT_TRUE(content->contains(QStringLiteral("- First item")));
    EXPECT_TRUE(content->contains(QStringLiteral("| Name | Value |")));
}

TEST(ExportTest, AccessibleHtmlEscapesScriptMarkup)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    Document document = makeDocument();
    document.pages[0].blocks[1].text = QStringLiteral("<script>alert(\"x\")</script>");

    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        document, ExportFormat::AccessibleHtml, directory.filePath(QStringLiteral("sample.html")));

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    const std::optional<QString> content = readFile(result.outputPath);
    ASSERT_TRUE(content.has_value());
    EXPECT_TRUE(content->contains(QStringLiteral("&lt;script&gt;")));
    EXPECT_FALSE(content->contains(QStringLiteral("<script>")));
    EXPECT_TRUE(content->contains(QStringLiteral("<h1")));
    EXPECT_TRUE(content->contains(QStringLiteral("<table")));
    EXPECT_TRUE(content->contains(QStringLiteral("<th")));
}

TEST(ExportTest, CsvQuotesTableFields)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        makeDocument(), ExportFormat::Csv, directory.filePath(QStringLiteral("sample.csv")));

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    const std::optional<QString> content = readFile(result.outputPath);
    ASSERT_TRUE(content.has_value());
    EXPECT_TRUE(content->contains(QStringLiteral("Name,Value")));
    EXPECT_TRUE(content->contains(QStringLiteral("\"Alice, Jr.\",\"He said \"\"hello\"\"\"")));
    EXPECT_EQ(result.preserved.tables, 1);
}

TEST(ExportTest, JsonMetadataRoundTrips)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const Document document = makeDocument();
    DocumentExporter exporter;
    const ExportResult result = exporter.exportDocument(
        document, ExportFormat::Json, directory.filePath(QStringLiteral("sample.json")));

    ASSERT_TRUE(result.succeeded()) << failureSummary(result).toStdString();
    const std::optional<QString> content = readFile(result.outputPath);
    ASSERT_TRUE(content.has_value());

    QJsonParseError error;
    const QJsonDocument json = QJsonDocument::fromJson(content->toUtf8(), &error);
    ASSERT_EQ(error.error, QJsonParseError::NoError);
    ASSERT_TRUE(json.isObject());

    const QJsonObject metadata = json.object().value(QStringLiteral("metadata")).toObject();
    EXPECT_EQ(metadata.value(QStringLiteral("title")).toString(), document.metadata.title);
    EXPECT_EQ(metadata.value(QStringLiteral("author")).toString(), document.metadata.author);
    EXPECT_EQ(metadata.value(QStringLiteral("subject")).toString(), document.metadata.subject);
    EXPECT_EQ(metadata.value(QStringLiteral("keywords")).toString(), document.metadata.keywords);
    EXPECT_EQ(metadata.value(QStringLiteral("language")).toString(), document.metadata.language);
    EXPECT_EQ(metadata.value(QStringLiteral("pageCount")).toInt(), document.metadata.pageCount);
    EXPECT_EQ(metadata.value(QStringLiteral("created")).toString(),
              document.metadata.created.toString(Qt::ISODate));

    const QJsonArray pages = json.object().value(QStringLiteral("pages")).toArray();
    ASSERT_EQ(pages.size(), 1);
    EXPECT_EQ(pages.at(0).toObject().value(QStringLiteral("blocks")).toArray().size(),
              document.pages[0].blocks.size());
}

} // namespace averunie

