#pragma once

#include <QRectF>
#include <QString>
#include <QVector>

#include <functional>

#include "core/errors/Result.h"
#include "processing/ocr/OcrTypes.h"

namespace averunie {

/// One editable word. The box and confidence come from recognition; the text
/// and review flag are what the user may change.
struct OcrCorrectedWord
{
    QString text;
    QRectF boundingBox;
    double confidence = 0.0;
    bool reviewed = false;
    bool edited = false;
    /// Index into the original recognition, or -1 for a word that was split,
    /// merged or produced by a region rerun.
    int originalIndex = -1;
};

/// What happened to the editable text, in order. The log never replaces the
/// original recognition: original() always returns exactly what the engine saw.
enum class OcrChangeKind
{
    Replaced,
    Split,
    Merged,
    Deleted,
    Inserted,
    Reviewed,
    Unreviewed,
    RegionReprocessed,
    /// A word inside the region was reviewed, so the rerun left it alone.
    RegionSkipped
};

struct OcrChange
{
    OcrChangeKind kind = OcrChangeKind::Replaced;
    int index = -1;
    QString before;
    QString after;
    double confidence = 0.0;
    QRectF region;
    int wordCount = 0;
};

/// Widget-free model of OCR output under correction. It keeps every recognized
/// word with its box and confidence, supports word-level editing, and can rerun
/// recognition for a rectangle through an injected callback. Nothing is ever
/// invented: a region rerun only inserts text the engine actually returned, and
/// low-confidence words stay visible as unreviewed instead of being assumed
/// correct.
class OcrCorrection
{
public:
    /// Runs recognition for a normalized region and returns boxes normalized
    /// to that region (the caller crops the image before recognizing it).
    using RegionRecognizer = std::function<Result<OcrPageResult>(const QRectF &region)>;

    static constexpr double LowConfidenceThreshold = 0.6;

    OcrCorrection() = default;
    explicit OcrCorrection(const OcrPageResult &original);

    /// Replace the recognition. Edits and the change log are discarded.
    void setOriginal(const OcrPageResult &original);
    /// Discard edits but keep the original recognition.
    void reset();

    [[nodiscard]] const OcrPageResult &original() const { return m_original; }
    [[nodiscard]] bool hasOriginal() const
    {
        return !m_original.engineName.isEmpty() || !m_original.words.isEmpty()
            || !m_original.text.isEmpty();
    }

    [[nodiscard]] const QVector<OcrCorrectedWord> &words() const { return m_words; }
    /// Edited text. Falls back to the untouched engine text while nothing has
    /// been changed, so reviewing without editing keeps the original output.
    [[nodiscard]] QString text() const;
    [[nodiscard]] bool isEmpty() const { return m_words.isEmpty(); }

    bool replaceWord(int index, const QString &text);
    /// Splits at a character offset inside the word (0 < offset < length).
    bool splitWord(int index, int offset);
    bool mergeWithNext(int index);
    bool deleteWord(int index);
    bool setReviewed(int index, bool reviewed);
    void markAllReviewed();

    /// Reconciles the model with free text typed into an editor by aligning
    /// whitespace-separated tokens with existing words. Extra tokens become new
    /// words without a box; missing tokens are deleted.
    void setText(const QString &text);

    /// Reruns recognition for a normalized region. Reviewed words inside the
    /// region are preserved. Returns the number of words the rerun produced.
    Result<int> reprocessRegion(const QRectF &region, const RegionRecognizer &recognizer);
    /// Applies an already-recognized region result. Word boxes in `result` are
    /// normalized to the region crop.
    int applyRegionResult(const QRectF &region, const OcrPageResult &result);

    [[nodiscard]] const QVector<OcrChange> &changeLog() const { return m_changeLog; }
    [[nodiscard]] bool hasChanges() const { return !m_changeLog.isEmpty(); }

    [[nodiscard]] QVector<int> lowConfidenceWordIndices(
        double threshold = LowConfidenceThreshold) const;
    [[nodiscard]] QVector<int> unreviewedLowConfidenceWordIndices(
        double threshold = LowConfidenceThreshold) const;
    /// True when there is at least one word and every word was reviewed.
    [[nodiscard]] bool allReviewed() const;

private:
    void rebuildFromOriginal();
    void logChange(OcrChangeKind kind, int index, QString before, QString after,
                   double confidence = 0.0, QRectF region = {}, int wordCount = 0);
    [[nodiscard]] static QRectF mapRegionBox(const QRectF &wordBox, const QRectF &region);
    [[nodiscard]] static bool readingOrderLess(const OcrCorrectedWord &a,
                                              const OcrCorrectedWord &b);

    OcrPageResult m_original;
    QVector<OcrCorrectedWord> m_words;
    QVector<OcrChange> m_changeLog;
};

} // namespace averunie
