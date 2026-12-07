#include "CollectionService.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>

#include <sqlite3.h>

namespace averunie {
namespace {

/// RAII wrapper around a prepared statement, matching Database's helper.
class Statement
{
public:
    Statement(sqlite3 *handle, const char *sql)
    {
        if (sqlite3_prepare_v2(handle, sql, -1, &m_statement, nullptr) != SQLITE_OK) {
            m_statement = nullptr;
        }
    }

    ~Statement()
    {
        if (m_statement != nullptr) {
            sqlite3_finalize(m_statement);
        }
    }

    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;

    [[nodiscard]] bool isValid() const { return m_statement != nullptr; }
    [[nodiscard]] sqlite3_stmt *handle() const { return m_statement; }

    void bindText(int index, const QString &value)
    {
        const QByteArray utf8 = value.toUtf8();
        sqlite3_bind_text(m_statement, index, utf8.constData(), utf8.size(), SQLITE_TRANSIENT);
    }

    void bindInt64(int index, qint64 value) { sqlite3_bind_int64(m_statement, index, value); }

    [[nodiscard]] QString columnText(int index) const
    {
        const unsigned char *text = sqlite3_column_text(m_statement, index);
        return text == nullptr ? QString() : QString::fromUtf8(reinterpret_cast<const char *>(text));
    }

    [[nodiscard]] qint64 columnInt64(int index) const { return sqlite3_column_int64(m_statement, index); }

private:
    sqlite3_stmt *m_statement = nullptr;
};

std::unexpected<Error> unavailable()
{
    return fail(QStringLiteral("The application database is not available"));
}

std::unexpected<Error> duplicateName(const QString &name)
{
    return fail(QStringLiteral("A collection named \"%1\" already exists").arg(name));
}

std::unexpected<Error> missingCollection()
{
    return fail(QStringLiteral("The collection no longer exists"));
}

} // namespace

CollectionService::CollectionService(QString databasePath) : m_path(std::move(databasePath))
{
    if (m_path.isEmpty()) {
        m_lastError = QStringLiteral("No database path is available");
        return;
    }

    const QFileInfo fileInfo(m_path);
    if (!fileInfo.absoluteDir().exists()) {
        m_lastError = QStringLiteral("Database directory does not exist: ") + fileInfo.absolutePath();
        return;
    }

    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(m_path.toUtf8().constData(), &m_handle, flags, nullptr) != SQLITE_OK) {
        setError(QStringLiteral("Could not open the collection database"));
        close();
        return;
    }
    sqlite3_busy_timeout(m_handle, 5000);
    sqlite3_exec(m_handle, "PRAGMA foreign_keys=ON;", nullptr, nullptr, nullptr);
}

CollectionService::~CollectionService()
{
    close();
}

void CollectionService::close()
{
    if (m_handle != nullptr) {
        sqlite3_close(m_handle);
        m_handle = nullptr;
    }
}

void CollectionService::setError(const QString &context) const
{
    if (m_handle != nullptr) {
        m_lastError = context + QStringLiteral(": ") + QString::fromUtf8(sqlite3_errmsg(m_handle));
    } else {
        m_lastError = context;
    }
}

bool CollectionService::collectionExists(qint64 id) const
{
    Statement statement(m_handle, "SELECT 1 FROM collections WHERE id=?1;");
    if (!statement.isValid()) {
        return false;
    }
    statement.bindInt64(1, id);
    return sqlite3_step(statement.handle()) == SQLITE_ROW;
}

qint64 CollectionService::collectionIdByName(const QString &name) const
{
    Statement statement(m_handle, "SELECT id FROM collections WHERE name=?1;");
    if (!statement.isValid()) {
        return 0;
    }
    statement.bindText(1, name);
    return sqlite3_step(statement.handle()) == SQLITE_ROW ? statement.columnInt64(0) : 0;
}

Status CollectionService::createCollection(const QString &name)
{
    if (m_handle == nullptr) {
        return unavailable();
    }
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return fail(QStringLiteral("A collection name cannot be empty"));
    }
    if (collectionIdByName(trimmed) != 0) {
        return duplicateName(trimmed);
    }

    Statement statement(m_handle, "INSERT INTO collections(name, created_at) VALUES(?1, ?2);");
    if (!statement.isValid()) {
        setError(QStringLiteral("Could not prepare the collection"));
        return fail(QStringLiteral("Could not create the collection"), m_lastError);
    }
    statement.bindText(1, trimmed);
    statement.bindText(2, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    if (sqlite3_step(statement.handle()) != SQLITE_DONE) {
        if (sqlite3_errcode(m_handle) == SQLITE_CONSTRAINT) {
            return duplicateName(trimmed);
        }
        setError(QStringLiteral("Could not create the collection"));
        return fail(QStringLiteral("Could not create the collection"), m_lastError);
    }
    return {};
}

Status CollectionService::renameCollection(qint64 id, const QString &name)
{
    if (m_handle == nullptr) {
        return unavailable();
    }
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return fail(QStringLiteral("A collection name cannot be empty"));
    }
    if (!collectionExists(id)) {
        return missingCollection();
    }
    const qint64 existing = collectionIdByName(trimmed);
    if (existing != 0 && existing != id) {
        return duplicateName(trimmed);
    }
    if (existing == id) {
        return {};
    }

    Statement statement(m_handle, "UPDATE collections SET name=?1 WHERE id=?2;");
    if (!statement.isValid()) {
        setError(QStringLiteral("Could not prepare the collection rename"));
        return fail(QStringLiteral("Could not rename the collection"), m_lastError);
    }
    statement.bindText(1, trimmed);
    statement.bindInt64(2, id);
    if (sqlite3_step(statement.handle()) != SQLITE_DONE) {
        if (sqlite3_errcode(m_handle) == SQLITE_CONSTRAINT) {
            return duplicateName(trimmed);
        }
        setError(QStringLiteral("Could not rename the collection"));
        return fail(QStringLiteral("Could not rename the collection"), m_lastError);
    }
    return {};
}

Status CollectionService::deleteCollection(qint64 id)
{
    if (m_handle == nullptr) {
        return unavailable();
    }
    if (!collectionExists(id)) {
        return missingCollection();
    }

    if (sqlite3_exec(m_handle, "BEGIN IMMEDIATE;", nullptr, nullptr, nullptr) != SQLITE_OK) {
        setError(QStringLiteral("Could not start the collection deletion"));
        return fail(QStringLiteral("Could not delete the collection"), m_lastError);
    }

    bool succeeded = false;
    {
        Statement documents(m_handle, "DELETE FROM collection_documents WHERE collection_id=?1;");
        Statement collection(m_handle, "DELETE FROM collections WHERE id=?1;");
        if (documents.isValid() && collection.isValid()) {
            documents.bindInt64(1, id);
            collection.bindInt64(1, id);
            succeeded = sqlite3_step(documents.handle()) == SQLITE_DONE
                && sqlite3_step(collection.handle()) == SQLITE_DONE;
        }
    }

    if (!succeeded) {
        setError(QStringLiteral("Could not delete the collection"));
        const QString message = m_lastError;
        sqlite3_exec(m_handle, "ROLLBACK;", nullptr, nullptr, nullptr);
        return fail(QStringLiteral("Could not delete the collection"), message);
    }

    if (sqlite3_exec(m_handle, "COMMIT;", nullptr, nullptr, nullptr) != SQLITE_OK) {
        setError(QStringLiteral("Could not finish the collection deletion"));
        sqlite3_exec(m_handle, "ROLLBACK;", nullptr, nullptr, nullptr);
        return fail(QStringLiteral("Could not delete the collection"), m_lastError);
    }
    return {};
}

Result<QVector<CollectionRecord>> CollectionService::collections() const
{
    if (m_handle == nullptr) {
        return unavailable();
    }

    QVector<CollectionRecord> result;
    Statement statement(m_handle, "SELECT id, name, created_at FROM collections ORDER BY name;");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not read the collections"),
                    QString::fromUtf8(sqlite3_errmsg(m_handle)));
    }
    while (sqlite3_step(statement.handle()) == SQLITE_ROW) {
        CollectionRecord collection;
        collection.id = statement.columnInt64(0);
        collection.name = statement.columnText(1);
        collection.createdAt = QDateTime::fromString(statement.columnText(2), Qt::ISODate);
        result.append(collection);
    }
    return result;
}

Result<QVector<RecentDocument>> CollectionService::documents(qint64 collectionId) const
{
    if (m_handle == nullptr) {
        return unavailable();
    }
    if (!collectionExists(collectionId)) {
        return missingCollection();
    }

    QVector<RecentDocument> result;
    Statement statement(m_handle, R"sql(
SELECT cd.document_path, COALESCE(rd.display_name, cd.document_path),
       COALESCE(rd.format, ''), cd.added_at
FROM collection_documents cd
LEFT JOIN recent_documents rd ON rd.path = cd.document_path
WHERE cd.collection_id=?1
ORDER BY cd.added_at DESC, cd.document_path;
)sql");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not read the collection documents"),
                    QString::fromUtf8(sqlite3_errmsg(m_handle)));
    }
    statement.bindInt64(1, collectionId);
    while (sqlite3_step(statement.handle()) == SQLITE_ROW) {
        RecentDocument document;
        document.path = statement.columnText(0);
        document.displayName = statement.columnText(1);
        document.format = statement.columnText(2);
        document.openedAt = QDateTime::fromString(statement.columnText(3), Qt::ISODate);
        result.append(document);
    }
    return result;
}

Status CollectionService::addDocument(qint64 collectionId, const QString &documentPath)
{
    if (m_handle == nullptr) {
        return unavailable();
    }
    if (documentPath.isEmpty()) {
        return fail(QStringLiteral("A document path is required"));
    }
    if (!collectionExists(collectionId)) {
        return missingCollection();
    }

    Statement statement(m_handle, R"sql(
INSERT OR IGNORE INTO collection_documents(collection_id, document_path, added_at)
VALUES(?1, ?2, ?3);
)sql");
    if (!statement.isValid()) {
        setError(QStringLiteral("Could not prepare the collection entry"));
        return fail(QStringLiteral("Could not add the document to the collection"), m_lastError);
    }
    statement.bindInt64(1, collectionId);
    statement.bindText(2, documentPath);
    statement.bindText(3, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    if (sqlite3_step(statement.handle()) != SQLITE_DONE) {
        setError(QStringLiteral("Could not add the document to the collection"));
        return fail(QStringLiteral("Could not add the document to the collection"), m_lastError);
    }
    return {};
}

Status CollectionService::removeDocument(qint64 collectionId, const QString &documentPath)
{
    if (m_handle == nullptr) {
        return unavailable();
    }
    if (documentPath.isEmpty()) {
        return fail(QStringLiteral("A document path is required"));
    }
    if (!collectionExists(collectionId)) {
        return missingCollection();
    }

    Statement statement(m_handle,
        "DELETE FROM collection_documents WHERE collection_id=?1 AND document_path=?2;");
    if (!statement.isValid()) {
        setError(QStringLiteral("Could not prepare the collection entry removal"));
        return fail(QStringLiteral("Could not remove the document from the collection"), m_lastError);
    }
    statement.bindInt64(1, collectionId);
    statement.bindText(2, documentPath);
    if (sqlite3_step(statement.handle()) != SQLITE_DONE) {
        setError(QStringLiteral("Could not remove the document from the collection"));
        return fail(QStringLiteral("Could not remove the document from the collection"), m_lastError);
    }
    if (sqlite3_changes(m_handle) == 0) {
        return fail(QStringLiteral("The document is not in this collection"));
    }
    return {};
}

} // namespace averunie
