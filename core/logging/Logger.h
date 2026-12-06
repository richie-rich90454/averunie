#pragma once

#include <QString>

namespace averunie {

/// Installs a thread-safe file logger that writes to the application log
/// directory. Diagnostics never include document passwords.
class Logger
{
public:
    static void install(const QString &logDirectory);
    static void shutdown();
    [[nodiscard]] static QString logFilePath();
};

} // namespace averunie
