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

    [[nodiscard]] Status start();
    [[nodiscard]] bool isRunning() const;

    /// Queues a request. Requests are written one at a time; the next request
    /// starts when the active job reports a final result or error.
    [[nodiscard]] Status submit(const Request &request);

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
    void onFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onStartupTimeout();
    void onJobTimeout();

    void handleResponse(const QJsonObject &message);
    void startNextJob();
    void failActiveJob(const QString &code, const QString &message);
    void failQueuedJobs(const QString &code, const QString &message);
    void forceStop();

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
};

} // namespace averunie
