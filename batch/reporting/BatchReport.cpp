#include "BatchReport.h"

#include <QJsonArray>

namespace averunie {
namespace {

QString formatDuration(qint64 milliseconds)
{
    if (milliseconds < 1000) {
        return QStringLiteral("%1 ms").arg(milliseconds);
    }
    return QStringLiteral("%1 s").arg(milliseconds / 1000.0, 0, 'f', 1);
}

} // namespace

BatchReport BatchReport::aggregate(const QVector<BatchItem> &items)
{
    BatchReport report;
    report.generatedAt = QDateTime::currentDateTime();

    int finished = 0;
    for (const BatchItem &item : items) {
        ++report.total;
        switch (item.status) {
        case BatchStatus::Queued:
            ++report.queued;
            break;
        case BatchStatus::Running:
            ++report.running;
            break;
        case BatchStatus::Succeeded:
            ++report.succeeded;
            break;
        case BatchStatus::Failed:
            ++report.failed;
            report.failures.append(
                BatchFailure{item.inputPath, item.operationId, item.errorMessage});
            break;
        case BatchStatus::Cancelled:
            ++report.cancelled;
            break;
        case BatchStatus::Skipped:
            ++report.skipped;
            break;
        }

        if (item.isFinished()) {
            report.totalDurationMs += item.durationMs;
            ++finished;
        }
    }

    if (finished > 0) {
        report.averageDurationMs = report.totalDurationMs / finished;
    }
    const int attempted = report.succeeded + report.failed + report.cancelled + report.skipped;
    if (attempted > 0) {
        report.successRate = static_cast<double>(report.succeeded) / attempted;
    }
    return report;
}

QString BatchReport::toMarkdown() const
{
    QString markdown;
    markdown += QStringLiteral("# Batch report\n\n");
    markdown += QStringLiteral("Generated: %1\n\n")
                    .arg(generatedAt.isValid() ? generatedAt.toString(Qt::ISODate)
                                               : QStringLiteral("unknown"));
    markdown += QStringLiteral("| Metric | Value |\n");
    markdown += QStringLiteral("| --- | --- |\n");
    markdown += QStringLiteral("| Total items | %1 |\n").arg(total);
    markdown += QStringLiteral("| Succeeded | %1 |\n").arg(succeeded);
    markdown += QStringLiteral("| Failed | %1 |\n").arg(failed);
    markdown += QStringLiteral("| Cancelled | %1 |\n").arg(cancelled);
    markdown += QStringLiteral("| Skipped | %1 |\n").arg(skipped);
    markdown += QStringLiteral("| Queued | %1 |\n").arg(queued);
    markdown += QStringLiteral("| Running | %1 |\n").arg(running);
    markdown += QStringLiteral("| Success rate | %1% |\n")
                    .arg(successRate * 100.0, 0, 'f', 1);
    markdown += QStringLiteral("| Total duration | %1 |\n").arg(formatDuration(totalDurationMs));
    markdown += QStringLiteral("| Average duration | %1 |\n\n")
                    .arg(formatDuration(averageDurationMs));

    if (!failures.isEmpty()) {
        markdown += QStringLiteral("## Failures\n\n");
        for (const BatchFailure &failure : failures) {
            markdown += QStringLiteral("- `%1`").arg(failure.inputPath);
            if (!failure.operationId.isEmpty()) {
                markdown += QStringLiteral(" (%1)").arg(failure.operationId);
            }
            markdown += QStringLiteral(": %1\n")
                            .arg(failure.errorMessage.isEmpty()
                                     ? QStringLiteral("Unknown error")
                                     : failure.errorMessage);
        }
    }
    return markdown;
}

QJsonObject BatchReport::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("generatedAt"), generatedAt.toString(Qt::ISODate));
    object.insert(QStringLiteral("total"), total);
    object.insert(QStringLiteral("queued"), queued);
    object.insert(QStringLiteral("running"), running);
    object.insert(QStringLiteral("succeeded"), succeeded);
    object.insert(QStringLiteral("failed"), failed);
    object.insert(QStringLiteral("cancelled"), cancelled);
    object.insert(QStringLiteral("skipped"), skipped);
    object.insert(QStringLiteral("totalDurationMs"), totalDurationMs);
    object.insert(QStringLiteral("averageDurationMs"), averageDurationMs);
    object.insert(QStringLiteral("successRate"), successRate);

    QJsonArray failureArray;
    for (const BatchFailure &failure : failures) {
        QJsonObject entry;
        entry.insert(QStringLiteral("inputPath"), failure.inputPath);
        entry.insert(QStringLiteral("operationId"), failure.operationId);
        entry.insert(QStringLiteral("errorMessage"), failure.errorMessage);
        failureArray.append(entry);
    }
    object.insert(QStringLiteral("failures"), failureArray);
    return object;
}

} // namespace averunie
