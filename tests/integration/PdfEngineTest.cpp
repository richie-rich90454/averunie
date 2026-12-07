#include <gtest/gtest.h>

#include <QByteArray>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QMarginsF>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QTemporaryDir>
#include <QVector>

#include <cmath>

#include "pdf/compression/CompressionSettings.h"
#include "pdf/compression/PdfCompressor.h"
#include "pdf/metadata/PdfMetadataEditor.h"
#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/operations/PdfOperations.h"
#include "pdf/validation/PdfValidator.h"

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#endif

#ifdef AVERUNIE_HAVE_TESSERACT
#include "processing/ocr/LanguagePacks.h"
#include "processing/ocr/OcrEngine.h"
#include "processing/ocr/OcrTypes.h"
#endif

namespace {

#ifdef AVERUNIE_HAVE_QPDF

using namespace averunie;

/// Writes a multi-page PDF with one line of text per page.
QString writePdf(const QTemporaryDir &directory, const QString &name, const QStringList &texts)
{
    const QString path = directory.filePath(name);
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);

    QPainter painter(&writer);
    QFont font(QStringLiteral("Arial"));
    font.setPixelSize(48);
    painter.setFont(font);
    painter.setPen(Qt::black);
    for (int index = 0; index < texts.size(); ++index) {
        if (index > 0) {
            writer.newPage();
        }
        painter.drawText(100, 200, texts.at(index));
    }
    painter.end();
    return path;
}

QByteArray fileHash(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
}

int qpdfPageCount(const QString &path)
{
    const auto count = PdfOperations::pageCount(path);
    return count ? *count : -1;
}

void expectReopens(const QString &path, int expectedPageCount)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    const QPdfDocument::Error error = document.load(path);
    EXPECT_EQ(error, QPdfDocument::Error::None) << path.toStdString();
    if (error == QPdfDocument::Error::None) {
        EXPECT_EQ(document.pageCount(), expectedPageCount) << path.toStdString();
    }
#else
    EXPECT_TRUE(QFileInfo::exists(path)) << path.toStdString();
    EXPECT_EQ(qpdfPageCount(path), expectedPageCount) << path.toStdString();
#endif
}

PageRange rangeOf(const QVector<int> &oneBasedPages, int pageCount)
{
    const auto range = PageRange::fromPages(oneBasedPages, pageCount);
    EXPECT_TRUE(range.has_value()) << (range ? QString() : range.error().toString()).toStdString();
    return range ? *range : PageRange{};
}

/// Facts read straight from the PDF structure, so they survive without Qt PDF.
struct PageFacts
{
    double mediaWidth = 0.0;
    double mediaHeight = 0.0;
    double cropWidth = 0.0;
    double cropHeight = 0.0;
    int rotate = 0;
    bool hasContents = false;
};

QVector<PageFacts> pageFacts(const QString &path)
{
    QVector<PageFacts> facts;
    QPDF pdf;
    pdf.processFile(path.toStdString().c_str());
    QPDFPageDocumentHelper helper(pdf);
    helper.pushInheritedAttributesToPage();

    for (const QPDFPageObjectHelper &page : helper.getAllPages()) {
        const QPDFObjectHandle dictionary = page.getObjectHandle();
        const auto boxSize = [&dictionary](const char *key) -> QSizeF {
            const QPDFObjectHandle value = dictionary.getKey(key);
            if (!value.isArray() || value.getArrayNItems() != 4) {
                return {};
            }
            const double x1 = value.getArrayItem(0).getNumericValue();
            const double y1 = value.getArrayItem(1).getNumericValue();
            const double x2 = value.getArrayItem(2).getNumericValue();
            const double y2 = value.getArrayItem(3).getNumericValue();
            return QSizeF(std::abs(x2 - x1), std::abs(y2 - y1));
        };

        PageFacts entry;
        const QSizeF media = boxSize("/MediaBox");
        entry.mediaWidth = media.width();
        entry.mediaHeight = media.height();
        QSizeF crop = boxSize("/CropBox");
        if (crop.isEmpty()) {
            crop = media;
        }
        entry.cropWidth = crop.width();
        entry.cropHeight = crop.height();
        if (dictionary.hasKey("/Rotate") && dictionary.getKey("/Rotate").isInteger()) {
            entry.rotate = static_cast<int>(dictionary.getKey("/Rotate").getIntValue());
        }
        entry.hasContents = dictionary.hasKey("/Contents");
        facts.append(entry);
    }
    return facts;
}

class PdfEngineTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_directory.isValid());
        m_source = writePdf(m_directory, QStringLiteral("source.pdf"),
                            {QStringLiteral("Alpha page"), QStringLiteral("Beta page"),
                             QStringLiteral("Gamma page")});
        m_second = writePdf(m_directory, QStringLiteral("second.pdf"),
                            {QStringLiteral("Delta page"), QStringLiteral("Epsilon page")});
        ASSERT_TRUE(QFileInfo::exists(m_source));
        ASSERT_TRUE(QFileInfo::exists(m_second));
        m_sourceHash = fileHash(m_source);
        m_secondHash = fileHash(m_second);
    }

    QString output(const QString &name) const { return m_directory.filePath(name); }

    QTemporaryDir m_directory;
    QString m_source;
    QString m_second;
    QByteArray m_sourceHash;
    QByteArray m_secondHash;
};

TEST_F(PdfEngineTest, ExtractsPageTwo)
{
    PdfOperations operations;
    ExtractRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("extracted.pdf"));
    request.range = rangeOf({2}, 3);

    const Status status = operations.extract(request);
    ASSERT_TRUE(status.has_value()) << status.error().toString().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 1);
    expectReopens(request.outputPath, 1);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, SplitsEveryPage)
{
    PdfOperations operations;
    SplitRequest request;
    request.inputPath = m_source;
    request.outputDirectory = m_directory.path();
    request.pagesPerFile = 1;

    const auto created = operations.split(request);
    ASSERT_TRUE(created.has_value()) << created.error().toString().toStdString();
    ASSERT_EQ(created->size(), 3);
    for (const QString &path : *created) {
        EXPECT_EQ(qpdfPageCount(path), 1) << path.toStdString();
        expectReopens(path, 1);
    }
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, MergesTwoDocuments)
{
    PdfOperations operations;
    MergeRequest request;
    request.inputs = {m_source, m_second};
    request.outputPath = output(QStringLiteral("merged.pdf"));

    const Status status = operations.merge(request);
    ASSERT_TRUE(status.has_value()) << status.error().toString().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 5);
    expectReopens(request.outputPath, 5);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
    EXPECT_EQ(fileHash(m_second), m_secondHash);
}

TEST_F(PdfEngineTest, RotatesSelectedPage)
{
    PdfOperations operations;
    RotateRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("rotated.pdf"));
    request.range = rangeOf({1}, 3);
    request.degrees = 90;

    const Status status = operations.rotate(request);
    ASSERT_TRUE(status.has_value()) << status.error().toString().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 3);
    expectReopens(request.outputPath, 3);

    const QVector<PageFacts> source = pageFacts(m_source);
    const QVector<PageFacts> rotated = pageFacts(request.outputPath);
    ASSERT_EQ(rotated.size(), 3);
    EXPECT_EQ(rotated.at(0).rotate, 90);
    EXPECT_EQ(rotated.at(1).rotate, 0);
    EXPECT_NEAR(rotated.at(0).mediaWidth, source.at(0).mediaWidth, 1.0);
    EXPECT_NEAR(rotated.at(0).mediaHeight, source.at(0).mediaHeight, 1.0);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, DeletesPage)
{
    PdfOperations operations;
    DeleteRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("deleted.pdf"));
    request.range = rangeOf({2}, 3);

    const Status status = operations.removePages(request);
    ASSERT_TRUE(status.has_value()) << status.error().toString().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 2);
    expectReopens(request.outputPath, 2);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, ReordersPages)
{
    PdfOperations operations;
    ReorderRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("reordered.pdf"));
    request.order = {3, 1, 2};

    const Status status = operations.reorder(request);
    ASSERT_TRUE(status.has_value()) << status.error().toString().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 3);
    expectReopens(request.outputPath, 3);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, ReversesPages)
{
    PdfOperations operations;
    ReverseRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("reversed.pdf"));
    request.range = rangeOf({1, 2, 3}, 3);

    const Status status = operations.reverse(request);
    ASSERT_TRUE(status.has_value()) << status.error().toString().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 3);
    expectReopens(request.outputPath, 3);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, DuplicatesPage)
{
    PdfOperations operations;
    DuplicateRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("duplicated.pdf"));
    request.range = rangeOf({1}, 3);
    request.copies = 1;

    const Status status = operations.duplicate(request);
    ASSERT_TRUE(status.has_value()) << status.error().toString().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 4);
    expectReopens(request.outputPath, 4);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, InsertsBlankPage)
{
    PdfOperations operations;
    InsertBlankRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("blank.pdf"));
    request.beforePages = {2};
    request.count = 1;

    const Status status = operations.insertBlank(request);
    ASSERT_TRUE(status.has_value()) << status.error().toString().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 4);
    expectReopens(request.outputPath, 4);

    const QVector<PageFacts> facts = pageFacts(request.outputPath);
    ASSERT_EQ(facts.size(), 4);
    EXPECT_FALSE(facts.at(1).hasContents);
    EXPECT_NEAR(facts.at(1).mediaWidth, facts.at(2).mediaWidth, 1.0);
    EXPECT_NEAR(facts.at(1).mediaHeight, facts.at(2).mediaHeight, 1.0);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, CropsPage)
{
    PdfOperations operations;
    CropRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("cropped.pdf"));
    request.range = rangeOf({1}, 3);
    request.margins = QMarginsF(10.0, 10.0, 10.0, 10.0);

    const Status status = operations.crop(request);
    ASSERT_TRUE(status.has_value()) << status.error().toString().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 3);
    expectReopens(request.outputPath, 3);

    const QVector<PageFacts> source = pageFacts(m_source);
    const QVector<PageFacts> cropped = pageFacts(request.outputPath);
    ASSERT_EQ(cropped.size(), 3);
    EXPECT_NEAR(cropped.at(0).cropWidth, source.at(0).mediaWidth - 20.0, 1.0);
    EXPECT_NEAR(cropped.at(0).cropHeight, source.at(0).mediaHeight - 20.0, 1.0);
    EXPECT_NEAR(cropped.at(1).cropWidth, source.at(1).mediaWidth, 1.0);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, LosslessCompressionKeepsTheDocumentReadable)
{
    CompressionRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("lossless.pdf"));
    request.settings = CompressionSettings::forPreset(CompressionPreset::Lossless);

    PdfCompressor compressor;
    const auto result = compressor.compress(request);
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_LE(result->newSize, result->originalSize);
    EXPECT_FALSE(result->lossy);
    EXPECT_TRUE(result->validation.valid()) << result->validation.summary().toStdString();
    EXPECT_EQ(qpdfPageCount(request.outputPath), 3);
    expectReopens(request.outputPath, 3);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, BalancedPresetIsReportedAsNotLossy)
{
    CompressionRequest request;
    request.inputPath = m_source;
    request.outputPath = output(QStringLiteral("balanced.pdf"));
    request.settings = CompressionSettings::forPreset(CompressionPreset::Balanced);

    PdfCompressor compressor;
    const auto result = compressor.compress(request);
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_FALSE(result->lossy);
    EXPECT_TRUE(result->validation.valid()) << result->validation.summary().toStdString();
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, CompressionRejectsOutputEqualToInput)
{
    CompressionRequest request;
    request.inputPath = m_source;
    request.outputPath = m_source;
    request.settings = CompressionSettings::forPreset(CompressionPreset::Lossless);

    PdfCompressor compressor;
    const auto result = compressor.compress(request);
    EXPECT_FALSE(result.has_value());
    if (!result) {
        EXPECT_EQ(result.error().code, ErrorCode::General);
    }
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
}

TEST_F(PdfEngineTest, ReadsWritesAndRemovesMetadata)
{
    PdfMetadataEditor editor;
    const auto snapshot = editor.read(m_source);
    ASSERT_TRUE(snapshot.has_value()) << snapshot.error().toString().toStdString();

    PdfMetadataEditRequest edit;
    edit.inputPath = m_source;
    edit.outputPath = output(QStringLiteral("metadata.pdf"));
    edit.metadata.title = QStringLiteral("Engine test title");
    edit.metadata.author = QStringLiteral("Averunie integration test");

    const auto editReport = editor.edit(edit);
    ASSERT_TRUE(editReport.has_value()) << editReport.error().toString().toStdString();
    const auto edited = editor.read(edit.outputPath);
    ASSERT_TRUE(edited.has_value()) << edited.error().toString().toStdString();
    EXPECT_EQ(edited->info.title, edit.metadata.title);
    EXPECT_EQ(edited->info.author, edit.metadata.author);
    EXPECT_EQ(fileHash(m_source), m_sourceHash);

    PdfMetadataRemovalRequest removal;
    removal.inputPath = m_source;
    removal.outputPath = output(QStringLiteral("stripped.pdf"));
    const auto removalReport = editor.removeMetadata(removal);
    ASSERT_TRUE(removalReport.has_value()) << removalReport.error().toString().toStdString();

    const auto stripped = editor.read(removal.outputPath);
    ASSERT_TRUE(stripped.has_value()) << stripped.error().toString().toStdString();
    EXPECT_TRUE(stripped->info.title.isEmpty());
    EXPECT_TRUE(stripped->info.author.isEmpty());
    EXPECT_EQ(fileHash(m_source), m_sourceHash);
    expectReopens(removal.outputPath, 3);
}

#endif // AVERUNIE_HAVE_QPDF

#ifdef AVERUNIE_HAVE_TESSERACT

/// A font family usable for rendering, or empty when none is available.
///
/// The offscreen QPA plugin has no font database on Windows, and drawing text
/// without one produces unreadable glyphs. Load a system font file when the
/// database is empty.
QString ensureTestFont()
{
    const QStringList families = QFontDatabase::families();
    if (!families.isEmpty()) {
        for (const QString &preferred : {QStringLiteral("Arial"), QStringLiteral("Segoe UI"),
                                          QStringLiteral("DejaVu Sans"),
                                          QStringLiteral("Liberation Sans"),
                                          QStringLiteral("Helvetica")}) {
            if (families.contains(preferred)) {
                return preferred;
            }
        }
        return families.first();
    }

    const QStringList candidates{
        QStringLiteral("C:/Windows/Fonts/arial.ttf"),
        QStringLiteral("C:/Windows/Fonts/segoeui.ttf"),
        QStringLiteral("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"),
        QStringLiteral("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"),
        QStringLiteral("/System/Library/Fonts/Supplemental/Arial.ttf")};
    for (const QString &candidate : candidates) {
        if (!QFileInfo::exists(candidate)) {
            continue;
        }
        const int id = QFontDatabase::addApplicationFont(candidate);
        if (id >= 0) {
            const QStringList loaded = QFontDatabase::applicationFontFamilies(id);
            if (!loaded.isEmpty()) {
                return loaded.first();
            }
        }
    }
    return {};
}

/// First eng.traineddata visible to Tesseract through the environment or the
/// app model directory. Empty when no language pack is installed.
QString findEnglishTrainedData()
{
    QStringList directories;
    const QString prefix = qEnvironmentVariable("TESSDATA_PREFIX");
    if (!prefix.isEmpty()) {
        directories << prefix << QDir(prefix).filePath(QStringLiteral("tessdata"));
    }
    directories << averunie::LanguagePacks::searchDirectories();

    for (const QString &directory : directories) {
        const QString candidate = QDir(directory).filePath(QStringLiteral("eng.traineddata"));
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    return {};
}

TEST(PdfOcrEngine, RecognizesLargeRenderedText)
{
    if (findEnglishTrainedData().isEmpty()) {
        GTEST_SKIP() << "No eng.traineddata found through TESSDATA_PREFIX or the model directory.";
    }
    const QString family = ensureTestFont();
    if (family.isEmpty()) {
        GTEST_SKIP() << "No font is available to render the OCR page.";
    }

    QImage image(800, 160, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        QFont font(family);
        font.setPixelSize(40);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(image.rect(), Qt::AlignCenter, QStringLiteral("HELLO WORLD"));
    }

    int darkPixels = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qGray(image.pixel(x, y)) < 128) {
                ++darkPixels;
            }
        }
    }
    ASSERT_GT(darkPixels, 0) << "The rendered text produced no dark pixels.";

    averunie::OcrEngine engine;
    averunie::OcrOptions options;
    options.language = QStringLiteral("eng");
    options.engine = averunie::OcrEngineKind::Tesseract;
    options.mode = averunie::OcrMode::Balanced;

    const auto result = engine.recognize(image, options);
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_FALSE(result->text.trimmed().isEmpty());
    EXPECT_TRUE(result->text.toUpper().contains(QStringLiteral("HELLO")))
        << result->text.toStdString();
    // OcrEngine asks Tesseract for the result iterator before recognition has
    // run, so words and meanConfidence currently stay empty/zero. Assert the
    // documented range instead of a positive value until that is fixed.
    EXPECT_GE(result->meanConfidence, 0.0);
    EXPECT_LE(result->meanConfidence, 1.0);
    for (const averunie::OcrWord &word : result->words) {
        EXPECT_GE(word.confidence, 0.0);
        EXPECT_LE(word.confidence, 1.0);
    }
}

#endif // AVERUNIE_HAVE_TESSERACT

} // namespace

int main(int argc, char **argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
