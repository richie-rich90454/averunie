#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include "batch/queue/BatchQueue.h"

namespace averunie {

struct BatchFailure
{
    QString inputPath;
    QString operationId;
    QString errorMessage;
};

/// Aggregated outcome of a batch run, renderable as Markdown or JSON.
struct BatchReport
{
    int total = 0;
    int queued = 0;
    int running = 0;
    int succeeded = 0;
    int failed = 0;
    int cancelled = 0;
    int skipped = 0;
    qint64 totalDurationMs = 0;
    qint64 averageDurationMs = 0;
    double successRate = 0.0;
    QVector<BatchFailure> failures;
    QDateTime generatedAt;

    [[nodiscard]] int completed() const
    {
        return succeeded + failed + cancelled + skipped;
    }

    [[nodiscard]] static BatchReport aggregate(const QVector<BatchItem> &items);
    [[nodiscard]] QString toMarkdown() const;
    [[nodiscard]] QJsonObject toJson() const;
};

} // namespace averunie
