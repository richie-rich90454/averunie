#include "MainWindow.h"

#include "batch/operations/BatchOperationProcessor.h"
#include "batch/queue/BatchQueue.h"
#include "batch/scheduling/BatchScheduler.h"
#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"
#include "core/services/BookmarkService.h"
#include "core/services/SearchService.h"
#include "core/services/SessionService.h"
#include "core/services/SettingsService.h"
#include "document/detection/FormatDetector.h"
#include "formats/DocumentAdapter.h"
#include "pdf/accessibility/PdfStructureReport.h"
#include "pdf/compression/PdfCompressor.h"
#include "processing/accessibility/AccessibilityEngine.h"
#include "processing/export/DocumentExporter.h"
#include "services/DocumentService.h"
#include "services/ProcessingWorkerService.h"
#include "storage/filesystem/AppPaths.h"
#include "ui/accessibility/AccessibilityPage.h"
#include "ui/batch/BatchPage.h"
#include "ui/components/SearchResultsPanel.h"
#include "ui/home/HomePage.h"
#include "ui/ocr/OcrPage.h"
#include "ui/pdf/PdfToolsPage.h"
#include "ui/reader/ReaderPage.h"
#include "ui/settings/SettingsPage.h"
#include "ui/shell/ShortcutCatalog.h"
#include "ui/theme/ThemeManager.h"
#include "ui/workspace/DocumentWorkspace.h"
#include "workers/protocol/MessageProtocol.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonObject>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QMimeData>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QTabBar>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stop_token>

#include <atomic>
#include <functional>

namespace averunie {

namespace {

/// The worker protocol names presets in lowercase without spaces ("small" for
/// the small-file preset).
QString presetKey(CompressionPreset preset)
{
    switch (preset) {
    case CompressionPreset::Lossless:
        return QStringLiteral("lossless");
    case CompressionPreset::Balanced:
        return QStringLiteral("balanced");
    case CompressionPreset::SmallFile:
        return QStringLiteral("small");
    case CompressionPreset::Maximum:
        return QStringLiteral("maximum");
    case CompressionPreset::Custom:
        return QStringLiteral("custom");
    }
    return QStringLiteral("lossless");
}

/// Runs PDF compression in the processing worker when AverunieWorker.exe is
/// available, and in the in-process engine otherwise. The worker path never
/// invents progress: only percentages reported by the worker are forwarded.
///
/// This is called from a batch thread, so it waits on a condition variable
/// while the GUI thread owns the worker process.
Result<QString> compressPdfWithWorkerFallback(ProcessingWorkerService *worker,
                                              QLabel *statusLabel, const QString &inputPath,
                                              const QString &outputPath,
                                              const CompressionSettings &settings,
                                              const QString &ghostscriptExecutable,
                                              const std::function<void(int)> &progress,
                                              std::stop_token token)
{
    const QString fileName = QFileInfo(inputPath).fileName();
    bool workerAttempted = false;

    if (worker != nullptr && worker->isWorkerAvailable()) {
        static std::atomic<int> jobCounter{0};
        Request workerRequest;
        workerRequest.jobId = QStringLiteral("pdf-compress-%1").arg(++jobCounter);
        workerRequest.operation = QStringLiteral("pdf-compress");
        workerRequest.inputPath = inputPath;
        workerRequest.outputPath = outputPath;
        workerRequest.parameters = QJsonObject{
            {QStringLiteral("preset"), presetKey(settings.preset)},
            {QStringLiteral("jpegQuality"), settings.jpegQuality},
            {QStringLiteral("colorDpi"), settings.colorImageDpi},
            {QStringLiteral("grayDpi"), settings.grayImageDpi},
            {QStringLiteral("monoDpi"), settings.monoImageDpi},
            {QStringLiteral("optimizeImages"), settings.optimizeImages},
            {QStringLiteral("objectStreams"), settings.generateObjectStreams},
            {QStringLiteral("recompress"), settings.recompressStreams},
            {QStringLiteral("linearize"), settings.linearize},
            {QStringLiteral("flateLevel"), settings.flateCompressionLevel},
            {QStringLiteral("ghostscriptExecutable"), ghostscriptExecutable},
        };

        workerAttempted = true;

        struct WaitState
        {
            std::mutex mutex;
            std::condition_variable condition;
            bool done = false;
            bool succeeded = false;
            QString resultPath;
            QString failureMessage;
        };
        auto state = std::make_shared<WaitState>();
        const QString jobId = workerRequest.jobId;

        // Connect before submitting: the worker may answer immediately.
        const QMetaObject::Connection finishedConnection = QObject::connect(
            worker, &ProcessingWorkerService::finished, worker,
            [state, jobId, outputPath](const QString &id, const QJsonObject &result) {
                if (id != jobId) {
                    return;
                }
                const std::lock_guard lock(state->mutex);
                state->succeeded = true;
                state->resultPath =
                    result.value(QStringLiteral("outputPath")).toString(outputPath);
                state->done = true;
                state->condition.notify_all();
            },
            Qt::DirectConnection);
        const QMetaObject::Connection failedConnection = QObject::connect(
            worker, &ProcessingWorkerService::failed, worker,
            [state, jobId](const QString &id, const QString &code, const QString &message) {
                if (id != jobId) {
                    return;
                }
                const std::lock_guard lock(state->mutex);
                state->failureMessage =
                    message.isEmpty() ? code : QStringLiteral("%1 (%2)").arg(message, code);
                state->done = true;
                state->condition.notify_all();
            },
            Qt::DirectConnection);
        const QMetaObject::Connection progressConnection = QObject::connect(
            worker, &ProcessingWorkerService::progress, worker,
            [jobId, progress](const QString &id, int percent) {
                if (id == jobId) {
                    progress(percent);
                }
            },
            Qt::DirectConnection);

        Status submitted;
        // WorkerProcess lives in the GUI thread, so submission is marshalled
        // there while this batch thread waits.
        QMetaObject::invokeMethod(
            worker, [&submitted, worker, &workerRequest] {
                submitted = worker->submit(workerRequest);
            },
            Qt::BlockingQueuedConnection);

        bool succeeded = false;
        QString resultPath = outputPath;
        QString failureMessage;
        {
            std::unique_lock lock(state->mutex);
            if (submitted) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);
                while (!state->done && !token.stop_requested()
                       && std::chrono::steady_clock::now() < deadline) {
                    state->condition.wait_for(lock, std::chrono::milliseconds(200));
                }
            }
            succeeded = state->succeeded;
            if (!state->resultPath.isEmpty()) {
                resultPath = state->resultPath;
            }
            failureMessage = state->failureMessage;
        }
        QObject::disconnect(finishedConnection);
        QObject::disconnect(failedConnection);
        QObject::disconnect(progressConnection);

        if (succeeded) {
            progress(100);
            return resultPath;
        }

        if (token.stop_requested()) {
            QMetaObject::invokeMethod(
                worker, [worker, jobId] { worker->cancel(jobId); }, Qt::QueuedConnection);
            return fail(QStringLiteral("The job was cancelled"));
        }

        const QString reason = !submitted
            ? submitted.error().toString()
            : (failureMessage.isEmpty() ? QStringLiteral("no answer from the worker")
                                        : failureMessage);
        if (statusLabel != nullptr) {
            QMetaObject::invokeMethod(
                statusLabel,
                [statusLabel, fileName, reason] {
                    statusLabel->setText(
                        QStringLiteral("The processing worker could not compress %1 (%2); "
                                       "using the in-process engine.")
                            .arg(fileName, reason));
                },
                Qt::QueuedConnection);
        }
    } else if (statusLabel != nullptr) {
        QMetaObject::invokeMethod(
            statusLabel,
            [statusLabel, fileName] {
                statusLabel->setText(
                    QStringLiteral("AverunieWorker was not found; compressing %1 with the "
                                   "in-process engine.")
                        .arg(fileName));
            },
            Qt::QueuedConnection);
    }

    if (workerAttempted) {
        // A failed worker may have left a partial file behind; never let it
        // shadow the in-process result.
        QFile::remove(outputPath);
    }

    CompressionRequest request;
    request.inputPath = inputPath;
    request.outputPath = outputPath;
    request.settings = settings;
    request.ghostscriptExecutable = ghostscriptExecutable;

    PdfCompressor compressor;
    const Result<CompressionReport> report = compressor.compress(request);
    if (!report) {
        return std::unexpected(report.error());
    }
    progress(100);
    return outputPath;
}

/// Worker operation name for a batch OCR operation, or an empty string when
/// the operation is not OCR.
QString workerOcrOperation(const QString &operationId)
{
    if (operationId == QStringLiteral("ocr-to-text")) {
        return QStringLiteral("ocr-text");
    }
    if (operationId == QStringLiteral("searchable-pdf")) {
        return QStringLiteral("ocr-searchable-pdf");
    }
    return {};
}

/// Runs an OCR batch operation in the processing worker when AverunieWorker.exe
/// is available. The worker OCR handlers read "dpi" and "language" (plus the
/// optional "mode" and "engine"), so only the values we actually have are sent.
/// Progress is forwarded verbatim and never invented.
///
/// Called from a batch thread: it waits on a condition variable while the GUI
/// thread owns the worker process.
Result<QString> ocrWithWorkerFallback(ProcessingWorkerService *worker, QLabel *statusLabel,
                                      const QString &operationId, const QString &inputPath,
                                      const QString &outputPath, int dpi,
                                      const QString &language,
                                      const std::function<void(int)> &progress,
                                      std::stop_token token)
{
    const QString fileName = QFileInfo(inputPath).fileName();
    const QString workerOperation = workerOcrOperation(operationId);
    if (worker == nullptr || !worker->isWorkerAvailable() || workerOperation.isEmpty()) {
        if (statusLabel != nullptr) {
            QMetaObject::invokeMethod(
                statusLabel,
                [statusLabel, fileName] {
                    statusLabel->setText(
                        QStringLiteral("AverunieWorker was not found; running OCR on %1 "
                                       "with the in-process engine.")
                            .arg(fileName));
                },
                Qt::QueuedConnection);
        }
        return fail(ErrorCode::ExternalToolUnavailable,
                    QStringLiteral("The processing worker is unavailable"));
    }

    static std::atomic<int> jobCounter{0};
    Request workerRequest;
    workerRequest.jobId = QStringLiteral("%1-%2").arg(workerOperation).arg(++jobCounter);
    workerRequest.operation = workerOperation;
    workerRequest.inputPath = inputPath;
    workerRequest.outputPath = outputPath;
    workerRequest.parameters = QJsonObject{
        {QStringLiteral("dpi"), dpi},
        {QStringLiteral("language"), language},
    };

    struct WaitState
    {
        std::mutex mutex;
        std::condition_variable condition;
        bool done = false;
        bool succeeded = false;
        QString resultPath;
        QString failureMessage;
    };
    auto state = std::make_shared<WaitState>();
    const QString jobId = workerRequest.jobId;

    // Connect before submitting: the worker may answer immediately.
    const QMetaObject::Connection finishedConnection = QObject::connect(
        worker, &ProcessingWorkerService::finished, worker,
        [state, jobId, outputPath](const QString &id, const QJsonObject &result) {
            if (id != jobId) {
                return;
            }
            const std::lock_guard lock(state->mutex);
            state->succeeded = true;
            state->resultPath =
                result.value(QStringLiteral("outputPath")).toString(outputPath);
            state->done = true;
            state->condition.notify_all();
        },
        Qt::DirectConnection);
    const QMetaObject::Connection failedConnection = QObject::connect(
        worker, &ProcessingWorkerService::failed, worker,
        [state, jobId](const QString &id, const QString &code, const QString &message) {
            if (id != jobId) {
                return;
            }
            const std::lock_guard lock(state->mutex);
            state->failureMessage =
                message.isEmpty() ? code : QStringLiteral("%1 (%2)").arg(message, code);
            state->done = true;
            state->condition.notify_all();
        },
        Qt::DirectConnection);
    const QMetaObject::Connection progressConnection = QObject::connect(
        worker, &ProcessingWorkerService::progress, worker,
        [jobId, progress](const QString &id, int percent) {
            if (id == jobId) {
                progress(percent);
            }
        },
        Qt::DirectConnection);

    Status submitted;
    // WorkerProcess lives in the GUI thread, so submission is marshalled
    // there while this batch thread waits.
    QMetaObject::invokeMethod(
        worker, [&submitted, worker, &workerRequest] { submitted = worker->submit(workerRequest); },
        Qt::BlockingQueuedConnection);

    bool succeeded = false;
    QString resultPath = outputPath;
    QString failureMessage;
    {
        std::unique_lock lock(state->mutex);
        if (submitted) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);
            while (!state->done && !token.stop_requested()
                   && std::chrono::steady_clock::now() < deadline) {
                state->condition.wait_for(lock, std::chrono::milliseconds(200));
            }
        }
        succeeded = state->succeeded;
        if (!state->resultPath.isEmpty()) {
            resultPath = state->resultPath;
        }
        failureMessage = state->failureMessage;
    }
    QObject::disconnect(finishedConnection);
    QObject::disconnect(failedConnection);
    QObject::disconnect(progressConnection);

    if (succeeded) {
        return resultPath;
    }

    if (token.stop_requested()) {
        QMetaObject::invokeMethod(
            worker, [worker, jobId] { worker->cancel(jobId); }, Qt::QueuedConnection);
        return fail(QStringLiteral("The job was cancelled"));
    }

    const QString reason = !submitted
        ? submitted.error().toString()
        : (failureMessage.isEmpty() ? QStringLiteral("no answer from the worker")
                                    : failureMessage);
    if (statusLabel != nullptr) {
        QMetaObject::invokeMethod(
            statusLabel,
            [statusLabel, fileName, reason] {
                statusLabel->setText(
                    QStringLiteral("The processing worker could not run OCR on %1 (%2); "
                                   "using the in-process engine.")
                        .arg(fileName, reason));
            },
            Qt::QueuedConnection);
    }
    return fail(ErrorCode::General, QStringLiteral("The worker OCR job failed"), reason);
}

} // namespace

MainWindow::~MainWindow() = default;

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

    m_searchDatabasePath =
        QDir(AppPaths::dataDirectory()).filePath(QStringLiteral("search-index.sqlite"));
    QDir().mkpath(AppPaths::dataDirectory());
    m_searchService = std::make_unique<SearchService>(m_searchDatabasePath);
    (void)m_searchService->open();
    m_sessionService = std::make_unique<SessionService>(m_settings);

    auto *central = new QWidget(this);
    auto *layout = new QHBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_navigation = new QListWidget(central);
    m_navigation->setObjectName(QStringLiteral("navigationRail"));
    m_navigation->setFixedWidth(176);
    m_navigation->setFocusPolicy(Qt::StrongFocus);

    auto *rightSide = new QWidget(central);
    auto *rightLayout = new QVBoxLayout(rightSide);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);

    m_documentTabs = new QTabBar(rightSide);
    m_documentTabs->setObjectName(QStringLiteral("documentTabs"));
    m_documentTabs->setAccessibleName(QStringLiteral("Open documents"));
    m_documentTabs->setAccessibleDescription(
        QStringLiteral("Switch between open documents. Ctrl+Tab goes to the next tab, "
                       "Ctrl+Shift+Tab to the previous one, and Ctrl+W closes the current tab."));
    m_documentTabs->setTabsClosable(true);
    m_documentTabs->setMovable(false);
    m_documentTabs->setExpanding(false);
    m_documentTabs->setElideMode(Qt::ElideRight);
    m_documentTabs->setUsesScrollButtons(true);
    m_documentTabs->hide();

    m_pages = new QStackedWidget(rightSide);
    rightLayout->addWidget(m_documentTabs);
    rightLayout->addWidget(m_pages, 1);

    layout->addWidget(m_navigation);
    layout->addWidget(rightSide, 1);
    setCentralWidget(central);

    m_homePage = new HomePage(m_pages);
    m_workspace = new DocumentWorkspace(bookmarkService, m_pages, m_settings);
    m_readerPage = new ReaderPage(m_settings, m_pages, bookmarkService);
    m_accessibilityPage = new AccessibilityPage(m_pages);
    m_ocrPage = new OcrPage(m_pages);
    m_pdfToolsPage = new PdfToolsPage(m_pages);
    m_batchPage = new BatchPage(m_pages);
    m_workerService = new ProcessingWorkerService(QString(), this);
    m_settingsPage = new SettingsPage(m_settings, m_themeManager, m_pages);

    m_pages->addWidget(m_homePage);
    m_pages->addWidget(m_workspace);
    m_pages->addWidget(m_readerPage);
    m_pages->addWidget(m_accessibilityPage);
    m_pages->addWidget(m_ocrPage);
    m_pages->addWidget(m_pdfToolsPage);
    m_pages->addWidget(m_batchPage);
    m_pages->addWidget(m_settingsPage);

    connect(m_documentTabs, &QTabBar::tabCloseRequested, this, &MainWindow::closeDocumentTab);
    connect(m_documentTabs, &QTabBar::currentChanged, this, &MainWindow::activateDocumentTab);
    connect(m_workspace, &DocumentWorkspace::pageChanged, this, [this](int page, int) {
        if (m_activeDocument >= 0 && m_activeDocument < m_openDocuments.size()) {
            m_openDocuments[m_activeDocument].pageIndex = page;
        }
    });

    createNavigation();
    createMenus();
    createToolBar();
    createStatusBar();
    createSearchDock();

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

    connect(m_workspace, &DocumentWorkspace::openDocumentRequested,
            this, &MainWindow::openDocument);
    connect(m_workspace, &DocumentWorkspace::structureReportChanged, this,
            [this](const PdfStructureReport &report) {
                m_accessibilityPage->setStructureHints(
                    readingOrderHintsFromStructure(report, m_workspace->document()));
            });

    connect(m_accessibilityPage, &AccessibilityPage::navigateToLocation, this,
            [this](int pageIndex, quint64) {
                showSection(Section::Document);
                m_workspace->goToPage(pageIndex);
            });

    configureBatch();
    refreshHome();
    restoreWindowState();
    showSection(Section::Home);
    restoreSession();
}

void MainWindow::configureBatch()
{
    const QString defaultOutput = QDir(AppPaths::dataDirectory()).filePath(QStringLiteral("output"));
    if (!QDir().mkpath(defaultOutput)) {
        qWarning() << "Could not create the batch output directory" << defaultOutput;
    }
    m_batchPage->setOutputDirectory(defaultOutput);

    // OCR runs in the isolated AverunieWorker process when it is deployed; the
    // processor falls back to the in-process engine on any worker failure.
    BatchOperationProcessor::WorkerOcr workerOcr =
        [this](const QString &operationId, const QString &inputPath, const QString &outputPath,
               int dpi, const QString &language, BatchScheduler::ProgressCallback progress,
               std::stop_token token) {
            return ocrWithWorkerFallback(m_workerService, m_statusLabel, operationId, inputPath,
                                         outputPath, dpi, language, progress, token);
        };
    m_batchPage->setWorkerOcr(workerOcr);

    // Compression runs in the isolated AverunieWorker process when it is
    // deployed, and every other operation goes through the shared catalog.
    m_batchPage->setProcessor(
        [this, workerOcr](BatchItem &item, BatchScheduler::ProgressCallback progress,
                          std::stop_token token) -> Result<QString> {
            const QFileInfo input(item.inputPath);
            QString output = item.outputPath;
            if (output.isEmpty()) {
                output = QDir(input.absolutePath()).filePath(input.completeBaseName());
            }
            const QString outputDirectory = QFileInfo(output).absolutePath();

            if (item.operationId == QStringLiteral("compress")) {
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
                QString target = QDir(outputDirectory)
                    .filePath(QFileInfo(output).completeBaseName() + QStringLiteral(".pdf"));
                if (QFileInfo(target) == input) {
                    target = QDir(outputDirectory)
                        .filePath(QFileInfo(output).completeBaseName()
                                  + QStringLiteral("-compressed.pdf"));
                }
                return compressPdfWithWorkerFallback(
                    m_workerService, m_statusLabel, input.absoluteFilePath(), target,
                    CompressionSettings::forPreset(preset),
                    m_settings->stringValue(SettingsService::kGhostscriptPath), progress,
                    token);
            }

            BatchOperationProcessor::Options options;
            options.workerOcr = workerOcr;
            const BatchScheduler::Processor inner =
                BatchOperationProcessor::create(item.operationId, outputDirectory, options);
            if (!inner) {
                return fail(QStringLiteral("The selected batch operation is unavailable"));
            }
            return inner(item, progress, token);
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
        updateDocumentTabVisibility();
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
    QAction *closeAction = fileMenu->addAction(QStringLiteral("Close document tab"));
    closeAction->setShortcut(QKeySequence::Close);
    fileMenu->addSeparator();
    QAction *quitAction = fileMenu->addAction(QStringLiteral("Quit"));
    quitAction->setShortcut(QKeySequence::Quit);

    QMenu *viewMenu = menuBar()->addMenu(QStringLiteral("View"));
    m_searchAction = viewMenu->addAction(QStringLiteral("Search all documents"));
    m_searchAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
    m_searchAction->setStatusTip(
        QStringLiteral("Search every indexed document and open a result"));
    QAction *nextTabAction = viewMenu->addAction(QStringLiteral("Next document tab"));
    nextTabAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Tab")));
    nextTabAction->setStatusTip(QStringLiteral("Show the next open document"));
    QAction *previousTabAction = viewMenu->addAction(QStringLiteral("Previous document tab"));
    previousTabAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+Tab")));
    previousTabAction->setStatusTip(QStringLiteral("Show the previous open document"));
    viewMenu->addSeparator();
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
    QAction *findAction = goMenu->addAction(QStringLiteral("Find in document"));
    goMenu->addSeparator();
    QAction *ocrAction = goMenu->addAction(QStringLiteral("Text recognition workspace"));
    QAction *batchAction = goMenu->addAction(QStringLiteral("Batch workspace"));
    QAction *cancelAction = goMenu->addAction(QStringLiteral("Cancel operation"));
    QAction *settingsAction = goMenu->addAction(QStringLiteral("Settings"));

    catalog.registerAction(QStringLiteral("nextPage"), nextPageAction);
    catalog.registerAction(QStringLiteral("previousPage"), previousPageAction);
    catalog.registerAction(QStringLiteral("zoomIn"), zoomInAction);
    catalog.registerAction(QStringLiteral("zoomOut"), zoomOutAction);
    catalog.registerAction(QStringLiteral("fitWidth"), fitWidthAction);
    catalog.registerAction(QStringLiteral("fitPage"), fitPageAction);
    catalog.registerAction(QStringLiteral("search"), findAction);
    catalog.registerAction(QStringLiteral("startOcr"), ocrAction);
    catalog.registerAction(QStringLiteral("startBatch"), batchAction);
    catalog.registerAction(QStringLiteral("cancelOperation"), cancelAction);
    catalog.registerAction(QStringLiteral("settings"), settingsAction);

    connect(nextPageAction, &QAction::triggered, m_workspace, &DocumentWorkspace::nextPage);
    connect(previousPageAction, &QAction::triggered, m_workspace, &DocumentWorkspace::previousPage);
    connect(zoomInAction, &QAction::triggered, m_workspace, &DocumentWorkspace::zoomIn);
    connect(zoomOutAction, &QAction::triggered, m_workspace, &DocumentWorkspace::zoomOut);
    connect(fitWidthAction, &QAction::triggered, m_workspace, &DocumentWorkspace::fitWidth);
    connect(fitPageAction, &QAction::triggered, m_workspace, &DocumentWorkspace::fitPage);
    connect(findAction, &QAction::triggered, m_workspace, &DocumentWorkspace::focusSearch);
    connect(ocrAction, &QAction::triggered, this, [this]() { showSection(Section::Ocr); });
    connect(batchAction, &QAction::triggered, this, [this]() { showSection(Section::Batch); });
    connect(cancelAction, &QAction::triggered, this, &MainWindow::cancelRunningOperation);
    connect(settingsAction, &QAction::triggered, this, [this]() { showSection(Section::Settings); });

    QMenu *helpMenu = menuBar()->addMenu(QStringLiteral("Help"));
    QAction *aboutAction = helpMenu->addAction(QStringLiteral("About Averunie"));
    QAction *logAction = helpMenu->addAction(QStringLiteral("Open log folder"));

    connect(openAction, &QAction::triggered, this, &MainWindow::openDocumentDialog);
    connect(openFolderAction, &QAction::triggered, this, &MainWindow::openFolderDialog);
    connect(printAction, &QAction::triggered, m_workspace, &DocumentWorkspace::printDocument);
    connect(closeAction, &QAction::triggered, this, &MainWindow::closeCurrentDocumentTab);
    connect(nextTabAction, &QAction::triggered, this, [this]() {
        if (m_openDocuments.isEmpty()) {
            return;
        }
        activateDocumentTab((m_activeDocument + 1) % m_openDocuments.size());
    });
    connect(previousTabAction, &QAction::triggered, this, [this]() {
        const int count = m_openDocuments.size();
        if (count == 0) {
            return;
        }
        const int previous = m_activeDocument < 0 ? count - 1 : (m_activeDocument + count - 1) % count;
        activateDocumentTab(previous);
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
    m_searchAction->setIcon(style()->standardIcon(QStyle::SP_FileDialogContentsView));
    toolbar->addAction(m_searchAction);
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

void MainWindow::createSearchDock()
{
    m_searchDock = new QDockWidget(QStringLiteral("Search"), this);
    m_searchDock->setObjectName(QStringLiteral("searchDock"));
    m_searchDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    m_searchDock->setAccessibleName(QStringLiteral("Document search"));

    m_searchPanel = new SearchResultsPanel(m_searchDock);
    m_searchPanel->setAccessibleName(QStringLiteral("Search indexed documents"));
    m_searchPanel->setSearchService(m_searchService.get());
    m_searchDock->setWidget(m_searchPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_searchDock);
    m_searchDock->hide();

    connect(m_searchAction, &QAction::triggered, this, &MainWindow::openSearch);
    connect(m_searchPanel, &SearchResultsPanel::pageActivated,
            this, &MainWindow::activateSearchResult);
}

void MainWindow::openSearch()
{
    m_searchDock->show();
    m_searchDock->raise();
    m_searchPanel->focusSearch();
}

void MainWindow::cancelRunningOperation()
{
    if (m_batchPage->scheduler()->isRunning()) {
        m_batchPage->scheduler()->cancel();
        m_statusLabel->setText(QStringLiteral("Cancelling the running batch operation\u2026"));
        return;
    }
    if (m_ocrPage->isRecognitionRunning()) {
        m_ocrPage->cancelRecognition();
        m_statusLabel->setText(QStringLiteral("Cancelling text recognition\u2026"));
    }
}

void MainWindow::activateSearchResult(const QString &path, int pageIndex)
{
    if (m_documentService->currentPath() != path) {
        openDocument(path);
        if (m_documentService->currentPath() != path) {
            return;
        }
    }
    showSection(Section::Document);
    m_workspace->goToPage(pageIndex);
}

void MainWindow::indexDocumentInBackground(const Document &document)
{
    // A separate SearchService connection keeps indexing off the GUI thread
    // while the search panel keeps reading through its own connection.
    const QString databasePath = m_searchDatabasePath;
    m_indexThread = std::jthread([this, databasePath, document](std::stop_token stop) {
        SearchService index(databasePath);
        if (!index.open()) {
            return;
        }
        if (stop.stop_requested()) {
            return;
        }
        QString message;
        if (const Status status = index.indexDocument(document); !status) {
            message = QStringLiteral("Search indexing failed for %1: %2")
                          .arg(document.displayName, status.error().toString());
        } else {
            message = QStringLiteral("Indexed %1 for search").arg(document.displayName);
        }
        index.close();
        QMetaObject::invokeMethod(
            this, [this, message] { m_statusLabel->setText(message); }, Qt::QueuedConnection);
    });
}

void MainWindow::refreshHome()
{
    m_homePage->setRecentDocuments(m_documentService->recentDocuments());
}

void MainWindow::showSection(Section section)
{
    m_navigation->setCurrentRow(static_cast<int>(section));
    m_pages->setCurrentIndex(static_cast<int>(section));
    updateDocumentTabVisibility();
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
    const int existing = documentTabIndex(path);
    if (existing >= 0) {
        activateDocumentTab(existing);
        showSection(Section::Document);
        m_statusLabel->setText(
            QStringLiteral("%1 is already open").arg(QFileInfo(path).fileName()));
        return;
    }

    OpenDocument document;
    document.path = SessionService::normalizedPath(path);
    {
        const QSignalBlocker blocker(m_documentTabs);
        m_openDocuments.append(document);
        const int index = m_openDocuments.size() - 1;
        m_documentTabs->addTab(QFileInfo(document.path).fileName());
        m_documentTabs->setTabToolTip(index, document.path);
        m_documentTabs->setTabData(index, document.path);
        m_documentTabs->setCurrentIndex(index);
    }

    const int index = m_openDocuments.size() - 1;
    activateDocumentTab(index);
    if (m_activeDocument != index) {
        // The document could not be loaded (or the password prompt was
        // cancelled), so the tab that was never shown is dropped again.
        const QSignalBlocker blocker(m_documentTabs);
        m_openDocuments.removeAt(index);
        m_documentTabs->removeTab(index);
        if (m_activeDocument >= 0) {
            m_documentTabs->setCurrentIndex(m_activeDocument);
        }
        updateDocumentTabVisibility();
        return;
    }

    updateDocumentTabVisibility();
    showSection(Section::Document);
    m_statusLabel->setText(
        QStringLiteral("Opened %1").arg(QFileInfo(document.path).fileName()));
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

int MainWindow::documentTabIndex(const QString &path) const
{
    for (int index = 0; index < m_openDocuments.size(); ++index) {
        if (SessionService::samePath(m_openDocuments.at(index).path, path)) {
            return index;
        }
    }
    return -1;
}

void MainWindow::updateDocumentTabVisibility()
{
    if (m_documentTabs == nullptr || m_pages == nullptr) {
        return;
    }
    const int section = m_pages->currentIndex();
    const bool documentSection = section == static_cast<int>(Section::Document)
        || section == static_cast<int>(Section::Reader)
        || section == static_cast<int>(Section::Accessibility)
        || section == static_cast<int>(Section::Ocr);
    m_documentTabs->setVisible(documentSection && !m_openDocuments.isEmpty());
}

void MainWindow::captureActiveDocumentPosition()
{
    if (m_activeDocument < 0 || m_activeDocument >= m_openDocuments.size()) {
        return;
    }
    m_openDocuments[m_activeDocument].pageIndex = m_workspace->currentPage();
}

void MainWindow::activateDocumentTab(int index)
{
    if (index < 0 || index >= m_openDocuments.size() || index == m_activeDocument) {
        return;
    }

    captureActiveDocumentPosition();
    const int previous = m_activeDocument;
    m_activeDocument = index;
    {
        const QSignalBlocker blocker(m_documentTabs);
        m_documentTabs->setCurrentIndex(index);
    }

    if (loadDocumentForTab(index)) {
        return;
    }

    m_activeDocument = previous;
    if (previous >= 0) {
        const QSignalBlocker blocker(m_documentTabs);
        m_documentTabs->setCurrentIndex(previous);
    } else {
        clearDocumentViews();
        m_documentService->close();
    }
}

bool MainWindow::loadDocumentForTab(int index)
{
    if (index < 0 || index >= m_openDocuments.size()) {
        return false;
    }
    // A copy: displaying the document resets the workspace page and the
    // pageChanged signal rewrites the stored entry while it loads.
    const OpenDocument entry = m_openDocuments.at(index);

    LoadOptions options;
    Result<Document> result = m_documentService->open(entry.path, options);

    int attempts = 0;
    while (!result && result.error().code == ErrorCode::PasswordRequired && attempts < 3) {
        bool accepted = false;
        const QString password = QInputDialog::getText(
            this, QStringLiteral("Password required"),
            QStringLiteral("This document is protected. Enter its password:"),
            QLineEdit::Password, QString(), &accepted);
        if (!accepted) {
            return false;
        }
        options.password = password;
        result = m_documentService->open(entry.path, options);
        ++attempts;
    }

    if (!result) {
        QMessageBox::warning(this, QStringLiteral("Could not open document"), result.error().toString());
        m_statusLabel->setText(
            QStringLiteral("Could not open %1").arg(QFileInfo(entry.path).fileName()));
        return false;
    }

    const Document &document = *result;
    m_workspace->display(document);
    m_readerPage->setDocument(document);
    m_accessibilityPage->setDocument(document);
    m_ocrPage->setDocument(document);

    if (entry.pageIndex > 0) {
        m_workspace->goToPage(entry.pageIndex);
    }
    if (!m_indexedPaths.contains(entry.path)) {
        m_indexedPaths.insert(entry.path);
        indexDocumentInBackground(document);
    }
    return true;
}

bool MainWindow::documentHasUnsavedChanges(int index) const
{
    // Documents are read-only today. An editable workspace must report its
    // unsaved state here so closeDocumentTab can ask before discarding it.
    Q_UNUSED(index)
    return false;
}

void MainWindow::closeDocumentTab(int index)
{
    if (index < 0 || index >= m_openDocuments.size()) {
        return;
    }
    const bool wasActive = index == m_activeDocument;
    if (wasActive) {
        captureActiveDocumentPosition();
    }
    if (documentHasUnsavedChanges(index)) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Close document"),
            QStringLiteral("Discard unsaved changes to %1?")
                .arg(QFileInfo(m_openDocuments.at(index).path).fileName()),
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Discard) {
            return;
        }
    }

    {
        const QSignalBlocker blocker(m_documentTabs);
        m_openDocuments.removeAt(index);
        m_documentTabs->removeTab(index);
    }

    if (m_openDocuments.isEmpty()) {
        m_activeDocument = -1;
        clearDocumentViews();
        m_documentService->close();
        updateDocumentTabVisibility();
        showSection(Section::Home);
        return;
    }

    if (!wasActive) {
        if (index < m_activeDocument) {
            --m_activeDocument;
        }
        const QSignalBlocker blocker(m_documentTabs);
        m_documentTabs->setCurrentIndex(m_activeDocument);
        updateDocumentTabVisibility();
        return;
    }

    m_activeDocument = -1;
    const int next = qMin(index, m_openDocuments.size() - 1);
    activateDocumentTab(next);
    updateDocumentTabVisibility();
}

void MainWindow::closeCurrentDocumentTab()
{
    if (m_activeDocument >= 0) {
        closeDocumentTab(m_activeDocument);
    }
}

void MainWindow::clearDocumentViews()
{
    m_workspace->clear();
    m_readerPage->clearDocument();
    m_accessibilityPage->clearDocument();
    m_ocrPage->clear();
}

void MainWindow::restoreSession()
{
    if (m_sessionService == nullptr) {
        return;
    }
    const SessionState state = m_sessionService->load();
    if (state.documents.isEmpty()) {
        return;
    }

    {
        const QSignalBlocker blocker(m_documentTabs);
        for (const SessionDocument &document : state.documents) {
            OpenDocument entry;
            entry.path = document.path;
            entry.pageIndex = document.pageIndex;
            entry.location = document.location;
            m_openDocuments.append(entry);
            const int index = m_openDocuments.size() - 1;
            m_documentTabs->addTab(QFileInfo(entry.path).fileName());
            m_documentTabs->setTabToolTip(index, entry.path);
            m_documentTabs->setTabData(index, entry.path);
        }
    }

    int active = 0;
    for (int index = 0; index < m_openDocuments.size(); ++index) {
        if (SessionService::samePath(m_openDocuments.at(index).path, state.activePath)) {
            active = index;
            break;
        }
    }

    activateDocumentTab(active);
    if (m_activeDocument >= 0) {
        showSection(Section::Document);
    }
    if (!state.missingPaths.isEmpty()) {
        m_statusLabel->setText(
            QStringLiteral("%1 document(s) from the previous session are no longer available")
                .arg(state.missingPaths.size()));
    }
    updateDocumentTabVisibility();
}

void MainWindow::saveSession()
{
    if (m_sessionService == nullptr) {
        return;
    }
    SessionState state;
    for (const OpenDocument &document : m_openDocuments) {
        SessionDocument entry;
        entry.path = document.path;
        entry.pageIndex = document.pageIndex;
        entry.location = document.location;
        state.documents.append(entry);
    }
    if (m_activeDocument >= 0 && m_activeDocument < m_openDocuments.size()) {
        state.activePath = m_openDocuments.at(m_activeDocument).path;
    }
    m_sessionService->save(state);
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
    captureActiveDocumentPosition();
    saveSession();
    saveWindowState();
    m_documentService->close();
    QMainWindow::closeEvent(event);
}

} // namespace averunie
