#include "LayoutAnalysis.h"

#include <QPair>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace averunie {
namespace {

constexpr double kEpsilon = 1e-9;

struct Word
{
    QString text;
    QRectF normalized;
    QRectF pixel;
    double confidence = 0.0;
    int index = 0;
};

struct Line
{
    QVector<Word> words;
    QRectF pixel;
    QRectF normalized;
    QString text;
    double confidence = 0.0;
    int firstIndex = 0;
    int column = 0;
};

enum class LineKind
{
    Body,
    Heading,
    List,
    Caption
};

struct LineClass
{
    LineKind kind = LineKind::Body;
    QString marker;
};

struct Draft
{
    BlockType type = BlockType::Paragraph;
    QVector<Line> lines;
    QRectF pixel;
    QRectF normalized;
    QString marker;
    double headingHeight = 0.0;
};

bool finiteRect(const QRectF &rect)
{
    return std::isfinite(rect.x()) && std::isfinite(rect.y()) && std::isfinite(rect.width())
        && std::isfinite(rect.height());
}

QSizeF usablePageSize(const QSizeF &size)
{
    if (!std::isfinite(size.width()) || !std::isfinite(size.height()) || size.width() <= 0.0
        || size.height() <= 0.0) {
        // A square keeps normalized distances meaningful without inventing an
        // aspect ratio the caller never supplied.
        return QSizeF(1000.0, 1000.0);
    }
    return size;
}

QRectF toPixel(const QRectF &normalized, const QSizeF &pageSize)
{
    return QRectF(normalized.x() * pageSize.width(), normalized.y() * pageSize.height(),
                  normalized.width() * pageSize.width(), normalized.height() * pageSize.height());
}

double verticalOverlap(const QRectF &a, const QRectF &b)
{
    const double top = std::max(a.top(), b.top());
    const double bottom = std::min(a.bottom(), b.bottom());
    return std::max(0.0, bottom - top);
}

double horizontalGap(const QRectF &a, const QRectF &b)
{
    if (a.right() < b.left()) {
        return b.left() - a.right();
    }
    if (b.right() < a.left()) {
        return a.left() - b.right();
    }
    return 0.0;
}

double median(QVector<double> values)
{
    if (values.isEmpty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const int count = values.size();
    if (count % 2 != 0) {
        return values[count / 2];
    }
    return (values[count / 2 - 1] + values[count / 2]) / 2.0;
}

int countNonEmptyWords(const OcrPageResult &page)
{
    int count = 0;
    for (const OcrWord &word : page.words) {
        if (!word.text.trimmed().isEmpty()) {
            ++count;
        }
    }
    return count;
}

QVector<Word> collectWords(const OcrPageResult &page, const QSizeF &pageSize)
{
    QVector<Word> words;
    words.reserve(page.words.size());
    for (int i = 0; i < page.words.size(); ++i) {
        const OcrWord &source = page.words[i];
        const QString text = source.text.trimmed();
        if (text.isEmpty()) {
            continue;
        }
        // Rotated or malformed boxes may have negative extents; normalized()
        // makes them upright and the page intersection drops anything that
        // still has no usable area.
        QRectF box = source.boundingBox.normalized();
        if (!finiteRect(box)) {
            continue;
        }
        box = box.intersected(QRectF(0.0, 0.0, 1.0, 1.0));
        if (box.width() <= kEpsilon || box.height() <= kEpsilon) {
            continue;
        }
        Word word;
        word.text = text;
        word.normalized = box;
        word.pixel = toPixel(box, pageSize);
        word.confidence = std::clamp(source.confidence, 0.0, 1.0);
        word.index = i;
        words.append(word);
    }
    return words;
}

QVector<Line> buildLines(QVector<Word> words, double minOverlap, double pageWidth)
{
    std::sort(words.begin(), words.end(), [](const Word &a, const Word &b) {
        if (a.pixel.top() != b.pixel.top()) {
            return a.pixel.top() < b.pixel.top();
        }
        if (a.pixel.left() != b.pixel.left()) {
            return a.pixel.left() < b.pixel.left();
        }
        return a.index < b.index;
    });

    QVector<Line> lines;
    for (const Word &word : words) {
        int best = -1;
        double bestScore = 0.0;
        for (int i = 0; i < lines.size(); ++i) {
            const Line &candidate = lines[i];
            const double overlap = verticalOverlap(word.pixel, candidate.pixel);
            const double shorter = std::min(word.pixel.height(), candidate.pixel.height());
            if (shorter <= kEpsilon) {
                continue;
            }
            const double ratio = overlap / shorter;
            const double centerDistance =
                std::abs(word.pixel.center().y() - candidate.pixel.center().y());
            const double tallest = std::max(word.pixel.height(), candidate.pixel.height());
            // The horizontal gap keeps words from different columns on the
            // same baseline apart.
            const double maxWordGap = std::max(2.5 * tallest, 0.05 * pageWidth);
            if (ratio >= minOverlap && centerDistance <= 0.6 * tallest
                && horizontalGap(word.pixel, candidate.pixel) <= maxWordGap
                && ratio > bestScore) {
                bestScore = ratio;
                best = i;
            }
        }

        if (best < 0) {
            Line line;
            line.pixel = word.pixel;
            line.normalized = word.normalized;
            line.firstIndex = word.index;
            line.words.append(word);
            lines.append(line);
        } else {
            Line &line = lines[best];
            line.words.append(word);
            line.pixel = line.pixel.united(word.pixel);
            line.normalized = line.normalized.united(word.normalized);
            line.firstIndex = std::min(line.firstIndex, word.index);
        }
    }

    for (Line &line : lines) {
        std::sort(line.words.begin(), line.words.end(), [](const Word &a, const Word &b) {
            if (a.pixel.left() != b.pixel.left()) {
                return a.pixel.left() < b.pixel.left();
            }
            return a.index < b.index;
        });
        QStringList parts;
        double confidenceSum = 0.0;
        for (const Word &word : line.words) {
            parts.append(word.text);
            confidenceSum += word.confidence;
        }
        line.text = parts.join(QLatin1Char(' '));
        line.confidence =
            line.words.isEmpty() ? 0.0 : confidenceSum / static_cast<double>(line.words.size());
    }
    return lines;
}

/// Vertical whitespace gaps that run between narrow lines. Wide lines (a
/// spanning heading, a table row) are ignored so they cannot close a real
/// column gutter.
QVector<double> detectColumnSeparators(const QVector<Line> &lines, double pageWidth,
                                       double gutterRatio)
{
    if (lines.isEmpty()) {
        return {};
    }
    double contentLeft = std::numeric_limits<double>::max();
    double contentRight = std::numeric_limits<double>::lowest();
    for (const Line &line : lines) {
        contentLeft = std::min(contentLeft, line.pixel.left());
        contentRight = std::max(contentRight, line.pixel.right());
    }
    const double contentWidth = contentRight - contentLeft;
    if (contentWidth <= kEpsilon) {
        return {};
    }

    QVector<QPair<double, double>> intervals;
    for (const Line &line : lines) {
        if (line.pixel.width() <= 0.7 * contentWidth) {
            intervals.append({line.pixel.left(), line.pixel.right()});
        }
    }
    if (intervals.size() < 2) {
        return {};
    }
    std::sort(intervals.begin(), intervals.end(),
              [](const QPair<double, double> &a, const QPair<double, double> &b) {
                  if (a.first != b.first) {
                      return a.first < b.first;
                  }
                  return a.second < b.second;
              });

    const double minGutter = std::max(gutterRatio * pageWidth, 1.0);
    QVector<double> separators;
    double mergedRight = intervals.first().second;
    for (int i = 1; i < intervals.size(); ++i) {
        const QPair<double, double> &interval = intervals[i];
        if (interval.first <= mergedRight) {
            mergedRight = std::max(mergedRight, interval.second);
            continue;
        }
        if (interval.first - mergedRight >= minGutter) {
            separators.append((mergedRight + interval.first) / 2.0);
        }
        mergedRight = interval.second;
    }
    return separators;
}

int columnForLine(const Line &line, const QVector<double> &separators)
{
    int column = 0;
    for (double separator : separators) {
        if (line.pixel.center().x() > separator) {
            ++column;
        }
    }
    return column;
}

LineClass classifyLine(const Line &line, double medianHeight, double columnWidth,
                       const LayoutAnalysis::Options &options)
{
    LineClass result;
    const QString text = line.text.trimmed();
    if (text.isEmpty()) {
        return result;
    }

    static const QRegularExpression bullet(QStringLiteral(
        "^\\s*(?:[\\x{2022}\\x{25E6}\\x{25AA}\\x{25AB}\\x{2023}\\x{2043}\\x{2219}"
        "\\x{00B7}\\x{25CB}\\x{25CF}\\x{25A0}\\x{25A1}\\x{25BA}\\x{25B6}"
        "\\x{2192}\\x{2013}\\x{2014}\\*\\-])\\s+"));
    static const QRegularExpression numbered(QStringLiteral(
        "^\\s*(?:\\d{1,3}|[A-Za-z]|[ivxlcdmIVXLCDM]{1,5})[.)]\\s+"));
    static const QRegularExpression caption(
        QStringLiteral("^\\s*(?:figure|fig\\.?|table|exhibit|chart|image|photo|listing)"
                       "\\s*[\\dIVXivx]"),
        QRegularExpression::CaseInsensitiveOption);

    QRegularExpressionMatch match = bullet.match(text);
    if (match.hasMatch()) {
        result.kind = LineKind::List;
        result.marker = text.left(match.capturedLength()).trimmed();
        return result;
    }
    match = numbered.match(text);
    if (match.hasMatch()) {
        result.kind = LineKind::List;
        result.marker = text.left(match.capturedLength()).trimmed();
        return result;
    }
    if (caption.match(text).hasMatch()) {
        result.kind = LineKind::Caption;
        return result;
    }

    const double height = line.pixel.height();
    const bool taller = medianHeight > kEpsilon && height >= options.headingHeight * medianHeight;
    const bool shortLine = columnWidth > kEpsilon && line.pixel.width() <= 0.75 * columnWidth;
    const bool cleanEnd = !text.endsWith(QLatin1Char('.')) && !text.endsWith(QLatin1Char(','))
        && !text.endsWith(QLatin1Char(';')) && !text.endsWith(QLatin1Char(':'));
    if (taller
        || (shortLine && medianHeight > kEpsilon && height >= 1.1 * medianHeight
            && line.words.size() <= 12 && cleanEnd)) {
        result.kind = LineKind::Heading;
    }
    return result;
}

Draft makeDraft(const Line &line, BlockType type, const QString &marker)
{
    Draft draft;
    draft.type = type;
    draft.lines.append(line);
    draft.pixel = line.pixel;
    draft.normalized = line.normalized;
    draft.marker = marker;
    if (type == BlockType::Heading) {
        draft.headingHeight = line.pixel.height();
    }
    return draft;
}

void appendLine(Draft &draft, const Line &line)
{
    draft.lines.append(line);
    draft.pixel = draft.pixel.united(line.pixel);
    draft.normalized = draft.normalized.united(line.normalized);
}

QVector<Draft> buildDrafts(const QVector<Line> &columnLines, double medianHeight,
                          double pageWidth, const LayoutAnalysis::Options &options)
{
    QVector<Draft> drafts;
    const double columnLeft = columnLines.isEmpty() ? 0.0 : columnLines.first().pixel.left();
    double columnRight = columnLeft;
    for (const Line &line : columnLines) {
        columnRight = std::max(columnRight, line.pixel.right());
    }
    const double columnWidth = columnRight - columnLeft;
    const double indentTolerance = std::max(1.5 * medianHeight, 0.02 * pageWidth);

    for (const Line &line : columnLines) {
        const LineClass lineClass = classifyLine(line, medianHeight, columnWidth, options);
        bool joined = false;
        if (!drafts.isEmpty()) {
            Draft &last = drafts.last();
            const Line &previous = last.lines.last();
            const double gap = line.pixel.top() - previous.pixel.bottom();
            const bool close = gap <= options.paragraphGap * medianHeight;
            const double leftDelta = line.pixel.left() - previous.pixel.left();
            if (lineClass.kind == LineKind::Body) {
                if (last.type == BlockType::Paragraph && close
                    && std::abs(leftDelta) <= indentTolerance) {
                    joined = true;
                } else if (last.type == BlockType::Caption && close
                           && std::abs(leftDelta) <= indentTolerance) {
                    joined = true;
                } else if (last.type == BlockType::List && close && leftDelta > 0.0) {
                    joined = true;
                }
            }
        }
        if (joined) {
            appendLine(drafts.last(), line);
            continue;
        }

        BlockType type = BlockType::Paragraph;
        switch (lineClass.kind) {
        case LineKind::Heading:
            type = BlockType::Heading;
            break;
        case LineKind::List:
            type = BlockType::List;
            break;
        case LineKind::Caption:
            type = BlockType::Caption;
            break;
        case LineKind::Body:
            type = BlockType::Paragraph;
            break;
        }
        drafts.append(makeDraft(line, type, lineClass.marker));
    }
    return drafts;
}

Block toBlock(const Draft &draft, int readingOrder)
{
    Block block;
    block.type = draft.type;
    block.readingOrder = readingOrder;
    block.provenance = Provenance::Inferred;
    block.bounds.normalized = draft.normalized;
    block.bounds.source = draft.pixel;
    block.bounds.valid = draft.normalized.width() > kEpsilon && draft.normalized.height() > kEpsilon;

    QStringList lineTexts;
    double confidenceSum = 0.0;
    int wordCount = 0;
    for (const Line &line : draft.lines) {
        lineTexts.append(line.text);
        for (const Word &word : line.words) {
            TextSpan span;
            span.text = word.text;
            span.bounds.normalized = word.normalized;
            span.bounds.source = word.pixel;
            span.bounds.valid = true;
            span.confidence = Confidence::fromValue(word.confidence);
            block.spans.append(span);
            confidenceSum += word.confidence;
            ++wordCount;
        }
    }
    block.text = lineTexts.join(QLatin1Char(' '));
    block.confidence = wordCount > 0
        ? Confidence::fromValue(confidenceSum / static_cast<double>(wordCount))
        : Confidence::certain();

    if (draft.type == BlockType::List) {
        ListItem item;
        item.level = block.listLevel;
        item.marker = draft.marker;
        item.spans = block.spans;
        block.listItems.append(item);
    }
    return block;
}

int headingLevelFor(double height, const QVector<double> &sortedHeights)
{
    int level = 1;
    for (double other : sortedHeights) {
        if (other > height * 1.15) {
            ++level;
        }
    }
    return std::clamp(level, 1, 6);
}

} // namespace

Result<QVector<Block>> LayoutAnalysis::analyze(const OcrPageResult &page,
                                              const QSizeF &pageImageSize,
                                              const Options &options)
{
    const int nonEmptyWords = countNonEmptyWords(page);
    if (nonEmptyWords > options.maxWords) {
        return fail(ErrorCode::ResourceLimit,
                    QStringLiteral("The OCR page has %1 words, which exceeds the %2 word limit.")
                        .arg(nonEmptyWords)
                        .arg(options.maxWords));
    }

    const QSizeF pageSize = usablePageSize(pageImageSize);
    QVector<Word> words = collectWords(page, pageSize);
    if (words.isEmpty()) {
        return QVector<Block>{};
    }

    QVector<Line> lines =
        buildLines(words, std::clamp(options.lineOverlap, 0.0, 1.0), pageSize.width());
    if (lines.isEmpty()) {
        return QVector<Block>{};
    }

    QVector<double> lineHeights;
    lineHeights.reserve(lines.size());
    for (const Line &line : lines) {
        lineHeights.append(line.pixel.height());
    }
    const double medianHeight = median(lineHeights);

    const QVector<double> separators =
        detectColumnSeparators(lines, pageSize.width(), options.columnGutter);
    const int columnCount = static_cast<int>(separators.size()) + 1;
    for (Line &line : lines) {
        line.column = columnForLine(line, separators);
    }

    QVector<Draft> ordered;
    for (int column = 0; column < columnCount; ++column) {
        QVector<Line> columnLines;
        for (const Line &line : lines) {
            if (line.column == column) {
                columnLines.append(line);
            }
        }
        if (columnLines.isEmpty()) {
            continue;
        }
        std::sort(columnLines.begin(), columnLines.end(), [](const Line &a, const Line &b) {
            if (a.pixel.top() != b.pixel.top()) {
                return a.pixel.top() < b.pixel.top();
            }
            if (a.pixel.left() != b.pixel.left()) {
                return a.pixel.left() < b.pixel.left();
            }
            return a.firstIndex < b.firstIndex;
        });
        ordered.append(buildDrafts(columnLines, medianHeight, pageSize.width(), options));
    }

    QVector<double> headingHeights;
    for (const Draft &draft : ordered) {
        if (draft.type == BlockType::Heading) {
            headingHeights.append(draft.headingHeight);
        }
    }
    std::sort(headingHeights.begin(), headingHeights.end(), std::greater<double>());

    QVector<Block> blocks;
    blocks.reserve(ordered.size());
    for (int i = 0; i < ordered.size(); ++i) {
        Block block = toBlock(ordered[i], i);
        if (block.type == BlockType::Heading) {
            block.headingLevel = headingLevelFor(ordered[i].headingHeight, headingHeights);
        }
        blocks.append(block);
    }
    return blocks;
}

Result<QVector<Block>> LayoutAnalysis::analyze(const OcrPageResult &page,
                                              const QSizeF &pageImageSize)
{
    return analyze(page, pageImageSize, Options{});
}

} // namespace averunie
