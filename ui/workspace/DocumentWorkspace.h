#pragma once

#include <QWidget>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include <QList>
#include <QSet>

#include "core/domain/DocumentModel.h"
#include "pdf/annotations/PdfAnnotationWriter.h"
#include "pdf/attachments/PageLabels.h"

class QAction;
class QComboBox;
class QHBoxLayout;
class QImage;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QResizeEvent;
class QShowEvent;
class QSpinBox;
class QStackedWidget;
class QTabWidget;
class QTextBrowser;
class QTimer;
class QToolButton;
class QTreeWidget;

#ifdef AVERUNIE_HAVE_QT_PDF
class QPdfDocument;
class QPdfSearchModel;
class QPdfView;
#endif

namespace averunie {

class AnnotationsPanel;
class AttachmentsPanel;
class BookmarkService;
class BookmarkPanel;
class FormsPanel;
class OutlinePanel;
class PageCache;
class PdfDragSelectionLayer;
class PdfSpreadView;
class SettingsService;
class SignaturesPanel;
struct PdfStructureReport;

/// The document canvas: a PDF viewer with thumbnails, search, zoom, and an
/// inspector, plus a structural preview for non-PDF documents.
class DocumentWorkspace : public QWidget
{
    Q_OBJECT

public:
    explicit DocumentWorkspace(BookmarkService *bookmarkService = nullptr,
                               QWidget *parent = nullptr,
                               SettingsService *settings = nullptr);
    ~DocumentWorkspace() override;

    void display(const Document &document);
    void clear();

    [[nodiscard]] bool hasDocument() const { return m_hasDocument; }
    [[nodiscard]] bool isPdf() const;
    [[nodiscard]] int currentPage() const;
    [[nodiscard]] int pageCount() const;
    [[nodiscard]] const Document &document() const { return m_document; }

public slots:
    void goToPage(int pageIndex);
    void nextPage();
    void previousPage();
    void zoomIn();
    void zoomOut();
    void fitWidth();
    void fitPage();
    void setSearchText(const QString &text);
    void findNext();
    void findPrevious();
    void printDocument();

signals:
    void pageChanged(int pageIndex, int pageCount);
    void documentCleared();
    /// Emitted whenever the structure tab has new content, so tests and
    /// callers can react without polling the widgets.
    void structureReportChanged();
    /// Emitted after a successful Office-to-PDF conversion when the user asks
    /// to open the result. The shell decides where the new document tab goes.
    void openDocumentRequested(const QString &path);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void buildUi();
    void buildToolbar(QWidget *container, QHBoxLayout *layout);
    void buildStructurePanel();
    void handlePageChange(int page);
    void applyLayoutMode();
    void releasePdfViews();
    void refreshSearchStatus();
    int pdfSearchIndex() const;
    void setPdfSearchIndex(int index);
    void displayPdf(const Document &document);
    void displayGeneric(const Document &document);
    void refreshDetails(const Document &document);
    void requestPageLabels(const QString &path);
    void cancelPageLabels();
    void refreshThumbnailLabels();
    [[nodiscard]] QString thumbnailText(int page) const;
    void updatePageLabelDisplay();
    void resetThumbnails(const Document &document);
    void cancelThumbnailRendering();
    void updateThumbnailRange();
    void ensureThumbnail(int page);
    void enqueueThumbnail(int page);
    void applyThumbnailIcon(int page, const QImage &image);
    void updateThumbnailCacheStatus();
    void renderNextThumbnail();

    void buildAnnotationMenu(QHBoxLayout *layout);
    void updateAnnotationActions();
    void setAnnotationTool(AnnotationType type, bool rectangle);
    void useTextSelection(int page, const QVector<QRectF> &lines, const QString &text);
    void authorAnnotation(AnnotationType type, int page, const QVector<QRectF> &rectangles,
                          const QString &text);
    void clearAnnotationSelection();
    void refreshAnnotationsTab(const QString &path);
    void showAnnotationStatus(const QString &message);

    void convertOfficeDocumentToPdf();
    void updateToolbarActions();
    void openRotationTools();

    void setStructureTabVisible(bool visible);
    void requestStructureAnalysis(const QString &path);
    void cancelStructureAnalysis();
    void tryStartStructureAnalysis();
    void startStructureThread(const QString &path);
    void applyStructureReport(const PdfStructureReport &report);
    void showStructureMessage(const QString &message);

    Document m_document;
    bool m_hasDocument = false;

    QStackedWidget *m_viewerStack = nullptr;
    QListWidget *m_thumbnailList = nullptr;
    QTabWidget *m_inspector = nullptr;
    QLabel *m_documentTitle = nullptr;
    QLabel *m_documentSubtitle = nullptr;
    QSpinBox *m_pageSpin = nullptr;
    QLabel *m_pageLabelLabel = nullptr;
    QLabel *m_pageCountLabel = nullptr;
    PageLabelMapping m_pageLabels;
    QComboBox *m_layoutSelector = nullptr;
    QLineEdit *m_searchField = nullptr;
    QLabel *m_searchStatus = nullptr;
    QToolButton *m_annotateButton = nullptr;
    QToolButton *m_convertToPdfButton = nullptr;
    QToolButton *m_rotateToToolsButton = nullptr;
    QMenu *m_annotateMenu = nullptr;
    QAction *m_selectTextAction = nullptr;
    QAction *m_highlightAction = nullptr;
    QAction *m_underlineAction = nullptr;
    QAction *m_strikeoutAction = nullptr;
    QAction *m_textNoteAction = nullptr;
    QAction *m_freeTextAction = nullptr;
    QAction *m_clearAnnotationSelectionAction = nullptr;
    QLabel *m_annotationStatus = nullptr;
    AnnotationType m_annotationToolType = AnnotationType::Highlight;
    int m_annotationPage = -1;
    QVector<QRectF> m_annotationRectangles;
    QString m_annotationText;
    QTextBrowser *m_textView = nullptr;
    QTextBrowser *m_detailsView = nullptr;
    QTextBrowser *m_textInspector = nullptr;
    OutlinePanel *m_outlinePanel = nullptr;
    BookmarkPanel *m_bookmarkPanel = nullptr;
    FormsPanel *m_formsPanel = nullptr;
    SignaturesPanel *m_signaturesPanel = nullptr;
    AnnotationsPanel *m_annotationsPanel = nullptr;
    AttachmentsPanel *m_attachmentsPanel = nullptr;
    BookmarkService *m_bookmarkService = nullptr;
    SettingsService *m_settings = nullptr;
    QLabel *m_imageView = nullptr;
    QWidget *m_emptyView = nullptr;

    QWidget *m_structurePanel = nullptr;
    QLabel *m_structureStatus = nullptr;
    QLabel *m_structureSummary = nullptr;
    QTreeWidget *m_structureTree = nullptr;
    QTreeWidget *m_findingsTree = nullptr;

    int m_thumbnailPageCount = 0;
    /// One item per page exists, but only the items near the visible range
    /// hold a QIcon. Offscreen items fall back to a text placeholder and are
    /// restored from the bounded cache when they scroll back into view.
    std::unique_ptr<PageCache> m_thumbnailCache;
    QLabel *m_thumbnailCacheStatus = nullptr;
    QTimer *m_thumbnailTimer = nullptr;
    QList<int> m_thumbnailQueue;
    QSet<int> m_queuedThumbnails;
    QSet<int> m_loadedThumbnails;

    // The structure analysis runs off the GUI thread. A new document only
    // requests a stop and records the newest path; the running read is joined
    // when it finishes, so opening a document never waits on it.
    std::jthread m_structureThread;
    std::atomic_bool m_structureRunning{false};
    int m_structureGeneration = 0;
    QString m_pendingStructurePath;
    bool m_structurePending = false;

    // Page labels are read off the GUI thread too. The job is shared with the
    // reader so an abandoned read can finish without touching this widget.
    struct PageLabelJob
    {
        std::mutex mutex;
        std::condition_variable_any condition;
        bool done = false;
        bool abandoned = false;
        PageLabelMapping mapping;
    };
    std::jthread m_pageLabelThread;
    std::shared_ptr<PageLabelJob> m_pageLabelJob;
    int m_pageLabelGeneration = 0;

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument *m_pdfDocument = nullptr;
    QPdfView *m_pdfView = nullptr;
    PdfSpreadView *m_spreadView = nullptr;
    PdfDragSelectionLayer *m_annotationLayer = nullptr;
    QPdfSearchModel *m_searchModel = nullptr;
    bool m_spreadActive = false;
#endif
};

} // namespace averunie
