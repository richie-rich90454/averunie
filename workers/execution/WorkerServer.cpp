#include "WorkerServer.h"

#include <QFile>
#include <QJsonValue>

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <utility>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace averunie {

void WorkerServer::registerHandler(const QString &operation, Handler handler)
{
    m_handlers.insert(operation, std::move(handler));
}

void WorkerServer::setMaxFrameSize(qsizetype maxFrameSize)
{
    m_maxFrameSize = maxFrameSize;
}

int WorkerServer::run(QIODevice *input, QIODevice *output, QIODevice *diagnostics)
{
    if (input == nullptr || output == nullptr || diagnostics == nullptr) {
        return 2;
    }

    FrameReader reader(m_maxFrameSize);
    std::array<char, 64 * 1024> buffer{};

    for (;;) {
        const qint64 read = input->read(buffer.data(), static_cast<qint64>(buffer.size()));
        if (read < 0) {
            logDiagnostic(diagnostics, QStringLiteral("Failed to read worker input"));
            return 1;
        }
        if (read == 0) {
            break;
        }

        reader.feed(QByteArray(buffer.data(), static_cast<qsizetype>(read)));
        for (;;) {
            const Result<std::optional<QJsonObject>> next = reader.next();
            if (!next) {
                logDiagnostic(diagnostics, next.error().toString());
                return 1;
            }
            if (!next->has_value()) {
                break;
            }
            handleMessage(next->value(), output);
        }
    }

    if (reader.hasPendingData()) {
        logDiagnostic(diagnostics,
                      QStringLiteral("Worker input ended in the middle of a frame"));
        return 1;
    }
    return 0;
}

int WorkerServer::run()
{
#ifdef Q_OS_WIN
    // The frame header is binary, so the CRT must not translate line endings.
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);
    (void)_setmode(_fileno(stderr), _O_BINARY);
#endif

    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly)) {
        return 2;
    }
    QFile output;
    if (!output.open(stdout, QIODevice::WriteOnly)) {
        return 2;
    }
    QFile diagnostics;
    if (!diagnostics.open(stderr, QIODevice::WriteOnly)) {
        return 2;
    }
    return run(&input, &output, &diagnostics);
}

void WorkerServer::handleMessage(const QJsonObject &message, QIODevice *output)
{
    const Result<Request> request = Request::fromJson(message);
    if (!request) {
        Response response;
        response.jobId = message.value(QStringLiteral("jobId")).toString();
        response.status = ResponseStatus::Error;
        response.errorCode = errorCodeName(request.error().code);
        response.errorMessage = request.error().toString();
        writeResponse(response, output);
        return;
    }

    const auto handlerIt = m_handlers.constFind(request->operation);
    if (handlerIt == m_handlers.constEnd()) {
        Response response;
        response.jobId = request->jobId;
        response.status = ResponseStatus::Error;
        response.errorCode = QStringLiteral("UnsupportedOperation");
        response.errorMessage =
            QStringLiteral("No worker handler is registered for '%1'").arg(request->operation);
        writeResponse(response, output);
        return;
    }

    const Handler handler = handlerIt.value();
    const QString jobId = request->jobId;
    const ProgressCallback progress = [this, output, jobId](int percent) {
        Response response;
        response.jobId = jobId;
        response.status = ResponseStatus::Progress;
        response.progress = std::clamp(percent, 0, 100);
        writeResponse(response, output);
    };

    Response response;
    response.jobId = jobId;
    try {
        const Result<QJsonObject> outcome = handler(*request, progress);
        if (outcome) {
            response.status = ResponseStatus::Ok;
            response.progress = 100;
            response.result = *outcome;
        } else {
            response.status = ResponseStatus::Error;
            response.errorCode = errorCodeName(outcome.error().code);
            response.errorMessage = outcome.error().toString();
        }
    } catch (const std::exception &exception) {
        response.status = ResponseStatus::Error;
        response.errorCode = QStringLiteral("InternalError");
        response.errorMessage = QString::fromUtf8(exception.what());
    } catch (...) {
        response.status = ResponseStatus::Error;
        response.errorCode = QStringLiteral("InternalError");
        response.errorMessage = QStringLiteral("The worker handler threw an unknown exception");
    }
    writeResponse(response, output);
}

void WorkerServer::writeResponse(const Response &response, QIODevice *output)
{
    if (output == nullptr) {
        return;
    }
    output->write(encodeFrame(response.toJson()));
}

void WorkerServer::logDiagnostic(QIODevice *diagnostics, const QString &message)
{
    if (diagnostics == nullptr) {
        return;
    }
    QByteArray line = QByteArrayLiteral("[worker] ") + message.toUtf8();
    if (!line.endsWith('\n')) {
        line.append('\n');
    }
    diagnostics->write(line);
}

} // namespace averunie
