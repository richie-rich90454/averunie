#include "HomePage.h"

#include "document/detection/FormatDetector.h"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include "core/services/CollectionService.h"
#include "storage/filesystem/AppPaths.h"

namespace averunie {

HomePage::HomePage(QWidget *parent) : QWidget(parent)
{
    if (!AppPaths::dataDirectory().isEmpty()) {
        m_collectionService = std::make_unique<CollectionService>(AppPaths::databasePath());
    }
    buildUi();
}

HomePage::~HomePage() = default;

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
    m_recentTitle = new QLabel(QStringLiteral("Recent documents"), this);
    m_recentTitle->setObjectName(QStringLiteral("sectionTitle"));
    m_backButton = new QPushButton(QStringLiteral("Back"), this);
    m_backButton->setObjectName(QStringLiteral("quietButton"));
    m_backButton->setAccessibleName(QStringLiteral("Back to recent documents"));
    m_backButton->setToolTip(QStringLiteral("Back to recent documents"));
    m_backButton->setVisible(false);
    m_clearButton = new QPushButton(QStringLiteral("Clear"), this);
    m_clearButton->setObjectName(QStringLiteral("quietButton"));
    recentHeader->addWidget(m_recentTitle);
    recentHeader->addWidget(m_backButton);
    recentHeader->addStretch(1);
    recentHeader->addWidget(m_clearButton);
    m_recentList = new QListWidget(this);
    m_recentList->setObjectName(QStringLiteral("recentList"));
    m_recentList->setAccessibleName(QStringLiteral("Recent documents"));
    m_recentList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_recentEmptyHint = new QLabel(this);
    m_recentEmptyHint->setObjectName(QStringLiteral("subtle"));
    recentColumn->addLayout(recentHeader);
    recentColumn->addWidget(m_recentList, 1);
    recentColumn->addWidget(m_recentEmptyHint);

    auto *collectionColumn = new QVBoxLayout();
    auto *collectionHeader = new QHBoxLayout();
    auto *collectionTitle = new QLabel(QStringLiteral("Collections"), this);
    collectionTitle->setObjectName(QStringLiteral("sectionTitle"));
    m_newCollectionButton = new QPushButton(QStringLiteral("New collection"), this);
    m_newCollectionButton->setObjectName(QStringLiteral("quietButton"));
    collectionHeader->addWidget(collectionTitle);
    collectionHeader->addStretch(1);
    collectionHeader->addWidget(m_newCollectionButton);
    m_collectionList = new QListWidget(this);
    m_collectionList->setObjectName(QStringLiteral("collectionList"));
    m_collectionList->setAccessibleName(QStringLiteral("Collections"));
    m_collectionList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_collectionEmptyHint = new QLabel(this);
    m_collectionEmptyHint->setObjectName(QStringLiteral("subtle"));
    collectionColumn->addLayout(collectionHeader);
    collectionColumn->addWidget(m_collectionList, 1);
    collectionColumn->addWidget(m_collectionEmptyHint);

    columns->addLayout(recentColumn, 3);
    columns->addLayout(collectionColumn, 2);
    layout->addLayout(columns, 1);

    connect(openButton, &QPushButton::clicked, this, &HomePage::openDocumentRequested);
    connect(openFolderButton, &QPushButton::clicked, this, &HomePage::openFolderRequested);
    connect(batchButton, &QPushButton::clicked, this, &HomePage::batchRequested);
    connect(pdfToolsButton, &QPushButton::clicked, this, &HomePage::pdfToolsRequested);
    connect(m_clearButton, &QPushButton::clicked, this, &HomePage::clearRecentRequested);
    connect(m_backButton, &QPushButton::clicked, this, &HomePage::leaveCollection);
    connect(m_newCollectionButton, &QPushButton::clicked, this, [this]() { (void)promptForNewCollection(); });

    connect(m_recentList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            emit documentActivated(item->data(Qt::UserRole).toString());
        }
    });
    connect(m_collectionList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            const qint64 id = item->data(Qt::UserRole).toLongLong();
            emit collectionActivated(id);
            enterCollection(id, item->text());
        }
    });
    connect(m_recentList, &QListWidget::customContextMenuRequested, this, [this](const QPoint &position) {
        if (m_activeCollectionId != 0) {
            showCollectionDocumentMenu(position);
        } else {
            showRecentMenu(position);
        }
    });
    connect(m_collectionList, &QListWidget::customContextMenuRequested, this,
            &HomePage::showCollectionMenu);

    refreshCollections();
    renderRecentList();
}

void HomePage::setRecentDocuments(const QVector<RecentDocument> &documents)
{
    m_recentDocuments = documents;
    if (m_activeCollectionId == 0) {
        renderRecentList();
    }
}

void HomePage::setCollections(const QVector<CollectionRecord> &collections)
{
    populateCollections(collections);
}

void HomePage::refreshCollections()
{
    if (!m_collectionService || !m_collectionService->isAvailable()) {
        m_collectionList->clear();
        m_collectionEmptyHint->setText(QStringLiteral("Collections are unavailable right now."));
        m_collectionEmptyHint->setVisible(true);
        m_newCollectionButton->setEnabled(false);
        return;
    }

    const auto collections = m_collectionService->collections();
    if (!collections) {
        m_collectionList->clear();
        m_collectionEmptyHint->setText(
            QStringLiteral("Could not load collections: %1").arg(collections.error().toString()));
        m_collectionEmptyHint->setVisible(true);
        return;
    }
    populateCollections(*collections);
}

void HomePage::populateCollections(const QVector<CollectionRecord> &collections)
{
    m_collectionList->clear();
    for (const CollectionRecord &collection : collections) {
        auto *item = new QListWidgetItem(collection.name, m_collectionList);
        item->setData(Qt::UserRole, collection.id);
    }
    m_collectionEmptyHint->setText(
        QStringLiteral("No collections yet. Use New collection to group related documents."));
    m_collectionEmptyHint->setVisible(collections.isEmpty());
}

void HomePage::renderRecentList()
{
    const bool showingCollection = m_activeCollectionId != 0;
    const QVector<RecentDocument> &documents = showingCollection ? m_collectionDocuments : m_recentDocuments;

    m_recentList->clear();
    for (const RecentDocument &document : documents) {
        auto *item = new QListWidgetItem(m_recentList);
        item->setData(Qt::UserRole, document.path);
        item->setToolTip(document.path);
        const QString location = QFileInfo(document.path).absolutePath();
        item->setText(document.format.isEmpty()
                          ? QStringLiteral("%1\n%2").arg(document.displayName, location)
                          : QStringLiteral("%1\n%2  \u00b7  %3")
                                .arg(document.displayName,
                                     FormatDetector::displayNameForId(document.format),
                                     location));
    }

    m_recentEmptyHint->setText(showingCollection
                                   ? QStringLiteral("This collection has no documents yet.")
                                   : QStringLiteral("Documents you open will appear here."));
    m_recentEmptyHint->setVisible(documents.isEmpty());
}

void HomePage::enterCollection(qint64 id, const QString &name)
{
    if (!m_collectionService || !m_collectionService->isAvailable()) {
        return;
    }
    const auto documents = m_collectionService->documents(id);
    if (!documents) {
        QMessageBox::warning(this, QStringLiteral("Could not open collection"),
                             documents.error().toString());
        return;
    }

    m_activeCollectionId = id;
    m_collectionDocuments = *documents;

    m_recentTitle->setText(name);
    m_recentList->setAccessibleName(name);
    m_backButton->setVisible(true);
    m_clearButton->setVisible(false);
    renderRecentList();
}

void HomePage::leaveCollection()
{
    m_activeCollectionId = 0;
    m_collectionDocuments.clear();
    m_recentTitle->setText(QStringLiteral("Recent documents"));
    m_recentList->setAccessibleName(QStringLiteral("Recent documents"));
    m_backButton->setVisible(false);
    m_clearButton->setVisible(true);
    renderRecentList();
}

void HomePage::addDocumentToCollection(qint64 collectionId, const QString &path)
{
    if (!m_collectionService || !m_collectionService->isAvailable()) {
        return;
    }
    const Status status = m_collectionService->addDocument(collectionId, path);
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Could not add document"), status.error().toString());
        return;
    }
    if (m_activeCollectionId == collectionId) {
        enterCollection(collectionId, m_recentTitle->text());
    }
}

qint64 HomePage::promptForNewCollection()
{
    if (!m_collectionService || !m_collectionService->isAvailable()) {
        return 0;
    }

    bool accepted = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("New collection"), QStringLiteral("Collection name:"),
        QLineEdit::Normal, QString(), &accepted).trimmed();
    if (!accepted || name.isEmpty()) {
        return 0;
    }

    const Status status = m_collectionService->createCollection(name);
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Could not create collection"),
                             status.error().toString());
        return 0;
    }
    refreshCollections();

    const auto collections = m_collectionService->collections();
    if (!collections) {
        return 0;
    }
    for (const CollectionRecord &collection : *collections) {
        if (collection.name == name) {
            return collection.id;
        }
    }
    return 0;
}

void HomePage::renameCollection(qint64 id, const QString &name)
{
    if (!m_collectionService || !m_collectionService->isAvailable()) {
        return;
    }

    bool accepted = false;
    const QString newName = QInputDialog::getText(
        this, QStringLiteral("Rename collection"), QStringLiteral("Collection name:"),
        QLineEdit::Normal, name, &accepted).trimmed();
    if (!accepted || newName.isEmpty() || newName == name) {
        return;
    }

    const Status status = m_collectionService->renameCollection(id, newName);
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Could not rename collection"),
                             status.error().toString());
        return;
    }
    if (m_activeCollectionId == id) {
        m_recentTitle->setText(newName);
    }
    refreshCollections();
}

void HomePage::deleteCollection(qint64 id, const QString &name)
{
    if (!m_collectionService || !m_collectionService->isAvailable()) {
        return;
    }
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, QStringLiteral("Delete collection"),
        QStringLiteral("Delete the collection \"%1\"? The documents themselves stay in "
                       "their original location and in the recent list.").arg(name),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }

    const Status status = m_collectionService->deleteCollection(id);
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Could not delete collection"),
                             status.error().toString());
        return;
    }
    if (m_activeCollectionId == id) {
        leaveCollection();
    }
    refreshCollections();
}

void HomePage::showRecentMenu(const QPoint &position)
{
    QListWidgetItem *item = m_recentList->itemAt(position);
    if (item == nullptr) {
        return;
    }
    const QString path = item->data(Qt::UserRole).toString();

    QMenu menu(this);
    QAction *openAction = menu.addAction(QStringLiteral("Open"));
    QMenu *addMenu = menu.addMenu(QStringLiteral("Add to collection"));

    QVector<QAction *> collectionActions;
    QAction *createAction = nullptr;
    if (m_collectionService && m_collectionService->isAvailable()) {
        const auto collections = m_collectionService->collections();
        if (collections && !collections->isEmpty()) {
            for (const CollectionRecord &collection : *collections) {
                QAction *action = addMenu->addAction(collection.name);
                action->setData(collection.id);
                collectionActions.append(action);
            }
        } else {
            createAction = addMenu->addAction(QStringLiteral("New collection..."));
        }
    }
    if (addMenu->isEmpty()) {
        addMenu->setEnabled(false);
    }

    QAction *removeAction = menu.addAction(QStringLiteral("Remove from list"));
    QAction *chosen = menu.exec(m_recentList->viewport()->mapToGlobal(position));

    if (chosen == openAction) {
        emit documentActivated(path);
    } else if (chosen == removeAction) {
        emit removeRecentRequested(path);
    } else if (chosen != nullptr && chosen == createAction) {
        const qint64 id = promptForNewCollection();
        if (id != 0) {
            addDocumentToCollection(id, path);
        }
    } else if (chosen != nullptr && collectionActions.contains(chosen)) {
        addDocumentToCollection(chosen->data().toLongLong(), path);
    }
}

void HomePage::showCollectionMenu(const QPoint &position)
{
    QListWidgetItem *item = m_collectionList->itemAt(position);
    if (item == nullptr) {
        return;
    }
    const qint64 id = item->data(Qt::UserRole).toLongLong();
    const QString name = item->text();

    QMenu menu(this);
    QAction *openAction = menu.addAction(QStringLiteral("Open"));
    menu.addSeparator();
    QAction *renameAction = menu.addAction(QStringLiteral("Rename..."));
    QAction *deleteAction = menu.addAction(QStringLiteral("Delete..."));
    QAction *chosen = menu.exec(m_collectionList->viewport()->mapToGlobal(position));

    if (chosen == openAction) {
        emit collectionActivated(id);
        enterCollection(id, name);
    } else if (chosen == renameAction) {
        renameCollection(id, name);
    } else if (chosen == deleteAction) {
        deleteCollection(id, name);
    }
}

void HomePage::showCollectionDocumentMenu(const QPoint &position)
{
    QListWidgetItem *item = m_recentList->itemAt(position);
    if (item == nullptr) {
        return;
    }
    const QString path = item->data(Qt::UserRole).toString();

    QMenu menu(this);
    QAction *openAction = menu.addAction(QStringLiteral("Open"));
    QAction *removeAction = menu.addAction(QStringLiteral("Remove from collection"));
    QAction *chosen = menu.exec(m_recentList->viewport()->mapToGlobal(position));

    if (chosen == openAction) {
        emit documentActivated(path);
    } else if (chosen == removeAction) {
        if (!m_collectionService) {
            return;
        }
        const Status status = m_collectionService->removeDocument(m_activeCollectionId, path);
        if (!status) {
            QMessageBox::warning(this, QStringLiteral("Could not remove document"),
                                 status.error().toString());
            return;
        }
        const qint64 id = m_activeCollectionId;
        const QString name = m_recentTitle->text();
        enterCollection(id, name);
    }
}

} // namespace averunie
