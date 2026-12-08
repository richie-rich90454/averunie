#include "OnnxOcrProvider.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <numeric>

#ifdef AVERUNIE_HAVE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>

#include <optional>
#endif

namespace averunie {
namespace {

constexpr const char *kBlankToken = "[blank]";

QStringList readCharset(const QString &path)
{
    QStringList tokens;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return tokens;
    }
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    while (!stream.atEnd()) {
        QString line = stream.readLine();
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }
        if (line == QLatin1String(kBlankToken)) {
            tokens << QString();
        } else {
            tokens << line;
        }
    }
    return tokens;
}

void softmax(const float *values, int count, QVector<double> &probabilities)
{
    probabilities.resize(count);
    double maximum = -1e30;
    for (int index = 0; index < count; ++index) {
        maximum = std::max(maximum, static_cast<double>(values[index]));
    }
    double sum = 0.0;
    for (int index = 0; index < count; ++index) {
        const double value = std::exp(static_cast<double>(values[index]) - maximum);
        probabilities[index] = value;
        sum += value;
    }
    if (sum > 0.0) {
        for (int index = 0; index < count; ++index) {
            probabilities[index] /= sum;
        }
    }
}

#ifdef AVERUNIE_HAVE_ONNXRUNTIME

/// ONNX Runtime session adapter. One session is reused for every page.
class OrtInferenceSession final : public OnnxInferenceSession
{
public:
    explicit OrtInferenceSession(const QString &modelPath)
        : m_env(ORT_LOGGING_LEVEL_WARNING, "Averunie"), m_modelPath(modelPath.toStdWString())
    {
        try {
            Ort::SessionOptions options;
            options.SetIntraOpNumThreads(1);
            options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
            m_session.emplace(m_env, m_modelPath.c_str(), options);

            Ort::AllocatorWithDefaultOptions allocator;
            const auto inputName = m_session->GetInputNameAllocated(0, allocator);
            const auto outputName = m_session->GetOutputNameAllocated(0, allocator);
            m_inputName = inputName.get();
            m_outputName = outputName.get();
        } catch (const Ort::Exception &exception) {
            m_error = QString::fromUtf8(exception.what());
        }
    }

    [[nodiscard]] bool isValid() const override
    {
        return m_session.has_value() && !m_inputName.empty() && !m_outputName.empty();
    }

    [[nodiscard]] QString errorString() const override
    {
        return m_error.isEmpty() ? QStringLiteral("The ONNX session is not available.") : m_error;
    }

    [[nodiscard]] Result<OnnxTensor> run(const OnnxTensor &input) override
    {
        if (!isValid()) {
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("The ONNX OCR session is not available."), errorString());
        }
        try {
            QVector<float> values = input.values;
            const Ort::MemoryInfo memoryInfo =
                Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
            Ort::Value tensor = Ort::Value::CreateTensor<float>(
                memoryInfo, values.data(), static_cast<size_t>(values.size()),
                input.shape.constData(), static_cast<size_t>(input.shape.size()));
            const char *inputNames[] = {m_inputName.c_str()};
            const char *outputNames[] = {m_outputName.c_str()};
            auto outputs = m_session->Run(Ort::RunOptions{nullptr}, inputNames, &tensor, 1,
                                         outputNames, 1);
            if (outputs.empty() || !outputs[0].IsTensor()) {
                return fail(ErrorCode::General, QStringLiteral("The ONNX model returned no tensor"));
            }
            const auto info = outputs[0].GetTensorTypeAndShapeInfo();
            const std::vector<int64_t> shape = info.GetShape();
            const float *data = outputs[0].GetTensorData<float>();
            const size_t count = info.GetElementCount();

            OnnxTensor result;
            result.shape.reserve(static_cast<int>(shape.size()));
            for (const int64_t dimension : shape) {
                result.shape.append(dimension);
            }
            result.values.assign(data, data + count);
            return result;
        } catch (const Ort::Exception &exception) {
            return fail(ErrorCode::General, QStringLiteral("ONNX inference failed"),
                        QString::fromUtf8(exception.what()));
        }
    }

private:
    Ort::Env m_env;
    std::wstring m_modelPath;
    std::optional<Ort::Session> m_session;
    std::string m_inputName;
    std::string m_outputName;
    QString m_error;
};

#endif // AVERUNIE_HAVE_ONNXRUNTIME

} // namespace

Result<OnnxModelPack> OnnxModelPack::load(const QString &directory)
{
    OnnxModelPack pack;
    pack.directory = QFileInfo(directory).absoluteFilePath();
    pack.modelPath = QDir(pack.directory).filePath(QStringLiteral("model.onnx"));

    const QString charsetPath = QDir(pack.directory).filePath(QStringLiteral("charset.txt"));
    pack.charset = readCharset(charsetPath);

    const QString configPath = QDir(pack.directory).filePath(QStringLiteral("model.json"));
    QFile configFile(configPath);
    if (configFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QJsonDocument json = QJsonDocument::fromJson(configFile.readAll());
        if (!json.isObject()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The ONNX model configuration is not a JSON object"),
                        configPath);
        }
        const QJsonObject object = json.object();
        pack.inputName = object.value(QStringLiteral("inputName")).toString(pack.inputName);
        pack.outputName = object.value(QStringLiteral("outputName")).toString(pack.outputName);
        pack.inputWidth = object.value(QStringLiteral("inputWidth")).toInt(pack.inputWidth);
        pack.inputHeight = object.value(QStringLiteral("inputHeight")).toInt(pack.inputHeight);
        pack.channels = object.value(QStringLiteral("channels")).toInt(pack.channels);
        pack.mean = object.value(QStringLiteral("mean")).toDouble(pack.mean);
        pack.stddev = object.value(QStringLiteral("stddev")).toDouble(pack.stddev);
        pack.blankIndex = object.value(QStringLiteral("blankIndex")).toInt(pack.blankIndex);
        const QString mode = object.value(QStringLiteral("outputMode")).toString();
        if (mode == QStringLiteral("argmax")) {
            pack.outputMode = OnnxOutputMode::Argmax;
        }
    }

    if (auto status = pack.validate(); !status) {
        return std::unexpected(status.error());
    }
    return pack;
}

Status OnnxModelPack::validate() const
{
    if (directory.isEmpty() || !QFileInfo::exists(modelPath)) {
        return fail(ErrorCode::FileNotFound,
                    QStringLiteral("The ONNX OCR model was not found"), modelPath);
    }
    if (QFileInfo(modelPath).size() <= 0) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The ONNX OCR model is empty"),
                    modelPath);
    }
    if (charset.size() < 2) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The ONNX OCR charset needs at least a blank and one token"),
                    QStringLiteral("Provide charset.txt with one token per line."));
    }
    if (inputWidth < 8 || inputWidth > 8192 || inputHeight < 8 || inputHeight > 8192) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The ONNX OCR input size is out of range"));
    }
    if (channels != 1 && channels != 3) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The ONNX OCR model must use 1 or 3 channels"));
    }
    if (stddev <= 0.0) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The ONNX OCR normalization deviation must be positive"));
    }
    if (outputMode == OnnxOutputMode::CtcGreedy
        && (blankIndex < 0 || blankIndex >= charset.size())) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The ONNX OCR blank index is outside the charset"));
    }
    return {};
}

QString OnnxModelPack::describe() const
{
    return QStringLiteral("ONNX recognition model (%1x%2, %3 channel(s), %4 classes, %5)")
        .arg(inputWidth)
        .arg(inputHeight)
        .arg(channels)
        .arg(charset.size())
        .arg(outputMode == OnnxOutputMode::CtcGreedy ? QStringLiteral("CTC") : QStringLiteral("argmax"));
}

OnnxOcrProvider::OnnxOcrProvider(OnnxModelPack pack, std::unique_ptr<OnnxInferenceSession> session)
    : m_pack(std::move(pack)), m_session(std::move(session))
{
}

OnnxOcrProvider::OnnxOcrProvider(OnnxModelPack pack) : m_pack(std::move(pack)) {}

QString OnnxOcrProvider::name() const
{
    return QStringLiteral("ONNX Runtime");
}

bool OnnxOcrProvider::isAvailable() const
{
    if (m_session != nullptr) {
        return m_session->isValid();
    }
    // The model is only loaded on first use, so availability is a bounded
    // file check until then.
    return QFileInfo::exists(m_pack.modelPath);
}

Result<OcrPageResult> OnnxOcrProvider::recognize(const QImage &image, const OcrOptions &options)
{
    Q_UNUSED(options);
    if (m_session == nullptr) {
        auto session = createSession(m_pack.modelPath);
        if (!session) {
            return std::unexpected(session.error());
        }
        m_session = std::move(*session);
    }
    if (!isAvailable()) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("ONNX OCR is not available."),
                    m_session ? m_session->errorString() : QStringLiteral("No ONNX session."));
    }
    auto tensor = preprocessImage(image, m_pack);
    if (!tensor) {
        return std::unexpected(tensor.error());
    }
    auto output = m_session->run(*tensor);
    if (!output) {
        return std::unexpected(output.error());
    }
    return decodeOutput(*output, m_pack);
}

Result<std::unique_ptr<OnnxOcrProvider>> OnnxOcrProvider::createFromModelPack(
    const QString &directory)
{
    auto pack = OnnxModelPack::load(directory);
    if (!pack) {
        return std::unexpected(pack.error());
    }
#ifdef AVERUNIE_HAVE_ONNXRUNTIME
    // The session is created lazily on first recognition to keep idle memory
    // low; the pack itself is validated here.
    return std::make_unique<OnnxOcrProvider>(*pack);
#else
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("ONNX OCR is not available in this build."),
                QStringLiteral("This build was compiled without ONNX Runtime."));
#endif
}

Result<std::unique_ptr<OnnxInferenceSession>> OnnxOcrProvider::createSession(
    const QString &modelPath)
{
#ifdef AVERUNIE_HAVE_ONNXRUNTIME
    if (!QFileInfo::exists(modelPath)) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("The ONNX model was not found"),
                    modelPath);
    }
    auto session = std::make_unique<OrtInferenceSession>(modelPath);
    if (!session->isValid()) {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("The ONNX model could not be loaded"), session->errorString());
    }
    return std::unique_ptr<OnnxInferenceSession>(std::move(session));
#else
    Q_UNUSED(modelPath);
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("ONNX Runtime is not available in this build."));
#endif
}

Result<OnnxTensor> OnnxOcrProvider::preprocessImage(const QImage &image,
                                                    const OnnxModelPack &pack)
{
    if (image.isNull()) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("There is no page image to recognize."));
    }

    const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    QImage scaled = gray.scaledToHeight(pack.inputHeight, Qt::SmoothTransformation);
    if (scaled.width() > pack.inputWidth) {
        scaled = scaled.copy(0, 0, pack.inputWidth, pack.inputHeight);
    }
    QImage canvas(pack.inputWidth, pack.inputHeight, QImage::Format_Grayscale8);
    canvas.fill(255);
    {
        QPainter painter(&canvas);
        const int x = (pack.inputWidth - scaled.width()) / 2;
        painter.drawImage(x, 0, scaled);
    }

    OnnxTensor tensor;
    const int height = pack.inputHeight;
    const int width = pack.inputWidth;
    if (pack.channels == 1) {
        tensor.shape = {1, height, width};
    } else {
        tensor.shape = {1, 3, height, width};
    }
    tensor.values.resize(static_cast<int>(pack.channels) * height * width);
    for (int channel = 0; channel < pack.channels; ++channel) {
        for (int y = 0; y < height; ++y) {
            const uchar *row = canvas.constScanLine(y);
            for (int x = 0; x < width; ++x) {
                const double pixel = static_cast<double>(row[x]) / 255.0;
                tensor.values[channel * height * width + y * width + x] =
                    static_cast<float>((pixel - pack.mean) / pack.stddev);
            }
        }
    }
    return tensor;
}

Result<OcrPageResult> OnnxOcrProvider::decodeOutput(const OnnxTensor &output,
                                                    const OnnxModelPack &pack)
{
    int timesteps = 0;
    int classes = 0;
    if (output.shape.size() == 3) {
        timesteps = static_cast<int>(output.shape[1]);
        classes = static_cast<int>(output.shape[2]);
    } else if (output.shape.size() == 2) {
        timesteps = static_cast<int>(output.shape[0]);
        classes = static_cast<int>(output.shape[1]);
    } else {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The ONNX OCR output tensor has an unexpected shape"));
    }
    if (timesteps < 0 || classes != pack.charset.size()
        || output.values.size() < static_cast<qint64>(timesteps) * classes) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The ONNX OCR output does not match the charset"),
                    QStringLiteral("Tensor has %1 classes; charset has %2.")
                        .arg(classes).arg(pack.charset.size()));
    }

    struct Emitted
    {
        QChar character;
        int timestep = 0;
        double probability = 0.0;
    };
    QVector<Emitted> emitted;
    QVector<double> probabilities;
    int previous = -1;

    for (int t = 0; t < timesteps; ++t) {
        const float *row = output.values.constData() + static_cast<qint64>(t) * classes;
        // Some exports already end in softmax. Applying it twice would flatten
        // the confidence, so use the values directly when they are a
        // distribution.
        double rowSum = 0.0;
        bool nonNegative = true;
        for (int index = 0; index < classes; ++index) {
            rowSum += row[index];
            if (row[index] < 0.0f) {
                nonNegative = false;
            }
        }
        if (nonNegative && std::abs(rowSum - 1.0) < 0.02) {
            probabilities.resize(classes);
            for (int index = 0; index < classes; ++index) {
                probabilities[index] = row[index];
            }
        } else {
            softmax(row, classes, probabilities);
        }
        int best = 0;
        for (int index = 1; index < classes; ++index) {
            if (probabilities[index] > probabilities[best]) {
                best = index;
            }
        }
        const double confidence = probabilities[best];
        if (pack.outputMode == OnnxOutputMode::CtcGreedy) {
            if (best == pack.blankIndex || best == previous) {
                previous = best;
                continue;
            }
            previous = best;
        }
        const QString token = pack.charset.at(best);
        if (token.isEmpty()) {
            continue;
        }
        for (const QChar character : token) {
            emitted.append({character, t, confidence});
        }
    }

    OcrPageResult result;
    result.engineName = QStringLiteral("ONNX Runtime");

    QString text;
    for (const Emitted &entry : emitted) {
        text += entry.character;
    }
    result.text = text.trimmed();
    if (emitted.isEmpty()) {
        return result;
    }

    double confidenceSum = 0.0;
    for (const Emitted &entry : emitted) {
        confidenceSum += entry.probability;
    }
    result.meanConfidence = confidenceSum / emitted.size();

    OcrLine line;
    line.text = result.text;
    line.boundingBox = QRectF(0.0, 0.0, 1.0, 1.0);
    line.confidence = result.meanConfidence;

    // Group emitted characters into words, using the CTC timestep alignment
    // for the horizontal extents. No box is invented in Argmax mode.
    int wordStart = -1;
    for (int index = 0; index <= emitted.size(); ++index) {
        const bool separator = index == emitted.size() || emitted[index].character.isSpace();
        if (!separator && wordStart < 0) {
            wordStart = index;
        }
        if (separator && wordStart >= 0) {
            OcrWord word;
            for (int cursor = wordStart; cursor < index; ++cursor) {
                word.text += emitted[cursor].character;
            }
            double wordConfidence = 0.0;
            for (int cursor = wordStart; cursor < index; ++cursor) {
                wordConfidence += emitted[cursor].probability;
            }
            word.confidence = wordConfidence / (index - wordStart);
            if (pack.outputMode == OnnxOutputMode::CtcGreedy) {
                const int first = emitted[wordStart].timestep;
                const int last = emitted[index - 1].timestep;
                word.boundingBox = QRectF(static_cast<double>(first) / timesteps, 0.0,
                                          static_cast<double>(last - first + 1) / timesteps, 1.0);
            }
            line.words.append(word);
            result.words.append(word);
            wordStart = -1;
        }
    }
    result.lines.append(line);
    return result;
}

} // namespace averunie
