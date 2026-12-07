#include "CrashHandler.h"

#include "core/logging/Logger.h"
#include "storage/filesystem/AppPaths.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <QSysInfo>
#include <QTextStream>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <exception>

#ifdef Q_OS_WIN
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#endif

#ifndef AVERUNIE_VERSION
#define AVERUNIE_VERSION "0.1.0"
#endif

namespace averunie {
namespace {

constexpr quint32 kTerminateCode = 0xE0000001u;
constexpr int kMaxReportedLogLines = 50;
constexpr int kMaxLogLineLength = 500;

std::atomic_bool g_writing{false};
std::atomic_bool g_installed{false};
std::terminate_handler g_previousTerminate = nullptr;
#ifdef Q_OS_WIN
LPTOP_LEVEL_EXCEPTION_FILTER g_previousFilter = nullptr;
#endif

struct ArtifactContext
{
    quint32 exceptionCode = 0;
    quintptr address = 0;
#ifdef Q_OS_WIN
    EXCEPTION_POINTERS *pointers = nullptr;
#endif
};

QString exceptionCodeText(quint32 code)
{
    switch (code) {
    case 0x80000003u:
        return QStringLiteral("breakpoint");
    case 0xC0000005u:
        return QStringLiteral("access violation");
    case 0xC0000006u:
        return QStringLiteral("in-page I/O error");
    case 0xC0000008u:
        return QStringLiteral("invalid handle");
    case 0xC000001Du:
        return QStringLiteral("illegal instruction");
    case 0xC0000094u:
        return QStringLiteral("integer division by zero");
    case 0xC0000095u:
        return QStringLiteral("integer overflow");
    case 0xC00000FDu:
        return QStringLiteral("stack overflow");
    case 0xC0000374u:
        return QStringLiteral("heap corruption");
    case 0xC0000409u:
        return QStringLiteral("stack buffer overrun or fast fail");
    case 0xE0000001u:
        return QStringLiteral("std::terminate");
    case 0xE06D7363u:
        return QStringLiteral("uncaught C++ exception");
    default:
        return QStringLiteral("unknown exception");
    }
}

QString formatHex(quint64 value)
{
    return QStringLiteral("0x") + QString::number(value, 16).toUpper();
}

/// Removes document paths and password-like values before a log line is
/// copied into a report.
QString sanitizeLogLine(QString line)
{
    if (line.size() > kMaxLogLineLength) {
        line = line.left(kMaxLogLineLength) + QStringLiteral("...");
    }

    static const QRegularExpression secrets(QStringLiteral(
        "(?i)\\b(password|passwd|passphrase|secret|token|api[_-]?key)\\b\\s*[=:]\\s*"
        "(?:\"[^\"]*\"|'[^']*'|\\S+)"));
    line.replace(secrets, QStringLiteral("\\1=<redacted>"));

    static const QRegularExpression windowsPath(
        QStringLiteral("(?:[A-Za-z]:[\\\\/]|\\\\\\\\)[^\\s\"'<>|*?]+"));
    line.replace(windowsPath, QStringLiteral("<path>"));

    static const QRegularExpression posixPath(
        QStringLiteral("(^|\\s)(/(?:[^\\s/'\"]+/)+[^\\s'\"]+)"));
    line.replace(posixPath, QStringLiteral("\\1<path>"));

    return line;
}

QStringList tailLogLines()
{
    const QString path = Logger::logFilePath();
    if (path.isEmpty()) {
        return {};
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }

    constexpr qint64 kTailBytes = 64 * 1024;
    const qint64 start = file.size() > kTailBytes ? file.size() - kTailBytes : 0;
    file.seek(start);
    QByteArray data = file.readAll();
    if (start > 0) {
        // The seek may land in the middle of a line.
        const int newline = data.indexOf('\n');
        if (newline >= 0) {
            data.remove(0, newline + 1);
        }
    }

    QStringList lines = QString::fromUtf8(data).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    while (lines.size() > kMaxReportedLogLines) {
        lines.removeFirst();
    }
    for (QString &line : lines) {
        line = sanitizeLogLine(line);
    }
    return lines;
}

#ifdef Q_OS_WIN
QStringList loadedModuleNames()
{
    QStringList names;
    const HANDLE snapshot =
        CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE) {
        return names;
    }

    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot, &entry) != FALSE) {
        do {
            // szModule is the base name, never the full path.
            names.append(QString::fromWCharArray(entry.szModule));
        } while (Module32NextW(snapshot, &entry) != FALSE);
    }
    CloseHandle(snapshot);
    names.sort(Qt::CaseInsensitive);
    return names;
}

bool writeMiniDump(const QString &path, EXCEPTION_POINTERS *pointers)
{
    const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_WRITE, 0,
                                    nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }

    MINIDUMP_EXCEPTION_INFORMATION info{};
    info.ThreadId = GetCurrentThreadId();
    info.ExceptionPointers = pointers;
    info.ClientPointers = FALSE;

    const BOOL written =
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpNormal,
                          pointers != nullptr ? &info : nullptr, nullptr, nullptr);
    CloseHandle(file);
    return written != FALSE;
}
#endif

QString buildReport(const ArtifactContext &context, const QString &dumpInfo)
{
    QString text;
    QTextStream stream(&text);

    stream << "Averunie crash report\n";
    stream << "=====================\n";
    stream << "Application : Averunie " << AVERUNIE_VERSION << "\n";
    stream << "Timestamp   : "
           << QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) << " UTC\n";
    stream << "Platform    : " << QSysInfo::prettyProductName() << " ("
           << QSysInfo::currentCpuArchitecture() << ")\n";
    stream << "Exception   : " << formatHex(context.exceptionCode) << " ("
           << exceptionCodeText(context.exceptionCode) << ")\n";
    stream << "Address     : " << formatHex(context.address) << "\n";
    if (!dumpInfo.isEmpty()) {
        stream << "Minidump    : " << dumpInfo << "\n";
    }

#ifdef Q_OS_WIN
    const QStringList modules = loadedModuleNames();
    if (!modules.isEmpty()) {
        stream << "\nLoaded modules (" << modules.size() << "):\n";
        for (const QString &module : modules) {
            stream << "  - " << module << "\n";
        }
    }
#endif

    const QStringList logLines = tailLogLines();
    stream << "\nRecent log lines (paths and secrets redacted):\n";
    if (logLines.isEmpty()) {
        stream << "  (none)\n";
    } else {
        for (const QString &line : logLines) {
            stream << "  " << line << "\n";
        }
    }

    stream << "\nPrivacy: this report was generated locally by Averunie and is never\n";
    stream << "sent anywhere. It contains no document contents, document paths or\n";
    stream << "credentials.\n";
    stream.flush();
    return text;
}

bool writeTextFile(const QString &path, const QString &text)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return false;
    }
    file.write(text.toUtf8());
    file.flush();
    return true;
}

QString uniqueBaseName(const QString &directory)
{
    const QString stamp =
        QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    const QString base = QStringLiteral("crash-") + stamp;
    QString candidate = base;
    int suffix = 1;
    while (QFile::exists(QDir(directory).filePath(candidate + QStringLiteral(".txt")))
           || QFile::exists(QDir(directory).filePath(candidate + QStringLiteral(".dmp")))) {
        candidate = base + QStringLiteral("-%1").arg(suffix++);
    }
    return candidate;
}

/// Keeps the newest kMaxRetainedDumps artifact sets and deletes the rest.
void pruneOldArtifacts(const QString &directory)
{
    QDir dir(directory);
    const QFileInfoList entries =
        dir.entryInfoList({QStringLiteral("crash-*.txt"), QStringLiteral("crash-*.dmp")},
                          QDir::Files, QDir::NoSort);

    QHash<QString, QDateTime> newestByName;
    for (const QFileInfo &info : entries) {
        const QString base = info.completeBaseName();
        const QDateTime modified = info.lastModified();
        const auto existing = newestByName.constFind(base);
        if (existing == newestByName.cend() || modified > existing.value()) {
            newestByName.insert(base, modified);
        }
    }

    QList<QPair<QDateTime, QString>> ordered;
    ordered.reserve(newestByName.size());
    for (auto it = newestByName.cbegin(); it != newestByName.cend(); ++it) {
        ordered.append({it.value(), it.key()});
    }
    std::sort(ordered.begin(), ordered.end(), [](const auto &left, const auto &right) {
        if (left.first != right.first) {
            return left.first > right.first;
        }
        return left.second > right.second;
    });

    for (int index = CrashHandler::kMaxRetainedDumps; index < ordered.size(); ++index) {
        const QString base = ordered.at(index).second;
        QFile::remove(dir.filePath(base + QStringLiteral(".txt")));
        QFile::remove(dir.filePath(base + QStringLiteral(".dmp")));
    }
}

QString writeArtifacts(const ArtifactContext &context)
{
    // A crash that happens while writing the report must not recurse.
    if (g_writing.exchange(true)) {
        return {};
    }
    struct ResetGuard
    {
        ~ResetGuard() { g_writing.store(false); }
    } guard;

    const QString directory = CrashHandler::crashDirectory();
    if (!QDir().mkpath(directory)) {
        return {};
    }

    const QString base = uniqueBaseName(directory);
    QString dumpInfo;

#ifdef Q_OS_WIN
    if (context.pointers != nullptr) {
        const QString dumpName = base + QStringLiteral(".dmp");
        const QString dumpPath = QDir(directory).filePath(dumpName);
        if (writeMiniDump(dumpPath, context.pointers)) {
            const qint64 size = QFileInfo(dumpPath).size();
            if (size > CrashHandler::kMaxDumpBytes) {
                QFile::remove(dumpPath);
                dumpInfo = QStringLiteral("omitted (larger than %1 bytes)")
                               .arg(CrashHandler::kMaxDumpBytes);
            } else {
                dumpInfo = QStringLiteral("%1 (%2 bytes)").arg(dumpName).arg(size);
            }
        } else {
            QFile::remove(dumpPath);
            dumpInfo = QStringLiteral("not written (MiniDumpWriteDump failed)");
        }
    }
#endif

    const QString reportPath = QDir(directory).filePath(base + QStringLiteral(".txt"));
    if (!writeTextFile(reportPath, buildReport(context, dumpInfo))) {
        return {};
    }

    pruneOldArtifacts(directory);
    return reportPath;
}

void terminateHandler()
{
    ArtifactContext context;
    context.exceptionCode = kTerminateCode;
    writeArtifacts(context);
    std::_Exit(EXIT_FAILURE);
}

#ifdef Q_OS_WIN
LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS *info)
{
    ArtifactContext context;
    if (info != nullptr && info->ExceptionRecord != nullptr) {
        context.exceptionCode = info->ExceptionRecord->ExceptionCode;
        context.address = reinterpret_cast<quintptr>(info->ExceptionRecord->ExceptionAddress);
        context.pointers = info;
    } else {
        context.exceptionCode = kTerminateCode;
    }
    writeArtifacts(context);
    // Terminate without the Windows Error Reporting dialog.
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

} // namespace

void CrashHandler::install()
{
    if (g_installed.exchange(true)) {
        return;
    }
#ifdef Q_OS_WIN
    g_previousFilter = SetUnhandledExceptionFilter(&unhandledExceptionFilter);
#endif
    g_previousTerminate = std::set_terminate(&terminateHandler);
    QDir().mkpath(crashDirectory());
}

void CrashHandler::uninstall()
{
    if (!g_installed.exchange(false)) {
        return;
    }
#ifdef Q_OS_WIN
    SetUnhandledExceptionFilter(g_previousFilter);
#endif
    std::set_terminate(g_previousTerminate);
}

bool CrashHandler::isInstalled()
{
    return g_installed.load();
}

QString CrashHandler::writeReportForException(quint32 exceptionCode, quintptr address)
{
    ArtifactContext context;
    context.exceptionCode = exceptionCode;
    context.address = address;
    return writeArtifacts(context);
}

QString CrashHandler::crashDirectory()
{
    QString base = AppPaths::logDirectory();
    if (base.isEmpty()) {
        base = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                   .filePath(QStringLiteral("Averunie"));
    }
    return QDir(base).filePath(QStringLiteral("crashes"));
}

} // namespace averunie
