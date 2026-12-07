#include "Database.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QPair>
#include <QVariant>

#include <sqlite3.h>

#include <optional>

namespace averunie {
namespace {

/// RAII wrapper around a prepared statement.
class Statement
{
public:
    Statement(sqlite3 *handle, const char *sql) : m_sql(sql)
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
    [[nodiscard]] const char *sql() const { return m_sql; }

    void bindText(int index, const QString &value)
    {
        const QByteArray utf8 = value.toUtf8();
        sqlite3_bind_text(m_statement, index, utf8.constData(), utf8.size(), SQLITE_TRANSIENT);
    }

    void bindInt64(int index, qint64 value) { sqlite3_bind_int64(m_statement, index, value); }
    void bindInt(int index, int value) { sqlite3_bind_int(m_statement, index, value); }

    [[nodiscard]] QString columnText(int index) const
    {
        const unsigned char *text = sqlite3_column_text(m_statement, index);
        return text == nullptr ? QString() : QString::fromUtf8(reinterpret_cast<const char *>(text));
    }

    [[nodiscard]] qint64 columnInt64(int index) const { return sqlite3_column_int64(m_statement, index); }
    [[nodiscard]] bool columnBool(int index) const { return sqlite3_column_int(m_statement, index) != 0; }

private:
    sqlite3_stmt *m_statement = nullptr;
    const char *m_sql = nullptr;
};

constexpr int kSchemaVersion = 1;

} // namespace

Database::Database(QString path) : m_path(std::move(path)) {}

Database::~Database()
{
    close();
}

void Database::setError(const QString &context) const
{
    if (m_handle != nullptr) {
        m_lastError = context + QStringLiteral(": ") + QString::fromUtf8(sqlite3_errmsg(m_handle));
    } else {
        m_lastError = context;
    }
}

Status Database::open()
{
    if (m_handle != nullptr) {
        return {};
    }

    const QFileInfo fileInfo(m_path);
    if (!fileInfo.absoluteDir().exists()) {
        m_lastError = QStringLiteral("Database directory does not exist: ") + fileInfo.absolutePath();
        return fail(QStringLiteral("Could not open the application database"), m_lastError);
    }

    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(m_path.toUtf8().constData(), &m_handle, flags, nullptr) != SQLITE_OK) {
        setError(QStringLiteral("Could not open the database"));
        const QString message = m_lastError;
        close();
        return fail(QStringLiteral("Could not open the application database"), message);
    }

    sqlite3_busy_timeout(m_handle, 5000);
    if (auto status = execute("PRAGMA journal_mode=WAL;"); !status) {
        return status;
    }
    if (auto status = execute("PRAGMA foreign_keys=ON;"); !status) {
        return status;
    }
    if (auto status = execute("PRAGMA synchronous=NORMAL;"); !status) {
        return status;
    }
    return migrate();
}

void Database::close()
{
    if (m_handle != nullptr) {
        sqlite3_close(m_handle);
        m_handle = nullptr;
    }
}

bool Database::isOpen() const
{
    return m_handle != nullptr;
}

Status Database::execute(const char *sql)
{
    char *errorMessage = nullptr;
    if (sqlite3_exec(m_handle, sql, nullptr, nullptr, &errorMessage) != SQLITE_OK) {
        m_lastError = QString::fromUtf8(errorMessage != nullptr ? errorMessage : "Unknown SQLite error");
        sqlite3_free(errorMessage);
        return fail(QStringLiteral("Database operation failed"), m_lastError);
    }
    return {};
}

bool Database::tableExists(const QString &name) const
{
    Statement statement(m_handle,
        "SELECT count(*) FROM sqlite_master WHERE type='table' AND name=?1;");
    if (!statement.isValid()) {
        return false;
    }
    statement.bindText(1, name);
    return sqlite3_step(statement.handle()) == SQLITE_ROW && statement.columnInt64(0) > 0;
}

Status Database::migrate()
{
    Statement versionStatement(m_handle, "PRAGMA user_version;");
    if (!versionStatement.isValid() || sqlite3_step(versionStatement.handle()) != SQLITE_ROW) {
        setError(QStringLiteral("Could not read the database schema version"));
        return fail(QStringLiteral("Database migration failed"), m_lastError);
    }
    const int currentVersion = static_cast<int>(versionStatement.columnInt64(0));
    if (currentVersion >= kSchemaVersion) {
        m_schemaVersion = currentVersion;
        return {};
    }

    if (currentVersion > 0) {
        const QString backupPath = m_path + QStringLiteral(".backup-v%1").arg(currentVersion);
        if (auto status = backupTo(backupPath); !status) {
            return status;
        }
    }

    if (auto status = execute("BEGIN IMMEDIATE;"); !status) {
        return status;
    }

    if (currentVersion < 1) {
        const char *schema = R"sql(
CREATE TABLE IF NOT EXISTS recent_documents (
    path TEXT PRIMARY KEY,
    display_name TEXT NOT NULL,
    format TEXT NOT NULL,
    opened_at TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS jobs (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    kind TEXT NOT NULL,
    input_path TEXT NOT NULL,
    output_path TEXT NOT NULL DEFAULT '',
    status TEXT NOT NULL,
    details TEXT NOT NULL DEFAULT '',
    created_at TEXT NOT NULL,
    finished_at TEXT
);
CREATE TABLE IF NOT EXISTS bookmarks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    document_path TEXT NOT NULL,
    label TEXT NOT NULL,
    page_index INTEGER NOT NULL DEFAULT 0,
    location TEXT NOT NULL DEFAULT '',
    created_at TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS bookmarks_document ON bookmarks(document_path);
CREATE TABLE IF NOT EXISTS collections (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    name TEXT NOT NULL UNIQUE,
    created_at TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS collection_documents (
    collection_id INTEGER NOT NULL REFERENCES collections(id) ON DELETE CASCADE,
    document_path TEXT NOT NULL,
    added_at TEXT NOT NULL,
    PRIMARY KEY (collection_id, document_path)
);
CREATE TABLE IF NOT EXISTS reading_positions (
    document_path TEXT PRIMARY KEY,
    page_index INTEGER NOT NULL DEFAULT 0,
    location TEXT NOT NULL DEFAULT '',
    updated_at TEXT NOT NULL
);
PRAGMA user_version=1;
)sql";
        if (auto status = execute(schema); !status) {
            if (auto rollback = execute("ROLLBACK;"); !rollback) {
                qWarning() << "Could not roll back the schema migration:" << rollback.error().toString();
            }
            return status;
        }
    }

    if (auto status = execute("COMMIT;"); !status) {
        if (auto rollback = execute("ROLLBACK;"); !rollback) {
            qWarning() << "Could not roll back the schema migration:" << rollback.error().toString();
        }
        return status;
    }

    m_schemaVersion = kSchemaVersion;
    return {};
}

Status Database::backupTo(const QString &destination) const
{
    if (m_handle == nullptr) {
        return fail(QStringLiteral("The database is not open"));
    }
    sqlite3 *destinationHandle = nullptr;
    if (sqlite3_open(destination.toUtf8().constData(), &destinationHandle) != SQLITE_OK) {
        const QString message = QString::fromUtf8(sqlite3_errmsg(destinationHandle));
        sqlite3_close(destinationHandle);
        return fail(QStringLiteral("Could not create the database backup"), message);
    }
    sqlite3_backup *backup = sqlite3_backup_init(destinationHandle, "main", m_handle, "main");
    if (backup == nullptr) {
        const QString message = QString::fromUtf8(sqlite3_errmsg(destinationHandle));
        sqlite3_close(destinationHandle);
        return fail(QStringLiteral("Could not start the database backup"), message);
    }
    sqlite3_backup_step(backup, -1);
    sqlite3_backup_finish(backup);
    sqlite3_close(destinationHandle);
    return {};
}

Status Database::integrityCheck() const
{
    Statement statement(m_handle, "PRAGMA integrity_check;");
    if (!statement.isValid() || sqlite3_step(statement.handle()) != SQLITE_ROW) {
        return fail(QStringLiteral("Could not run the database integrity check"));
    }
    const QString result = statement.columnText(0);
    if (result != QStringLiteral("ok")) {
        return fail(QStringLiteral("The database integrity check reported a problem"), result);
    }
    return {};
}

Status Database::addRecentDocument(const QString &path, const QString &displayName, const QString &format)
{
    Statement statement(m_handle, R"sql(
INSERT INTO recent_documents(path, display_name, format, opened_at)
VALUES(?1, ?2, ?3, ?4)
ON CONFLICT(path) DO UPDATE SET
    display_name=excluded.display_name,
    format=excluded.format,
    opened_at=excluded.opened_at;
)sql");
    if (!statement.isValid()) {
        setError(QStringLiteral("Could not prepare the recent-document update"));
        return fail(QStringLiteral("Could not remember the document"), m_lastError);
    }
    statement.bindText(1, path);
    statement.bindText(2, displayName);
    statement.bindText(3, format);
    statement.bindText(4, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    if (sqlite3_step(statement.handle()) != SQLITE_DONE) {
        setError(QStringLiteral("Could not update the recent documents"));
        return fail(QStringLiteral("Could not remember the document"), m_lastError);
    }
    return {};
}

QVector<RecentDocument> Database::recentDocuments(int limit) const
{
    QVector<RecentDocument> result;
    Statement statement(m_handle, R"sql(
SELECT path, display_name, format, opened_at
FROM recent_documents ORDER BY opened_at DESC LIMIT ?1;
)sql");
    if (!statement.isValid()) {
        return result;
    }
    statement.bindInt(1, limit);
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

Status Database::removeRecentDocument(const QString &path)
{
    Statement statement(m_handle, "DELETE FROM recent_documents WHERE path=?1;");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not prepare the recent-document removal"));
    }
    statement.bindText(1, path);
    return sqlite3_step(statement.handle()) == SQLITE_DONE
        ? Status{}
        : fail(QStringLiteral("Could not remove the recent document"));
}

Status Database::clearRecentDocuments()
{
    return execute("DELETE FROM recent_documents;");
}

QString Database::setting(const QString &key, const QString &defaultValue) const
{
    Statement statement(m_handle, "SELECT value FROM settings WHERE key=?1;");
    if (!statement.isValid()) {
        return defaultValue;
    }
    statement.bindText(1, key);
    if (sqlite3_step(statement.handle()) == SQLITE_ROW) {
        return statement.columnText(0);
    }
    return defaultValue;
}

Status Database::setSetting(const QString &key, const QString &value)
{
    Statement statement(m_handle, R"sql(
INSERT INTO settings(key, value) VALUES(?1, ?2)
ON CONFLICT(key) DO UPDATE SET value=excluded.value;
)sql");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not prepare the setting update"));
    }
    statement.bindText(1, key);
    statement.bindText(2, value);
    if (sqlite3_step(statement.handle()) != SQLITE_DONE) {
        setError(QStringLiteral("Could not store the setting"));
        return fail(QStringLiteral("Could not save the setting"), m_lastError);
    }
    return {};
}

Status Database::recordJob(const JobRecord &job)
{
    Statement statement(m_handle, R"sql(
INSERT INTO jobs(kind, input_path, output_path, status, details, created_at)
VALUES(?1, ?2, ?3, ?4, ?5, ?6);
)sql");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not prepare the job record"));
    }
    statement.bindText(1, job.kind);
    statement.bindText(2, job.inputPath);
    statement.bindText(3, job.outputPath);
    statement.bindText(4, job.status);
    statement.bindText(5, job.details);
    statement.bindText(6, job.createdAt.isValid() ? job.createdAt.toString(Qt::ISODate)
                                                 : QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    return sqlite3_step(statement.handle()) == SQLITE_DONE
        ? Status{}
        : fail(QStringLiteral("Could not record the job"));
}

Status Database::updateJob(qint64 id, const QString &status, const QString &details)
{
    Statement statement(m_handle,
        "UPDATE jobs SET status=?1, details=?2, finished_at=?3 WHERE id=?4;");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not prepare the job update"));
    }
    statement.bindText(1, status);
    statement.bindText(2, details);
    statement.bindText(3, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    statement.bindInt64(4, id);
    return sqlite3_step(statement.handle()) == SQLITE_DONE
        ? Status{}
        : fail(QStringLiteral("Could not update the job"));
}

QVector<JobRecord> Database::recentJobs(int limit) const
{
    QVector<JobRecord> result;
    Statement statement(m_handle, R"sql(
SELECT id, kind, input_path, output_path, status, details, created_at, finished_at
FROM jobs ORDER BY id DESC LIMIT ?1;
)sql");
    if (!statement.isValid()) {
        return result;
    }
    statement.bindInt(1, limit);
    while (sqlite3_step(statement.handle()) == SQLITE_ROW) {
        JobRecord job;
        job.id = statement.columnInt64(0);
        job.kind = statement.columnText(1);
        job.inputPath = statement.columnText(2);
        job.outputPath = statement.columnText(3);
        job.status = statement.columnText(4);
        job.details = statement.columnText(5);
        job.createdAt = QDateTime::fromString(statement.columnText(6), Qt::ISODate);
        job.finishedAt = QDateTime::fromString(statement.columnText(7), Qt::ISODate);
        result.append(job);
    }
    return result;
}

Status Database::addBookmark(const BookmarkRecord &bookmark)
{
    Statement statement(m_handle, R"sql(
INSERT INTO bookmarks(document_path, label, page_index, location, created_at)
VALUES(?1, ?2, ?3, ?4, ?5);
)sql");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not prepare the bookmark"));
    }
    statement.bindText(1, bookmark.documentPath);
    statement.bindText(2, bookmark.label);
    statement.bindInt(3, bookmark.pageIndex);
    statement.bindText(4, bookmark.location);
    statement.bindText(5, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    return sqlite3_step(statement.handle()) == SQLITE_DONE
        ? Status{}
        : fail(QStringLiteral("Could not save the bookmark"));
}

QVector<BookmarkRecord> Database::bookmarks(const QString &documentPath) const
{
    QVector<BookmarkRecord> result;
    Statement statement(m_handle, R"sql(
SELECT id, label, page_index, location, created_at
FROM bookmarks WHERE document_path=?1 ORDER BY id;
)sql");
    if (!statement.isValid()) {
        return result;
    }
    statement.bindText(1, documentPath);
    while (sqlite3_step(statement.handle()) == SQLITE_ROW) {
        BookmarkRecord bookmark;
        bookmark.documentPath = documentPath;
        bookmark.id = statement.columnInt64(0);
        bookmark.label = statement.columnText(1);
        bookmark.pageIndex = static_cast<int>(statement.columnInt64(2));
        bookmark.location = statement.columnText(3);
        bookmark.createdAt = QDateTime::fromString(statement.columnText(4), Qt::ISODate);
        result.append(bookmark);
    }
    return result;
}

Status Database::removeBookmark(qint64 id)
{
    Statement statement(m_handle, "DELETE FROM bookmarks WHERE id=?1;");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not prepare the bookmark removal"));
    }
    statement.bindInt64(1, id);
    return sqlite3_step(statement.handle()) == SQLITE_DONE
        ? Status{}
        : fail(QStringLiteral("Could not remove the bookmark"));
}

Status Database::saveReadingPosition(const QString &documentPath, int pageIndex, const QString &location)
{
    Statement statement(m_handle, R"sql(
INSERT INTO reading_positions(document_path, page_index, location, updated_at)
VALUES(?1, ?2, ?3, ?4)
ON CONFLICT(document_path) DO UPDATE SET
    page_index=excluded.page_index,
    location=excluded.location,
    updated_at=excluded.updated_at;
)sql");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not prepare the reading position"));
    }
    statement.bindText(1, documentPath);
    statement.bindInt(2, pageIndex);
    statement.bindText(3, location);
    statement.bindText(4, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    return sqlite3_step(statement.handle()) == SQLITE_DONE
        ? Status{}
        : fail(QStringLiteral("Could not save the reading position"));
}

std::optional<QPair<int, QString>> Database::readingPosition(const QString &documentPath) const
{
    Statement statement(m_handle,
        "SELECT page_index, location FROM reading_positions WHERE document_path=?1;");
    if (!statement.isValid()) {
        return std::nullopt;
    }
    statement.bindText(1, documentPath);
    if (sqlite3_step(statement.handle()) == SQLITE_ROW) {
        return QPair<int, QString>{static_cast<int>(statement.columnInt64(0)), statement.columnText(1)};
    }
    return std::nullopt;
}

Status Database::addCollection(const QString &name)
{
    Statement statement(m_handle,
        "INSERT OR IGNORE INTO collections(name, created_at) VALUES(?1, ?2);");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not prepare the collection"));
    }
    statement.bindText(1, name);
    statement.bindText(2, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    return sqlite3_step(statement.handle()) == SQLITE_DONE
        ? Status{}
        : fail(QStringLiteral("Could not create the collection"));
}

QVector<CollectionRecord> Database::collections() const
{
    QVector<CollectionRecord> result;
    Statement statement(m_handle, "SELECT id, name, created_at FROM collections ORDER BY name;");
    if (!statement.isValid()) {
        return result;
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

Status Database::addDocumentToCollection(qint64 collectionId, const QString &documentPath)
{
    Statement statement(m_handle, R"sql(
INSERT OR IGNORE INTO collection_documents(collection_id, document_path, added_at)
VALUES(?1, ?2, ?3);
)sql");
    if (!statement.isValid()) {
        return fail(QStringLiteral("Could not prepare the collection entry"));
    }
    statement.bindInt64(1, collectionId);
    statement.bindText(2, documentPath);
    statement.bindText(3, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    return sqlite3_step(statement.handle()) == SQLITE_DONE
        ? Status{}
        : fail(QStringLiteral("Could not add the document to the collection"));
}

QVector<RecentDocument> Database::collectionDocuments(qint64 collectionId) const
{
    QVector<RecentDocument> result;
    Statement statement(m_handle, R"sql(
SELECT cd.document_path, COALESCE(rd.display_name, cd.document_path),
       COALESCE(rd.format, ''), cd.added_at
FROM collection_documents cd
LEFT JOIN recent_documents rd ON rd.path = cd.document_path
WHERE cd.collection_id=?1
ORDER BY cd.added_at DESC;
)sql");
    if (!statement.isValid()) {
        return result;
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

} // namespace averunie
