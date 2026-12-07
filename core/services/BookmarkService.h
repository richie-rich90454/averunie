#pragma once

#include <QPair>
#include <QString>
#include <QVector>

#include <optional>

#include "core/errors/Result.h"
#include "storage/database/Database.h"

namespace averunie {

/// Widget-free access to the user's bookmarks and reading positions.
///
/// Records reference documents by path and keep only a label, a page index,
/// and an opaque location. Document contents are never copied into the
/// database.
class BookmarkService
{
public:
    explicit BookmarkService(Database *database);

    Status addBookmark(const QString &documentPath, const QString &label, int pageIndex,
                       const QString &location = {});
    [[nodiscard]] QVector<BookmarkRecord> bookmarks(const QString &documentPath) const;

    /// Renames a bookmark. The bookmark table has no update operation, so the
    /// record is replaced and receives a new id; callers reload the list after
    /// a successful rename.
    Status renameBookmark(const QString &documentPath, qint64 id, const QString &label);

    Status removeBookmark(qint64 id);

    Status saveReadingPosition(const QString &documentPath, int pageIndex,
                               const QString &location = {});
    [[nodiscard]] std::optional<QPair<int, QString>> readingPosition(
        const QString &documentPath) const;

private:
    [[nodiscard]] bool isReady() const;

    Database *m_database;
};

} // namespace averunie
