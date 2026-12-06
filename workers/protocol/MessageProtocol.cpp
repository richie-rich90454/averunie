#include "MessageProtocol.h"

#include <QIODevice>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QtEndian>

#include <algorithm>
#include <utility>

namespace averunie {

namespace {

constexpr auto kJobId = "jobId";
constexpr auto kOperation = "operation";
constexpr auto kInputPath = "inputPath";
constexpr auto kOutputPath = "outputPath";
constexpr auto kParameters = "parameters";
constexpr auto kProtocolVersionKey = "protocolVersion";
constexpr auto kStatus = "status";
constexpr auto kProgress = "progress";
constexpr auto kResult = "result";
constexpr auto kErrorCode = "errorCode";
constexpr auto kErrorMessage = "errorMessage";

} // namespace

QString responseStatusName(ResponseStatus status)
{
    switch (status) {
    case ResponseStatus::Ok:
        return QStringLiteral("ok");
    case ResponseStatus::Progress:
        return QStringLiteral("progress");
    case ResponseStatus::Error:
        return QStringLiteral("error");
    }
    return QStringLiteral("error");
}

std::optional<ResponseStatus> responseStatusFromName(const QString &name)
{
    if (name == QStringLiteral("ok")) {
        return ResponseStatus::Ok;
    }
    if (name == QStringLiteral("progress")) {
        return ResponseStatus::Progress;
    }
    if (name == QStringLiteral("error")) {
        return ResponseStatus::Error;
    }
    return std::nullopt;
}

QString errorCodeName(ErrorCode code)
{
    switch (code) {
    case ErrorCode::General:
        return QStringLiteral("General");
    case ErrorCode::PasswordRequired:
        return QStringLiteral("PasswordRequired");
    case ErrorCode::UnsupportedFormat:
        return QStringLiteral("UnsupportedFormat");
    case ErrorCode::FileNotFound:
        return QStringLiteral("FileNotFound");
    case ErrorCode::PermissionDenied:
        return QStringLiteral("PermissionDenied");
    case ErrorCode::InvalidDocument:
        return QStringLiteral("InvalidDocument");
    case ErrorCode::ResourceLimit:
        return QStringLiteral("ResourceLimit");
    case ErrorCode::ExternalToolUnavailable:
        return QStringLiteral("ExternalToolUnavailable");
    }
    return QStringLiteral("General");
}

QJsonObject Request::toJson() const
{
    return QJsonObject{
        {QString::fromLatin1(kJobId), jobId},
        {QString::fromLatin1(kOperation), operation},
        {QString::fromLatin1(kInputPath), inputPath},
        {QString::fromLatin1(kOutputPath), outputPath},
        {QString::fromLatin1(kParameters), parameters},
        {QString::fromLatin1(kProtocolVersionKey), static_cast<int>(protocolVersion)},
    };
}

Result<Request> Request::fromJson(const QJsonObject &object)
{
    const int version = object.value(QString::fromLatin1(kProtocolVersionKey)).toInt(-1);
    if (version != static_cast<int>(kProtocolVersion)) {
        return fail(ErrorCode::UnsupportedFormat,
                    QStringLiteral("Unsupported worker protocol version"),
                    QString::number(version));
    }

    Request request;
    request.protocolVersion = static_cast<quint32>(version);
    request.jobId = object.value(QString::fromLatin1(kJobId)).toString();
    request.operation = object.value(QString::fromLatin1(kOperation)).toString();
    request.inputPath = object.value(QString::fromLatin1(kInputPath)).toString();
    request.outputPath = object.value(QString::fromLatin1(kOutputPath)).toString();

    const QJsonValue parameters = object.value(QString::fromLatin1(kParameters));
    if (parameters.isUndefined() || parameters.isNull()) {
        request.parameters = QJsonObject{};
    } else if (parameters.isObject()) {
        request.parameters = parameters.toObject();
    } else {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Invalid worker request"),
                    QStringLiteral("'parameters' must be a JSON object"));
    }

    if (request.jobId.isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Invalid worker request"),
                    QStringLiteral("'jobId' must not be empty"));
    }
    if (request.operation.isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Invalid worker request"),
                    QStringLiteral("'operation' must not be empty"));
    }
    return request;
}

QJsonObject Response::toJson() const
{
    QJsonObject object{
        {QString::fromLatin1(kJobId), jobId},
        {QString::fromLatin1(kStatus), responseStatusName(status)},
        {QString::fromLatin1(kProgress), progress},
    };
    if (!result.isEmpty()) {
        object.insert(QString::fromLatin1(kResult), result);
    }
    if (!errorCode.isEmpty()) {
        object.insert(QString::fromLatin1(kErrorCode), errorCode);
    }
    if (!errorMessage.isEmpty()) {
        object.insert(QString::fromLatin1(kErrorMessage), errorMessage);
    }
    return object;
}

Result<Response> Response::fromJson(const QJsonObject &object)
{
    Response response;
    response.jobId = object.value(QString::fromLatin1(kJobId)).toString();
    response.progress = std::clamp(object.value(QString::fromLatin1(kProgress)).toInt(0), 0, 100);
    response.result = object.value(QString::fromLatin1(kResult)).toObject();
    response.errorCode = object.value(QString::fromLatin1(kErrorCode)).toString();
    response.errorMessage = object.value(QString::fromLatin1(kErrorMessage)).toString();

    const QString status = object.value(QString::fromLatin1(kStatus)).toString();
    const std::optional<ResponseStatus> parsedStatus = responseStatusFromName(status);
    if (!parsedStatus.has_value()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Invalid worker response"),
                    QStringLiteral("Unknown status '%1'").arg(status));
    }
    response.status = *parsedStatus;

    if (response.jobId.isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Invalid worker response"),
                    QStringLiteral("'jobId' must not be empty"));
    }
    return response;
}

QByteArray encodeFrame(const QJsonObject &message)
{
    const QByteArray payload = QJsonDocument(message).toJson(QJsonDocument::Compact);
    QByteArray frame(kFrameHeaderSize, '\0');
    qToBigEndian<quint64>(static_cast<quint64>(payload.size()),
                         reinterpret_cast<uchar *>(frame.data()));
    frame.append(payload);
    return frame;
}

FrameReader::FrameReader(qsizetype maxFrameSize) : m_maxFrameSize(maxFrameSize) {}

void FrameReader::feed(const QByteArray &data)
{
    m_buffer.append(data);
}

void FrameReader::clear()
{
    m_buffer.clear();
}

Result<std::optional<QJsonObject>> FrameReader::next()
{
    if (m_buffer.size() < kFrameHeaderSize) {
        return std::optional<QJsonObject>{};
    }

    const quint64 length = qFromBigEndian<quint64>(
        reinterpret_cast<const uchar *>(m_buffer.constData()));

    if (length == 0) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Invalid worker frame"),
                    QStringLiteral("The payload is empty"));
    }
    if (length > static_cast<quint64>(m_maxFrameSize)) {
        return fail(ErrorCode::ResourceLimit,
                    QStringLiteral("Worker frame exceeds the size limit"),
                    QStringLiteral("%1 bytes (limit %2)").arg(length).arg(m_maxFrameSize));
    }

    const quint64 buffered = static_cast<quint64>(m_buffer.size() - kFrameHeaderSize);
    if (buffered < length) {
        return std::optional<QJsonObject>{};
    }

    const qsizetype payloadSize = static_cast<qsizetype>(length);
    const QByteArray payload = m_buffer.mid(kFrameHeaderSize, payloadSize);
    m_buffer.remove(0, kFrameHeaderSize + payloadSize);

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Invalid worker frame JSON"),
                    parseError.errorString());
    }
    if (!document.isObject()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Invalid worker frame"),
                    QStringLiteral("Expected a JSON object"));
    }
    return std::optional<QJsonObject>{document.object()};
}

Result<std::optional<QJsonObject>> FrameReader::readFrom(QIODevice *device)
{
    if (device == nullptr) {
        return fail(QStringLiteral("Cannot read a worker frame from a null device"));
    }
    m_buffer.append(device->readAll());
    return next();
}

bool FrameReader::hasPendingData() const
{
    return !m_buffer.isEmpty();
}

} // namespace averunie
