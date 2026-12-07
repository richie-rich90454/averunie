#include "OcrCorrection.h"

#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

namespace averunie {

OcrCorrection::OcrCorrection(const OcrPageResult &original)
{
    setOriginal(original);
}

void OcrCorrection::setOriginal(const OcrPageResult &original)
{
    m_original = original;
    m_changeLog.clear();
    rebuildFromOriginal();
}

void OcrCorrection::reset()
{
    m_changeLog.clear();
    rebuildFromOriginal();
}

void OcrCorrection::rebuildFromOriginal()
{
    m_words.clear();
    for (int i = 0; i < m_original.words.size(); ++i) {
        const OcrWord &source = m_original.words[i];
        const QString text = source.text.trimmed();
        if (text.isEmpty()) {
            continue;
        }
        OcrCorrectedWord word;
        word.text = text;
        word.boundingBox = source.boundingBox;
        word.confidence = source.confidence;
        word.originalIndex = i;
        m_words.append(word);
    }

    // Some engines report only the page text. Keep it editable rather than
    // pretending the page was empty, but the words have no boxes.
    if (m_words.isEmpty() && !m_original.text.trimmed().isEmpty()) {
        const QStringList tokens =
            m_original.text.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (const QString &token : tokens) {
            OcrCorrectedWord word;
            word.text = token;
            word.confidence = m_original.meanConfidence;
            word.originalIndex = -1;
            m_words.append(word);
        }
    }
}

QString OcrCorrection::text() const
{
    if (m_changeLog.isEmpty() && !m_original.text.isEmpty()) {
        return m_original.text;
    }

    QString out;
    QRectF line;
    for (const OcrCorrectedWord &word : m_words) {
        if (word.text.isEmpty()) {
            continue;
        }
        if (out.isEmpty()) {
            out = word.text;
            line = word.boundingBox;
            continue;
        }
        const bool sameLine = line.isNull() || word.boundingBox.isNull()
            || (word.boundingBox.center().y() >= line.top()
                && word.boundingBox.center().y() <= line.bottom());
        if (sameLine) {
            out += QLatin1Char(' ');
            out += word.text;
            if (!word.boundingBox.isNull()) {
                line = line.isNull() ? word.boundingBox : line.united(word.boundingBox);
            }
        } else {
            out += QLatin1Char('\n');
            out += word.text;
            line = word.boundingBox;
        }
    }
    return out;
}

bool OcrCorrection::replaceWord(int index, const QString &text)
{
    if (index < 0 || index >= m_words.size()) {
        return false;
    }
    const QString replacement = text.trimmed();
    if (replacement.isEmpty() || m_words[index].text == replacement) {
        return false;
    }

    const QString before = m_words[index].text;
    m_words[index].text = replacement;
    m_words[index].edited = true;
    m_words[index].reviewed = false;
    logChange(OcrChangeKind::Replaced, index, before, replacement,
              m_words[index].confidence);
    return true;
}

bool OcrCorrection::splitWord(int index, int offset)
{
    if (index < 0 || index >= m_words.size()) {
        return false;
    }
    const QString text = m_words[index].text;
    if (offset <= 0 || offset >= text.size()) {
        return false;
    }
    QString left = text.left(offset).trimmed();
    QString right = text.mid(offset).trimmed();
    if (left.isEmpty() || right.isEmpty()) {
        return false;
    }

    const double confidence = m_words[index].confidence;
    OcrCorrectedWord second = m_words[index];
    second.text = right;
    second.reviewed = false;
    second.edited = true;
    second.originalIndex = -1;

    const double ratio = static_cast<double>(offset) / static_cast<double>(text.size());
    if (!m_words[index].boundingBox.isNull()) {
        const QRectF box = m_words[index].boundingBox;
        m_words[index].boundingBox = QRectF(box.x(), box.y(), box.width() * ratio, box.height());
        second.boundingBox = QRectF(box.x() + box.width() * ratio, box.y(),
                                   box.width() * (1.0 - ratio), box.height());
    }

    m_words[index].text = left;
    m_words[index].reviewed = false;
    m_words[index].edited = true;
    m_words.insert(index + 1, second);

    logChange(OcrChangeKind::Split, index, text,
              left + QStringLiteral(" | ") + right, confidence);
    return true;
}

bool OcrCorrection::mergeWithNext(int index)
{
    if (index < 0 || index + 1 >= m_words.size()) {
        return false;
    }
    OcrCorrectedWord &first = m_words[index];
    const OcrCorrectedWord second = m_words[index + 1];
    if (first.text.isEmpty() || second.text.isEmpty()) {
        return false;
    }

    const QString before = first.text + QStringLiteral(" + ") + second.text;
    const QString separator =
        first.text.endsWith(QLatin1Char('-')) ? QString() : QStringLiteral(" ");
    const QString joined = first.text + separator + second.text;

    const int firstLength = static_cast<int>(first.text.size());
    const int secondLength = static_cast<int>(second.text.size());
    const double confidence = (firstLength + secondLength) > 0
        ? (first.confidence * firstLength + second.confidence * secondLength)
            / (firstLength + secondLength)
        : 0.0;

    if (!second.boundingBox.isNull()) {
        first.boundingBox = first.boundingBox.isNull()
            ? second.boundingBox
            : first.boundingBox.united(second.boundingBox);
    }
    first.text = joined;
    first.confidence = confidence;
    first.edited = true;
    first.reviewed = false;
    if (first.originalIndex != second.originalIndex) {
        first.originalIndex = -1;
    }

    m_words.remove(index + 1);
    logChange(OcrChangeKind::Merged, index, before, joined, confidence);
    return true;
}

bool OcrCorrection::deleteWord(int index)
{
    if (index < 0 || index >= m_words.size()) {
        return false;
    }
    const QString before = m_words[index].text;
    const double confidence = m_words[index].confidence;
    m_words.remove(index);
    logChange(OcrChangeKind::Deleted, index, before, {}, confidence);
    return true;
}

bool OcrCorrection::setReviewed(int index, bool reviewed)
{
    if (index < 0 || index >= m_words.size() || m_words[index].reviewed == reviewed) {
        return false;
    }
    m_words[index].reviewed = reviewed;
    logChange(reviewed ? OcrChangeKind::Reviewed : OcrChangeKind::Unreviewed, index,
              m_words[index].text, m_words[index].text, m_words[index].confidence);
    return true;
}

void OcrCorrection::markAllReviewed()
{
    int changed = 0;
    for (OcrCorrectedWord &word : m_words) {
        if (!word.reviewed) {
            word.reviewed = true;
            ++changed;
        }
    }
    if (changed > 0) {
        logChange(OcrChangeKind::Reviewed, -1, {}, {}, 0.0, {}, changed);
    }
}

void OcrCorrection::setText(const QString &text)
{
    const QStringList tokens =
        text.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);

    const int common = static_cast<int>(std::min(tokens.size(), m_words.size()));
    for (int i = 0; i < common; ++i) {
        if (m_words[i].text == tokens[i]) {
            continue;
        }
        const QString before = m_words[i].text;
        m_words[i].text = tokens[i];
        m_words[i].edited = true;
        m_words[i].reviewed = false;
        logChange(OcrChangeKind::Replaced, i, before, tokens[i], m_words[i].confidence);
    }

    while (m_words.size() > tokens.size()) {
        const int index = static_cast<int>(m_words.size()) - 1;
        logChange(OcrChangeKind::Deleted, index, m_words[index].text, {},
                  m_words[index].confidence);
        m_words.removeLast();
    }

    const int start = static_cast<int>(m_words.size());
    for (int i = start; i < tokens.size(); ++i) {
        OcrCorrectedWord word;
        word.text = tokens[i];
        word.edited = true;
        word.originalIndex = -1;
        m_words.append(word);
        logChange(OcrChangeKind::Inserted, i, {}, tokens[i]);
    }
}

Result<int> OcrCorrection::reprocessRegion(const QRectF &region,
                                           const RegionRecognizer &recognizer)
{
    if (!recognizer) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("No OCR engine is available to reprocess this region."));
    }

    const QRectF normalized = region.normalized().intersected(QRectF(0.0, 0.0, 1.0, 1.0));
    if (normalized.width() <= 0.0 || normalized.height() <= 0.0) {
        return fail(QStringLiteral("Select a region on the page first."));
    }

    Result<OcrPageResult> outcome = recognizer(normalized);
    if (!outcome) {
        return std::unexpected(outcome.error());
    }
    return applyRegionResult(normalized, *outcome);
}

int OcrCorrection::applyRegionResult(const QRectF &rawRegion, const OcrPageResult &result)
{
    const QRectF region = rawRegion.normalized().intersected(QRectF(0.0, 0.0, 1.0, 1.0));
    if (region.width() <= 0.0 || region.height() <= 0.0) {
        return 0;
    }

    QVector<OcrCorrectedWord> incoming;
    for (const OcrWord &source : result.words) {
        const QString text = source.text.trimmed();
        if (text.isEmpty()) {
            continue;
        }
        OcrCorrectedWord word;
        word.text = text;
        word.boundingBox = mapRegionBox(source.boundingBox, region);
        word.confidence = source.confidence;
        word.reviewed = false;
        word.edited = true;
        word.originalIndex = -1;
        incoming.append(word);
    }
    if (incoming.isEmpty() && !result.text.trimmed().isEmpty()) {
        const QStringList tokens =
            result.text.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (const QString &token : tokens) {
            OcrCorrectedWord word;
            word.text = token;
            word.confidence = result.meanConfidence;
            word.edited = true;
            word.originalIndex = -1;
            incoming.append(word);
        }
    }

    if (incoming.isEmpty()) {
        // An empty rerun must not silently erase text the user can still read.
        logChange(OcrChangeKind::RegionReprocessed, -1, {}, {}, 0.0, region, 0);
        return 0;
    }

    QStringList removed;
    QVector<OcrCorrectedWord> kept;
    kept.reserve(m_words.size() + incoming.size());
    for (int i = 0; i < m_words.size(); ++i) {
        const OcrCorrectedWord &word = m_words[i];
        const bool inside =
            !word.boundingBox.isNull() && region.contains(word.boundingBox.center());
        if (!inside) {
            kept.append(word);
            continue;
        }
        if (word.reviewed) {
            logChange(OcrChangeKind::RegionSkipped, i, word.text, {}, word.confidence,
                      region);
            kept.append(word);
            continue;
        }
        removed.append(word.text);
    }

    QStringList added;
    double confidenceSum = 0.0;
    for (const OcrCorrectedWord &word : incoming) {
        added.append(word.text);
        confidenceSum += word.confidence;
        kept.append(word);
    }

    std::stable_sort(kept.begin(), kept.end(), readingOrderLess);
    m_words = kept;

    const double meanConfidence = confidenceSum / static_cast<double>(incoming.size());
    logChange(OcrChangeKind::RegionReprocessed, -1, removed.join(QLatin1Char(' ')),
              added.join(QLatin1Char(' ')), meanConfidence, region,
              static_cast<int>(incoming.size()));
    return incoming.size();
}

QVector<int> OcrCorrection::lowConfidenceWordIndices(double threshold) const
{
    QVector<int> indices;
    for (int i = 0; i < m_words.size(); ++i) {
        if (m_words[i].confidence < threshold) {
            indices.append(i);
        }
    }
    return indices;
}

QVector<int> OcrCorrection::unreviewedLowConfidenceWordIndices(double threshold) const
{
    QVector<int> indices;
    for (int i = 0; i < m_words.size(); ++i) {
        if (!m_words[i].reviewed && m_words[i].confidence < threshold) {
            indices.append(i);
        }
    }
    return indices;
}

bool OcrCorrection::allReviewed() const
{
    return !m_words.isEmpty()
        && std::all_of(m_words.cbegin(), m_words.cend(),
                       [](const OcrCorrectedWord &word) { return word.reviewed; });
}

void OcrCorrection::logChange(OcrChangeKind kind, int index, QString before, QString after,
                             double confidence, QRectF region, int wordCount)
{
    OcrChange change;
    change.kind = kind;
    change.index = index;
    change.before = std::move(before);
    change.after = std::move(after);
    change.confidence = confidence;
    change.region = std::move(region);
    change.wordCount = wordCount;
    m_changeLog.append(change);
}

QRectF OcrCorrection::mapRegionBox(const QRectF &wordBox, const QRectF &region)
{
    if (wordBox.isNull()) {
        return {};
    }
    const QRectF mapped(region.x() + wordBox.x() * region.width(),
                        region.y() + wordBox.y() * region.height(),
                        wordBox.width() * region.width(),
                        wordBox.height() * region.height());
    return mapped.intersected(region);
}

bool OcrCorrection::readingOrderLess(const OcrCorrectedWord &a, const OcrCorrectedWord &b)
{
    if (a.boundingBox.isNull() || b.boundingBox.isNull()) {
        return false;
    }
    const double tolerance = 0.5 * std::min(a.boundingBox.height(), b.boundingBox.height());
    if (std::abs(a.boundingBox.top() - b.boundingBox.top()) > tolerance) {
        return a.boundingBox.top() < b.boundingBox.top();
    }
    return a.boundingBox.left() < b.boundingBox.left();
}

} // namespace averunie
