#include "SearchService.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStringList>

#include <sqlite3.h>

namespace averunie {
namespace {

/// RAII wrapper around a prepared statement.
class Statement
{
public:
    Statement(sqlite3 *handle, const QString &sql) : m_sql(sql.toUtf8())
    {
        if (sqlite3_prepare_v2(handle, m_sql.constData(), -1, &m_statement, nullptr) != SQLITE_OK) {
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
    void bindInt(int index, int value) { sqlite3_bind_int(m_statement, index, value); }

    [[nodiscard]] QString columnText(int index) const
    {
        const unsigned char *text = sqlite3_column_text(m_statement, index);
        return text == nullptr ? QString()
                               : QString::fromUtf8(reinterpret_cast<const char *>(text));
    }

    [[nodiscard]] qint64 columnInt64(int index) const
    {
        return sqlite3_column_int64(m_statement, index);
    }

private:
    QByteArray m_sql;
    sqlite3_stmt *m_statement = nullptr;
};

bool hasSearchableCharacter(const QString &token)
{
    for (const QChar character : token) {
        if (character.isLetterOrNumber()) {
            return true;
        }
    }
    return false;
}

QString escapeFtsString(QString token)
{
    token.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return token;
}

/// Builds an FTS5 MATCH expression from user input without ever passing the
/// raw text through as syntax. Each term is quoted, so operators, quotes and
/// SQL-looking fragments are matched literally.
QString buildMatchQuery(const QString &raw)
{
    QStringList terms;
    int position = 0;
    const int length = raw.size();

    while (position < length) {
        while (position < length && raw.at(position).isSpace()) {
            ++position;
        }
        if (position >= length) {
            break;
        }

        if (raw.at(position) == QLatin1Char('"')) {
            ++position;
            QString phrase;
            while (position < length && raw.at(position) != QLatin1Char('"')) {
                phrase += raw.at(position);
                ++position;
            }
            if (position < length) {
                ++position;
            }
            phrase = phrase.simplified();
            if (hasSearchableCharacter(phrase)) {
                terms.append(QStringLiteral("\"%1\"").arg(escapeFtsString(phrase)));
            }
            continue;
        }

        QString token;
        while (position < length && !raw.at(position).isSpace()
               && raw.at(position) != QLatin1Char('"')) {
            token += raw.at(position);
            ++position;
        }

        bool prefix = token.endsWith(QLatin1Char('*'));
        if (prefix) {
            token.chop(1);
        }
        token = token.trimmed();
        if (!hasSearchableCharacter(token)) {
            continue;
        }

        QString term = QStringLiteral("\"%1\"").arg(escapeFtsString(token));
        if (prefix) {
            term += QLatin1Char('*');
        }
        terms.append(term);
    }

    return terms.join(QLatin1Char(' '));
}

std::unexpected<Error> databaseUnavailable()
{
    return fail(QStringLiteral("The search database is not available"));
}

} // namespace

SearchService::SearchService(QString databasePath) : m_path(std::move(databasePath)) {}

SearchService::~SearchService()
{
    close();
}

void SearchService::setError(const QString &context) const
{
    if (m_handle != nullptr) {
        m_lastError = context + QStringLiteral(": ")
            + QString::fromUtf8(sqlite3_errmsg(m_handle));
    } else {
        m_lastError = context;
    }
}

Status SearchService::open()
{
    if (m_handle != nullptr) {
        return {};
    }
    if (m_path.isEmpty()) {
        return fail(QStringLiteral("No search database path was provided"));
    }

    const QFileInfo fileInfo(m_path);
    if (!fileInfo.absoluteDir().exists()) {
        m_lastError = QStringLiteral("The search database directory does not exist: ")
            + fileInfo.absolutePath();
        return fail(QStringLiteral("Could not open the search database"), m_lastError);
    }

    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(m_path.toUtf8().constData(), &m_handle, flags, nullptr) != SQLITE_OK) {
        setError(QStringLiteral("Could not open the search database"));
        const QString message = m_lastError;
        close();
        return fail(QStringLiteral("Could not open the search database"), message);
    }
    sqlite3_busy_timeout(m_handle, 5000);
    return ensureSchema();
}

void SearchService::close()
{
    if (m_handle != nullptr) {
        sqlite3_close(m_handle);
        m_handle = nullptr;
    }
}

bool SearchService::isOpen() const
{
    return m_handle != nullptr;
}

Status SearchService::ensureSchema()
{
    if (m_handle == nullptr) {
        return databaseUnavailable();
    }

    const char *schema = R"sql(
CREATE TABLE IF NOT EXISTS search_documents (
    path TEXT PRIMARY KEY,
    modified_ms INTEGER NOT NULL DEFAULT 0,
    size INTEGER NOT NULL DEFAULT 0,
    indexed_at TEXT NOT NULL
);
CREATE VIRTUAL TABLE IF NOT EXISTS search_index USING fts5(
    document_path UNINDEXED,
    page_index UNINDEXED,
    text,
    tokenize = 'unicode61 remove_diacritics 2'
);
)sql";

    char *errorMessage = nullptr;
    if (sqlite3_exec(m_handle, schema, nullptr, nullptr, &errorMessage) != SQLITE_OK) {
        m_lastError = QString::fromUtf8(
            errorMessage != nullptr ? errorMessage : "Unknown SQLite error");
        sqlite3_free(errorMessage);
        return fail(QStringLiteral("Could not prepare the search index"), m_lastError);
    }
    return {};
}

Status SearchService::beginTransaction()
{
    char *errorMessage = nullptr;
    if (sqlite3_exec(m_handle, "BEGIN IMMEDIATE;", nullptr, nullptr, &errorMessage) != SQLITE_OK) {
        m_lastError = QString::fromUtf8(
            errorMessage != nullptr ? errorMessage : "Unknown SQLite error");
        sqlite3_free(errorMessage);
        return fail(QStringLiteral("Could not start a search index transaction"), m_lastError);
    }
    return {};
}

Status SearchService::commitTransaction()
{
    char *errorMessage = nullptr;
    if (sqlite3_exec(m_handle, "COMMIT;", nullptr, nullptr, &errorMessage) != SQLITE_OK) {
        m_lastError = QString::fromUtf8(
            errorMessage != nullptr ? errorMessage : "Unknown SQLite error");
        sqlite3_free(errorMessage);
        return fail(QStringLiteral("Could not save the search index"), m_lastError);
    }
    return {};
}

Status SearchService::rollbackTransaction()
{
    char *errorMessage = nullptr;
    if (sqlite3_exec(m_handle, "ROLLBACK;", nullptr, nullptr, &errorMessage) != SQLITE_OK) {
        m_lastError = QString::fromUtf8(
            errorMessage != nullptr ? errorMessage : "Unknown SQLite error");
        sqlite3_free(errorMessage);
        return fail(QStringLiteral("Could not roll back the search index"), m_lastError);
    }
    return {};
}

bool SearchService::isCurrent(const QString &documentPath, qint64 modifiedMs, qint64 size) const
{
    Statement statement(m_handle,
        QStringLiteral("SELECT modified_ms, size FROM search_documents WHERE path=?1;"));
    if (!statement.isValid()) {
        return false;
    }
    statement.bindText(1, documentPath);
    return sqlite3_step(statement.handle()) == SQLITE_ROW
        && statement.columnInt64(0) == modifiedMs
        && statement.columnInt64(1) == size;
}

Status SearchService::indexDocument(const QString &documentPath,
                                    const QVector<SearchPageText> &pages, bool force)
{
    if (m_handle == nullptr) {
        return databaseUnavailable();
    }
    if (documentPath.isEmpty()) {
        return fail(QStringLiteral("A document path is required to index a document"));
    }

    const QFileInfo fileInfo(documentPath);
    const qint64 modifiedMs = fileInfo.exists() ? fileInfo.lastModified().toMSecsSinceEpoch() : 0;
    const qint64 size = fileInfo.exists() ? fileInfo.size() : 0;

    if (!force && isCurrent(documentPath, modifiedMs, size)) {
        return {};
    }

    if (auto status = beginTransaction(); !status) {
        return status;
    }

    auto abort = [this](Status result) {
        if (auto rollback = rollbackTransaction(); !rollback) {
            // Keep the original failure: it is the actionable one.
        }
        return result;
    };

    {
        Statement removeIndex(m_handle,
            QStringLiteral("DELETE FROM search_index WHERE document_path=?1;"));
        Statement removeRecord(m_handle,
            QStringLiteral("DELETE FROM search_documents WHERE path=?1;"));
        if (!removeIndex.isValid() || !removeRecord.isValid()) {
            setError(QStringLiteral("Could not prepare the search index cleanup"));
            return abort(fail(QStringLiteral("Could not index the document"), m_lastError));
        }
        removeIndex.bindText(1, documentPath);
        removeRecord.bindText(1, documentPath);
        if (sqlite3_step(removeIndex.handle()) != SQLITE_DONE
            || sqlite3_step(removeRecord.handle()) != SQLITE_DONE) {
            setError(QStringLiteral("Could not remove the previous search entries"));
            return abort(fail(QStringLiteral("Could not index the document"), m_lastError));
        }
    }

    {
        Statement record(m_handle, QStringLiteral(
            "INSERT INTO search_documents(path, modified_ms, size, indexed_at) "
            "VALUES(?1, ?2, ?3, ?4);"));
        Statement insert(m_handle, QStringLiteral(
            "INSERT INTO search_index(document_path, page_index, text) VALUES(?1, ?2, ?3);"));
        if (!record.isValid() || !insert.isValid()) {
            setError(QStringLiteral("Could not prepare the search index update"));
            return abort(fail(QStringLiteral("Could not index the document"), m_lastError));
        }

        record.bindText(1, documentPath);
        record.bindInt64(2, modifiedMs);
        record.bindInt64(3, size);
        record.bindText(4, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        if (sqlite3_step(record.handle()) != SQLITE_DONE) {
            setError(QStringLiteral("Could not record the indexed document"));
            return abort(fail(QStringLiteral("Could not index the document"), m_lastError));
        }

        for (const SearchPageText &page : pages) {
            if (page.text.trimmed().isEmpty()) {
                continue;
            }
            sqlite3_reset(insert.handle());
            sqlite3_clear_bindings(insert.handle());
            insert.bindText(1, documentPath);
            insert.bindInt(2, page.pageIndex >= 0 ? page.pageIndex : 0);
            insert.bindText(3, page.text);
            if (sqlite3_step(insert.handle()) != SQLITE_DONE) {
                setError(QStringLiteral("Could not store the page text"));
                return abort(fail(QStringLiteral("Could not index the document"), m_lastError));
            }
        }
    }

    return commitTransaction();
}

Status SearchService::removeDocument(const QString &documentPath)
{
    if (m_handle == nullptr) {
        return databaseUnavailable();
    }
    if (documentPath.isEmpty()) {
        return {};
    }

    if (auto status = beginTransaction(); !status) {
        return status;
    }

    {
        Statement removeIndex(m_handle,
            QStringLiteral("DELETE FROM search_index WHERE document_path=?1;"));
        Statement removeRecord(m_handle,
            QStringLiteral("DELETE FROM search_documents WHERE path=?1;"));
        if (!removeIndex.isValid() || !removeRecord.isValid()) {
            setError(QStringLiteral("Could not prepare the search index removal"));
            (void)rollbackTransaction();
            return fail(QStringLiteral("Could not remove the document from the search index"),
                        m_lastError);
        }
        removeIndex.bindText(1, documentPath);
        removeRecord.bindText(1, documentPath);
        if (sqlite3_step(removeIndex.handle()) != SQLITE_DONE
            || sqlite3_step(removeRecord.handle()) != SQLITE_DONE) {
            setError(QStringLiteral("Could not remove the indexed document"));
            (void)rollbackTransaction();
            return fail(QStringLiteral("Could not remove the document from the search index"),
                        m_lastError);
        }
    }

    return commitTransaction();
}

Status SearchService::clear()
{
    if (m_handle == nullptr) {
        return databaseUnavailable();
    }
    if (auto status = beginTransaction(); !status) {
        return status;
    }
    char *errorMessage = nullptr;
    if (sqlite3_exec(m_handle,
                     "DELETE FROM search_index; DELETE FROM search_documents;", nullptr, nullptr,
                     &errorMessage)
        != SQLITE_OK) {
        m_lastError = QString::fromUtf8(
            errorMessage != nullptr ? errorMessage : "Unknown SQLite error");
        sqlite3_free(errorMessage);
        (void)rollbackTransaction();
        return fail(QStringLiteral("Could not clear the search index"), m_lastError);
    }
    return commitTransaction();
}

Result<QVector<SearchHit>> SearchService::search(const QString &query, int limit) const
{
    if (m_handle == nullptr) {
        return databaseUnavailable();
    }

    const QString match = buildMatchQuery(query);
    if (match.isEmpty()) {
        return QVector<SearchHit>{};
    }

    const int boundedLimit = qBound(1, limit, 500);
    const QString sql = QStringLiteral(
        "SELECT document_path, page_index, "
        "snippet(search_index, 2, '%1', '%2', '…', 16), "
        "bm25(search_index) "
        "FROM search_index WHERE search_index MATCH ?1 "
        "ORDER BY bm25(search_index) LIMIT ?2;")
        .arg(QString(QChar(kSnippetHighlightStart)),
             QString(QChar(kSnippetHighlightEnd)));

    Statement statement(m_handle, sql);
    if (!statement.isValid()) {
        setError(QStringLiteral("Could not prepare the search query"));
        return fail(QStringLiteral("Could not run the search"), m_lastError);
    }
    statement.bindText(1, match);
    statement.bindInt(2, boundedLimit);

    QVector<SearchHit> hits;
    int step = SQLITE_ROW;
    while ((step = sqlite3_step(statement.handle())) == SQLITE_ROW) {
        SearchHit hit;
        hit.documentPath = statement.columnText(0);
        hit.pageIndex = static_cast<int>(statement.columnInt64(1));
        hit.snippet = statement.columnText(2);
        hit.score = -sqlite3_column_double(statement.handle(), 3);
        hits.append(hit);
    }
    if (step != SQLITE_DONE) {
        setError(QStringLiteral("Could not read the search results"));
        return fail(QStringLiteral("Could not run the search"), m_lastError);
    }
    return hits;
}

} // namespace averunie
