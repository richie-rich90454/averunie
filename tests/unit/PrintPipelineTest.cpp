#include <gtest/gtest.h>

#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QTextDocument>
#include <QTemporaryDir>

#include <stop_token>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfSelection>
#endif

#include "pdf/printing/PrintPipeline.h"

namespace {

using averunie::ErrorCode;
using averunie::PrintOptions;
using averunie::PrintPipeline;

/// A real multi-page PDF used as input for the print pipeline. Tests write PDF
/// files instead of touching a physical printer, so they run headlessly.
bool writeMultiPagePdf(const QString &path, int pages)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));

    QPainter painter(&writer);
    if (!painter.isActive()) {
        return false;
    }
    QFont font(QStringLiteral("Arial"));
    font.setPointSize(20);
    painter.setFont(font);
    for (int page = 0; page < pages; ++page) {
        if (page > 0 && !writer.newPage()) {
            painter.end();
            return false;
        }
        painter.drawText(QPointF(72, 100), QStringLiteral("Source page %1").arg(page + 1));
    }
    painter.end();
    return true;
}

#ifdef AVERUNIE_HAVE_QT_PDF
int pdfPageCount(const QString &path)
{
    QPdfDocument document;
    if (document.load(path) != QPdfDocument::Error::None) {
        return -1;
    }
    return document.pageCount();
}

QString pdfText(const QString &path)
{
    QPdfDocument document;
    if (document.load(path) != QPdfDocument::Error::None) {
        return {};
    }
    QString text;
    for (int page = 0; page < document.pageCount(); ++page) {
        text += document.getAllText(page).text();
        text += u'\n';
    }
    return text;
}
#endif

} // namespace

TEST(PrintPipeline, ParsesPageRanges)
{
    const auto all = PrintPipeline::parsePageRanges(QString(), 3);
    ASSERT_TRUE(all);
    EXPECT_EQ(*all, (QList<int>{0, 1, 2}));

    const auto mixed = PrintPipeline::parsePageRanges(QStringLiteral("1-2,4"), 5);
    ASSERT_TRUE(mixed);
    EXPECT_EQ(*mixed, (QList<int>{0, 1, 3}));

    const auto openEnded = PrintPipeline::parsePageRanges(QStringLiteral("3-"), 5);
    ASSERT_TRUE(openEnded);
    EXPECT_EQ(*openEnded, (QList<int>{2, 3, 4}));
}

TEST(PrintPipeline, RejectsInvalidPageRanges)
{
    EXPECT_FALSE(PrintPipeline::parsePageRanges(QStringLiteral("0"), 5));
    EXPECT_FALSE(PrintPipeline::parsePageRanges(QStringLiteral("4-2"), 5));
    EXPECT_FALSE(PrintPipeline::parsePageRanges(QStringLiteral("6"), 5));
    EXPECT_FALSE(PrintPipeline::parsePageRanges(QStringLiteral("abc"), 5));
    EXPECT_FALSE(PrintPipeline::parsePageRanges(QStringLiteral("1,,2"), 5));
}

TEST(PrintPipeline, PrintsMultiPagePdfToPdfFile)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString source = directory.filePath(QStringLiteral("source.pdf"));
    const QString output = directory.filePath(QStringLiteral("printed.pdf"));
    ASSERT_TRUE(writeMultiPagePdf(source, 3));

    PrintPipeline pipeline;
    const auto result = pipeline.printPdfToFile(source, output);
    ASSERT_TRUE(result) << result.error().toString().toStdString();
    EXPECT_EQ(result->pageCount, 3);
    EXPECT_EQ(result->pagesPrinted, 3);
    EXPECT_EQ(QFileInfo(result->outputPath).absoluteFilePath(),
              QFileInfo(output).absoluteFilePath());

    EXPECT_TRUE(QFileInfo::exists(output));
    EXPECT_GT(QFileInfo(output).size(), 0);
    EXPECT_EQ(pdfPageCount(output), 3);
#else
    GTEST_SKIP() << "Qt PDF is unavailable in this build";
#endif
}

TEST(PrintPipeline, HonorsPageRanges)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString source = directory.filePath(QStringLiteral("source.pdf"));
    const QString output = directory.filePath(QStringLiteral("selected.pdf"));
    ASSERT_TRUE(writeMultiPagePdf(source, 4));

    PrintOptions options;
    options.pageRanges = QStringLiteral("2-3");
    PrintPipeline pipeline(options);

    const auto result = pipeline.printPdfToFile(source, output);
    ASSERT_TRUE(result) << result.error().toString().toStdString();
    EXPECT_EQ(result->pageCount, 4);
    EXPECT_EQ(result->pagesPrinted, 2);
    EXPECT_EQ(pdfPageCount(output), 2);
#else
    GTEST_SKIP() << "Qt PDF is unavailable in this build";
#endif
}

TEST(PrintPipeline, ReportsInvalidPageRange)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString source = directory.filePath(QStringLiteral("source.pdf"));
    const QString output = directory.filePath(QStringLiteral("invalid.pdf"));
    ASSERT_TRUE(writeMultiPagePdf(source, 3));

    PrintOptions options;
    options.pageRanges = QStringLiteral("4-6");
    PrintPipeline pipeline(options);

    const auto result = pipeline.printPdfToFile(source, output);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::General);
    EXPECT_TRUE(result.error().message.contains(QStringLiteral("Invalid page range"),
                                                Qt::CaseInsensitive));
#else
    GTEST_SKIP() << "Qt PDF is unavailable in this build";
#endif
}

TEST(PrintPipeline, CancelledJobPrintsNothing)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString source = directory.filePath(QStringLiteral("source.pdf"));
    const QString output = directory.filePath(QStringLiteral("cancelled.pdf"));
    ASSERT_TRUE(writeMultiPagePdf(source, 3));

    std::stop_source stopSource;
    stopSource.request_stop();

    PrintPipeline pipeline;
    const auto result = pipeline.printPdfToFile(source, output, stopSource.get_token());
    ASSERT_FALSE(result);
    EXPECT_TRUE(result.error().message.contains(QStringLiteral("cancel"), Qt::CaseInsensitive));

    EXPECT_FALSE(QFileInfo::exists(output));
#else
    GTEST_SKIP() << "Qt PDF is unavailable in this build";
#endif
}

TEST(PrintPipeline, PrintsTextWithHeadingAndTable)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    // The offscreen platform has no font database on Windows. Register one
    // system font so the printed text has real glyphs, or skip honestly.
    if (QFontDatabase::families().isEmpty()) {
        for (const QString &font : {QStringLiteral("C:/Windows/Fonts/segoeui.ttf"),
                                    QStringLiteral("C:/Windows/Fonts/arial.ttf"),
                                    QStringLiteral("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")}) {
            if (QFileInfo::exists(font) && QFontDatabase::addApplicationFont(font) >= 0) {
                break;
            }
        }
        if (!QFontDatabase::families().isEmpty()) {
            QGuiApplication::setFont(QFont(QFontDatabase::families().constFirst()));
        }
    }
    if (QFontDatabase::families().isEmpty()) {
        GTEST_SKIP() << "No font is available for printing text";
    }

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString output = directory.filePath(QStringLiteral("text.pdf"));

    QTextDocument document;
    document.setHtml(QStringLiteral(
        "<h1>Quarterly report</h1>"
        "<p>Prepared for the reading workspace.</p>"
        "<table border='1' cellspacing='0' cellpadding='4'>"
        "<tr><th>Region</th><th>Total</th></tr>"
        "<tr><td>North</td><td>42</td></tr>"
        "<tr><td>South</td><td>17</td></tr>"
        "</table>"));

    PrintPipeline pipeline;
    const auto result = pipeline.printTextToFile(document, output);
    ASSERT_TRUE(result) << result.error().toString().toStdString();
    EXPECT_GT(result->pageCount, 0);
    EXPECT_EQ(result->pagesPrinted, result->pageCount);

    EXPECT_TRUE(QFileInfo::exists(output));
    EXPECT_GT(QFileInfo(output).size(), 0);

    const QString text = pdfText(output);
    EXPECT_TRUE(text.contains(QStringLiteral("Quarterly report"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("Region"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("North"))) << text.toStdString();
#else
    GTEST_SKIP() << "Qt PDF is unavailable in this build";
#endif
}

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
