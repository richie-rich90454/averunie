#pragma once

#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

#include "core/errors/Result.h"
#include "processing/ocr/OcrEngine.h"

namespace averunie {

/// How the model's output tensor is turned into text.
enum class OnnxOutputMode
{
    /// [1, T, C] logits over a charset whose index `blankIndex` is the CTC blank.
    CtcGreedy,
    /// [1, T, C] logits with no blank and no repeat collapsing.
    Argmax
};

/// The on-disk contract of a recognition-only ONNX OCR model pack.
///
/// A pack is a directory containing:
///   model.onnx    the inference graph
///   charset.txt   one token per line, in output-class order; for CTC the
///                 blank token must be at `blankIndex` and is written [blank]
///   model.json    optional overrides:
///                 { "inputName": "input", "outputName": "output",
///                   "inputWidth": 320, "inputHeight": 32, "channels": 1,
///                   "mean": 0.5, "stddev": 0.5, "blankIndex": 0,
///                   "outputMode": "ctc" | "argmax" }
///
/// The contract is recognition-only: the pack does not perform layout
/// analysis. Word boxes are derived from the CTC time alignment, which is a
/// real property of the model output, not a guess; in Argmax mode no alignment
/// exists and word boxes stay empty.
struct OnnxModelPack
{
    QString directory;
    QString modelPath;
    QString inputName = QStringLiteral("input");
    QString outputName;
    QStringList charset;
    int inputWidth = 320;
    int inputHeight = 32;
    int channels = 1;
    double mean = 0.5;
    double stddev = 0.5;
    int blankIndex = 0;
    OnnxOutputMode outputMode = OnnxOutputMode::CtcGreedy;

    [[nodiscard]] static Result<OnnxModelPack> load(const QString &directory);
    [[nodiscard]] Status validate() const;
    [[nodiscard]] QString describe() const;
};

/// A tensor exchanged with the inference session.
struct OnnxTensor
{
    QVector<float> values;
    QVector<qint64> shape;
};

/// Injectable inference session, so preprocessing and decoding can be tested
/// without linking ONNX Runtime.
class OnnxInferenceSession
{
public:
    virtual ~OnnxInferenceSession() = default;
    [[nodiscard]] virtual bool isValid() const = 0;
    [[nodiscard]] virtual QString errorString() const = 0;
    [[nodiscard]] virtual Result<OnnxTensor> run(const OnnxTensor &input) = 0;
};

/// Secondary OCR provider backed by a recognition-only ONNX model pack.
class OnnxOcrProvider final : public OcrProvider
{
public:
    OnnxOcrProvider(OnnxModelPack pack, std::unique_ptr<OnnxInferenceSession> session);
    /// Lazy form: the runtime session is created on the first recognition.
    explicit OnnxOcrProvider(OnnxModelPack pack);

    [[nodiscard]] QString name() const override;
    [[nodiscard]] bool isAvailable() const override;
    [[nodiscard]] Result<OcrPageResult> recognize(const QImage &image,
                                                  const OcrOptions &options) override;

    /// Opens the model pack and an ONNX Runtime session when the runtime was
    /// compiled in. Without the runtime it returns ExternalToolUnavailable.
    [[nodiscard]] static Result<std::unique_ptr<OnnxOcrProvider>> createFromModelPack(
        const QString &directory);

    /// Opens a bare ONNX Runtime session for a model file. Exposed so the
    /// runtime adapter can be validated independently of the OCR contract.
    [[nodiscard]] static Result<std::unique_ptr<OnnxInferenceSession>> createSession(
        const QString &modelPath);

    /// Letterboxes the image to the model input, converts it to grayscale, and
    /// normalizes it into a [1, C, H, W] (or [1, H, W] for one channel) tensor.
    [[nodiscard]] static Result<OnnxTensor> preprocessImage(const QImage &image,
                                                            const OnnxModelPack &pack);

    /// Decodes a logits tensor into text, words, and confidence.
    [[nodiscard]] static Result<OcrPageResult> decodeOutput(const OnnxTensor &output,
                                                            const OnnxModelPack &pack);

private:
    OnnxModelPack m_pack;
    std::unique_ptr<OnnxInferenceSession> m_session;
};

} // namespace averunie
