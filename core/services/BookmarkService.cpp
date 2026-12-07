#include "BookmarkService.h"

namespace averunie {
namespace {

std::unexpected<Error> databaseUnavailable()
{
    return fail(QStringLiteral("The application database is not available"));
}

} // namespace

BookmarkService::BookmarkService(Database *database) : m_database(database) {}

bool BookmarkService::isReady() const
{
    return m_database != nullptr && m_database->isOpen();
}

Status BookmarkService::addBookmark(const QString &documentPath, const QString &label,
                                    int pageIndex, const QString &location)
{
    if (!isReady()) {
        return databaseUnavailable();
    }
    if (documentPath.isEmpty()) {
        return fail(QStringLiteral("A document path is required to add a bookmark"));
    }
    const QString trimmed = label.trimmed();
    if (trimmed.isEmpty()) {
        return fail(QStringLiteral("A bookmark name cannot be empty"));
    }
    if (pageIndex < 0) {
        return fail(QStringLiteral("A bookmark must point to a page"));
    }

    BookmarkRecord bookmark;
    bookmark.documentPath = documentPath;
    bookmark.label = trimmed;
    bookmark.pageIndex = pageIndex;
    bookmark.location = location;
    return m_database->addBookmark(bookmark);
}

QVector<BookmarkRecord> BookmarkService::bookmarks(const QString &documentPath) const
{
    if (!isReady() || documentPath.isEmpty()) {
        return {};
    }
    return m_database->bookmarks(documentPath);
}

Status BookmarkService::renameBookmark(const QString &documentPath, qint64 id,
                                       const QString &label)
{
    if (!isReady()) {
        return databaseUnavailable();
    }
    if (documentPath.isEmpty()) {
        return fail(QStringLiteral("A document path is required to rename a bookmark"));
    }
    const QString trimmed = label.trimmed();
    if (trimmed.isEmpty()) {
        return fail(QStringLiteral("A bookmark name cannot be empty"));
    }

    const QVector<BookmarkRecord> existing = m_database->bookmarks(documentPath);
    for (const BookmarkRecord &bookmark : existing) {
        if (bookmark.id != id) {
            continue;
        }
        if (bookmark.label == trimmed) {
            return {};
        }

        BookmarkRecord replacement = bookmark;
        replacement.id = 0;
        replacement.label = trimmed;

        if (auto status = m_database->removeBookmark(id); !status) {
            return status;
        }
        if (auto status = m_database->addBookmark(replacement); !status) {
            // Keep the user's bookmark if the replacement could not be stored.
            (void)m_database->addBookmark(bookmark);
            return status;
        }
        return {};
    }
    return fail(QStringLiteral("The bookmark no longer exists"));
}

Status BookmarkService::removeBookmark(qint64 id)
{
    if (!isReady()) {
        return databaseUnavailable();
    }
    return m_database->removeBookmark(id);
}

Status BookmarkService::saveReadingPosition(const QString &documentPath, int pageIndex,
                                            const QString &location)
{
    if (!isReady()) {
        return databaseUnavailable();
    }
    if (documentPath.isEmpty()) {
        return fail(QStringLiteral("A document path is required to save the reading position"));
    }
    if (pageIndex < 0) {
        return fail(QStringLiteral("The reading position must point to a page"));
    }
    return m_database->saveReadingPosition(documentPath, pageIndex, location);
}

std::optional<QPair<int, QString>> BookmarkService::readingPosition(
    const QString &documentPath) const
{
    if (!isReady() || documentPath.isEmpty()) {
        return std::nullopt;
    }
    return m_database->readingPosition(documentPath);
}

} // namespace averunie
