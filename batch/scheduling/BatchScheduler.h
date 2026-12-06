#pragma once

#include <QHash>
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

/// Runs queued batch items on a thread pool with a configurable concurrency
/// limit, per-item cancellation, and a retry policy.
///
/// The processor callback owns temporary files; it may report the partial
/// outputs it created through `BatchItem::partialOutputs`, which the scheduler
/// removes when the item finally fails.
class BatchScheduler : public QObject
{
    Q_OBJECT

public:
    using ProgressCallback = std::function<void(int)>;
    using Processor = std::function<Result<QString>(const BatchItem &, ProgressCallback,
                                                    std::stop_token)>;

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
    void launch(const BatchItem &item);
    void maybeFinish();
    void onItemFinished(const QString &id, BatchStatus status, const QString &outputPath,
                        const QString &errorMessage);
    void postFinished(const QString &id, BatchStatus status, const QString &outputPath = {},
                      const QString &errorMessage = {});
    [[nodiscard]] QString nextPendingId();
    void executeItem(const BatchItem &item, Processor processor, RetryPolicy policy,
                     std::stop_token token);

    QPointer<BatchQueue> m_queue;
    Processor m_processor;
    QThreadPool m_pool;
    RetryPolicy m_retryPolicy;
    int m_concurrency = 1;
    bool m_running = false;
    bool m_paused = false;
    bool m_cancelled = false;
    int m_active = 0;
    int m_total = 0;
    int m_completed = 0;
    QSet<QString> m_pending;
    QSet<QString> m_runningIds;
    QHash<QString, std::stop_source> m_stopSources;
    QHash<QString, qint64> m_startedAt;
};

} // namespace averunie
