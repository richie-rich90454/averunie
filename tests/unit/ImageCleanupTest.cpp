#include <gtest/gtest.h>

#include <QImage>
#include <QPainter>
#include <QRect>

#include <cmath>

#include "processing/ocr/ImagePreprocessor.h"
#include "processing/ocr/OcrTypes.h"

namespace averunie {
namespace {

QImage whitePage(int width, int height)
{
    QImage page(width, height, QImage::Format_RGB32);
    page.fill(Qt::white);
    return page;
}

int darkPixels(const QImage &image, const QRect &area)
{
    const QImage gray = ImagePreprocessor::toGrayscale(image);
    int count = 0;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const uchar *row = gray.constScanLine(y);
        for (int x = area.left(); x <= area.right(); ++x) {
            if (row[x] < 128) {
                ++count;
            }
        }
    }
    return count;
}

int nonWhitePixels(const QImage &image)
{
    const QImage gray = ImagePreprocessor::toGrayscale(image);
    int count = 0;
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *row = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x) {
            if (row[x] != 255) {
                ++count;
            }
        }
    }
    return count;
}

} // namespace

TEST(ImageCleanupTest, CropsWideWhiteMarginToContentPlusMargin)
{
    QImage page = whitePage(400, 300);
    {
        QPainter painter(&page);
        painter.fillRect(QRect(100, 80, 200, 140), Qt::black);
    }

    const QImage cropped = ImagePreprocessor::cropToContent(page, 8, 0.25);

    EXPECT_LT(cropped.width(), page.width());
    EXPECT_LT(cropped.height(), page.height());
    EXPECT_GE(cropped.width(), 200);
    EXPECT_LE(cropped.width(), 200 + 2 * 8 + 2);
    EXPECT_GE(cropped.height(), 140);
    EXPECT_LE(cropped.height(), 140 + 2 * 8 + 2);
}

TEST(ImageCleanupTest, RespectsMaximumCropFractionPerSide)
{
    QImage page = whitePage(400, 300);
    {
        QPainter painter(&page);
        painter.fillRect(QRect(2, 2, 6, 6), Qt::black);
    }

    const QImage cropped = ImagePreprocessor::cropToContent(page, 8, 0.25);

    EXPECT_GE(cropped.width(), page.width() * 3 / 4);
    EXPECT_GE(cropped.height(), page.height() * 3 / 4);
}

TEST(ImageCleanupTest, FlattensGradientBackground)
{
    QImage page(320, 200, QImage::Format_RGB32);
    for (int x = 0; x < page.width(); ++x) {
        const int value = 170 + x * 80 / (page.width() - 1);
        for (int y = 0; y < page.height(); ++y) {
            page.setPixel(x, y, qRgb(value, value, value));
        }
    }
    {
        QPainter painter(&page);
        painter.fillRect(QRect(40, 60, 240, 20), Qt::black);
    }

    const QImage original = page.copy();
    const QImage flattened = ImagePreprocessor::flattenBackground(page);

    ASSERT_EQ(flattened.size(), page.size());
    EXPECT_EQ(page, original) << "background cleanup must not modify its input";

    const QImage gray = ImagePreprocessor::toGrayscale(flattened);
    const int left = gray.constScanLine(5)[5];
    const int right = gray.constScanLine(5)[315];
    EXPECT_GE(left, 240);
    EXPECT_GE(right, 240);
    EXPECT_LE(std::abs(left - right), 12) << "the gradient should be flattened";

    const uchar *textRow = gray.constScanLine(70);
    int dark = 0;
    for (int x = 40; x < 280; ++x) {
        if (textRow[x] < 100) {
            ++dark;
        }
    }
    EXPECT_GT(dark, 200);
}

TEST(ImageCleanupTest, RemovesSaltAndPepperButKeepsTextAndPunctuation)
{
    QImage page = whitePage(200, 120);
    {
        QPainter painter(&page);
        painter.fillRect(QRect(30, 40, 120, 12), Qt::black); // thin stroke
        painter.fillRect(QRect(30, 80, 3, 3), Qt::black);    // punctuation dot
    }
    for (int i = 0; i < 40; ++i) {
        const int x = 5 + (i * 13) % 190;
        const int y = (i % 2 == 0) ? 5 + (i * 7) % 25 : 95 + (i * 7) % 20;
        page.setPixel(x, y, qRgb(0, 0, 0));
    }

    const QImage cleaned = ImagePreprocessor::removeSpeckles(page, 4);

    EXPECT_EQ(darkPixels(cleaned, QRect(30, 40, 120, 12)), 120 * 12);
    EXPECT_EQ(darkPixels(cleaned, QRect(30, 80, 3, 3)), 9);
    EXPECT_EQ(darkPixels(cleaned, cleaned.rect()), 120 * 12 + 9);
}

TEST(ImageCleanupTest, LeavesBlankImagesUnchanged)
{
    const QImage blank = whitePage(160, 100);

    const QImage cropped = ImagePreprocessor::cropToContent(blank, 8, 0.25);
    EXPECT_EQ(cropped.size(), blank.size());

    const QImage cleaned = ImagePreprocessor::removeSpeckles(blank, 4);
    EXPECT_EQ(cleaned, ImagePreprocessor::toGrayscale(blank));

    const QImage flattened = ImagePreprocessor::flattenBackground(blank);
    EXPECT_EQ(nonWhitePixels(flattened), 0);
}

TEST(ImageCleanupTest, ExposesSensibleOptionDefaults)
{
    const OcrOptions options;
    EXPECT_FALSE(options.preprocessCrop);
    EXPECT_TRUE(options.preprocessBackgroundCleanup);
    EXPECT_FALSE(options.preprocessRemoveSpeckles);
    EXPECT_DOUBLE_EQ(options.preprocessCropMaxFraction, 0.25);
}

TEST(ImageCleanupTest, PreprocessAppliesCropOnlyWhenEnabled)
{
    QImage page = whitePage(400, 300);
    {
        QPainter painter(&page);
        painter.fillRect(QRect(100, 80, 200, 140), Qt::black);
    }

    OcrOptions options;
    options.preprocessCrop = true;
    options.preprocessThreshold = false;
    options.preprocessDeskew = false;
    options.preprocessContrast = false;
    options.preprocessBackgroundCleanup = false;
    options.preprocessGrayscale = false;

    const QImage cropped = ImagePreprocessor::preprocess(page, options);
    EXPECT_LT(cropped.width(), page.width());

    options.preprocessCrop = false;
    const QImage untouched = ImagePreprocessor::preprocess(page, options);
    EXPECT_EQ(untouched.size(), page.size());
}

} // namespace averunie
