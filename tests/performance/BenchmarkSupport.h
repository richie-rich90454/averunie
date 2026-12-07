#pragma once

#include <QColor>
#include <QDateTime>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QSysInfo>
#include <QtGlobal>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

#include "core/domain/DocumentModel.h"

namespace averunie::benchmark {

using Clock = std::chrono::steady_clock;

inline double millisecondsSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

inline double median(std::vector<double> samples)
{
    if (samples.empty()) {
        return 0.0;
    }
    std::sort(samples.begin(), samples.end());
    const std::size_t middle = samples.size() / 2;
    if (samples.size() % 2 == 0) {
        return (samples[middle - 1] + samples[middle]) / 2.0;
    }
    return samples[middle];
}

inline QString machineDescription()
{
    QStringList parts;
    parts << QSysInfo::machineHostName();
    parts << QStringLiteral("%1 %2").arg(QSysInfo::productType(), QSysInfo::productVersion());
    parts << QSysInfo::currentCpuArchitecture();
    const QString processor = qEnvironmentVariable("PROCESSOR_IDENTIFIER");
    if (!processor.isEmpty()) {
        parts << processor;
    }
    parts << QStringLiteral("Qt %1").arg(QString::fromLatin1(qVersion()));
    return parts.join(QStringLiteral("; "));
}

inline QString jsonString(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    escaped.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    escaped.replace(QLatin1Char('\r'), QStringLiteral("\\r"));
    escaped.replace(QLatin1Char('\t'), QStringLiteral("\\t"));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

/// One reported number. `integer` keeps counters free of a decimal part.
struct Measurement
{
    QString name;
    QString metric;
    double value = 0.0;
    QString unit;
    bool integer = false;
};

inline void printMeasurements(const QString &title, const std::vector<Measurement> &measurements)
{
    std::printf("%s\n", qPrintable(title));
    std::printf("Machine: %s\n\n", qPrintable(machineDescription()));
    std::printf("%-40s %-22s %14s %-8s\n", "Benchmark", "Metric", "Value", "Unit");
    std::printf("%s\n", qPrintable(QString(88, QLatin1Char('-'))));
    for (const Measurement &measurement : measurements) {
        const QString value = measurement.integer
            ? QString::number(static_cast<qulonglong>(measurement.value))
            : QString::number(measurement.value, 'f', 3);
        std::printf("%-40s %-22s %14s %-8s\n",
                    qPrintable(measurement.name),
                    qPrintable(measurement.metric),
                    qPrintable(value),
                    qPrintable(measurement.unit));
    }
    std::printf("\n");
}

inline void printJson(const QString &benchmark, const std::vector<Measurement> &measurements)
{
    std::printf("{\n");
    std::printf("  \"benchmark\": %s,\n", qPrintable(jsonString(benchmark)));
    std::printf("  \"machine\": %s,\n", qPrintable(jsonString(machineDescription())));
    std::printf("  \"timestamp\": %s,\n",
                qPrintable(jsonString(QDateTime::currentDateTimeUtc().toString(Qt::ISODate))));
    std::printf("  \"measurements\": [\n");
    for (std::size_t index = 0; index < measurements.size(); ++index) {
        const Measurement &measurement = measurements[index];
        std::printf("    { \"name\": %s, \"metric\": %s, \"value\": %s, \"unit\": %s }%s\n",
                    qPrintable(jsonString(measurement.name)),
                    qPrintable(jsonString(measurement.metric)),
                    qPrintable(QString::number(measurement.value, 'g', 10)),
                    qPrintable(jsonString(measurement.unit)),
                    index + 1 < measurements.size() ? "," : "");
    }
    std::printf("  ]\n}\n");
}

/// Builds a deterministic in-memory document. The content is realistic in
/// shape but never touches the filesystem, so construction cost is pure model
/// allocation.
inline Document makeSyntheticDocument(int pageCount, int blocksPerPage = 8, int spansPerBlock = 4)
{
    Document document;
    document.id = 1;
    document.sourcePath = QStringLiteral("synthetic://benchmark");
    document.displayName = QStringLiteral("Synthetic benchmark document");
    document.format = QStringLiteral("pdf");
    document.mimeType = QStringLiteral("application/pdf");
    document.metadata.title = document.displayName;
    document.metadata.pageCount = pageCount;
    document.producerAdapter = QStringLiteral("benchmark");

    document.pages.reserve(pageCount);
    ObjectId nextId = 1;
    for (int pageIndex = 0; pageIndex < pageCount; ++pageIndex) {
        Page page;
        page.id = nextId++;
        page.index = pageIndex;
        page.blocks.reserve(blocksPerPage);
        QString pageText;
        for (int blockIndex = 0; blockIndex < blocksPerPage; ++blockIndex) {
            Block block;
            block.id = nextId++;
            block.type = BlockType::Paragraph;
            block.bounds.normalized = QRectF(0.1, 0.1 + 0.01 * blockIndex, 0.8, 0.02);
            block.spans.reserve(spansPerBlock);
            for (int spanIndex = 0; spanIndex < spansPerBlock; ++spanIndex) {
                TextSpan span;
                span.id = nextId++;
                span.text = QStringLiteral("Page %1 block %2 span %3 content")
                                .arg(pageIndex)
                                .arg(blockIndex)
                                .arg(spanIndex);
                span.fontFamily = QStringLiteral("Noto Sans");
                span.fontSize = 10.0;
                span.color = QColor(Qt::black);
                block.text += span.text + QLatin1Char(' ');
                pageText += span.text + QLatin1Char(' ');
                block.spans.push_back(span);
            }
            page.blocks.push_back(block);
        }
        page.plainText = pageText;
        document.pages.push_back(page);
    }
    return document;
}

/// A rendered-page stand-in at a bounded resolution. Filling the whole buffer
/// makes the allocation real instead of an implicitly shared empty image.
inline QImage makePageImage(int width, int height, int seed)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(QColor((seed * 37) % 256, (seed * 71) % 256, (seed * 113) % 256));
    return image;
}

inline QString formatBytes(quint64 bytes)
{
    return QStringLiteral("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
}

} // namespace averunie::benchmark
