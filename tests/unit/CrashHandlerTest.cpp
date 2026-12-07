#include <gtest/gtest.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <chrono>
#include <filesystem>

#include "core/crash/CrashHandler.h"
#include "core/logging/Logger.h"
#include "storage/filesystem/AppPaths.h"

using namespace averunie;

namespace {

std::filesystem::path nativePath(const QString &path)
{
#ifdef Q_OS_WIN
    return std::filesystem::path(path.toStdWString());
#else
    return std::filesystem::path(path.toStdString());
#endif
}

void setModifiedSecondsAgo(const QString &path, int seconds)
{
    const auto modified = std::filesystem::file_time_type::clock::now()
        - std::chrono::seconds(seconds);
    std::filesystem::last_write_time(nativePath(path), modified);
}

QString readAll(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

class CrashHandlerTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_directory.isValid());
        AppPaths::initialize(m_directory.path(), true);
    }

    void TearDown() override
    {
        Logger::shutdown();
        CrashHandler::uninstall();
        AppPaths::shutdown();
    }

    QTemporaryDir m_directory;
};

} // namespace

TEST_F(CrashHandlerTest, InstallAndUninstallAreIdempotent)
{
    EXPECT_FALSE(CrashHandler::isInstalled());
    CrashHandler::install();
    EXPECT_TRUE(CrashHandler::isInstalled());
    CrashHandler::install();
    EXPECT_TRUE(CrashHandler::isInstalled());
    CrashHandler::uninstall();
    EXPECT_FALSE(CrashHandler::isInstalled());
    CrashHandler::uninstall();
    EXPECT_FALSE(CrashHandler::isInstalled());
}

TEST_F(CrashHandlerTest, WritesTextReportForSyntheticException)
{
    const QString report = CrashHandler::writeReportForException(0xC0000005u, 0x1234u);
    ASSERT_FALSE(report.isEmpty());
    ASSERT_TRUE(QFileInfo::exists(report));
    EXPECT_TRUE(report.startsWith(CrashHandler::crashDirectory()));
    EXPECT_TRUE(report.endsWith(QStringLiteral(".txt")));

    const QString text = readAll(report);
    ASSERT_FALSE(text.isEmpty());
    EXPECT_TRUE(text.contains(QStringLiteral("Averunie crash report")));
    EXPECT_TRUE(text.contains(QStringLiteral("0xC0000005")));
    EXPECT_TRUE(text.contains(QStringLiteral("access violation"), Qt::CaseInsensitive));
    EXPECT_TRUE(text.contains(QStringLiteral("0x1234")));
    EXPECT_TRUE(text.contains(QStringLiteral("never"), Qt::CaseInsensitive));
}

TEST_F(CrashHandlerTest, RetentionKeepsNewestTenCrashSets)
{
    const QDir directory(CrashHandler::crashDirectory());
    ASSERT_TRUE(QDir().mkpath(directory.path()));

    // Twelve pre-existing dumps, oldest first.
    for (int index = 0; index < 12; ++index) {
        const QString path = directory.filePath(
            QStringLiteral("crash-old-%1.dmp").arg(index, 2, 10, QLatin1Char('0')));
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
        setModifiedSecondsAgo(path, 1000 + (12 - index));
    }

    const QString report = CrashHandler::writeReportForException(0xC0000005u, 0);
    ASSERT_FALSE(report.isEmpty());

    EXPECT_LE(directory.entryList({QStringLiteral("crash-*.dmp")}, QDir::Files).size(),
              CrashHandler::kMaxRetainedDumps);
    EXPECT_FALSE(QFileInfo::exists(directory.filePath(QStringLiteral("crash-old-00.dmp"))));
    EXPECT_FALSE(QFileInfo::exists(directory.filePath(QStringLiteral("crash-old-01.dmp"))));
    EXPECT_FALSE(QFileInfo::exists(directory.filePath(QStringLiteral("crash-old-02.dmp"))));
    EXPECT_TRUE(QFileInfo::exists(directory.filePath(QStringLiteral("crash-old-11.dmp"))));
}

TEST_F(CrashHandlerTest, ReportRedactsDocumentPathsAndPasswordsFromLog)
{
    Logger::install(AppPaths::logDirectory());
    qInfo().noquote()
        << QStringLiteral("opened C:\\Users\\someone\\Documents\\secret-document.pdf");
    qInfo().noquote()
        << QStringLiteral("password=hunter2 for /home/someone/private/notes.pdf");

    const QString report = CrashHandler::writeReportForException(0xC0000009u, 0);
    ASSERT_FALSE(report.isEmpty());

    const QString text = readAll(report);
    ASSERT_FALSE(text.isEmpty());
    EXPECT_FALSE(text.contains(QStringLiteral("secret-document.pdf")));
    EXPECT_FALSE(text.contains(QStringLiteral("notes.pdf")));
    EXPECT_FALSE(text.contains(QStringLiteral("hunter2")));
    EXPECT_FALSE(text.contains(QStringLiteral("C:\\Users\\someone")));
    EXPECT_TRUE(text.contains(QStringLiteral("<path>")));
    EXPECT_TRUE(text.contains(QStringLiteral("<redacted>")));
}

TEST_F(CrashHandlerTest, TextReportIsPortableAndMinidumpIsWindowsOnly)
{
#ifdef Q_OS_WIN
    EXPECT_TRUE(CrashHandler::kSupportsMinidump);
#else
    EXPECT_FALSE(CrashHandler::kSupportsMinidump);
#endif

    const QString report = CrashHandler::writeReportForException(0xE06D7363u, 0);
    ASSERT_FALSE(report.isEmpty());
    EXPECT_TRUE(QFileInfo::exists(report));

#ifndef Q_OS_WIN
    // Outside Windows only the text report may ever be produced.
    const QDir directory(CrashHandler::crashDirectory());
    EXPECT_TRUE(directory.entryList({QStringLiteral("*.dmp")}, QDir::Files).isEmpty());
#endif
}
