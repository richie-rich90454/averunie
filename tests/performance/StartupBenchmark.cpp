// Console benchmark for application startup and hot-path throughput.
//
// Cold and warm process startup are measured out of process, so this binary
// measures what can be measured in process: application service
// initialization, format detection, document model construction and PageCache
// throughput. Run it on the fixed reference machine to keep numbers comparable.

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>

#include <cstdio>
#include <memory>
#include <vector>

#include "BenchmarkSupport.h"
#include "core/services/SettingsService.h"
#include "document/detection/FormatDetector.h"
#include "formats/DocumentAdapter.h"
#include "pdf/viewer/PageCache.h"
#include "storage/database/Database.h"
#include "storage/filesystem/AppPaths.h"

using namespace averunie;
using namespace averunie::benchmark;

namespace {

constexpr int kServiceIterations = 15;
constexpr int kDetectionPaths = 10000;
constexpr int kDocumentPages = 500;
constexpr int kDocumentIterations = 5;
constexpr int kCacheEntries = 128;
constexpr int kCacheImageSize = 256;
constexpr int kCacheOperations = 100000;

// Returns the median end-to-end service initialization time in milliseconds,
// or a negative value when a service fails to initialize.
double measureServiceInitialization()
{
    QTemporaryDir root;
    if (!root.isValid()) {
        return -1.0;
    }

    std::vector<double> samples;
    samples.reserve(kServiceIterations);
    for (int iteration = 0; iteration < kServiceIterations; ++iteration) {
        const QString dataDirectory = QDir(root.path()).filePath(QStringLiteral("run-%1").arg(iteration));

        const Clock::time_point start = Clock::now();
        AppPaths::initialize(dataDirectory, true);
        Database database(AppPaths::databasePath());
        const Status opened = database.open();
        if (!opened) {
            std::fprintf(stderr, "database open failed: %s\n", qPrintable(opened.error().toString()));
            AppPaths::shutdown();
            return -1.0;
        }
        SettingsService settings(&database);
        settings.setValue(QStringLiteral("benchmark/marker"), iteration);
        const std::unique_ptr<FormatRegistry> registry = createDefaultFormatRegistry();
        const double elapsed = millisecondsSince(start);
        database.close();
        AppPaths::shutdown();

        if (!registry) {
            return -1.0;
        }
        samples.push_back(elapsed);
    }
    return median(samples);
}

struct DetectionResult
{
    double nanosecondsPerOperation = 0.0;
    double operationsPerSecond = 0.0;
    int matched = 0;
};

DetectionResult measureFormatDetection()
{
    const QStringList extensions = FormatDetector::supportedExtensions();
    if (extensions.isEmpty()) {
        return {};
    }

    std::vector<QString> paths;
    std::vector<QByteArray> headers;
    paths.reserve(kDetectionPaths);
    headers.reserve(kDetectionPaths);
    for (int index = 0; index < kDetectionPaths; ++index) {
        const QString extension = extensions.at(index % extensions.size());
        paths.push_back(QStringLiteral("C:/corpus/document-%1.%2").arg(index).arg(extension));
        switch (index % 3) {
        case 0:
            headers.push_back(QByteArray("%PDF-1.7"));
            break;
        case 1:
            headers.push_back(QByteArray("\x89PNG\r\n\x1a\n"));
            break;
        default:
            headers.push_back(QByteArray("plain text sample"));
            break;
        }
    }

    for (int index = 0; index < 100 && index < kDetectionPaths; ++index) {
        [[maybe_unused]] const FormatInfo warmup =
            FormatDetector::detect(paths[static_cast<std::size_t>(index)],
                                   headers[static_cast<std::size_t>(index)]);
    }

    int matched = 0;
    const Clock::time_point start = Clock::now();
    for (int index = 0; index < kDetectionPaths; ++index) {
        const FormatInfo info = FormatDetector::detect(paths[static_cast<std::size_t>(index)],
                                                      headers[static_cast<std::size_t>(index)]);
        if (info.format != DocumentFormat::Unknown) {
            ++matched;
        }
    }
    const double elapsedMilliseconds = millisecondsSince(start);

    DetectionResult result;
    result.nanosecondsPerOperation = elapsedMilliseconds * 1.0e6 / kDetectionPaths;
    result.operationsPerSecond = result.nanosecondsPerOperation > 0.0
        ? 1.0e9 / result.nanosecondsPerOperation
        : 0.0;
    result.matched = matched;
    return result;
}

// Returns the median construction time in milliseconds, or a negative value
// when the produced document does not have the expected shape.
double measureDocumentConstruction()
{
    {
        const Document warmup = makeSyntheticDocument(10);
        if (warmup.pageCount() != 10) {
            return -1.0;
        }
    }

    std::vector<double> samples;
    samples.reserve(kDocumentIterations);
    for (int iteration = 0; iteration < kDocumentIterations; ++iteration) {
        const Clock::time_point start = Clock::now();
        const Document document = makeSyntheticDocument(kDocumentPages);
        const double elapsed = millisecondsSince(start);
        if (document.pageCount() != kDocumentPages) {
            return -1.0;
        }
        samples.push_back(elapsed);
    }
    return median(samples);
}

struct CacheResult
{
    bool ok = false;
    double hitNanoseconds = 0.0;
    double missNanoseconds = 0.0;
    quint64 hits = 0;
    quint64 misses = 0;
    quint64 bytes = 0;
};

CacheResult measurePageCache()
{
    PageCache cache(PageCache::kDefaultBudgetBytes);

    QStringList keys;
    keys.reserve(kCacheEntries);
    for (int index = 0; index < kCacheEntries; ++index) {
        const QString key = QStringLiteral("page-%1").arg(index);
        keys.push_back(key);
        if (!cache.insert(key, makePageImage(kCacheImageSize, kCacheImageSize, index))) {
            return {};
        }
    }
    QStringList missingKeys;
    missingKeys.reserve(kCacheEntries);
    for (int index = 0; index < kCacheEntries; ++index) {
        missingKeys.push_back(QStringLiteral("missing-%1").arg(index));
    }

    Clock::time_point start = Clock::now();
    for (int index = 0; index < kCacheOperations; ++index) {
        if (!cache.get(keys.at(index % keys.size())).has_value()) {
            return {};
        }
    }
    const double hitNanoseconds = millisecondsSince(start) * 1.0e6 / kCacheOperations;

    start = Clock::now();
    for (int index = 0; index < kCacheOperations; ++index) {
        if (cache.get(missingKeys.at(index % missingKeys.size())).has_value()) {
            return {};
        }
    }
    const double missNanoseconds = millisecondsSince(start) * 1.0e6 / kCacheOperations;

    const PageCacheStats stats = cache.statistics();
    CacheResult result;
    result.ok = true;
    result.hitNanoseconds = hitNanoseconds;
    result.missNanoseconds = missNanoseconds;
    result.hits = stats.hits;
    result.misses = stats.misses;
    result.bytes = stats.bytes;
    return result;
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

    std::vector<Measurement> measurements;

    const double serviceMilliseconds = measureServiceInitialization();
    if (serviceMilliseconds < 0.0) {
        std::fprintf(stderr, "application service initialization failed\n");
        return 1;
    }
    measurements.push_back({QStringLiteral("Application services"),
                            QStringLiteral("Initialize (median)"),
                            serviceMilliseconds, QStringLiteral("ms")});

    const DetectionResult detection = measureFormatDetection();
    measurements.push_back({QStringLiteral("Format detection"),
                            QStringLiteral("Throughput"),
                            detection.operationsPerSecond, QStringLiteral("ops/s")});
    measurements.push_back({QStringLiteral("Format detection"),
                            QStringLiteral("Latency"),
                            detection.nanosecondsPerOperation, QStringLiteral("ns/op")});

    const double documentMilliseconds = measureDocumentConstruction();
    if (documentMilliseconds < 0.0) {
        std::fprintf(stderr, "document model construction failed\n");
        return 1;
    }
    measurements.push_back({QStringLiteral("Document model"),
                            QStringLiteral("Build 500 pages"),
                            documentMilliseconds, QStringLiteral("ms")});
    measurements.push_back({QStringLiteral("Document model"),
                            QStringLiteral("Pages per second"),
                            static_cast<double>(kDocumentPages) * 1000.0 / documentMilliseconds,
                            QStringLiteral("pages/s")});

    const CacheResult cache = measurePageCache();
    if (!cache.ok) {
        std::fprintf(stderr, "page cache throughput measurement failed\n");
        return 1;
    }
    measurements.push_back({QStringLiteral("Page cache"),
                            QStringLiteral("Hit latency"),
                            cache.hitNanoseconds, QStringLiteral("ns/op")});
    measurements.push_back({QStringLiteral("Page cache"),
                            QStringLiteral("Miss latency"),
                            cache.missNanoseconds, QStringLiteral("ns/op")});

    if (json) {
        printJson(QStringLiteral("startup"), measurements);
    } else {
        printMeasurements(QStringLiteral("Averunie startup and throughput benchmark"), measurements);
    }
    return 0;
}
