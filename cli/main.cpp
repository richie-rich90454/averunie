#include "Commands.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QStringList>
#include <QtGlobal>

#include <memory>
#include <string_view>

int main(int argc, char *argv[])
{
    // OCR renders page images and the PDF/EPUB/DOCX exporters use font and
    // painting machinery that requires a GUI application. Every other command
    // stays on QCoreApplication.
    bool needsGui = false;
    if (argc > 1) {
        const std::string_view command(argv[1]);
        needsGui = command == "ocr" || command == "batch";
        if (command == "export") {
            for (int index = 2; index < argc; ++index) {
                const std::string_view argument(argv[index]);
                if (argument == "pdf" || argument == "epub" || argument == "docx"
                    || argument.ends_with(".pdf") || argument.ends_with(".epub")
                    || argument.ends_with(".docx")) {
                    needsGui = true;
                    break;
                }
            }
        }
    }

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    if (needsGui && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")
        && qEnvironmentVariableIsEmpty("DISPLAY")) {
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    }
#endif

    std::unique_ptr<QCoreApplication> application;
    if (needsGui) {
        application = std::make_unique<QGuiApplication>(argc, argv);
    } else {
        application = std::make_unique<QCoreApplication>(argc, argv);
    }

    QCoreApplication::setApplicationName(QStringLiteral("averunie-cli"));
    QCoreApplication::setApplicationVersion(QStringLiteral(AVERUNIE_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("Averunie"));

    return averunie::cli::dispatch(application->arguments().mid(1));
}
