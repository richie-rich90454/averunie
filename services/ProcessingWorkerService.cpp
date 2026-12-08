#include "ProcessingWorkerService.h"

#include <QCoreApplication>
#include <QFileInfo>

#include "workers/process/WorkerProcess.h"

namespace averunie {

ProcessingWorkerService::ProcessingWorkerService(const QString &workerExecutable,
                                                 QObject *parent)
    : QObject(parent),
      m_process(std::make_unique<WorkerProcess>()),
      m_workerExecutable(workerExecutable.isEmpty() ? defaultWorkerExecutable()
                                                    : workerExecutable)
{
    m_process->setProgram(m_workerExecutable);

    connect(m_process.get(), &WorkerProcess::started,
            this, &ProcessingWorkerService::started);
    connect(m_process.get(), &WorkerProcess::progress,
            this, &ProcessingWorkerService::progress);
    connect(m_process.get(), &WorkerProcess::result, this,
            [this](const QString &jobId, const QJsonObject &result) {
                m_pendingJobs.remove(jobId);
                m_canceledJobs.remove(jobId);
                emit finished(jobId, result);
            });
    connect(m_process.get(), &WorkerProcess::error,
            this, &ProcessingWorkerService::handleError);
    connect(m_process.get(), &WorkerProcess::startupFailed, this,
            [this](const QString &message) { emit workerUnavailable(message); });

    if (QCoreApplication *application = QCoreApplication::instance()) {
        connect(application, &QCoreApplication::aboutToQuit,
                this, &ProcessingWorkerService::stop);
    }
}

ProcessingWorkerService::~ProcessingWorkerService()
{
    stop();
}

QString ProcessingWorkerService::defaultWorkerExecutable()
{
    if (QCoreApplication::instance() == nullptr) {
        return {};
    }
    const QString directory = QCoreApplication::applicationDirPath();
#ifdef Q_OS_WIN
    return directory + QStringLiteral("/AverunieWorker.exe");
#else
    return directory + QStringLiteral("/AverunieWorker");
#endif
}

QStringList ProcessingWorkerService::knownOperations()
{
    return {
        QStringLiteral("echo"),
        QStringLiteral("capabilities"),
        QStringLiteral("text-export"),
        QStringLiteral("accessibility-check"),
        QStringLiteral("pdf-compress"),
        QStringLiteral("ocr-text"),
        QStringLiteral("ocr-searchable-pdf"),
    };
}

void ProcessingWorkerService::setWorkerExecutable(const QString &path)
{
    const QString resolved = path.isEmpty() ? defaultWorkerExecutable() : path;
    if (resolved == m_workerExecutable) {
        return;
    }
    stop();
    m_workerExecutable = resolved;
    m_process->setProgram(resolved);
}

bool ProcessingWorkerService::isWorkerAvailable() const
{
    if (m_workerExecutable.isEmpty()) {
        return false;
    }
    const QFileInfo info(m_workerExecutable);
    return info.exists() && info.isFile();
}

bool ProcessingWorkerService::isRunning() const
{
    return m_process->isRunning();
}

Status ProcessingWorkerService::start()
{
    if (m_process->isRunning()) {
        return {};
    }
    if (!isWorkerAvailable()) {
        const QString message = m_workerExecutable.isEmpty()
            ? QStringLiteral("The Averunie worker executable could not be located next to the application.")
            : QStringLiteral("The Averunie worker executable was not found at %1.")
                  .arg(m_workerExecutable);
        emit workerUnavailable(message);
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("The processing worker is unavailable"), message);
    }

    m_process->setProgram(m_workerExecutable);
    return m_process->start();
}

Status ProcessingWorkerService::ensureStarted()
{
    return m_process->isRunning() ? Status{} : start();
}

Status ProcessingWorkerService::submit(const Request &request)
{
    if (request.jobId.trimmed().isEmpty()) {
        return fail(ErrorCode::General,
                    QStringLiteral("A worker request needs a job identifier"));
    }

    if (const Status started = ensureStarted(); !started) {
        emit failed(request.jobId, errorCodeName(started.error().code),
                    started.error().toString());
        return started;
    }

    m_pendingJobs.insert(request.jobId);
    const Status status = m_process->submit(request);
    if (!status) {
        m_pendingJobs.remove(request.jobId);
        emit failed(request.jobId, errorCodeName(status.error().code),
                    status.error().toString());
    }
    return status;
}

Status ProcessingWorkerService::queryCapabilities(const QString &jobId)
{
    Request request;
    request.jobId = jobId;
    request.operation = QStringLiteral("capabilities");
    return submit(request);
}

void ProcessingWorkerService::cancel(const QString &jobId)
{
    if (!m_pendingJobs.contains(jobId)) {
        return;
    }
    m_canceledJobs.insert(jobId);
    // WorkerProcess cancels a queued job in place and stops the process for a
    // running one (the protocol has no cancel frame); either way the job is
    // reported through failed() with the code "Canceled".
    if (!m_process->cancel(jobId)) {
        m_canceledJobs.remove(jobId);
    }
}

void ProcessingWorkerService::stop()
{
    m_process->shutdown();
}

void ProcessingWorkerService::handleError(const QString &jobId, const QString &code,
                                          const QString &message)
{
    const bool canceled = m_canceledJobs.remove(jobId);
    m_pendingJobs.remove(jobId);
    if (canceled) {
        emit failed(jobId, QStringLiteral("Canceled"), QStringLiteral("The job was canceled."));
        return;
    }
    emit failed(jobId, code, message);
}

} // namespace averunie
