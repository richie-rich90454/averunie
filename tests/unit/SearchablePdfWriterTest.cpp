#include <gtest/gtest.h>

#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QRectF>
#include <QTemporaryDir>
#include <QVector>

#include "processing/ocr/OcrTypes.h"
#include "processing/ocr/SearchablePdfWriter.h"

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfSelection>
#endif

namespace averunie {
namespace {

QImage makePageImage()
{
    QImage image(200, 120, QImage::Format_RGB888);
    image.fill(Qt::white);
    for (int y = 20; y < 40; ++y) {
        for (int x = 10; x < 190; ++x) {
            image.setPixel(x, y, qRgb(0, 0, 0));
        }
    }
    return image;
}

OcrPageResult makeOcrResult()
{
    OcrPageResult result;
    result.language = QStringLiteral("eng");
    result.engineName = QStringLiteral("test");

    OcrWord hello;
    hello.text = QStringLiteral("Hello");
    hello.boundingBox = QRectF(0.05, 0.15, 0.25, 0.10);
    hello.confidence = 0.95;

    OcrWord world;
    world.text = QStringLiteral("world");
    world.boundingBox = QRectF(0.35, 0.15, 0.25, 0.10);
    world.confidence = 0.90;

    result.words = {hello, world};

    OcrLine line;
    line.text = QStringLiteral("Hello world");
    line.boundingBox = QRectF(0.05, 0.15, 0.55, 0.10);
    line.words = result.words;
    result.lines = {line};
    result.text = QStringLiteral("Hello world");
    return result;
}

OcrPageResult makeOcrResultFor(const QString &word)
{
    OcrPageResult result;
    OcrWord entry;
    entry.text = word;
    entry.boundingBox = QRectF(0.1, 0.1, 0.3, 0.1);
    entry.confidence = 0.9;
    result.words = {entry};
    result.text = word;
    return result;
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

/// Offsets of the in-use objects, read from the cross-reference table.
QVector<qlonglong> xrefOffsets(const QByteArray &pdf)
{
    const int marker = pdf.lastIndexOf("startxref");
    if (marker < 0) {
        return {};
    }
    int position = marker + 9;
    while (position < pdf.size()
           && (pdf.at(position) == '\r' || pdf.at(position) == '\n' || pdf.at(position) == ' ')) {
        ++position;
    }
    int end = position;
    while (end < pdf.size() && pdf.at(end) >= '0' && pdf.at(end) <= '9') {
        ++end;
    }
    const qlonglong xref = pdf.mid(position, end - position).toLongLong();
    if (xref <= 0 || xref >= pdf.size()) {
        return {};
    }

    const QByteArray block = pdf.mid(static_cast<int>(xref));
    if (!block.startsWith("xref")) {
        return {};
    }
    const int countStart = block.indexOf("0 ") + 2;
    const int countEnd = block.indexOf('\n', countStart);
    if (countStart < 2 || countEnd < 0) {
        return {};
    }
    const int count = block.mid(countStart, countEnd - countStart).trimmed().toInt();

    QVector<qlonglong> offsets;
    int position2 = countEnd + 1;
    for (int i = 0; i < count; ++i) {
        const QByteArray entry = block.mid(position2, 20);
        position2 += 20;
        if (entry.size() < 20) {
            break;
        }
        if (entry.at(17) == 'n') {
            offsets.append(entry.left(10).toLongLong());
        }
    }
    return offsets;
}

} // namespace

TEST(SearchablePdfWriterTest, WritesWellFormedPdf)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("searchable.pdf"));

    const auto result = SearchablePdfWriter::write(path, makePageImage(), makeOcrResult());
    ASSERT_TRUE(result) << result.error().toString().toStdString();
    EXPECT_EQ(result->pageCount, 1);
    EXPECT_EQ(result->placedWords, 2);
    EXPECT_EQ(result->unmappedWords, 0);

    const QByteArray pdf = readFile(path);
    ASSERT_FALSE(pdf.isEmpty());
    EXPECT_TRUE(pdf.startsWith("%PDF-1."));
    EXPECT_TRUE(pdf.trimmed().endsWith("%%EOF"));

    const QVector<qlonglong> offsets = xrefOffsets(pdf);
    ASSERT_GE(offsets.size(), 7);
    for (int i = 1; i < offsets.size(); ++i) {
        EXPECT_LT(offsets.at(i - 1), offsets.at(i)) << "xref offsets must increase";
    }
    for (int i = 0; i < offsets.size(); ++i) {
        const QByteArray header = pdf.mid(static_cast<int>(offsets.at(i)), 16);
        EXPECT_TRUE(header.startsWith(QByteArray::number(i + 1) + " 0 obj"))
            << "object " << i + 1 << " is not at its xref offset";
    }

    EXPECT_TRUE(pdf.contains("/Type /Pages"));
    EXPECT_TRUE(pdf.contains("/Count 1"));
    EXPECT_TRUE(pdf.contains("/Subtype /Image"));
}

TEST(SearchablePdfWriterTest, InvisibleTextLayerIsUncompressed)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("searchable.pdf"));

    const auto result = SearchablePdfWriter::write(path, makePageImage(), makeOcrResult());
    ASSERT_TRUE(result) << result.error().toString().toStdString();

    const QByteArray pdf = readFile(path);
    ASSERT_FALSE(pdf.isEmpty());
    EXPECT_TRUE(pdf.contains("3 Tr")) << "text must use the invisible render mode";
    EXPECT_TRUE(pdf.contains("(Hello) Tj"));
    EXPECT_TRUE(pdf.contains("(world) Tj"));
    EXPECT_TRUE(pdf.contains("/F1"));
}

TEST(SearchablePdfWriterTest, EscapesStringLiterals)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("searchable.pdf"));

    OcrPageResult ocr = makeOcrResult();
    OcrWord tricky;
    tricky.text = QStringLiteral("a(b)c\\d");
    tricky.boundingBox = QRectF(0.05, 0.5, 0.4, 0.1);
    ocr.words = {tricky};

    const auto result = SearchablePdfWriter::write(path, makePageImage(), ocr);
    ASSERT_TRUE(result) << result.error().toString().toStdString();

    const QByteArray pdf = readFile(path);
    EXPECT_TRUE(pdf.contains("(a\\(b\\)c\\\\d) Tj"));
}

TEST(SearchablePdfWriterTest, RejectsOversizedImage)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("searchable.pdf"));

    QImage image(20, 20, QImage::Format_RGB888);
    image.fill(Qt::white);

    SearchablePdfWriter::Options options;
    options.maxImageDimension = 10;

    const auto result = SearchablePdfWriter::write(path, image, makeOcrResult(), options);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::ResourceLimit);
}

TEST(SearchablePdfWriterTest, NonLatinTextIsNeverDroppedSilently)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("searchable.pdf"));

    OcrPageResult ocr = makeOcrResult();
    OcrWord cjk;
    cjk.text = QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD");
    cjk.boundingBox = QRectF(0.05, 0.5, 0.2, 0.1);
    ocr.words.append(cjk);

    const auto result = SearchablePdfWriter::write(path, makePageImage(), ocr);
    ASSERT_TRUE(result) << result.error().toString().toStdString();

    if (result->unmappedWords > 0) {
        bool reported = false;
        for (const SearchablePdfWarning &warning : result->warnings) {
            if (warning.code == SearchablePdfWarningCode::UnicodeFontUnavailable
                || warning.code == SearchablePdfWarningCode::UnmappedText) {
                reported = true;
            }
        }
        EXPECT_TRUE(reported) << "skipped text must be reported, not silently lost";
    } else {
        EXPECT_TRUE(readFile(path).contains("/F2"));
    }
}

TEST(SearchablePdfWriterTest, WritesTwoPagesIntoOnePdf)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("multi.pdf"));

    const QVector<SearchablePdfWriter::PageInput> pages = {
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResult()},
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResultFor(QStringLiteral("Second"))}};
    const auto result = SearchablePdfWriter::write(path, pages);
    ASSERT_TRUE(result) << result.error().toString().toStdString();
    EXPECT_EQ(result->pageCount, 2);
    EXPECT_EQ(result->placedWords, 3);

    const QByteArray pdf = readFile(path);
    ASSERT_FALSE(pdf.isEmpty());
    EXPECT_TRUE(pdf.contains("/Count 2"));
    EXPECT_EQ(pdf.count("/Type /Page "), 2);
    EXPECT_EQ(pdf.count("/Subtype /Image"), 2);

    const QVector<qlonglong> offsets = xrefOffsets(pdf);
    ASSERT_FALSE(offsets.isEmpty());
    for (int i = 0; i < offsets.size(); ++i) {
        const QByteArray header = pdf.mid(static_cast<int>(offsets.at(i)), 16);
        EXPECT_TRUE(header.startsWith(QByteArray::number(i + 1) + " 0 obj"))
            << "object " << i + 1 << " is not at its xref offset";
    }
}

TEST(SearchablePdfWriterTest, KeepsPerPageSizes)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("sizes.pdf"));

    QImage wide(300, 100, QImage::Format_RGB888);
    wide.fill(Qt::white);
    QImage tall(120, 220, QImage::Format_RGB888);
    tall.fill(Qt::white);

    const QVector<SearchablePdfWriter::PageInput> pages = {
        SearchablePdfWriter::PageInput{wide, makeOcrResult()},
        SearchablePdfWriter::PageInput{tall, makeOcrResult()}};
    const auto result = SearchablePdfWriter::write(path, pages);
    ASSERT_TRUE(result) << result.error().toString().toStdString();

    const QByteArray pdf = readFile(path);
    EXPECT_EQ(pdf.count("/MediaBox "), 2);
    EXPECT_TRUE(pdf.contains("/MediaBox [0 0 225.0000 75.0000]"));
    EXPECT_TRUE(pdf.contains("/MediaBox [0 0 90.0000 165.0000]"));
}

TEST(SearchablePdfWriterTest, HandlesOddAndEvenPageCounts)
{
    for (int pageCount = 1; pageCount <= 4; ++pageCount) {
        QTemporaryDir directory;
        ASSERT_TRUE(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("pages-%1.pdf").arg(pageCount));

        QVector<SearchablePdfWriter::PageInput> pages;
        for (int i = 0; i < pageCount; ++i) {
            pages.append(SearchablePdfWriter::PageInput{
                makePageImage(), makeOcrResultFor(QStringLiteral("Page%1").arg(i))});
        }
        const auto result = SearchablePdfWriter::write(path, pages);
        ASSERT_TRUE(result) << result.error().toString().toStdString();
        EXPECT_EQ(result->pageCount, pageCount);
        const QByteArray pdf = readFile(path);
        EXPECT_TRUE(pdf.contains("/Count " + QByteArray::number(pageCount)));
        EXPECT_EQ(pdf.count("/Type /Page "), pageCount);
    }
}

TEST(SearchablePdfWriterTest, RejectsTooManyPages)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("many.pdf"));

    const QVector<SearchablePdfWriter::PageInput> pages = {
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResult()},
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResult()}};
    SearchablePdfWriter::Options options;
    options.maxPages = 1;

    const auto result = SearchablePdfWriter::write(path, pages, options);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::ResourceLimit);
}

TEST(SearchablePdfWriterTest, RejectsTotalPixelBudget)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("pixels.pdf"));

    const QVector<SearchablePdfWriter::PageInput> pages = {
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResult()},
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResult()}};
    SearchablePdfWriter::Options options;
    options.maxTotalPixels = 1000;

    const auto result = SearchablePdfWriter::write(path, pages, options);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::ResourceLimit);
}

TEST(SearchablePdfWriterTest, RejectsTotalByteBudget)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("bytes.pdf"));

    const QVector<SearchablePdfWriter::PageInput> pages = {
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResult()},
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResult()}};
    SearchablePdfWriter::Options options;
    options.maxTotalBytes = 1000;

    const auto result = SearchablePdfWriter::write(path, pages, options);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::ResourceLimit);
}

TEST(SearchablePdfWriterTest, RejectsEmptyInput)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("empty.pdf"));

    const auto result =
        SearchablePdfWriter::write(path, QVector<SearchablePdfWriter::PageInput>{});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::InvalidDocument);
}

#ifdef AVERUNIE_HAVE_QT_PDF
TEST(SearchablePdfWriterTest, ReopensAndExtractsText)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("searchable.pdf"));

    const auto result = SearchablePdfWriter::write(path, makePageImage(), makeOcrResult());
    ASSERT_TRUE(result) << result.error().toString().toStdString();
    EXPECT_TRUE(result->validation.performed);
    EXPECT_TRUE(result->validation.opened);
    EXPECT_TRUE(result->validation.pageCountMatches);
    EXPECT_TRUE(result->validation.textExtractionMatches);

    QPdfDocument document;
    ASSERT_EQ(document.load(path), QPdfDocument::Error::None);
    EXPECT_EQ(document.pageCount(), 1);
    const QString text = document.getAllText(0).text();
    EXPECT_TRUE(text.contains(QStringLiteral("Hello")));
    EXPECT_TRUE(text.contains(QStringLiteral("world")));
}

TEST(SearchablePdfWriterTest, ReopensEveryPage)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("multi.pdf"));

    const QVector<SearchablePdfWriter::PageInput> pages = {
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResult()},
        SearchablePdfWriter::PageInput{makePageImage(), makeOcrResultFor(QStringLiteral("Second"))}};
    const auto result = SearchablePdfWriter::write(path, pages);
    ASSERT_TRUE(result) << result.error().toString().toStdString();
    EXPECT_TRUE(result->validation.performed);
    EXPECT_TRUE(result->validation.opened);
    EXPECT_TRUE(result->validation.pageCountMatches);
    EXPECT_TRUE(result->validation.textExtractionMatches);
    EXPECT_EQ(result->validation.actualPageCount, 2);

    QPdfDocument document;
    ASSERT_EQ(document.load(path), QPdfDocument::Error::None);
    ASSERT_EQ(document.pageCount(), 2);
    EXPECT_TRUE(document.getAllText(0).text().contains(QStringLiteral("Hello")));
    EXPECT_TRUE(document.getAllText(1).text().contains(QStringLiteral("Second")));
}
#endif

} // namespace averunie
