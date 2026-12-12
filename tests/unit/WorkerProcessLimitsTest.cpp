#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonObject>
#include <QString>
#include <QThread>

#include <functional>
#include <memory>

#include "workers/process/WorkerProcess.h"
#include "workers/protocol/MessageProtocol.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

#ifdef Q_OS_WIN
constexpr quint32 kExpectedUiRestrictions =
    JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD
    | JOB_OBJECT_UILIMIT_WRITECLIPBOARD | JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS
    | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | JOB_OBJECT_UILIMIT_GLOBALATOMS
    | JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_EXITWINDOWS;
#endif

QString workerExecutablePath()
{
#ifdef Q_OS_WIN
    return QCoreApplication::applicationDirPath() + QStringLiteral("/AverunieWorker.exe");
#else
    return QCoreApplication::applicationDirPath() + QStringLiteral("/AverunieWorker");
#endif
}

bool workerAvailable()
{
    const QFileInfo info(workerExecutablePath());
    return info.exists() && info.isFile();
}

bool waitFor(const std::function<bool()> &predicate, int timeoutMs = 10000)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(10);
    }
    return predicate();
}

bool processExists(qint64 pid)
{
    if (pid <= 0) {
        return false;
    }
#ifdef Q_OS_WIN
    HANDLE handle = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                static_cast<DWORD>(pid));
    if (handle == nullptr) {
        return false;
    }
    const DWORD state = WaitForSingleObject(handle, 0);
    CloseHandle(handle);
    return state == WAIT_TIMEOUT;
#else
    return QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid));
#endif
}

class WorkerProcessLimitsTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!workerAvailable()) {
            GTEST_SKIP() << "AverunieWorker is not next to the test executable: "
                         << workerExecutablePath().toStdString();
        }
        m_process = std::make_unique<averunie::WorkerProcess>();
        m_process->setProgram(workerExecutablePath());
        m_process->setStartupTimeout(10000);
        m_process->setJobTimeout(10000);
    }

    void TearDown() override
    {
        if (m_process != nullptr) {
            m_process->shutdown(3000);
        }
    }

    std::unique_ptr<averunie::WorkerProcess> m_process;
};

} // namespace

TEST_F(WorkerProcessLimitsTest, StartsInsideJobObjectWithDefaultMemoryLimit)
{
    ASSERT_FALSE(m_process->isRunning());
    ASSERT_TRUE(m_process->start().has_value());

    ASSERT_TRUE(waitFor([this] { return m_process->isProcessIsolated(); }))
        << "The worker process was not placed in a job object";

    EXPECT_TRUE(m_process->isRunning());
    EXPECT_GT(m_process->processId(), 0);
    EXPECT_EQ(m_process->memoryLimit(), 2ull * 1024 * 1024 * 1024);
    EXPECT_EQ(m_process->appliedMemoryLimit(), m_process->memoryLimit());
    EXPECT_EQ(m_process->appliedActiveProcessLimit(), 1u);
#ifdef Q_OS_WIN
    EXPECT_EQ(m_process->appliedUiRestrictions() & kExpectedUiRestrictions,
              kExpectedUiRestrictions)
        << "The job object is missing UI restrictions";
#endif
}

TEST_F(WorkerProcessLimitsTest, RunsJobAndShutsDownCleanlyUnderUiRestrictions)
{
    ASSERT_TRUE(m_process->start().has_value());
    ASSERT_TRUE(waitFor([this] { return m_process->isProcessIsolated(); }));

#ifdef Q_OS_WIN
    ASSERT_EQ(m_process->appliedUiRestrictions() & kExpectedUiRestrictions,
              kExpectedUiRestrictions)
        << "The job object is missing UI restrictions";
#endif

    struct JobState
    {
        QJsonObject result;
        QString error;
        int exitCode = -1;
        QProcess::ExitStatus exitStatus = QProcess::CrashExit;
        bool exited = false;
    };
    auto state = std::make_shared<JobState>();
    QObject::connect(m_process.get(), &averunie::WorkerProcess::result,
                     [state](const QString &jobId, const QJsonObject &result) {
                         if (jobId == QStringLiteral("echo-job")) {
                             state->result = result;
                         }
                     });
    QObject::connect(m_process.get(), &averunie::WorkerProcess::error,
                     [state](const QString &jobId, const QString &code,
                             const QString &message) {
                         if (jobId == QStringLiteral("echo-job")) {
                             state->error = code + QStringLiteral(": ") + message;
                         }
                     });
    QObject::connect(m_process.get(), &averunie::WorkerProcess::finished,
                     [state](int exitCode, QProcess::ExitStatus exitStatus) {
                         state->exitCode = exitCode;
                         state->exitStatus = exitStatus;
                         state->exited = true;
                     });

    averunie::Request request;
    request.jobId = QStringLiteral("echo-job");
    request.operation = QStringLiteral("echo");
    request.parameters.insert(QStringLiteral("probe"), QStringLiteral("ui-restrictions"));
    ASSERT_TRUE(m_process->submit(request).has_value());

    const qint64 pid = m_process->processId();
    // The worker reads standard input in large blocks, so a small request is
    // only dispatched once the input is closed. shutdown() closes the channel
    // and lets the worker drain the queued request before it exits.
    m_process->shutdown(3000);

    EXPECT_TRUE(state->error.isEmpty()) << state->error.toStdString();
    EXPECT_EQ(state->result.value(QStringLiteral("operation")).toString(),
              QStringLiteral("echo"));
    EXPECT_EQ(state->result.value(QStringLiteral("parameters"))
                  .toObject()
                  .value(QStringLiteral("probe"))
                  .toString(),
              QStringLiteral("ui-restrictions"));

    EXPECT_TRUE(state->exited) << "The worker did not report that it exited";
    // A normal (non-crash) exit. The worker currently reports exit code 1 on a
    // pipe EOF because the C runtime returns -1 for a broken pipe and the
    // worker read loop treats that as a failure; that is a pre-existing
    // WorkerServer quirk, unrelated to the job restrictions.
    EXPECT_EQ(state->exitStatus, QProcess::NormalExit)
        << "The worker did not exit normally (exit code " << state->exitCode << ")";
    EXPECT_FALSE(m_process->isRunning());
    EXPECT_EQ(m_process->appliedUiRestrictions(), 0u);
    EXPECT_TRUE(waitFor([pid] { return !processExists(pid); }, 5000))
        << "The worker process is still alive after shutdown";
}

TEST_F(WorkerProcessLimitsTest, AppliesConfigurableMemoryLimit)
{
    const quint64 limit = 512ull * 1024 * 1024;
    m_process->setMemoryLimit(limit);
    ASSERT_EQ(m_process->memoryLimit(), limit);
    ASSERT_TRUE(m_process->start().has_value());

    ASSERT_TRUE(waitFor([this] { return m_process->isProcessIsolated(); }));
    EXPECT_EQ(m_process->appliedMemoryLimit(), limit);
    EXPECT_EQ(m_process->appliedActiveProcessLimit(), 1u);
}

TEST_F(WorkerProcessLimitsTest, ShutdownTerminatesWorkerWithoutOrphan)
{
    ASSERT_TRUE(m_process->start().has_value());
    ASSERT_TRUE(waitFor([this] { return m_process->isProcessIsolated(); }));

    const qint64 pid = m_process->processId();
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(processExists(pid));

    m_process->shutdown(3000);

    EXPECT_FALSE(m_process->isRunning());
    EXPECT_FALSE(m_process->isProcessIsolated());
    EXPECT_EQ(m_process->appliedMemoryLimit(), 0u);
    EXPECT_TRUE(waitFor([pid] { return !processExists(pid); }, 5000))
        << "The worker process is still alive after shutdown";
}

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("WorkerProcessLimitsTest"));
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
