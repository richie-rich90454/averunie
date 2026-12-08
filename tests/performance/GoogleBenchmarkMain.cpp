#include <benchmark/benchmark.h>

#include <QImage>
#include <QString>
#include <QStringList>

#include "core/domain/DocumentModel.h"
#include "document/detection/FormatDetector.h"
#include "pdf/viewer/PageCache.h"

using namespace averunie;

namespace {

void BM_FormatDetection(benchmark::State &state)
{
    const QStringList paths = {
        QStringLiteral("report.pdf"),      QStringLiteral("notes.md"),
        QStringLiteral("book.epub"),       QStringLiteral("data.xlsx"),
        QStringLiteral("photo.png"),       QStringLiteral("talk.pptx"),
        QStringLiteral("archive.odt"),     QStringLiteral("page.html"),
        QStringLiteral("unknown.bin"),
    };
    const QByteArray header("%PDF-1.7");
    int index = 0;
    for (auto _ : state) {
        FormatInfo info = FormatDetector::detect(paths.at(index % paths.size()), header);
        benchmark::DoNotOptimize(info);
        ++index;
    }
}
BENCHMARK(BM_FormatDetection)->Unit(benchmark::kNanosecond);

void BM_DocumentConstruction(benchmark::State &state)
{
    const int pages = static_cast<int>(state.range(0));
    for (auto _ : state) {
        Document document;
        document.pages.reserve(pages);
        for (int pageIndex = 0; pageIndex < pages; ++pageIndex) {
            Page page;
            page.id = static_cast<ObjectId>(pageIndex + 1);
            page.index = pageIndex;
            page.sizePoints = QSizeF(595.0, 842.0);
            for (int blockIndex = 0; blockIndex < 20; ++blockIndex) {
                Block block;
                block.id = page.id * 100 + static_cast<ObjectId>(blockIndex);
                block.type = BlockType::Paragraph;
                block.text = QStringLiteral("A paragraph of representative document text.");
                block.readingOrder = blockIndex;
                page.blocks.append(block);
            }
            page.plainText = QStringLiteral("A paragraph of representative document text.");
            document.pages.append(page);
        }
        benchmark::DoNotOptimize(document);
    }
    state.SetItemsProcessed(state.iterations() * pages);
}
BENCHMARK(BM_DocumentConstruction)->Arg(500)->Arg(2000);

void BM_PageCacheInsertAndLookup(benchmark::State &state)
{
    const qint64 budget = static_cast<qint64>(state.range(0)) * 1024 * 1024;
    PageCache cache(budget);
    QImage image(512, 512, QImage::Format_RGB32);
    image.fill(Qt::white);
    int counter = 0;
    for (auto _ : state) {
        const QString key = QStringLiteral("page-%1").arg(counter % 64);
        cache.insert(key, image);
        std::optional<QImage> found = cache.get(key);
        benchmark::DoNotOptimize(found);
        ++counter;
    }
    state.counters["budget_mb"] = static_cast<double>(budget) / (1024.0 * 1024.0);
    state.counters["bytes_used"] = static_cast<double>(cache.statistics().bytes);
    state.counters["evictions"] = static_cast<double>(cache.statistics().evictions);
}
BENCHMARK(BM_PageCacheInsertAndLookup)->Arg(16)->Arg(128);

} // namespace

BENCHMARK_MAIN();

