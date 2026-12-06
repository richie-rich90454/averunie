#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <optional>

#include "core/errors/Result.h"

class QIODevice;

namespace averunie {

/// Version of the framed JSON protocol spoken between the GUI and a worker.
inline constexpr quint32 kProtocolVersion = 1;

/// Every frame starts with an unsigned 64-bit big-endian payload length.
inline constexpr qsizetype kFrameHeaderSize = 8;

/// Default upper bound for a single payload (64 MiB).
inline constexpr qsizetype kDefaultMaxFrameSize = 64 * 1024 * 1024;

enum class ResponseStatus
{
    Ok,
    Progress,
    Error
};

[[nodiscard]] QString responseStatusName(ResponseStatus status);
[[nodiscard]] std::optional<ResponseStatus> responseStatusFromName(const QString &name);
[[nodiscard]] QString errorCodeName(ErrorCode code);

/// A unit of work sent from the GUI to a worker.
///
/// Large binary content is never embedded here: documents travel as paths
/// (or, later, as shared file handles) and only structured parameters are
/// serialized.
struct Request
{
    QString jobId;
    QString operation;
    QString inputPath;
    QString outputPath;
    QJsonObject parameters;
    quint32 protocolVersion = kProtocolVersion;

    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static Result<Request> fromJson(const QJsonObject &object);
};

/// The worker's answer to a request: a progress tick, a final result, or a
/// failure description.
struct Response
{
    QString jobId;
    ResponseStatus status = ResponseStatus::Ok;
    int progress = 0;
    QJsonObject result;
    QString errorCode;
    QString errorMessage;

    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static Result<Response> fromJson(const QJsonObject &object);
};

/// Serializes one JSON object as an 8-byte length header plus UTF-8 payload.
[[nodiscard]] QByteArray encodeFrame(const QJsonObject &message);

/// Incremental frame parser over a byte stream.
///
/// Data may arrive in arbitrary chunks. Feed whatever the device produced and
/// pull completed messages with next(); a truncated frame simply yields
/// std::nullopt until the remaining bytes arrive.
class FrameReader
{
public:
    explicit FrameReader(qsizetype maxFrameSize = kDefaultMaxFrameSize);

    void feed(const QByteArray &data);
    void clear();

    /// Extracts the next complete frame. The inner optional is empty when more
    /// data is required; an Error means the stream is unusable.
    [[nodiscard]] Result<std::optional<QJsonObject>> next();

    /// Reads all data currently available from the device and then calls next().
    [[nodiscard]] Result<std::optional<QJsonObject>> readFrom(QIODevice *device);

    [[nodiscard]] bool hasPendingData() const;

private:
    QByteArray m_buffer;
    qsizetype m_maxFrameSize;
};

} // namespace averunie
