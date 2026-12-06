#pragma once

#include <QDateTime>
#include <QPair>
#include <QString>
#include <QVector>

#include <optional>

#include "core/errors/Result.h"

struct sqlite3;

namespace averunie {

struct RecentDocument
{
    QString path;
    QString displayName;
    QString format;
    QDateTime openedAt;
};

struct JobRecord
{
    qint64 id = 0;
    QString kind;
    QString inputPath;
    QString outputPath;
    QString status;
    QString details;
    QDateTime createdAt;
    QDateTime finishedAt;
};

struct BookmarkRecord
{
    qint64 id = 0;
    QString documentPath;
    QString label;
    int pageIndex = 0;
    QString location;
    QDateTime createdAt;
};

struct CollectionRecord
{
    qint64 id = 0;
    QString name;
    QDateTime createdAt;
};

/// Persistent application state backed by the native SQLite API.
///
/// The database stores small structured records only. Original documents are
/// never copied into it; they stay on the filesystem and are referenced by
/// path.
class Database
{
public:
    explicit Database(QString path);
    ~Database();

    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;

    Status open();
    void close();
    [[nodiscard]] bool isOpen() const;

    Status backupTo(const QString &destination) const;
    [[nodiscard]] Status integrityCheck() const;

    Status addRecentDocument(const QString &path, const QString &displayName, const QString &format);
    [[nodiscard]] QVector<RecentDocument> recentDocuments(int limit = 20) const;
    Status removeRecentDocument(const QString &path);
    Status clearRecentDocuments();

    [[nodiscard]] QString setting(const QString &key, const QString &defaultValue = {}) const;
    Status setSetting(const QString &key, const QString &value);

    Status recordJob(const JobRecord &job);
    Status updateJob(qint64 id, const QString &status, const QString &details);
    [[nodiscard]] QVector<JobRecord> recentJobs(int limit = 50) const;

    Status addBookmark(const BookmarkRecord &bookmark);
    [[nodiscard]] QVector<BookmarkRecord> bookmarks(const QString &documentPath) const;
    Status removeBookmark(qint64 id);

    Status saveReadingPosition(const QString &documentPath, int pageIndex, const QString &location);
    [[nodiscard]] std::optional<QPair<int, QString>> readingPosition(const QString &documentPath) const;

    Status addCollection(const QString &name);
    [[nodiscard]] QVector<CollectionRecord> collections() const;
    Status addDocumentToCollection(qint64 collectionId, const QString &documentPath);
    [[nodiscard]] QVector<RecentDocument> collectionDocuments(qint64 collectionId) const;

    [[nodiscard]] QString lastError() const { return m_lastError; }

private:
    Status execute(const char *sql);
    Status migrate();
    [[nodiscard]] bool tableExists(const QString &name) const;
    void setError(const QString &context) const;

    QString m_path;
    sqlite3 *m_handle = nullptr;
    mutable QString m_lastError;
    int m_schemaVersion = 0;
};

} // namespace averunie
