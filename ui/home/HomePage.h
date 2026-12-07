#pragma once

#include <QWidget>

#include <memory>

#include "storage/database/Database.h"

class QLabel;
class QListWidget;
class QPushButton;

namespace averunie {

class CollectionService;

/// The starting point of the application: open actions, recent documents, and
/// saved collections. Deliberately not a grid of decorative cards.
class HomePage : public QWidget
{
    Q_OBJECT

public:
    explicit HomePage(QWidget *parent = nullptr);
    ~HomePage() override;

    void setRecentDocuments(const QVector<RecentDocument> &documents);
    void setCollections(const QVector<CollectionRecord> &collections);

signals:
    void openDocumentRequested();
    void openFolderRequested();
    void batchRequested();
    void pdfToolsRequested();
    void documentActivated(const QString &path);
    void collectionActivated(qint64 collectionId);
    void removeRecentRequested(const QString &path);
    void clearRecentRequested();

private:
    void buildUi();

    void refreshCollections();
    void populateCollections(const QVector<CollectionRecord> &collections);
    void renderRecentList();

    void enterCollection(qint64 id, const QString &name);
    void leaveCollection();
    void addDocumentToCollection(qint64 collectionId, const QString &path);
    qint64 promptForNewCollection();
    void renameCollection(qint64 id, const QString &name);
    void deleteCollection(qint64 id, const QString &name);

    void showRecentMenu(const QPoint &position);
    void showCollectionMenu(const QPoint &position);
    void showCollectionDocumentMenu(const QPoint &position);

    QListWidget *m_recentList = nullptr;
    QLabel *m_recentTitle = nullptr;
    QLabel *m_recentEmptyHint = nullptr;
    QPushButton *m_backButton = nullptr;
    QPushButton *m_clearButton = nullptr;

    QListWidget *m_collectionList = nullptr;
    QLabel *m_collectionEmptyHint = nullptr;
    QPushButton *m_newCollectionButton = nullptr;

    std::unique_ptr<CollectionService> m_collectionService;
    QVector<RecentDocument> m_recentDocuments;
    QVector<RecentDocument> m_collectionDocuments;
    qint64 m_activeCollectionId = 0;
};

} // namespace averunie
