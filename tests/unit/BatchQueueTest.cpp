#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include "batch/queue/BatchQueue.h"
#include "batch/scheduling/BatchScheduler.h"

using namespace averunie;

namespace {

bool writeFile(const QString &path, const QByteArray &contents = "data")
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(contents) == contents.size();
}

std::string statusMessage(const Status &status)
{
    return status ? std::string() : status.error().toString().toStdString();
}

} // namespace

TEST(BatchQueueTest, ScansDirectoryRecursivelyWithFilters)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("a.txt"))));
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("b.pdf"))));
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("skip.bin"))));
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("nested/c.txt"))));

    BatchQueue queue;
    EXPECT_EQ(queue.addDirectory(directory.path()), 3);
    EXPECT_EQ(queue.count(), 3);

    BatchQueue shallow;
    EXPECT_EQ(shallow.addDirectory(directory.path(), {}, false), 2);
    EXPECT_EQ(shallow.count(), 2);
}

TEST(BatchQueueTest, DetectsDuplicateFiles)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("a.txt"));
    ASSERT_TRUE(writeFile(path));

    BatchQueue queue;
    const QString first = queue.addFile(path);
    EXPECT_FALSE(first.isEmpty());

    EXPECT_TRUE(queue.addFile(path).isEmpty());
    EXPECT_TRUE(queue.addFile(directory.filePath(QStringLiteral("./a.txt"))).isEmpty());
    EXPECT_EQ(queue.count(), 1);
    EXPECT_TRUE(queue.contains(path));
}

TEST(BatchQueueTest, RoundTripsQueueJson)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString a = directory.filePath(QStringLiteral("a.pdf"));
    const QString b = directory.filePath(QStringLiteral("b.txt"));
    ASSERT_TRUE(writeFile(a));
    ASSERT_TRUE(writeFile(b));

    BatchQueue source;
    const QString idA = source.addFile(a, QStringLiteral("extract"),
                                      directory.filePath(QStringLiteral("out/a.pdf")));
    source.addFile(b, QStringLiteral("ocr"), directory.filePath(QStringLiteral("out/b.txt")));
    ASSERT_FALSE(idA.isEmpty());

    std::optional<BatchItem> item = source.item(idA);
    ASSERT_TRUE(item.has_value());
    item->status = BatchStatus::Failed;
    item->progress = 42;
    item->errorMessage = QStringLiteral("boom");
    item->validationSummary = QStringLiteral("validated");
    item->partialOutputs = {directory.filePath(QStringLiteral("out/a.part"))};
    item->durationMs = 1234;
    ASSERT_TRUE(source.updateItem(*item));

    const QString jsonPath = directory.filePath(QStringLiteral("queue.json"));
    const Status saved = source.save(jsonPath);
    ASSERT_TRUE(saved.has_value()) << statusMessage(saved);

    BatchQueue loaded;
    const Status loadStatus = loaded.load(jsonPath);
    ASSERT_TRUE(loadStatus.has_value()) << statusMessage(loadStatus);
    ASSERT_EQ(loaded.count(), 2);

    const std::optional<BatchItem> loadedA = loaded.item(idA);
    ASSERT_TRUE(loadedA.has_value());
    EXPECT_EQ(loadedA->inputPath, QFileInfo(a).absoluteFilePath());
    EXPECT_EQ(loadedA->outputPath, directory.filePath(QStringLiteral("out/a.pdf")));
    EXPECT_EQ(loadedA->operationId, QStringLiteral("extract"));
    EXPECT_EQ(loadedA->status, BatchStatus::Failed);
    EXPECT_EQ(loadedA->progress, 42);
    EXPECT_EQ(loadedA->errorMessage, QStringLiteral("boom"));
    EXPECT_EQ(loadedA->validationSummary, QStringLiteral("validated"));
    EXPECT_EQ(loadedA->partialOutputs,
              QStringList{directory.filePath(QStringLiteral("out/a.part"))});
    EXPECT_EQ(loadedA->durationMs, 1234);
}

TEST(BatchSchedulerTest, CancelsRunningItemThroughStopToken)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("a.txt"))));
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("b.txt"))));

    BatchQueue queue;
    queue.addFile(directory.filePath(QStringLiteral("a.txt")));
    queue.addFile(directory.filePath(QStringLiteral("b.txt")));

    BatchScheduler scheduler(&queue);
    std::atomic<int> calls{0};
    scheduler.setProcessor([&calls](const BatchItem &, std::function<void(int)> progress,
                                    std::stop_token token) -> Result<QString> {
        for (int value = 0; value <= 100; ++value) {
            if (token.stop_requested()) {
                return fail(QStringLiteral("Cancelled"));
            }
            progress(value);
            ++calls;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return QStringLiteral("done");
    });

    QEventLoop loop;
    bool finished = false;
    bool cancelled = false;
    QObject::connect(&scheduler, &BatchScheduler::finished, &loop,
                     [&](bool wasCancelled) {
                         finished = true;
                         cancelled = wasCancelled;
                         loop.quit();
                     });

    QTimer::singleShot(40, &scheduler, &BatchScheduler::cancel);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    scheduler.start();
    loop.exec();

    ASSERT_TRUE(finished);
    EXPECT_TRUE(cancelled);
    EXPECT_LT(calls.load(), 100);
    ASSERT_EQ(queue.count(), 2);
    for (const BatchItem &item : queue.items()) {
        EXPECT_EQ(item.status, BatchStatus::Cancelled);
    }
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
