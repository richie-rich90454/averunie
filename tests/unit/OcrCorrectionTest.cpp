#include <gtest/gtest.h>

#include <QRectF>
#include <QString>

#include "processing/ocr/OcrCorrection.h"

namespace averunie {
namespace {

OcrWord makeWord(const QString &text, double x, double y, double width, double height,
                 double confidence)
{
    OcrWord word;
    word.text = text;
    word.boundingBox = QRectF(x, y, width, height);
    word.confidence = confidence;
    return word;
}

OcrPageResult samplePage()
{
    OcrPageResult page;
    page.engineName = QStringLiteral("Test engine");
    page.language = QStringLiteral("eng");
    page.text = QStringLiteral("alpha beta gamma");
    page.words = {
        makeWord(QStringLiteral("alpha"), 0.05, 0.10, 0.10, 0.05, 0.90),
        makeWord(QStringLiteral("beta"), 0.20, 0.10, 0.08, 0.05, 0.80),
        makeWord(QStringLiteral("gamma"), 0.32, 0.10, 0.12, 0.05, 0.40),
    };
    page.meanConfidence = 0.70;
    return page;
}

} // namespace

TEST(OcrCorrectionTest, ReplacesWordAndKeepsOriginal)
{
    const OcrPageResult page = samplePage();
    OcrCorrection correction(page);

    ASSERT_EQ(correction.words().size(), 3);
    EXPECT_TRUE(correction.replaceWord(1, QStringLiteral("BETA")));

    EXPECT_EQ(correction.words()[1].text, QStringLiteral("BETA"));
    EXPECT_TRUE(correction.words()[1].edited);
    EXPECT_FALSE(correction.words()[1].reviewed);
    EXPECT_EQ(correction.words()[1].originalIndex, 1);

    ASSERT_EQ(correction.changeLog().size(), 1);
    EXPECT_EQ(correction.changeLog()[0].kind, OcrChangeKind::Replaced);
    EXPECT_EQ(correction.changeLog()[0].before, QStringLiteral("beta"));
    EXPECT_EQ(correction.changeLog()[0].after, QStringLiteral("BETA"));

    ASSERT_EQ(correction.original().words.size(), 3);
    EXPECT_EQ(correction.original().words[1].text, QStringLiteral("beta"));
    EXPECT_EQ(correction.original().text, page.text);
}

TEST(OcrCorrectionTest, RejectsInvalidReplacement)
{
    OcrCorrection correction(samplePage());

    EXPECT_FALSE(correction.replaceWord(-1, QStringLiteral("x")));
    EXPECT_FALSE(correction.replaceWord(99, QStringLiteral("x")));
    EXPECT_FALSE(correction.replaceWord(0, QStringLiteral("   ")));
    EXPECT_FALSE(correction.replaceWord(0, QStringLiteral("alpha")));
    EXPECT_TRUE(correction.changeLog().isEmpty());
}

TEST(OcrCorrectionTest, SplitsWordAndDividesBox)
{
    OcrPageResult page;
    page.engineName = QStringLiteral("Test engine");
    page.text = QStringLiteral("hello");
    page.words = {makeWord(QStringLiteral("hello"), 0.10, 0.20, 0.20, 0.10, 0.75)};
    OcrCorrection correction(page);

    ASSERT_TRUE(correction.splitWord(0, 2));
    ASSERT_EQ(correction.words().size(), 2);
    EXPECT_EQ(correction.words()[0].text, QStringLiteral("he"));
    EXPECT_EQ(correction.words()[1].text, QStringLiteral("llo"));
    EXPECT_NEAR(correction.words()[0].boundingBox.width(), 0.08, 1e-9);
    EXPECT_NEAR(correction.words()[1].boundingBox.width(), 0.12, 1e-9);
    EXPECT_NEAR(correction.words()[0].boundingBox.width()
                    + correction.words()[1].boundingBox.width(),
                0.20, 1e-9);
    EXPECT_EQ(correction.words()[1].originalIndex, -1);

    ASSERT_EQ(correction.changeLog().size(), 1);
    EXPECT_EQ(correction.changeLog()[0].kind, OcrChangeKind::Split);
    EXPECT_EQ(correction.changeLog()[0].before, QStringLiteral("hello"));
    EXPECT_EQ(correction.changeLog()[0].after, QStringLiteral("he | llo"));

    EXPECT_FALSE(correction.splitWord(0, 0));
    EXPECT_FALSE(correction.splitWord(0, 2));
}

TEST(OcrCorrectionTest, MergesWordWithNext)
{
    OcrCorrection correction(samplePage());

    ASSERT_TRUE(correction.mergeWithNext(0));
    ASSERT_EQ(correction.words().size(), 2);
    EXPECT_EQ(correction.words()[0].text, QStringLiteral("alpha beta"));
    EXPECT_NEAR(correction.words()[0].boundingBox.width(), 0.23, 1e-9);
    EXPECT_NEAR(correction.words()[0].confidence,
                (0.90 * 5 + 0.80 * 4) / 9.0, 1e-9);

    ASSERT_FALSE(correction.changeLog().isEmpty());
    EXPECT_EQ(correction.changeLog().last().kind, OcrChangeKind::Merged);
    EXPECT_EQ(correction.changeLog().last().before, QStringLiteral("alpha + beta"));
    EXPECT_EQ(correction.changeLog().last().after, QStringLiteral("alpha beta"));

    EXPECT_FALSE(correction.mergeWithNext(1));
}

TEST(OcrCorrectionTest, DeletesWord)
{
    const OcrPageResult page = samplePage();
    OcrCorrection correction(page);

    ASSERT_TRUE(correction.deleteWord(1));
    ASSERT_EQ(correction.words().size(), 2);
    EXPECT_EQ(correction.words()[1].text, QStringLiteral("gamma"));

    ASSERT_EQ(correction.changeLog().size(), 1);
    EXPECT_EQ(correction.changeLog()[0].kind, OcrChangeKind::Deleted);
    EXPECT_EQ(correction.changeLog()[0].before, QStringLiteral("beta"));

    EXPECT_EQ(correction.original().words[1].text, QStringLiteral("beta"));
    EXPECT_FALSE(correction.deleteWord(-1));
}

TEST(OcrCorrectionTest, TracksReviewedFlags)
{
    OcrCorrection correction(samplePage());
    EXPECT_FALSE(correction.allReviewed());

    EXPECT_TRUE(correction.setReviewed(0, true));
    EXPECT_TRUE(correction.words()[0].reviewed);
    EXPECT_FALSE(correction.setReviewed(0, true));
    EXPECT_FALSE(correction.allReviewed());

    correction.markAllReviewed();
    EXPECT_TRUE(correction.allReviewed());
    for (const OcrCorrectedWord &word : correction.words()) {
        EXPECT_TRUE(word.reviewed);
    }

    EXPECT_TRUE(correction.setReviewed(1, false));
    EXPECT_FALSE(correction.allReviewed());

    const auto kinds = [&correction] {
        QVector<OcrChangeKind> result;
        for (const OcrChange &change : correction.changeLog()) {
            result.append(change.kind);
        }
        return result;
    }();
    EXPECT_EQ(kinds.first(), OcrChangeKind::Reviewed);
    EXPECT_EQ(kinds.last(), OcrChangeKind::Unreviewed);
}

TEST(OcrCorrectionTest, RecordsChangeLogInOrder)
{
    OcrCorrection correction(samplePage());

    ASSERT_TRUE(correction.replaceWord(0, QStringLiteral("ALPHA")));
    ASSERT_TRUE(correction.deleteWord(2));
    ASSERT_TRUE(correction.mergeWithNext(0));

    ASSERT_EQ(correction.changeLog().size(), 3);
    EXPECT_EQ(correction.changeLog()[0].kind, OcrChangeKind::Replaced);
    EXPECT_EQ(correction.changeLog()[1].kind, OcrChangeKind::Deleted);
    EXPECT_EQ(correction.changeLog()[2].kind, OcrChangeKind::Merged);
    EXPECT_TRUE(correction.hasChanges());
}

TEST(OcrCorrectionTest, RepairingTextKeepsModelInSync)
{
    OcrCorrection correction(samplePage());

    correction.setText(QStringLiteral("alpha BETA gamma"));
    ASSERT_EQ(correction.words().size(), 3);
    EXPECT_EQ(correction.words()[1].text, QStringLiteral("BETA"));

    correction.setText(QStringLiteral("alpha BETA"));
    ASSERT_EQ(correction.words().size(), 2);

    correction.setText(QStringLiteral("alpha BETA delta"));
    ASSERT_EQ(correction.words().size(), 3);
    EXPECT_EQ(correction.words()[2].text, QStringLiteral("delta"));
    EXPECT_TRUE(correction.words()[2].boundingBox.isNull());
    EXPECT_EQ(correction.changeLog().last().kind, OcrChangeKind::Inserted);
}

TEST(OcrCorrectionTest, ReprocessesRegionThroughCallback)
{
    OcrPageResult page;
    page.engineName = QStringLiteral("Test engine");
    page.words = {
        makeWord(QStringLiteral("left"), 0.05, 0.05, 0.10, 0.10, 0.90),
        makeWord(QStringLiteral("target"), 0.60, 0.10, 0.10, 0.10, 0.30),
    };
    OcrCorrection correction(page);

    const QRectF region(0.50, 0.00, 0.50, 1.00);
    QRectF seen;
    const auto outcome = correction.reprocessRegion(
        region, [&seen](const QRectF &requested) -> Result<OcrPageResult> {
            seen = requested;
            OcrPageResult recognized;
            recognized.engineName = QStringLiteral("Test engine");
            recognized.words = {
                makeWord(QStringLiteral("fresh"), 0.20, 0.20, 0.20, 0.20, 0.92)};
            recognized.text = QStringLiteral("fresh");
            return recognized;
        });

    ASSERT_TRUE(outcome);
    EXPECT_EQ(*outcome, 1);
    EXPECT_EQ(seen, region);

    ASSERT_EQ(correction.words().size(), 2);
    bool foundFresh = false;
    bool foundTarget = false;
    for (const OcrCorrectedWord &word : correction.words()) {
        if (word.text == QStringLiteral("fresh")) {
            foundFresh = true;
            EXPECT_NEAR(word.boundingBox.x(), 0.60, 1e-9);
            EXPECT_NEAR(word.boundingBox.y(), 0.20, 1e-9);
            EXPECT_NEAR(word.boundingBox.width(), 0.10, 1e-9);
            EXPECT_NEAR(word.boundingBox.height(), 0.20, 1e-9);
            EXPECT_DOUBLE_EQ(word.confidence, 0.92);
            EXPECT_FALSE(word.reviewed);
        }
        if (word.text == QStringLiteral("target")) {
            foundTarget = true;
        }
    }
    EXPECT_TRUE(foundFresh);
    EXPECT_FALSE(foundTarget);

    ASSERT_EQ(correction.changeLog().size(), 1);
    EXPECT_EQ(correction.changeLog()[0].kind, OcrChangeKind::RegionReprocessed);
    EXPECT_EQ(correction.changeLog()[0].before, QStringLiteral("target"));
    EXPECT_EQ(correction.changeLog()[0].after, QStringLiteral("fresh"));
    EXPECT_EQ(correction.changeLog()[0].wordCount, 1);
    EXPECT_EQ(correction.changeLog()[0].region, region);
}

TEST(OcrCorrectionTest, RegionRerunKeepsReviewedWords)
{
    OcrPageResult page;
    page.engineName = QStringLiteral("Test engine");
    page.words = {makeWord(QStringLiteral("kept"), 0.60, 0.10, 0.10, 0.10, 0.30)};
    OcrCorrection correction(page);
    ASSERT_TRUE(correction.setReviewed(0, true));

    const QRectF region(0.50, 0.00, 0.50, 1.00);
    const auto outcome = correction.reprocessRegion(
        region, [](const QRectF &) -> Result<OcrPageResult> {
            OcrPageResult recognized;
            recognized.engineName = QStringLiteral("Test engine");
            recognized.words = {
                makeWord(QStringLiteral("guess"), 0.10, 0.10, 0.10, 0.10, 0.20)};
            return recognized;
        });

    ASSERT_TRUE(outcome);
    bool foundKept = false;
    for (const OcrCorrectedWord &word : correction.words()) {
        if (word.text == QStringLiteral("kept")) {
            foundKept = true;
            EXPECT_TRUE(word.reviewed);
        }
    }
    EXPECT_TRUE(foundKept);

    bool skipped = false;
    for (const OcrChange &change : correction.changeLog()) {
        if (change.kind == OcrChangeKind::RegionSkipped) {
            skipped = true;
            EXPECT_EQ(change.before, QStringLiteral("kept"));
        }
    }
    EXPECT_TRUE(skipped);

    // The low-confidence rerun result is surfaced, never assumed correct.
    const QVector<int> low = correction.unreviewedLowConfidenceWordIndices();
    ASSERT_EQ(low.size(), 1);
    EXPECT_EQ(correction.words()[low[0]].text, QStringLiteral("guess"));
}

TEST(OcrCorrectionTest, EmptyRegionResultKeepsExistingWords)
{
    OcrCorrection correction(samplePage());
    const int before = correction.words().size();

    const int added = correction.applyRegionResult(
        QRectF(0.0, 0.0, 1.0, 1.0), OcrPageResult{});

    EXPECT_EQ(added, 0);
    EXPECT_EQ(correction.words().size(), before);
    ASSERT_FALSE(correction.changeLog().isEmpty());
    EXPECT_EQ(correction.changeLog().last().kind, OcrChangeKind::RegionReprocessed);
    EXPECT_EQ(correction.changeLog().last().wordCount, 0);
}

TEST(OcrCorrectionTest, RegionErrorsAreReported)
{
    OcrCorrection correction(samplePage());
    const QRectF region(0.1, 0.1, 0.2, 0.2);

    const auto noEngine = correction.reprocessRegion(region, {});
    ASSERT_FALSE(noEngine);
    EXPECT_EQ(noEngine.error().code, ErrorCode::ExternalToolUnavailable);

    const auto failed = correction.reprocessRegion(
        region, [](const QRectF &) -> Result<OcrPageResult> {
            return fail(QStringLiteral("engine exploded"));
        });
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().message, QStringLiteral("engine exploded"));

    const auto emptyRegion = correction.reprocessRegion(
        QRectF(0.0, 0.0, 0.0, 0.0), [](const QRectF &) -> Result<OcrPageResult> {
            return OcrPageResult{};
        });
    ASSERT_FALSE(emptyRegion);
}

TEST(OcrCorrectionTest, ReportsLowConfidenceWords)
{
    OcrCorrection correction(samplePage());

    const QVector<int> low = correction.lowConfidenceWordIndices();
    ASSERT_EQ(low.size(), 1);
    EXPECT_EQ(low[0], 2);

    ASSERT_EQ(correction.unreviewedLowConfidenceWordIndices().size(), 1);
    ASSERT_TRUE(correction.setReviewed(2, true));
    EXPECT_TRUE(correction.unreviewedLowConfidenceWordIndices().isEmpty());
}

TEST(OcrCorrectionTest, ResetsEditsButKeepsOriginal)
{
    const OcrPageResult page = samplePage();
    OcrCorrection correction(page);
    ASSERT_TRUE(correction.replaceWord(0, QStringLiteral("changed")));
    ASSERT_TRUE(correction.hasChanges());

    correction.reset();

    EXPECT_FALSE(correction.hasChanges());
    EXPECT_EQ(correction.words()[0].text, QStringLiteral("alpha"));
    EXPECT_EQ(correction.original().words[0].text, QStringLiteral("alpha"));
    EXPECT_EQ(correction.text(), page.text);
}

} // namespace averunie
