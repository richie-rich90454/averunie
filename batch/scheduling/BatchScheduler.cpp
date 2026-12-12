#include "BatchScheduler.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonValue>
#include <QMetaObject>
#include <QRunnable>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace averunie {
namespace {

constexpr int kMinimumRenderDpi = 72;
constexpr int kMaximumRenderDpi = 600;
constexpr qint64 kMegabyte = 1024 * 1024;

qint64 defaultMemoryEstimate(const BatchItem &item)
{
    // Twice the input size is a rough upper bound for a page-at-a-time pipeline.
    return std::max<qint64>(QFileInfo(item.inputPath).size() * 2, 1);
}

} // namespace

QJsonObject BatchResourceLimits::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("concurrency"), concurrency);
    object.insert(QStringLiteral("memoryBudgetMb"), memoryBudgetMb);
    object.insert(QStringLiteral("maxRenderDpi"), maxRenderDpi);
    object.insert(QStringLiteral("itemTimeoutMs"), itemTimeoutMs);
    return object;
}

BatchResourceLimits BatchResourceLimits::fromJson(const QJsonObject &object)
{
    BatchResourceLimits limits;
    limits.concurrency =
        std::clamp(object.value(QStringLiteral("concurrency")).toInt(limits.concurrency), 1, 64);
    limits.memoryBudgetMb =
        std::max(0, object.value(QStringLiteral("memoryBudgetMb")).toInt(limits.memoryBudgetMb));
    limits.maxRenderDpi = std::clamp(
        object.value(QStringLiteral("maxRenderDpi")).toInt(limits.maxRenderDpi),
        kMinimumRenderDpi, kMaximumRenderDpi);
    limits.itemTimeoutMs =
        std::max(0, object.value(QStringLiteral("itemTimeoutMs")).toInt(limits.itemTimeoutMs));
    return limits;
}

class BatchScheduler::Task : public QRunnable
{
public:
    Task(BatchScheduler *scheduler, BatchItem item, BatchScheduler::Processor processor,
         BatchScheduler::RetryPolicy policy, std::stop_source source, int timeoutMs)
        : m_scheduler(scheduler), m_item(std::move(item)), m_processor(std::move(processor)),
          m_policy(policy), m_source(std::move(source)), m_timeoutMs(timeoutMs)
    {
    }

    void run() override
    {
        m_scheduler->executeItem(m_item, m_processor, m_policy, m_source, m_timeoutMs);
    }

private:
    BatchScheduler *m_scheduler = nullptr;
    BatchItem m_item;
    BatchScheduler::Processor m_processor;
    BatchScheduler::RetryPolicy m_policy;
    std::stop_source m_source;
    int m_timeoutMs = 0;
};

BatchScheduler::BatchScheduler(BatchQueue *queue, QObject *parent)
    : QObject(parent), m_queue(queue)
{
    m_pool.setMaxThreadCount(m_concurrency);
}

BatchScheduler::~BatchScheduler()
{
    m_cancelled = true;
    for (auto &source : m_stopSources) {
        source.request_stop();
    }
    m_pool.waitForDone();
}

void BatchScheduler::setProcessor(Processor processor)
{
    m_processor = std::move(processor);
}

void BatchScheduler::setConcurrency(int limit)
{
    m_concurrency = std::clamp(limit, 1, 64);
    m_pool.setMaxThreadCount(m_concurrency);
    scheduleNext();
}

void BatchScheduler::setMemoryBudgetMb(int megabytes)
{
    m_memoryBudgetMb = std::max(0, megabytes);
    scheduleNext();
}

void BatchScheduler::setMemoryEstimator(MemoryEstimator estimator)
{
    m_memoryEstimator = std::move(estimator);
}

void BatchScheduler::setMaxRenderDpi(int dpi)
{
    m_maxRenderDpi = std::clamp(dpi, kMinimumRenderDpi, kMaximumRenderDpi);
}

void BatchScheduler::setItemTimeoutMs(int milliseconds)
{
    m_itemTimeoutMs = std::max(0, milliseconds);
}

BatchResourceLimits BatchScheduler::resourceLimits() const
{
    BatchResourceLimits limits;
    limits.concurrency = m_concurrency;
    limits.memoryBudgetMb = m_memoryBudgetMb;
    limits.maxRenderDpi = m_maxRenderDpi;
    limits.itemTimeoutMs = m_itemTimeoutMs;
    return limits;
}

void BatchScheduler::applyResourceLimits(const BatchResourceLimits &limits)
{
    setConcurrency(limits.concurrency);
    setMemoryBudgetMb(limits.memoryBudgetMb);
    setMaxRenderDpi(limits.maxRenderDpi);
    setItemTimeoutMs(limits.itemTimeoutMs);
}

QStringList BatchScheduler::runningItems() const
{
    QStringList items;
    for (const QString &id : m_runningIds) {
        items.append(id);
    }
    return items;
}

void BatchScheduler::start()
{
    if (m_running) {
        return;
    }
    if (!m_processor || !m_queue) {
        emit started(0);
        emit finished(false);
        return;
    }

    m_pending.clear();
    for (const BatchItem &item : m_queue->items()) {
        if (item.status == BatchStatus::Queued) {
            m_pending.insert(item.id);
        }
    }

    m_total = m_pending.size();
    m_completed = 0;
    m_active = 0;
    m_reservedMemory = 0;
    m_reservedById.clear();
    m_cancelled = false;
    m_paused = false;
    m_running = true;

    emit started(m_total);
    emit progress(0, m_total);
    if (m_total == 0) {
        m_running = false;
        emit finished(false);
        return;
    }
    scheduleNext();
}

void BatchScheduler::pause()
{
    if (!m_running) {
        return;
    }
    m_paused = true;
}

void BatchScheduler::resume()
{
    if (!m_running) {
        return;
    }
    m_paused = false;
    scheduleNext();
}

void BatchScheduler::cancel()
{
    if (!m_running) {
        return;
    }
    m_cancelled = true;
    m_paused = false;
    for (auto &source : m_stopSources) {
        source.request_stop();
    }

    const QList<QString> pending = m_pending.values();
    m_pending.clear();
    for (const QString &id : pending) {
        if (m_queue) {
            m_queue->setStatus(id, BatchStatus::Cancelled);
        }
        ++m_completed;
        emit itemFinished(id, BatchStatus::Cancelled);
    }
    if (!pending.isEmpty()) {
        emit progress(m_completed, m_total);
    }
    scheduleNext();
}

bool BatchScheduler::cancelItem(const QString &id)
{
    auto source = m_stopSources.find(id);
    if (source != m_stopSources.end()) {
        source.value().request_stop();
        return true;
    }

    if (m_pending.remove(id)) {
        if (m_queue) {
            m_queue->setStatus(id, BatchStatus::Cancelled);
        }
        ++m_completed;
        emit itemFinished(id, BatchStatus::Cancelled);
        emit progress(m_completed, m_total);
        maybeFinish();
        return true;
    }
    return false;
}

QString BatchScheduler::nextPendingId()
{
    if (!m_queue) {
        m_pending.clear();
        return {};
    }

    for (auto it = m_pending.begin(); it != m_pending.end();) {
        const std::optional<BatchItem> item = m_queue->item(*it);
        if (!item) {
            it = m_pending.erase(it);
            if (m_total > 0) {
                --m_total;
            }
        } else if (item->status != BatchStatus::Queued) {
            it = m_pending.erase(it);
        } else {
            ++it;
        }
    }

    for (const BatchItem &item : m_queue->items()) {
        if (m_pending.contains(item.id)) {
            return item.id;
        }
    }
    return {};
}

qint64 BatchScheduler::estimateMemory(const BatchItem &item) const
{
    if (m_memoryEstimator) {
        return std::max<qint64>(0, m_memoryEstimator(item));
    }
    return defaultMemoryEstimate(item);
}

void BatchScheduler::rejectForMemory(const QString &id)
{
    if (m_queue) {
        m_queue->setStatus(id, BatchStatus::Failed,
                           QStringLiteral("Skipped: the item exceeds the memory budget."));
    }
    ++m_completed;
    emit itemFinished(id, BatchStatus::Failed);
    emit progress(m_completed, m_total);
}

void BatchScheduler::scheduleNext()
{
    if (!m_running) {
        return;
    }

    if (!m_paused && !m_cancelled) {
        while (m_active < m_concurrency) {
            const QString id = nextPendingId();
            if (id.isEmpty()) {
                break;
            }
            const std::optional<BatchItem> item = m_queue ? m_queue->item(id) : std::nullopt;
            m_pending.remove(id);
            if (!item) {
                continue;
            }

            const qint64 estimate = estimateMemory(*item);
            if (m_memoryBudgetMb > 0) {
                const qint64 budget = static_cast<qint64>(m_memoryBudgetMb) * kMegabyte;
                if (estimate > budget) {
                    rejectForMemory(id);
                    continue;
                }
                if (m_reservedMemory + estimate > budget) {
                    // Keep waiting for a running item to release its share.
                    m_pending.insert(id);
                    break;
                }
            }
            launch(*item, estimate);
        }
    }
    maybeFinish();
}

void BatchScheduler::launch(const BatchItem &item, qint64 memoryBytes)
{
    if (!m_queue) {
        return;
    }

    BatchItem running = item;
    running.status = BatchStatus::Running;
    running.progress = 0;
    running.errorMessage.clear();
    m_queue->updateItem(running);

    std::stop_source source;
    m_stopSources.insert(item.id, source);
    const std::stop_token token = source.get_token();

    m_reservedMemory += memoryBytes;
    m_reservedById.insert(item.id, memoryBytes);
    m_startedAt.insert(item.id, QDateTime::currentMSecsSinceEpoch());
    m_runningIds.insert(item.id);
    ++m_active;
    emit itemStarted(item.id);

    m_pool.start(new Task(this, running, m_processor, m_retryPolicy, source, m_itemTimeoutMs));
}

void BatchScheduler::maybeFinish()
{
    if (!m_running || m_active > 0) {
        return;
    }
    if (m_paused && !m_cancelled) {
        return;
    }
    if (!m_cancelled && !nextPendingId().isEmpty()) {
        return;
    }

    m_running = false;
    emit finished(m_cancelled);
}

void BatchScheduler::executeItem(BatchItem &item, Processor processor, RetryPolicy policy,
                                 std::stop_source source, int timeoutMs)
{
    const std::stop_token token = source.get_token();

    // A watchdog requests cancellation at the deadline. timedOut distinguishes
    // the time limit from a user cancellation so the item is reported Failed.
    std::atomic<bool> timedOut{false};
    std::mutex watchdogMutex;
    std::condition_variable_any watchdogCondition;
    std::jthread watchdog;
    if (timeoutMs > 0) {
        const auto deadline = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(timeoutMs);
        watchdog = std::jthread([&, source, deadline](std::stop_token stop) mutable {
            std::unique_lock lock(watchdogMutex);
            watchdogCondition.wait_until(lock, stop, deadline, [] { return false; });
            if (stop.stop_requested()) {
                return;
            }
            timedOut.store(true);
            source.request_stop();
        });
    }

    const QString timeoutReason =
        QStringLiteral("timed out after %1 ms").arg(timeoutMs);

    int attempt = 0;
    for (;;) {
        if (timedOut.load()) {
            for (const QString &path : item.partialOutputs) {
                QFile::remove(path);
            }
            postFinished(item.id, BatchStatus::Failed, {}, timeoutReason);
            return;
        }
        if (token.stop_requested()) {
            postFinished(item.id, BatchStatus::Cancelled);
            return;
        }

        auto progress = [this, id = item.id](int value) {
            const int clamped = std::clamp(value, 0, 100);
            QMetaObject::invokeMethod(
                this,
                [this, id, clamped] {
                    if (m_queue) {
                        m_queue->setProgress(id, clamped);
                    }
                    emit itemProgress(id, clamped);
                },
                Qt::QueuedConnection);
        };

        Result<QString> result =
            processor ? processor(item, progress, token)
                      : Result<QString>(std::unexpected(
                            makeError(QStringLiteral("No processor is configured."))));

        if (timedOut.load()) {
            for (const QString &path : item.partialOutputs) {
                QFile::remove(path);
            }
            postFinished(item.id, BatchStatus::Failed, {}, timeoutReason);
            return;
        }
        if (result.has_value()) {
            postFinished(item.id, BatchStatus::Succeeded, result.value());
            return;
        }

        for (const QString &path : item.partialOutputs) {
            QFile::remove(path);
        }

        if (token.stop_requested()) {
            postFinished(item.id, BatchStatus::Cancelled);
            return;
        }
        if (attempt >= policy.maxRetries) {
            postFinished(item.id, BatchStatus::Failed, {}, result.error().toString());
            return;
        }

        ++attempt;
        if (policy.delayMs > 0) {
            const auto deadline = std::chrono::steady_clock::now()
                + std::chrono::milliseconds(policy.delayMs);
            const int slice = std::min(50, policy.delayMs);
            while (!token.stop_requested() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(slice));
            }
        }
    }
}

void BatchScheduler::postFinished(const QString &id, BatchStatus status,
                                  const QString &outputPath, const QString &errorMessage)
{
    QMetaObject::invokeMethod(
        this,
        [this, id, status, outputPath, errorMessage] {
            onItemFinished(id, status, outputPath, errorMessage);
        },
        Qt::QueuedConnection);
}

void BatchScheduler::onItemFinished(const QString &id, BatchStatus status,
                                    const QString &outputPath, const QString &errorMessage)
{
    const qint64 startedAt = m_startedAt.take(id);
    const qint64 reserved = m_reservedById.take(id);
    m_reservedMemory = std::max<qint64>(0, m_reservedMemory - reserved);
    if (m_queue) {
        const std::optional<BatchItem> existing = m_queue->item(id);
        if (existing) {
            BatchItem item = *existing;
            item.status = status;
            if (status == BatchStatus::Succeeded) {
                item.progress = 100;
            }
            if (!outputPath.isEmpty()) {
                item.outputPath = outputPath;
            }
            item.errorMessage = errorMessage;
            if (startedAt > 0) {
                item.durationMs = QDateTime::currentMSecsSinceEpoch() - startedAt;
            }
            m_queue->updateItem(item);
        }
    }

    m_stopSources.remove(id);
    m_runningIds.remove(id);
    if (m_active > 0) {
        --m_active;
    }
    ++m_completed;
    emit itemFinished(id, status);
    emit progress(m_completed, m_total);
    scheduleNext();
}

} // namespace averunie
