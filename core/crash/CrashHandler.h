#pragma once

#include <QString>
#include <QtGlobal>

namespace averunie {

/// Writes strictly local crash diagnostics. Nothing is ever sent anywhere.
///
/// Privacy: a generated report contains only the application version, a
/// timestamp, the exception code and address, the base names of loaded
/// modules, and the tail of the local log with file paths and password-like
/// values redacted. Document contents, document paths and credentials are
/// never written, and no crash report leaves the machine.
class CrashHandler
{
public:
    /// Number of crash artifact sets (report plus optional dump) kept on disk.
    static constexpr int kMaxRetainedDumps = 10;
    /// A single minidump larger than this is discarded instead of retained.
    static constexpr qint64 kMaxDumpBytes = 32 * 1024 * 1024;

#ifdef Q_OS_WIN
    static constexpr bool kSupportsMinidump = true;
#else
    static constexpr bool kSupportsMinidump = false;
#endif

    /// Installs the platform crash hooks. Safe to call more than once.
    static void install();
    /// Restores the previous hooks. Safe to call more than once.
    static void uninstall();
    [[nodiscard]] static bool isInstalled();

    /// Writes the same text report the crash filter produces, without
    /// crashing. Used by tests and diagnostics. Returns the report path, or
    /// an empty string when nothing could be written.
    static QString writeReportForException(quint32 exceptionCode, quintptr address);

    /// Directory receiving crash reports and dumps.
    [[nodiscard]] static QString crashDirectory();
};

} // namespace averunie
