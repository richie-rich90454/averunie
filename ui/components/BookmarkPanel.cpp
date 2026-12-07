#include "BookmarkPanel.h"

#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "core/services/BookmarkService.h"

namespace averunie {
namespace {

constexpr int kBookmarkIdRole = Qt::UserRole;
constexpr int kPageIndexRole = Qt::UserRole + 1;
constexpr int kLabelRole = Qt::UserRole + 2;

QString bookmarkText(const BookmarkRecord &bookmark)
{
    return QStringLiteral("%1  \u00b7  Page %2").arg(bookmark.label).arg(bookmark.pageIndex + 1);
}

} // namespace

BookmarkPanel::BookmarkPanel(BookmarkService *service, QWidget *parent)
    : QWidget(parent), m_service(service)
{
    buildUi();
    reload();
}

void BookmarkPanel::buildUi()
{
    setAccessibleName(QStringLiteral("Bookmarks"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto *header = new QLabel(QStringLiteral("Bookmarks"), this);
    header->setObjectName(QStringLiteral("sectionTitle"));
    layout->addWidget(header);

    m_stack = new QStackedWidget(this);

    m_list = new QListWidget(m_stack);
    m_list->setAccessibleName(QStringLiteral("Bookmark list"));
    m_list->setAccessibleDescription(QStringLiteral(
        "Bookmarks saved for this document. Press Enter or double-click a bookmark to go to its page."));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);

    m_emptyLabel = new QLabel(m_stack);
    m_emptyLabel->setObjectName(QStringLiteral("subtle"));
    m_emptyLabel->setAlignment(Qt::AlignCenter);
    m_emptyLabel->setWordWrap(true);
    m_emptyLabel->setMargin(12);
    m_emptyLabel->setAccessibleName(QStringLiteral("Bookmark list status"));

    m_stack->addWidget(m_list);
    m_stack->addWidget(m_emptyLabel);
    layout->addWidget(m_stack, 1);

    auto *actions = new QWidget(this);
    auto *actionsLayout = new QHBoxLayout(actions);
    actionsLayout->setContentsMargins(0, 0, 0, 0);
    actionsLayout->setSpacing(6);

    m_addButton = new QPushButton(QStringLiteral("Add"), actions);
    m_addButton->setObjectName(QStringLiteral("quietButton"));
    m_addButton->setAccessibleName(QStringLiteral("Add bookmark"));
    m_addButton->setToolTip(QStringLiteral("Bookmark the current page"));

    m_renameButton = new QPushButton(QStringLiteral("Rename"), actions);
    m_renameButton->setObjectName(QStringLiteral("quietButton"));
    m_renameButton->setAccessibleName(QStringLiteral("Rename bookmark"));
    m_renameButton->setToolTip(QStringLiteral("Rename the selected bookmark"));

    m_removeButton = new QPushButton(QStringLiteral("Remove"), actions);
    m_removeButton->setObjectName(QStringLiteral("quietButton"));
    m_removeButton->setAccessibleName(QStringLiteral("Remove bookmark"));
    m_removeButton->setToolTip(QStringLiteral("Remove the selected bookmark"));

    actionsLayout->addWidget(m_addButton);
    actionsLayout->addWidget(m_renameButton);
    actionsLayout->addStretch(1);
    actionsLayout->addWidget(m_removeButton);
    layout->addWidget(actions);

    QWidget::setTabOrder(m_list, m_addButton);
    QWidget::setTabOrder(m_addButton, m_renameButton);
    QWidget::setTabOrder(m_renameButton, m_removeButton);

    connect(m_addButton, &QPushButton::clicked, this, &BookmarkPanel::addBookmark);
    connect(m_renameButton, &QPushButton::clicked, this, &BookmarkPanel::renameSelectedBookmark);
    connect(m_removeButton, &QPushButton::clicked, this, &BookmarkPanel::removeSelectedBookmark);
    connect(m_list, &QListWidget::itemSelectionChanged, this, &BookmarkPanel::updateActions);
    connect(m_list, &QListWidget::itemDoubleClicked, this, &BookmarkPanel::activateItem);
    connect(m_list, &QListWidget::itemActivated, this, &BookmarkPanel::activateItem);
}

void BookmarkPanel::setDocument(const QString &documentPath)
{
    if (m_documentPath == documentPath) {
        return;
    }
    m_documentPath = documentPath;
    m_currentPage = 0;
    reload();
}

void BookmarkPanel::setCurrentPage(int pageIndex)
{
    m_currentPage = qMax(0, pageIndex);
}

void BookmarkPanel::reload()
{
    const qint64 previouslySelected = selectedBookmarkId();

    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        if (m_service != nullptr && !m_documentPath.isEmpty()) {
            const QVector<BookmarkRecord> bookmarks = m_service->bookmarks(m_documentPath);
            for (const BookmarkRecord &bookmark : bookmarks) {
                auto *item = new QListWidgetItem(bookmarkText(bookmark), m_list);
                item->setData(kBookmarkIdRole, bookmark.id);
                item->setData(kPageIndexRole, bookmark.pageIndex);
                item->setData(kLabelRole, bookmark.label);
                item->setToolTip(QStringLiteral("%1 \u2014 page %2")
                                     .arg(bookmark.label)
                                     .arg(bookmark.pageIndex + 1));
                if (bookmark.id == previouslySelected) {
                    m_list->setCurrentItem(item);
                }
            }
        }
    }

    updateEmptyState();
    updateActions();
}

void BookmarkPanel::addBookmark()
{
    if (m_service == nullptr || m_documentPath.isEmpty()) {
        return;
    }

    bool accepted = false;
    const QString label = QInputDialog::getText(
        this, QStringLiteral("Add bookmark"), QStringLiteral("Bookmark name:"),
        QLineEdit::Normal, QStringLiteral("Page %1").arg(m_currentPage + 1), &accepted);
    if (!accepted || label.trimmed().isEmpty()) {
        return;
    }

    const Status status = m_service->addBookmark(m_documentPath, label, m_currentPage);
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Bookmark"), status.error().toString());
        return;
    }
    reload();
    if (m_list->count() > 0) {
        m_list->setCurrentRow(m_list->count() - 1);
    }
}

void BookmarkPanel::renameSelectedBookmark()
{
    QListWidgetItem *item = m_list->currentItem();
    if (m_service == nullptr || item == nullptr) {
        return;
    }

    const qint64 id = item->data(kBookmarkIdRole).toLongLong();
    bool accepted = false;
    const QString label = QInputDialog::getText(
        this, QStringLiteral("Rename bookmark"), QStringLiteral("Bookmark name:"),
        QLineEdit::Normal, item->data(kLabelRole).toString(), &accepted);
    if (!accepted || label.trimmed().isEmpty()) {
        return;
    }

    const Status status = m_service->renameBookmark(m_documentPath, id, label);
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Bookmark"), status.error().toString());
        return;
    }
    reload();
}

void BookmarkPanel::removeSelectedBookmark()
{
    QListWidgetItem *item = m_list->currentItem();
    if (m_service == nullptr || item == nullptr) {
        return;
    }

    const Status status = m_service->removeBookmark(item->data(kBookmarkIdRole).toLongLong());
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Bookmark"), status.error().toString());
        return;
    }
    reload();
}

void BookmarkPanel::activateItem(QListWidgetItem *item)
{
    if (item == nullptr) {
        return;
    }
    const int pageIndex = item->data(kPageIndexRole).toInt();
    if (pageIndex >= 0) {
        emit navigateToPage(pageIndex);
    }
}

void BookmarkPanel::updateActions()
{
    const bool hasDocument = m_service != nullptr && !m_documentPath.isEmpty();
    const bool hasSelection = m_list->currentItem() != nullptr;
    m_addButton->setEnabled(hasDocument);
    m_renameButton->setEnabled(hasDocument && hasSelection);
    m_removeButton->setEnabled(hasDocument && hasSelection);
}

void BookmarkPanel::updateEmptyState()
{
    if (m_documentPath.isEmpty()) {
        m_emptyLabel->setText(QStringLiteral("Open a document to see its bookmarks."));
    } else if (m_list->count() == 0) {
        m_emptyLabel->setText(
            QStringLiteral("No bookmarks yet.\nUse Add to bookmark the current page."));
    } else {
        m_stack->setCurrentWidget(m_list);
        return;
    }
    m_stack->setCurrentWidget(m_emptyLabel);
}

qint64 BookmarkPanel::selectedBookmarkId() const
{
    const QListWidgetItem *item = m_list->currentItem();
    return item == nullptr ? 0 : item->data(kBookmarkIdRole).toLongLong();
}

} // namespace averunie
