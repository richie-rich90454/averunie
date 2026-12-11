#pragma once

#include <QPdfSelection>
#include <QPdfView>
#include <QVector>
#include <QWidget>

#include <functional>
#include <optional>

class QBoxLayout;
class QEvent;
class QMouseEvent;
class QPdfDocument;
class QPdfSearchModel;
class QResizeEvent;
class QWheelEvent;

namespace averunie {

/// Transparent layer over a QPdfView viewport that turns mouse drags into a
/// text selection, a page-relative rectangle, or a freehand ink path.
///
/// QPdfView exposes no selection API in Qt 6.12, so this layer reconstructs
/// the view's page layout (the same margins, spacing, and zoom math the view
/// uses) to map viewport pixels to page points, then asks QPdfDocument for the
/// text under the drag. It is only shown while an annotation tool is active,
/// so ordinary viewing and scrolling keep working.
class PdfDragSelectionLayer : public QWidget
{
public:
    enum class Mode
    {
        Off,
        SelectText,
        Rectangle,
        Ink
    };

    PdfDragSelectionLayer(QPdfView *view, QPdfDocument *document,
                          QWidget *parent = nullptr);

    void setMode(Mode mode);
    [[nodiscard]] Mode mode() const { return m_mode; }
    void clearSelection();
    [[nodiscard]] bool hasSelection() const;
    [[nodiscard]] std::optional<QPdfSelection> selection() const { return m_selection; }
    [[nodiscard]] int selectionPage() const { return m_selectionPage; }

    /// Called after a drag with the text found under it. The selection is
    /// invalid when the drag covered no text.
    std::function<void(int page, const QPdfSelection &selection)> onTextSelected;
    /// Called after a rectangle drag with the normalized (0..1, top-left)
    /// rectangle.
    std::function<void(int page, const QRectF &normalized)> onRectangleSelected;
    /// Called after a freehand drag with the normalized (0..1, top-left)
    /// points of the stroke, in drawing order.
    std::function<void(int page, const QVector<QPointF> &normalized)> onPathSelected;

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct PageGeometry
    {
        int page = 0;
        QRectF rect;
        QSizeF pointSize;
        qreal scale = 1.0;
    };

    [[nodiscard]] QVector<PageGeometry> pageGeometries() const;
    [[nodiscard]] bool hitTest(const QPointF &viewportPoint, PageGeometry &geometry,
                               QPointF &pagePoint) const;
    [[nodiscard]] QPointF clampToPage(int page, const QPointF &viewportPoint) const;
    void updateGeometryToViewport();

    QPdfView *m_view = nullptr;
    QPdfDocument *m_document = nullptr;
    Mode m_mode = Mode::Off;
    bool m_dragging = false;
    int m_dragPage = -1;
    QPointF m_dragStart;
    QPointF m_dragCurrent;
    QVector<QPointF> m_dragPath;
    std::optional<QPdfSelection> m_selection;
    int m_selectionPage = -1;
};

/// Two synchronized single-page PDF views showing a page spread.
///
/// The left view shows the first page of the spread and the right view the
/// second one. Navigation moves a whole spread at a time, and the last spread
/// of a document with an odd page count shows a single page. Both views share
/// the search model, so search highlighting appears on both pages.
class PdfSpreadView : public QWidget
{
public:
    explicit PdfSpreadView(QWidget *parent = nullptr);
    ~PdfSpreadView() override;

    void setDocument(QPdfDocument *document);
    [[nodiscard]] QPdfDocument *document() const { return m_document; }

    void setSearchModel(QPdfSearchModel *searchModel);
    [[nodiscard]] QPdfSearchModel *searchModel() const { return m_searchModel; }

    /// Index of the first page in the visible spread (zero based).
    [[nodiscard]] int currentPage() const { return m_currentPage; }
    [[nodiscard]] int pageCount() const;

    [[nodiscard]] int currentSearchResultIndex() const;
    void setCurrentSearchResultIndex(int index);

    /// Moves keyboard focus to the first page view.
    void focusPage();

    /// Invoked with the first page of the spread whenever it changes.
    std::function<void(int)> onCurrentPageChanged;

public slots:
    void goToPage(int pageIndex);
    void nextPage();
    void previousPage();
    void zoomIn();
    void zoomOut();
    void fitWidth();
    void fitPage();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void applySpread();
    void handleViewPageChanged(int viewIndex, int page);

    QBoxLayout *m_layout = nullptr;
    QPdfView *m_leftView = nullptr;
    QPdfView *m_rightView = nullptr;
    QPdfDocument *m_document = nullptr;
    QPdfSearchModel *m_searchModel = nullptr;
    int m_currentPage = 0;
    bool m_updating = false;
};

} // namespace averunie
