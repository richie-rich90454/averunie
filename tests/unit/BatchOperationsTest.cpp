#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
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
#include "pdf/validation/PdfValidator.h"
#include "processing/ocr/OcrEngine.h"
#include "processing/ocr/SearchablePdfWriter.h"

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfSelection>
#endif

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

/// A 5x7 bitmap font for the letters used by the synthetic text images. Drawing
/// blocks instead of glyphs keeps the test independent of installed fonts and
/// of a QGuiApplication.
QString glyphPattern(QChar character)
{
    switch (character.unicode()) {
    case 'H':
        return QString::fromLatin1("#...#"
                                   "#...#"
                                   "#...#"
                                   "#####"
                                   "#...#"
                                   "#...#"
                                   "#...#");
    case 'E':
        return QString::fromLatin1("#####"
                                   "#...."
                                   "#...."
                                   "####."
                                   "#...."
                                   "#...."
                                   "#####");
    case 'L':
        return QString::fromLatin1("#...."
                                   "#...."
                                   "#...."
                                   "#...."
                                   "#...."
                                   "#...."
                                   "#####");
    case 'O':
        return QString::fromLatin1(".###."
                                   "#...#"
                                   "#...#"
                                   "#...#"
                                   "#...#"
                                   "#...#"
                                   ".###.");
    case 'W':
        return QString::fromLatin1("#...#"
                                   "#...#"
                                   "#...#"
                                   "#.#.#"
                                   "#.#.#"
                                   "#.#.#"
                                   ".#.#.");
    case 'R':
        return QString::fromLatin1("####."
                                   "#...#"
                                   "#...#"
                                   "####."
                                   "#.#.."
                                   "#..#."
                                   "#...#");
    case 'D':
        return QString::fromLatin1("####."
                                   "#...#"
                                   "#...#"
                                   "#...#"
                                   "#...#"
                                   "#...#"
                                   "####.");
    default:
        return QString(35, QLatin1Char(' '));
    }
}

QImage blockTextImage(const QString &text)
{
    constexpr int glyphWidth = 5;
    constexpr int glyphHeight = 7;
    constexpr int scale = 12;
    constexpr int spacing = 2;
    constexpr int margin = 24;
    const int advance = (glyphWidth + spacing) * scale;

    QImage image(margin * 2 + advance * static_cast<int>(text.size()),
                 margin * 2 + glyphHeight * scale, QImage::Format_RGB32);
    image.fill(Qt::white);

    QPainter painter(&image);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::black);
    int x = margin;
    for (const QChar character : text) {
        const QString pattern = glyphPattern(character);
        for (int row = 0; row < glyphHeight; ++row) {
            for (int column = 0; column < glyphWidth; ++column) {
                if (pattern.at(row * glyphWidth + column) == QLatin1Char('#')) {
                    painter.drawRect(x + column * scale, margin + row * scale, scale, scale);
                }
            }
        }
        x += advance;
    }
    painter.end();
    return image;
}

QImage blankPageImage()
{
    QImage image(600, 200, QImage::Format_RGB32);
    image.fill(Qt::white);
    return image;
}

/// The language data Tesseract needs, from TESSDATA_PREFIX or a project-local
/// .deps/tessdata found by walking up from the working directory.
QString tessdataDirectory()
{
    const auto hasEnglish = [](const QString &directory) {
        return QFileInfo::exists(
            QDir(directory).filePath(QStringLiteral("eng.traineddata")));
    };
    const QString fromEnvironment = QString::fromLocal8Bit(qgetenv("TESSDATA_PREFIX"));
    if (!fromEnvironment.isEmpty() && hasEnglish(fromEnvironment)) {
        return fromEnvironment;
    }
    for (const QString &start : {QDir::currentPath(), QCoreApplication::applicationDirPath()}) {
        QDir directory(start);
        for (int depth = 0; depth < 8; ++depth) {
            const QString candidate = directory.filePath(QStringLiteral(".deps/tessdata"));
            if (hasEnglish(candidate)) {
                return candidate;
            }
            if (!directory.cdUp()) {
                break;
            }
        }
    }
    return {};
}

/// Points Tesseract at real language data. Returns why the real engine cannot
/// be exercised, or an empty string when it can.
QString prepareRealEngine()
{
    if (!PdfValidator::isQtPdfAvailable()) {
        return QStringLiteral("Qt PDF is not available in this build.");
    }
    OcrEngine engine;
    if (!engine.isAvailable()) {
        return QStringLiteral("No OCR engine is available in this build.");
    }
    const QString tessdata = tessdataDirectory();
    if (tessdata.isEmpty()) {
        return QStringLiteral("Tesseract language data (eng.traineddata) is not available.");
    }
    qputenv("TESSDATA_PREFIX", tessdata.toUtf8());
    return {};
}

/// Writes a multi-page PDF made of the given page images, with no text layer,
/// so it can serve as input for the searchable-PDF operation.
QString writeImageOnlyPdf(const QString &path, const QVector<QImage> &images)
{
    QVector<SearchablePdfWriter::PageInput> pages;
    pages.reserve(images.size());
    for (const QImage &image : images) {
        pages.append(SearchablePdfWriter::PageInput{image, OcrPageResult{}});
    }
    const Result<SearchablePdfResult> written = SearchablePdfWriter::write(path, pages);
    return written ? path : QString();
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
        content.image = blankPageImage();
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

TEST(BatchOperationProcessorTest, CancelsSearchablePdfBetweenPagesAndCleansPartialOutput)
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
    ASSERT_FALSE(queue.addFile(input, QStringLiteral("searchable-pdf")).isEmpty());

    BatchScheduler scheduler(&queue);
    scheduler.setProcessor(
        BatchOperationProcessor::create(QStringLiteral("searchable-pdf"), outputDirectory,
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
    EXPECT_TRUE(output.entryList({QStringLiteral("scan.pdf")}, QDir::Files).isEmpty());
}

TEST(BatchOperationProcessorTest, SearchablePdfFromImageInputAddsATextLayer)
{
    const QString unavailable = prepareRealEngine();
    if (!unavailable.isEmpty()) {
        GTEST_SKIP() << unavailable.toStdString();
    }

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("scan.png"));
    ASSERT_TRUE(blockTextImage(QStringLiteral("HELLO WORLD")).save(input));

    const QString outputDirectory = directory.filePath(QStringLiteral("out"));
    BatchScheduler::Processor processor =
        BatchOperationProcessor::create(QStringLiteral("searchable-pdf"), outputDirectory);

    QVector<int> progress;
    BatchItem item = itemFor(input, QStringLiteral("searchable-pdf"));
    const Result<QString> result =
        processor(item, [&progress](int value) { progress.append(value); }, std::stop_token{});

    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    const QString output = result.value();
    EXPECT_TRUE(QFileInfo::exists(output));
    EXPECT_EQ(QFileInfo(output).suffix(), QStringLiteral("pdf"));
    EXPECT_EQ(QFileInfo(output).absolutePath(), QDir(outputDirectory).absolutePath());
    ASSERT_FALSE(progress.isEmpty());
    EXPECT_EQ(progress.last(), 100);

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    ASSERT_EQ(document.load(output), QPdfDocument::Error::None);
    EXPECT_EQ(document.pageCount(), 1);
    const QString text = document.getAllText(0).text();
    EXPECT_FALSE(text.trimmed().isEmpty())
        << "the recognized words must be extractable from the text layer";
#endif
}

TEST(BatchOperationProcessorTest, SearchablePdfFromMultiPagePdfKeepsEveryPage)
{
    const QString unavailable = prepareRealEngine();
    if (!unavailable.isEmpty()) {
        GTEST_SKIP() << unavailable.toStdString();
    }

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("two-pages.pdf"));
    ASSERT_FALSE(writeImageOnlyPdf(input, {blockTextImage(QStringLiteral("HELLO")),
                                          blockTextImage(QStringLiteral("WORLD"))})
                     .isEmpty());

    const QString outputDirectory = directory.filePath(QStringLiteral("out"));
    BatchScheduler::Processor processor =
        BatchOperationProcessor::create(QStringLiteral("searchable-pdf"), outputDirectory);
    BatchItem item = itemFor(input, QStringLiteral("searchable-pdf"));
    const Result<QString> result = processor(item, [](int) {}, std::stop_token{});

    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    const QString output = result.value();
    EXPECT_EQ(readFile(output).count("/Subtype /Image"), 2);

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    ASSERT_EQ(document.load(output), QPdfDocument::Error::None);
    EXPECT_EQ(document.pageCount(), 2);
    EXPECT_FALSE(document.getAllText(0).text().trimmed().isEmpty());
    EXPECT_FALSE(document.getAllText(1).text().trimmed().isEmpty());
#endif
}

TEST(BatchOperationProcessorTest, SearchablePdfKeepsEmptyPagesAsImageOnlyPages)
{
    const QString unavailable = prepareRealEngine();
    if (!unavailable.isEmpty()) {
        GTEST_SKIP() << unavailable.toStdString();
    }

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("with-blank-page.pdf"));
    ASSERT_FALSE(writeImageOnlyPdf(input, {blockTextImage(QStringLiteral("HELLO")),
                                          blankPageImage()})
                     .isEmpty());

    const QString outputDirectory = directory.filePath(QStringLiteral("out"));
    BatchScheduler::Processor processor =
        BatchOperationProcessor::create(QStringLiteral("searchable-pdf"), outputDirectory);
    BatchItem item = itemFor(input, QStringLiteral("searchable-pdf"));
    const Result<QString> result = processor(item, [](int) {}, std::stop_token{});

    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    const QString output = result.value();
    // Both pages keep their image, including the page without recognized text.
    EXPECT_EQ(readFile(output).count("/Subtype /Image"), 2);

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    ASSERT_EQ(document.load(output), QPdfDocument::Error::None);
    ASSERT_EQ(document.pageCount(), 2);
    EXPECT_TRUE(document.getAllText(1).text().trimmed().isEmpty());
#endif
}

TEST(BatchOperationProcessorTest, SearchablePdfReportsAnUnavailableOcrEngine)
{
    OcrEngine engine;
    if (engine.isAvailable(OcrEngineKind::Onnx)) {
        GTEST_SKIP() << "ONNX OCR is available in this build.";
    }

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("scan.png"));
    ASSERT_TRUE(blockTextImage(QStringLiteral("HELLO")).save(input));

    const QString outputDirectory = directory.filePath(QStringLiteral("out"));
    BatchOperationProcessor::Options options;
    options.ocr.engine = OcrEngineKind::Onnx;
    BatchScheduler::Processor processor = BatchOperationProcessor::create(
        QStringLiteral("searchable-pdf"), outputDirectory, options);
    BatchItem item = itemFor(input, QStringLiteral("searchable-pdf"));
    const Result<QString> result = processor(item, [](int) {}, std::stop_token{});

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::ExternalToolUnavailable);
    EXPECT_FALSE(result.error().detail.isEmpty());
    const QString detail = result.error().detail;
    EXPECT_TRUE(detail.contains(QStringLiteral("ONNX"))
                || detail.contains(QStringLiteral("Qt PDF"))
                || detail.contains(QStringLiteral("OCR"))
                || detail.contains(QStringLiteral("Tesseract")))
        << detail.toStdString();

    const QDir output(outputDirectory);
    EXPECT_TRUE(!output.exists() || output.entryList(QDir::Files).isEmpty());
}

TEST(BatchOperationProcessorTest, WorkerOcrSuccessSkipsTheInProcessEngine)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("scan.pdf"));
    ASSERT_TRUE(writeFile(input, "%PDF-1.4\n"));
    const QString outputDirectory = directory.filePath(QStringLiteral("out"));

    auto engine = std::make_shared<SlowPageEngine>(3, 0);
    BatchOperationProcessor::Options options;
    options.pageEngine = engine;

    QString workerOperation;
    QString workerLanguage;
    int workerDpi = 0;
    int workerCalls = 0;
    options.workerOcr = [&](const QString &operationId, const QString &,
                           const QString &outputPath, int dpi, const QString &language,
                           BatchScheduler::ProgressCallback progress,
                           std::stop_token) -> Result<QString> {
        ++workerCalls;
        workerOperation = operationId;
        workerLanguage = language;
        workerDpi = dpi;
        if (progress) {
            progress(50);
        }
        if (!writeFile(outputPath, "worker text\n")) {
            return fail(QStringLiteral("could not write the worker output"));
        }
        return outputPath;
    };

    BatchScheduler::Processor processor = BatchOperationProcessor::create(
        QStringLiteral("ocr-to-text"), outputDirectory, options);
    QVector<int> progressValues;
    BatchItem item = itemFor(input, QStringLiteral("ocr-to-text"));
    const Result<QString> result = processor(
        item, [&progressValues](int value) { progressValues.append(value); }, std::stop_token{});

    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_EQ(workerCalls, 1);
    EXPECT_EQ(workerOperation, QStringLiteral("ocr-to-text"));
    EXPECT_EQ(workerDpi, options.renderDpi);
    EXPECT_EQ(workerLanguage, options.ocr.language);
    EXPECT_EQ(engine->processed(), 0);
    EXPECT_EQ(QString::fromUtf8(readFile(result.value())), QStringLiteral("worker text\n"));
    ASSERT_FALSE(progressValues.isEmpty());
    EXPECT_EQ(progressValues.last(), 100);
}

TEST(BatchOperationProcessorTest, WorkerOcrFailureFallsBackToTheInProcessEngine)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("scan.pdf"));
    ASSERT_TRUE(writeFile(input, "%PDF-1.4\n"));
    const QString outputDirectory = directory.filePath(QStringLiteral("out"));

    auto engine = std::make_shared<SlowPageEngine>(2, 0);
    BatchOperationProcessor::Options options;
    options.pageEngine = engine;

    int workerCalls = 0;
    options.workerOcr = [&](const QString &, const QString &, const QString &outputPath, int,
                           const QString &, BatchScheduler::ProgressCallback,
                           std::stop_token) -> Result<QString> {
        ++workerCalls;
        // Leave a partial output behind: the processor must remove it.
        writeFile(outputPath, "partial worker output");
        return fail(QStringLiteral("worker failed"));
    };

    BatchScheduler::Processor processor = BatchOperationProcessor::create(
        QStringLiteral("ocr-to-text"), outputDirectory, options);
    BatchItem item = itemFor(input, QStringLiteral("ocr-to-text"));
    const Result<QString> result = processor(item, [](int) {}, std::stop_token{});

    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_EQ(workerCalls, 1);
    EXPECT_EQ(engine->processed(), 2);
    const QString text = QString::fromUtf8(readFile(result.value()));
    EXPECT_TRUE(text.contains(QStringLiteral("page 1"))) << text.toStdString();

    const QDir output(outputDirectory);
    for (const QString &name : output.entryList(QDir::Files)) {
        EXPECT_FALSE(name.contains(QStringLiteral(".part"))) << name.toStdString();
    }
}

TEST(BatchOperationProcessorTest, WorkerOcrCancellationDoesNotFallBack)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("scan.pdf"));
    ASSERT_TRUE(writeFile(input, "%PDF-1.4\n"));
    const QString outputDirectory = directory.filePath(QStringLiteral("out"));

    auto engine = std::make_shared<SlowPageEngine>(2, 0);
    BatchOperationProcessor::Options options;
    options.pageEngine = engine;
    options.workerOcr = [](const QString &, const QString &, const QString &, int,
                           const QString &, BatchScheduler::ProgressCallback,
                           std::stop_token) -> Result<QString> {
        return fail(QStringLiteral("worker cancelled"));
    };

    BatchScheduler::Processor processor = BatchOperationProcessor::create(
        QStringLiteral("ocr-to-text"), outputDirectory, options);
    std::stop_source source;
    source.request_stop();
    BatchItem item = itemFor(input, QStringLiteral("ocr-to-text"));
    const Result<QString> result = processor(item, [](int) {}, source.get_token());

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message, QStringLiteral("Cancelled"));
    EXPECT_EQ(engine->processed(), 0);

    const QDir output(outputDirectory);
    for (const QString &name : output.entryList(QDir::Files)) {
        EXPECT_FALSE(name.contains(QStringLiteral(".part"))) << name.toStdString();
    }
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
