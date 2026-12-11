#include "AppPaths.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace averunie {

bool AppPaths::s_initialized = false;
bool AppPaths::s_portable = false;
QString AppPaths::s_applicationDirectory;
QString AppPaths::s_dataDirectory;
QString AppPaths::s_cacheDirectory;
QString AppPaths::s_logDirectory;
QString AppPaths::s_modelDirectory;
QString AppPaths::s_temporaryDirectory;

namespace {

bool ensureDirectory(const QString &path)
{
    QDir directory;
    return directory.mkpath(path);
}

} // namespace

void AppPaths::initialize(const QString &explicitDataDirectory, bool forcePortable)
{
    if (s_initialized) {
        return;
    }

    s_applicationDirectory = QCoreApplication::applicationDirPath();
    if (s_applicationDirectory.isEmpty()) {
        s_applicationDirectory = QDir::currentPath();
    }

    const bool portableMarker = QFileInfo::exists(
        QDir(s_applicationDirectory).filePath(QStringLiteral("portable.flag")));
    s_portable = forcePortable || portableMarker;

    if (!explicitDataDirectory.isEmpty()) {
        s_dataDirectory = QFileInfo(explicitDataDirectory).absoluteFilePath();
    } else if (portableMarker || forcePortable) {
        s_dataDirectory = QDir(s_applicationDirectory).filePath(QStringLiteral("data"));
    } else {
        s_dataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (s_dataDirectory.isEmpty()) {
            s_dataDirectory = QDir(s_applicationDirectory).filePath(QStringLiteral("data"));
        }
    }

    if (s_portable) {
        s_cacheDirectory = QDir(s_applicationDirectory).filePath(QStringLiteral("cache"));
    } else if (!explicitDataDirectory.isEmpty()) {
        s_cacheDirectory = QDir(s_dataDirectory).filePath(QStringLiteral("cache"));
    } else {
        s_cacheDirectory = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    }
    if (s_cacheDirectory.isEmpty()) {
        s_cacheDirectory = QDir(s_dataDirectory).filePath(QStringLiteral("cache"));
    }

    s_logDirectory = QDir(s_dataDirectory).filePath(QStringLiteral("logs"));
    s_modelDirectory = s_portable
        ? QDir(s_applicationDirectory).filePath(QStringLiteral("models"))
        : QDir(s_dataDirectory).filePath(QStringLiteral("models"));
    s_temporaryDirectory = QDir(s_cacheDirectory).filePath(QStringLiteral("temp"));

    ensureDirectory(s_dataDirectory);
    ensureDirectory(s_cacheDirectory);
    ensureDirectory(s_logDirectory);
    ensureDirectory(s_modelDirectory);
    ensureDirectory(s_temporaryDirectory);

    // Remove leftovers from a previous crashed session. Only files older than
    // a day are touched, so a concurrently running instance keeps its own
    // temporary files.
    const QDateTime threshold = QDateTime::currentDateTime().addDays(-1);
    for (const QFileInfo &entry : QDir(s_temporaryDirectory).entryInfoList(
             {QStringLiteral("averunie-*")}, QDir::Files)) {
        if (entry.lastModified() < threshold) {
            QFile::remove(entry.absoluteFilePath());
        }
    }

    s_initialized = true;
}

void AppPaths::shutdown()
{
    QDir(s_temporaryDirectory).removeRecursively();
    s_initialized = false;
}

QString AppPaths::applicationDirectory() { return s_applicationDirectory; }
QString AppPaths::dataDirectory() { return s_dataDirectory; }
QString AppPaths::cacheDirectory() { return s_cacheDirectory; }
QString AppPaths::logDirectory() { return s_logDirectory; }
QString AppPaths::modelDirectory() { return s_modelDirectory; }
QString AppPaths::temporaryDirectory() { return s_temporaryDirectory; }
QString AppPaths::databasePath() { return QDir(s_dataDirectory).filePath(QStringLiteral("averunie.db")); }
QString AppPaths::licenseDirectory() { return QDir(s_applicationDirectory).filePath(QStringLiteral("licenses")); }
bool AppPaths::isPortable() { return s_portable; }

} // namespace averunie
