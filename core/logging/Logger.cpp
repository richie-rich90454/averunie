#include "Logger.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QTextStream>
#include <QtGlobal>

#include <cstdio>

namespace averunie {
namespace {

QMutex g_mutex;
QFile g_logFile;
QString g_logPath;
QtMessageHandler g_previousHandler = nullptr;
constexpr qint64 kMaximumLogSize = 5 * 1024 * 1024;
constexpr int kRetainedLogs = 3;

void rotateIfNeeded()
{
    if (g_logFile.size() < kMaximumLogSize) {
        return;
    }
    g_logFile.close();
    for (int index = kRetainedLogs - 1; index >= 1; --index) {
        const QString older = g_logPath + QStringLiteral(".%1").arg(index);
        const QString newer = g_logPath + QStringLiteral(".%1").arg(index + 1);
        if (QFile::exists(older)) {
            QFile::remove(newer);
            QFile::rename(older, newer);
        }
    }
    QFile::remove(g_logPath + QStringLiteral(".1"));
    QFile::rename(g_logPath, g_logPath + QStringLiteral(".1"));
    if (!g_logFile.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        std::fputs("Averunie: could not reopen the log file after rotation\n", stderr);
    }
}

void messageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    QMutexLocker locker(&g_mutex);
    const char *level = "info";
    switch (type) {
    case QtDebugMsg:
        level = "debug";
        break;
    case QtInfoMsg:
        level = "info";
        break;
    case QtWarningMsg:
        level = "warning";
        break;
    case QtCriticalMsg:
        level = "critical";
        break;
    case QtFatalMsg:
        level = "fatal";
        break;
    }

    const QString line = QStringLiteral("%1 [%2] %3%4\n")
                             .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
                                  QString::fromLatin1(level),
                                  message,
                                  context.category != nullptr
                                      ? QStringLiteral(" (%1)").arg(QString::fromLatin1(context.category))
                                      : QString());

    if (g_logFile.isOpen()) {
        g_logFile.write(line.toUtf8());
        g_logFile.flush();
        rotateIfNeeded();
    }
    if (type == QtFatalMsg) {
        std::fputs(qPrintable(line), stderr);
        std::abort();
    }
}

} // namespace

void Logger::install(const QString &logDirectory)
{
    QDir().mkpath(logDirectory);
    g_logPath = QDir(logDirectory).filePath(QStringLiteral("averunie.log"));
    g_logFile.setFileName(g_logPath);
    if (!g_logFile.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        std::fputs("Averunie: could not open the log file; diagnostics go to stderr\n", stderr);
    }
    g_previousHandler = qInstallMessageHandler(messageHandler);
    qInfo() << "Averunie starting";
}

void Logger::shutdown()
{
    QMutexLocker locker(&g_mutex);
    if (g_previousHandler != nullptr) {
        qInstallMessageHandler(g_previousHandler);
        g_previousHandler = nullptr;
    }
    if (g_logFile.isOpen()) {
        g_logFile.close();
    }
}

QString Logger::logFilePath()
{
    return g_logPath;
}

} // namespace averunie
