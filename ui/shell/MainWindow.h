#pragma once

#include <QMainWindow>

class QLabel;
class QListWidget;
class QStackedWidget;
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
class ReaderPage;
class SettingsPage;
class SettingsService;
class ThemeManager;

/// The application shell: a navigation rail, a page stack, menus, a toolbar,
/// and document lifecycle handling shared by every workspace.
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

    void openDocument(const QString &path);
    void openDocuments(const QStringList &paths);
    void showSection(Section section);

public slots:
    void openDocumentDialog();
    void openFolderDialog();

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void createNavigation();
    void createMenus();
    void createToolBar();
    void createStatusBar();
    void configureBatch();
    void refreshHome();
    void restoreWindowState();
    void saveWindowState();
    [[nodiscard]] bool openFolderPath(const QString &path);

    DocumentService *m_documentService = nullptr;
    SettingsService *m_settings = nullptr;
    ThemeManager *m_themeManager = nullptr;

    QListWidget *m_navigation = nullptr;
    QStackedWidget *m_pages = nullptr;
    QLabel *m_statusLabel = nullptr;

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
