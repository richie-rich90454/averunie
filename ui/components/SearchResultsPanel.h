#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QStackedWidget;
class QTimer;

namespace averunie {

class SearchService;

/// Sidebar for full-text search across indexed documents.
///
/// The search field accepts words, `"exact phrases"` and `prefix*` queries.
/// Results show the document, the page and a highlighted excerpt; activating
/// one asks the workspace to open that page.
class SearchResultsPanel : public QWidget
{
    Q_OBJECT

public:
    explicit SearchResultsPanel(QWidget *parent = nullptr);

    void setSearchService(SearchService *service);

public slots:
    void clear();
    void focusSearch();

signals:
    void pageActivated(const QString &documentPath, int pageIndex);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildUi();
    void runSearch();
    void activateItem(QListWidgetItem *item);
    void showMessage(const QString &message);

    SearchService *m_service = nullptr;
    QLineEdit *m_searchField = nullptr;
    QListWidget *m_results = nullptr;
    QStackedWidget *m_stack = nullptr;
    QLabel *m_emptyLabel = nullptr;
    QTimer *m_debounce = nullptr;
};

} // namespace averunie
