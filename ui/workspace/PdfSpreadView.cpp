// Compiled through DocumentWorkspace.cpp: the shared CMake source list is
// maintained outside this change. Add this file to the UI target when that
// list is next edited.
#include "PdfSpreadView.h"

#include <QBoxLayout>
#include <QEvent>
#include <QKeyEvent>
#include <QPdfDocument>
#include <QPdfPageNavigator>
#include <QPdfSearchModel>
#include <QResizeEvent>

namespace averunie {
namespace {

// Below this width two pages side by side are unreadable, so stack them.
constexpr int kStackedWidthThreshold = 520;
constexpr qreal kMaxZoom = 6.0;
constexpr qreal kMinZoom = 0.1;

} // namespace

PdfSpreadView::PdfSpreadView(QWidget *parent)
    : QWidget(parent)
{
    setAccessibleName(QStringLiteral("Two-page PDF view"));

    m_layout = new QBoxLayout(QBoxLayout::LeftToRight, this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);

    m_leftView = new QPdfView(this);
    m_leftView->setAccessibleName(QStringLiteral("Left page"));
    m_rightView = new QPdfView(this);
    m_rightView->setAccessibleName(QStringLiteral("Right page"));

    for (QPdfView *view : {m_leftView, m_rightView}) {
        view->setPageMode(QPdfView::PageMode::SinglePage);
        view->setZoomMode(QPdfView::ZoomMode::FitToWidth);
        view->installEventFilter(this);
        view->viewport()->installEventFilter(this);
    }

    m_layout->addWidget(m_leftView, 1);
    m_layout->addWidget(m_rightView, 1);

    connect(m_leftView->pageNavigator(), &QPdfPageNavigator::currentPageChanged, this,
            [this](int page) { handleViewPageChanged(0, page); });
    connect(m_rightView->pageNavigator(), &QPdfPageNavigator::currentPageChanged, this,
            [this](int page) { handleViewPageChanged(1, page); });

    // Mirror zoom changes made through the view itself (for example Ctrl+wheel).
    connect(m_leftView, &QPdfView::zoomFactorChanged, this, [this](qreal factor) {
        if (m_updating || m_leftView->zoomMode() != QPdfView::ZoomMode::Custom
            || qFuzzyCompare(m_rightView->zoomFactor(), factor)) {
            return;
        }
        m_updating = true;
        m_rightView->setZoomMode(QPdfView::ZoomMode::Custom);
        m_rightView->setZoomFactor(factor);
        m_updating = false;
    });
    connect(m_rightView, &QPdfView::zoomFactorChanged, this, [this](qreal factor) {
        if (m_updating || m_rightView->zoomMode() != QPdfView::ZoomMode::Custom
            || qFuzzyCompare(m_leftView->zoomFactor(), factor)) {
            return;
        }
        m_updating = true;
        m_leftView->setZoomMode(QPdfView::ZoomMode::Custom);
        m_leftView->setZoomFactor(factor);
        m_updating = false;
    });
    connect(m_leftView, &QPdfView::zoomModeChanged, this, [this](QPdfView::ZoomMode mode) {
        if (m_updating) {
            return;
        }
        m_updating = true;
        m_rightView->setZoomMode(mode);
        m_updating = false;
    });
    connect(m_rightView, &QPdfView::zoomModeChanged, this, [this](QPdfView::ZoomMode mode) {
        if (m_updating) {
            return;
        }
        m_updating = true;
        m_leftView->setZoomMode(mode);
        m_updating = false;
    });

    connect(m_leftView, &QPdfView::currentSearchResultIndexChanged, this, [this](int index) {
        if (m_updating) {
            return;
        }
        m_updating = true;
        m_rightView->setCurrentSearchResultIndex(index);
        m_updating = false;
    });
    connect(m_rightView, &QPdfView::currentSearchResultIndexChanged, this, [this](int index) {
        if (m_updating) {
            return;
        }
        m_updating = true;
        m_leftView->setCurrentSearchResultIndex(index);
        m_updating = false;
    });
}

PdfSpreadView::~PdfSpreadView() = default;

void PdfSpreadView::setDocument(QPdfDocument *document)
{
    if (m_document == document) {
        return;
    }
    m_document = document;
    m_updating = true;
    m_leftView->setDocument(document);
    m_rightView->setDocument(document);
    m_updating = false;
    m_currentPage = 0;
    if (document != nullptr && document->pageCount() > 0) {
        applySpread();
    } else {
        m_rightView->setVisible(true);
    }
}

void PdfSpreadView::setSearchModel(QPdfSearchModel *searchModel)
{
    m_searchModel = searchModel;
    m_leftView->setSearchModel(searchModel);
    m_rightView->setSearchModel(searchModel);
}

int PdfSpreadView::pageCount() const
{
    return m_document != nullptr ? m_document->pageCount() : 0;
}

int PdfSpreadView::currentSearchResultIndex() const
{
    return m_leftView->currentSearchResultIndex();
}

void PdfSpreadView::setCurrentSearchResultIndex(int index)
{
    m_updating = true;
    m_leftView->setCurrentSearchResultIndex(index);
    m_rightView->setCurrentSearchResultIndex(index);
    m_updating = false;
    // Setting the result index can move either view to the result's page;
    // restore the spread pairing afterwards.
    applySpread();
}

void PdfSpreadView::focusPage()
{
    m_leftView->setFocus();
}

void PdfSpreadView::goToPage(int pageIndex)
{
    if (pageCount() <= 0) {
        return;
    }
    m_currentPage = qBound(0, pageIndex, pageCount() - 1);
    applySpread();
}

void PdfSpreadView::nextPage()
{
    if (m_currentPage + 2 >= pageCount()) {
        return;
    }
    m_currentPage += 2;
    applySpread();
}

void PdfSpreadView::previousPage()
{
    if (m_currentPage <= 0) {
        return;
    }
    m_currentPage -= 2;
    applySpread();
}

void PdfSpreadView::zoomIn()
{
    const qreal factor = qMin(kMaxZoom, m_leftView->zoomFactor() * 1.2);
    m_updating = true;
    for (QPdfView *view : {m_leftView, m_rightView}) {
        view->setZoomMode(QPdfView::ZoomMode::Custom);
        view->setZoomFactor(factor);
    }
    m_updating = false;
}

void PdfSpreadView::zoomOut()
{
    const qreal factor = qMax(kMinZoom, m_leftView->zoomFactor() / 1.2);
    m_updating = true;
    for (QPdfView *view : {m_leftView, m_rightView}) {
        view->setZoomMode(QPdfView::ZoomMode::Custom);
        view->setZoomFactor(factor);
    }
    m_updating = false;
}

void PdfSpreadView::fitWidth()
{
    m_updating = true;
    m_leftView->setZoomMode(QPdfView::ZoomMode::FitToWidth);
    m_rightView->setZoomMode(QPdfView::ZoomMode::FitToWidth);
    m_updating = false;
}

void PdfSpreadView::fitPage()
{
    m_updating = true;
    m_leftView->setZoomMode(QPdfView::ZoomMode::FitInView);
    m_rightView->setZoomMode(QPdfView::ZoomMode::FitInView);
    m_updating = false;
}

void PdfSpreadView::applySpread()
{
    const int count = pageCount();
    if (count <= 0) {
        return;
    }
    m_currentPage = qBound(0, m_currentPage, count - 1);
    m_currentPage = (m_currentPage / 2) * 2;
    Q_ASSERT(m_currentPage >= 0 && m_currentPage < count);
    Q_ASSERT(m_currentPage % 2 == 0);

    m_updating = true;
    m_leftView->pageNavigator()->jump(m_currentPage, QPointF(), 0);
    if (m_currentPage + 1 < count) {
        m_rightView->setVisible(true);
        m_rightView->pageNavigator()->jump(m_currentPage + 1, QPointF(), 0);
    } else {
        m_rightView->setVisible(false);
    }
    m_updating = false;

    if (onCurrentPageChanged) {
        onCurrentPageChanged(m_currentPage);
    }
}

void PdfSpreadView::handleViewPageChanged(int viewIndex, int page)
{
    if (m_updating || pageCount() <= 0) {
        return;
    }
    if (page == m_currentPage + viewIndex) {
        return;
    }
    goToPage(page);
}

bool PdfSpreadView::eventFilter(QObject *watched, QEvent *event)
{
    Q_UNUSED(watched)
    if (event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        switch (keyEvent->key()) {
        case Qt::Key_PageDown:
            nextPage();
            return true;
        case Qt::Key_PageUp:
            previousPage();
            return true;
        case Qt::Key_Home:
            if (keyEvent->modifiers() & Qt::ControlModifier) {
                goToPage(0);
                return true;
            }
            break;
        case Qt::Key_End:
            if (keyEvent->modifiers() & Qt::ControlModifier) {
                goToPage(pageCount() - 1);
                return true;
            }
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void PdfSpreadView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_layout == nullptr) {
        return;
    }
    const QBoxLayout::Direction wanted = width() < kStackedWidthThreshold
        ? QBoxLayout::TopToBottom
        : QBoxLayout::LeftToRight;
    if (m_layout->direction() != wanted) {
        m_layout->setDirection(wanted);
    }
}

} // namespace averunie
