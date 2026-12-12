#include "OcrEngine.h"

#include "ImagePreprocessor.h"
#include "LayoutAnalysis.h"
#include "OnnxOcrProvider.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QPair>
#include <QPoint>
#include <QPointF>

#include "storage/filesystem/AppPaths.h"

#include <algorithm>
#include <memory>

#ifdef AVERUNIE_HAVE_TESSERACT
#include <tesseract/baseapi.h>
#include <leptonica/allheaders.h>
#endif

namespace averunie {
namespace {

/// Maps a box recognized on the upright image back to the caller's page.
///
/// The orientation estimate is the clockwise rotation r applied to make the
/// page upright, so the recognized boxes are normalized to that rotated
/// image. Undoing a clockwise rotation r maps an upright point (u, v) to the
/// original page:
///   r=90:  (v, 1 - u)
///   r=180: (1 - u, 1 - v)
///   r=270: (1 - v, u)
/// These are the exact inverses of the forward maps (u, v) = (1 - y, x),
/// (1 - x, 1 - y), (y, 1 - x) for a point (x, y) on the original page.
/// Checked with the asymmetric rectangle (0.1, 0.2)-(0.2, 0.5): at r=90 it
/// becomes (0.5, 0.1)-(0.8, 0.2) upright and maps back exactly. Because 90 and
/// 270 exchange the axes, the box width and height swap there as well.
QRectF remapBoxToOriginal(const QRectF &box, int clockwiseDegrees)
{
    if (box.isNull()) {
        return box;
    }
    auto mapPoint = [clockwiseDegrees](const QPointF &point) -> QPointF {
        switch (clockwiseDegrees) {
        case 90:
            return QPointF(point.y(), 1.0 - point.x());
        case 180:
            return QPointF(1.0 - point.x(), 1.0 - point.y());
        case 270:
            return QPointF(1.0 - point.y(), point.x());
        default:
            return point;
        }
    };
    const QPointF first = mapPoint(box.topLeft());
    const QPointF second = mapPoint(box.bottomRight());
    return QRectF(QPointF(std::min(first.x(), second.x()), std::min(first.y(), second.y())),
                  QPointF(std::max(first.x(), second.x()), std::max(first.y(), second.y())));
}

#ifdef AVERUNIE_HAVE_TESSERACT

QByteArray resolveTessdataPath()
{
    // Tesseract looks for <datapath>/<language>.traineddata. An explicit
    // TESSDATA_PREFIX wins; otherwise use the portable model directory.
    QByteArray dataPath = qgetenv("TESSDATA_PREFIX");
    if (!dataPath.isEmpty()) {
        return dataPath;
    }
    QString modelRoot = AppPaths::modelDirectory();
    if (modelRoot.isEmpty()) {
        // The CLI does not initialize application paths; in a portable layout
        // the models still live beside the executable.
        modelRoot = QDir(QCoreApplication::applicationDirPath())
                        .filePath(QStringLiteral("models"));
    }
    const QString modelDirectory = QDir(modelRoot).filePath(QStringLiteral("tesseract"));
    if (QFileInfo::exists(modelDirectory)) {
        return modelDirectory.toUtf8();
    }
    return {};
}

/// Orientation and script detection through Tesseract's osd model. The
/// returned degrees are the clockwise rotation that makes the page upright.
ImagePreprocessor::OrientationEstimate detectWithOsd(const QImage &image,
                                                     const QByteArray &dataPath)
{
    ImagePreprocessor::OrientationEstimate estimate;
    QImage sample = ImagePreprocessor::toGrayscale(image);
    if (sample.isNull()) {
        return estimate;
    }
    constexpr int maxSample = 1200;
    if (std::max(sample.width(), sample.height()) > maxSample) {
        sample = sample.scaled(maxSample, maxSample, Qt::KeepAspectRatio,
                               Qt::SmoothTransformation);
    }
    if (std::min(sample.width(), sample.height()) < 32) {
        return estimate;
    }

    tesseract::TessBaseAPI osd;
    if (osd.Init(dataPath.isEmpty() ? nullptr : dataPath.constData(), "osd",
                 tesseract::OEM_DEFAULT)
        != 0) {
        return estimate;
    }
    osd.SetPageSegMode(tesseract::PSM_OSD_ONLY);
    osd.SetImage(sample.constBits(), sample.width(), sample.height(), 1,
                 sample.bytesPerLine());

    int orientation = 0;
    float orientationConfidence = 0.0f;
    const char *scriptName = nullptr;
    float scriptConfidence = 0.0f;
    if (osd.DetectOrientationScript(&orientation, &orientationConfidence, &scriptName,
                                   &scriptConfidence)) {
        orientation = ((orientation % 360) + 360) % 360;
        if (orientation % 90 == 0) {
            // Tesseract reports how far the text is rotated clockwise from
            // upright; the estimate stores the clockwise rotation that makes
            // the page upright, which is the opposite direction.
            estimate.degrees = (360 - orientation) % 360;
            // Tesseract documents 15.0 as reasonably confident.
            estimate.confidence =
                std::clamp(static_cast<double>(orientationConfidence) / 30.0, 0.0, 1.0);
        }
    }
    osd.End();
    return estimate;
}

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

/// Tile spans along one axis: `tileSize` wide, overlapping by `overlap`, with
/// the last tile clipped at the edge.
QVector<QPair<int, int>> axisTiles(int dimension, int tileSize, int overlap)
{
    QVector<QPair<int, int>> spans;
    if (dimension <= 0) {
        return spans;
    }
    int start = 0;
    while (true) {
        const int end = std::min(start + tileSize, dimension);
        spans.append({start, end});
        if (end >= dimension) {
            break;
        }
        start = end - overlap;
    }
    return spans;
}

/// Keeps one word per place on the page: a word whose normalized center lies
/// within tolerance of an accepted center is the same word seen again in the
/// overlap of two tiles.
class CenterDeduper
{
public:
    [[nodiscard]] bool contains(const QPointF &center) const
    {
        const Cell cell = cellFor(center);
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                const auto it = m_cells.constFind(Cell{cell.first + dx, cell.second + dy});
                if (it == m_cells.constEnd()) {
                    continue;
                }
                for (const QPointF &seen : *it) {
                    if (std::abs(seen.x() - center.x()) <= kTolerance
                        && std::abs(seen.y() - center.y()) <= kTolerance) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    void add(const QPointF &center) { m_cells[cellFor(center)].append(center); }

private:
    using Cell = QPair<int, int>;
    static constexpr double kCellSize = 0.02;
    static constexpr double kTolerance = 0.005;

    static Cell cellFor(const QPointF &point)
    {
        return {static_cast<int>(std::floor(point.x() / kCellSize)),
                static_cast<int>(std::floor(point.y() / kCellSize))};
    }

    QHash<Cell, QVector<QPointF>> m_cells;
};

/// Recognizes one image region with an initialized API. Boxes are normalized
/// to the full page, with `origin` as the region's top-left corner.
Status recognizeRegion(tesseract::TessBaseAPI &api, const QImage &region,
                       const QPoint &origin, const QSize &pageSize, OcrMode mode,
                       QVector<OcrWord> &words, QVector<OcrLine> &lines)
{
    api.SetPageSegMode(pageSegModeFor(mode));
    api.SetImage(region.constBits(), region.width(), region.height(), 1, region.bytesPerLine());
    if (api.GetInputImage() == nullptr) {
        return std::unexpected(Error{ErrorCode::InvalidDocument,
                                     QStringLiteral("Tesseract rejected the page image."), {}});
    }
    if (api.Recognize(nullptr) != 0) {
        return std::unexpected(
            Error{ErrorCode::InvalidDocument,
                  QStringLiteral("Tesseract could not recognize the page image."), {}});
    }

    // The iterator is only valid after Recognize() has completed.
    std::unique_ptr<tesseract::ResultIterator> iterator(api.GetIterator());
    if (!iterator) {
        return {};
    }

    OcrLine line;
    double lineConfidenceSum = 0.0;
    int lineWordCount = 0;

    auto flushLine = [&]() {
        if (line.words.isEmpty()) {
            return;
        }
        line.confidence = lineWordCount > 0 ? lineConfidenceSum / lineWordCount : 0.0;
        lines.append(line);
        line = OcrLine{};
        lineConfidenceSum = 0.0;
        lineWordCount = 0;
    };

    do {
        if (iterator->IsAtBeginningOf(tesseract::RIL_TEXTLINE)) {
            flushLine();
        }

        std::unique_ptr<char[]> wordText(iterator->GetUTF8Text(tesseract::RIL_WORD));
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;
        const bool hasBox =
            iterator->BoundingBox(tesseract::RIL_WORD, &left, &top, &right, &bottom);
        const QString word =
            wordText ? QString::fromUtf8(wordText.get()).trimmed() : QString{};
        const double confidence = std::clamp(
            static_cast<double>(iterator->Confidence(tesseract::RIL_WORD)) / 100.0, 0.0, 1.0);

        if (!word.isEmpty()) {
            OcrWord ocrWord;
            ocrWord.text = word;
            ocrWord.confidence = confidence;
            if (hasBox) {
                ocrWord.boundingBox =
                    normalizedBox(left + origin.x(), top + origin.y(), right + origin.x(),
                                  bottom + origin.y(), pageSize.width(), pageSize.height());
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
            words.append(ocrWord);
        }

        if (iterator->IsAtFinalElement(tesseract::RIL_TEXTLINE, tesseract::RIL_WORD)) {
            flushLine();
        }
    } while (iterator->Next(tesseract::RIL_WORD));
    flushLine();
    return {};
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

        OcrOptions preprocessOptions = options;
        // Cropping shifts the coordinate space of every recognized box. Keep
        // it off during recognition so boxes stay normalized to the page the
        // caller supplied; cropping remains available through the
        // ImagePreprocessor API for callers that want the cropped image.
        preprocessOptions.preprocessCrop = false;
        QImage prepared = ImagePreprocessor::preprocess(image, preprocessOptions);
        if (prepared.isNull()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The page image could not be prepared for OCR."));
        }
        if (prepared.format() != QImage::Format_Grayscale8) {
            prepared = prepared.convertToFormat(QImage::Format_Grayscale8);
        }

        const QByteArray language =
            (options.language.isEmpty() ? QStringLiteral("eng") : options.language).toUtf8();
        const QByteArray dataPath = resolveTessdataPath();

        tesseract::TessBaseAPI api;
        if (api.Init(dataPath.isEmpty() ? nullptr : dataPath.constData(), language.constData(),
                     tesseract::OEM_DEFAULT) != 0) {
            return fail(ErrorCode::ExternalToolUnavailable,
                        QStringLiteral("Tesseract could not be initialized."),
                        QStringLiteral("Check that the language data for \"%1\" is installed.")
                            .arg(QString::fromUtf8(language)));
        }

        OcrPageResult result;
        result.language = QString::fromUtf8(language);
        result.engineName = name();

        const int threshold = options.tileThresholdDimension;
        const bool tiled =
            threshold > 0
            && (prepared.width() > threshold || prepared.height() > threshold);

        if (!tiled) {
            // Normal pages keep the single-pass path: one Recognize over the
            // whole page, with Tesseract's own reading-order text.
            const Status status =
                recognizeRegion(api, prepared, QPoint(0, 0), prepared.size(), options.mode,
                                result.words, result.lines);
            if (!status) {
                api.End();
                return std::unexpected(status.error());
            }
            std::unique_ptr<char[]> fullText(api.GetUTF8Text());
            if (fullText) {
                result.text = QString::fromUtf8(fullText.get());
            }
        } else {
            const int tileSize = std::max(2, threshold / 2);
            const int overlap = std::clamp(options.tileOverlap, 0, tileSize - 1);
            const QVector<QPair<int, int>> columns =
                axisTiles(prepared.width(), tileSize, overlap);
            const QVector<QPair<int, int>> rows =
                axisTiles(prepared.height(), tileSize, overlap);
            const qint64 tileCount =
                static_cast<qint64>(columns.size()) * static_cast<qint64>(rows.size());
            constexpr qint64 maxTiles = 64;
            if (tileCount > maxTiles) {
                api.End();
                return fail(ErrorCode::ResourceLimit,
                            QStringLiteral("Recognizing this page needs %1 tiles, above the "
                                           "%2 tile limit.")
                                .arg(tileCount)
                                .arg(maxTiles),
                            QStringLiteral("Raise tileThresholdDimension or lower the page "
                                           "resolution."));
            }

            CenterDeduper deduper;
            for (const QPair<int, int> &row : rows) {
                for (const QPair<int, int> &column : columns) {
                    const QRect tileRect(column.first, row.first,
                                         column.second - column.first,
                                         row.second - row.first);
                    QVector<OcrWord> tileWords;
                    QVector<OcrLine> tileLines;
                    const Status status =
                        recognizeRegion(api, prepared.copy(tileRect), tileRect.topLeft(),
                                        prepared.size(), options.mode, tileWords, tileLines);
                    if (!status) {
                        api.End();
                        return std::unexpected(status.error());
                    }

                    for (const OcrLine &tileLine : tileLines) {
                        OcrLine kept;
                        double confidenceSum = 0.0;
                        for (const OcrWord &word : tileLine.words) {
                            // The overlap makes a word visible to two tiles;
                            // its center decides which copy is kept.
                            if (deduper.contains(word.boundingBox.center())) {
                                continue;
                            }
                            deduper.add(word.boundingBox.center());
                            kept.words.append(word);
                            result.words.append(word);
                            kept.boundingBox = kept.boundingBox.isNull()
                                ? word.boundingBox
                                : kept.boundingBox.united(word.boundingBox);
                            if (!kept.text.isEmpty()) {
                                kept.text += QLatin1Char(' ');
                            }
                            kept.text += word.text;
                            confidenceSum += word.confidence;
                        }
                        if (kept.words.isEmpty()) {
                            continue;
                        }
                        kept.confidence = confidenceSum / kept.words.size();
                        result.lines.append(kept);
                    }
                }
            }

            std::sort(result.lines.begin(), result.lines.end(),
                      [](const OcrLine &a, const OcrLine &b) {
                          if (a.boundingBox.top() != b.boundingBox.top()) {
                              return a.boundingBox.top() < b.boundingBox.top();
                          }
                          return a.boundingBox.left() < b.boundingBox.left();
                      });

            // Assemble the page text in reading order from the merged words.
            const QSizeF pageSize(prepared.width(), prepared.height());
            if (auto blocks = LayoutAnalysis::analyze(result, pageSize); blocks) {
                result.blocks = *blocks;
                QStringList readingOrder;
                for (const Block &block : result.blocks) {
                    readingOrder.append(block.text);
                }
                result.text = readingOrder.join(QLatin1Char('\n'));
            } else {
                QStringList fallback;
                for (const OcrLine &line : result.lines) {
                    fallback.append(line.text);
                }
                result.text = fallback.join(QLatin1Char('\n'));
            }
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

} // namespace

OcrEngine::OcrEngine()
{
#ifdef AVERUNIE_HAVE_TESSERACT
    m_providers.push_back(std::make_unique<TesseractProvider>());
#endif
#ifdef AVERUNIE_HAVE_ONNXRUNTIME
    QString modelRoot = AppPaths::modelDirectory();
    if (modelRoot.isEmpty()) {
        // The CLI does not always initialize application paths; in a portable
        // layout the models live beside the executable.
        modelRoot = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("models"));
    }
    const QString onnxDirectory = QDir(modelRoot).filePath(QStringLiteral("onnx/default"));
    if (auto provider = OnnxOcrProvider::createFromModelPack(onnxDirectory); provider) {
        m_providers.push_back(std::move(*provider));
    } else {
        qInfo() << "ONNX OCR provider is unavailable:" << provider.error().toString();
    }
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

    constexpr double minimumOrientationConfidence = 0.5;

    ImagePreprocessor::OrientationEstimate orientation;
    if (options.correctOrientation && !image.isNull()) {
#ifdef AVERUNIE_HAVE_TESSERACT
        orientation = detectWithOsd(image, resolveTessdataPath());
#endif
        // OSD is preferred whenever it produced a confident estimate. Without
        // the osd model the deterministic heuristic takes over.
        if (orientation.confidence < minimumOrientationConfidence) {
            const ImagePreprocessor::OrientationEstimate heuristic =
                ImagePreprocessor::detectOrientation(image);
            if (heuristic.confidence > orientation.confidence) {
                orientation = heuristic;
            }
        }
    }

    const bool orientationConfident =
        orientation.confidence >= minimumOrientationConfidence;
    QImage input = image;
    if (orientationConfident && orientation.degrees % 90 == 0
        && orientation.degrees != 0) {
        input = ImagePreprocessor::rotate(image, orientation.degrees);
    }

    auto result = provider->recognize(input, options);
    if (result) {
        const bool orientationApplied =
            orientationConfident && orientation.degrees % 90 == 0
            && orientation.degrees != 0;

        // Reconstruct reading order in the upright space first: logical order
        // follows how the text reads, not how the rotated page is laid out.
        // The geometry is mapped back to the caller's page afterwards.
        if (result->blocks.isEmpty()) {
            const QSizeF uprightSize(input.width(), input.height());
            if (auto blocks = LayoutAnalysis::analyze(*result, uprightSize); blocks) {
                result->blocks = *blocks;
            }
        }

        if (orientationApplied) {
            auto remapSource = [&](const QRectF &rect) {
                if (rect.isNull()) {
                    return rect;
                }
                const QRectF normalized(
                    rect.x() / input.width(), rect.y() / input.height(),
                    rect.width() / input.width(), rect.height() / input.height());
                const QRectF mapped = remapBoxToOriginal(normalized, orientation.degrees);
                return QRectF(mapped.x() * image.width(), mapped.y() * image.height(),
                              mapped.width() * image.width(), mapped.height() * image.height());
            };
            for (OcrWord &word : result->words) {
                word.boundingBox = remapBoxToOriginal(word.boundingBox, orientation.degrees);
            }
            for (OcrLine &line : result->lines) {
                line.boundingBox = remapBoxToOriginal(line.boundingBox, orientation.degrees);
                for (OcrWord &word : line.words) {
                    word.boundingBox = remapBoxToOriginal(word.boundingBox, orientation.degrees);
                }
            }
            for (Block &block : result->blocks) {
                block.bounds.normalized =
                    remapBoxToOriginal(block.bounds.normalized, orientation.degrees);
                block.bounds.source = remapSource(block.bounds.source);
                for (TextSpan &span : block.spans) {
                    span.bounds.normalized =
                        remapBoxToOriginal(span.bounds.normalized, orientation.degrees);
                    span.bounds.source = remapSource(span.bounds.source);
                }
            }
        }
        result->orientationDegrees = orientationConfident ? orientation.degrees : 0;
        result->orientationConfidence = orientation.confidence;
    }
    return result;
}

} // namespace averunie
