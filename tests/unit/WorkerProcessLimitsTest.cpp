#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QString>
#include <QThread>

#include <functional>
#include <memory>

#include "workers/process/WorkerProcess.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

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
