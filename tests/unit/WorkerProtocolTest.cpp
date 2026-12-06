#include <gtest/gtest.h>

#include <QBuffer>
#include <QJsonObject>
#include <QtEndian>

#include "workers/execution/WorkerServer.h"
#include "workers/protocol/MessageProtocol.h"

namespace {

QByteArray makeRawFrame(const QByteArray &payload)
{
    QByteArray frame(8, '\0');
    qToBigEndian<quint64>(static_cast<quint64>(payload.size()),
                         reinterpret_cast<uchar *>(frame.data()));
    frame.append(payload);
    return frame;
}

averunie::Request sampleRequest()
{
    averunie::Request request;
    request.jobId = QStringLiteral("job-42");
    request.operation = QStringLiteral("echo");
    request.inputPath = QStringLiteral("C:/documents/input.pdf");
    request.outputPath = QStringLiteral("C:/documents/output.pdf");
    request.parameters = QJsonObject{
        {QStringLiteral("language"), QStringLiteral("eng")},
        {QStringLiteral("pages"), 3},
    };
    return request;
}

} // namespace

TEST(WorkerProtocolTest, RequestFrameRoundTrip)
{
    const averunie::Request request = sampleRequest();

    QBuffer buffer;
    buffer.setData(averunie::encodeFrame(request.toJson()));
    ASSERT_TRUE(buffer.open(QIODevice::ReadOnly));

    averunie::FrameReader reader;
    const auto frame = reader.readFrom(&buffer);
    ASSERT_TRUE(frame.has_value());
    ASSERT_TRUE(frame->has_value());

    const auto decoded = averunie::Request::fromJson(frame->value());
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(decoded->jobId == request.jobId);
    EXPECT_TRUE(decoded->operation == request.operation);
    EXPECT_TRUE(decoded->inputPath == request.inputPath);
    EXPECT_TRUE(decoded->outputPath == request.outputPath);
    EXPECT_TRUE(decoded->parameters == request.parameters);
    EXPECT_EQ(decoded->protocolVersion, averunie::kProtocolVersion);

    const auto exhausted = reader.readFrom(&buffer);
    ASSERT_TRUE(exhausted.has_value());
    EXPECT_FALSE(exhausted->has_value());
    EXPECT_FALSE(reader.hasPendingData());
}

TEST(WorkerProtocolTest, ResponseFrameRoundTrip)
{
    averunie::Response response;
    response.jobId = QStringLiteral("job-42");
    response.status = averunie::ResponseStatus::Error;
    response.progress = 70;
    response.errorCode = QStringLiteral("InvalidDocument");
    response.errorMessage = QStringLiteral("The document could not be parsed");

    const auto decoded = averunie::Response::fromJson(response.toJson());
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(decoded->jobId == response.jobId);
    EXPECT_TRUE(decoded->status == averunie::ResponseStatus::Error);
    EXPECT_EQ(decoded->progress, response.progress);
    EXPECT_TRUE(decoded->errorCode == response.errorCode);
    EXPECT_TRUE(decoded->errorMessage == response.errorMessage);
}

TEST(WorkerProtocolTest, RejectsUnsupportedProtocolVersion)
{
    QJsonObject object = sampleRequest().toJson();
    object.insert(QStringLiteral("protocolVersion"), 999);

    const auto decoded = averunie::Request::fromJson(object);
    ASSERT_FALSE(decoded.has_value());
    EXPECT_EQ(decoded.error().code, averunie::ErrorCode::UnsupportedFormat);
}

TEST(WorkerProtocolTest, RejectsOversizedFrame)
{
    averunie::FrameReader reader(32);
    const QJsonObject message{
        {QStringLiteral("payload"), QString(128, QLatin1Char('x'))},
    };
    reader.feed(averunie::encodeFrame(message));

    const auto result = reader.next();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, averunie::ErrorCode::ResourceLimit);
}

TEST(WorkerProtocolTest, RejectsInvalidJson)
{
    averunie::FrameReader reader;
    reader.feed(makeRawFrame(QByteArrayLiteral("{ not json")));

    const auto result = reader.next();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, averunie::ErrorCode::InvalidDocument);
}

TEST(WorkerProtocolTest, HandlesTruncatedFrame)
{
    const QByteArray frame = averunie::encodeFrame(QJsonObject{
        {QStringLiteral("value"), 7},
    });

    averunie::FrameReader reader;
    reader.feed(frame.left(frame.size() - 3));

    const auto partial = reader.next();
    ASSERT_TRUE(partial.has_value());
    EXPECT_FALSE(partial->has_value());
    EXPECT_TRUE(reader.hasPendingData());

    reader.feed(frame.right(3));
    const auto complete = reader.next();
    ASSERT_TRUE(complete.has_value());
    ASSERT_TRUE(complete->has_value());
    EXPECT_EQ((*complete)->value(QStringLiteral("value")).toInt(), 7);
    EXPECT_FALSE(reader.hasPendingData());
}

TEST(WorkerProtocolTest, WorkerServerEchoExchange)
{
    const averunie::Request request = sampleRequest();

    QBuffer input;
    input.setData(averunie::encodeFrame(request.toJson()));
    ASSERT_TRUE(input.open(QIODevice::ReadOnly));

    QBuffer output;
    ASSERT_TRUE(output.open(QIODevice::ReadWrite));

    QBuffer diagnostics;
    ASSERT_TRUE(diagnostics.open(QIODevice::ReadWrite));

    averunie::WorkerServer server;
    server.registerHandler(
        QStringLiteral("echo"),
        [](const averunie::Request &incoming,
           averunie::WorkerServer::ProgressCallback progress) -> averunie::Result<QJsonObject> {
            progress(50);
            return QJsonObject{{QStringLiteral("echoed"), incoming.parameters}};
        });

    ASSERT_EQ(server.run(&input, &output, &diagnostics), 0);
    EXPECT_TRUE(diagnostics.data().isEmpty());

    ASSERT_TRUE(output.seek(0));
    averunie::FrameReader reader;

    const auto progressFrame = reader.readFrom(&output);
    ASSERT_TRUE(progressFrame.has_value());
    ASSERT_TRUE(progressFrame->has_value());
    const auto progress = averunie::Response::fromJson(progressFrame->value());
    ASSERT_TRUE(progress.has_value());
    EXPECT_TRUE(progress->status == averunie::ResponseStatus::Progress);
    EXPECT_EQ(progress->progress, 50);
    EXPECT_TRUE(progress->jobId == request.jobId);

    const auto resultFrame = reader.readFrom(&output);
    ASSERT_TRUE(resultFrame.has_value());
    ASSERT_TRUE(resultFrame->has_value());
    const auto response = averunie::Response::fromJson(resultFrame->value());
    ASSERT_TRUE(response.has_value());
    EXPECT_TRUE(response->status == averunie::ResponseStatus::Ok);
    EXPECT_EQ(response->progress, 100);
    EXPECT_TRUE(response->result.value(QStringLiteral("echoed")).toObject() == request.parameters);
}
