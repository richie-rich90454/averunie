#pragma once

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <memory>

#include "core/errors/Result.h"
#include "workers/protocol/MessageProtocol.h"

namespace averunie {

class WorkerProcess;

/// Owns the AverunieWorker child process used for isolated document processing.
///
/// The worker executable defaults to AverunieWorker next to the application
/// executable and can be overridden (for tests or a custom layout). The service
/// starts the process lazily, forwards protocol responses as Qt signals, and
/// always shuts the process down on destruction or when the application quits,
/// so a worker is never orphaned.
class ProcessingWorkerService : public QObject
{
    Q_OBJECT

public:
    explicit ProcessingWorkerService(const QString &workerExecutable = {},
                                     QObject *parent = nullptr);
    ~ProcessingWorkerService() override;

    /// AverunieWorker next to the application executable.
    [[nodiscard]] static QString defaultWorkerExecutable();

    /// Operations this worker protocol is expected to understand.
    [[nodiscard]] static QStringList knownOperations();

    [[nodiscard]] QString workerExecutable() const { return m_workerExecutable; }
    /// An empty path restores the default next to the executable. Changing the
    /// path stops a running worker first.
    void setWorkerExecutable(const QString &path);

    [[nodiscard]] bool isWorkerAvailable() const;
    [[nodiscard]] bool isRunning() const;

    /// Starts the worker if it is not running. Fails with a clear error when the
    /// executable is missing.
    [[nodiscard]] Status start();

    /// Queues a request, starting the worker on first use. Failures are also
    /// reported through failed() so callers that only watch signals see them.
    [[nodiscard]] Status submit(const Request &request);

    /// Convenience wrapper around a "capabilities" request.
    [[nodiscard]] Status queryCapabilities(const QString &jobId = QStringLiteral("capabilities"));

    /// Cancels one outstanding job. WorkerProcess has no per-job cancellation,
    /// so the worker is stopped; every outstanding job is then reported through
    /// failed() and the requested job is reported with the code "Canceled".
    void cancel(const QString &jobId);

    /// Stops the worker gracefully, killing it if it does not exit in time.
    void stop();

signals:
    void started();
    void progress(const QString &jobId, int percent);
    void finished(const QString &jobId, const QJsonObject &result);
    void failed(const QString &jobId, const QString &code, const QString &message);
    void workerUnavailable(const QString &message);

private:
    [[nodiscard]] Status ensureStarted();
    void handleError(const QString &jobId, const QString &code, const QString &message);

    std::unique_ptr<WorkerProcess> m_process;
    QString m_workerExecutable;
    QSet<QString> m_pendingJobs;
    QSet<QString> m_canceledJobs;
};

} // namespace averunie
