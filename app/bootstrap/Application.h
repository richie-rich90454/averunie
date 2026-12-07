#pragma once

#include <QString>

#include <memory>

#include "app/bootstrap/ApplicationOptions.h"

class QApplication;

namespace averunie {

class BookmarkService;
class Database;
class DocumentService;
class FormatRegistry;
class MainWindow;
class SettingsService;
class ThemeManager;

/// Owns the application's lifetime: paths, logging, storage, services, theme,
/// and the main window.
class Application
{
public:
    explicit Application(ApplicationOptions options);
    ~Application();

    Application(const Application &) = delete;
    Application &operator=(const Application &) = delete;

    bool initialize();
    int run();

private:
    bool initializeStorage();
    void shutdown();

    ApplicationOptions m_options;
    std::unique_ptr<Database> m_database;
    std::unique_ptr<SettingsService> m_settings;
    std::unique_ptr<BookmarkService> m_bookmarkService;
    std::unique_ptr<FormatRegistry> m_formatRegistry;
    std::unique_ptr<DocumentService> m_documentService;
    std::unique_ptr<ThemeManager> m_themeManager;
    std::unique_ptr<MainWindow> m_mainWindow;
    bool m_initialized = false;
};

} // namespace averunie
