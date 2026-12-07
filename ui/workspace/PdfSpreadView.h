#pragma once

#include <QPdfView>
#include <QWidget>

#include <functional>

class QBoxLayout;
class QEvent;
class QPdfDocument;
class QPdfSearchModel;
class QResizeEvent;

namespace averunie {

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
