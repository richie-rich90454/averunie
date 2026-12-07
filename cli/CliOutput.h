#pragma once

#include <QJsonObject>
#include <QString>

#include "core/errors/Result.h"

namespace averunie::cli {

/// Process exit codes shared by every command.
enum class ExitCode : int
{
    Success = 0,
    Usage = 1,
    Processing = 2,
    Unsupported = 3,
    Interrupted = 130
};

/// One command outcome: the exit code plus both renderings of the result.
struct CommandResult
{
    ExitCode exitCode = ExitCode::Success;
    QJsonObject json;
    QString text;
};

[[nodiscard]] QString errorCodeName(ErrorCode code);

/// Raw UTF-8 writers, so output encoding never depends on the locale.
void writeStdout(const QString &text);
void writeStderr(const QString &text);

class CliOutput
{
public:
    explicit CliOutput(bool json);

    [[nodiscard]] bool json() const { return m_json; }

    void writeResult(const CommandResult &result) const;
    /// Progress and diagnostics always go to stderr, never into JSON output.
    void progress(const QString &message) const;

private:
    bool m_json = false;
};

} // namespace averunie::cli
