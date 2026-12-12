#pragma once

#include <QWidget>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include <QList>
#include <QSet>
#include <QStringList>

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
    /// Cumulative clockwise rotation of the view, applied to the original.
    [[nodiscard]] int viewRotationDegrees() const { return m_rotationDegrees; }
    /// The temporary rotated PDF currently shown, or empty when unrotated.
    [[nodiscard]] QString viewRotationTempPath() const
    {
        return m_rotationTempPaths.isEmpty() ? QString() : m_rotationTempPaths.last();
    }

public slots:
    void goToPage(int pageIndex);
    /// Focuses the in-document search field.
    void focusSearch();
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
    void rotateViewLeft();
    void rotateViewRight();
    void resetViewRotation();

signals:
    void pageChanged(int pageIndex, int pageCount);
    void documentCleared();
    /// Emitted whenever the structure tab has new content, so tests and
    /// callers can react without polling the widgets.
    void structureReportChanged(const PdfStructureReport &report);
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
    void prioritizeThumbnailQueue(int page);
    void updateThumbnailRange();
    void ensureThumbnail(int page);
    void enqueueThumbnail(int page);
    void applyThumbnailIcon(int page, const QImage &image);
    void updateThumbnailCacheStatus();
    void renderNextThumbnail();

    void buildAnnotationMenu(QHBoxLayout *layout);
    void updateAnnotationActions();
    void setAnnotationTool(AnnotationType type, bool rectangle, bool stamp = false);
    void useTextSelection(int page, const QVector<QRectF> &lines, const QString &text);
    void authorAnnotation(AnnotationType type, int page, const QVector<QRectF> &rectangles,
                          const QString &text, const QVector<QPointF> &inkPath = {});
    void clearAnnotationSelection();
    void refreshAnnotationsTab(const QString &path);
    void showAnnotationStatus(const QString &message);

    void convertOfficeDocumentToPdf();
    void updateToolbarActions();
    void openRotationTools();

    bool applyViewRotation(int deltaDegrees);
    void reloadPdfView(int page, int searchIndex);
    void updateRotationControls();
    void removeRotationTempFile();
    [[nodiscard]] QString viewPath() const;

#ifdef AVERUNIE_HAVE_QT_PDF
    void createAnnotationLayer();
    /// Destroys and recreates the PDF document so the viewer releases the
    /// temporary file it holds open. Only call after releasePdfViews().
    void recreatePdfDocument();
#endif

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
    QToolButton *m_rotateLeftButton = nullptr;
    QToolButton *m_rotateRightButton = nullptr;
    QToolButton *m_resetRotationButton = nullptr;
    QLabel *m_rotationStatus = nullptr;
    /// Cumulative clockwise rotation of the view, always applied to the
    /// original document so repeated rotations never compound a lossy copy.
    int m_rotationDegrees = 0;
    /// Every temporary PDF created for the current document, oldest first.
    /// The last entry is the one currently shown. Old copies are removed once
    /// the viewer has let go of them, so a locked file is never overwritten.
    QStringList m_rotationTempPaths;
    QString m_rotationToken;
    int m_rotationSerial = 0;
    QMenu *m_annotateMenu = nullptr;
    QAction *m_selectTextAction = nullptr;
    QAction *m_highlightAction = nullptr;
    QAction *m_underlineAction = nullptr;
    QAction *m_strikeoutAction = nullptr;
    QAction *m_textNoteAction = nullptr;
    QAction *m_freeTextAction = nullptr;
    QAction *m_squareAction = nullptr;
    QAction *m_circleAction = nullptr;
    QAction *m_inkAction = nullptr;
    QAction *m_stampAction = nullptr;
    QAction *m_clearAnnotationSelectionAction = nullptr;
    QLabel *m_annotationStatus = nullptr;
    AnnotationType m_annotationToolType = AnnotationType::Highlight;
    bool m_annotationStampTool = false;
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
    ///
    /// Retention policy: icons stay attached only within
    /// kThumbnailRetentionMargin rows of the visible range, and the LRU cache
    /// keeps at most kThumbnailCacheBudgetBytes of decoded thumbnails. Queued
    /// renders outside that window are dropped on every range update, and the
    /// generation below invalidates anything queued for a previous document.
    std::unique_ptr<PageCache> m_thumbnailCache;
    QLabel *m_thumbnailCacheStatus = nullptr;
    QTimer *m_thumbnailTimer = nullptr;
    QList<int> m_thumbnailQueue;
    QSet<int> m_queuedThumbnails;
    QSet<int> m_loadedThumbnails;
    /// Bumped whenever the thumbnail pipeline is reset. A render that started
    /// for an older document is discarded instead of updating the new list.
    int m_thumbnailGeneration = 0;
    QString m_thumbnailDocumentPath;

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
