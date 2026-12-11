// Compiled through DocumentWorkspace.cpp: the shared CMake source list is
// maintained outside this change. Add this file to the UI target when that
// list is next edited.
#include "PdfSpreadView.h"

#include <QBoxLayout>
#include <QEvent>
#include <QGuiApplication>
#include <QHash>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfPageNavigator>
#include <QPdfSearchModel>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollBar>
#include <QWheelEvent>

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

PdfDragSelectionLayer::PdfDragSelectionLayer(QPdfView *view, QPdfDocument *document,
                                             QWidget *parent)
    : QWidget(parent != nullptr ? parent : (view != nullptr ? view->viewport() : nullptr)),
      m_view(view), m_document(document)
{
    setAccessibleName(QStringLiteral("PDF annotation selection area"));
    setAccessibleDescription(QStringLiteral(
        "Drag to select text, draw a shape, or draw a freehand stroke for an annotation."));
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);
    hide();
    if (m_view != nullptr) {
        if (parentWidget() == nullptr) {
            setParent(m_view->viewport());
        }
        m_view->viewport()->installEventFilter(this);
        updateGeometryToViewport();
    }
}

void PdfDragSelectionLayer::setMode(Mode mode)
{
    m_mode = mode;
    m_dragging = false;
    m_dragPage = -1;
    m_dragPath.clear();
    switch (mode) {
    case Mode::Off:
        hide();
        setCursor(Qt::ArrowCursor);
        break;
    case Mode::SelectText:
        updateGeometryToViewport();
        show();
        raise();
        setCursor(Qt::IBeamCursor);
        break;
    case Mode::Rectangle:
    case Mode::Ink:
        updateGeometryToViewport();
        show();
        raise();
        setCursor(Qt::CrossCursor);
        break;
    }
    update();
}

void PdfDragSelectionLayer::clearSelection()
{
    m_selection.reset();
    m_selectionPage = -1;
    update();
}

bool PdfDragSelectionLayer::hasSelection() const
{
    return m_selection.has_value() && m_selection->isValid();
}

void PdfDragSelectionLayer::updateGeometryToViewport()
{
    if (m_view == nullptr) {
        return;
    }
    setGeometry(m_view->viewport()->rect());
}

bool PdfDragSelectionLayer::eventFilter(QObject *watched, QEvent *event)
{
    if (m_view != nullptr && watched == m_view->viewport()
        && event->type() == QEvent::Resize) {
        updateGeometryToViewport();
    }
    return QWidget::eventFilter(watched, event);
}

QVector<PdfDragSelectionLayer::PageGeometry> PdfDragSelectionLayer::pageGeometries() const
{
    // Mirrors QPdfView's private layout math (margins, page spacing, zoom) so
    // viewport pixels map back to page points. shortcut: page /Rotate is not
    // compensated for, the same limitation the annotation writer documents.
    QVector<PageGeometry> result;
    if (m_view == nullptr || m_document == nullptr
        || m_document->status() != QPdfDocument::Status::Ready) {
        return result;
    }
    const int pageCount = m_document->pageCount();
    if (pageCount <= 0) {
        return result;
    }

    const QSize viewport = m_view->viewport()->size();
    const QMargins margins = m_view->documentMargins();
    const int spacing = m_view->pageSpacing();
    const QScreen *screen = QGuiApplication::primaryScreen();
    const qreal dpi = screen != nullptr ? screen->logicalDotsPerInch() / 72.0 : 1.0;
    const bool single = m_view->pageMode() == QPdfView::PageMode::SinglePage;
    const int start = single
        ? qBound(0, m_view->pageNavigator()->currentPage(), pageCount - 1)
        : 0;
    const int end = single ? start + 1 : pageCount;

    QHash<int, QSize> sizes;
    int totalWidth = 0;
    for (int page = start; page < end; ++page) {
        const QSizeF points = m_document->pagePointSize(page);
        if (points.isEmpty()) {
            continue;
        }
        QSize size;
        switch (m_view->zoomMode()) {
        case QPdfView::ZoomMode::Custom:
            size = QSizeF(points * dpi * m_view->zoomFactor()).toSize();
            break;
        case QPdfView::ZoomMode::FitToWidth: {
            QSize base = QSizeF(points * dpi).toSize();
            const qreal factor = qreal(viewport.width() - margins.left() - margins.right())
                / qreal(qMax(1, base.width()));
            base *= factor;
            size = base;
            break;
        }
        case QPdfView::ZoomMode::FitInView: {
            const QSize available(viewport.width() - margins.left() - margins.right(),
                                  viewport.height() - margins.top() - margins.bottom() - spacing);
            size = QSizeF(points * dpi).toSize().scaled(available, Qt::KeepAspectRatio);
            break;
        }
        }
        if (size.isEmpty()) {
            continue;
        }
        sizes.insert(page, size);
        totalWidth = qMax(totalWidth, size.width());
    }
    totalWidth += margins.left() + margins.right();

    int y = margins.top();
    for (int page = start; page < end; ++page) {
        if (!sizes.contains(page)) {
            continue;
        }
        const QSize size = sizes.value(page);
        const int x = (qMax(totalWidth, viewport.width()) - size.width()) / 2;
        PageGeometry geometry;
        geometry.page = page;
        geometry.rect = QRectF(QPointF(x, y), QSizeF(size));
        geometry.pointSize = m_document->pagePointSize(page);
        geometry.scale = geometry.pointSize.width() > 0.0
            ? size.width() / geometry.pointSize.width()
            : 1.0;
        result.append(geometry);
        y += size.height() + spacing;
    }
    return result;
}

bool PdfDragSelectionLayer::hitTest(const QPointF &viewportPoint, PageGeometry &geometry,
                                    QPointF &pagePoint) const
{
    if (m_view == nullptr) {
        return false;
    }
    const QPointF content = viewportPoint
        + QPointF(m_view->horizontalScrollBar()->value(),
                  m_view->verticalScrollBar()->value());
    for (const PageGeometry &candidate : pageGeometries()) {
        if (!candidate.rect.contains(content)) {
            continue;
        }
        const QPointF local = content - candidate.rect.topLeft();
        geometry = candidate;
        pagePoint = QPointF(qBound(0.0, local.x() / candidate.scale, candidate.pointSize.width()),
                            qBound(0.0, local.y() / candidate.scale, candidate.pointSize.height()));
        return true;
    }
    return false;
}

QPointF PdfDragSelectionLayer::clampToPage(int page, const QPointF &viewportPoint) const
{
    if (m_view == nullptr) {
        return {};
    }
    const QPointF content = viewportPoint
        + QPointF(m_view->horizontalScrollBar()->value(),
                  m_view->verticalScrollBar()->value());
    for (const PageGeometry &candidate : pageGeometries()) {
        if (candidate.page != page) {
            continue;
        }
        const QPointF local = content - candidate.rect.topLeft();
        return QPointF(qBound(0.0, local.x() / candidate.scale, candidate.pointSize.width()),
                       qBound(0.0, local.y() / candidate.scale, candidate.pointSize.height()));
    }
    return {};
}

void PdfDragSelectionLayer::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || m_mode == Mode::Off) {
        QWidget::mousePressEvent(event);
        return;
    }
    PageGeometry geometry;
    QPointF point;
    if (!hitTest(event->position(), geometry, point)) {
        event->ignore();
        return;
    }
    m_dragging = true;
    m_dragPage = geometry.page;
    m_dragStart = point;
    m_dragCurrent = point;
    if (m_mode == Mode::SelectText) {
        clearSelection();
    }
    if (m_mode == Mode::Ink) {
        m_dragPath = {point};
    }
    event->accept();
    update();
}

void PdfDragSelectionLayer::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragging) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    m_dragCurrent = clampToPage(m_dragPage, event->position());
    if (m_mode == Mode::Ink) {
        constexpr qreal kMinimumPointDistance = 0.75;
        constexpr int kMaximumPoints = 4000;
        if (m_dragPath.size() < kMaximumPoints
            && QLineF(m_dragPath.last(), m_dragCurrent).length() >= kMinimumPointDistance) {
            m_dragPath.append(m_dragCurrent);
        }
    }
    event->accept();
    update();
}

void PdfDragSelectionLayer::mouseReleaseEvent(QMouseEvent *event)
{
    if (!m_dragging || event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    m_dragging = false;
    m_dragCurrent = clampToPage(m_dragPage, event->position());
    event->accept();

    if (m_document == nullptr || m_dragPage < 0) {
        m_dragPage = -1;
        update();
        return;
    }

    switch (m_mode) {
    case Mode::SelectText: {
        const QPdfSelection found = m_document->getSelection(
            m_dragPage, m_dragStart, m_dragCurrent);
        if (found.isValid()) {
            m_selection = found;
            m_selectionPage = m_dragPage;
        } else {
            m_selection.reset();
            m_selectionPage = -1;
        }
        if (onTextSelected) {
            onTextSelected(m_dragPage, found);
        }
        break;
    }
    case Mode::Rectangle: {
        const QSizeF pageSize = m_document->pagePointSize(m_dragPage);
        // A click or a one-pixel jitter should not create an annotation.
        if (pageSize.width() > 0.0 && pageSize.height() > 0.0
            && (qAbs(m_dragStart.x() - m_dragCurrent.x()) > 2.0
                || qAbs(m_dragStart.y() - m_dragCurrent.y()) > 2.0)) {
            const QPointF first(m_dragStart.x() / pageSize.width(),
                                m_dragStart.y() / pageSize.height());
            const QPointF second(m_dragCurrent.x() / pageSize.width(),
                                 m_dragCurrent.y() / pageSize.height());
            const QRectF normalized = QRectF(first, second).normalized()
                .intersected(QRectF(0.0, 0.0, 1.0, 1.0));
            if (normalized.width() > 0.0 && normalized.height() > 0.0
                && onRectangleSelected) {
                onRectangleSelected(m_dragPage, normalized);
            }
        }
        break;
    }
    case Mode::Ink: {
        if (!m_dragPath.isEmpty()
            && QLineF(m_dragPath.last(), m_dragCurrent).length() > 0.0) {
            m_dragPath.append(m_dragCurrent);
        }
        const QSizeF pageSize = m_document->pagePointSize(m_dragPage);
        if (m_dragPath.size() >= 2 && pageSize.width() > 0.0 && pageSize.height() > 0.0
            && onPathSelected) {
            QVector<QPointF> normalized;
            normalized.reserve(m_dragPath.size());
            for (const QPointF &point : m_dragPath) {
                normalized.append(QPointF(qBound(0.0, point.x() / pageSize.width(), 1.0),
                                          qBound(0.0, point.y() / pageSize.height(), 1.0)));
            }
            onPathSelected(m_dragPage, normalized);
        }
        m_dragPath.clear();
        break;
    }
    case Mode::Off:
        break;
    }
    m_dragPage = -1;
    update();
}

void PdfDragSelectionLayer::wheelEvent(QWheelEvent *event)
{
    // Let the PDF view scroll underneath the layer.
    event->ignore();
}

void PdfDragSelectionLayer::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QPointF scroll(m_view != nullptr ? m_view->horizontalScrollBar()->value() : 0,
                         m_view != nullptr ? m_view->verticalScrollBar()->value() : 0);

    if (hasSelection()) {
        for (const PageGeometry &geometry : pageGeometries()) {
            if (geometry.page != m_selectionPage) {
                continue;
            }
            QColor fill = palette().highlight().color();
            fill.setAlpha(70);
            painter.setPen(Qt::NoPen);
            painter.setBrush(fill);
            for (const QPolygonF &bound : m_selection->bounds()) {
                QPolygonF mapped;
                mapped.reserve(bound.size());
                for (const QPointF &point : bound) {
                    mapped.append(geometry.rect.topLeft() - scroll
                                  + point * geometry.scale);
                }
                painter.drawPolygon(mapped);
            }
        }
    }

    if (m_dragging) {
        if (m_mode == Mode::Ink) {
            for (const PageGeometry &geometry : pageGeometries()) {
                if (geometry.page != m_dragPage) {
                    continue;
                }
                QPolygonF mapped;
                mapped.reserve(m_dragPath.size() + 1);
                for (const QPointF &point : m_dragPath) {
                    mapped.append(geometry.rect.topLeft() - scroll + point * geometry.scale);
                }
                mapped.append(geometry.rect.topLeft() - scroll + m_dragCurrent * geometry.scale);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(palette().highlight().color(), 2, Qt::SolidLine,
                                   Qt::RoundCap, Qt::RoundJoin));
                painter.drawPolyline(mapped);
                break;
            }
            return;
        }
        const QPointF start = m_dragStart;
        const QPointF end = m_dragCurrent;
        QRectF pageRect(QPointF(qMin(start.x(), end.x()), qMin(start.y(), end.y())),
                        QPointF(qMax(start.x(), end.x()), qMax(start.y(), end.y())));
        for (const PageGeometry &geometry : pageGeometries()) {
            if (geometry.page != m_dragPage) {
                continue;
            }
            const QRectF viewportRect(
                geometry.rect.topLeft() - scroll + pageRect.topLeft() * geometry.scale,
                pageRect.size() * geometry.scale);
            QColor band = palette().highlight().color();
            band.setAlpha(40);
            painter.setBrush(band);
            painter.setPen(QPen(palette().highlight().color(), 1, Qt::DashLine));
            painter.drawRect(viewportRect);
            break;
        }
    }
}

} // namespace averunie
