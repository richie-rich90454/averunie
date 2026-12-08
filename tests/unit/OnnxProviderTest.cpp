#include <gtest/gtest.h>

#include <QDir>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>

#include "processing/ocr/OnnxOcrProvider.h"

using namespace averunie;

namespace {

class FakeSession final : public OnnxInferenceSession
{
public:
    OnnxTensor output;
    bool valid = true;

    [[nodiscard]] bool isValid() const override { return valid; }
    [[nodiscard]] QString errorString() const override { return QStringLiteral("fake session"); }
    [[nodiscard]] Result<OnnxTensor> run(const OnnxTensor &) override { return output; }
};

OnnxModelPack makePack(QStringList charset, OnnxOutputMode mode = OnnxOutputMode::CtcGreedy,
                       int width = 8, int height = 6)
{
    OnnxModelPack pack;
    pack.charset = std::move(charset);
    pack.outputMode = mode;
    pack.inputWidth = width;
    pack.inputHeight = height;
    pack.blankIndex = 0;
    return pack;
}

void writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write(data);
}

/// Builds [1, T, C] logits where each timestep has one dominant class.
OnnxTensor logits(const QVector<int> &argmaxes, int classes, float dominant = 8.0f)
{
    OnnxTensor tensor;
    tensor.shape = {1, argmaxes.size(), classes};
    tensor.values.resize(argmaxes.size() * classes, 0.0f);
    for (int t = 0; t < argmaxes.size(); ++t) {
        tensor.values[t * classes + argmaxes[t]] = dominant;
    }
    return tensor;
}

} // namespace

TEST(OnnxModelPack, LoadsAndValidatesACompletePack)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    writeFile(directory.filePath(QStringLiteral("model.onnx")), QByteArray("onnx"));
    writeFile(directory.filePath(QStringLiteral("charset.txt")), "[blank]\na\nb\n");
    writeFile(directory.filePath(QStringLiteral("model.json")), R"({"inputWidth": 64, "inputHeight": 32})");

    const auto pack = OnnxModelPack::load(directory.path());
    ASSERT_TRUE(pack.has_value()) << pack.error().toString().toStdString();
    EXPECT_EQ(pack->charset.size(), 3);
    EXPECT_EQ(pack->charset.at(0), QString());
    EXPECT_EQ(pack->inputWidth, 64);
    EXPECT_EQ(pack->inputHeight, 32);
    EXPECT_EQ(pack->outputMode, OnnxOutputMode::CtcGreedy);
}

TEST(OnnxModelPack, RejectsMissingModelAndEmptyCharset)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    auto missing = OnnxModelPack::load(directory.path());
    ASSERT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error().code, ErrorCode::FileNotFound);

    writeFile(directory.filePath(QStringLiteral("model.onnx")), QByteArray("onnx"));
    writeFile(directory.filePath(QStringLiteral("charset.txt")), "\n");
    auto empty = OnnxModelPack::load(directory.path());
    ASSERT_FALSE(empty.has_value());
    EXPECT_EQ(empty.error().code, ErrorCode::InvalidDocument);
}

TEST(OnnxPreprocess, LetterboxesAndNormalizes)
{
    const OnnxModelPack pack = makePack({QString(), QStringLiteral("a")}, OnnxOutputMode::CtcGreedy, 8, 6);
    QImage image(100, 50, QImage::Format_RGB32);
    image.fill(Qt::white);

    const auto tensor = OnnxOcrProvider::preprocessImage(image, pack);
    ASSERT_TRUE(tensor.has_value()) << tensor.error().toString().toStdString();
    EXPECT_EQ(tensor->shape, QVector<qint64>({1, 6, 8}));
    EXPECT_EQ(tensor->values.size(), 48);
    for (const float value : tensor->values) {
        EXPECT_NEAR(value, 1.0f, 0.001f);
    }

    QImage empty;
    EXPECT_FALSE(OnnxOcrProvider::preprocessImage(empty, pack).has_value());
}

TEST(OnnxDecode, CollapsesRepeatsAndRemovesBlankForCtc)
{
    const OnnxModelPack pack = makePack({QString(), QStringLiteral("a"), QStringLiteral("b"),
                                         QStringLiteral(" ")},
                                        OnnxOutputMode::CtcGreedy);
    // a, a, blank, b, space
    const OnnxTensor output = logits({1, 1, 0, 2, 3}, 4);

    const auto result = OnnxOcrProvider::decodeOutput(output, pack);
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_EQ(result->text, QStringLiteral("ab"));
    EXPECT_EQ(result->words.size(), 1);
    EXPECT_GT(result->words.at(0).confidence, 0.9);
    EXPECT_GT(result->meanConfidence, 0.9);
    EXPECT_TRUE(result->words.at(0).boundingBox.isValid());
    EXPECT_EQ(result->engineName, QStringLiteral("ONNX Runtime"));
}

TEST(OnnxDecode, KeepsEveryTimestepForArgmax)
{
    const OnnxModelPack pack = makePack({QStringLiteral("a"), QStringLiteral("b")},
                                        OnnxOutputMode::Argmax);
    const OnnxTensor output = logits({0, 1, 1}, 2);

    const auto result = OnnxOcrProvider::decodeOutput(output, pack);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->text, QStringLiteral("abb"));
    // No alignment exists in argmax mode, so no box is invented.
    for (const OcrWord &word : result->words) {
        EXPECT_FALSE(word.boundingBox.isValid());
    }
}

TEST(OnnxDecode, AcceptsAlreadySoftmaxedProbabilities)
{
    const OnnxModelPack pack = makePack({QString(), QStringLiteral("a"), QStringLiteral("b")});
    OnnxTensor output;
    output.shape = {1, 1, 3};
    output.values = {0.05f, 0.90f, 0.05f};

    const auto result = OnnxOcrProvider::decodeOutput(output, pack);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->text, QStringLiteral("a"));
    // The row already sums to one, so it must not be softmaxed again.
    EXPECT_GT(result->meanConfidence, 0.85);
    EXPECT_LT(result->meanConfidence, 0.95);
}

TEST(OnnxDecode, RejectsACharsetMismatch)
{
    const OnnxModelPack pack = makePack({QString(), QStringLiteral("a")});
    const OnnxTensor output = logits({0}, 5);
    const auto result = OnnxOcrProvider::decodeOutput(output, pack);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::InvalidDocument);
}

TEST(OnnxDecode, HandlesAnEmptyOutput)
{
    const OnnxModelPack pack = makePack({QString(), QStringLiteral("a")});
    OnnxTensor output;
    output.shape = {1, 0, 2};
    const auto result = OnnxOcrProvider::decodeOutput(output, pack);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->isEmpty());
}

TEST(OnnxProvider, ReportsUnavailableWithoutAValidSession)
{
    OnnxModelPack pack = makePack({QString(), QStringLiteral("a")});
    auto session = std::make_unique<FakeSession>();
    session->valid = false;
    OnnxOcrProvider provider(pack, std::move(session));

    EXPECT_FALSE(provider.isAvailable());
    QImage image(10, 10, QImage::Format_RGB32);
    image.fill(Qt::white);
    const auto result = provider.recognize(image, OcrOptions{});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::ExternalToolUnavailable);
}

TEST(OnnxProvider, RecognizesThroughAnInjectedSession)
{
    OnnxModelPack pack = makePack({QString(), QStringLiteral("h"), QStringLiteral("i")});
    auto session = std::make_unique<FakeSession>();
    session->output = logits({1, 2}, 3);
    OnnxOcrProvider provider(pack, std::move(session));

    QImage image(10, 10, QImage::Format_RGB32);
    image.fill(Qt::white);
    const auto result = provider.recognize(image, OcrOptions{});
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_EQ(result->text, QStringLiteral("hi"));
}
