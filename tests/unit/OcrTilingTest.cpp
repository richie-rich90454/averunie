#include <gtest/gtest.h>

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QStringList>

#include <cmath>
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

/// Points Tesseract at real language data. Returns why the test cannot be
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
    if (qEnvironmentVariable("TESSDATA_PREFIX") != tessdata) {
        qputenv("TESSDATA_PREFIX", tessdata.toLocal8Bit());
    }
    return {};
}

OcrOptions baseOptions()
{
    OcrOptions options;
    options.language = QStringLiteral("eng");
    options.preprocessDeskew = false;
    options.correctOrientation = false;
    // Keep the rendered page at full resolution so tiling is exercised.
    options.maxDimension = 0;
    return options;
}

/// A page wider and taller than the default tile threshold, with words in
/// several regions including one line that sits entirely inside the overlap of
/// two tile rows.
QImage renderLargePage()
{
    QImage page(4400, 2600, QImage::Format_RGB32);
    page.fill(Qt::white);
    QPainter painter(&page);
    QFont font = QGuiApplication::font();
    font.setPixelSize(30);
    painter.setFont(font);
    painter.setPen(Qt::black);

    painter.drawText(100, 150, QStringLiteral("alpha bravo"));
    painter.drawText(2500, 150, QStringLiteral("charlie delta"));
    painter.drawText(100, 1300, QStringLiteral("echo foxtrot"));
    painter.drawText(2300, 1400, QStringLiteral("golf hotel"));
    painter.drawText(3500, 2400, QStringLiteral("india juliet"));
    // Baseline near y=1950: the word box lies inside the 1900-2000 overlap of
    // the first and second tile rows, so both rows see it.
    painter.drawText(1500, 1955, QStringLiteral("kilo lima"));
    painter.end();
    return page;
}

QImage renderSmallPage()
{
    QImage page(800, 600, QImage::Format_RGB32);
    page.fill(Qt::white);
    QPainter painter(&page);
    QFont font = QGuiApplication::font();
    font.setPixelSize(30);
    painter.setFont(font);
    painter.setPen(Qt::black);
    painter.drawText(60, 120, QStringLiteral("small page of ordinary text"));
    painter.drawText(60, 200, QStringLiteral("recognized in a single pass"));
    painter.end();
    return page;
}

int countWord(const OcrPageResult &page, const QString &needle)
{
    int count = 0;
    for (const OcrWord &word : page.words) {
        if (word.text.compare(needle, Qt::CaseInsensitive) == 0) {
            ++count;
        }
    }
    return count;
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

int recognizedCharacters(const OcrPageResult &page)
{
    int count = 0;
    for (const OcrWord &word : page.words) {
        count += nonSpaceLength(word.text);
    }
    return count;
}

} // namespace

TEST(OcrTilingTest, LargePageKeepsEachWordOnce)
{
    const QString reason = prepareOcr();
    if (!reason.isEmpty()) {
        GTEST_SKIP() << reason.toStdString();
    }

    OcrEngine engine;
    OcrOptions options = baseOptions();
    options.tileThresholdDimension = 4000;
    options.tileOverlap = 100;

    const QImage page = renderLargePage();
    const auto tiled = engine.recognize(page, options);
    ASSERT_TRUE(tiled.has_value()) << tiled.error().toString().toStdString();
    ASSERT_FALSE(tiled->words.isEmpty());

    const QStringList expected = {
        QStringLiteral("alpha"),  QStringLiteral("bravo"), QStringLiteral("charlie"),
        QStringLiteral("delta"),  QStringLiteral("echo"),  QStringLiteral("foxtrot"),
        QStringLiteral("golf"),   QStringLiteral("hotel"), QStringLiteral("india"),
        QStringLiteral("juliet"), QStringLiteral("kilo"),  QStringLiteral("lima"),
    };
    for (const QString &word : expected) {
        EXPECT_EQ(countWord(*tiled, word), 1) << "word: " << word.toStdString();
    }

    // No two kept words share a center.
    for (int i = 0; i < tiled->words.size(); ++i) {
        for (int j = i + 1; j < tiled->words.size(); ++j) {
            const QPointF a = tiled->words[i].boundingBox.center();
            const QPointF b = tiled->words[j].boundingBox.center();
            const bool duplicate = std::abs(a.x() - b.x()) <= 0.001
                && std::abs(a.y() - b.y()) <= 0.001;
            EXPECT_FALSE(duplicate) << "duplicate center between words "
                                    << tiled->words[i].text.toStdString() << " and "
                                    << tiled->words[j].text.toStdString();
        }
    }

    // Text coverage comparable to the single-pass result.
    OcrOptions singleOptions = options;
    singleOptions.tileThresholdDimension = 0;
    const auto single = engine.recognize(page, singleOptions);
    ASSERT_TRUE(single.has_value()) << single.error().toString().toStdString();
    ASSERT_GT(recognizedCharacters(*single), 0);

    const double tiledCharacters = static_cast<double>(recognizedCharacters(*tiled));
    const double singleCharacters = static_cast<double>(recognizedCharacters(*single));
    std::cout << "[ocr-tiling] tiled=" << tiledCharacters << " single=" << singleCharacters
              << " ratio=" << (tiledCharacters / singleCharacters) << '\n';
    EXPECT_GE(tiledCharacters / singleCharacters, 0.8);
}

TEST(OcrTilingTest, TileCapReturnsResourceLimit)
{
    const QString reason = prepareOcr();
    if (!reason.isEmpty()) {
        GTEST_SKIP() << reason.toStdString();
    }

    OcrEngine engine;
    OcrOptions options = baseOptions();
    // 100 px tiles with 99 px overlap on an 800x600 page is far above the cap.
    options.tileThresholdDimension = 200;
    options.tileOverlap = 100;

    const auto result = engine.recognize(renderSmallPage(), options);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::ResourceLimit);
}

TEST(OcrTilingTest, SmallPageTakesSinglePassPath)
{
    const QString reason = prepareOcr();
    if (!reason.isEmpty()) {
        GTEST_SKIP() << reason.toStdString();
    }

    OcrEngine engine;
    OcrOptions options = baseOptions();
    options.tileThresholdDimension = 4000;

    const QImage page = renderSmallPage();
    const auto defaultPath = engine.recognize(page, options);
    ASSERT_TRUE(defaultPath.has_value()) << defaultPath.error().toString().toStdString();

    OcrOptions singleOptions = options;
    singleOptions.tileThresholdDimension = 0;
    const auto singlePath = engine.recognize(page, singleOptions);
    ASSERT_TRUE(singlePath.has_value()) << singlePath.error().toString().toStdString();

    // Both runs take the single-pass path, which keeps Tesseract's own text.
    EXPECT_EQ(defaultPath->text, singlePath->text);
    EXPECT_EQ(defaultPath->words.size(), singlePath->words.size());
}

int main(int argc, char *argv[])
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
