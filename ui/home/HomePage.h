#pragma once

#include <QWidget>

#include "storage/database/Database.h"

class QListWidget;
class QLabel;

namespace averunie {

/// The starting point of the application: open actions, recent documents, and
/// saved collections. Deliberately not a grid of decorative cards.
class HomePage : public QWidget
{
    Q_OBJECT

public:
    explicit HomePage(QWidget *parent = nullptr);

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

    QListWidget *m_recentList = nullptr;
    QListWidget *m_collectionList = nullptr;
    QLabel *m_recentEmptyHint = nullptr;
};

} // namespace averunie
