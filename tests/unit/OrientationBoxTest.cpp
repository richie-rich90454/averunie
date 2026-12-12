#include <gtest/gtest.h>

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPointF>
#include <QStringList>
#include <QVector>

#include <algorithm>

#include "processing/ocr/OcrEngine.h"

namespace averunie {
namespace {

constexpr int canvasSize = 800;
constexpr int fontSize = 30;
constexpr int inkThreshold = 200;
/// Conservative: an exact remap scores far higher, a wrong quarter turn or a
/// missing width/height swap drops below this.
constexpr double minimumIoU = 0.5;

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

struct PlacedWord
{
    QString text;
    QPointF baseline;
};

/// Two clusters placed asymmetrically: top-left and bottom-right. Distinct
/// words let the test match every recognized box back to its reference.
const QVector<PlacedWord> &pageWords()
{
    static const QVector<PlacedWord> words = {
        {QStringLiteral("ALPHA"), QPointF(70, 120)},
        {QStringLiteral("BRAVO"), QPointF(70, 170)},
        {QStringLiteral("DELTA"), QPointF(70, 220)},
        {QStringLiteral("GAMMA"), QPointF(430, 580)},
        {QStringLiteral("KILO"), QPointF(430, 630)},
        {QStringLiteral("OMEGA"), QPointF(430, 680)},
    };
    return words;
}

void applyPageRotation(QPainter &painter, int clockwiseDegrees)
{
    painter.translate(canvasSize / 2.0, canvasSize / 2.0);
    painter.rotate(clockwiseDegrees);
    painter.translate(-canvasSize / 2.0, -canvasSize / 2.0);
}

/// Draws the words upright, then rotates the whole page clockwise.
QImage renderPage(int clockwiseDegrees, const QVector<PlacedWord> &words)
{
    QImage page(canvasSize, canvasSize, QImage::Format_RGB32);
    page.fill(Qt::white);
    QPainter painter(&page);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::black);
    painter.setFont(QFont(testFontFamily(), fontSize));
    applyPageRotation(painter, clockwiseDegrees);
    for (const PlacedWord &word : words) {
        painter.drawText(word.baseline, word.text);
    }
    painter.end();
    return page;
}

QRectF inkBox(const QImage &image)
{
    int left = image.width();
    int top = image.height();
    int right = -1;
    int bottom = -1;
    for (int y = 0; y < image.height(); ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qGray(row[x]) < inkThreshold) {
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
    }
    if (right < left || bottom < top) {
        return {};
    }
    return QRectF(static_cast<double>(left), static_cast<double>(top),
                  static_cast<double>(right - left + 1), static_cast<double>(bottom - top + 1));
}

/// Where the word's ink actually lands on the original (rotated) page,
/// normalized to the page. Measured from the rendered pixels, so it is the
/// same ink the OCR engine sees.
QRectF referenceBox(const PlacedWord &word, int clockwiseDegrees)
{
    const QRectF pixels = inkBox(renderPage(clockwiseDegrees, {word}));
    return QRectF(pixels.x() / canvasSize, pixels.y() / canvasSize,
                  pixels.width() / canvasSize, pixels.height() / canvasSize);
}

double intersectionOverUnion(const QRectF &first, const QRectF &second)
{
    const QRectF intersection = first.intersected(second);
    const double intersectionArea = intersection.width() * intersection.height();
    const double unionArea = first.width() * first.height() + second.width() * second.height()
        - intersectionArea;
    return unionArea > 0.0 ? intersectionArea / unionArea : 0.0;
}

const OcrWord *findWord(const OcrPageResult &page, const QString &text)
{
    for (const OcrWord &word : page.words) {
        if (word.text.trimmed().compare(text, Qt::CaseInsensitive) == 0) {
            return &word;
        }
    }
    return nullptr;
}

bool tesseractDataAvailable()
{
    const QString dataPath = QString::fromLocal8Bit(qgetenv("TESSDATA_PREFIX"));
    if (dataPath.isEmpty()) {
        return false;
    }
    const QDir directory(dataPath);
    return QFileInfo(directory.filePath(QStringLiteral("eng.traineddata"))).exists()
        && QFileInfo(directory.filePath(QStringLiteral("osd.traineddata"))).exists();
}

} // namespace

TEST(OrientationBoxTest, WordBoxesMapBackToOriginalPage)
{
    if (testFontFamily().isEmpty()) {
        GTEST_SKIP() << "No font is available for rendering text.";
    }
    if (!tesseractDataAvailable()) {
        GTEST_SKIP() << "eng/osd traineddata are not available.";
    }

    OcrEngine engine;
    if (!engine.isAvailable()) {
        GTEST_SKIP() << engine.unavailableReason().toStdString();
    }

    OcrOptions options;
    options.correctOrientation = true;

    for (const int rendered : {0, 90, 180, 270}) {
        SCOPED_TRACE(rendered);
        const QImage page = renderPage(rendered, pageWords());
        const auto result = engine.recognize(page, options);
        ASSERT_TRUE(result) << result.error().toString().toStdString();
        EXPECT_EQ(result->orientationDegrees, (360 - rendered) % 360);

        for (const PlacedWord &expected : pageWords()) {
            SCOPED_TRACE(expected.text.toStdString());
            const OcrWord *recognized = findWord(*result, expected.text);
            ASSERT_NE(recognized, nullptr) << "The word was not recognized.";
            const QRectF reference = referenceBox(expected, rendered);
            const double iou = intersectionOverUnion(recognized->boundingBox, reference);
            EXPECT_GE(iou, minimumIoU)
                << "IoU " << iou << " for box (" << recognized->boundingBox.x() << ", "
                << recognized->boundingBox.y() << ", " << recognized->boundingBox.width()
                << ", " << recognized->boundingBox.height() << ") vs reference ("
                << reference.x() << ", " << reference.y() << ", " << reference.width()
                << ", " << reference.height() << ")";
        }
    }
}

TEST(OrientationBoxTest, UprightPageBoxesAreUnchanged)
{
    if (testFontFamily().isEmpty()) {
        GTEST_SKIP() << "No font is available for rendering text.";
    }
    if (!tesseractDataAvailable()) {
        GTEST_SKIP() << "eng/osd traineddata are not available.";
    }

    OcrEngine engine;
    if (!engine.isAvailable()) {
        GTEST_SKIP() << engine.unavailableReason().toStdString();
    }

    const QImage page = renderPage(0, pageWords());
    OcrOptions correctedOptions;
    correctedOptions.correctOrientation = true;
    OcrOptions plainOptions;
    plainOptions.correctOrientation = false;

    const auto corrected = engine.recognize(page, correctedOptions);
    const auto plain = engine.recognize(page, plainOptions);
    ASSERT_TRUE(corrected) << corrected.error().toString().toStdString();
    ASSERT_TRUE(plain) << plain.error().toString().toStdString();

    EXPECT_EQ(corrected->orientationDegrees, 0);
    ASSERT_EQ(corrected->words.size(), plain->words.size());
    for (int index = 0; index < corrected->words.size(); ++index) {
        const OcrWord &withOrientation = corrected->words.at(index);
        const OcrWord &withoutOrientation = plain->words.at(index);
        EXPECT_EQ(withOrientation.text, withoutOrientation.text);
        EXPECT_NEAR(withOrientation.boundingBox.x(), withoutOrientation.boundingBox.x(), 1e-9);
        EXPECT_NEAR(withOrientation.boundingBox.y(), withoutOrientation.boundingBox.y(), 1e-9);
        EXPECT_NEAR(withOrientation.boundingBox.width(), withoutOrientation.boundingBox.width(),
                    1e-9);
        EXPECT_NEAR(withOrientation.boundingBox.height(), withoutOrientation.boundingBox.height(),
                    1e-9);
    }
}

} // namespace averunie

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
