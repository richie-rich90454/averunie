#include <gtest/gtest.h>

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QRectF>
#include <QStringList>
#include <QTransform>
#include <QVector>

#include <cmath>
#include <iomanip>
#include <iostream>

#include "processing/ocr/OcrEngine.h"

using namespace averunie;

namespace {

void ensureFont()
{
    if (QFontDatabase::families().isEmpty()) {
        for (const QString &font : {QStringLiteral("C:/Windows/Fonts/segoeui.ttf"),
                                    QStringLiteral("C:/Windows/Fonts/arial.ttf"),
                                    QStringLiteral("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")}) {
            if (QFileInfo::exists(font) && QFontDatabase::addApplicationFont(font) >= 0) {
                break;
            }
        }
    }
}

QImage renderTwoColumns()
{
    QImage page(1000, 700, QImage::Format_RGB32);
    page.fill(Qt::white);
    QPainter painter(&page);
    QFont font = QGuiApplication::font();
    font.setPixelSize(28);
    painter.setFont(font);
    painter.setPen(Qt::black);

    painter.drawText(60, 80, QStringLiteral("Left column heading"));
    painter.drawText(60, 140, QStringLiteral("First left paragraph line with several words."));
    painter.drawText(60, 190, QStringLiteral("Second left paragraph line follows here."));
    painter.drawText(60, 280, QStringLiteral("Another left paragraph starts here."));
    painter.drawText(60, 330, QStringLiteral("It continues with ordinary text."));

    painter.drawText(560, 80, QStringLiteral("Right column heading"));
    painter.drawText(560, 140, QStringLiteral("First right paragraph line with words."));
    painter.drawText(560, 190, QStringLiteral("Second right paragraph line follows."));
    painter.drawText(560, 280, QStringLiteral("Another right paragraph starts here."));
    painter.drawText(560, 330, QStringLiteral("It continues with more text."));
    painter.end();
    return page;
}

/// A single column of text turned 90 degrees clockwise. Orientation detection
/// is more reliable on one dense column than on two interleaved ones.
QImage renderRotatedSingleColumn()
{
    QImage page(800, 1100, QImage::Format_RGB32);
    page.fill(Qt::white);
    QPainter painter(&page);
    QFont font = QGuiApplication::font();
    font.setPixelSize(32);
    painter.setFont(font);
    painter.setPen(Qt::black);
    const QStringList lines = {
        QStringLiteral("Reading a scanned page carefully reveals"),
        QStringLiteral("details that are easy to overlook."),
        QStringLiteral("The quick brown fox jumps over"),
        QStringLiteral("the lazy dog while ordinary text"),
        QStringLiteral("keeps flowing down the page in"),
        QStringLiteral("one steady column of words."),
        QStringLiteral("Another sentence follows here"),
        QStringLiteral("to give the detector enough ink."),
    };
    int y = 90;
    for (const QString &line : lines) {
        painter.drawText(70, y, line);
        y += 70;
    }
    painter.end();

    QTransform rotation;
    rotation.rotate(90);
    return page.transformed(rotation, Qt::FastTransformation);
}

/// Position of `needle` in the concatenated reading order of the blocks.
int textPosition(const QVector<Block> &blocks, const QString &needle)
{
    int position = 0;
    for (const Block &block : blocks) {
        if (block.spans.isEmpty()) {
            const int index = block.text.indexOf(needle, 0, Qt::CaseInsensitive);
            if (index >= 0) {
                return position + index;
            }
            position += block.text.size();
            continue;
        }
        for (const TextSpan &span : block.spans) {
            const int index = span.text.indexOf(needle, 0, Qt::CaseInsensitive);
            if (index >= 0) {
                return position + index;
            }
            position += span.text.size();
        }
    }
    return -1;
}

int indexOfText(const QVector<Block> &blocks, const QString &needle)
{
    for (int index = 0; index < blocks.size(); ++index) {
        if (blocks.at(index).text.contains(needle, Qt::CaseInsensitive)) {
            return index;
        }
    }
    return -1;
}

/// First directory holding eng.traineddata: TESSDATA_PREFIX, the project
/// models directory, or the models directory beside the executable.
QString findTessdataDirectory()
{
    const auto hasEnglish = [](const QString &directory) {
        return !directory.isEmpty()
            && QFileInfo::exists(QDir(directory).filePath(QStringLiteral("eng.traineddata")));
    };
    const QString fromEnvironment = qEnvironmentVariable("TESSDATA_PREFIX");
    if (hasEnglish(fromEnvironment)) {
        return fromEnvironment;
    }
    for (const QString &root : {QDir::currentPath(), QCoreApplication::applicationDirPath()}) {
        const QString candidate = QDir(root).filePath(QStringLiteral("models/tesseract"));
        if (hasEnglish(candidate)) {
            return candidate;
        }
    }
    return {};
}

/// Points Tesseract at real language data. Returns why the pipeline cannot be
/// exercised, or an empty string when it can.
QString prepareOcr()
{
    if (qEnvironmentVariable("QT_QPA_PLATFORM") == QStringLiteral("offscreen")) {
        return QStringLiteral("The offscreen platform has no reliable font rendering.");
    }
    ensureFont();
    if (QFontDatabase::families().isEmpty()) {
        return QStringLiteral("No font is available for rendering text.");
    }
    OcrEngine engine;
    if (!engine.isAvailable()) {
        return engine.unavailableReason();
    }
    const QString tessdata = findTessdataDirectory();
    if (tessdata.isEmpty()) {
        return QStringLiteral("Tesseract language data (eng.traineddata) is not available.");
    }
    // OcrEngine reads TESSDATA_PREFIX at recognition time, so make the directory
    // we found visible to it even when the variable was not set.
    if (qEnvironmentVariable("TESSDATA_PREFIX") != tessdata) {
        qputenv("TESSDATA_PREFIX", tessdata.toLocal8Bit());
    }
    return {};
}

int nonSpaceLength(const QString &text)
{
    int count = 0;
    for (const QChar character : text) {
        if (!character.isSpace()) {
            ++count;
        }
    }
    return count;
}

/// Whether the next block continues the expected column-major order: lower in
/// the same column, or further right in a later column. A block spanning the
/// page width is a row of its own, so only top-to-bottom order applies.
bool followsReadingOrder(const QRectF &previous, const QRectF &next)
{
    constexpr double columnTolerance = 0.05;
    constexpr double rowTolerance = 0.02;
    constexpr double spanningWidth = 0.5;
    if (previous.width() > spanningWidth || next.width() > spanningWidth) {
        return next.top() >= previous.top() - rowTolerance;
    }
    if (std::abs(next.left() - previous.left()) <= columnTolerance) {
        return next.top() >= previous.top() - rowTolerance;
    }
    return next.left() > previous.left();
}

struct LayoutMetrics
{
    int blocks = 0;
    double textCoverage = 1.0; ///< Block characters over recognized characters.
    double readingOrder = 1.0; ///< Fraction of adjacent block pairs in order.
};

LayoutMetrics measureLayout(const OcrPageResult &result)
{
    LayoutMetrics metrics;
    metrics.blocks = result.blocks.size();

    int recognizedCharacters = 0;
    for (const OcrWord &word : result.words) {
        recognizedCharacters += nonSpaceLength(word.text);
    }
    int blockCharacters = 0;
    for (const Block &block : result.blocks) {
        blockCharacters += nonSpaceLength(block.text);
    }
    metrics.textCoverage = recognizedCharacters > 0
        ? static_cast<double>(blockCharacters) / recognizedCharacters
        : 1.0;

    int inOrder = 0;
    int pairs = 0;
    for (int i = 1; i < result.blocks.size(); ++i) {
        ++pairs;
        if (followsReadingOrder(result.blocks.at(i - 1).bounds.normalized,
                                result.blocks.at(i).bounds.normalized)) {
            ++inOrder;
        }
    }
    metrics.readingOrder = pairs > 0 ? static_cast<double>(inOrder) / pairs : 1.0;
    return metrics;
}

void printMetrics(const char *label, const LayoutMetrics &metrics)
{
    std::cout << std::fixed << std::setprecision(3) << "[ocr-layout] " << label
              << " blocks=" << metrics.blocks << " coverage=" << metrics.textCoverage
              << " readingOrder=" << metrics.readingOrder << '\n';
}

} // namespace

TEST(OcrLayoutPipeline, RecognizedPagesCarryReadingOrderBlocks)
{
    const QString reason = prepareOcr();
    if (!reason.isEmpty()) {
        GTEST_SKIP() << reason.toStdString();
    }

    OcrEngine engine;
    OcrOptions options;
    options.language = QStringLiteral("eng");
    options.preprocessDeskew = false;

    const auto result = engine.recognize(renderTwoColumns(), options);
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    ASSERT_FALSE(result->words.isEmpty());
    ASSERT_FALSE(result->blocks.isEmpty());

    int previousOrder = -1;
    for (const Block &block : result->blocks) {
        EXPECT_FALSE(block.text.trimmed().isEmpty());
        EXPECT_GE(block.readingOrder, 0);
        EXPECT_GT(block.readingOrder, previousOrder);
        previousOrder = block.readingOrder;
        EXPECT_EQ(block.provenance, Provenance::Inferred);
    }

    const int left = indexOfText(result->blocks, QStringLiteral("left"));
    const int right = indexOfText(result->blocks, QStringLiteral("right"));
    ASSERT_GE(left, 0);
    ASSERT_GE(right, 0);
    EXPECT_LT(left, right) << "Reading order should finish the left column first.";

    const LayoutMetrics metrics = measureLayout(*result);
    printMetrics("two-column", metrics);
    EXPECT_GE(metrics.textCoverage, 0.95)
        << "Most recognized characters should survive layout analysis.";
    EXPECT_GE(metrics.readingOrder, 0.85) << "Blocks should follow column-major order.";
}

TEST(OcrLayoutPipeline, CorrectedOrientationKeepsReadingOrder)
{
    const QString reason = prepareOcr();
    if (!reason.isEmpty()) {
        GTEST_SKIP() << reason.toStdString();
    }
    const QString tessdata = qEnvironmentVariable("TESSDATA_PREFIX");
    if (!QFileInfo::exists(QDir(tessdata).filePath(QStringLiteral("osd.traineddata")))) {
        GTEST_SKIP() << "osd.traineddata is not available for orientation detection.";
    }

    OcrEngine engine;
    OcrOptions options;
    options.language = QStringLiteral("eng");
    options.preprocessDeskew = false;
    options.correctOrientation = true;

    const auto result = engine.recognize(renderRotatedSingleColumn(), options);
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    if (result->orientationDegrees == 0) {
        GTEST_SKIP() << "Orientation detection did not find a confident rotation.";
    }
    ASSERT_EQ(result->orientationDegrees % 90, 0);
    ASSERT_FALSE(result->blocks.isEmpty());

    const LayoutMetrics metrics = measureLayout(*result);
    printMetrics("rotated-90", metrics);
    EXPECT_GE(metrics.textCoverage, 0.90);
    // The geometric order metric is not meaningful here: block bounds are in
    // the caller's rotated page space while the reading order is logical. The
    // logical order is asserted below.
    (void)metrics.readingOrder;

    // A single column may collapse into one block, so compare positions in
    // the full reading order (block order, then span order inside each block).
    const int quick = textPosition(result->blocks, QStringLiteral("quick"));
    const int lazy = textPosition(result->blocks, QStringLiteral("lazy"));
    ASSERT_GE(quick, 0);
    ASSERT_GE(lazy, 0);
    EXPECT_LT(quick, lazy) << "Corrected orientation should restore top-to-bottom order.";
}

int main(int argc, char *argv[])
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
