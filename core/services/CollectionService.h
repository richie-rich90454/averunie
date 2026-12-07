#pragma once

#include <QString>
#include <QVector>

#include "core/errors/Result.h"
#include "storage/database/Database.h"

struct sqlite3;

namespace averunie {

/// Widget-free management of saved collections.
///
/// Collections live in the same SQLite tables as the rest of the application
/// state. The service owns its own connection so that it can offer operations
/// the Database wrapper does not expose (renaming, deleting, removing
/// documents) without reaching into another connection.
///
/// The path is explicit so tests and the GUI can point at the same database
/// file without a hidden global.
class CollectionService
{
public:
    explicit CollectionService(QString databasePath);
    ~CollectionService();

    CollectionService(const CollectionService &) = delete;
    CollectionService &operator=(const CollectionService &) = delete;

    [[nodiscard]] bool isAvailable() const { return m_handle != nullptr; }
    [[nodiscard]] QString lastError() const { return m_lastError; }

    Status createCollection(const QString &name);
    Status renameCollection(qint64 id, const QString &name);
    Status deleteCollection(qint64 id);

    [[nodiscard]] Result<QVector<CollectionRecord>> collections() const;
    [[nodiscard]] Result<QVector<RecentDocument>> documents(qint64 collectionId) const;

    Status addDocument(qint64 collectionId, const QString &documentPath);
    Status removeDocument(qint64 collectionId, const QString &documentPath);

private:
    void close();
    void setError(const QString &context) const;
    [[nodiscard]] bool collectionExists(qint64 id) const;
    [[nodiscard]] qint64 collectionIdByName(const QString &name) const;

    QString m_path;
    sqlite3 *m_handle = nullptr;
    mutable QString m_lastError;
};

} // namespace averunie
