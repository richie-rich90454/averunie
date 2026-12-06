#include <gtest/gtest.h>

#include <QVector>

#include "pdf/compression/CompressionSettings.h"
#include "pdf/operations/PdfOperationTypes.h"

namespace {

using averunie::CompressionBackend;
using averunie::CompressionPreset;
using averunie::CompressionSettings;
using averunie::ErrorCode;
using averunie::PageRange;

QVector<int> oneBased(const PageRange &range)
{
    return range.oneBasedPages();
}

TEST(PageRange, ParsesSinglePages)
{
    const auto range = PageRange::parse(QStringLiteral("1,3,5"), 10);
    ASSERT_TRUE(range.has_value());
    EXPECT_EQ(oneBased(*range), (QVector<int>{1, 3, 5}));
    EXPECT_TRUE(range->contains(0));
    EXPECT_FALSE(range->contains(1));
    EXPECT_TRUE(range->fits(10));
    EXPECT_FALSE(range->fits(3));
}

TEST(PageRange, ParsesRangesWithOpenEnds)
{
    const auto range = PageRange::parse(QStringLiteral("1-3,7,10-"), 12);
    ASSERT_TRUE(range.has_value());
    EXPECT_EQ(oneBased(*range), (QVector<int>{1, 2, 3, 7, 10, 11, 12}));
    EXPECT_EQ(range->toString(), QStringLiteral("1-3,7,10-12"));
}

TEST(PageRange, ParsesOpenStart)
{
    const auto range = PageRange::parse(QStringLiteral("-3"), 10);
    ASSERT_TRUE(range.has_value());
    EXPECT_EQ(oneBased(*range), (QVector<int>{1, 2, 3}));
}

TEST(PageRange, RejectsMalformedRanges)
{
    for (const QString &text : {QString(), QStringLiteral("0"), QStringLiteral("6"),
                                QStringLiteral("5-2"), QStringLiteral("1,,2"),
                                QStringLiteral("a"), QStringLiteral("1--2"),
                                QStringLiteral("1-3-5"), QStringLiteral("+1")}) {
        const auto range = PageRange::parse(text, 5);
        EXPECT_FALSE(range.has_value()) << text.toStdString();
        if (!range) {
            EXPECT_EQ(range.error().code, ErrorCode::General);
            EXPECT_FALSE(range.error().message.isEmpty());
        }
    }
}

TEST(PageRange, RejectsEmptyDocuments)
{
    const auto range = PageRange::parse(QStringLiteral("1"), 0);
    EXPECT_FALSE(range.has_value());
}

TEST(PageRange, NormalizesDuplicates)
{
    const auto range = PageRange::parse(QStringLiteral("2,2,1-2"), 5);
    ASSERT_TRUE(range.has_value());
    EXPECT_EQ(oneBased(*range), (QVector<int>{1, 2}));
    EXPECT_EQ(range->count(), 2);
}

TEST(PageRange, NormalizesOutOfOrderInput)
{
    const auto range = PageRange::parse(QStringLiteral("5,1,3-4,2"), 5);
    ASSERT_TRUE(range.has_value());
    EXPECT_EQ(range->toString(), QStringLiteral("1-5"));
}

TEST(PageRange, FromPagesValidatesBounds)
{
    const auto good = PageRange::fromPages(QVector<int>{3, 1, 3}, 3);
    ASSERT_TRUE(good.has_value());
    EXPECT_EQ(oneBased(*good), (QVector<int>{1, 3}));

    const auto bad = PageRange::fromPages(QVector<int>{4}, 3);
    EXPECT_FALSE(bad.has_value());
}

TEST(CompressionSettings, LosslessIsStatedAsLossless)
{
    const CompressionSettings settings = CompressionSettings::forPreset(CompressionPreset::Lossless);
    EXPECT_EQ(settings.backend(), CompressionBackend::QpdfWriter);
    EXPECT_FALSE(settings.isLossy());
    EXPECT_TRUE(settings.summary().contains(QStringLiteral("Lossy: no")));
    EXPECT_TRUE(settings.summary().contains(QStringLiteral("never downsamples images")));
}

TEST(CompressionSettings, BalancedDoesNotClaimImageDownsampling)
{
    const CompressionSettings settings = CompressionSettings::forPreset(CompressionPreset::Balanced);
    EXPECT_EQ(settings.backend(), CompressionBackend::QpdfWriter);
    EXPECT_FALSE(settings.isLossy());
    EXPECT_TRUE(settings.summary().contains(QStringLiteral("not applied by qpdf")));
}

TEST(CompressionSettings, MaximumUsesGhostscriptAndIsLossy)
{
    const CompressionSettings settings = CompressionSettings::forPreset(CompressionPreset::Maximum);
    EXPECT_EQ(settings.backend(), CompressionBackend::Ghostscript);
    EXPECT_TRUE(settings.isLossy());
    EXPECT_TRUE(settings.summary().contains(QStringLiteral("Lossy: yes")));
    EXPECT_TRUE(settings.summary().contains(QStringLiteral("JPEG quality 70")));
}

TEST(CompressionSettings, CustomImageOptimizationRequiresGhostscript)
{
    CompressionSettings settings = CompressionSettings::forPreset(CompressionPreset::Custom);
    EXPECT_EQ(settings.backend(), CompressionBackend::QpdfWriter);
    EXPECT_FALSE(settings.isLossy());

    settings.optimizeImages = true;
    EXPECT_EQ(settings.backend(), CompressionBackend::Ghostscript);
    EXPECT_TRUE(settings.isLossy());
}

TEST(CompressionSettings, SummaryListsWriterOptions)
{
    CompressionSettings settings = CompressionSettings::forPreset(CompressionPreset::Lossless);
    settings.generateObjectStreams = false;
    settings.recompressStreams = false;
    settings.linearize = true;
    settings.metadata = averunie::MetadataHandling::StripAll;
    const QString summary = settings.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("Object streams: off")));
    EXPECT_TRUE(summary.contains(QStringLiteral("Flate recompression: off")));
    EXPECT_TRUE(summary.contains(QStringLiteral("Linearization: on")));
    EXPECT_TRUE(summary.contains(QStringLiteral("Metadata: remove all metadata")));
}

TEST(CompressionSettings, ValidatesRanges)
{
    CompressionSettings settings = CompressionSettings::forPreset(CompressionPreset::Custom);
    EXPECT_TRUE(settings.validate());

    settings.jpegQuality = 0;
    EXPECT_FALSE(settings.validate());
    settings.jpegQuality = 101;
    EXPECT_FALSE(settings.validate());
    settings.jpegQuality = 85;

    settings.colorImageDpi = -1;
    EXPECT_FALSE(settings.validate());
    settings.colorImageDpi = 2401;
    EXPECT_FALSE(settings.validate());
    settings.colorImageDpi = 150;

    settings.flateCompressionLevel = 10;
    EXPECT_FALSE(settings.validate());
    settings.flateCompressionLevel = 9;
    EXPECT_TRUE(settings.validate());
}

} // namespace
