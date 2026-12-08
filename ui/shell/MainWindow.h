#pragma once

#include <QMainWindow>
#include <QSet>
#include <QVector>

#include <memory>
#include <thread>

class QAction;
class QDockWidget;
class QLabel;
class QListWidget;
class QStackedWidget;
class QTabBar;
class QToolBar;

namespace averunie {

class AccessibilityPage;
class BatchPage;
class BookmarkService;
class DocumentService;
class DocumentWorkspace;
class HomePage;
class OcrPage;
class PdfToolsPage;
class ProcessingWorkerService;
class ReaderPage;
class SearchResultsPanel;
class SearchService;
class SessionService;
class SettingsPage;
class SettingsService;
class ThemeManager;

struct Document;

/// The application shell: a navigation rail, a page stack, document tabs,
/// menus, a toolbar, a search dock, and document lifecycle handling shared by
/// every workspace.
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    enum class Section
    {
        Home = 0,
        Document,
        Reader,
        Accessibility,
        Ocr,
        PdfTools,
        Batch,
        Settings
    };

    MainWindow(DocumentService *documentService, SettingsService *settings,
               ThemeManager *themeManager, BookmarkService *bookmarkService,
               QWidget *parent = nullptr);
    ~MainWindow() override;

    void openDocument(const QString &path);
    void openDocuments(const QStringList &paths);
    void showSection(Section section);

public slots:
    void openDocumentDialog();
    void openFolderDialog();
    void closeCurrentDocumentTab();

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    /// An open document tab. Only the active document keeps loaded pages; the
    /// others hold their path and reading position and are reloaded on demand.
    struct OpenDocument
    {
        QString path;
        int pageIndex = 0;
        QString location;
    };

    void createNavigation();
    void createMenus();
    void createToolBar();
    void createStatusBar();
    void createSearchDock();
    void configureBatch();
    void refreshHome();
    void restoreWindowState();
    void saveWindowState();
    void openSearch();
    void activateSearchResult(const QString &path, int pageIndex);
    void indexDocumentInBackground(const Document &document);
    void cancelRunningOperation();
    [[nodiscard]] bool openFolderPath(const QString &path);

    void updateDocumentTabVisibility();
    void activateDocumentTab(int index);
    void closeDocumentTab(int index);
    void captureActiveDocumentPosition();
    [[nodiscard]] bool loadDocumentForTab(int index);
    [[nodiscard]] int documentTabIndex(const QString &path) const;
    [[nodiscard]] bool documentHasUnsavedChanges(int index) const;
    void clearDocumentViews();
    void restoreSession();
    void saveSession();

    DocumentService *m_documentService = nullptr;
    SettingsService *m_settings = nullptr;
    ThemeManager *m_themeManager = nullptr;

    QListWidget *m_navigation = nullptr;
    QStackedWidget *m_pages = nullptr;
    QTabBar *m_documentTabs = nullptr;
    QLabel *m_statusLabel = nullptr;
    QAction *m_searchAction = nullptr;
    QDockWidget *m_searchDock = nullptr;
    SearchResultsPanel *m_searchPanel = nullptr;
    ProcessingWorkerService *m_workerService = nullptr;

    std::unique_ptr<SearchService> m_searchService;
    std::unique_ptr<SessionService> m_sessionService;
    QString m_searchDatabasePath;
    std::jthread m_indexThread;
    QSet<QString> m_indexedPaths;

    QVector<OpenDocument> m_openDocuments;
    int m_activeDocument = -1;

    HomePage *m_homePage = nullptr;
    DocumentWorkspace *m_workspace = nullptr;
    ReaderPage *m_readerPage = nullptr;
    AccessibilityPage *m_accessibilityPage = nullptr;
    OcrPage *m_ocrPage = nullptr;
    PdfToolsPage *m_pdfToolsPage = nullptr;
    BatchPage *m_batchPage = nullptr;
    SettingsPage *m_settingsPage = nullptr;
};

} // namespace averunie
