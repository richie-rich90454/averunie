#include "ContrastAnalyzer.h"

#include <QHash>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace averunie {
namespace {

double linearize(double channel)
{
    return channel <= 0.03928 ? channel / 12.92
                              : std::pow((channel + 0.055) / 1.055, 2.4);
}

int mixChannel(int foreground, int background, double alpha)
{
    return qRound(static_cast<double>(foreground) * alpha
                  + static_cast<double>(background) * (1.0 - alpha));
}

QString formatRatio(double ratio)
{
    return QStringLiteral("%1:1").arg(QString::number(ratio, 'f', 2));
}

struct ColorBucket
{
    int count = 0;
    double red = 0.0;
    double green = 0.0;
    double blue = 0.0;
};

struct DominantColor
{
    QColor color;
    int count = 0;
};

ContrastResult reviewResult(const QColor &foreground, const QColor &background,
                            const QString &explanation)
{
    ContrastResult result;
    result.foreground = foreground;
    result.background = background;
    result.verdict = ContrastVerdict::NeedsReview;
    result.explanation = explanation;
    return result;
}

AccessibilityFinding makeContrastFinding(FindingStatus status, int pageIndex, ObjectId blockId,
                                         const QString &evidence, const QString &explanation,
                                         const QString &remediation, Confidence confidence)
{
    AccessibilityFinding finding;
    finding.ruleId = ContrastAnalyzer::ruleId();
    finding.title = QStringLiteral("Text contrast is sufficient");
    finding.description =
        QStringLiteral("Text stands out from its background for people with low vision.");
    finding.severity = FindingSeverity::Serious;
    finding.status = status;
    finding.pageIndex = pageIndex;
    finding.blockId = blockId;
    finding.evidence = evidence;
    finding.explanation = explanation;
    finding.remediation = remediation;
    finding.confidence = confidence;
    finding.reviewStatus = status == FindingStatus::Passed
                               || status == FindingStatus::NotApplicable
                           ? QStringLiteral("Automatic")
                           : QStringLiteral("Unreviewed");
    return finding;
}

} // namespace

double ContrastAnalyzer::relativeLuminance(const QColor &color)
{
    if (!color.isValid()) {
        return 0.0;
    }
    const QColor rgb = color.toRgb();
    const double red = linearize(rgb.redF());
    const double green = linearize(rgb.greenF());
    const double blue = linearize(rgb.blueF());
    return 0.2126 * red + 0.7152 * green + 0.0722 * blue;
}

QColor ContrastAnalyzer::composite(const QColor &foreground, const QColor &background)
{
    const QColor front = foreground.toRgb();
    const QColor back = background.toRgb();
    const double alpha = front.alphaF();
    return QColor(mixChannel(front.red(), back.red(), alpha),
                  mixChannel(front.green(), back.green(), alpha),
                  mixChannel(front.blue(), back.blue(), alpha));
}

double ContrastAnalyzer::contrastRatio(const QColor &foreground, const QColor &background)
{
    // An unresolved background is assumed to sit on white paper.
    const QColor back = background.alpha() == 255 ? background.toRgb()
                                                  : composite(background, QColor(Qt::white));
    const QColor front = foreground.alpha() == 255 ? foreground.toRgb()
                                                    : composite(foreground, back);

    const double first = relativeLuminance(front);
    const double second = relativeLuminance(back);
    const double lighter = std::max(first, second);
    const double darker = std::min(first, second);
    return (lighter + 0.05) / (darker + 0.05);
}

bool ContrastAnalyzer::isLargeText(double fontSizePoints, bool bold)
{
    if (fontSizePoints <= 0.0) {
        return false;
    }
    return fontSizePoints >= 18.0 || (bold && fontSizePoints >= 14.0);
}

double ContrastAnalyzer::requiredRatio(double fontSizePoints, bool bold)
{
    return isLargeText(fontSizePoints, bold) ? 3.0 : 4.5;
}

ContrastResult ContrastAnalyzer::evaluate(const QColor &foreground, const QColor &background,
                                          double fontSizePoints, bool bold) const
{
    ContrastResult result;
    result.foreground = foreground;
    result.background = background;
    result.largeText = isLargeText(fontSizePoints, bold);
    result.requiredRatio = requiredRatio(fontSizePoints, bold);
    result.ratio = contrastRatio(foreground, background);

    const QString level = result.largeText ? QStringLiteral("large text") : QStringLiteral("normal text");
    if (result.ratio + 0.001 >= result.requiredRatio) {
        result.verdict = ContrastVerdict::Passed;
        result.explanation =
            QStringLiteral("The contrast ratio of %1 meets the %2 required for %3.")
                .arg(formatRatio(result.ratio), formatRatio(result.requiredRatio), level);
        if (result.meetsEnhanced()) {
            result.explanation += QStringLiteral(" It also meets the enhanced %1 (AAA) level.")
                                      .arg(formatRatio(result.enhancedRatio));
        }
    } else {
        result.verdict = ContrastVerdict::Failed;
        result.explanation =
            QStringLiteral("The contrast ratio of %1 is below the %2 required for %3.")
                .arg(formatRatio(result.ratio), formatRatio(result.requiredRatio), level);
    }
    return result;
}

ContrastResult ContrastAnalyzer::analyzeImage(const QImage &image) const
{
    if (image.isNull()) {
        return reviewResult(Qt::black, Qt::white,
                            QStringLiteral("The image is empty, so contrast cannot be measured."));
    }

    const QImage source = image.convertToFormat(QImage::Format_ARGB32);
    const qint64 pixelCount = static_cast<qint64>(source.width()) * source.height();
    const int step = pixelCount > 250000
        ? std::max(1, static_cast<int>(std::sqrt(static_cast<double>(pixelCount) / 250000.0)))
        : 1;

    QHash<quint32, ColorBucket> buckets;
    qint64 visible = 0;
    for (int y = 0; y < source.height(); y += step) {
        for (int x = 0; x < source.width(); x += step) {
            const QRgb pixel = source.pixel(x, y);
            if (qAlpha(pixel) < 16) {
                continue;
            }
            int red = qRed(pixel);
            int green = qGreen(pixel);
            int blue = qBlue(pixel);
            if (qAlpha(pixel) < 255) {
                const double alpha = qAlpha(pixel) / 255.0;
                red = mixChannel(red, 255, alpha);
                green = mixChannel(green, 255, alpha);
                blue = mixChannel(blue, 255, alpha);
            }
            const quint32 key = (static_cast<quint32>(red >> 3) << 10)
                                | (static_cast<quint32>(green >> 3) << 5)
                                | static_cast<quint32>(blue >> 3);
            ColorBucket &bucket = buckets[key];
            ++bucket.count;
            bucket.red += red;
            bucket.green += green;
            bucket.blue += blue;
            ++visible;
        }
    }

    if (visible == 0) {
        return reviewResult(Qt::black, Qt::white,
                            QStringLiteral("The image has no visible pixels to measure."));
    }

    std::vector<DominantColor> dominant;
    dominant.reserve(static_cast<std::size_t>(buckets.size()));
    for (auto it = buckets.cbegin(); it != buckets.cend(); ++it) {
        const ColorBucket &bucket = it.value();
        if (bucket.count < visible * 0.01) {
            continue;
        }
        const double count = std::max(1, bucket.count);
        dominant.push_back({QColor(qRound(bucket.red / count),
                                   qRound(bucket.green / count),
                                   qRound(bucket.blue / count)),
                            bucket.count});
    }
    std::sort(dominant.begin(), dominant.end(),
              [](const DominantColor &left, const DominantColor &right) {
                  return left.count > right.count;
              });

    if (dominant.size() > 2) {
        return reviewResult(Qt::black, Qt::white,
                            QStringLiteral("The image has more than two dominant colors, so text "
                                           "and background cannot be separated reliably."));
    }
    if (dominant.size() < 2) {
        return reviewResult(Qt::black, Qt::white,
                            QStringLiteral("The image has too few dominant colors to identify "
                                           "both text and a background."));
    }

    const double coverage =
        static_cast<double>(dominant[0].count + dominant[1].count) / static_cast<double>(visible);
    if (coverage < 0.8) {
        return reviewResult(Qt::black, Qt::white,
                            QStringLiteral("The image colors are spread across many values, so "
                                           "text and background cannot be separated reliably."));
    }

    QColor first = dominant[0].color;
    QColor second = dominant[1].color;
    QColor background = relativeLuminance(first) >= relativeLuminance(second) ? first : second;
    QColor foreground = background == first ? second : first;

    if (contrastRatio(foreground, background) < 1.5) {
        return reviewResult(foreground, background,
                            QStringLiteral("The dominant colors are too close to be a reliable "
                                           "text and background pair."));
    }

    // The text size of an image is unknown, so the normal-text threshold
    // applies unless the measured ratio is clearly unambiguous.
    ContrastResult result = evaluate(foreground, background, 0.0, false);
    if (result.ratio >= 3.0 && result.ratio < result.requiredRatio) {
        result.verdict = ContrastVerdict::NeedsReview;
        result.explanation +=
            QStringLiteral(" The text size is unknown, so a person must decide whether the "
                           "text is large enough for the 3:1 level.");
    }
    return result;
}

QVector<AccessibilityFinding> ContrastAnalyzer::analyzeDocument(const Document &document) const
{
    QVector<AccessibilityFinding> findings;
    bool sawColoredText = false;
    bool sawProblem = false;

    for (int pageIndex = 0; pageIndex < document.pages.size(); ++pageIndex) {
        for (const Block &block : document.pages[pageIndex].blocks) {
            const TextSpan *worstSpan = nullptr;
            double worstRatio = std::numeric_limits<double>::max();
            for (const TextSpan &span : block.spans) {
                if (!span.color.isValid()) {
                    continue;
                }
                const double ratio = contrastRatio(span.color, QColor(Qt::white));
                if (worstSpan == nullptr || ratio < worstRatio) {
                    worstSpan = &span;
                    worstRatio = ratio;
                }
            }
            if (worstSpan == nullptr) {
                continue;
            }
            sawColoredText = true;

            const QColor foreground = worstSpan->color;
            const bool translucent = foreground.alpha() < 255;
            const double luminance = relativeLuminance(foreground);
            const QString evidence =
                QStringLiteral("Text color %1 on an assumed white background at %2 pt%3 gives %4.")
                    .arg(foreground.name(QColor::HexRgb),
                         QString::number(worstSpan->fontSize, 'f', 1),
                         worstSpan->bold ? QStringLiteral(" bold") : QString(),
                         formatRatio(worstRatio));

            FindingStatus status = FindingStatus::NeedsReview;
            Confidence confidence = Confidence::fromValue(0.5);
            QString explanation;
            if (translucent) {
                explanation = QStringLiteral(
                    "The text color is semi-transparent, so its contrast depends on the "
                    "background that shows through.");
                confidence = Confidence::fromValue(0.4);
            } else if (worstRatio + 0.001 >= 4.5) {
                status = FindingStatus::Passed;
                explanation = QStringLiteral(
                    "The text meets the 4.5:1 contrast required for normal text against white.");
                confidence = Confidence::fromValue(0.7);
            } else if (worstRatio + 0.001 >= 3.0) {
                explanation = QStringLiteral(
                    "The text meets only the 3:1 level for large text. Confirm the text size.");
                confidence = Confidence::fromValue(0.5);
            } else if (luminance >= 0.5) {
                explanation = QStringLiteral(
                    "The light text has low contrast against white. The real page background "
                    "may be dark, so this needs review.");
                confidence = Confidence::fromValue(0.4);
            } else {
                status = FindingStatus::Failed;
                explanation = QStringLiteral(
                    "The text has less than the 3:1 minimum contrast against a white "
                    "background.");
                confidence = Confidence::fromValue(0.6);
            }

            if (status == FindingStatus::Passed) {
                continue;
            }
            sawProblem = true;
            findings.append(makeContrastFinding(
                status, pageIndex, block.id, evidence, explanation,
                QStringLiteral("Increase the contrast between the text color and the background."),
                confidence));
        }
    }

    if (!sawColoredText) {
        findings.append(makeContrastFinding(
            FindingStatus::NotApplicable, -1, 0,
            QStringLiteral("No text spans declare a color."),
            QStringLiteral("There are no colored text spans to measure."),
            QString(), Confidence::certain()));
    } else if (!sawProblem) {
        findings.append(makeContrastFinding(
            FindingStatus::Passed, -1, 0,
            QStringLiteral("Every colored text span meets 4.5:1 against white."),
            QStringLiteral("No text span falls below the normal-text contrast minimum."),
            QString(), Confidence::fromValue(0.7)));
    }
    return findings;
}

QString ContrastAnalyzer::ruleId()
{
    return QStringLiteral("contrast.text");
}

} // namespace averunie
