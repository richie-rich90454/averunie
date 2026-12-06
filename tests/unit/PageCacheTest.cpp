#include <gtest/gtest.h>

#include <QColor>
#include <QImage>

#include <optional>

#include "pdf/viewer/PageCache.h"
#include "pdf/viewer/PageRenderRequest.h"

namespace {

using averunie::PageCache;
using averunie::PageCacheStats;
using averunie::PageRenderRequest;

QImage makeImage(int width, int height, const QColor &color)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(color);
    return image;
}

quint64 imageBytes(const QImage &image)
{
    return static_cast<quint64>(image.sizeInBytes());
}

} // namespace

TEST(PageCache, InsertAndLookup)
{
    PageCache cache(1024 * 1024);
    const QImage image = makeImage(8, 8, Qt::red);

    ASSERT_TRUE(cache.insert(QStringLiteral("page-1"), image));
    EXPECT_TRUE(cache.contains(QStringLiteral("page-1")));

    const std::optional<QImage> found = cache.get(QStringLiteral("page-1"));
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->size(), image.size());
    EXPECT_EQ(imageBytes(*found), imageBytes(image));

    const PageCacheStats stats = cache.statistics();
    EXPECT_EQ(stats.hits, 1u);
    EXPECT_EQ(stats.misses, 0u);
    EXPECT_EQ(stats.evictions, 0u);
    EXPECT_EQ(stats.rejections, 0u);
    EXPECT_EQ(stats.entries, 1);
    EXPECT_EQ(stats.bytes, imageBytes(image));
    EXPECT_EQ(stats.budgetBytes, 1024u * 1024u);

    EXPECT_FALSE(cache.get(QStringLiteral("missing")).has_value());
    EXPECT_EQ(cache.statistics().misses, 1u);
}

TEST(PageCache, RejectsEmptyKeyAndNullImage)
{
    PageCache cache(1024 * 1024);
    EXPECT_FALSE(cache.insert(QString(), makeImage(4, 4, Qt::red)));
    EXPECT_FALSE(cache.insert(QStringLiteral("empty"), QImage()));
    EXPECT_EQ(cache.statistics().entries, 0);
    EXPECT_EQ(cache.statistics().bytes, 0u);
}

TEST(PageCache, EvictsLeastRecentlyUsed)
{
    const QImage image = makeImage(8, 8, Qt::black);
    const qint64 bytes = static_cast<qint64>(image.sizeInBytes());
    PageCache cache(bytes * 2);

    ASSERT_TRUE(cache.insert(QStringLiteral("a"), image));
    ASSERT_TRUE(cache.insert(QStringLiteral("b"), image));

    // Touching "a" must make "b" the eviction candidate.
    ASSERT_TRUE(cache.get(QStringLiteral("a")).has_value());
    ASSERT_TRUE(cache.insert(QStringLiteral("c"), image));

    EXPECT_TRUE(cache.contains(QStringLiteral("a")));
    EXPECT_FALSE(cache.contains(QStringLiteral("b")));
    EXPECT_TRUE(cache.contains(QStringLiteral("c")));

    const PageCacheStats stats = cache.statistics();
    EXPECT_EQ(stats.entries, 2);
    EXPECT_EQ(stats.evictions, 1u);
    EXPECT_EQ(stats.bytes, imageBytes(image) * 2);
}

TEST(PageCache, EnforcesByteBudget)
{
    const QImage image = makeImage(8, 8, Qt::blue);
    const qint64 bytes = static_cast<qint64>(image.sizeInBytes());
    PageCache cache(bytes * 3);

    for (int index = 0; index < 6; ++index) {
        ASSERT_TRUE(cache.insert(QStringLiteral("k%1").arg(index), image));
        EXPECT_LE(cache.statistics().bytes, static_cast<quint64>(bytes * 3));
    }

    const PageCacheStats stats = cache.statistics();
    EXPECT_EQ(stats.entries, 3);
    EXPECT_EQ(stats.bytes, imageBytes(image) * 3);
    EXPECT_EQ(stats.evictions, 3u);
}

TEST(PageCache, RejectsOversizedEntry)
{
    const QImage image = makeImage(8, 8, Qt::green);
    const qint64 bytes = static_cast<qint64>(image.sizeInBytes());
    PageCache cache(bytes / 2);

    EXPECT_FALSE(cache.insert(QStringLiteral("huge"), image));
    EXPECT_FALSE(cache.contains(QStringLiteral("huge")));

    const PageCacheStats stats = cache.statistics();
    EXPECT_EQ(stats.rejections, 1u);
    EXPECT_EQ(stats.entries, 0);
    EXPECT_EQ(stats.bytes, 0u);
}

TEST(PageCache, OversizedEntryDoesNotEvictExistingEntries)
{
    const QImage small = makeImage(4, 4, Qt::yellow);
    const QImage large = makeImage(16, 16, Qt::magenta);
    const qint64 smallBytes = static_cast<qint64>(small.sizeInBytes());
    PageCache cache(smallBytes + static_cast<qint64>(large.sizeInBytes()) / 2);

    ASSERT_TRUE(cache.insert(QStringLiteral("kept"), small));
    EXPECT_FALSE(cache.insert(QStringLiteral("huge"), large));

    EXPECT_TRUE(cache.contains(QStringLiteral("kept")));
    EXPECT_EQ(cache.statistics().entries, 1);
    EXPECT_EQ(cache.statistics().evictions, 0u);
}

TEST(PageCache, ReplacingKeyUpdatesBytes)
{
    PageCache cache(1024 * 1024);
    const QImage small = makeImage(4, 4, Qt::red);
    const QImage large = makeImage(8, 8, Qt::red);

    ASSERT_TRUE(cache.insert(QStringLiteral("key"), small));
    ASSERT_TRUE(cache.insert(QStringLiteral("key"), large));

    const PageCacheStats stats = cache.statistics();
    EXPECT_EQ(stats.entries, 1);
    EXPECT_EQ(stats.bytes, imageBytes(large));
    EXPECT_EQ(stats.evictions, 0u);
}

TEST(PageCache, PageAndThumbnailCachesAreSeparate)
{
    PageCache pages(1024 * 1024);
    PageCache thumbnails(256 * 1024);
    const QImage page = makeImage(32, 32, Qt::white);
    const QImage thumbnail = makeImage(4, 4, Qt::gray);
    const QString key = QStringLiteral("same-key");

    ASSERT_TRUE(pages.insert(key, page));
    ASSERT_TRUE(thumbnails.insert(key, thumbnail));

    ASSERT_TRUE(pages.get(key).has_value());
    ASSERT_TRUE(thumbnails.get(key).has_value());
    EXPECT_EQ(pages.get(key)->size(), page.size());
    EXPECT_EQ(thumbnails.get(key)->size(), thumbnail.size());

    pages.clear();
    EXPECT_FALSE(pages.contains(key));
    EXPECT_TRUE(thumbnails.contains(key));
}

TEST(PageCache, ShrinkingBudgetEvictsImmediately)
{
    const QImage image = makeImage(8, 8, Qt::cyan);
    const qint64 bytes = static_cast<qint64>(image.sizeInBytes());
    PageCache cache(bytes * 3);

    ASSERT_TRUE(cache.insert(QStringLiteral("a"), image));
    ASSERT_TRUE(cache.insert(QStringLiteral("b"), image));
    ASSERT_TRUE(cache.insert(QStringLiteral("c"), image));

    cache.setBudget(bytes);
    const PageCacheStats stats = cache.statistics();
    EXPECT_EQ(stats.entries, 1);
    EXPECT_EQ(stats.bytes, imageBytes(image));
    EXPECT_EQ(stats.evictions, 2u);
    EXPECT_EQ(cache.budgetBytes(), bytes);
}

TEST(PageCache, ClearResetsContentAndCounters)
{
    PageCache cache(1024 * 1024);
    const QImage image = makeImage(8, 8, Qt::red);
    ASSERT_TRUE(cache.insert(QStringLiteral("a"), image));
    ASSERT_TRUE(cache.get(QStringLiteral("a")).has_value());
    ASSERT_FALSE(cache.get(QStringLiteral("missing")).has_value());

    cache.clear();

    const PageCacheStats stats = cache.statistics();
    EXPECT_EQ(stats.entries, 0);
    EXPECT_EQ(stats.bytes, 0u);
    EXPECT_EQ(stats.hits, 0u);
    EXPECT_EQ(stats.misses, 0u);
    EXPECT_EQ(stats.evictions, 0u);
    EXPECT_EQ(stats.rejections, 0u);
}

TEST(PageRenderRequest, CacheKeyIsStableForEqualRequests)
{
    PageRenderRequest first;
    first.documentPath = QStringLiteral("docs/example.pdf");
    first.pageIndex = 3;
    first.targetSize = QSize(1024, 768);
    first.rotation = 90;
    first.zoom = 1.25;

    PageRenderRequest second = first;
    EXPECT_EQ(first.cacheKey(), second.cacheKey());
    EXPECT_EQ(first, second);
}

TEST(PageRenderRequest, CacheKeyDistinguishesRenderInputs)
{
    PageRenderRequest base;
    base.documentPath = QStringLiteral("docs/example.pdf");
    base.pageIndex = 0;
    base.targetSize = QSize(800, 600);
    base.rotation = 0;
    base.zoom = 1.0;

    const QString key = base.cacheKey();

    PageRenderRequest otherPage = base;
    otherPage.pageIndex = 1;
    EXPECT_NE(otherPage.cacheKey(), key);

    PageRenderRequest otherSize = base;
    otherSize.targetSize = QSize(1600, 1200);
    EXPECT_NE(otherSize.cacheKey(), key);

    PageRenderRequest otherRotation = base;
    otherRotation.rotation = 180;
    EXPECT_NE(otherRotation.cacheKey(), key);

    PageRenderRequest otherZoom = base;
    otherZoom.zoom = 2.0;
    EXPECT_NE(otherZoom.cacheKey(), key);
}

TEST(PageRenderRequest, ZoomIsBucketed)
{
    PageRenderRequest request;
    request.documentPath = QStringLiteral("example.pdf");
    request.targetSize = QSize(100, 100);
    request.zoom = 1.0;

    PageRenderRequest nearlySame = request;
    nearlySame.zoom = 1.0001;
    EXPECT_EQ(request.cacheKey(), nearlySame.cacheKey());

    PageRenderRequest different = request;
    different.zoom = 1.5;
    EXPECT_NE(request.cacheKey(), different.cacheKey());
}

TEST(PageRenderRequest, NormalizesRotation)
{
    PageRenderRequest request;
    request.rotation = -90;
    EXPECT_EQ(request.normalizedRotation(), 270);

    request.rotation = 450;
    EXPECT_EQ(request.normalizedRotation(), 90);
}

TEST(PageRenderRequest, ValidatesRequiredFields)
{
    PageRenderRequest request;
    EXPECT_FALSE(request.isValid());

    request.documentPath = QStringLiteral("example.pdf");
    request.targetSize = QSize(100, 100);
    EXPECT_TRUE(request.isValid());

    request.pageIndex = -1;
    EXPECT_FALSE(request.isValid());

    request.pageIndex = 0;
    request.zoom = 0.0;
    EXPECT_FALSE(request.isValid());
}
