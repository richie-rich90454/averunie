#include <gtest/gtest.h>

#include <QFile>
#include <QImage>
#include <QString>
#include <QTemporaryDir>

#include <iostream>

#include <onnx/onnx_pb.h>

#include "processing/ocr/OnnxOcrProvider.h"

using namespace averunie;

namespace {

/// Writes a tiny Identity model whose input and output are [1, 4, 5] floats.
QString writeIdentityModel(const QString &directory)
{
    onnx::ModelProto model;
    model.set_ir_version(onnx::IR_VERSION);
    model.set_producer_name(QStringLiteral("Averunie tests").toStdString());
    auto *opset = model.add_opset_import();
    opset->set_domain("");
    opset->set_version(13);

    onnx::GraphProto *graph = model.mutable_graph();
    graph->set_name("identity_graph");

    auto addValue = [](onnx::ValueInfoProto *value, const char *name,
                       std::initializer_list<qint64> dimensions) {
        value->set_name(name);
        onnx::TypeProto *type = value->mutable_type();
        onnx::TensorProto::DataType typeValue = onnx::TensorProto::FLOAT;
        type->mutable_tensor_type()->set_elem_type(typeValue);
        onnx::TensorShapeProto *shape = type->mutable_tensor_type()->mutable_shape();
        for (const qint64 dimension : dimensions) {
            shape->add_dim()->set_dim_value(dimension);
        }
    };
    addValue(graph->add_input(), "input", {1, 4, 5});
    addValue(graph->add_output(), "output", {1, 4, 5});

    onnx::NodeProto *node = graph->add_node();
    node->set_op_type("Identity");
    node->add_input("input");
    node->add_output("output");

    std::string serialized;
    if (!model.SerializeToString(&serialized)) {
        return {};
    }
    const QString path = directory + QStringLiteral("/identity.onnx");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return {};
    }
    file.write(serialized.data(), static_cast<qint64>(serialized.size()));
    return path;
}

OnnxTensor dominantLogits(const QVector<int> &classes, int count)
{
    OnnxTensor tensor;
    tensor.shape = {1, classes.size(), count};
    tensor.values.resize(classes.size() * count, 0.0f);
    for (int step = 0; step < classes.size(); ++step) {
        tensor.values[step * count + classes[step]] = 8.0f;
    }
    return tensor;
}

} // namespace

TEST(OnnxRuntimeSession, LoadsAndRunsASyntheticModel)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString modelPath = writeIdentityModel(directory.path());
    ASSERT_FALSE(modelPath.isEmpty());

    const auto session = OnnxOcrProvider::createSession(modelPath);
    ASSERT_TRUE(session.has_value()) << session.error().toString().toStdString();
    ASSERT_TRUE((*session)->isValid()) << (*session)->errorString().toStdString();

    const OnnxTensor input = dominantLogits({1, 2, 4, 0}, 5);
    const auto first = (*session)->run(input);
    ASSERT_TRUE(first.has_value()) << first.error().toString().toStdString();
    EXPECT_EQ(first->shape, input.shape);
    ASSERT_EQ(first->values.size(), input.values.size());
    for (int index = 0; index < input.values.size(); ++index) {
        EXPECT_FLOAT_EQ(first->values.at(index), input.values.at(index));
    }

    // The same session is reusable for the next page.
    const auto second = (*session)->run(input);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->values, first->values);
}

TEST(OnnxRuntimeSession, DecodesRealModelOutputThroughTheProviderContract)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString modelPath = writeIdentityModel(directory.path());
    ASSERT_FALSE(modelPath.isEmpty());

    const auto session = OnnxOcrProvider::createSession(modelPath);
    ASSERT_TRUE(session.has_value()) << session.error().toString().toStdString();
    const auto output = (*session)->run(dominantLogits({1, 2, 4, 0}, 5));
    ASSERT_TRUE(output.has_value());

    OnnxModelPack pack;
    pack.charset = {QString(), QStringLiteral("a"), QStringLiteral("b"),
                    QStringLiteral("c"), QStringLiteral(" ")};
    pack.blankIndex = 0;
    const auto decoded = OnnxOcrProvider::decodeOutput(*output, pack);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().toString().toStdString();
    EXPECT_EQ(decoded->text, QStringLiteral("ab"));
    EXPECT_EQ(decoded->words.size(), 1);
}

TEST(OnnxRuntimeSession, RejectsAMissingModel)
{
    const auto session = OnnxOcrProvider::createSession(
        QStringLiteral("does-not-exist/model.onnx"));
    EXPECT_FALSE(session.has_value());
    EXPECT_EQ(session.error().code, ErrorCode::FileNotFound);
}

TEST(OnnxRuntimeSession, RecognizesWithAnInstalledModelPack)
{
    const QString packDirectory = qEnvironmentVariable("AVERUNIE_ONNX_MODEL_PACK");
    const QString imagePath = qEnvironmentVariable("AVERUNIE_ONNX_TEST_IMAGE");
    if (packDirectory.isEmpty() || imagePath.isEmpty()) {
        GTEST_SKIP() << "Set AVERUNIE_ONNX_MODEL_PACK and AVERUNIE_ONNX_TEST_IMAGE to run "
                        "against a real recognition model.";
    }

    const QImage image(imagePath);
    ASSERT_FALSE(image.isNull()) << imagePath.toStdString();

    auto provider = OnnxOcrProvider::createFromModelPack(packDirectory);
    ASSERT_TRUE(provider.has_value()) << provider.error().toString().toStdString();

    const auto result = (*provider)->recognize(image, OcrOptions{});
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    std::cout << "ONNX recognized: '" << result->text.toStdString() << "' confidence "
              << result->meanConfidence << " words " << result->words.size() << std::endl;
    EXPECT_FALSE(result->text.trimmed().isEmpty());
}
