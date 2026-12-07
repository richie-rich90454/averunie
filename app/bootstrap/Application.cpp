#include "Application.h"

#include "core/crash/CrashHandler.h"
#include "core/logging/Logger.h"
#include "core/services/BookmarkService.h"
#include "core/services/SettingsService.h"
#include "formats/DocumentAdapter.h"
#include "services/DocumentService.h"
#include "storage/database/Database.h"
#include "storage/filesystem/AppPaths.h"
#include "ui/shell/MainWindow.h"
#include "ui/theme/ThemeManager.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QTimer>

namespace averunie {

Application::Application(ApplicationOptions options) : m_options(std::move(options)) {}

Application::~Application()
{
    shutdown();
}

bool Application::initialize()
{
    AppPaths::initialize(m_options.dataDirectory, m_options.portable);
    Logger::install(AppPaths::logDirectory());
    CrashHandler::install();

    if (!initializeStorage()) {
        return false;
    }

    m_settings = std::make_unique<SettingsService>(m_database.get());
    m_bookmarkService = std::make_unique<BookmarkService>(m_database.get());
    m_formatRegistry = createDefaultFormatRegistry();
    m_documentService = std::make_unique<DocumentService>(m_formatRegistry.get(), m_database.get());

    m_themeManager = std::make_unique<ThemeManager>(qobject_cast<QApplication *>(QCoreApplication::instance()));
    m_themeManager->apply(ThemeManager::themeFromName(
        m_settings->stringValue(SettingsService::kTheme, QStringLiteral("light"))));

    m_mainWindow = std::make_unique<MainWindow>(m_documentService.get(), m_settings.get(),
                                                m_themeManager.get(), m_bookmarkService.get());
    m_mainWindow->show();

    if (!m_options.documentToOpen.isEmpty()) {
        const QString document = m_options.documentToOpen;
        QTimer::singleShot(0, m_mainWindow.get(), [window = m_mainWindow.get(), document]() {
            window->openDocument(document);
        });
    }

    m_initialized = true;
    return true;
}

bool Application::initializeStorage()
{
    const QString databasePath = AppPaths::databasePath();
    m_database = std::make_unique<Database>(databasePath);
    auto status = m_database->open();
    if (!status) {
        // A corrupt database must never prevent the application from starting.
        const QString brokenPath = databasePath + QStringLiteral(".corrupt-")
            + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
        QFile::rename(databasePath, brokenPath);
        QFile::remove(databasePath + QStringLiteral("-wal"));
        QFile::remove(databasePath + QStringLiteral("-shm"));

        m_database = std::make_unique<Database>(databasePath);
        status = m_database->open();
        if (!status) {
            QMessageBox::critical(nullptr, QStringLiteral("Averunie"),
                                  QStringLiteral("The application storage could not be initialized.\n\n%1")
                                      .arg(status.error().toString()));
            return false;
        }
        qWarning() << "Recovered from an unusable database; the old file was kept at" << brokenPath;
    }

    if (auto integrity = m_database->integrityCheck(); !integrity) {
        qWarning() << "Database integrity check:" << integrity.error().toString();
    }
    return true;
}

int Application::run()
{
    if (!m_initialized) {
        return 1;
    }
    const int exitCode = QApplication::exec();
    return exitCode;
}

void Application::shutdown()
{
    if (!m_initialized) {
        return;
    }
    m_mainWindow.reset();
    m_documentService.reset();
    m_formatRegistry.reset();
    m_bookmarkService.reset();
    m_settings.reset();
    if (m_database != nullptr) {
        m_database->close();
    }
    m_database.reset();
    CrashHandler::uninstall();
    AppPaths::shutdown();
    Logger::shutdown();
    m_initialized = false;
}

} // namespace averunie
