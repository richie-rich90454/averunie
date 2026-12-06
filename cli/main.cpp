#include <QCommandLineParser>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"
#include "document/detection/FormatDetector.h"
#include "formats/DocumentAdapter.h"

namespace {

enum ExitCode
{
    Success = 0,
    UsageError = 1,
    DocumentError = 2,
    Unsupported = 3
};

int printInspection(const QString &path, bool json)
{
    const auto registry = averunie::createDefaultFormatRegistry();
    const averunie::FormatInfo info = averunie::FormatDetector::detect(path);
    auto result = registry->load(path);
    if (!result) {
        QTextStream(stderr) << result.error().toString() << Qt::endl;
        return info.format == averunie::DocumentFormat::Unknown ? Unsupported : DocumentError;
    }
    const averunie::Document &document = *result;
    if (json) {
        QJsonObject object;
        object.insert(QStringLiteral("path"), document.sourcePath);
        object.insert(QStringLiteral("format"), document.format);
        object.insert(QStringLiteral("mimeType"), document.mimeType);
        object.insert(QStringLiteral("pages"), document.pageCount());
        QJsonObject metadata;
        metadata.insert(QStringLiteral("title"), document.metadata.title);
        metadata.insert(QStringLiteral("author"), document.metadata.author);
        metadata.insert(QStringLiteral("subject"), document.metadata.subject);
        metadata.insert(QStringLiteral("keywords"), document.metadata.keywords);
        metadata.insert(QStringLiteral("creator"), document.metadata.creator);
        metadata.insert(QStringLiteral("producer"), document.metadata.producer);
        metadata.insert(QStringLiteral("language"), document.metadata.language);
        object.insert(QStringLiteral("metadata"), metadata);
        object.insert(QStringLiteral("adapter"), document.producerAdapter);
        QJsonArray pages;
        for (const averunie::Page &page : document.pages) {
            QJsonObject pageObject;
            pageObject.insert(QStringLiteral("index"), page.index + 1);
            pageObject.insert(QStringLiteral("widthPoints"), page.sizePoints.width());
            pageObject.insert(QStringLiteral("heightPoints"), page.sizePoints.height());
            pageObject.insert(QStringLiteral("blocks"), page.blocks.size());
            pageObject.insert(QStringLiteral("characters"), page.plainText.size());
            pages.append(pageObject);
        }
        object.insert(QStringLiteral("pageDetails"), pages);
        QTextStream(stdout) << QJsonDocument(object).toJson(QJsonDocument::Indented);
    } else {
        QTextStream out(stdout);
        out << "File:        " << document.sourcePath << Qt::endl;
        out << "Format:      " << info.displayName << " (" << document.format << ")" << Qt::endl;
        out << "Pages:       " << document.pageCount() << Qt::endl;
        out << "Title:       " << (document.metadata.title.isEmpty() ? QStringLiteral("(none)") : document.metadata.title) << Qt::endl;
        out << "Author:      " << (document.metadata.author.isEmpty() ? QStringLiteral("(none)") : document.metadata.author) << Qt::endl;
        out << "Language:    " << (document.metadata.language.isEmpty() ? QStringLiteral("(none)") : document.metadata.language) << Qt::endl;
        out << "Characters:  " << document.plainText().size() << Qt::endl;
    }
    return Success;
}

int exportText(const QString &path, const QString &output)
{
    const auto registry = averunie::createDefaultFormatRegistry();
    auto result = registry->load(path);
    if (!result) {
        QTextStream(stderr) << result.error().toString() << Qt::endl;
        return DocumentError;
    }
    const QString text = result->plainText();
    if (output.isEmpty()) {
        QTextStream(stdout) << text;
        if (!text.endsWith(QLatin1Char('\n'))) {
            QTextStream(stdout) << Qt::endl;
        }
        return Success;
    }
    QFile file(output);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream(stderr) << "Could not write " << output << ": " << file.errorString() << Qt::endl;
        return DocumentError;
    }
    file.write(text.toUtf8());
    QTextStream(stdout) << "Wrote " << QFileInfo(output).absoluteFilePath() << Qt::endl;
    return Success;
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("averunie-cli"));
    QCoreApplication::setApplicationVersion(QStringLiteral(AVERUNIE_VERSION));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Headless document inspection and processing for Averunie."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("command"),
                                 QStringLiteral("inspect or text"));
    parser.addPositionalArgument(QStringLiteral("document"),
                                 QStringLiteral("Document to process."));
    parser.addPositionalArgument(QStringLiteral("output"),
                                 QStringLiteral("Optional output path."), QStringLiteral("[output]"));
    const QCommandLineOption jsonOption(QStringLiteral("json"),
                                        QStringLiteral("Emit machine-readable JSON."));
    parser.addOption(jsonOption);
    parser.process(application);

    const QStringList arguments = parser.positionalArguments();
    if (arguments.isEmpty()) {
        parser.showHelp(UsageError);
    }
    const QString command = arguments.constFirst();
    if (command == QStringLiteral("inspect")) {
        if (arguments.size() < 2) {
            parser.showHelp(UsageError);
        }
        return printInspection(arguments.at(1), parser.isSet(jsonOption));
    }
    if (command == QStringLiteral("text")) {
        if (arguments.size() < 2) {
            parser.showHelp(UsageError);
        }
        return exportText(arguments.at(1), arguments.size() > 2 ? arguments.at(2) : QString());
    }
    QTextStream(stderr) << "Unknown command: " << command << Qt::endl;
    return UsageError;
}
