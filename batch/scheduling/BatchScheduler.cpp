#include "BatchScheduler.h"

#include <QDateTime>
#include <QFile>
#include <QMetaObject>
#include <QRunnable>

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

namespace averunie {

class BatchScheduler::Task : public QRunnable
{
public:
    Task(BatchScheduler *scheduler, BatchItem item, BatchScheduler::Processor processor,
         BatchScheduler::RetryPolicy policy, std::stop_token token)
        : m_scheduler(scheduler), m_item(std::move(item)), m_processor(std::move(processor)),
          m_policy(policy), m_token(std::move(token))
    {
    }

    void run() override
    {
        m_scheduler->executeItem(m_item, m_processor, m_policy, m_token);
    }

private:
    BatchScheduler *m_scheduler = nullptr;
    BatchItem m_item;
    BatchScheduler::Processor m_processor;
    BatchScheduler::RetryPolicy m_policy;
    std::stop_token m_token;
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
            if (item) {
                launch(*item);
            }
        }
    }
    maybeFinish();
}

void BatchScheduler::launch(const BatchItem &item)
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

    m_startedAt.insert(item.id, QDateTime::currentMSecsSinceEpoch());
    m_runningIds.insert(item.id);
    ++m_active;
    emit itemStarted(item.id);

    m_pool.start(new Task(this, running, m_processor, m_retryPolicy, token));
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

void BatchScheduler::executeItem(const BatchItem &item, Processor processor, RetryPolicy policy,
                                 std::stop_token token)
{
    int attempt = 0;
    for (;;) {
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
