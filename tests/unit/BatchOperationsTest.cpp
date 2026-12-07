#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include "batch/operations/BatchOperationCatalog.h"
#include "batch/operations/BatchOperationProcessor.h"
#include "batch/scheduling/BatchScheduler.h"

using namespace averunie;

namespace {

bool writeFile(const QString &path, const QByteArray &contents)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(contents) == contents.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

BatchItem itemFor(const QString &inputPath, const QString &operationId)
{
    BatchItem item;
    item.id = QStringLiteral("item-1");
    item.inputPath = QFileInfo(inputPath).absoluteFilePath();
    item.operationId = operationId;
    return item;
}

/// A deliberately slow engine so cancellation can land between pages.
class SlowPageEngine final : public BatchPageEngine
{
public:
    SlowPageEngine(int pages, int delayMs)
        : m_pages(pages)
        , m_delayMs(delayMs)
    {
    }

    Result<int> pageCount(const QString &) override { return m_pages; }

    Result<BatchPageContent> processPage(const QString &, int pageIndex, const OcrOptions &,
                                         std::stop_token token) override
    {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(m_delayMs);
        while (std::chrono::steady_clock::now() < deadline) {
            if (token.stop_requested()) {
                return fail(QStringLiteral("Cancelled"));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        m_processed.fetch_add(1);
        BatchPageContent content;
        content.ocr.text = QStringLiteral("page %1").arg(pageIndex + 1);
        return content;
    }

    [[nodiscard]] int processed() const { return m_processed.load(); }

private:
    int m_pages;
    int m_delayMs;
    std::atomic<int> m_processed{0};
};

} // namespace

TEST(BatchOperationCatalogTest, ExposesRealOperationsWithHonestMetadata)
{
    const QVector<BatchOperation> operations = BatchOperationCatalog::operations();
    EXPECT_EQ(operations.size(), 8);

    QSet<QString> ids;
    for (const BatchOperation &operation : operations) {
        EXPECT_FALSE(operation.id.isEmpty());
        EXPECT_FALSE(operation.displayName.isEmpty());
        EXPECT_FALSE(operation.outputExtension.isEmpty());
        EXPECT_FALSE(operation.outputExtension.startsWith(QLatin1Char('.')));
        EXPECT_FALSE(ids.contains(operation.id)) << operation.id.toStdString();
        ids.insert(operation.id);

        QString reason;
        const bool available = BatchOperationCatalog::isAvailable(operation, &reason);
        EXPECT_EQ(available, reason.isEmpty()) << operation.id.toStdString();
    }

    const std::optional<BatchOperation> text =
        BatchOperationCatalog::find(QStringLiteral("extract-text"));
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(text->inputKind, BatchInputKind::Document);
    EXPECT_FALSE(text->requiresQpdf);
    EXPECT_FALSE(text->requiresOcr);
    EXPECT_TRUE(BatchOperationCatalog::isAvailable(*text));

    const std::optional<BatchOperation> compress =
        BatchOperationCatalog::find(QStringLiteral("compress-pdf"));
    ASSERT_TRUE(compress.has_value());
    EXPECT_EQ(compress->inputKind, BatchInputKind::Pdf);
    EXPECT_TRUE(compress->requiresQpdf);

    const std::optional<BatchOperation> ocr =
        BatchOperationCatalog::find(QStringLiteral("ocr-to-text"));
    ASSERT_TRUE(ocr.has_value());
    EXPECT_TRUE(ocr->requiresOcr);
    EXPECT_TRUE(ocr->requiresPdfRendering);

    EXPECT_FALSE(BatchOperationCatalog::find(QStringLiteral("does-not-exist")).has_value());
}

TEST(BatchOperationProcessorTest, DerivesSafeOutputNamesAndAvoidsCollisions)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const std::optional<BatchOperation> operation =
        BatchOperationCatalog::find(QStringLiteral("extract-text"));
    ASSERT_TRUE(operation.has_value());

    const QString input = directory.filePath(QStringLiteral("report.md"));
    ASSERT_TRUE(writeFile(input, "# Title\n\nBody\n"));
    const QString outputDirectory = directory.filePath(QStringLiteral("out"));

    const QString first =
        BatchOperationProcessor::outputPathFor(*operation, input, outputDirectory);
    EXPECT_EQ(QFileInfo(first).fileName(), QStringLiteral("report.txt"));
    ASSERT_TRUE(writeFile(first, "taken"));

    const QString second =
        BatchOperationProcessor::outputPathFor(*operation, input, outputDirectory);
    EXPECT_NE(first, second);
    EXPECT_EQ(QFileInfo(second).fileName(), QStringLiteral("report (1).txt"));
    ASSERT_TRUE(writeFile(second, "taken"));

    const QString third =
        BatchOperationProcessor::outputPathFor(*operation, input, outputDirectory);
    EXPECT_EQ(QFileInfo(third).fileName(), QStringLiteral("report (2).txt"));

    // The input already uses the operation's extension and lives in the target
    // directory: the derived name must still differ from it.
    const QString textInput = directory.filePath(QStringLiteral("notes.txt"));
    ASSERT_TRUE(writeFile(textInput, "hello"));
    const QString sameDirectory =
        BatchOperationProcessor::outputPathFor(*operation, textInput, directory.path());
    EXPECT_NE(QFileInfo(sameDirectory).absoluteFilePath(),
              QFileInfo(textInput).absoluteFilePath());
    EXPECT_EQ(QFileInfo(sameDirectory).fileName(), QStringLiteral("notes (1).txt"));
}

TEST(BatchOperationProcessorTest, ExtractsTextFromMarkdownThroughTheRealAdapter)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString input = directory.filePath(QStringLiteral("sample.md"));
    const QByteArray source = "# Heading\n\nHello batch world.\n";
    ASSERT_TRUE(writeFile(input, source));

    const QString outputDirectory = directory.filePath(QStringLiteral("out"));
    BatchScheduler::Processor processor =
        BatchOperationProcessor::create(QStringLiteral("extract-text"), outputDirectory);

    QVector<int> progress;
    BatchItem item = itemFor(input, QStringLiteral("extract-text"));
    const Result<QString> result = processor(
        item, [&progress](int value) { progress.append(value); }, std::stop_token{});

    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    const QString output = result.value();
    EXPECT_TRUE(QFileInfo::exists(output));
    EXPECT_EQ(QFileInfo(output).absolutePath(), QDir(outputDirectory).absolutePath());
    EXPECT_EQ(QFileInfo(output).suffix(), QStringLiteral("txt"));

    const QString text = QString::fromUtf8(readFile(output));
    EXPECT_TRUE(text.contains(QStringLiteral("Hello batch world."))) << text.toStdString();

    ASSERT_FALSE(progress.isEmpty());
    EXPECT_EQ(progress.last(), 100);

    EXPECT_EQ(readFile(input), source);
}

TEST(BatchOperationProcessorTest, ReportsUnavailableOperationHonestly)
{
    std::optional<BatchOperation> unavailable;
    for (const BatchOperation &operation : BatchOperationCatalog::operations()) {
        if (!BatchOperationCatalog::isAvailable(operation)) {
            unavailable = operation;
            break;
        }
    }
    if (!unavailable) {
        GTEST_SKIP() << "Every catalog operation is available in this build.";
    }

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const bool pdf = unavailable->inputKind == BatchInputKind::Pdf;
    const QString input =
        directory.filePath(pdf ? QStringLiteral("input.pdf") : QStringLiteral("input.md"));
    ASSERT_TRUE(writeFile(input, pdf ? QByteArray("%PDF-1.4\n") : QByteArray("# Title\n")));

    const QString outputDirectory = directory.filePath(QStringLiteral("out"));
    BatchScheduler::Processor processor =
        BatchOperationProcessor::create(unavailable->id, outputDirectory);
    BatchItem item = itemFor(input, unavailable->id);
    const Result<QString> result = processor(item, [](int) {}, std::stop_token{});

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::ExternalToolUnavailable);
    EXPECT_FALSE(result.error().message.isEmpty());
    EXPECT_FALSE(result.error().detail.isEmpty());

    const QDir output(outputDirectory);
    EXPECT_TRUE(!output.exists() || output.entryList(QDir::Files).isEmpty());
}

TEST(BatchOperationProcessorTest, CancelsBetweenPagesAndCleansPartialOutput)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("scan.pdf"));
    ASSERT_TRUE(writeFile(input, "%PDF-1.4\n"));
    const QString outputDirectory = directory.filePath(QStringLiteral("out"));

    auto engine = std::make_shared<SlowPageEngine>(50, 20);
    BatchOperationProcessor::Options options;
    options.pageEngine = engine;

    BatchQueue queue;
    ASSERT_FALSE(queue.addFile(input, QStringLiteral("ocr-to-text")).isEmpty());

    BatchScheduler scheduler(&queue);
    scheduler.setProcessor(
        BatchOperationProcessor::create(QStringLiteral("ocr-to-text"), outputDirectory,
                                        options));

    QEventLoop loop;
    bool finished = false;
    bool cancelled = false;
    QObject::connect(&scheduler, &BatchScheduler::finished, &loop,
                     [&](bool wasCancelled) {
                         finished = true;
                         cancelled = wasCancelled;
                         loop.quit();
                     });

    QTimer::singleShot(80, &scheduler, &BatchScheduler::cancel);
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    scheduler.start();
    loop.exec();

    ASSERT_TRUE(finished);
    EXPECT_TRUE(cancelled);
    EXPECT_LT(engine->processed(), 50);
    ASSERT_EQ(queue.count(), 1);
    EXPECT_EQ(queue.items().first().status, BatchStatus::Cancelled);

    const QDir output(outputDirectory);
    for (const QString &name : output.entryList(QDir::Files)) {
        EXPECT_FALSE(name.contains(QStringLiteral(".part"))) << name.toStdString();
    }
    EXPECT_TRUE(output.entryList({QStringLiteral("scan.txt")}, QDir::Files).isEmpty());
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
