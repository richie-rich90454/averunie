#include <gtest/gtest.h>

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QStringList>

#include <algorithm>
#include <cstdint>

#include "processing/ocr/ImagePreprocessor.h"

#ifdef AVERUNIE_HAVE_TESSERACT
#include <tesseract/baseapi.h>
#endif

namespace averunie {
namespace {

constexpr int canvasSize = 800;
constexpr double minimumConfidence = 0.5;

QString testFontFamily()
{
    const QStringList families = QFontDatabase::families();
    for (const QString &preferred : {QStringLiteral("Arial"), QStringLiteral("Segoe UI"),
                                     QStringLiteral("DejaVu Sans"),
                                     QStringLiteral("Liberation Sans")}) {
        if (families.contains(preferred)) {
            return preferred;
        }
    }
    return families.isEmpty() ? QString{} : families.first();
}

/// Renders several left-aligned lines of varied length, then rotates the whole
/// page clockwise by the requested amount.
QImage renderTextPage(int clockwiseDegrees)
{
    const QString family = testFontFamily();
    QImage page(canvasSize, canvasSize, QImage::Format_RGB32);
    page.fill(Qt::white);

    QPainter painter(&page);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::black);
    painter.setFont(QFont(family, 26));

    painter.translate(canvasSize / 2.0, canvasSize / 2.0);
    painter.rotate(clockwiseDegrees);
    painter.translate(-canvasSize / 2.0, -canvasSize / 2.0);

    const QStringList lines = {
        QStringLiteral("The quick brown fox"),
        QStringLiteral("jumps over the lazy dog"),
        QStringLiteral("Averunie detects page"),
        QStringLiteral("orientation before OCR"),
        QStringLiteral("and keeps the original"),
    };
    for (int index = 0; index < lines.size(); ++index) {
        painter.drawText(110, 300 + index * 44, lines[index]);
    }
    painter.end();
    return page;
}

int expectedCorrection(int renderedDegrees)
{
    return (360 - renderedDegrees) % 360;
}

} // namespace

TEST(OrientationTest, KeepsUprightPageUpright)
{
    if (testFontFamily().isEmpty()) {
        GTEST_SKIP() << "No font is available for rendering text.";
    }
    const ImagePreprocessor::OrientationEstimate estimate =
        ImagePreprocessor::detectOrientation(renderTextPage(0));
    EXPECT_EQ(estimate.degrees, 0);
    EXPECT_GE(estimate.confidence, minimumConfidence);
}

TEST(OrientationTest, DetectsQuarterTurns)
{
    if (testFontFamily().isEmpty()) {
        GTEST_SKIP() << "No font is available for rendering text.";
    }
    for (const int rendered : {90, 180, 270}) {
        SCOPED_TRACE(rendered);
        const ImagePreprocessor::OrientationEstimate estimate =
            ImagePreprocessor::detectOrientation(renderTextPage(rendered));
        EXPECT_EQ(estimate.degrees, expectedCorrection(rendered));
        EXPECT_GE(estimate.confidence, minimumConfidence);
    }
}

TEST(OrientationTest, BlankAndLowInformationPagesStayUpright)
{
    QImage blank(canvasSize, canvasSize, QImage::Format_RGB32);
    blank.fill(Qt::white);
    const ImagePreprocessor::OrientationEstimate blankEstimate =
        ImagePreprocessor::detectOrientation(blank);
    EXPECT_EQ(blankEstimate.degrees, 0);
    EXPECT_DOUBLE_EQ(blankEstimate.confidence, 0.0);

    // Deterministic speckle: no text lines, so no orientation may be claimed.
    QImage noise(canvasSize, canvasSize, QImage::Format_RGB32);
    noise.fill(Qt::white);
    std::uint32_t state = 0x12345678u;
    for (int y = 0; y < noise.height(); ++y) {
        for (int x = 0; x < noise.width(); ++x) {
            state = state * 1664525u + 1013904223u;
            if ((state >> 24) < 40) {
                noise.setPixel(x, y, qRgb(0, 0, 0));
            }
        }
    }
    const ImagePreprocessor::OrientationEstimate noiseEstimate =
        ImagePreprocessor::detectOrientation(noise);
    EXPECT_EQ(noiseEstimate.degrees, 0);
    EXPECT_LT(noiseEstimate.confidence, minimumConfidence);
}

TEST(OrientationTest, RotateLeavesSourceUntouched)
{
    QImage source(2, 3, QImage::Format_Grayscale8);
    source.fill(200);
    source.setPixel(0, 0, qRgb(10, 10, 10));
    const QImage copy = source.copy();

    const QImage rotated = ImagePreprocessor::rotate(source, 90);

    EXPECT_EQ(rotated.size(), QSize(3, 2));
    EXPECT_EQ(source, copy);
    EXPECT_EQ(ImagePreprocessor::rotate(source, 0), source);
}

#ifdef AVERUNIE_HAVE_TESSERACT
TEST(OrientationTest, HeuristicAgreesWithOsdOnCleanRenders)
{
    if (testFontFamily().isEmpty()) {
        GTEST_SKIP() << "No font is available for rendering text.";
    }
    const QString dataPath = QString::fromLocal8Bit(qgetenv("TESSDATA_PREFIX"));
    if (dataPath.isEmpty()
        || !QFileInfo(QDir(dataPath).filePath(QStringLiteral("osd.traineddata"))).exists()) {
        GTEST_SKIP() << "osd.traineddata is not available.";
    }
    const QByteArray utf8Path = dataPath.toUtf8();

    for (const int rendered : {0, 90, 180, 270}) {
        SCOPED_TRACE(rendered);
        const QImage page = renderTextPage(rendered);
        const QImage gray = page.convertToFormat(QImage::Format_Grayscale8);

        tesseract::TessBaseAPI osd;
        ASSERT_EQ(osd.Init(utf8Path.constData(), "osd", tesseract::OEM_DEFAULT), 0);
        osd.SetPageSegMode(tesseract::PSM_OSD_ONLY);
        osd.SetImage(gray.constBits(), gray.width(), gray.height(), 1,
                     gray.bytesPerLine());
        int orientation = 0;
        float orientationConfidence = 0.0f;
        const char *scriptName = nullptr;
        float scriptConfidence = 0.0f;
        const bool detected = osd.DetectOrientationScript(
            &orientation, &orientationConfidence, &scriptName, &scriptConfidence);
        osd.End();
        if (!detected) {
            GTEST_SKIP() << "Tesseract OSD did not produce an orientation.";
        }

        const ImagePreprocessor::OrientationEstimate heuristic =
            ImagePreprocessor::detectOrientation(page);
        // OSD reports the text's clockwise rotation from upright; the
        // heuristic reports the clockwise rotation that corrects it.
        EXPECT_EQ(heuristic.degrees, (360 - orientation) % 360);
    }
}
#endif

} // namespace averunie

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
