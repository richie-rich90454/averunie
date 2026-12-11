#include <gtest/gtest.h>

#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <initializer_list>

#include "processing/ocr/LayoutAnalysis.h"

namespace averunie {
namespace {

const QSizeF kPageSize(1000.0, 1000.0);

OcrWord makeWord(const QString &text, double x, double y, double width, double height,
                 double confidence = 0.9)
{
    OcrWord word;
    word.text = text;
    word.boundingBox = QRectF(x, y, width, height);
    word.confidence = confidence;
    return word;
}

OcrPageResult makePage(std::initializer_list<OcrWord> words)
{
    OcrPageResult page;
    for (const OcrWord &word : words) {
        page.words.append(word);
    }
    return page;
}

} // namespace

TEST(LayoutAnalysisTest, GroupsSingleColumnIntoParagraphs)
{
    const OcrPageResult page = makePage({
        makeWord(QStringLiteral("The"), 0.10, 0.10, 0.06, 0.02),
        makeWord(QStringLiteral("quick"), 0.17, 0.10, 0.08, 0.02),
        makeWord(QStringLiteral("brown"), 0.10, 0.13, 0.07, 0.02),
        makeWord(QStringLiteral("fox"), 0.18, 0.13, 0.05, 0.02),
        makeWord(QStringLiteral("jumps"), 0.10, 0.16, 0.07, 0.02),
        makeWord(QStringLiteral("over"), 0.10, 0.20, 0.06, 0.02),
        makeWord(QStringLiteral("the"), 0.17, 0.20, 0.04, 0.02),
        makeWord(QStringLiteral("dog"), 0.22, 0.20, 0.05, 0.02),
    });

    const Result<QVector<Block>> result = LayoutAnalysis::analyze(page, kPageSize);

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2);
    EXPECT_EQ(result->at(0).type, BlockType::Paragraph);
    EXPECT_EQ(result->at(0).text, QStringLiteral("The quick brown fox jumps"));
    EXPECT_EQ(result->at(0).readingOrder, 0);
    EXPECT_EQ(result->at(1).type, BlockType::Paragraph);
    EXPECT_EQ(result->at(1).text, QStringLiteral("over the dog"));
    EXPECT_EQ(result->at(1).readingOrder, 1);
    ASSERT_EQ(result->at(0).spans.size(), 5);
    EXPECT_TRUE(result->at(0).bounds.valid);
}

TEST(LayoutAnalysisTest, OrdersTwoColumnsColumnByColumn)
{
    // The columns are interleaved vertically: the second right-column line is
    // below the first left-column line, so plain top-to-bottom order would be
    // wrong.
    const OcrPageResult page = makePage({
        makeWord(QStringLiteral("left"), 0.08, 0.10, 0.30, 0.02),
        makeWord(QStringLiteral("right"), 0.58, 0.12, 0.30, 0.02),
        makeWord(QStringLiteral("one"), 0.08, 0.14, 0.10, 0.02),
        makeWord(QStringLiteral("two"), 0.58, 0.16, 0.10, 0.02),
    });

    const Result<QVector<Block>> result = LayoutAnalysis::analyze(page, kPageSize);

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 4);
    EXPECT_EQ(result->at(0).text, QStringLiteral("left"));
    EXPECT_EQ(result->at(1).text, QStringLiteral("one"));
    EXPECT_EQ(result->at(2).text, QStringLiteral("right"));
    EXPECT_EQ(result->at(3).text, QStringLiteral("two"));
    for (int i = 0; i < result->size(); ++i) {
        EXPECT_EQ(result->at(i).readingOrder, i);
    }
}

TEST(LayoutAnalysisTest, DetectsHeadingByHeight)
{
    const OcrPageResult page = makePage({
        makeWord(QStringLiteral("Big"), 0.10, 0.08, 0.10, 0.04),
        makeWord(QStringLiteral("Title"), 0.22, 0.08, 0.12, 0.04),
        makeWord(QStringLiteral("First"), 0.10, 0.20, 0.08, 0.02),
        makeWord(QStringLiteral("body"), 0.19, 0.20, 0.07, 0.02),
        makeWord(QStringLiteral("line"), 0.10, 0.23, 0.06, 0.02),
        makeWord(QStringLiteral("Second"), 0.10, 0.26, 0.09, 0.02),
        makeWord(QStringLiteral("body"), 0.20, 0.26, 0.07, 0.02),
        makeWord(QStringLiteral("line"), 0.10, 0.29, 0.06, 0.02),
    });

    const Result<QVector<Block>> result = LayoutAnalysis::analyze(page, kPageSize);

    ASSERT_TRUE(result.has_value());
    ASSERT_FALSE(result->isEmpty());
    EXPECT_EQ(result->first().type, BlockType::Heading);
    EXPECT_EQ(result->first().text, QStringLiteral("Big Title"));
    EXPECT_EQ(result->first().headingLevel, 1);
    for (int i = 1; i < result->size(); ++i) {
        EXPECT_EQ(result->at(i).type, BlockType::Paragraph);
    }
}

TEST(LayoutAnalysisTest, DetectsNumberedListItems)
{
    const OcrPageResult page = makePage({
        makeWord(QStringLiteral("1."), 0.10, 0.10, 0.03, 0.02),
        makeWord(QStringLiteral("First"), 0.14, 0.10, 0.08, 0.02),
        makeWord(QStringLiteral("2."), 0.10, 0.14, 0.03, 0.02),
        makeWord(QStringLiteral("Second"), 0.14, 0.14, 0.09, 0.02),
    });

    const Result<QVector<Block>> result = LayoutAnalysis::analyze(page, kPageSize);

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2);
    EXPECT_EQ(result->at(0).type, BlockType::List);
    EXPECT_EQ(result->at(0).text, QStringLiteral("1. First"));
    ASSERT_EQ(result->at(0).listItems.size(), 1);
    EXPECT_EQ(result->at(0).listItems.first().marker, QStringLiteral("1."));
    EXPECT_EQ(result->at(1).type, BlockType::List);
    EXPECT_EQ(result->at(1).text, QStringLiteral("2. Second"));
}

TEST(LayoutAnalysisTest, DetectsBulletListItems)
{
    const OcrPageResult page = makePage({
        makeWord(QStringLiteral("\u2022"), 0.10, 0.10, 0.02, 0.02),
        makeWord(QStringLiteral("Alpha"), 0.13, 0.10, 0.07, 0.02),
        makeWord(QStringLiteral("\u2022"), 0.10, 0.14, 0.02, 0.02),
        makeWord(QStringLiteral("Beta"), 0.13, 0.14, 0.06, 0.02),
    });

    const Result<QVector<Block>> result = LayoutAnalysis::analyze(page, kPageSize);

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2);
    EXPECT_EQ(result->at(0).type, BlockType::List);
    EXPECT_EQ(result->at(0).text, QStringLiteral("\u2022 Alpha"));
    EXPECT_EQ(result->at(1).type, BlockType::List);
    EXPECT_EQ(result->at(1).text, QStringLiteral("\u2022 Beta"));
}

TEST(LayoutAnalysisTest, HandlesEmptyInput)
{
    OcrPageResult page;
    page.words.append(makeWord(QStringLiteral("   "), 0.10, 0.10, 0.05, 0.02));

    const Result<QVector<Block>> result = LayoutAnalysis::analyze(page, kPageSize);

    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->isEmpty());
}

TEST(LayoutAnalysisTest, RejectsPagesAboveWordLimit)
{
    const OcrPageResult page = makePage({
        makeWord(QStringLiteral("one"), 0.10, 0.10, 0.05, 0.02),
        makeWord(QStringLiteral("two"), 0.10, 0.13, 0.05, 0.02),
        makeWord(QStringLiteral("three"), 0.10, 0.16, 0.06, 0.02),
        makeWord(QStringLiteral("four"), 0.10, 0.19, 0.05, 0.02),
    });

    LayoutAnalysis::Options options;
    options.maxWords = 3;
    const Result<QVector<Block>> result =
        LayoutAnalysis::analyze(page, kPageSize, options);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::ResourceLimit);
}

TEST(LayoutAnalysisTest, NormalizesRotatedBoxes)
{
    // A clockwise-rotated word box arrives with negative extents.
    const OcrPageResult page = makePage({
        makeWord(QStringLiteral("rotated"), 0.30, 0.30, -0.10, -0.02),
    });

    const Result<QVector<Block>> result = LayoutAnalysis::analyze(page, kPageSize);

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1);
    EXPECT_EQ(result->at(0).text, QStringLiteral("rotated"));
    EXPECT_TRUE(result->at(0).bounds.valid);
}

TEST(LayoutAnalysisTest, IsDeterministicAcrossInputOrder)
{
    const QVector<OcrWord> words = {
        makeWord(QStringLiteral("Title"), 0.10, 0.06, 0.12, 0.04),
        makeWord(QStringLiteral("left"), 0.08, 0.20, 0.20, 0.02),
        makeWord(QStringLiteral("right"), 0.58, 0.22, 0.20, 0.02),
        makeWord(QStringLiteral("column"), 0.08, 0.23, 0.22, 0.02),
        makeWord(QStringLiteral("column"), 0.58, 0.25, 0.22, 0.02),
    };

    OcrPageResult forward;
    for (const OcrWord &word : words) {
        forward.words.append(word);
    }
    OcrPageResult backward;
    for (int i = words.size() - 1; i >= 0; --i) {
        backward.words.append(words[i]);
    }

    const Result<QVector<Block>> first = LayoutAnalysis::analyze(forward, kPageSize);
    const Result<QVector<Block>> second = LayoutAnalysis::analyze(backward, kPageSize);

    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    ASSERT_EQ(first->size(), second->size());
    for (int i = 0; i < first->size(); ++i) {
        EXPECT_EQ(first->at(i).type, second->at(i).type);
        EXPECT_EQ(first->at(i).text, second->at(i).text);
        EXPECT_EQ(first->at(i).readingOrder, second->at(i).readingOrder);
        EXPECT_EQ(first->at(i).spans.size(), second->at(i).spans.size());
    }
}

} // namespace averunie
