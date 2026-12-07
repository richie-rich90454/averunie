#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <QVector>

#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"

namespace averunie {

/// The outcome of a WCAG 2.2 contrast check.
enum class ContrastVerdict
{
    Passed,
    Failed,
    /// The colors cannot be separated reliably, so a person must decide.
    NeedsReview
};

[[nodiscard]] inline QString contrastVerdictName(ContrastVerdict verdict)
{
    switch (verdict) {
    case ContrastVerdict::Passed:
        return QStringLiteral("Passed");
    case ContrastVerdict::Failed:
        return QStringLiteral("Failed");
    case ContrastVerdict::NeedsReview:
        return QStringLiteral("Needs review");
    }
    return {};
}

/// The measured contrast of one foreground/background pair.
///
/// `ratio` is the WCAG contrast ratio, `requiredRatio` is the minimum for the
/// text size (3:1 for large text, 4.5:1 otherwise), and `enhancedRatio` is the
/// AAA target of 7:1, which is reported but never required.
struct ContrastResult
{
    double ratio = 1.0;
    double requiredRatio = 4.5;
    double enhancedRatio = 7.0;
    ContrastVerdict verdict = ContrastVerdict::NeedsReview;
    bool largeText = false;
    QColor foreground;
    QColor background;
    QString explanation;

    [[nodiscard]] bool passed() const { return verdict == ContrastVerdict::Passed; }
    [[nodiscard]] bool meetsEnhanced() const { return ratio >= enhancedRatio; }
};

/// WCAG 2.2 contrast analysis.
///
/// The analyzer is widget-free and deterministic. It computes what can be
/// computed from known colors and asks for human review when the input is
/// ambiguous, such as a multi-colored image or a page background that the
/// document model does not describe.
class ContrastAnalyzer
{
public:
    ContrastAnalyzer() = default;

    /// WCAG relative luminance of an sRGB color. Alpha is ignored.
    [[nodiscard]] static double relativeLuminance(const QColor &color);

    /// Source-over compositing of `foreground` onto `background`, used so that
    /// semi-transparent text is measured the way the eye sees it.
    [[nodiscard]] static QColor composite(const QColor &foreground, const QColor &background);

    /// WCAG contrast ratio between two colors, compositing any transparency.
    [[nodiscard]] static double contrastRatio(const QColor &foreground, const QColor &background);

    /// Large text is at least 18 pt, or at least 14 pt when bold (WCAG 2.2).
    [[nodiscard]] static bool isLargeText(double fontSizePoints, bool bold);

    /// 3:1 for large text, 4.5:1 otherwise. Unknown sizes are treated as normal.
    [[nodiscard]] static double requiredRatio(double fontSizePoints, bool bold);

    [[nodiscard]] ContrastResult evaluate(const QColor &foreground, const QColor &background,
                                          double fontSizePoints, bool bold) const;

    /// Estimates the dominant text and background colors of an image.
    ///
    /// The two most common quantized colors are used as the foreground and
    /// background candidates. The result needs review when the image has more
    /// than two dominant colors, when those colors do not cover most of the
    /// image, or when they are not clearly separated.
    [[nodiscard]] ContrastResult analyzeImage(const QImage &image) const;

    /// Produces `contrast.text` findings for the colored text spans in a
    /// document. Text is compared against an assumed white page background,
    /// because the document model does not carry a background color; spans
    /// that would fail against white are reported for review rather than
    /// failed outright when the real background could differ.
    [[nodiscard]] QVector<AccessibilityFinding> analyzeDocument(const Document &document) const;

    [[nodiscard]] static QString ruleId();
};

} // namespace averunie
