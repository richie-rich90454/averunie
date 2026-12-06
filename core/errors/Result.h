#pragma once

#include <QString>

#include <expected>
#include <utility>

namespace averunie {

/// Machine-readable classification of a failure, so callers can react
/// (for example by asking for a PDF password) without parsing messages.
enum class ErrorCode
{
    General,
    PasswordRequired,
    UnsupportedFormat,
    FileNotFound,
    PermissionDenied,
    InvalidDocument,
    ResourceLimit,
    ExternalToolUnavailable
};

/// Recoverable failure carrying a human-readable, user-facing message.
struct Error
{
    ErrorCode code = ErrorCode::General;
    QString message;
    QString detail;

    [[nodiscard]] QString toString() const
    {
        return detail.isEmpty() ? message : message + QStringLiteral(": ") + detail;
    }
};

template <typename T>
using Result = std::expected<T, Error>;

using Status = std::expected<void, Error>;

inline Error makeError(QString message, QString detail = {})
{
    return Error{ErrorCode::General, std::move(message), std::move(detail)};
}

inline std::unexpected<Error> fail(QString message, QString detail = {})
{
    return std::unexpected(makeError(std::move(message), std::move(detail)));
}

inline std::unexpected<Error> fail(ErrorCode code, QString message, QString detail = {})
{
    return std::unexpected(Error{code, std::move(message), std::move(detail)});
}

} // namespace averunie
