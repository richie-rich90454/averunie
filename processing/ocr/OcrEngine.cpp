#include "OcrEngine.h"

#include "ImagePreprocessor.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

#include "storage/filesystem/AppPaths.h"

#include <algorithm>
#include <memory>

#ifdef AVERUNIE_HAVE_TESSERACT
#include <tesseract/baseapi.h>
#include <leptonica/allheaders.h>
#endif

namespace averunie {
namespace {

#ifdef AVERUNIE_HAVE_TESSERACT

tesseract::PageSegMode pageSegModeFor(OcrMode mode)
{
    switch (mode) {
    case OcrMode::Fast:
        return tesseract::PSM_SINGLE_BLOCK;
    case OcrMode::Balanced:
    case OcrMode::Accuracy:
    default:
        return tesseract::PSM_AUTO;
    }
}

QRectF normalizedBox(int left, int top, int right, int bottom, int width, int height)
{
    if (width <= 0 || height <= 0) {
        return {};
    }
    const double x = std::clamp(static_cast<double>(left) / width, 0.0, 1.0);
    const double y = std::clamp(static_cast<double>(top) / height, 0.0, 1.0);
    const double boxWidth = std::clamp(static_cast<double>(right - left) / width, 0.0, 1.0 - x);
    const double boxHeight = std::clamp(static_cast<double>(bottom - top) / height, 0.0, 1.0 - y);
    return QRectF(x, y, boxWidth, boxHeight);
}

class TesseractProvider final : public OcrProvider
{
public:
    [[nodiscard]] QString name() const override { return QStringLiteral("Tesseract"); }

    [[nodiscard]] bool isAvailable() const override { return true; }

    Result<OcrPageResult> recognize(const QImage &image, const OcrOptions &options) override
    {
        if (image.isNull()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("There is no page image to recognize."));
        }

        QImage prepared = ImagePreprocessor::preprocess(image, options);
        if (prepared.isNull()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The page image could not be prepared for OCR."));
        }
        if (prepared.format() != QImage::Format_Grayscale8) {
            prepared = prepared.convertToFormat(QImage::Format_Grayscale8);
        }

        const QByteArray language =
            (options.language.isEmpty() ? QStringLiteral("eng") : options.language).toUtf8();

        // Tesseract looks for <datapath>/<language>.traineddata. An explicit
        // TESSDATA_PREFIX wins; otherwise use the portable model directory.
        QByteArray dataPath = qgetenv("TESSDATA_PREFIX");
        if (dataPath.isEmpty()) {
            QString modelRoot = AppPaths::modelDirectory();
            if (modelRoot.isEmpty()) {
                // The CLI does not initialize application paths; in a portable
                // layout the models still live beside the executable.
                modelRoot = QDir(QCoreApplication::applicationDirPath())
                                .filePath(QStringLiteral("models"));
            }
            const QString modelDirectory = QDir(modelRoot).filePath(QStringLiteral("tesseract"));
            if (QFileInfo::exists(modelDirectory)) {
                dataPath = modelDirectory.toUtf8();
            }
        }

        tesseract::TessBaseAPI api;
        if (api.Init(dataPath.isEmpty() ? nullptr : dataPath.constData(), language.constData(),
                     tesseract::OEM_DEFAULT) != 0) {
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("Tesseract could not be initialized."),
                        QStringLiteral("Check that the language data for \"%1\" is installed.")
                            .arg(QString::fromUtf8(language)));
        }

        api.SetPageSegMode(pageSegModeFor(options.mode));
        api.SetImage(prepared.constBits(), prepared.width(), prepared.height(), 1,
                     prepared.bytesPerLine());
        if (api.GetInputImage() == nullptr) {
            api.End();
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("Tesseract rejected the page image."));
        }

        if (api.Recognize(nullptr) != 0) {
            api.End();
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("Tesseract could not recognize the page image."));
        }

        OcrPageResult result;
        result.language = QString::fromUtf8(language);
        result.engineName = name();

        // The iterator is only valid after Recognize() has completed.
        std::unique_ptr<tesseract::ResultIterator> iterator(api.GetIterator());
        if (iterator) {
            OcrLine line;
            double lineConfidenceSum = 0.0;
            int lineWordCount = 0;

            auto flushLine = [&]() {
                if (line.words.isEmpty()) {
                    return;
                }
                line.confidence = lineWordCount > 0 ? lineConfidenceSum / lineWordCount : 0.0;
                result.lines.append(line);
                line = OcrLine{};
                lineConfidenceSum = 0.0;
                lineWordCount = 0;
            };

            do {
                if (iterator->IsAtBeginningOf(tesseract::RIL_TEXTLINE)) {
                    flushLine();
                }

                std::unique_ptr<char[]> wordText(
                    iterator->GetUTF8Text(tesseract::RIL_WORD));
                int left = 0;
                int top = 0;
                int right = 0;
                int bottom = 0;
                const bool hasBox =
                    iterator->BoundingBox(tesseract::RIL_WORD, &left, &top, &right, &bottom);
                const QString word =
                    wordText ? QString::fromUtf8(wordText.get()).trimmed() : QString{};
                const double confidence = std::clamp(
                    static_cast<double>(iterator->Confidence(tesseract::RIL_WORD)) / 100.0,
                    0.0, 1.0);

                if (!word.isEmpty()) {
                    OcrWord ocrWord;
                    ocrWord.text = word;
                    ocrWord.confidence = confidence;
                    if (hasBox) {
                        ocrWord.boundingBox = normalizedBox(left, top, right, bottom,
                                                            prepared.width(), prepared.height());
                        line.boundingBox = line.boundingBox.isNull()
                            ? ocrWord.boundingBox
                            : line.boundingBox.united(ocrWord.boundingBox);
                    }
                    if (!line.text.isEmpty()) {
                        line.text += QLatin1Char(' ');
                    }
                    line.text += word;
                    line.words.append(ocrWord);
                    lineConfidenceSum += confidence;
                    ++lineWordCount;
                    result.words.append(ocrWord);
                }

                if (iterator->IsAtFinalElement(tesseract::RIL_TEXTLINE, tesseract::RIL_WORD)) {
                    flushLine();
                }
            } while (iterator->Next(tesseract::RIL_WORD));
            flushLine();
        }

        std::unique_ptr<char[]> fullText(api.GetUTF8Text());
        if (fullText) {
            result.text = QString::fromUtf8(fullText.get());
        }

        double confidenceSum = 0.0;
        for (const OcrWord &word : result.words) {
            confidenceSum += word.confidence;
        }
        result.meanConfidence =
            result.words.isEmpty() ? 0.0 : confidenceSum / result.words.size();

        api.End();
        return result;
    }
};

#endif // AVERUNIE_HAVE_TESSERACT

#ifdef AVERUNIE_HAVE_ONNXRUNTIME

class OnnxProvider final : public OcrProvider
{
public:
    [[nodiscard]] QString name() const override { return QStringLiteral("ONNX Runtime"); }

    // Neural OCR needs a versioned model pack. None is configured yet, so the
    // provider reports itself unavailable instead of guessing at text.
    [[nodiscard]] bool isAvailable() const override { return false; }

    Result<OcrPageResult> recognize(const QImage &, const OcrOptions &) override
    {
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("ONNX OCR is not available."),
                    QStringLiteral("No ONNX OCR model pack is installed."));
    }
};

#endif // AVERUNIE_HAVE_ONNXRUNTIME

} // namespace

OcrEngine::OcrEngine()
{
#ifdef AVERUNIE_HAVE_TESSERACT
    m_providers.push_back(std::make_unique<TesseractProvider>());
#endif
#ifdef AVERUNIE_HAVE_ONNXRUNTIME
    m_providers.push_back(std::make_unique<OnnxProvider>());
#endif
}

OcrEngine::~OcrEngine() = default;

OcrProvider *OcrEngine::selectProvider(OcrEngineKind kind) const
{
    auto byName = [this](const QString &engineName) -> OcrProvider * {
        for (const auto &provider : m_providers) {
            if (provider->name() == engineName) {
                return provider.get();
            }
        }
        return nullptr;
    };

    switch (kind) {
    case OcrEngineKind::Tesseract:
        return byName(QStringLiteral("Tesseract"));
    case OcrEngineKind::Onnx:
        return byName(QStringLiteral("ONNX Runtime"));
    case OcrEngineKind::Automatic:
    default:
        // Prefer Tesseract on the CPU when it is available.
        if (OcrProvider *tesseract = byName(QStringLiteral("Tesseract"));
            tesseract != nullptr && tesseract->isAvailable()) {
            return tesseract;
        }
        if (OcrProvider *onnx = byName(QStringLiteral("ONNX Runtime"));
            onnx != nullptr && onnx->isAvailable()) {
            return onnx;
        }
        return nullptr;
    }
}

bool OcrEngine::isAvailable(OcrEngineKind kind) const
{
    if (kind == OcrEngineKind::Automatic) {
        return std::any_of(m_providers.begin(), m_providers.end(),
                           [](const std::unique_ptr<OcrProvider> &provider) {
                               return provider->isAvailable();
                           });
    }
    const OcrProvider *provider = selectProvider(kind);
    return provider != nullptr && provider->isAvailable();
}

QStringList OcrEngine::availableProviderNames() const
{
    QStringList names;
    for (const auto &provider : m_providers) {
        if (provider->isAvailable()) {
            names.append(provider->name());
        }
    }
    return names;
}

QString OcrEngine::unavailableReason() const
{
    if (isAvailable()) {
        return {};
    }
    return QStringLiteral("No OCR engine is available. Install Tesseract with language data, "
                          "or provide an ONNX OCR model pack.");
}

Result<OcrPageResult> OcrEngine::recognize(const QImage &image, const OcrOptions &options)
{
    OcrProvider *provider = selectProvider(options.engine);
    if (provider == nullptr || !provider->isAvailable()) {
        QString requested = QStringLiteral("No OCR engine");
        if (options.engine == OcrEngineKind::Tesseract) {
            requested = QStringLiteral("Tesseract");
        } else if (options.engine == OcrEngineKind::Onnx) {
            requested = QStringLiteral("ONNX Runtime");
        }
        const QString detail = unavailableReason().isEmpty()
            ? QStringLiteral("%1 is not available.").arg(requested)
            : unavailableReason();
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("OCR is not available."), detail);
    }
    return provider->recognize(image, options);
}

} // namespace averunie
