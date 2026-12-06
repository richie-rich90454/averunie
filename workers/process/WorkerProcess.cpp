#include "WorkerProcess.h"

namespace averunie {

WorkerProcess::WorkerProcess(QObject *parent) : QObject(parent)
{
    m_startupTimer.setSingleShot(true);
    m_jobTimer.setSingleShot(true);

    connect(&m_process, &QProcess::readyReadStandardOutput,
            this, &WorkerProcess::onReadyReadStandardOutput);
    connect(&m_process, &QProcess::readyReadStandardError,
            this, &WorkerProcess::onReadyReadStandardError);
    connect(&m_process, &QProcess::errorOccurred,
            this, &WorkerProcess::onProcessError);
    connect(&m_process, &QProcess::finished,
            this, &WorkerProcess::onFinished);
    connect(&m_process, &QProcess::started, this, [this] {
        m_startupTimer.stop();
        emit started();
        startNextJob();
    });
    connect(&m_startupTimer, &QTimer::timeout, this, &WorkerProcess::onStartupTimeout);
    connect(&m_jobTimer, &QTimer::timeout, this, &WorkerProcess::onJobTimeout);
}

WorkerProcess::~WorkerProcess()
{
    // Suppress signals while tearing down: waitForFinished() can deliver
    // QProcess callbacks from inside the destructor.
    const bool wasBlocked = signalsBlocked();
    blockSignals(true);
    shutdown();
    blockSignals(wasBlocked);
}

void WorkerProcess::setProgram(const QString &program)
{
    m_program = program;
}

void WorkerProcess::setArguments(const QStringList &arguments)
{
    m_arguments = arguments;
}

void WorkerProcess::setStartupTimeout(int milliseconds)
{
    m_startupTimeoutMs = milliseconds;
}

void WorkerProcess::setJobTimeout(int milliseconds)
{
    m_jobTimeoutMs = milliseconds;
}

Status WorkerProcess::start()
{
    if (m_process.state() != QProcess::NotRunning) {
        return fail(QStringLiteral("The worker process is already running"));
    }
    if (m_program.isEmpty()) {
        return fail(QStringLiteral("No worker program was configured"));
    }

    m_reader.clear();
    m_process.setProgram(m_program);
    m_process.setArguments(m_arguments);
    m_process.setProcessChannelMode(QProcess::SeparateChannels);
    if (m_startupTimeoutMs > 0) {
        m_startupTimer.start(m_startupTimeoutMs);
    }
    m_process.start();
    return {};
}

bool WorkerProcess::isRunning() const
{
    return m_process.state() != QProcess::NotRunning;
}

Status WorkerProcess::submit(const Request &request)
{
    if (request.jobId.isEmpty()) {
        return fail(QStringLiteral("A worker request needs a job identifier"));
    }
    if (request.protocolVersion != kProtocolVersion) {
        return fail(ErrorCode::UnsupportedFormat,
                    QStringLiteral("Unsupported worker protocol version"),
                    QString::number(request.protocolVersion));
    }
    if (m_process.state() == QProcess::NotRunning) {
        return fail(QStringLiteral("The worker process is not running"));
    }

    m_queue.enqueue(request);
    startNextJob();
    return {};
}

void WorkerProcess::shutdown(int gracefulTimeoutMs)
{
    m_startupTimer.stop();
    m_jobTimer.stop();

    if (m_process.state() == QProcess::Starting) {
        m_process.waitForStarted(gracefulTimeoutMs);
    }
    if (m_process.state() == QProcess::Running) {
        m_process.closeWriteChannel();
        m_process.terminate();
    }
    if (m_process.state() == QProcess::NotRunning) {
        return;
    }
    if (m_process.waitForFinished(gracefulTimeoutMs)) {
        return;
    }

    m_process.kill();
    m_process.waitForFinished(2000);
}

void WorkerProcess::kill()
{
    if (m_process.state() == QProcess::Starting) {
        m_process.waitForStarted(1000);
    }
    if (m_process.state() == QProcess::NotRunning) {
        return;
    }
    m_process.kill();
    m_process.waitForFinished(2000);
}

void WorkerProcess::onReadyReadStandardOutput()
{
    m_reader.feed(m_process.readAllStandardOutput());
    for (;;) {
        const Result<std::optional<QJsonObject>> next = m_reader.next();
        if (!next) {
            emit diagnosticMessage(next.error().toString());
            failActiveJob(QStringLiteral("ProtocolError"), next.error().toString());
            forceStop();
            return;
        }
        if (!next->has_value()) {
            return;
        }
        handleResponse(next->value());
    }
}

void WorkerProcess::onReadyReadStandardError()
{
    const QString text = QString::fromUtf8(m_process.readAllStandardError());
    if (!text.isEmpty()) {
        emit diagnosticMessage(text);
    }
}

void WorkerProcess::onProcessError(QProcess::ProcessError error)
{
    switch (error) {
    case QProcess::FailedToStart:
        m_startupTimer.stop();
        emit startupFailed(m_process.errorString());
        failActiveJob(QStringLiteral("StartupFailed"), m_process.errorString());
        failQueuedJobs(QStringLiteral("StartupFailed"), m_process.errorString());
        break;
    case QProcess::Crashed:
        emit diagnosticMessage(QStringLiteral("The worker process crashed"));
        break;
    case QProcess::Timedout:
        emit diagnosticMessage(QStringLiteral("The worker process timed out"));
        break;
    case QProcess::WriteError:
    case QProcess::ReadError:
        emit diagnosticMessage(m_process.errorString());
        failActiveJob(QStringLiteral("ProcessError"), m_process.errorString());
        forceStop();
        break;
    case QProcess::UnknownError:
        emit diagnosticMessage(m_process.errorString());
        break;
    }
}

void WorkerProcess::onFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    m_startupTimer.stop();
    m_jobTimer.stop();

    if (m_activeJob.has_value()) {
        const QString jobId = m_activeJob->jobId;
        m_activeJob.reset();
        emit error(jobId, QStringLiteral("WorkerStopped"),
                   QStringLiteral("The worker process exited before the job completed"));
    }
    failQueuedJobs(QStringLiteral("WorkerStopped"),
                   QStringLiteral("The worker process exited before the job ran"));

    emit finished(exitCode, exitStatus);
}

void WorkerProcess::onStartupTimeout()
{
    const QString message =
        QStringLiteral("The worker process did not start within %1 ms").arg(m_startupTimeoutMs);
    emit startupFailed(message);
    failActiveJob(QStringLiteral("StartupTimeout"), message);
    failQueuedJobs(QStringLiteral("StartupTimeout"), message);
    forceStop();
}

void WorkerProcess::onJobTimeout()
{
    if (!m_activeJob.has_value()) {
        return;
    }
    failActiveJob(QStringLiteral("Timeout"),
                  QStringLiteral("The worker did not respond within %1 ms").arg(m_jobTimeoutMs));
    forceStop();
}

void WorkerProcess::handleResponse(const QJsonObject &message)
{
    const Result<Response> parsed = Response::fromJson(message);
    if (!parsed) {
        emit diagnosticMessage(parsed.error().toString());
        failActiveJob(QStringLiteral("ProtocolError"), parsed.error().toString());
        forceStop();
        return;
    }

    const Response &response = *parsed;
    if (!m_activeJob.has_value() || response.jobId != m_activeJob->jobId) {
        emit diagnosticMessage(
            QStringLiteral("Ignoring a response for unknown job '%1'").arg(response.jobId));
        return;
    }

    switch (response.status) {
    case ResponseStatus::Progress:
        if (m_jobTimeoutMs > 0) {
            m_jobTimer.start(m_jobTimeoutMs);
        }
        emit progress(response.jobId, response.progress);
        return;
    case ResponseStatus::Ok: {
        m_jobTimer.stop();
        const QString jobId = m_activeJob->jobId;
        m_activeJob.reset();
        emit result(jobId, response.result);
        startNextJob();
        return;
    }
    case ResponseStatus::Error: {
        m_jobTimer.stop();
        const QString jobId = m_activeJob->jobId;
        m_activeJob.reset();
        emit error(jobId, response.errorCode, response.errorMessage);
        startNextJob();
        return;
    }
    }
}

void WorkerProcess::startNextJob()
{
    if (m_activeJob.has_value() || m_queue.isEmpty() || m_process.state() != QProcess::Running) {
        return;
    }

    m_activeJob = m_queue.dequeue();
    const QByteArray frame = encodeFrame(m_activeJob->toJson());
    if (m_process.write(frame) != frame.size()) {
        failActiveJob(QStringLiteral("ProcessError"),
                      QStringLiteral("Failed to write the request to the worker process"));
        forceStop();
        return;
    }
    if (m_jobTimeoutMs > 0) {
        m_jobTimer.start(m_jobTimeoutMs);
    }
}

void WorkerProcess::failActiveJob(const QString &code, const QString &message)
{
    m_jobTimer.stop();
    if (!m_activeJob.has_value()) {
        return;
    }
    const QString jobId = m_activeJob->jobId;
    m_activeJob.reset();
    emit error(jobId, code, message);
}

void WorkerProcess::failQueuedJobs(const QString &code, const QString &message)
{
    while (!m_queue.isEmpty()) {
        const Request request = m_queue.dequeue();
        emit error(request.jobId, code, message);
    }
}

void WorkerProcess::forceStop()
{
    m_startupTimer.stop();
    m_jobTimer.stop();
    if (m_process.state() == QProcess::Starting) {
        m_process.waitForStarted(1000);
    }
    if (m_process.state() == QProcess::NotRunning) {
        return;
    }
    m_process.kill();
}

} // namespace averunie
