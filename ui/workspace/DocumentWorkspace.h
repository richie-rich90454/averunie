#pragma once

#include <QWidget>

#include "core/domain/DocumentModel.h"

class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QSpinBox;
class QStackedWidget;
class QTabWidget;
class QTextBrowser;
class QToolButton;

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
class PdfSpreadView;
class SignaturesPanel;

/// The document canvas: a PDF viewer with thumbnails, search, zoom, and an
/// inspector, plus a structural preview for non-PDF documents.
class DocumentWorkspace : public QWidget
{
    Q_OBJECT

public:
    explicit DocumentWorkspace(BookmarkService *bookmarkService = nullptr,
                               QWidget *parent = nullptr);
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

private:
    void buildUi();
    void buildToolbar(QWidget *container, QHBoxLayout *layout);
    void handlePageChange(int page);
    void applyLayoutMode();
    void releasePdfViews();
    int pdfSearchIndex() const;
    void setPdfSearchIndex(int index);
    void displayPdf(const Document &document);
    void displayGeneric(const Document &document);
    void refreshDetails(const Document &document);
    void scheduleThumbnails();
    void renderNextThumbnail();

    Document m_document;
    bool m_hasDocument = false;

    QStackedWidget *m_viewerStack = nullptr;
    QListWidget *m_thumbnailList = nullptr;
    QTabWidget *m_inspector = nullptr;
    QLabel *m_documentTitle = nullptr;
    QLabel *m_documentSubtitle = nullptr;
    QSpinBox *m_pageSpin = nullptr;
    QLabel *m_pageCountLabel = nullptr;
    QComboBox *m_layoutSelector = nullptr;
    QLineEdit *m_searchField = nullptr;
    QLabel *m_searchStatus = nullptr;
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
    QLabel *m_imageView = nullptr;
    QWidget *m_emptyView = nullptr;

    int m_pendingThumbnail = 0;
    int m_thumbnailPageCount = 0;

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument *m_pdfDocument = nullptr;
    QPdfView *m_pdfView = nullptr;
    PdfSpreadView *m_spreadView = nullptr;
    QPdfSearchModel *m_searchModel = nullptr;
    bool m_spreadActive = false;
#endif
};

} // namespace averunie
