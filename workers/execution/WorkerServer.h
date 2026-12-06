#pragma once

#include <QHash>
#include <QString>

#include <functional>

#include "core/errors/Result.h"
#include "workers/protocol/MessageProtocol.h"

class QIODevice;

namespace averunie {

/// Request dispatcher for the worker executable.
///
/// Requests are read from an input device, routed to a registered handler and
/// answered on an output device. Diagnostics never touch the protocol stream:
/// they go to the separate diagnostics device (stderr in production).
class WorkerServer
{
public:
    using ProgressCallback = std::function<void(int)>;
    using Handler = std::function<Result<QJsonObject>(const Request &, ProgressCallback)>;

    WorkerServer() = default;

    void registerHandler(const QString &operation, Handler handler);
    void setMaxFrameSize(qsizetype maxFrameSize);

    /// Serves requests until the input device reaches EOF. Returns 0 on a clean
    /// shutdown and a non-zero process exit code on a protocol or I/O failure.
    int run(QIODevice *input, QIODevice *output, QIODevice *diagnostics);

    /// Convenience overload that uses stdin, stdout and stderr.
    int run();

private:
    void handleMessage(const QJsonObject &message, QIODevice *output);
    void writeResponse(const Response &response, QIODevice *output);
    void logDiagnostic(QIODevice *diagnostics, const QString &message);

    QHash<QString, Handler> m_handlers;
    qsizetype m_maxFrameSize = kDefaultMaxFrameSize;
};

} // namespace averunie
