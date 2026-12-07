#include <gtest/gtest.h>

#include <QColor>
#include <QImage>

#include "processing/accessibility/ContrastAnalyzer.h"

namespace averunie {
namespace {

constexpr double kRatioTolerance = 0.01;

TEST(ContrastAnalyzerTest, BlackOnWhiteIsTwentyOneToOne)
{
    ContrastAnalyzer analyzer;

    const ContrastResult result = analyzer.evaluate(Qt::black, Qt::white, 12.0, false);

    EXPECT_NEAR(result.ratio, 21.0, kRatioTolerance);
    EXPECT_NEAR(result.requiredRatio, 4.5, kRatioTolerance);
    EXPECT_EQ(result.verdict, ContrastVerdict::Passed);
    EXPECT_TRUE(result.meetsEnhanced());
}

TEST(ContrastAnalyzerTest, WhiteOnWhiteIsOneToOne)
{
    ContrastAnalyzer analyzer;

    const ContrastResult result = analyzer.evaluate(Qt::white, Qt::white, 12.0, false);

    EXPECT_NEAR(result.ratio, 1.0, kRatioTolerance);
    EXPECT_EQ(result.verdict, ContrastVerdict::Failed);
    EXPECT_FALSE(result.meetsEnhanced());
}

TEST(ContrastAnalyzerTest, CobaltOnWhitePassesNormalText)
{
    ContrastAnalyzer analyzer;
    const QColor cobalt(0x1F, 0x4F, 0xD8);

    const ContrastResult result = analyzer.evaluate(cobalt, Qt::white, 12.0, false);

    EXPECT_GT(result.ratio, 4.5);
    EXPECT_LT(result.ratio, 7.0);
    EXPECT_EQ(result.verdict, ContrastVerdict::Passed);
    EXPECT_FALSE(result.meetsEnhanced());
}

TEST(ContrastAnalyzerTest, LargeTextUsesThreeToOneThreshold)
{
    ContrastAnalyzer analyzer;
    const QColor grey(0x88, 0x88, 0x88);

    const ContrastResult normal = analyzer.evaluate(grey, Qt::white, 12.0, false);
    EXPECT_NEAR(normal.requiredRatio, 4.5, kRatioTolerance);
    EXPECT_EQ(normal.verdict, ContrastVerdict::Failed);

    const ContrastResult large = analyzer.evaluate(grey, Qt::white, 18.0, false);
    EXPECT_NEAR(large.requiredRatio, 3.0, kRatioTolerance);
    EXPECT_TRUE(large.largeText);
    EXPECT_EQ(large.verdict, ContrastVerdict::Passed);
}

TEST(ContrastAnalyzerTest, BoldTextIsLargeAtFourteenPoints)
{
    ContrastAnalyzer analyzer;
    const QColor grey(0x88, 0x88, 0x88);

    EXPECT_TRUE(ContrastAnalyzer::isLargeText(14.0, true));
    EXPECT_FALSE(ContrastAnalyzer::isLargeText(14.0, false));
    EXPECT_FALSE(ContrastAnalyzer::isLargeText(17.9, false));
    EXPECT_TRUE(ContrastAnalyzer::isLargeText(18.0, false));

    EXPECT_EQ(analyzer.evaluate(grey, Qt::white, 14.0, true).verdict, ContrastVerdict::Passed);
    EXPECT_EQ(analyzer.evaluate(grey, Qt::white, 14.0, false).verdict, ContrastVerdict::Failed);
}

TEST(ContrastAnalyzerTest, SemiTransparentForegroundIsCompositedOverBackground)
{
    QColor semiTransparentBlack = Qt::black;
    semiTransparentBlack.setAlpha(128);

    const double opaque = ContrastAnalyzer::contrastRatio(Qt::black, Qt::white);
    const double composited = ContrastAnalyzer::contrastRatio(semiTransparentBlack, Qt::white);

    EXPECT_LT(composited, opaque);
    EXPECT_NEAR(composited, 4.0, 0.15);

    QColor semiTransparentWhite = Qt::white;
    semiTransparentWhite.setAlpha(128);
    EXPECT_NEAR(ContrastAnalyzer::contrastRatio(semiTransparentWhite, Qt::white), 1.0,
                kRatioTolerance);
}

TEST(ContrastAnalyzerTest, MultiColoredImageNeedsReview)
{
    ContrastAnalyzer analyzer;
    QImage image(64, 64, QImage::Format_ARGB32);
    const QColor quadrants[4] = {Qt::red, Qt::green, Qt::blue, Qt::yellow};
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const int index = (y < image.height() / 2 ? 0 : 2) + (x < image.width() / 2 ? 0 : 1);
            image.setPixelColor(x, y, quadrants[index]);
        }
    }

    const ContrastResult result = analyzer.analyzeImage(image);

    EXPECT_EQ(result.verdict, ContrastVerdict::NeedsReview);
}

TEST(ContrastAnalyzerTest, TwoToneImageIsMeasured)
{
    ContrastAnalyzer analyzer;
    QImage image(64, 64, QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            image.setPixelColor(x, y, x < image.width() / 2 ? Qt::black : Qt::white);
        }
    }

    const ContrastResult result = analyzer.analyzeImage(image);

    EXPECT_NEAR(result.ratio, 21.0, 0.5);
    EXPECT_EQ(result.verdict, ContrastVerdict::Passed);
}

} // namespace
} // namespace averunie
