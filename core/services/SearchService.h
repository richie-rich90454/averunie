#pragma once

#include <QString>
#include <QVector>

#include <cstdint>

#include "core/errors/Result.h"

struct sqlite3;

namespace averunie {

/// Markers placed around matched terms inside SearchHit::snippet. They are
/// private-use characters so they never collide with ordinary document text.
inline constexpr char16_t kSnippetHighlightStart = 0xE000;
inline constexpr char16_t kSnippetHighlightEnd = 0xE001;

/// One page of text handed to the index.
struct SearchPageText
{
    int pageIndex = 0;
    QString text;
};

/// One matching page returned by SearchService::search.
struct SearchHit
{
    QString documentPath;
    int pageIndex = 0;
    /// Short excerpt around the match, with kSnippetHighlightStart/End marking
    /// the matched terms.
    QString snippet;
    /// Relevance score: higher is more relevant.
    double score = 0.0;
};

/// Full-text search over indexed document text, backed by SQLite FTS5.
///
/// Only text is stored: the index keeps a document path, a page index and the
/// page text. Original documents stay on the filesystem and are never copied
/// into the database. Every document record also stores the source file's
/// modification time and size so a changed file is re-indexed instead of
/// keeping stale text.
class SearchService
{
public:
    explicit SearchService(QString databasePath);
    ~SearchService();

    SearchService(const SearchService &) = delete;
    SearchService &operator=(const SearchService &) = delete;

    Status open();
    void close();
    [[nodiscard]] bool isOpen() const;

    /// Adds or refreshes a document in the index. When the source file's
    /// modification time and size are unchanged the work is skipped unless
    /// `force` is set. A changed file has its previous entries removed first.
    Status indexDocument(const QString &documentPath, const QVector<SearchPageText> &pages,
                         bool force = false);

    /// Convenience overload for a loaded document model.
    ///
    /// It is a template so the core library does not depend on the Qt Gui
    /// types used by DocumentModel; instantiate it where Document is available.
    template <typename DocumentType>
    Status indexDocument(const DocumentType &document, bool force = false)
    {
        QVector<SearchPageText> pages;
        pages.reserve(document.pages.size());
        for (const auto &page : document.pages) {
            SearchPageText entry;
            entry.pageIndex = page.index;
            entry.text = page.plainText;
            if (entry.text.trimmed().isEmpty()) {
                for (const auto &block : page.blocks) {
                    if (block.text.trimmed().isEmpty()) {
                        continue;
                    }
                    if (!entry.text.isEmpty()) {
                        entry.text += QLatin1Char('\n');
                    }
                    entry.text += block.text;
                }
            }
            pages.append(entry);
        }
        return indexDocument(document.sourcePath, pages, force);
    }

    Status removeDocument(const QString &documentPath);
    Status clear();

    /// Runs a query and returns at most `limit` results ordered by relevance.
    ///
    /// Bare terms are matched as words, `"two words"` as an exact phrase and a
    /// trailing `*` as a prefix. An empty query returns no results; malformed
    /// input never reaches FTS5 as raw syntax.
    [[nodiscard]] Result<QVector<SearchHit>> search(const QString &query, int limit = 50) const;

    [[nodiscard]] QString lastError() const { return m_lastError; }

private:
    Status ensureSchema();
    Status beginTransaction();
    Status commitTransaction();
    Status rollbackTransaction();
    [[nodiscard]] bool isCurrent(const QString &documentPath, qint64 modifiedMs, qint64 size) const;
    void setError(const QString &context) const;

    QString m_path;
    sqlite3 *m_handle = nullptr;
    mutable QString m_lastError;
};

} // namespace averunie
