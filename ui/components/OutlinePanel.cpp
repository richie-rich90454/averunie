#include "OutlinePanel.h"

#include <QFont>
#include <QHeaderView>
#include <QLabel>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace averunie {
namespace {

constexpr int kPageIndexRole = Qt::UserRole;

} // namespace

OutlinePanel::OutlinePanel(QWidget *parent) : QWidget(parent)
{
    buildUi();
}

void OutlinePanel::buildUi()
{
    setAccessibleName(QStringLiteral("Outline"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto *header = new QLabel(QStringLiteral("Outline"), this);
    header->setObjectName(QStringLiteral("sectionTitle"));
    layout->addWidget(header);

    m_stack = new QStackedWidget(this);

    m_tree = new QTreeWidget(m_stack);
    m_tree->setHeaderHidden(true);
    m_tree->setColumnCount(1);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setUniformRowHeights(true);
    m_tree->setAccessibleName(QStringLiteral("Document outline"));
    m_tree->setAccessibleDescription(QStringLiteral(
        "Table of contents of the document. Use the arrow keys to browse and Enter or double-click to go to a page."));

    m_emptyLabel = new QLabel(m_stack);
    m_emptyLabel->setObjectName(QStringLiteral("subtle"));
    m_emptyLabel->setAlignment(Qt::AlignCenter);
    m_emptyLabel->setWordWrap(true);
    m_emptyLabel->setMargin(12);
    m_emptyLabel->setAccessibleName(QStringLiteral("Outline status"));

    m_stack->addWidget(m_tree);
    m_stack->addWidget(m_emptyLabel);
    layout->addWidget(m_stack, 1);

    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, &OutlinePanel::activateItem);
    connect(m_tree, &QTreeWidget::itemActivated, this, &OutlinePanel::activateItem);

    clear();
}

void OutlinePanel::setOutline(const std::vector<OutlineItem> &outline,
                              const QString &unavailableReason)
{
    m_tree->clear();
    for (const OutlineItem &item : outline) {
        addItem(nullptr, item);
    }
    m_tree->expandAll();

    if (outline.empty()) {
        showEmpty(unavailableReason.isEmpty() ? QStringLiteral("This document has no outline.")
                                             : unavailableReason);
        return;
    }
    m_stack->setCurrentWidget(m_tree);
}

void OutlinePanel::clear()
{
    m_tree->clear();
    showEmpty(QStringLiteral("Open a document to see its outline."));
}

QTreeWidgetItem *OutlinePanel::addItem(QTreeWidgetItem *parent, const OutlineItem &item)
{
    QTreeWidgetItem *treeItem = parent != nullptr ? new QTreeWidgetItem(parent)
                                                  : new QTreeWidgetItem(m_tree);
    treeItem->setText(0, item.title.isEmpty() ? QStringLiteral("(Untitled)") : item.title);
    treeItem->setData(0, kPageIndexRole, item.pageIndex);
    treeItem->setToolTip(0, item.pageIndex >= 0
        ? QStringLiteral("Page %1").arg(item.pageIndex + 1)
        : QStringLiteral("No page destination"));

    if (item.pageIndex < 0) {
        QFont font = treeItem->font(0);
        font.setItalic(true);
        treeItem->setFont(0, font);
    }

    for (const OutlineItem &child : item.children) {
        addItem(treeItem, child);
    }
    return treeItem;
}

void OutlinePanel::activateItem(QTreeWidgetItem *item, int column)
{
    Q_UNUSED(column);
    if (item == nullptr) {
        return;
    }
    bool resolved = false;
    const int pageIndex = item->data(0, kPageIndexRole).toInt(&resolved);
    if (resolved && pageIndex >= 0) {
        emit navigateToPage(pageIndex);
    }
}

void OutlinePanel::showEmpty(const QString &message)
{
    m_emptyLabel->setText(message);
    m_stack->setCurrentWidget(m_emptyLabel);
}

} // namespace averunie
