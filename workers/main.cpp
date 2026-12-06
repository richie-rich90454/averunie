#include <QCommandLineParser>
#include <QCoreApplication>
#include <QJsonObject>

#include "workers/execution/WorkerServer.h"
#include "workers/protocol/MessageProtocol.h"

#ifndef AVERUNIE_VERSION
#define AVERUNIE_VERSION "0.1.0"
#endif

namespace {

using averunie::Request;
using averunie::Result;
using averunie::WorkerServer;

QJsonObject capabilities()
{
    QJsonObject features;
#ifdef AVERUNIE_HAVE_QT_PDF
    features.insert(QStringLiteral("qtPdf"), true);
#else
    features.insert(QStringLiteral("qtPdf"), false);
#endif
#ifdef AVERUNIE_HAVE_QT_SVG
    features.insert(QStringLiteral("qtSvg"), true);
#else
    features.insert(QStringLiteral("qtSvg"), false);
#endif
#ifdef AVERUNIE_HAVE_QPDF
    features.insert(QStringLiteral("qpdf"), true);
#else
    features.insert(QStringLiteral("qpdf"), false);
#endif
#ifdef AVERUNIE_HAVE_TESSERACT
    features.insert(QStringLiteral("tesseract"), true);
#else
    features.insert(QStringLiteral("tesseract"), false);
#endif
#ifdef AVERUNIE_HAVE_ONNXRUNTIME
    features.insert(QStringLiteral("onnxRuntime"), true);
#else
    features.insert(QStringLiteral("onnxRuntime"), false);
#endif
#ifdef AVERUNIE_HAVE_MINIZIP
    features.insert(QStringLiteral("minizip"), true);
#else
    features.insert(QStringLiteral("minizip"), false);
#endif

    QJsonObject report;
    report.insert(QStringLiteral("workerVersion"), QStringLiteral(AVERUNIE_VERSION));
    report.insert(QStringLiteral("protocolVersion"), static_cast<int>(averunie::kProtocolVersion));
    report.insert(QStringLiteral("features"), features);
    return report;
}

Result<QJsonObject> echoOperation(const Request &request, WorkerServer::ProgressCallback progress)
{
    progress(50);

    QJsonObject result;
    result.insert(QStringLiteral("operation"), request.operation);
    result.insert(QStringLiteral("inputPath"), request.inputPath);
    result.insert(QStringLiteral("outputPath"), request.outputPath);
    result.insert(QStringLiteral("parameters"), request.parameters);
    return result;
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("AverunieWorker"));
    QCoreApplication::setApplicationVersion(
        QStringLiteral("%1 (protocol %2)").arg(QStringLiteral(AVERUNIE_VERSION)).arg(
            averunie::kProtocolVersion));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Averunie processing worker: framed JSON over standard input and output."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.process(application);

    WorkerServer server;
    server.registerHandler(QStringLiteral("echo"), &echoOperation);
    server.registerHandler(
        QStringLiteral("capabilities"),
        [](const Request &, WorkerServer::ProgressCallback) { return Result<QJsonObject>(capabilities()); });

    return server.run();
}
