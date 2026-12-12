#include <gtest/gtest.h>

#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>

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

int indexOfText(const QVector<Block> &blocks, const QString &needle)
{
    for (int index = 0; index < blocks.size(); ++index) {
        if (blocks.at(index).text.contains(needle, Qt::CaseInsensitive)) {
            return index;
        }
    }
    return -1;
}

} // namespace

TEST(OcrLayoutPipeline, RecognizedPagesCarryReadingOrderBlocks)
{
    ensureFont();
    if (QFontDatabase::families().isEmpty()) {
        GTEST_SKIP() << "No font is available for rendering text.";
    }
    OcrEngine engine;
    if (!engine.isAvailable()) {
        GTEST_SKIP() << engine.unavailableReason().toStdString();
    }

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
}

int main(int argc, char *argv[])
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
