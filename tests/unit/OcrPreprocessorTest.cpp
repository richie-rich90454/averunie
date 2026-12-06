#include <gtest/gtest.h>

#include <QImage>
#include <QPainter>
#include <QRectF>
#include <QTransform>

#include <cmath>

#include "processing/ocr/ImagePreprocessor.h"

namespace averunie {
namespace {

QImage rotateWithWhiteBackground(const QImage &source, double degrees)
{
    const QTransform rotation = QTransform().rotate(degrees);
    const QRectF bounds = rotation.mapRect(QRectF(source.rect()));

    QImage output(bounds.size().toSize(), QImage::Format_RGB32);
    output.fill(Qt::white);

    QPainter painter(&output);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    QTransform placement;
    placement.translate(-bounds.left(), -bounds.top());
    placement.rotate(degrees);
    painter.setTransform(placement);
    painter.drawImage(0, 0, source);
    return output;
}

QImage syntheticTextPage()
{
    QImage page(480, 320, QImage::Format_RGB32);
    page.fill(Qt::white);

    QPainter painter(&page);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::black);
    for (int row = 0; row < 8; ++row) {
        const int y = 28 + row * 34;
        int x = 32;
        for (int word = 0; word < 6; ++word) {
            const int width = 22 + ((row * 11 + word * 17) % 30);
            painter.drawRect(x, y, width, 13);
            x += width + 9;
        }
    }
    return page;
}

} // namespace

TEST(OcrPreprocessorTest, ConvertsColorToGrayscale)
{
    QImage image(3, 1, QImage::Format_RGB32);
    image.setPixel(0, 0, qRgb(255, 255, 255));
    image.setPixel(1, 0, qRgb(0, 0, 0));
    image.setPixel(2, 0, qRgb(128, 128, 128));

    const QImage gray = ImagePreprocessor::toGrayscale(image);

    ASSERT_EQ(gray.format(), QImage::Format_Grayscale8);
    ASSERT_EQ(gray.width(), 3);
    const uchar *row = gray.constScanLine(0);
    EXPECT_EQ(row[0], 255);
    EXPECT_EQ(row[1], 0);
    EXPECT_EQ(row[2], 128);
}

TEST(OcrPreprocessorTest, AppliesGlobalThreshold)
{
    QImage gray(2, 1, QImage::Format_Grayscale8);
    uchar *row = gray.scanLine(0);
    row[0] = 40;
    row[1] = 220;

    const QImage binary = ImagePreprocessor::globalThreshold(gray, 128);

    const uchar *out = binary.constScanLine(0);
    EXPECT_EQ(out[0], 0);
    EXPECT_EQ(out[1], 255);
}

TEST(OcrPreprocessorTest, NormalizesMaximumDimension)
{
    QImage large(4000, 2000, QImage::Format_Grayscale8);
    large.fill(255);

    const QImage normalized = ImagePreprocessor::normalizeResolution(large, 1000);

    EXPECT_EQ(normalized.width(), 1000);
    EXPECT_EQ(normalized.height(), 500);

    QImage small(200, 100, QImage::Format_Grayscale8);
    small.fill(255);
    const QImage unchanged = ImagePreprocessor::normalizeResolution(small, 1000);
    EXPECT_EQ(unchanged.size(), small.size());
}

TEST(OcrPreprocessorTest, EstimatesSkewAngleOfRotatedPage)
{
    const QImage page = syntheticTextPage();
    constexpr double appliedRotation = 7.0;
    const QImage rotated = rotateWithWhiteBackground(page, appliedRotation);

    const double estimated = ImagePreprocessor::estimateSkewAngle(rotated);

    // The estimate is the correction to apply, so it is the opposite of the
    // rotation that produced the image.
    EXPECT_NEAR(estimated, -appliedRotation, 1.5);
}

} // namespace averunie
