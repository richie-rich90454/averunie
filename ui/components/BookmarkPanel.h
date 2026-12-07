#pragma once

#include <QWidget>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QStackedWidget;

namespace averunie {

class BookmarkService;

/// Sidebar for the user's bookmarks in the current document.
///
/// The panel stores labels and page positions only; document contents are
/// never copied into the bookmark database.
class BookmarkPanel : public QWidget
{
    Q_OBJECT

public:
    explicit BookmarkPanel(BookmarkService *service, QWidget *parent = nullptr);

    void setDocument(const QString &documentPath);
    void setCurrentPage(int pageIndex);
    [[nodiscard]] int currentPage() const { return m_currentPage; }
    [[nodiscard]] QString documentPath() const { return m_documentPath; }

public slots:
    void reload();

signals:
    void navigateToPage(int pageIndex);

private:
    void buildUi();
    void addBookmark();
    void renameSelectedBookmark();
    void removeSelectedBookmark();
    void activateItem(QListWidgetItem *item);
    void updateActions();
    void updateEmptyState();
    [[nodiscard]] qint64 selectedBookmarkId() const;

    BookmarkService *m_service = nullptr;
    QString m_documentPath;
    int m_currentPage = 0;

    QStackedWidget *m_stack = nullptr;
    QListWidget *m_list = nullptr;
    QLabel *m_emptyLabel = nullptr;
    QPushButton *m_addButton = nullptr;
    QPushButton *m_renameButton = nullptr;
    QPushButton *m_removeButton = nullptr;
};

} // namespace averunie
