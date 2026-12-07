#include <gtest/gtest.h>

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <utility>

#include "processing/ocr/OcrEngine.h"

namespace averunie {
namespace {

// ---------------------------------------------------------------------------
// Reference samples
// ---------------------------------------------------------------------------

struct SampleSpec
{
    QString name;
    QStringList lines; ///< Table rows are "cell|cell|cell".
    bool table = false;
};

const QVector<SampleSpec> &sampleSpecs()
{
    static const QVector<SampleSpec> specs = {
        {QStringLiteral("paragraph"),
         {QStringLiteral("Reading a document carefully reveals details that"),
          QStringLiteral("are easy to overlook at first glance."),
          QStringLiteral("The quick brown fox jumps over the lazy dog.")},
         false},
        {QStringLiteral("numbers-and-punctuation"),
         {QStringLiteral("Invoice 1042: total $3,847.50 (due 2026-03-14)."),
          QStringLiteral("Temperature -12.5 C; accuracy 99.7%; reference A-19.")},
         false},
        {QStringLiteral("mixed-case"),
         {QStringLiteral("The PDF Reader opened NASA and IETF files."),
          QStringLiteral("McDonald v. ONeil was cited in section 4(b).")},
         false},
        {QStringLiteral("table-columns"),
         {QStringLiteral("Name|Qty|Price"), QStringLiteral("Widget|12|4.50"),
          QStringLiteral("Gadget|3|19.99"), QStringLiteral("Cable|48|2.25")},
         true},
    };
    return specs;
}

// ---------------------------------------------------------------------------
// Synthetic rendering
// ---------------------------------------------------------------------------

struct GroundTruthWord
{
    QString text;
    QRectF box; ///< Normalized to the rendered page (0..1).
};

struct RenderedPage
{
    QImage image;
    QString referenceText;
    QVector<GroundTruthWord> words;
};

QRectF normalizedBox(const QRectF &box, int width, int height)
{
    return QRectF(box.x() / width, box.y() / height, box.width() / width, box.height() / height);
}

/// Draws the sample with a system font at the requested point size and DPI.
///
/// The font is given an explicit pixel size (pt * dpi / 72) so the rendering is
/// deterministic across paint devices, while the image still carries the DPI
/// metadata that a scanner would produce.
RenderedPage renderSample(const SampleSpec &sample, int pointSize, int dpi)
{
    constexpr double margin = 32.0;
    constexpr double lineSpacing = 1.35;
    constexpr double columnGap = 28.0;

    QFont font = QGuiApplication::font();
    font.setPixelSize(std::max(1, qRound(pointSize * dpi / 72.0)));

    const QFontMetricsF metrics(font);

    QVector<QStringList> cells;
    cells.reserve(sample.lines.size());
    for (const QString &line : sample.lines) {
        cells.append(line.split(QLatin1Char('|'), Qt::SkipEmptyParts));
    }

    QVector<double> columnWidths;
    double contentWidth = 0.0;
    if (sample.table) {
        for (const QStringList &row : cells) {
            for (qsizetype column = 0; column < row.size(); ++column) {
                if (column >= columnWidths.size()) {
                    columnWidths.append(0.0);
                }
                columnWidths[column] =
                    std::max(columnWidths[column], metrics.horizontalAdvance(row[column]));
            }
        }
        for (qsizetype column = 0; column < columnWidths.size(); ++column) {
            contentWidth += columnWidths[column];
            if (column + 1 < columnWidths.size()) {
                contentWidth += columnGap;
            }
        }
    } else {
        for (const QString &line : sample.lines) {
            contentWidth = std::max(contentWidth, metrics.horizontalAdvance(line));
        }
    }

    const double lineHeight = metrics.height() * lineSpacing;
    const int width = qCeil(contentWidth + 2.0 * margin);
    const int height = qCeil(2.0 * margin + lineHeight * sample.lines.size());

    QImage image(width, height, QImage::Format_RGB32);
    const int dotsPerMeter = qRound(dpi / 0.0254);
    image.setDotsPerMeterX(dotsPerMeter);
    image.setDotsPerMeterY(dotsPerMeter);
    image.fill(Qt::white);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setFont(font);
    painter.setPen(QColor(20, 20, 20));

    const QFontMetricsF fm(painter.font());

    QVector<double> columnX;
    if (sample.table) {
        double x = margin;
        for (const double columnWidth : columnWidths) {
            columnX.append(x);
            x += columnWidth + columnGap;
        }
    }

    RenderedPage page;
    QStringList referenceLines;
    double baseline = margin + fm.ascent();

    for (qsizetype row = 0; row < sample.lines.size(); ++row) {
        const QStringList tokens = sample.table
            ? cells[row]
            : sample.lines[row].split(QLatin1Char(' '), Qt::SkipEmptyParts);
        QStringList referenceTokens;
        double x = margin;

        for (qsizetype token = 0; token < tokens.size(); ++token) {
            const QString &word = tokens[token];
            if (sample.table && token < columnX.size()) {
                x = columnX[token];
            }
            const double advance = fm.horizontalAdvance(word);
            painter.drawText(QPointF(x, baseline), word);
            page.words.append(
                {word, normalizedBox(QRectF(x, baseline - fm.ascent(), advance, fm.height()),
                                     width, height)});
            referenceTokens.append(word);
            x += advance + fm.horizontalAdvance(QLatin1Char(' '));
        }

        referenceLines.append(referenceTokens.join(QLatin1Char(' ')));
        baseline += lineHeight;
    }
    painter.end();

    page.image = image;
    page.referenceText = referenceLines.join(QLatin1Char('\n'));
    return page;
}

// ---------------------------------------------------------------------------
// Metrics
// ---------------------------------------------------------------------------

QString normalizeText(const QString &text)
{
    QString normalized = text;
    normalized.replace(QChar(0x00A0), QLatin1Char(' '));
    normalized.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    return normalized.trimmed();
}

/// Levenshtein distance over a sequence of tokens (characters or words).
template <typename T>
int editDistance(const QVector<T> &reference, const QVector<T> &hypothesis)
{
    QVector<int> previous(hypothesis.size() + 1);
    QVector<int> current(hypothesis.size() + 1);
    for (qsizetype column = 0; column <= hypothesis.size(); ++column) {
        previous[column] = static_cast<int>(column);
    }
    for (qsizetype row = 1; row <= reference.size(); ++row) {
        current[0] = static_cast<int>(row);
        for (qsizetype column = 1; column <= hypothesis.size(); ++column) {
            const int substitution = previous[column - 1]
                + (reference[row - 1] == hypothesis[column - 1] ? 0 : 1);
            current[column] = std::min({previous[column] + 1, current[column - 1] + 1,
                                        substitution});
        }
        std::swap(previous, current);
    }
    return previous[hypothesis.size()];
}

QVector<QChar> toCharacters(const QString &text)
{
    QVector<QChar> characters;
    characters.reserve(text.size());
    for (const QChar character : text) {
        characters.append(character);
    }
    return characters;
}

QVector<QString> toWords(const QString &text)
{
    QVector<QString> words;
    for (const QString &word : text.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        words.append(word);
    }
    return words;
}

double characterErrorRate(const QString &reference, const QString &hypothesis)
{
    const QVector<QChar> ref = toCharacters(normalizeText(reference));
    const QVector<QChar> hyp = toCharacters(normalizeText(hypothesis));
    if (ref.isEmpty()) {
        return hyp.isEmpty() ? 0.0 : 1.0;
    }
    return static_cast<double>(editDistance(ref, hyp)) / static_cast<double>(ref.size());
}

double wordErrorRate(const QString &reference, const QString &hypothesis)
{
    const QVector<QString> ref = toWords(normalizeText(reference));
    const QVector<QString> hyp = toWords(normalizeText(hypothesis));
    if (ref.isEmpty()) {
        return hyp.isEmpty() ? 0.0 : 1.0;
    }
    return static_cast<double>(editDistance(ref, hyp)) / static_cast<double>(ref.size());
}

double intersectionOverUnion(const QRectF &a, const QRectF &b)
{
    const QRectF intersection = a.intersected(b);
    if (intersection.isEmpty()) {
        return 0.0;
    }
    const double intersectionArea = intersection.width() * intersection.height();
    const double unionArea =
        a.width() * a.height() + b.width() * b.height() - intersectionArea;
    return unionArea > 0.0 ? intersectionArea / unionArea : 0.0;
}

/// Aligns reference and recognized words with a word-level edit-distance
/// traceback and measures IoU for pairs whose text matches (case-insensitive).
struct BoxAccuracy
{
    double meanIou = 0.0;
    int matchedWords = 0;
};

BoxAccuracy measureBoxes(const QVector<GroundTruthWord> &reference, const QVector<OcrWord> &words)
{
    const qsizetype rows = reference.size();
    const qsizetype columns = words.size();
    QVector<QVector<int>> cost(rows + 1, QVector<int>(columns + 1));
    for (qsizetype row = 0; row <= rows; ++row) {
        cost[row][0] = static_cast<int>(row);
    }
    for (qsizetype column = 0; column <= columns; ++column) {
        cost[0][column] = static_cast<int>(column);
    }
    for (qsizetype row = 1; row <= rows; ++row) {
        for (qsizetype column = 1; column <= columns; ++column) {
            const bool equal = reference[row - 1].text.compare(words[column - 1].text,
                                                              Qt::CaseInsensitive)
                == 0;
            cost[row][column] = std::min({cost[row - 1][column] + 1,
                                         cost[row][column - 1] + 1,
                                         cost[row - 1][column - 1] + (equal ? 0 : 1)});
        }
    }

    BoxAccuracy accuracy;
    double iouSum = 0.0;
    qsizetype row = rows;
    qsizetype column = columns;
    while (row > 0 && column > 0) {
        const bool equal =
            reference[row - 1].text.compare(words[column - 1].text, Qt::CaseInsensitive) == 0;
        const int diagonal = cost[row - 1][column - 1] + (equal ? 0 : 1);
        if (cost[row][column] == diagonal) {
            if (equal) {
                iouSum += intersectionOverUnion(reference[row - 1].box,
                                                words[column - 1].boundingBox);
                ++accuracy.matchedWords;
            }
            --row;
            --column;
        } else if (cost[row][column] == cost[row - 1][column] + 1) {
            --row;
        } else {
            --column;
        }
    }
    accuracy.meanIou = accuracy.matchedWords > 0
        ? iouSum / static_cast<double>(accuracy.matchedWords)
        : 0.0;
    return accuracy;
}

// ---------------------------------------------------------------------------
// Thresholds
// ---------------------------------------------------------------------------

/// Conservative limits per rendered point size. They are deliberately loose
/// enough for a clean render on any system font, but tight enough that a
/// regression in the OCR path shows up as a failure.
struct Thresholds
{
    double cer;
    double wer;
    double meanIou;
};

Thresholds thresholdsFor(int pointSize, int dpi)
{
    // Tesseract wants roughly 30 px of text height. 12 pt at 96 DPI is only
    // 16 px, so that combination gets a wider bound than the same size at a
    // scanner-like 150 DPI.
    const bool tiny = pointSize <= 12;
    const bool lowDpi = dpi < 120;
    if (tiny && lowDpi) {
        return {0.35, 0.45, 0.30};
    }
    if (tiny) {
        return {0.25, 0.35, 0.40};
    }
    if (pointSize <= 18) {
        return {0.15, 0.22, 0.50};
    }
    return {0.10, 0.15, 0.55};
}

QString describe(const SampleSpec &sample, int pointSize, int dpi)
{
    return QStringLiteral("%1 @ %2 pt / %3 DPI").arg(sample.name).arg(pointSize).arg(dpi);
}

int darkPixelCount(const QImage &image)
{
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qGray(row[x]) < 128) {
                ++count;
            }
        }
    }
    return count;
}

// ---------------------------------------------------------------------------
// Test
// ---------------------------------------------------------------------------

TEST(OcrAccuracyTest, SyntheticPassages)
{
    // The offscreen Qt platform on Windows ships a dummy font database: text
    // renders as boxes, so measuring OCR accuracy there would be meaningless.
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) {
        GTEST_SKIP() << "The offscreen platform does not render real glyphs; run with a "
                        "platform that has a font database.";
    }

    OcrEngine engine;
    if (!engine.isAvailable()) {
        GTEST_SKIP() << "No OCR engine is available: " << engine.unavailableReason().toStdString();
    }

    const QString tessdata = qEnvironmentVariable("TESSDATA_PREFIX");
    const QString traineddata = QDir(tessdata).filePath(QStringLiteral("eng.traineddata"));
    if (tessdata.isEmpty() || !QFileInfo::exists(traineddata)) {
        GTEST_SKIP() << "eng.traineddata was not found under TESSDATA_PREFIX ("
                     << tessdata.toStdString() << ").";
    }

    OcrOptions options;
    options.language = QStringLiteral("eng");
    options.mode = OcrMode::Balanced;
    options.engine = OcrEngineKind::Automatic;
    // Synthetic renders are already axis-aligned; skipping deskew keeps the
    // image geometry stable so bounding boxes can be compared with the ground
    // truth. Every other preprocessing step stays at its shipped default.
    options.preprocessDeskew = false;

    constexpr int dpiValues[] = {96, 150};
    constexpr int pointSizes[] = {12, 18, 24};

    for (const int dpi : dpiValues) {
        for (const int pointSize : pointSizes) {
            for (const SampleSpec &sample : sampleSpecs()) {
                const RenderedPage page = renderSample(sample, pointSize, dpi);
                const auto result = engine.recognize(page.image, options);

                ASSERT_TRUE(result.has_value())
                    << describe(sample, pointSize, dpi).toStdString() << ": "
                    << result.error().toString().toStdString();

                const OcrPageResult &ocr = *result;
                const int ink = darkPixelCount(page.image);
                ASSERT_GT(ink, 0) << "rendering produced no ink";
                const double cer = characterErrorRate(page.referenceText, ocr.text);
                const double wer = wordErrorRate(page.referenceText, ocr.text);
                const BoxAccuracy boxes = measureBoxes(page.words, ocr.words);
                const Thresholds limits = thresholdsFor(pointSize, dpi);

                std::cout << std::fixed << std::setprecision(4) << "[ocr-eval] "
                          << describe(sample, pointSize, dpi).toStdString()
                          << " CER=" << cer << " WER=" << wer << " IoU=" << boxes.meanIou
                          << " matched=" << boxes.matchedWords << " words=" << ocr.words.size()
                          << '\n';

                SCOPED_TRACE(describe(sample, pointSize, dpi).toStdString());
                EXPECT_LT(cer, limits.cer) << "character error rate";
                EXPECT_LT(wer, limits.wer) << "word error rate";
                EXPECT_GT(boxes.meanIou, limits.meanIou) << "mean bounding-box IoU";
            }
        }
    }
}

} // namespace
} // namespace averunie

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
