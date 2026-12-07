#include "HomePage.h"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>

namespace averunie {

HomePage::HomePage(QWidget *parent) : QWidget(parent)
{
    buildUi();
}

void HomePage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(32, 28, 32, 28);
    layout->setSpacing(18);

    auto *title = new QLabel(QStringLiteral("Averunie"), this);
    title->setObjectName(QStringLiteral("pageTitle"));
    auto *subtitle = new QLabel(
        QStringLiteral("Read, inspect, repair, and transform documents without sending them anywhere."),
        this);
    subtitle->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(title);
    layout->addWidget(subtitle);

    auto *actions = new QHBoxLayout();
    actions->setSpacing(8);
    auto *openButton = new QPushButton(QStringLiteral("Open document"), this);
    openButton->setObjectName(QStringLiteral("primaryButton"));
    auto *openFolderButton = new QPushButton(QStringLiteral("Open folder"), this);
    auto *batchButton = new QPushButton(QStringLiteral("Batch processing"), this);
    auto *pdfToolsButton = new QPushButton(QStringLiteral("PDF tools"), this);
    actions->addWidget(openButton);
    actions->addWidget(openFolderButton);
    actions->addWidget(batchButton);
    actions->addWidget(pdfToolsButton);
    actions->addStretch(1);
    layout->addLayout(actions);

    auto *columns = new QHBoxLayout();
    columns->setSpacing(28);

    auto *recentColumn = new QVBoxLayout();
    auto *recentHeader = new QHBoxLayout();
    auto *recentTitle = new QLabel(QStringLiteral("Recent documents"), this);
    recentTitle->setObjectName(QStringLiteral("sectionTitle"));
    auto *clearButton = new QPushButton(QStringLiteral("Clear"), this);
    clearButton->setObjectName(QStringLiteral("quietButton"));
    recentHeader->addWidget(recentTitle);
    recentHeader->addStretch(1);
    recentHeader->addWidget(clearButton);
    m_recentList = new QListWidget(this);
    m_recentList->setObjectName(QStringLiteral("recentList"));
    m_recentList->setAccessibleName(QStringLiteral("Recent documents"));
    m_recentList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_recentEmptyHint = new QLabel(
        QStringLiteral("Documents you open will appear here."), this);
    m_recentEmptyHint->setObjectName(QStringLiteral("subtle"));
    recentColumn->addLayout(recentHeader);
    recentColumn->addWidget(m_recentList, 1);
    recentColumn->addWidget(m_recentEmptyHint);

    auto *collectionColumn = new QVBoxLayout();
    auto *collectionTitle = new QLabel(QStringLiteral("Collections"), this);
    collectionTitle->setObjectName(QStringLiteral("sectionTitle"));
    m_collectionList = new QListWidget(this);
    m_collectionList->setObjectName(QStringLiteral("collectionList"));
    m_collectionList->setAccessibleName(QStringLiteral("Collections"));
    auto *collectionEmptyHint = new QLabel(
        QStringLiteral("Collections gather related documents in one place."), this);
    collectionEmptyHint->setObjectName(QStringLiteral("subtle"));
    collectionColumn->addWidget(collectionTitle);
    collectionColumn->addWidget(m_collectionList, 1);
    collectionColumn->addWidget(collectionEmptyHint);

    columns->addLayout(recentColumn, 3);
    columns->addLayout(collectionColumn, 2);
    layout->addLayout(columns, 1);

    connect(openButton, &QPushButton::clicked, this, &HomePage::openDocumentRequested);
    connect(openFolderButton, &QPushButton::clicked, this, &HomePage::openFolderRequested);
    connect(batchButton, &QPushButton::clicked, this, &HomePage::batchRequested);
    connect(pdfToolsButton, &QPushButton::clicked, this, &HomePage::pdfToolsRequested);
    connect(clearButton, &QPushButton::clicked, this, &HomePage::clearRecentRequested);
    connect(m_recentList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            emit documentActivated(item->data(Qt::UserRole).toString());
        }
    });
    connect(m_collectionList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            emit collectionActivated(item->data(Qt::UserRole).toLongLong());
        }
    });
    connect(m_recentList, &QListWidget::customContextMenuRequested, this, [this](const QPoint &position) {
        QListWidgetItem *item = m_recentList->itemAt(position);
        if (item == nullptr) {
            return;
        }
        QMenu menu(this);
        QAction *openAction = menu.addAction(QStringLiteral("Open"));
        QAction *removeAction = menu.addAction(QStringLiteral("Remove from list"));
        QAction *chosen = menu.exec(m_recentList->viewport()->mapToGlobal(position));
        if (chosen == openAction) {
            emit documentActivated(item->data(Qt::UserRole).toString());
        } else if (chosen == removeAction) {
            emit removeRecentRequested(item->data(Qt::UserRole).toString());
        }
    });
}

void HomePage::setRecentDocuments(const QVector<RecentDocument> &documents)
{
    m_recentList->clear();
    for (const RecentDocument &document : documents) {
        auto *item = new QListWidgetItem(document.displayName, m_recentList);
        item->setData(Qt::UserRole, document.path);
        item->setToolTip(document.path);
        item->setText(QStringLiteral("%1\n%2  \u00b7  %3")
                          .arg(document.displayName,
                               document.format.toUpper(),
                               QFileInfo(document.path).absolutePath()));
    }
    m_recentEmptyHint->setVisible(documents.isEmpty());
}

void HomePage::setCollections(const QVector<CollectionRecord> &collections)
{
    m_collectionList->clear();
    for (const CollectionRecord &collection : collections) {
        auto *item = new QListWidgetItem(collection.name, m_collectionList);
        item->setData(Qt::UserRole, collection.id);
    }
}

} // namespace averunie
