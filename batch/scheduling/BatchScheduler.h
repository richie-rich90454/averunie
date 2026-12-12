#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QThreadPool>

#include <functional>
#include <stop_token>

#include "batch/queue/BatchQueue.h"
#include "core/errors/Result.h"

namespace averunie {

/// The resource controls of a batch run: how many jobs may overlap, how much
/// memory they may declare together, the render DPI cap, and the per-item time
/// limit. It is persisted next to the queue so a saved batch keeps its limits.
struct BatchResourceLimits
{
    int concurrency = 1;
    /// Advisory memory budget in MB for the declared per-item estimates.
    /// Zero means unlimited.
    int memoryBudgetMb = 0;
    /// Upper bound for PDF render resolution, clamped to 72-600.
    int maxRenderDpi = 300;
    /// Per-item processing time limit in milliseconds. Zero disables it.
    int itemTimeoutMs = 0;

    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static BatchResourceLimits fromJson(const QJsonObject &object);
};

/// Runs queued batch items on a thread pool with a configurable concurrency
/// limit, per-item cancellation, and a retry policy.
///
/// Resource controls: the concurrency limit bounds running items, the memory
/// budget bounds the sum of per-item estimates (an item whose estimate alone
/// exceeds the budget is refused and marked Failed), the DPI cap is read by the
/// operations, and the per-item timeout requests cancellation and marks the
/// item Failed with a "timed out" reason.
///
/// The processor callback owns temporary files; it may report the partial
/// outputs it created through `BatchItem::partialOutputs`, which the scheduler
/// removes when the item finally fails.
class BatchScheduler : public QObject
{
    Q_OBJECT

public:
    using ProgressCallback = std::function<void(int)>;
    using Processor = std::function<Result<QString>(BatchItem &, ProgressCallback,
                                                    std::stop_token)>;
    /// Declared memory estimate of an item, in bytes.
    using MemoryEstimator = std::function<qint64(const BatchItem &)>;

    struct RetryPolicy
    {
        int maxRetries = 0;
        int delayMs = 0;
    };

    explicit BatchScheduler(BatchQueue *queue, QObject *parent = nullptr);
    ~BatchScheduler() override;

    void setProcessor(Processor processor);
    [[nodiscard]] bool hasProcessor() const { return m_processor != nullptr; }

    void setConcurrency(int limit);
    [[nodiscard]] int concurrency() const { return m_concurrency; }

    void setMemoryBudgetMb(int megabytes);
    [[nodiscard]] int memoryBudgetMb() const { return m_memoryBudgetMb; }
    /// Overrides how an item's memory estimate is declared. The default is
    /// twice the input file size, which is only a rough upper bound.
    void setMemoryEstimator(MemoryEstimator estimator);
    /// Bytes currently reserved by running items.
    [[nodiscard]] qint64 reservedMemoryBytes() const { return m_reservedMemory; }

    void setMaxRenderDpi(int dpi);
    [[nodiscard]] int maxRenderDpi() const { return m_maxRenderDpi; }

    void setItemTimeoutMs(int milliseconds);
    [[nodiscard]] int itemTimeoutMs() const { return m_itemTimeoutMs; }

    [[nodiscard]] BatchResourceLimits resourceLimits() const;
    void applyResourceLimits(const BatchResourceLimits &limits);

    void setRetryPolicy(const RetryPolicy &policy) { m_retryPolicy = policy; }
    [[nodiscard]] RetryPolicy retryPolicy() const { return m_retryPolicy; }

    void start();
    void pause();
    void resume();
    void cancel();
    bool cancelItem(const QString &id);

    [[nodiscard]] bool isRunning() const { return m_running; }
    [[nodiscard]] bool isPaused() const { return m_paused; }
    [[nodiscard]] bool isCancelled() const { return m_cancelled; }
    [[nodiscard]] QStringList runningItems() const;

signals:
    void started(int total);
    void itemStarted(const QString &id);
    void itemProgress(const QString &id, int progress);
    void itemFinished(const QString &id, BatchStatus status);
    void progress(int completed, int total);
    void finished(bool cancelled);

private:
    class Task;

    void scheduleNext();
    void launch(const BatchItem &item, qint64 memoryBytes);
    void maybeFinish();
    void onItemFinished(const QString &id, BatchStatus status, const QString &outputPath,
                        const QString &errorMessage);
    void postFinished(const QString &id, BatchStatus status, const QString &outputPath = {},
                      const QString &errorMessage = {});
    [[nodiscard]] QString nextPendingId();
    [[nodiscard]] qint64 estimateMemory(const BatchItem &item) const;
    void rejectForMemory(const QString &id);
    void executeItem(BatchItem &item, Processor processor, RetryPolicy policy,
                     std::stop_source source, int timeoutMs);

    QPointer<BatchQueue> m_queue;
    Processor m_processor;
    QThreadPool m_pool;
    RetryPolicy m_retryPolicy;
    MemoryEstimator m_memoryEstimator;
    int m_concurrency = 1;
    int m_memoryBudgetMb = 0;
    int m_maxRenderDpi = 300;
    int m_itemTimeoutMs = 0;
    qint64 m_reservedMemory = 0;
    bool m_running = false;
    bool m_paused = false;
    bool m_cancelled = false;
    int m_active = 0;
    int m_total = 0;
    int m_completed = 0;
    QSet<QString> m_pending;
    QSet<QString> m_runningIds;
    QHash<QString, std::stop_source> m_stopSources;
    QHash<QString, qint64> m_reservedById;
    QHash<QString, qint64> m_startedAt;
};

} // namespace averunie
