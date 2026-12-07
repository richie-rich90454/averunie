#pragma once

#include <QWidget>

#include <vector>

#include "core/domain/DocumentModel.h"

class QLabel;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace averunie {

/// Sidebar for the document's outline (table of contents).
///
/// Entries without a resolved page destination stay visible but cannot be
/// followed, so the panel never guesses a page.
class OutlinePanel : public QWidget
{
    Q_OBJECT

public:
    explicit OutlinePanel(QWidget *parent = nullptr);

    void setOutline(const std::vector<OutlineItem> &outline,
                    const QString &unavailableReason = {});
    void clear();

signals:
    void navigateToPage(int pageIndex);

private:
    void buildUi();
    QTreeWidgetItem *addItem(QTreeWidgetItem *parent, const OutlineItem &item);
    void activateItem(QTreeWidgetItem *item, int column);
    void showEmpty(const QString &message);

    QStackedWidget *m_stack = nullptr;
    QTreeWidget *m_tree = nullptr;
    QLabel *m_emptyLabel = nullptr;
};

} // namespace averunie
