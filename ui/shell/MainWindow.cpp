#include "MainWindow.h"

#include "batch/queue/BatchQueue.h"
#include "batch/scheduling/BatchScheduler.h"
#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"
#include "core/services/BookmarkService.h"
#include "core/services/SettingsService.h"
#include "document/detection/FormatDetector.h"
#include "formats/DocumentAdapter.h"
#include "pdf/compression/PdfCompressor.h"
#include "processing/accessibility/AccessibilityEngine.h"
#include "processing/export/DocumentExporter.h"
#include "services/DocumentService.h"
#include "storage/filesystem/AppPaths.h"
#include "ui/accessibility/AccessibilityPage.h"
#include "ui/batch/BatchPage.h"
#include "ui/home/HomePage.h"
#include "ui/ocr/OcrPage.h"
#include "ui/pdf/PdfToolsPage.h"
#include "ui/reader/ReaderPage.h"
#include "ui/settings/SettingsPage.h"
#include "ui/shell/ShortcutCatalog.h"
#include "ui/theme/ThemeManager.h"
#include "ui/workspace/DocumentWorkspace.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>

namespace averunie {

MainWindow::MainWindow(DocumentService *documentService, SettingsService *settings,
                       ThemeManager *themeManager, BookmarkService *bookmarkService,
                       QWidget *parent)
    : QMainWindow(parent),
      m_documentService(documentService),
      m_settings(settings),
      m_themeManager(themeManager)
{
    setWindowTitle(QStringLiteral("Averunie"));
    setAcceptDrops(true);
    resize(1280, 820);
    setMinimumSize(900, 600);

    auto *central = new QWidget(this);
    auto *layout = new QHBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_navigation = new QListWidget(central);
    m_navigation->setObjectName(QStringLiteral("navigationRail"));
    m_navigation->setFixedWidth(176);
    m_navigation->setFocusPolicy(Qt::StrongFocus);

    m_pages = new QStackedWidget(central);
    layout->addWidget(m_navigation);
    layout->addWidget(m_pages, 1);
    setCentralWidget(central);

    m_homePage = new HomePage(m_pages);
    m_workspace = new DocumentWorkspace(bookmarkService, m_pages);
    m_readerPage = new ReaderPage(m_settings, m_pages, bookmarkService);
    m_accessibilityPage = new AccessibilityPage(m_pages);
    m_ocrPage = new OcrPage(m_pages);
    m_pdfToolsPage = new PdfToolsPage(m_pages);
    m_batchPage = new BatchPage(m_pages);
    m_settingsPage = new SettingsPage(m_settings, m_themeManager, m_pages);

    m_pages->addWidget(m_homePage);
    m_pages->addWidget(m_workspace);
    m_pages->addWidget(m_readerPage);
    m_pages->addWidget(m_accessibilityPage);
    m_pages->addWidget(m_ocrPage);
    m_pages->addWidget(m_pdfToolsPage);
    m_pages->addWidget(m_batchPage);
    m_pages->addWidget(m_settingsPage);

    createNavigation();
    createMenus();
    createToolBar();
    createStatusBar();

    connect(m_homePage, &HomePage::openDocumentRequested, this, &MainWindow::openDocumentDialog);
    connect(m_homePage, &HomePage::openFolderRequested, this, &MainWindow::openFolderDialog);
    connect(m_homePage, &HomePage::batchRequested, this, [this]() { showSection(Section::Batch); });
    connect(m_homePage, &HomePage::pdfToolsRequested, this, [this]() { showSection(Section::PdfTools); });
    connect(m_homePage, &HomePage::documentActivated, this, &MainWindow::openDocument);
    connect(m_homePage, &HomePage::removeRecentRequested, this, [this](const QString &path) {
        m_documentService->removeRecentDocument(path);
        refreshHome();
    });
    connect(m_homePage, &HomePage::clearRecentRequested, this, [this]() {
        m_documentService->clearRecentDocuments();
        refreshHome();
    });
    connect(m_documentService, &DocumentService::recentDocumentsChanged, this, &MainWindow::refreshHome);
    connect(m_settingsPage, &SettingsPage::readerPreferencesChanged,
            m_readerPage, &ReaderPage::reloadPreferences);

    connect(m_accessibilityPage, &AccessibilityPage::navigateToLocation, this,
            [this](int pageIndex, quint64) {
                showSection(Section::Document);
                m_workspace->goToPage(pageIndex);
            });

    configureBatch();
    refreshHome();
    restoreWindowState();
    showSection(Section::Home);
}

void MainWindow::configureBatch()
{
    m_batchPage->setOperations({
        {QStringLiteral("text"), QStringLiteral("Extract text")},
        {QStringLiteral("html"), QStringLiteral("Export accessible HTML")},
        {QStringLiteral("markdown"), QStringLiteral("Export Markdown")},
        {QStringLiteral("json"), QStringLiteral("Export JSON")},
        {QStringLiteral("accessibility"), QStringLiteral("Accessibility report")},
        {QStringLiteral("compress"), QStringLiteral("Compress PDF")},
    });

    const QString defaultOutput = QDir(AppPaths::dataDirectory()).filePath(QStringLiteral("output"));
    QDir().mkpath(defaultOutput);
    m_batchPage->setOutputDirectory(defaultOutput);

    m_batchPage->setProcessor(
        [this](const BatchItem &item, BatchScheduler::ProgressCallback progress,
               std::stop_token token) -> Result<QString> {
            if (token.stop_requested()) {
                return fail(QStringLiteral("The job was cancelled"));
            }
            progress(2);

            auto registry = createDefaultFormatRegistry();
            auto loaded = registry->load(item.inputPath);
            if (!loaded) {
                return std::unexpected(loaded.error());
            }
            const Document &document = *loaded;
            progress(30);

            const QFileInfo input(item.inputPath);
            QString output = item.outputPath;
            if (output.isEmpty()) {
                output = QDir(input.absolutePath()).filePath(input.completeBaseName());
            }
            const QFileInfo outputInfo(output);
            const QString base = outputInfo.absolutePath() + QLatin1Char('/')
                + outputInfo.completeBaseName();

            if (token.stop_requested()) {
                return fail(QStringLiteral("The job was cancelled"));
            }

            if (item.operationId == QStringLiteral("compress")) {
                CompressionRequest request;
                request.inputPath = input.absoluteFilePath();
                request.outputPath = base + QStringLiteral(".pdf");
                if (QFileInfo(request.outputPath) == input) {
                    request.outputPath = base + QStringLiteral("-compressed.pdf");
                }
                const QString presetName = m_settings->stringValue(
                    SettingsService::kCompressionPreset, QStringLiteral("lossless"));
                CompressionPreset preset = CompressionPreset::Lossless;
                if (presetName == QStringLiteral("balanced")) {
                    preset = CompressionPreset::Balanced;
                } else if (presetName == QStringLiteral("small")) {
                    preset = CompressionPreset::SmallFile;
                } else if (presetName == QStringLiteral("maximum")) {
                    preset = CompressionPreset::Maximum;
                }
                request.settings = CompressionSettings::forPreset(preset);
                request.ghostscriptExecutable = m_settings->stringValue(
                    SettingsService::kGhostscriptPath);

                PdfCompressor compressor;
                auto report = compressor.compress(request);
                if (!report) {
                    return std::unexpected(report.error());
                }
                progress(100);
                return request.outputPath;
            }

            if (item.operationId == QStringLiteral("accessibility")) {
                AccessibilityEngine engine;
                const QVector<AccessibilityFinding> findings = engine.evaluate(document);
                const QString reportPath = base + QStringLiteral(".accessibility.md");
                QFile file(reportPath);
                if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    return fail(QStringLiteral("Could not write the accessibility report"),
                                file.errorString());
                }
                QString text = QStringLiteral("# Accessibility report\n\nDocument: %1\n\n")
                                   .arg(document.displayName);
                text += QStringLiteral("| Rule | Status | Severity | Page | Evidence |\n")
                    + QStringLiteral("| --- | --- | --- | --- | --- |\n");
                for (const AccessibilityFinding &finding : findings) {
                    text += QStringLiteral("| %1 | %2 | %3 | %4 | %5 |\n")
                                 .arg(finding.ruleId, findingStatusName(finding.status),
                                      findingSeverityName(finding.severity),
                                      finding.pageIndex >= 0 ? QString::number(finding.pageIndex + 1)
                                                             : QStringLiteral("document"),
                                      QString(finding.evidence).replace(QLatin1Char('|'), QLatin1Char('/')));
                }
                text += QStringLiteral("\nThis automated report does not certify PDF/UA or any other ")
                    + QStringLiteral("accessibility standard. Findings marked as needing review require ")
                    + QStringLiteral("a person to decide.\n");
                file.write(text.toUtf8());
                progress(100);
                return reportPath;
            }

            ExportFormat format = ExportFormat::PlainText;
            if (item.operationId == QStringLiteral("html")) {
                format = ExportFormat::AccessibleHtml;
            } else if (item.operationId == QStringLiteral("markdown")) {
                format = ExportFormat::Markdown;
            } else if (item.operationId == QStringLiteral("json")) {
                format = ExportFormat::Json;
            }
            const QString exportPath = base + QLatin1Char('.') + DocumentExporter::defaultExtension(format);
            DocumentExporter exporter;
            const ExportResult exportResult = exporter.exportDocument(document, format, exportPath);
            if (!exportResult.succeeded()) {
                return fail(QStringLiteral("Export failed"),
                            exportResult.validation.failures.join(QStringLiteral("; ")));
            }
            progress(100);
            return exportPath;
        });
}

void MainWindow::createNavigation()
{
    const QList<QPair<QString, Section>> entries = {
        {QStringLiteral("Home"), Section::Home},
        {QStringLiteral("Document"), Section::Document},
        {QStringLiteral("Reader"), Section::Reader},
        {QStringLiteral("Accessibility"), Section::Accessibility},
        {QStringLiteral("Text recognition"), Section::Ocr},
        {QStringLiteral("PDF tools"), Section::PdfTools},
        {QStringLiteral("Batch"), Section::Batch},
        {QStringLiteral("Settings"), Section::Settings},
    };
    for (const auto &[label, section] : entries) {
        auto *item = new QListWidgetItem(label, m_navigation);
        item->setData(Qt::UserRole, static_cast<int>(section));
    }
    connect(m_navigation, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < m_pages->count()) {
            m_pages->setCurrentIndex(row);
        }
    });
}

void MainWindow::createMenus()
{
    QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("File"));
    QAction *openAction = fileMenu->addAction(QStringLiteral("Open document"));
    openAction->setShortcut(QKeySequence::Open);
    QAction *openFolderAction = fileMenu->addAction(QStringLiteral("Open folder"));
    openFolderAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+O")));
    QAction *printAction = fileMenu->addAction(QStringLiteral("Print"));
    printAction->setShortcut(QKeySequence::Print);
    QAction *closeAction = fileMenu->addAction(QStringLiteral("Close document"));
    closeAction->setShortcut(QKeySequence::Close);
    fileMenu->addSeparator();
    QAction *quitAction = fileMenu->addAction(QStringLiteral("Quit"));
    quitAction->setShortcut(QKeySequence::Quit);

    QMenu *viewMenu = menuBar()->addMenu(QStringLiteral("View"));
    QMenu *themeMenu = viewMenu->addMenu(QStringLiteral("Theme"));
    for (const auto &[label, theme] : {QPair<QString, Theme>{QStringLiteral("Light"), Theme::Light},
                                      {QStringLiteral("Dark"), Theme::Dark},
                                      {QStringLiteral("High contrast"), Theme::HighContrast},
                                      {QStringLiteral("Follow system"), Theme::System}}) {
        QAction *action = themeMenu->addAction(label);
        action->setCheckable(true);
        action->setChecked(m_themeManager->requestedTheme() == theme);
        connect(action, &QAction::triggered, this, [this, theme]() {
            m_themeManager->apply(theme);
            m_settings->setValue(SettingsService::kTheme, ThemeManager::themeName(theme));
            m_settingsPage->reload();
        });
    }

    QMenu *goMenu = menuBar()->addMenu(QStringLiteral("Go"));
    ShortcutCatalog catalog = ShortcutCatalog::defaultCatalog();
    QAction *nextPageAction = goMenu->addAction(QStringLiteral("Next page"));
    QAction *previousPageAction = goMenu->addAction(QStringLiteral("Previous page"));
    goMenu->addSeparator();
    QAction *zoomInAction = goMenu->addAction(QStringLiteral("Zoom in"));
    QAction *zoomOutAction = goMenu->addAction(QStringLiteral("Zoom out"));
    QAction *fitWidthAction = goMenu->addAction(QStringLiteral("Fit width"));
    QAction *fitPageAction = goMenu->addAction(QStringLiteral("Fit page"));
    goMenu->addSeparator();
    QAction *ocrAction = goMenu->addAction(QStringLiteral("Text recognition workspace"));
    QAction *batchAction = goMenu->addAction(QStringLiteral("Batch workspace"));
    QAction *settingsAction = goMenu->addAction(QStringLiteral("Settings"));

    catalog.registerAction(QStringLiteral("nextPage"), nextPageAction);
    catalog.registerAction(QStringLiteral("previousPage"), previousPageAction);
    catalog.registerAction(QStringLiteral("zoomIn"), zoomInAction);
    catalog.registerAction(QStringLiteral("zoomOut"), zoomOutAction);
    catalog.registerAction(QStringLiteral("fitWidth"), fitWidthAction);
    catalog.registerAction(QStringLiteral("fitPage"), fitPageAction);
    catalog.registerAction(QStringLiteral("startOcr"), ocrAction);
    catalog.registerAction(QStringLiteral("startBatch"), batchAction);
    catalog.registerAction(QStringLiteral("settings"), settingsAction);

    connect(nextPageAction, &QAction::triggered, m_workspace, &DocumentWorkspace::nextPage);
    connect(previousPageAction, &QAction::triggered, m_workspace, &DocumentWorkspace::previousPage);
    connect(zoomInAction, &QAction::triggered, m_workspace, &DocumentWorkspace::zoomIn);
    connect(zoomOutAction, &QAction::triggered, m_workspace, &DocumentWorkspace::zoomOut);
    connect(fitWidthAction, &QAction::triggered, m_workspace, &DocumentWorkspace::fitWidth);
    connect(fitPageAction, &QAction::triggered, m_workspace, &DocumentWorkspace::fitPage);
    connect(ocrAction, &QAction::triggered, this, [this]() { showSection(Section::Ocr); });
    connect(batchAction, &QAction::triggered, this, [this]() { showSection(Section::Batch); });
    connect(settingsAction, &QAction::triggered, this, [this]() { showSection(Section::Settings); });

    QMenu *helpMenu = menuBar()->addMenu(QStringLiteral("Help"));
    QAction *aboutAction = helpMenu->addAction(QStringLiteral("About Averunie"));
    QAction *logAction = helpMenu->addAction(QStringLiteral("Open log folder"));

    connect(openAction, &QAction::triggered, this, &MainWindow::openDocumentDialog);
    connect(openFolderAction, &QAction::triggered, this, &MainWindow::openFolderDialog);
    connect(printAction, &QAction::triggered, m_workspace, &DocumentWorkspace::printDocument);
    connect(closeAction, &QAction::triggered, this, [this]() {
        m_workspace->clear();
        m_documentService->close();
        showSection(Section::Home);
    });
    connect(quitAction, &QAction::triggered, this, &QWidget::close);
    connect(aboutAction, &QAction::triggered, this, [this]() {
        QMessageBox::about(this, QStringLiteral("About Averunie"),
                           QStringLiteral("<h3>Averunie %1</h3>"
                                          "<p>A local-first document accessibility, reading, processing, "
                                          "and transformation environment.</p>"
                                          "<p>Everything runs on this computer. Averunie does not upload "
                                          "documents, require an account, or contact a network service.</p>"
                                          "<p>Licensed under the GNU General Public License, version 3 or later.</p>")
                               .arg(QApplication::applicationVersion()));
    });
    connect(logAction, &QAction::triggered, this, [this]() {
        QDir().mkpath(AppPaths::logDirectory());
        QMessageBox::information(this, QStringLiteral("Log folder"), AppPaths::logDirectory());
    });
}

void MainWindow::createToolBar()
{
    auto *toolbar = addToolBar(QStringLiteral("Document"));
    toolbar->setObjectName(QStringLiteral("mainToolBar"));
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextOnly);

    QAction *openAction = toolbar->addAction(
        style()->standardIcon(QStyle::SP_DialogOpenButton), QStringLiteral("Open"));
    QAction *printAction = toolbar->addAction(
        style()->standardIcon(QStyle::SP_FileDialogDetailedView), QStringLiteral("Print"));
    toolbar->addSeparator();
    QAction *themeAction = toolbar->addAction(QStringLiteral("Toggle theme"));

    connect(openAction, &QAction::triggered, this, &MainWindow::openDocumentDialog);
    connect(printAction, &QAction::triggered, m_workspace, &DocumentWorkspace::printDocument);
    connect(themeAction, &QAction::triggered, this, [this]() {
        const Theme next = m_themeManager->isDark() ? Theme::Light : Theme::Dark;
        m_themeManager->apply(next);
        m_settings->setValue(SettingsService::kTheme, ThemeManager::themeName(next));
        m_settingsPage->reload();
    });
}

void MainWindow::createStatusBar()
{
    m_statusLabel = new QLabel(QStringLiteral("Ready"), this);
    statusBar()->addWidget(m_statusLabel, 1);
    auto *offline = new QLabel(QStringLiteral("Offline"), this);
    offline->setObjectName(QStringLiteral("subtle"));
    statusBar()->addPermanentWidget(offline);
    if (AppPaths::isPortable()) {
        auto *portable = new QLabel(QStringLiteral("Portable"), this);
        portable->setObjectName(QStringLiteral("subtle"));
        statusBar()->addPermanentWidget(portable);
    }
}

void MainWindow::refreshHome()
{
    m_homePage->setRecentDocuments(m_documentService->recentDocuments());
}

void MainWindow::showSection(Section section)
{
    m_navigation->setCurrentRow(static_cast<int>(section));
    m_pages->setCurrentIndex(static_cast<int>(section));
}

void MainWindow::openDocumentDialog()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open document"), QString(), FormatDetector::fileDialogFilter());
    if (!path.isEmpty()) {
        openDocument(path);
    }
}

void MainWindow::openDocument(const QString &path)
{
    LoadOptions options;
    Result<Document> result = m_documentService->open(path, options);

    int attempts = 0;
    while (!result && result.error().code == ErrorCode::PasswordRequired && attempts < 3) {
        bool accepted = false;
        const QString password = QInputDialog::getText(
            this, QStringLiteral("Password required"),
            QStringLiteral("This document is protected. Enter its password:"),
            QLineEdit::Password, QString(), &accepted);
        if (!accepted) {
            return;
        }
        options.password = password;
        result = m_documentService->open(path, options);
        ++attempts;
    }

    if (!result) {
        QMessageBox::warning(this, QStringLiteral("Could not open document"), result.error().toString());
        m_statusLabel->setText(QStringLiteral("Could not open %1").arg(QFileInfo(path).fileName()));
        return;
    }

    const Document &document = *result;
    m_workspace->display(document);
    m_readerPage->setDocument(document);
    m_accessibilityPage->setDocument(document);
    m_ocrPage->setDocument(document);
    showSection(Section::Document);
    m_statusLabel->setText(QStringLiteral("Opened %1").arg(document.displayName));
    refreshHome();
}

void MainWindow::openDocuments(const QStringList &paths)
{
    if (paths.isEmpty()) {
        return;
    }
    openDocument(paths.constFirst());
    if (paths.size() > 1) {
        m_batchPage->addFiles(paths.mid(1));
        m_statusLabel->setText(
            QStringLiteral("Opened %1; %2 more file(s) added to the batch queue")
                .arg(QFileInfo(paths.constFirst()).fileName())
                .arg(paths.size() - 1));
    }
}

void MainWindow::openFolderDialog()
{
    const QString directory = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Open folder"), QString());
    if (!directory.isEmpty()) {
        (void)openFolderPath(directory);
    }
}

bool MainWindow::openFolderPath(const QString &path)
{
    QStringList files;
    const QStringList extensions = FormatDetector::supportedExtensions();
    QDirIterator iterator(path, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
    while (iterator.hasNext() && files.size() < 10000) {
        const QString file = iterator.next();
        if (extensions.contains(QFileInfo(file).suffix().toLower())) {
            files.append(file);
        }
    }

    if (files.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("No documents found"),
                                 QStringLiteral("This folder does not contain supported documents."));
        return false;
    }

    if (files.size() == 1) {
        openDocument(files.constFirst());
        return true;
    }

    auto *dialog = new QDialog(this);
    dialog->setWindowTitle(QStringLiteral("Documents in folder"));
    dialog->resize(560, 420);
    auto *layout = new QVBoxLayout(dialog);
    auto *hint = new QLabel(
        QStringLiteral("%1 supported documents were found. Select the documents to open; "
                       "all remaining documents can be queued for batch processing.").arg(files.size()),
        dialog);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *list = new QListWidget(dialog);
    for (const QString &file : files) {
        auto *item = new QListWidgetItem(QDir(path).relativeFilePath(file), list);
        item->setData(Qt::UserRole, file);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
    }
    layout->addWidget(list, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

    const int outcome = dialog->exec();
    QStringList selected;
    QStringList unselected;
    for (int row = 0; row < list->count(); ++row) {
        QListWidgetItem *item = list->item(row);
        (item->checkState() == Qt::Checked ? selected : unselected).append(item->data(Qt::UserRole).toString());
    }
    dialog->deleteLater();
    if (outcome != QDialog::Accepted) {
        return false;
    }
    if (selected.isEmpty()) {
        selected = files.mid(0, 1);
        unselected = files.mid(1);
    }
    openDocuments(selected + unselected);
    return true;
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent *event)
{
    QStringList files;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            const QString local = url.toLocalFile();
            if (QFileInfo(local).isDir()) {
                QDirIterator iterator(local, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
                const QStringList extensions = FormatDetector::supportedExtensions();
                while (iterator.hasNext() && files.size() < 10000) {
                    const QString file = iterator.next();
                    if (extensions.contains(QFileInfo(file).suffix().toLower())) {
                        files.append(file);
                    }
                }
            } else {
                files.append(local);
            }
        }
    }
    openDocuments(files);
    event->acceptProposedAction();
}

void MainWindow::restoreWindowState()
{
    const QString geometry = m_settings->stringValue(QStringLiteral("window/geometry"));
    if (!geometry.isEmpty()) {
        restoreGeometry(QByteArray::fromBase64(geometry.toLatin1()));
    }
    const QString state = m_settings->stringValue(QStringLiteral("window/state"));
    if (!state.isEmpty()) {
        restoreState(QByteArray::fromBase64(state.toLatin1()));
    }
}

void MainWindow::saveWindowState()
{
    m_settings->setValue(QStringLiteral("window/geometry"), QString::fromLatin1(saveGeometry().toBase64()));
    m_settings->setValue(QStringLiteral("window/state"), QString::fromLatin1(saveState().toBase64()));
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    saveWindowState();
    m_documentService->close();
    QMainWindow::closeEvent(event);
}

} // namespace averunie
