#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>

#include "app/bootstrap/Application.h"
#include "app/bootstrap/ApplicationOptions.h"

int main(int argc, char *argv[])
{
    QApplication qtApplication(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("Averunie"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("averunie.org"));
    QCoreApplication::setApplicationName(QStringLiteral("Averunie"));
    QCoreApplication::setApplicationVersion(QStringLiteral(AVERUNIE_VERSION));
    QApplication::setApplicationDisplayName(QStringLiteral("Averunie"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/averunie.svg")));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Document accessibility, reading, processing, and transformation environment."));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption portableOption(
        QStringList{QStringLiteral("p"), QStringLiteral("portable")},
        QStringLiteral("Keep all application data inside the directory that contains the executable."));
    const QCommandLineOption dataDirectoryOption(
        QStringList{QStringLiteral("data-dir")},
        QStringLiteral("Use a specific directory for application data."),
        QStringLiteral("directory"));
    parser.addOption(portableOption);
    parser.addOption(dataDirectoryOption);
    parser.addPositionalArgument(
        QStringLiteral("document"),
        QStringLiteral("Document to open on startup."),
        QStringLiteral("[document]"));
    parser.process(qtApplication);

    averunie::ApplicationOptions options;
    options.portable = parser.isSet(portableOption);
    options.dataDirectory = parser.value(dataDirectoryOption);
    if (!parser.positionalArguments().isEmpty()) {
        options.documentToOpen = parser.positionalArguments().constFirst();
    }

    averunie::Application application(std::move(options));
    if (!application.initialize()) {
        return 1;
    }
    return application.run();
}
