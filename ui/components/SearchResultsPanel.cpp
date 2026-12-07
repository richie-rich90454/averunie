#include "SearchResultsPanel.h"

#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "core/services/SearchService.h"

namespace averunie {
namespace {

constexpr int kPathRole = Qt::UserRole;
constexpr int kPageRole = Qt::UserRole + 1;
constexpr int kResultLimit = 100;
constexpr int kDebounceMs = 200;

QString displayName(const QString &path)
{
    const QString name = QFileInfo(path).fileName();
    return name.isEmpty() ? path : name;
}

QString visibleSnippet(QString snippet)
{
    snippet.replace(QChar(kSnippetHighlightStart), QLatin1Char('['));
    snippet.replace(QChar(kSnippetHighlightEnd), QLatin1Char(']'));
    snippet.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return snippet.simplified();
}

} // namespace

SearchResultsPanel::SearchResultsPanel(QWidget *parent) : QWidget(parent)
{
    buildUi();
}

void SearchResultsPanel::buildUi()
{
    setAccessibleName(QStringLiteral("Search"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto *header = new QLabel(QStringLiteral("Search"), this);
    header->setObjectName(QStringLiteral("sectionTitle"));
    layout->addWidget(header);

    m_searchField = new QLineEdit(this);
    m_searchField->setPlaceholderText(QStringLiteral("Search documents"));
    m_searchField->setClearButtonEnabled(true);
    m_searchField->setAccessibleName(QStringLiteral("Search documents"));
    m_searchField->setAccessibleDescription(QStringLiteral(
        "Type words to search indexed documents. Use quotes for an exact phrase and a trailing asterisk for a prefix."));
    layout->addWidget(m_searchField);

    m_stack = new QStackedWidget(this);

    m_results = new QListWidget(m_stack);
    m_results->setSelectionMode(QAbstractItemView::SingleSelection);
    m_results->setWordWrap(true);
    m_results->setAccessibleName(QStringLiteral("Search results"));
    m_results->setAccessibleDescription(QStringLiteral(
        "Matches for the current search. Use the arrow keys to move between results and press Enter to open the page."));

    m_emptyLabel = new QLabel(m_stack);
    m_emptyLabel->setObjectName(QStringLiteral("subtle"));
    m_emptyLabel->setAlignment(Qt::AlignCenter);
    m_emptyLabel->setWordWrap(true);
    m_emptyLabel->setMargin(12);
    m_emptyLabel->setAccessibleName(QStringLiteral("Search status"));

    m_stack->addWidget(m_results);
    m_stack->addWidget(m_emptyLabel);
    layout->addWidget(m_stack, 1);

    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(kDebounceMs);

    connect(m_searchField, &QLineEdit::textChanged, m_debounce, qOverload<>(&QTimer::start));
    connect(m_debounce, &QTimer::timeout, this, &SearchResultsPanel::runSearch);
    connect(m_searchField, &QLineEdit::returnPressed, this, [this] {
        m_debounce->stop();
        runSearch();
        if (m_results->count() > 0) {
            m_results->setCurrentRow(0);
            activateItem(m_results->item(0));
        }
    });
    connect(m_results, &QListWidget::itemActivated, this, &SearchResultsPanel::activateItem);
    connect(m_results, &QListWidget::itemDoubleClicked, this, &SearchResultsPanel::activateItem);

    m_searchField->installEventFilter(this);
    m_results->installEventFilter(this);

    showMessage(QStringLiteral("Type to search indexed documents."));
}

void SearchResultsPanel::setSearchService(SearchService *service)
{
    m_service = service;
    if (!m_searchField->text().trimmed().isEmpty()) {
        runSearch();
    }
}

void SearchResultsPanel::clear()
{
    m_searchField->clear();
    m_results->clear();
    showMessage(QStringLiteral("Type to search indexed documents."));
}

void SearchResultsPanel::focusSearch()
{
    m_searchField->setFocus();
    m_searchField->selectAll();
}

bool SearchResultsPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (watched == m_searchField) {
            if (keyEvent->key() == Qt::Key_Down && m_results->count() > 0) {
                m_results->setFocus();
                if (m_results->currentRow() < 0) {
                    m_results->setCurrentRow(0);
                }
                return true;
            }
            if (keyEvent->key() == Qt::Key_Escape) {
                m_searchField->clear();
                return true;
            }
        } else if (watched == m_results) {
            if (keyEvent->key() == Qt::Key_Up && m_results->currentRow() <= 0) {
                m_searchField->setFocus();
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SearchResultsPanel::runSearch()
{
    m_results->clear();

    if (m_service == nullptr) {
        showMessage(QStringLiteral("Search is unavailable."));
        return;
    }

    const QString query = m_searchField->text();
    if (query.trimmed().isEmpty()) {
        showMessage(QStringLiteral("Type to search indexed documents."));
        return;
    }

    const Result<QVector<SearchHit>> found = m_service->search(query, kResultLimit);
    if (!found) {
        showMessage(found.error().toString());
        return;
    }

    for (const SearchHit &hit : *found) {
        auto *item = new QListWidgetItem(m_results);
        item->setText(QStringLiteral("%1  \u00b7  Page %2\n%3")
                          .arg(displayName(hit.documentPath))
                          .arg(hit.pageIndex + 1)
                          .arg(visibleSnippet(hit.snippet)));
        item->setData(kPathRole, hit.documentPath);
        item->setData(kPageRole, hit.pageIndex);
        item->setToolTip(hit.documentPath);
    }

    if (m_results->count() == 0) {
        showMessage(QStringLiteral("No matches."));
        return;
    }
    m_stack->setCurrentWidget(m_results);
}

void SearchResultsPanel::activateItem(QListWidgetItem *item)
{
    if (item == nullptr) {
        return;
    }
    const QString path = item->data(kPathRole).toString();
    const int pageIndex = item->data(kPageRole).toInt();
    if (!path.isEmpty() && pageIndex >= 0) {
        emit pageActivated(path, pageIndex);
    }
}

void SearchResultsPanel::showMessage(const QString &message)
{
    m_emptyLabel->setText(message);
    m_stack->setCurrentWidget(m_emptyLabel);
}

} // namespace averunie
