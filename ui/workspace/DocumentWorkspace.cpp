#include "DocumentWorkspace.h"

#ifdef AVERUNIE_HAVE_QT_PDF
#include "PdfSpreadView.h"
#endif
#include "pdf/navigation/DocumentOutline.h"
#include "ui/components/AnnotationsPanel.h"
#include "ui/components/AttachmentsPanel.h"
#include "ui/components/BookmarkPanel.h"
#include "ui/components/FormsPanel.h"
#include "ui/components/OutlinePanel.h"
#include "ui/components/SignaturesPanel.h"

#include <QComboBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#ifdef AVERUNIE_HAVE_PRINTSUPPORT
#include <QPrintDialog>
#include <QPrinter>
#endif

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfPageNavigator>
#include <QPdfSearchModel>
#include <QPdfView>
#endif

namespace averunie {
namespace {

QToolButton *makeToolButton(const QString &text, const QString &toolTip, QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setText(text);
    button->setToolTip(toolTip);
    button->setAutoRaise(true);
    return button;
}

QLabel *makeSubtleLabel(QWidget *parent)
{
    auto *label = new QLabel(parent);
    label->setObjectName(QStringLiteral("subtle"));
    return label;
}

} // namespace

DocumentWorkspace::DocumentWorkspace(BookmarkService *bookmarkService, QWidget *parent)
    : QWidget(parent), m_bookmarkService(bookmarkService)
{
    buildUi();
}

DocumentWorkspace::~DocumentWorkspace()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    releasePdfViews();
    delete m_pdfDocument;
#endif
}

void DocumentWorkspace::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *header = new QWidget(this);
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(14, 8, 14, 8);
    headerLayout->setSpacing(10);
    auto *titleColumn = new QVBoxLayout();
    titleColumn->setSpacing(1);
    m_documentTitle = new QLabel(header);
    m_documentTitle->setObjectName(QStringLiteral("sectionTitle"));
    m_documentSubtitle = makeSubtleLabel(header);
    titleColumn->addWidget(m_documentTitle);
    titleColumn->addWidget(m_documentSubtitle);
    headerLayout->addLayout(titleColumn);
    headerLayout->addStretch(1);

    auto *toolbarWidget = new QWidget(this);
    auto *toolbarLayout = new QHBoxLayout(toolbarWidget);
    toolbarLayout->setContentsMargins(14, 4, 14, 6);
    toolbarLayout->setSpacing(4);
    buildToolbar(toolbarWidget, toolbarLayout);

    layout->addWidget(header);
    layout->addWidget(toolbarWidget);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);

    m_thumbnailList = new QListWidget(splitter);
    m_thumbnailList->setObjectName(QStringLiteral("thumbnailList"));
    m_thumbnailList->setAccessibleName(QStringLiteral("Page thumbnails"));
    m_thumbnailList->setFixedWidth(168);
    m_thumbnailList->setIconSize(QSize(136, 180));
    m_thumbnailList->setUniformItemSizes(false);
    m_thumbnailList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    connect(m_thumbnailList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0) {
            goToPage(row);
        }
    });

    m_viewerStack = new QStackedWidget(splitter);

    m_emptyView = new QWidget(m_viewerStack);
    auto *emptyLayout = new QVBoxLayout(m_emptyView);
    emptyLayout->addStretch(1);
    auto *emptyTitle = new QLabel(QStringLiteral("No document open"), m_emptyView);
    emptyTitle->setAlignment(Qt::AlignCenter);
    emptyTitle->setObjectName(QStringLiteral("pageTitle"));
    auto *emptyHint = makeSubtleLabel(m_emptyView);
    emptyHint->setText(QStringLiteral("Open a document to start reading, inspecting, or processing it."));
    emptyHint->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyTitle);
    emptyLayout->addWidget(emptyHint);
    emptyLayout->addStretch(1);
    m_viewerStack->addWidget(m_emptyView);

    m_textView = new QTextBrowser(m_viewerStack);
    m_textView->setOpenExternalLinks(false);
    m_textView->setFrameShape(QFrame::NoFrame);
    m_viewerStack->addWidget(m_textView);

    m_imageView = new QLabel(m_viewerStack);
    m_imageView->setAlignment(Qt::AlignCenter);
    m_imageView->setBackgroundRole(QPalette::Base);
    m_imageView->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_viewerStack->addWidget(m_imageView);

#ifdef AVERUNIE_HAVE_QT_PDF
    m_pdfDocument = new QPdfDocument(this);
    m_pdfView = new QPdfView(m_viewerStack);
    m_pdfView->setPageMode(QPdfView::PageMode::MultiPage);
    m_pdfView->setZoomMode(QPdfView::ZoomMode::FitToWidth);
    m_searchModel = new QPdfSearchModel(this);
    m_searchModel->setDocument(m_pdfDocument);
    m_pdfView->setSearchModel(m_searchModel);
    connect(m_pdfView->pageNavigator(), &QPdfPageNavigator::currentPageChanged, this,
            &DocumentWorkspace::handlePageChange);
    m_viewerStack->addWidget(m_pdfView);

    m_spreadView = new PdfSpreadView(m_viewerStack);
    m_spreadView->setSearchModel(m_searchModel);
    m_spreadView->onCurrentPageChanged = [this](int page) { handlePageChange(page); };
    m_viewerStack->addWidget(m_spreadView);
#endif

    m_inspector = new QTabWidget(splitter);
    m_inspector->setMinimumWidth(250);

    m_detailsView = new QTextBrowser(m_inspector);
    m_detailsView->setFrameShape(QFrame::NoFrame);
    m_textInspector = new QTextBrowser(m_inspector);
    m_textInspector->setFrameShape(QFrame::NoFrame);
    m_outlinePanel = new OutlinePanel(m_inspector);
    m_formsPanel = new FormsPanel(m_inspector);
    m_signaturesPanel = new SignaturesPanel(m_inspector);
    m_annotationsPanel = new AnnotationsPanel(m_inspector);
    m_attachmentsPanel = new AttachmentsPanel(m_inspector);
    m_inspector->addTab(m_detailsView, QStringLiteral("Details"));
    m_inspector->addTab(m_textInspector, QStringLiteral("Text"));
    m_inspector->addTab(m_outlinePanel, QStringLiteral("Outline"));
    m_inspector->addTab(m_formsPanel, QStringLiteral("Forms"));
    m_inspector->addTab(m_signaturesPanel, QStringLiteral("Signatures"));
    m_inspector->addTab(m_annotationsPanel, QStringLiteral("Annotations"));
    m_inspector->addTab(m_attachmentsPanel, QStringLiteral("Attachments"));
    connect(m_annotationsPanel, &AnnotationsPanel::pageActivated, this, &DocumentWorkspace::goToPage);
    if (m_bookmarkService != nullptr) {
        m_bookmarkPanel = new BookmarkPanel(m_bookmarkService, m_inspector);
        m_inspector->addTab(m_bookmarkPanel, QStringLiteral("Bookmarks"));
        connect(m_bookmarkPanel, &BookmarkPanel::navigateToPage, this, &DocumentWorkspace::goToPage);
    }
    connect(m_outlinePanel, &OutlinePanel::navigateToPage, this, &DocumentWorkspace::goToPage);

    splitter->addWidget(m_thumbnailList);
    splitter->addWidget(m_viewerStack);
    splitter->addWidget(m_inspector);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes({168, 760, 270});

    layout->addWidget(splitter, 1);

    clear();
}

void DocumentWorkspace::buildToolbar(QWidget *container, QHBoxLayout *layout)
{
    auto *pageLabel = makeSubtleLabel(container);
    pageLabel->setText(QStringLiteral("Page"));
    m_pageSpin = new QSpinBox(container);
    m_pageSpin->setMinimum(1);
    m_pageSpin->setMaximum(1);
    m_pageSpin->setFixedWidth(64);
    m_pageCountLabel = makeSubtleLabel(container);
    m_pageCountLabel->setText(QStringLiteral("of 0"));
    auto *previousButton = makeToolButton(QStringLiteral("\u2190"), QStringLiteral("Previous page"), container);
    auto *nextButton = makeToolButton(QStringLiteral("\u2192"), QStringLiteral("Next page"), container);

    auto *zoomOutButton = makeToolButton(QStringLiteral("\u2212"), QStringLiteral("Zoom out"), container);
    auto *zoomInButton = makeToolButton(QStringLiteral("+"), QStringLiteral("Zoom in"), container);
    auto *fitWidthButton = makeToolButton(QStringLiteral("Fit width"), QStringLiteral("Fit page width"), container);
    auto *fitPageButton = makeToolButton(QStringLiteral("Fit page"), QStringLiteral("Fit whole page"), container);

    m_layoutSelector = new QComboBox(container);
    m_layoutSelector->setAccessibleName(QStringLiteral("Page layout"));
    m_layoutSelector->setToolTip(QStringLiteral("Page layout"));
    m_layoutSelector->addItem(QStringLiteral("Continuous"), QStringLiteral("continuous"));
    m_layoutSelector->addItem(QStringLiteral("Single page"), QStringLiteral("single"));
    m_layoutSelector->addItem(QStringLiteral("Two pages"), QStringLiteral("spread"));

    m_searchField = new QLineEdit(container);
    m_searchField->setPlaceholderText(QStringLiteral("Search in document"));
    m_searchField->setAccessibleName(QStringLiteral("Search in document"));
    m_searchField->setClearButtonEnabled(true);
    m_searchField->setMaximumWidth(260);
    m_searchStatus = makeSubtleLabel(container);
    auto *findPreviousButton = makeToolButton(QStringLiteral("\u2191"), QStringLiteral("Previous match"), container);
    auto *findNextButton = makeToolButton(QStringLiteral("\u2193"), QStringLiteral("Next match"), container);

    layout->addWidget(pageLabel);
    layout->addWidget(m_pageSpin);
    layout->addWidget(m_pageCountLabel);
    layout->addWidget(previousButton);
    layout->addWidget(nextButton);
    layout->addSpacing(10);
    layout->addWidget(zoomOutButton);
    layout->addWidget(zoomInButton);
    layout->addWidget(fitWidthButton);
    layout->addWidget(fitPageButton);
    layout->addSpacing(10);
    layout->addWidget(m_layoutSelector);
    layout->addSpacing(10);
    layout->addWidget(m_searchField);
    layout->addWidget(findPreviousButton);
    layout->addWidget(findNextButton);
    layout->addWidget(m_searchStatus);
    layout->addStretch(1);

    connect(previousButton, &QToolButton::clicked, this, &DocumentWorkspace::previousPage);
    connect(nextButton, &QToolButton::clicked, this, &DocumentWorkspace::nextPage);
    connect(zoomInButton, &QToolButton::clicked, this, &DocumentWorkspace::zoomIn);
    connect(zoomOutButton, &QToolButton::clicked, this, &DocumentWorkspace::zoomOut);
    connect(fitWidthButton, &QToolButton::clicked, this, &DocumentWorkspace::fitWidth);
    connect(fitPageButton, &QToolButton::clicked, this, &DocumentWorkspace::fitPage);
    connect(m_layoutSelector, &QComboBox::currentIndexChanged, this,
            [this](int) { applyLayoutMode(); });
    connect(m_pageSpin, &QSpinBox::valueChanged, this, [this](int value) { goToPage(value - 1); });
    connect(m_searchField, &QLineEdit::returnPressed, this, &DocumentWorkspace::findNext);
    connect(m_searchField, &QLineEdit::textChanged, this, &DocumentWorkspace::setSearchText);
    connect(findNextButton, &QToolButton::clicked, this, &DocumentWorkspace::findNext);
    connect(findPreviousButton, &QToolButton::clicked, this, &DocumentWorkspace::findPrevious);
}

void DocumentWorkspace::display(const Document &document)
{
    m_document = document;
    m_hasDocument = true;

    if (document.format != QStringLiteral("pdf")) {
        releasePdfViews();
    }

    m_documentTitle->setText(document.displayName);
    m_documentSubtitle->setText(
        QStringLiteral("%1  \u00b7  %2 page%3")
            .arg(document.format.toUpper())
            .arg(document.pageCount())
            .arg(document.pageCount() == 1 ? QString() : QStringLiteral("s")));

    m_pageSpin->setMaximum(qMax(1, document.pageCount()));
    m_pageSpin->setValue(1);
    m_pageCountLabel->setText(QStringLiteral("of %1").arg(document.pageCount()));

    refreshDetails(document);

    if (document.format == QStringLiteral("pdf")) {
        displayPdf(document);
    } else {
        displayGeneric(document);
    }

    m_thumbnailList->clear();
    m_pendingThumbnail = 0;
    m_thumbnailPageCount = document.pageCount();
    scheduleThumbnails();
}

void DocumentWorkspace::displayPdf(const Document &document)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    releasePdfViews();

    QPdfDocument::Error error = m_pdfDocument->load(document.sourcePath);
    if (error != QPdfDocument::Error::None) {
        m_viewerStack->setCurrentWidget(m_emptyView);
        m_documentSubtitle->setText(QStringLiteral("The PDF could not be displayed."));
        return;
    }
    m_searchModel->setDocument(m_pdfDocument);
    m_pdfView->setDocument(m_pdfDocument);
    m_pdfView->pageNavigator()->jump(0, QPointF(), 0);
    applyLayoutMode();
    Q_UNUSED(document);
#else
    Q_UNUSED(document);
    m_viewerStack->setCurrentWidget(m_emptyView);
#endif
}

void DocumentWorkspace::displayGeneric(const Document &document)
{
    const QString format = document.format;
    if (format == QStringLiteral("png") || format == QStringLiteral("jpeg")
        || format == QStringLiteral("tiff") || format == QStringLiteral("bmp")) {
        QPixmap pixmap(document.sourcePath);
        if (!pixmap.isNull()) {
            m_imageView->setPixmap(pixmap);
            m_imageView->setScaledContents(false);
            m_viewerStack->setCurrentWidget(m_imageView);
            return;
        }
    }
    m_textView->setPlainText(document.plainText());
    m_viewerStack->setCurrentWidget(m_textView);
}

void DocumentWorkspace::refreshDetails(const Document &document)
{
    const QList<QPair<QString, QString>> rows = {
        {QStringLiteral("File"), QFileInfo(document.sourcePath).fileName()},
        {QStringLiteral("Format"), document.format},
        {QStringLiteral("Pages"), QString::number(document.pageCount())},
        {QStringLiteral("Title"), document.metadata.title},
        {QStringLiteral("Author"), document.metadata.author},
        {QStringLiteral("Subject"), document.metadata.subject},
        {QStringLiteral("Keywords"), document.metadata.keywords},
        {QStringLiteral("Language"), document.metadata.language},
        {QStringLiteral("Creator"), document.metadata.creator},
        {QStringLiteral("Producer"), document.metadata.producer},
        {QStringLiteral("Created"), document.metadata.created.isValid()
            ? document.metadata.created.toString(Qt::TextDate) : QString()},
        {QStringLiteral("Modified"), document.metadata.modified.isValid()
            ? document.metadata.modified.toString(Qt::TextDate) : QString()},
        {QStringLiteral("Location"), document.sourcePath},
    };
    QString html = QStringLiteral("<table cellspacing='0' cellpadding='4'>");
    for (const auto &[label, value] : rows) {
        html += QStringLiteral("<tr><td style='color:#76767C; padding-right:12px;'>%1</td>"
                               "<td>%2</td></tr>")
                    .arg(label.toHtmlEscaped(),
                         (value.isEmpty() ? QStringLiteral("\u2014") : value).toHtmlEscaped());
    }
    html += QStringLiteral("</table>");
    m_detailsView->setHtml(html);
    m_textInspector->setPlainText(document.plainText());

    if (document.format == QStringLiteral("pdf")) {
        const OutlineExtraction extraction = DocumentOutline::extract(document.sourcePath);
        m_outlinePanel->setOutline(extraction.items, extraction.unavailableReason);
    } else {
        m_outlinePanel->setOutline({}, QStringLiteral("An outline is only available for PDF documents."));
    }

    if (m_bookmarkPanel != nullptr) {
        m_bookmarkPanel->setDocument(document.sourcePath);
        m_bookmarkPanel->setCurrentPage(currentPage());
    }

    const bool isPdf = document.format == QStringLiteral("pdf");
    const QList<QWidget *> pdfPanels = {m_formsPanel, m_signaturesPanel,
                                        m_annotationsPanel, m_attachmentsPanel};
    for (QWidget *panel : pdfPanels) {
        const int index = m_inspector->indexOf(panel);
        if (index >= 0) {
            m_inspector->setTabVisible(index, isPdf);
        }
    }
    m_formsPanel->setDocumentPath(isPdf ? document.sourcePath : QString());
    m_signaturesPanel->setDocumentPath(isPdf ? document.sourcePath : QString());
    m_annotationsPanel->setDocumentPath(isPdf ? document.sourcePath : QString());
    m_attachmentsPanel->setDocumentPath(isPdf ? document.sourcePath : QString());
}

void DocumentWorkspace::releasePdfViews()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    m_spreadActive = false;
    if (m_spreadView != nullptr) {
        m_spreadView->setDocument(nullptr);
    }
    if (m_pdfView != nullptr) {
        QSignalBlocker blocker(m_pdfView->pageNavigator());
        m_pdfView->setDocument(nullptr);
    }
    if (m_searchModel != nullptr) {
        m_searchModel->setDocument(nullptr);
    }
    if (m_pdfDocument != nullptr) {
        m_pdfDocument->close();
    }
#endif
}

void DocumentWorkspace::clear()
{
    m_hasDocument = false;
    m_document = {};
    m_documentTitle->setText(QStringLiteral("Document"));
    m_documentSubtitle->setText(QStringLiteral("Open a document to begin"));
    m_pageSpin->setMaximum(1);
    m_pageSpin->setValue(1);
    m_pageCountLabel->setText(QStringLiteral("of 0"));
    m_thumbnailList->clear();
    m_searchField->clear();
    m_searchStatus->clear();
    m_viewerStack->setCurrentWidget(m_emptyView);
    releasePdfViews();
    m_detailsView->clear();
    m_textInspector->clear();
    m_outlinePanel->clear();
    if (m_bookmarkPanel != nullptr) {
        m_bookmarkPanel->setDocument(QString());
    }
    m_formsPanel->setDocumentPath(QString());
    m_signaturesPanel->setDocumentPath(QString());
    m_annotationsPanel->setDocumentPath(QString());
    m_attachmentsPanel->setDocumentPath(QString());
    emit documentCleared();
}

bool DocumentWorkspace::isPdf() const
{
    return m_hasDocument && m_document.format == QStringLiteral("pdf");
}

int DocumentWorkspace::currentPage() const
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf()) {
        if (m_spreadActive && m_spreadView != nullptr) {
            return m_spreadView->currentPage();
        }
        if (m_pdfView != nullptr) {
            return m_pdfView->pageNavigator()->currentPage();
        }
    }
#endif
    return m_pageSpin->value() - 1;
}

int DocumentWorkspace::pageCount() const
{
    return m_hasDocument ? m_document.pageCount() : 0;
}

void DocumentWorkspace::handlePageChange(int page)
{
    if (!m_hasDocument) {
        return;
    }
    if (m_pageSpin != nullptr && m_pageSpin->value() != page + 1) {
        QSignalBlocker blocker(m_pageSpin);
        m_pageSpin->setValue(page + 1);
    }
    if (m_thumbnailList != nullptr && m_thumbnailList->currentRow() != page) {
        QSignalBlocker blocker(m_thumbnailList);
        m_thumbnailList->setCurrentRow(page);
    }
    if (m_bookmarkPanel != nullptr) {
        m_bookmarkPanel->setCurrentPage(page);
    }
    emit pageChanged(page, pageCount());
}

void DocumentWorkspace::applyLayoutMode()
{
    if (m_layoutSelector == nullptr) {
        return;
    }
    const QString mode = m_layoutSelector->currentData().toString();
#ifdef AVERUNIE_HAVE_QT_PDF
    if (!isPdf() || m_pdfView == nullptr || m_spreadView == nullptr) {
        return;
    }
    const int page = currentPage();
    const int searchIndex = pdfSearchIndex();
    if (mode == QStringLiteral("spread")) {
        m_spreadActive = true;
        m_spreadView->setDocument(m_pdfDocument);
        m_spreadView->setSearchModel(m_searchModel);
        m_spreadView->goToPage(page);
        m_spreadView->setCurrentSearchResultIndex(searchIndex);
        m_viewerStack->setCurrentWidget(m_spreadView);
        m_spreadView->focusPage();
    } else {
        const int target = m_spreadActive ? m_spreadView->currentPage() : page;
        m_spreadActive = false;
        m_spreadView->setDocument(nullptr);
        m_pdfView->setPageMode(mode == QStringLiteral("single")
            ? QPdfView::PageMode::SinglePage
            : QPdfView::PageMode::MultiPage);
        m_viewerStack->setCurrentWidget(m_pdfView);
        m_pdfView->setCurrentSearchResultIndex(searchIndex);
        m_pdfView->pageNavigator()->jump(target, QPointF(), 0);
        m_pdfView->setFocus();
    }
#else
    Q_UNUSED(mode)
#endif
}

int DocumentWorkspace::pdfSearchIndex() const
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_spreadActive && m_spreadView != nullptr) {
        return m_spreadView->currentSearchResultIndex();
    }
    if (m_pdfView != nullptr) {
        return m_pdfView->currentSearchResultIndex();
    }
#endif
    return 0;
}

void DocumentWorkspace::setPdfSearchIndex(int index)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->setCurrentSearchResultIndex(index);
    } else if (m_pdfView != nullptr) {
        m_pdfView->setCurrentSearchResultIndex(index);
    }
#else
    Q_UNUSED(index)
#endif
}

void DocumentWorkspace::goToPage(int pageIndex)
{
    if (!m_hasDocument) {
        return;
    }
    const int clamped = qBound(0, pageIndex, qMax(0, pageCount() - 1));
    m_pageSpin->setValue(clamped + 1);
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf()) {
        if (m_spreadActive && m_spreadView != nullptr) {
            m_spreadView->goToPage(clamped);
        } else if (m_pdfView != nullptr) {
            m_pdfView->pageNavigator()->jump(clamped, QPointF(), 0);
        }
    }
#endif
    if (!isPdf() && m_textView != nullptr) {
        m_textView->verticalScrollBar()->setValue(
            m_textView->verticalScrollBar()->maximum() * clamped / qMax(1, pageCount()));
    }
}

void DocumentWorkspace::nextPage()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->nextPage();
        return;
    }
#endif
    goToPage(currentPage() + 1);
}

void DocumentWorkspace::previousPage()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->previousPage();
        return;
    }
#endif
    goToPage(currentPage() - 1);
}

void DocumentWorkspace::zoomIn()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->zoomIn();
        return;
    }
    if (isPdf() && m_pdfView != nullptr) {
        m_pdfView->setZoomMode(QPdfView::ZoomMode::Custom);
        m_pdfView->setZoomFactor(qMin(6.0, m_pdfView->zoomFactor() * 1.2));
    }
#endif
}

void DocumentWorkspace::zoomOut()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->zoomOut();
        return;
    }
    if (isPdf() && m_pdfView != nullptr) {
        m_pdfView->setZoomMode(QPdfView::ZoomMode::Custom);
        m_pdfView->setZoomFactor(qMax(0.1, m_pdfView->zoomFactor() / 1.2));
    }
#endif
}

void DocumentWorkspace::fitWidth()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->fitWidth();
        return;
    }
    if (isPdf() && m_pdfView != nullptr) {
        m_pdfView->setZoomMode(QPdfView::ZoomMode::FitToWidth);
    }
#endif
}

void DocumentWorkspace::fitPage()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->fitPage();
        return;
    }
    if (isPdf() && m_pdfView != nullptr) {
        m_pdfView->setZoomMode(QPdfView::ZoomMode::FitInView);
    }
#endif
}

void DocumentWorkspace::setSearchText(const QString &text)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_searchModel != nullptr) {
        m_searchModel->setSearchString(text);
        const int matches = m_searchModel->count();
        m_searchStatus->setText(text.isEmpty()
            ? QString()
            : QStringLiteral("%1 match%2").arg(matches).arg(matches == 1 ? QString() : QStringLiteral("es")));
    } else
#endif
    {
        m_searchStatus->clear();
    }
}

void DocumentWorkspace::findNext()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_searchModel != nullptr && m_searchModel->count() > 0) {
        const int next = (pdfSearchIndex() + 1) % m_searchModel->count();
        if (m_spreadActive) {
            goToPage(m_searchModel->resultAtIndex(next).page());
        }
        setPdfSearchIndex(next);
    }
#endif
}

void DocumentWorkspace::findPrevious()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_searchModel != nullptr && m_searchModel->count() > 0) {
        const int count = m_searchModel->count();
        const int previous = (pdfSearchIndex() - 1 + count) % count;
        if (m_spreadActive) {
            goToPage(m_searchModel->resultAtIndex(previous).page());
        }
        setPdfSearchIndex(previous);
    }
#endif
}

void DocumentWorkspace::scheduleThumbnails()
{
    if (m_pendingThumbnail >= m_thumbnailPageCount) {
        return;
    }
    QTimer::singleShot(0, this, &DocumentWorkspace::renderNextThumbnail);
}

void DocumentWorkspace::renderNextThumbnail()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (!isPdf() || m_pdfDocument == nullptr || m_pendingThumbnail >= m_thumbnailPageCount) {
        return;
    }
    const int page = m_pendingThumbnail++;
    const QSizeF pointSize = m_pdfDocument->pagePointSize(page);
    if (!pointSize.isEmpty()) {
        const QSize target(136, qMax(1, int(136.0 * pointSize.height() / pointSize.width())));
        const QImage image = m_pdfDocument->render(page, target);
        auto *item = new QListWidgetItem(QIcon(QPixmap::fromImage(image)),
                                         QStringLiteral("Page %1").arg(page + 1));
        m_thumbnailList->addItem(item);
    }
    scheduleThumbnails();
#else
    m_pendingThumbnail = m_thumbnailPageCount;
#endif
}

void DocumentWorkspace::printDocument()
{
#ifndef AVERUNIE_HAVE_PRINTSUPPORT
    return;
#else
    if (!m_hasDocument) {
        return;
    }
    QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dialog(&printer, this);
    dialog.setWindowTitle(QStringLiteral("Print document"));
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    if (isPdf()) {
#ifdef AVERUNIE_HAVE_QT_PDF
        QPainter painter;
        if (!painter.begin(&printer)) {
            return;
        }
        const int count = m_pdfDocument->pageCount();
        for (int page = 0; page < count; ++page) {
            if (page > 0 && !printer.newPage()) {
                break;
            }
            const QRect printable = printer.pageRect(QPrinter::DevicePixel).toRect();
            const QImage image = m_pdfDocument->render(page, printable.size());
            painter.drawImage(printable.topLeft(), image);
        }
#endif
    } else {
        m_textView->print(&printer);
    }
#endif
}

} // namespace averunie

#ifdef AVERUNIE_HAVE_QT_PDF
// The shared CMake source list is maintained outside this change, so the
// spread view's translation unit is compiled as part of this one.
#endif
