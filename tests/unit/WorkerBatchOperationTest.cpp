#include <gtest/gtest.h>

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>

#include "workers/execution/WorkerServer.h"
#include "workers/protocol/MessageProtocol.h"

namespace {

bool writeFile(const QString &path, const QByteArray &contents)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(contents) == contents.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

averunie::Request batchRequest(const QString &inputPath, const QString &outputPath,
                               const QJsonObject &parameters)
{
    averunie::Request request;
    request.jobId = QStringLiteral("job-batch");
    request.operation = QStringLiteral("batch-operation");
    request.inputPath = inputPath;
    request.outputPath = outputPath;
    request.parameters = parameters;
    return request;
}

/// Runs one request through an in-process WorkerServer and decodes every frame
/// the server wrote back, progress frames included.
QVector<averunie::Response> exchange(averunie::WorkerServer &server,
                                     const averunie::Request &request)
{
    QBuffer input;
    input.setData(averunie::encodeFrame(request.toJson()));
    EXPECT_TRUE(input.open(QIODevice::ReadOnly));

    QBuffer output;
    EXPECT_TRUE(output.open(QIODevice::ReadWrite));

    QBuffer diagnostics;
    EXPECT_TRUE(diagnostics.open(QIODevice::ReadWrite));

    EXPECT_EQ(server.run(&input, &output, &diagnostics), 0);
    EXPECT_TRUE(diagnostics.data().isEmpty());

    EXPECT_TRUE(output.seek(0));
    averunie::FrameReader reader;
    QVector<averunie::Response> responses;
    for (;;) {
        const auto frame = reader.readFrom(&output);
        if (!frame.has_value() || !frame->has_value()) {
            break;
        }
        const auto response = averunie::Response::fromJson(frame->value());
        if (!response.has_value()) {
            break;
        }
        responses.append(*response);
    }
    return responses;
}

} // namespace

TEST(WorkerBatchOperationTest, ExtractsTextThroughWorkerServer)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString inputPath = directory.filePath(QStringLiteral("sample.md"));
    const QByteArray source = "# Heading\n\nHello batch world.\n";
    ASSERT_TRUE(writeFile(inputPath, source));
    const QString outputDirectory = directory.filePath(QStringLiteral("out"));

    averunie::WorkerServer server;
    const QVector<averunie::Response> responses = exchange(
        server,
        batchRequest(inputPath, QDir(outputDirectory).filePath(QStringLiteral("result.txt")),
                     QJsonObject{
                         {QStringLiteral("operationId"), QStringLiteral("extract-text")},
                         {QStringLiteral("renderDpi"), 150},
                         {QStringLiteral("language"), QStringLiteral("eng")},
                         {QStringLiteral("workerOcr"), false},
                     }));

    ASSERT_FALSE(responses.isEmpty());
    for (qsizetype index = 0; index + 1 < responses.size(); ++index) {
        EXPECT_EQ(responses[index].status, averunie::ResponseStatus::Progress);
    }
    const averunie::Response &final = responses.last();
    ASSERT_EQ(final.status, averunie::ResponseStatus::Ok)
        << final.errorMessage.toStdString();
    EXPECT_EQ(final.progress, 100);

    const QString outputPath = final.result.value(QStringLiteral("outputPath")).toString();
    ASSERT_FALSE(outputPath.isEmpty());
    EXPECT_TRUE(QFileInfo::exists(outputPath));
    EXPECT_EQ(QFileInfo(outputPath).suffix(), QStringLiteral("txt"));
    EXPECT_EQ(QFileInfo(outputPath).absolutePath(), QDir(outputDirectory).absolutePath());

    const QString text = QString::fromUtf8(readFile(outputPath));
    EXPECT_TRUE(text.contains(QStringLiteral("Hello batch world."))) << text.toStdString();
    EXPECT_EQ(readFile(inputPath), source);
}

TEST(WorkerBatchOperationTest, RejectsUnknownOperation)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString inputPath = directory.filePath(QStringLiteral("sample.md"));
    ASSERT_TRUE(writeFile(inputPath, "# Heading\n"));

    averunie::WorkerServer server;
    const QVector<averunie::Response> responses = exchange(
        server, batchRequest(inputPath, directory.filePath(QStringLiteral("out")),
                             QJsonObject{{QStringLiteral("operationId"),
                                          QStringLiteral("not-an-operation")}}));

    ASSERT_FALSE(responses.isEmpty());
    const averunie::Response &final = responses.last();
    EXPECT_EQ(final.status, averunie::ResponseStatus::Error);
    EXPECT_EQ(final.errorCode, QStringLiteral("UnsupportedFormat"));
    EXPECT_FALSE(final.errorMessage.isEmpty());
}

TEST(WorkerBatchOperationTest, CancelledJobWritesNothing)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString inputPath = directory.filePath(QStringLiteral("sample.md"));
    const QByteArray source = "# Heading\n\nHello batch world.\n";
    ASSERT_TRUE(writeFile(inputPath, source));
    const QString outputDirectory = directory.filePath(QStringLiteral("out"));

    averunie::WorkerServer server;
    server.requestCancellation();
    const QVector<averunie::Response> responses = exchange(
        server, batchRequest(inputPath, outputDirectory,
                             QJsonObject{
                                 {QStringLiteral("operationId"),
                                  QStringLiteral("extract-text")},
                                 {QStringLiteral("workerOcr"), false},
                             }));

    ASSERT_FALSE(responses.isEmpty());
    const averunie::Response &final = responses.last();
    EXPECT_EQ(final.status, averunie::ResponseStatus::Error);
    EXPECT_EQ(final.errorCode, QStringLiteral("General"));
    EXPECT_TRUE(final.errorMessage.contains(QStringLiteral("Cancelled")))
        << final.errorMessage.toStdString();

    const QDir output(outputDirectory);
    EXPECT_TRUE(!output.exists() || output.entryList(QDir::Files).isEmpty());
    EXPECT_EQ(readFile(inputPath), source);
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
