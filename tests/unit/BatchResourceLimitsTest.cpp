#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <thread>

#include "batch/operations/BatchOperationProcessor.h"
#include "batch/queue/BatchQueue.h"
#include "batch/scheduling/BatchScheduler.h"
#include "core/errors/Result.h"

using namespace averunie;

namespace {

bool writeFile(const QString &path, const QByteArray &contents = QByteArrayLiteral("data"))
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(contents) == contents.size();
}

void runScheduler(BatchScheduler &scheduler, int guardMs = 10000)
{
    QEventLoop loop;
    QObject::connect(&scheduler, &BatchScheduler::finished, &loop,
                     [&loop](bool) { loop.quit(); });
    QTimer::singleShot(guardMs, &loop, &QEventLoop::quit);
    scheduler.start();
    loop.exec();
}

} // namespace

TEST(BatchResourceLimitsTest, ConcurrencyCapIsRespected)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    BatchQueue queue;
    for (int index = 0; index < 6; ++index) {
        const QString path = directory.filePath(QStringLiteral("file%1.txt").arg(index));
        ASSERT_TRUE(writeFile(path));
        ASSERT_FALSE(queue.addFile(path).isEmpty());
    }

    BatchScheduler scheduler(&queue);
    scheduler.setConcurrency(2);

    std::atomic<int> active{0};
    std::atomic<int> peak{0};
    scheduler.setProcessor([&](BatchItem &, BatchScheduler::ProgressCallback,
                               std::stop_token) -> Result<QString> {
        const int now = active.fetch_add(1) + 1;
        int previous = peak.load();
        while (now > previous && !peak.compare_exchange_weak(previous, now)) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        active.fetch_sub(1);
        return QStringLiteral("done");
    });

    runScheduler(scheduler);

    EXPECT_LE(peak.load(), 2);
    EXPECT_EQ(peak.load(), 2);
    for (const BatchItem &item : queue.items()) {
        EXPECT_EQ(item.status, BatchStatus::Succeeded);
    }
}

TEST(BatchResourceLimitsTest, TimeoutCancelsSlowProcessorAndMarksFailed)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("slow.txt"));
    ASSERT_TRUE(writeFile(path));

    BatchQueue queue;
    ASSERT_FALSE(queue.addFile(path).isEmpty());

    BatchScheduler scheduler(&queue);
    scheduler.setConcurrency(1);
    scheduler.setItemTimeoutMs(100);

    std::atomic<bool> sawStop{false};
    scheduler.setProcessor([&](BatchItem &, BatchScheduler::ProgressCallback,
                               std::stop_token token) -> Result<QString> {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!token.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        sawStop.store(token.stop_requested());
        return fail(QStringLiteral("Cancelled"));
    });

    const auto started = std::chrono::steady_clock::now();
    runScheduler(scheduler);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);

    EXPECT_TRUE(sawStop.load());
    EXPECT_LT(elapsed.count(), 5000);
    ASSERT_EQ(queue.count(), 1);
    EXPECT_EQ(queue.items().first().status, BatchStatus::Failed);
    EXPECT_TRUE(queue.items().first().errorMessage.contains(QStringLiteral("timed out")))
        << queue.items().first().errorMessage.toStdString();
}

TEST(BatchResourceLimitsTest, ItemAboveMemoryBudgetIsRejectedBeforeRunning)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("large.bin"));
    ASSERT_TRUE(writeFile(path));

    BatchQueue queue;
    ASSERT_FALSE(queue.addFile(path).isEmpty());

    BatchScheduler scheduler(&queue);
    scheduler.setConcurrency(1);
    scheduler.setMemoryBudgetMb(1);
    scheduler.setMemoryEstimator([](const BatchItem &) { return qint64(2) * 1024 * 1024; });

    std::atomic<int> calls{0};
    scheduler.setProcessor([&](BatchItem &, BatchScheduler::ProgressCallback,
                               std::stop_token) -> Result<QString> {
        calls.fetch_add(1);
        return QStringLiteral("done");
    });

    scheduler.start();

    EXPECT_EQ(calls.load(), 0);
    ASSERT_EQ(queue.count(), 1);
    EXPECT_EQ(queue.items().first().status, BatchStatus::Failed);
    EXPECT_TRUE(queue.items().first().errorMessage.contains(QStringLiteral("memory budget")))
        << queue.items().first().errorMessage.toStdString();
    EXPECT_EQ(scheduler.reservedMemoryBytes(), 0);
}

TEST(BatchResourceLimitsTest, RenderDpiIsClampedBySchedulerAndProcessor)
{
    BatchQueue queue;
    BatchScheduler scheduler(&queue);
    EXPECT_EQ(scheduler.maxRenderDpi(), 300);
    scheduler.setMaxRenderDpi(10000);
    EXPECT_EQ(scheduler.maxRenderDpi(), 600);
    scheduler.setMaxRenderDpi(1);
    EXPECT_EQ(scheduler.maxRenderDpi(), 72);

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("scan.pdf"));
    ASSERT_TRUE(writeFile(input, QByteArrayLiteral("%PDF-1.4\n")));
    const QString outputDirectory = directory.filePath(QStringLiteral("out"));

    int observedDpi = 0;
    BatchOperationProcessor::Options options;
    options.renderDpi = 10000;
    options.workerOcr = [&observedDpi](const QString &, const QString &, const QString &outputPath,
                                      int dpi, const QString &,
                                      BatchScheduler::ProgressCallback,
                                      std::stop_token) -> Result<QString> {
        observedDpi = dpi;
        QFile file(outputPath);
        if (!file.open(QIODevice::WriteOnly)) {
            return fail(QStringLiteral("Could not write the worker output"));
        }
        file.write("recognized text");
        return outputPath;
    };

    BatchItem item;
    item.id = QStringLiteral("dpi-item");
    item.inputPath = input;
    item.operationId = QStringLiteral("ocr-to-text");
    std::stop_source source;
    const BatchScheduler::Processor processor = BatchOperationProcessor::create(
        QStringLiteral("ocr-to-text"), outputDirectory, options);
    const Result<QString> result = processor(item, [](int) {}, source.get_token());

    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_EQ(observedDpi, 600);
}

TEST(BatchResourceLimitsTest, ResourceLimitsSurviveQueueJsonRoundTrip)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("item.txt"));
    ASSERT_TRUE(writeFile(path));

    BatchQueue queue;
    ASSERT_FALSE(queue.addFile(path).isEmpty());

    BatchResourceLimits limits;
    limits.concurrency = 3;
    limits.memoryBudgetMb = 512;
    limits.maxRenderDpi = 450;
    limits.itemTimeoutMs = 120000;

    QJsonObject root = queue.toJson();
    root.insert(QStringLiteral("resourceLimits"), limits.toJson());

    const QJsonDocument document(root);
    const QJsonObject parsed =
        QJsonDocument::fromJson(document.toJson()).object();
    const BatchResourceLimits restored =
        BatchResourceLimits::fromJson(parsed.value(QStringLiteral("resourceLimits")).toObject());

    EXPECT_EQ(restored.concurrency, 3);
    EXPECT_EQ(restored.memoryBudgetMb, 512);
    EXPECT_EQ(restored.maxRenderDpi, 450);
    EXPECT_EQ(restored.itemTimeoutMs, 120000);

    BatchScheduler scheduler(&queue);
    scheduler.applyResourceLimits(restored);
    const BatchResourceLimits applied = scheduler.resourceLimits();
    EXPECT_EQ(applied.concurrency, 3);
    EXPECT_EQ(applied.memoryBudgetMb, 512);
    EXPECT_EQ(applied.maxRenderDpi, 450);
    EXPECT_EQ(applied.itemTimeoutMs, 120000);
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
