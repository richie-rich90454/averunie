#pragma once

#include <QObject>
#include <QProcess>
#include <QQueue>
#include <QStringList>
#include <QTimer>

#include <optional>

#include "core/errors/Result.h"
#include "workers/protocol/MessageProtocol.h"

namespace averunie {

/// Owns a single AverunieWorker child process and speaks the framed JSON
/// protocol with it.
///
/// The child is always launched from an explicit program and argument list
/// (never through a shell). It is terminated gracefully on shutdown and
/// forcefully if it does not exit in time, so no worker is left behind.
///
/// Isolation on Windows: the process is placed in a Job Object with
/// JOB_OBJECT_LIMIT_PROCESS_MEMORY (default 2 GiB), JOB_OBJECT_LIMIT_ACTIVE_PROCESS
/// set to 1 (the worker itself, so it cannot create child processes) and
/// JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE (closing the job, including when the GUI
/// exits, kills the worker). The job handle is closed on shutdown and in the
/// destructor. The memory cap is enforced by the kernel as an allocation
/// failure inside the worker rather than an immediate kill, so exceeding it
/// shows up as a crashed/exited worker and is reported with ResourceLimit when
/// the job's peak memory reaches the configured cap.
///
/// The same job also carries JOBOBJECT_BASIC_UI_RESTRICTIONS. These are enforced
/// by the kernel on USER objects: the worker cannot use the GUI's windows or
/// clipboard, cannot change system parameters or display settings, cannot
/// create global atoms or desktops and cannot shut the machine down. See
/// appliedUiRestrictions() for the exact set.
///
/// Limits of this isolation: it does not sandbox the filesystem, block network
/// access or drop privileges. The worker runs with the GUI's own token, so it
/// can still read and write any file and reach any host the user can; the UI
/// restrictions only keep it away from the GUI's windows, clipboard and system
/// settings. Real isolation needs an AppContainer or a restricted token with a
/// capability SID, plus filesystem ACLs (and a network capability set), none of
/// which this class creates.
class WorkerProcess : public QObject
{
    Q_OBJECT

public:
    explicit WorkerProcess(QObject *parent = nullptr);
    ~WorkerProcess() override;

    void setProgram(const QString &program);
    void setArguments(const QStringList &arguments);

    /// Time allowed between QProcess::start() and QProcess::started.
    void setStartupTimeout(int milliseconds);
    /// Time allowed for one job without any response. Zero disables the limit.
    void setJobTimeout(int milliseconds);

    /// Upper bound on committed memory for the worker process, in bytes.
    /// Applied through the Windows Job Object at start (and updated live when
    /// the worker is already running). Defaults to 2 GiB. Zero disables the
    /// memory limit, which is not recommended for untrusted documents.
    void setMemoryLimit(quint64 bytes);
    [[nodiscard]] quint64 memoryLimit() const { return m_memoryLimitBytes; }

    /// Memory limit currently stored in the Job Object, or 0 when no job is
    /// active or the platform has no Job Objects.
    [[nodiscard]] quint64 appliedMemoryLimit() const;

    /// Active-process limit currently stored in the Job Object (1 means the
    /// worker cannot create children), or 0 when unavailable.
    [[nodiscard]] quint32 appliedActiveProcessLimit() const;

    /// Bitmask of the Job Object UI restrictions actually applied to the worker
    /// (JOBOBJECT_BASIC_UI_RESTRICTIONS.UIRestrictionsClass), or 0 when no job is
    /// active or the platform has no Job Objects. The worker is launched with:
    /// - JOB_OBJECT_UILIMIT_HANDLES: cannot use USER handles (windows, menus,
    ///   hooks) owned by processes outside the job, so it cannot drive or
    ///   inspect the GUI's windows.
    /// - JOB_OBJECT_UILIMIT_READCLIPBOARD: cannot read the clipboard.
    /// - JOB_OBJECT_UILIMIT_WRITECLIPBOARD: cannot write the clipboard.
    /// - JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS: cannot change system-wide
    ///   settings through SystemParametersInfo.
    /// - JOB_OBJECT_UILIMIT_DISPLAYSETTINGS: cannot change display settings.
    /// - JOB_OBJECT_UILIMIT_GLOBALATOMS: cannot add global atoms, so it cannot
    ///   publish state that other processes could observe.
    /// - JOB_OBJECT_UILIMIT_DESKTOP: cannot create or switch desktops.
    /// - JOB_OBJECT_UILIMIT_EXITWINDOWS: cannot shut down or restart Windows.
    [[nodiscard]] quint32 appliedUiRestrictions() const;

    /// True while the worker runs inside the Job Object. Always false on
    /// platforms without Job Objects.
    [[nodiscard]] bool isProcessIsolated() const { return m_jobAssigned; }

    /// Operating-system process id of the worker, or 0 when it is not running.
    [[nodiscard]] qint64 processId() const;

    [[nodiscard]] Status start();
    [[nodiscard]] bool isRunning() const;

    /// Queues a request. Requests are written one at a time; the next request
    /// starts when the active job reports a final result or error.
    [[nodiscard]] Status submit(const Request &request);

    /// Cancels one outstanding job. The protocol has no per-job cancel frame,
    /// so an active job is cancelled by terminating the worker process (and
    /// reporting the job with the code "Canceled"); queued jobs then fail with
    /// "WorkerStopped". A queued job is removed without stopping the worker.
    /// Returns true when the job was outstanding.
    bool cancel(const QString &jobId);

    /// Closes the write channel, asks the process to exit, then kills it if it
    /// is still alive after gracefulTimeoutMs. Blocks until the process is gone.
    void shutdown(int gracefulTimeoutMs = 3000);
    void kill();

signals:
    void started();
    void startupFailed(const QString &message);
    void progress(const QString &jobId, int percent);
    void result(const QString &jobId, const QJsonObject &result);
    void error(const QString &jobId, const QString &code, const QString &message);
    void diagnosticMessage(const QString &message);
    void finished(int exitCode, QProcess::ExitStatus exitStatus);

private:
    void onReadyReadStandardOutput();
    void onReadyReadStandardError();
    void onProcessError(QProcess::ProcessError error);
    void onProcessStarted();
    void onFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onStartupTimeout();
    void onJobTimeout();

    void handleResponse(const QJsonObject &message);
    void startNextJob();
    void failActiveJob(const QString &code, const QString &message);
    void failQueuedJobs(const QString &code, const QString &message);
    void forceStop();

    bool createJob();
    bool applyJobLimits();
    bool applyUiRestrictions();
    bool assignProcessToJob(QString *errorDetail = nullptr);
    void closeJob();
    [[nodiscard]] quint64 jobPeakMemory() const;

    QProcess m_process;
    FrameReader m_reader;
    QTimer m_startupTimer;
    QTimer m_jobTimer;
    QQueue<Request> m_queue;
    std::optional<Request> m_activeJob;
    QString m_program;
    QStringList m_arguments;
    int m_startupTimeoutMs = 10000;
    int m_jobTimeoutMs = 300000;
    quint64 m_memoryLimitBytes = 2ull * 1024 * 1024 * 1024;
    void *m_jobHandle = nullptr;
    bool m_jobAssigned = false;
};

} // namespace averunie
