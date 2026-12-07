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
    // OCR renders page images, so those commands need a GUI application. Every
    // other command stays on QCoreApplication.
    const bool needsGui = argc > 1
        && (std::string_view(argv[1]) == "ocr" || std::string_view(argv[1]) == "batch");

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
