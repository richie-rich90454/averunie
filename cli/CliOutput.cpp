#include "CliOutput.h"

#include <QJsonDocument>

#include <cstdio>

namespace averunie::cli {
namespace {

void writeTo(std::FILE *stream, const QString &text)
{
    const QByteArray bytes = text.toUtf8();
    if (!bytes.isEmpty()) {
        std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stream);
    }
    std::fflush(stream);
}

} // namespace

QString errorCodeName(ErrorCode code)
{
    switch (code) {
    case ErrorCode::General:
        return QStringLiteral("general");
    case ErrorCode::PasswordRequired:
        return QStringLiteral("password-required");
    case ErrorCode::UnsupportedFormat:
        return QStringLiteral("unsupported-format");
    case ErrorCode::FileNotFound:
        return QStringLiteral("file-not-found");
    case ErrorCode::PermissionDenied:
        return QStringLiteral("permission-denied");
    case ErrorCode::InvalidDocument:
        return QStringLiteral("invalid-document");
    case ErrorCode::ResourceLimit:
        return QStringLiteral("resource-limit");
    case ErrorCode::ExternalToolUnavailable:
        return QStringLiteral("external-tool-unavailable");
    }
    return QStringLiteral("general");
}

void writeStdout(const QString &text)
{
    writeTo(stdout, text);
}

void writeStderr(const QString &text)
{
    writeTo(stderr, text);
}

CliOutput::CliOutput(bool json) : m_json(json) {}

void CliOutput::writeResult(const CommandResult &result) const
{
    if (m_json) {
        writeStdout(QString::fromUtf8(
            QJsonDocument(result.json).toJson(QJsonDocument::Indented)));
        if (result.exitCode != ExitCode::Success && !result.text.isEmpty()) {
            writeStderr(result.text + QLatin1Char('\n'));
        }
        return;
    }

    if (result.text.isEmpty()) {
        return;
    }

    QString text = result.text;
    if (!text.endsWith(QLatin1Char('\n'))) {
        text += QLatin1Char('\n');
    }
    if (result.exitCode == ExitCode::Success) {
        writeStdout(text);
    } else {
        writeStderr(text);
    }
}

void CliOutput::progress(const QString &message) const
{
    writeStderr(message + QLatin1Char('\n'));
}

} // namespace averunie::cli
