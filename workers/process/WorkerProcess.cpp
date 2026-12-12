#include "WorkerProcess.h"

#include <system_error>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace averunie {

#ifdef Q_OS_WIN
namespace {

QString win32ErrorMessage(DWORD code)
{
    return QString::fromStdString(std::system_category().message(static_cast<int>(code)));
}

} // namespace
#endif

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
    connect(&m_process, &QProcess::started, this, &WorkerProcess::onProcessStarted);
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

void WorkerProcess::setMemoryLimit(quint64 bytes)
{
    m_memoryLimitBytes = bytes;
    if (m_jobHandle != nullptr) {
        applyJobLimits();
    }
}

Status WorkerProcess::start()
{
    if (m_process.state() != QProcess::NotRunning) {
        return fail(QStringLiteral("The worker process is already running"));
    }
    if (m_program.isEmpty()) {
        return fail(QStringLiteral("No worker program was configured"));
    }

#ifdef Q_OS_WIN
    closeJob();
    if (!createJob()) {
        return fail(ErrorCode::General,
                    QStringLiteral("Failed to create the worker job object"),
                    win32ErrorMessage(GetLastError()));
    }
    if (!applyJobLimits()) {
        const QString detail = win32ErrorMessage(GetLastError());
        closeJob();
        return fail(ErrorCode::ResourceLimit,
                    QStringLiteral("Failed to apply the worker memory and process limits"), detail);
    }
    if (!applyUiRestrictions()) {
        const QString detail = win32ErrorMessage(GetLastError());
        closeJob();
        return fail(ErrorCode::General,
                    QStringLiteral("Failed to apply the worker UI restrictions"), detail);
    }
#endif

    m_reader.clear();
    m_jobAssigned = false;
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

qint64 WorkerProcess::processId() const
{
    return m_process.processId();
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

bool WorkerProcess::cancel(const QString &jobId)
{
    if (jobId.isEmpty()) {
        return false;
    }
    if (m_activeJob.has_value() && m_activeJob->jobId == jobId) {
        failActiveJob(QStringLiteral("Canceled"), QStringLiteral("The job was canceled."));
        // The protocol has no cancel frame, so the only way to stop work that
        // is already running is to stop the process that runs it.
        forceStop();
        return true;
    }
    for (auto it = m_queue.begin(); it != m_queue.end(); ++it) {
        if (it->jobId == jobId) {
            m_queue.erase(it);
            emit error(jobId, QStringLiteral("Canceled"),
                       QStringLiteral("The job was canceled before it ran."));
            return true;
        }
    }
    return false;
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
    if (m_process.state() != QProcess::NotRunning
        && !m_process.waitForFinished(gracefulTimeoutMs)) {
        m_process.kill();
        m_process.waitForFinished(2000);
    }

    // KILL_ON_JOB_CLOSE guarantees the worker (and any process it managed to
    // spawn) is gone even if the QProcess bookkeeping missed it.
    closeJob();
}

void WorkerProcess::kill()
{
    if (m_process.state() == QProcess::Starting) {
        m_process.waitForStarted(1000);
    }
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
        m_process.waitForFinished(2000);
    }
    closeJob();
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
        closeJob();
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

void WorkerProcess::onProcessStarted()
{
    m_startupTimer.stop();

#ifdef Q_OS_WIN
    QString isolationError;
    if (!assignProcessToJob(&isolationError)) {
        const QString message =
            QStringLiteral("Failed to place the worker process in its job object: %1")
                .arg(isolationError);
        emit startupFailed(message);
        failActiveJob(QStringLiteral("IsolationFailed"), message);
        failQueuedJobs(QStringLiteral("IsolationFailed"), message);
        // Never run the worker without the limits it was configured with.
        m_process.kill();
        return;
    }
#endif

    emit started();
    startNextJob();
}

void WorkerProcess::onFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    m_startupTimer.stop();
    m_jobTimer.stop();

    const quint64 peak = jobPeakMemory();
    const bool hitMemoryLimit =
        m_memoryLimitBytes > 0 && peak >= m_memoryLimitBytes;
    const QString stopCode =
        hitMemoryLimit ? QStringLiteral("ResourceLimit") : QStringLiteral("WorkerStopped");
    const QString stopMessage = hitMemoryLimit
        ? QStringLiteral("The worker exceeded its %1 MiB memory limit and was stopped")
              .arg(m_memoryLimitBytes / (1024ull * 1024ull))
        : QStringLiteral("The worker process exited before the job completed");

    if (m_activeJob.has_value()) {
        const QString jobId = m_activeJob->jobId;
        m_activeJob.reset();
        emit error(jobId, stopCode, stopMessage);
    }
    failQueuedJobs(stopCode, stopMessage);

    closeJob();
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
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
    }
    closeJob();
}

bool WorkerProcess::createJob()
{
#ifdef Q_OS_WIN
    m_jobHandle = CreateJobObjectW(nullptr, nullptr);
    return m_jobHandle != nullptr;
#else
    return true;
#endif
}

bool WorkerProcess::applyJobLimits()
{
#ifdef Q_OS_WIN
    if (m_jobHandle == nullptr) {
        return false;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    // The worker itself counts as one active process, so a limit of 1 means it
    // cannot create any child process.
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    if (m_memoryLimitBytes > 0) {
        limits.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limits.ProcessMemoryLimit = static_cast<SIZE_T>(m_memoryLimitBytes);
    }
    return SetInformationJobObject(static_cast<HANDLE>(m_jobHandle),
                                   JobObjectExtendedLimitInformation,
                                   &limits, sizeof(limits)) != FALSE;
#else
    return true;
#endif
}

bool WorkerProcess::applyUiRestrictions()
{
#ifdef Q_OS_WIN
    if (m_jobHandle == nullptr) {
        return false;
    }
    JOBOBJECT_BASIC_UI_RESTRICTIONS restrictions{};
    restrictions.UIRestrictionsClass =
        JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD
        | JOB_OBJECT_UILIMIT_WRITECLIPBOARD | JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS
        | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | JOB_OBJECT_UILIMIT_GLOBALATOMS
        | JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_EXITWINDOWS;
    return SetInformationJobObject(static_cast<HANDLE>(m_jobHandle),
                                   JobObjectBasicUIRestrictions,
                                   &restrictions, sizeof(restrictions)) != FALSE;
#else
    return true;
#endif
}

bool WorkerProcess::assignProcessToJob(QString *errorDetail)
{
#ifdef Q_OS_WIN
    if (m_jobHandle == nullptr) {
        if (errorDetail != nullptr) {
            *errorDetail = QStringLiteral("no job object was created");
        }
        return false;
    }
    const qint64 pid = m_process.processId();
    if (pid <= 0) {
        if (errorDetail != nullptr) {
            *errorDetail = QStringLiteral("the worker process has no process id");
        }
        return false;
    }
    HANDLE process = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE,
                                 static_cast<DWORD>(pid));
    if (process == nullptr) {
        if (errorDetail != nullptr) {
            *errorDetail = win32ErrorMessage(GetLastError());
        }
        return false;
    }
    const BOOL assigned =
        AssignProcessToJobObject(static_cast<HANDLE>(m_jobHandle), process);
    const DWORD error = assigned != FALSE ? 0 : GetLastError();
    CloseHandle(process);
    if (assigned == FALSE) {
        if (errorDetail != nullptr) {
            *errorDetail = win32ErrorMessage(error);
        }
        return false;
    }
    m_jobAssigned = true;
    return true;
#else
    if (errorDetail != nullptr) {
        *errorDetail = QStringLiteral("job objects are not available on this platform");
    }
    return false;
#endif
}

void WorkerProcess::closeJob()
{
#ifdef Q_OS_WIN
    if (m_jobHandle != nullptr) {
        // KILL_ON_JOB_CLOSE means this also terminates a worker that is still
        // alive, so the job can never outlive its owner.
        CloseHandle(static_cast<HANDLE>(m_jobHandle));
        m_jobHandle = nullptr;
    }
#endif
    m_jobAssigned = false;
}

quint64 WorkerProcess::jobPeakMemory() const
{
#ifdef Q_OS_WIN
    if (m_jobHandle == nullptr) {
        return 0;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    if (QueryInformationJobObject(static_cast<HANDLE>(m_jobHandle),
                                  JobObjectExtendedLimitInformation,
                                  &info, sizeof(info), nullptr) == FALSE) {
        return 0;
    }
    return static_cast<quint64>(info.PeakProcessMemoryUsed);
#else
    return 0;
#endif
}

quint64 WorkerProcess::appliedMemoryLimit() const
{
#ifdef Q_OS_WIN
    if (m_jobHandle == nullptr) {
        return 0;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    if (QueryInformationJobObject(static_cast<HANDLE>(m_jobHandle),
                                  JobObjectExtendedLimitInformation,
                                  &info, sizeof(info), nullptr) == FALSE) {
        return 0;
    }
    if ((info.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_PROCESS_MEMORY) == 0) {
        return 0;
    }
    return static_cast<quint64>(info.ProcessMemoryLimit);
#else
    return 0;
#endif
}

quint32 WorkerProcess::appliedActiveProcessLimit() const
{
#ifdef Q_OS_WIN
    if (m_jobHandle == nullptr) {
        return 0;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    if (QueryInformationJobObject(static_cast<HANDLE>(m_jobHandle),
                                  JobObjectExtendedLimitInformation,
                                  &info, sizeof(info), nullptr) == FALSE) {
        return 0;
    }
    if ((info.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_ACTIVE_PROCESS) == 0) {
        return 0;
    }
    return info.BasicLimitInformation.ActiveProcessLimit;
#else
    return 0;
#endif
}

quint32 WorkerProcess::appliedUiRestrictions() const
{
#ifdef Q_OS_WIN
    if (m_jobHandle == nullptr) {
        return 0;
    }
    JOBOBJECT_BASIC_UI_RESTRICTIONS info{};
    if (QueryInformationJobObject(static_cast<HANDLE>(m_jobHandle),
                                  JobObjectBasicUIRestrictions,
                                  &info, sizeof(info), nullptr) == FALSE) {
        return 0;
    }
    return static_cast<quint32>(info.UIRestrictionsClass);
#else
    return 0;
#endif
}

} // namespace averunie
