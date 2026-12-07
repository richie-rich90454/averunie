// Console benchmark for peak memory use.
//
// Measures process working set and private bytes while building a synthetic
// 500-page document and while inserting 50 bounded page images into a 128 MB
// PageCache. Full-resolution images are never allocated for every page: only
// one image per insertion is alive outside the cache, and the cache evicts to
// stay inside its budget.

#include <QCoreApplication>
#include <QImage>

#include <algorithm>
#include <cstdio>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#include <psapi.h>
#endif

#include "BenchmarkSupport.h"
#include "pdf/viewer/PageCache.h"

using namespace averunie;
using namespace averunie::benchmark;

namespace {

constexpr int kDocumentPages = 500;
constexpr int kCachedPages = 50;
constexpr int kPageWidth = 1600;
constexpr int kPageHeight = 1200;

struct MemorySnapshot
{
    quint64 workingSet = 0;
    quint64 peakWorkingSet = 0;
    quint64 privateBytes = 0;
    quint64 peakPrivateBytes = 0;
};

MemorySnapshot currentMemory()
{
    MemorySnapshot snapshot;
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = static_cast<DWORD>(sizeof(counters));
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters),
                             static_cast<DWORD>(sizeof(counters)))) {
        snapshot.workingSet = counters.WorkingSetSize;
        snapshot.peakWorkingSet = counters.PeakWorkingSetSize;
        snapshot.privateBytes = counters.PrivateUsage;
        snapshot.peakPrivateBytes = counters.PeakPagefileUsage;
    }
#endif
    return snapshot;
}

double megabytes(quint64 bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);

    bool json = false;
    for (int index = 1; index < argc; ++index) {
        if (QString::fromLocal8Bit(argv[index]) == QStringLiteral("--json")) {
            json = true;
        }
    }

    const MemorySnapshot baseline = currentMemory();

    Document document = makeSyntheticDocument(kDocumentPages);
    if (document.pageCount() != kDocumentPages) {
        std::fprintf(stderr, "synthetic document has the wrong page count\n");
        return 1;
    }
    const MemorySnapshot afterDocument = currentMemory();

    PageCache cache(PageCache::kDefaultBudgetBytes);
    MemorySnapshot duringCache = afterDocument;
    bool withinBudget = true;
    int inserted = 0;
    for (int index = 0; index < kCachedPages; ++index) {
        const QImage page = makePageImage(kPageWidth, kPageHeight, index + 1);
        if (!cache.insert(QStringLiteral("page-%1").arg(index), page)) {
            withinBudget = false;
            break;
        }
        ++inserted;

        const PageCacheStats stats = cache.statistics();
        if (stats.bytes > stats.budgetBytes) {
            withinBudget = false;
            break;
        }

        const MemorySnapshot snapshot = currentMemory();
        duringCache.workingSet = std::max(duringCache.workingSet, snapshot.workingSet);
        duringCache.peakWorkingSet = std::max(duringCache.peakWorkingSet, snapshot.peakWorkingSet);
        duringCache.privateBytes = std::max(duringCache.privateBytes, snapshot.privateBytes);
        duringCache.peakPrivateBytes = std::max(duringCache.peakPrivateBytes, snapshot.peakPrivateBytes);
    }

    const PageCacheStats stats = cache.statistics();
    if (stats.bytes > stats.budgetBytes) {
        withinBudget = false;
    }

    // Release the document before reporting so the figures describe the cache.
    document = Document();

    std::vector<Measurement> measurements;
    measurements.push_back({QStringLiteral("Baseline"),
                            QStringLiteral("Private bytes"),
                            megabytes(baseline.privateBytes), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("Baseline"),
                            QStringLiteral("Peak working set"),
                            megabytes(baseline.peakWorkingSet), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("500-page document"),
                            QStringLiteral("Private bytes"),
                            megabytes(afterDocument.privateBytes), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("500-page document"),
                            QStringLiteral("Peak private bytes"),
                            megabytes(afterDocument.peakPrivateBytes), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("500-page document"),
                            QStringLiteral("Peak working set"),
                            megabytes(afterDocument.peakWorkingSet), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("50 cached pages"),
                            QStringLiteral("Peak private bytes"),
                            megabytes(duringCache.peakPrivateBytes), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("50 cached pages"),
                            QStringLiteral("Peak working set"),
                            megabytes(duringCache.peakWorkingSet), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("Page cache"),
                            QStringLiteral("Used"),
                            megabytes(stats.bytes), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("Page cache"),
                            QStringLiteral("Budget"),
                            megabytes(stats.budgetBytes), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("Page cache"),
                            QStringLiteral("Evictions"),
                            static_cast<double>(stats.evictions), QStringLiteral("count"), true});
    measurements.push_back({QStringLiteral("Page cache"),
                            QStringLiteral("Within budget"),
                            withinBudget ? 1.0 : 0.0, QStringLiteral("bool"), true});

    if (json) {
        printJson(QStringLiteral("memory"), measurements);
    } else {
        printMeasurements(QStringLiteral("Averunie memory benchmark"), measurements);
        std::printf("Inserted %d of %d pages; cache held %s of %s after eviction.\n",
                    inserted, kCachedPages,
                    qPrintable(formatBytes(stats.bytes)),
                    qPrintable(formatBytes(stats.budgetBytes)));
    }

    if (!withinBudget) {
        std::fprintf(stderr, "FAIL: the page cache exceeded its byte budget\n");
        return 2;
    }
    return 0;
}
