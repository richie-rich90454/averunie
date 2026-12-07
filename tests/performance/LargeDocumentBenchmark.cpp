// Console benchmark for a large PDF through the bounded page cache.
//
// Generates a 500-page PDF at runtime, opens it with QPdfDocument and renders
// 120 pages of varying sizes through a 128 MB PageCache. Only one rendered
// image is alive outside the cache at a time and each image is released right
// after insertion, so the run never holds every page in memory. The cache is
// asserted never to exceed its byte budget.

#include <QtGlobal>

#ifdef AVERUNIE_HAVE_QT_PDF

#include <QElapsedTimer>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPageSize>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QPdfWriter>
#include <QRectF>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdio>
#include <optional>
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
constexpr int kRenderedPages = 120;

struct MemorySnapshot
{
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

bool writeLargePdf(const QString &path, int pages)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(96);
    writer.setTitle(QStringLiteral("Large document benchmark"));

    QPainter painter(&writer);
    QFont font = painter.font();
    font.setPointSize(11);
    painter.setFont(font);
    for (int page = 0; page < pages; ++page) {
        if (page > 0) {
            writer.newPage();
        }
        painter.drawText(QRectF(36, 36, 520, 720), Qt::AlignLeft | Qt::TextWordWrap,
                         QStringLiteral("Benchmark page %1 of %2. ")
                             .arg(page + 1)
                             .arg(pages)
                         + QStringLiteral("The quick brown fox jumps over the lazy dog. ")
                         + QStringLiteral("Rendered through the bounded page cache."));
    }
    return painter.end();
}

bool waitUntilReady(QPdfDocument &document)
{
    if (document.status() == QPdfDocument::Status::Ready) {
        return true;
    }
    QElapsedTimer timer;
    timer.start();
    while (document.status() != QPdfDocument::Status::Ready) {
        if (timer.elapsed() > 10000) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    return true;
}

int run(int argc, char *argv[])
{
    bool json = false;
    for (int index = 1; index < argc; ++index) {
        if (QString::fromLocal8Bit(argv[index]) == QStringLiteral("--json")) {
            json = true;
        }
    }

    QTemporaryDir directory;
    if (!directory.isValid()) {
        std::fprintf(stderr, "could not create a temporary directory\n");
        return 1;
    }
    const QString path = directory.filePath(QStringLiteral("large.pdf"));
    if (!writeLargePdf(path, kDocumentPages)) {
        std::fprintf(stderr, "could not write the benchmark PDF\n");
        return 1;
    }

    QPdfDocument document;
    if (document.load(path) != QPdfDocument::Error::None || !waitUntilReady(document)) {
        std::fprintf(stderr, "could not open the benchmark PDF\n");
        return 1;
    }
    if (document.pageCount() != kDocumentPages) {
        std::fprintf(stderr, "the benchmark PDF has %d pages, expected %d\n",
                     document.pageCount(), kDocumentPages);
        return 1;
    }

    PageCache cache(PageCache::kDefaultBudgetBytes);
    bool withinBudget = true;
    quint64 peakCacheBytes = 0;
    MemorySnapshot peak;
    int rendered = 0;

    const Clock::time_point start = Clock::now();
    for (int index = 0; index < kRenderedPages; ++index) {
        const int page = index % document.pageCount();
        // Varying sizes exercise the budget the way real pages do: some
        // renders are large enough that several of them fill the cache.
        const QSize size(600 + (index % 6) * 150, 800 + (index % 4) * 140);
        const QString key = QStringLiteral("page-%1-%2x%3")
                                .arg(page)
                                .arg(size.width())
                                .arg(size.height());

        // Look up first so the miss is counted, then render only this page.
        (void)cache.get(key);

        QImage image = document.render(page, size);
        if (image.isNull()) {
            std::fprintf(stderr, "page %d rendered to a null image\n", page);
            return 1;
        }
        if (!cache.insert(key, image)) {
            withinBudget = false;
            break;
        }
        // Drop the local reference: from here the cache owns the pixels.
        image = QImage();

        // Read it back once so hits are exercised as well as misses.
        {
            const std::optional<QImage> hit = cache.get(key);
            if (!hit.has_value()) {
                withinBudget = false;
                break;
            }
        }

        const PageCacheStats stats = cache.statistics();
        peakCacheBytes = std::max<quint64>(peakCacheBytes, stats.bytes);
        if (stats.bytes > stats.budgetBytes) {
            withinBudget = false;
            break;
        }

        const MemorySnapshot snapshot = currentMemory();
        peak.privateBytes = std::max(peak.privateBytes, snapshot.privateBytes);
        peak.peakPrivateBytes = std::max(peak.peakPrivateBytes, snapshot.peakPrivateBytes);
        ++rendered;
    }
    const double elapsedMs = millisecondsSince(start);

    const PageCacheStats stats = cache.statistics();
    if (stats.bytes > stats.budgetBytes) {
        withinBudget = false;
    }

    std::vector<Measurement> measurements;
    measurements.push_back({QStringLiteral("Large document"), QStringLiteral("Rendered pages"),
                            static_cast<double>(rendered), QStringLiteral("count"), true});
    measurements.push_back({QStringLiteral("Large document"), QStringLiteral("Elapsed"),
                            elapsedMs, QStringLiteral("ms")});
    measurements.push_back({QStringLiteral("Large document"),
                            QStringLiteral("Peak private bytes"),
                            megabytes(peak.peakPrivateBytes), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("Page cache"), QStringLiteral("Budget"),
                            megabytes(stats.budgetBytes), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("Page cache"), QStringLiteral("Peak used"),
                            megabytes(peakCacheBytes), QStringLiteral("MB")});
    measurements.push_back({QStringLiteral("Page cache"), QStringLiteral("Entries"),
                            static_cast<double>(stats.entries), QStringLiteral("count"), true});
    measurements.push_back({QStringLiteral("Page cache"), QStringLiteral("Hits"),
                            static_cast<double>(stats.hits), QStringLiteral("count"), true});
    measurements.push_back({QStringLiteral("Page cache"), QStringLiteral("Misses"),
                            static_cast<double>(stats.misses), QStringLiteral("count"), true});
    measurements.push_back({QStringLiteral("Page cache"), QStringLiteral("Evictions"),
                            static_cast<double>(stats.evictions), QStringLiteral("count"), true});
    measurements.push_back({QStringLiteral("Page cache"), QStringLiteral("Within budget"),
                            withinBudget ? 1.0 : 0.0, QStringLiteral("bool"), true});

    if (json) {
        printJson(QStringLiteral("large-document"), measurements);
    } else {
        printMeasurements(QStringLiteral("Averunie large document benchmark"), measurements);
        std::printf("Rendered %d pages; the cache held %s of %s with %llu evictions.\n",
                    rendered,
                    qPrintable(formatBytes(stats.bytes)),
                    qPrintable(formatBytes(stats.budgetBytes)),
                    static_cast<unsigned long long>(stats.evictions));
    }

    if (!withinBudget) {
        std::fprintf(stderr, "FAIL: the page cache exceeded its byte budget\n");
        return 2;
    }
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    QGuiApplication application(argc, argv);
    return run(argc, argv);
}

#else // AVERUNIE_HAVE_QT_PDF

#include <cstdio>

int main()
{
    std::printf("Qt PDF is not available; skipping the large-document benchmark.\n");
    return 0;
}

#endif // AVERUNIE_HAVE_QT_PDF
