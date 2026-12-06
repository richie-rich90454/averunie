#pragma once

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QString>

#include <list>
#include <optional>

namespace averunie {

/// Snapshot of a PageCache's counters and current occupancy.
struct PageCacheStats
{
    quint64 hits = 0;
    quint64 misses = 0;
    quint64 evictions = 0;
    /// Entries refused because they were larger than the whole budget.
    quint64 rejections = 0;
    int entries = 0;
    quint64 bytes = 0;
    quint64 budgetBytes = 0;
};

/// Thread-safe, byte-bounded LRU cache of rendered page images.
///
/// The budget is enforced on every insertion: least-recently-used entries are
/// evicted until the new image fits, and an image larger than the entire budget
/// is refused instead of emptying the cache. Keys are opaque strings; use
/// PageRenderRequest::cacheKey() for rendered pages.
///
/// Full pages and thumbnails are kept apart by using two instances (typically
/// with different budgets). They share no state, so a thumbnail with the same
/// key never displaces a full page.
class PageCache
{
public:
    static constexpr qint64 kDefaultBudgetBytes = 128LL * 1024 * 1024;

    explicit PageCache(qint64 budgetBytes = kDefaultBudgetBytes);

    PageCache(const PageCache &) = delete;
    PageCache &operator=(const PageCache &) = delete;

    /// Shrinks the cache immediately when the new budget is smaller.
    void setBudget(qint64 budgetBytes);
    [[nodiscard]] qint64 budgetBytes() const;

    /// Stores a copy of @p image under @p key, evicting older entries as needed.
    /// Returns false for a null image or one larger than the whole budget.
    bool insert(const QString &key, const QImage &image);

    /// Returns the cached image and marks it most-recently-used, or nullopt on
    /// a miss.
    [[nodiscard]] std::optional<QImage> get(const QString &key);

    /// Presence check that does not affect the LRU order or the hit counters.
    [[nodiscard]] bool contains(const QString &key) const;

    /// Drops every entry and resets the statistics counters.
    void clear();

    [[nodiscard]] PageCacheStats statistics() const;

private:
    struct Entry
    {
        QImage image;
        qint64 bytes = 0;
        std::list<QString>::iterator position;
    };

    void removeLocked(const QString &key);
    void evictToBudgetLocked(qint64 incomingBytes);

    mutable QMutex m_mutex;
    qint64 m_budgetBytes;
    qint64 m_bytes = 0;
    /// Most-recently-used at the front, eviction candidate at the back.
    std::list<QString> m_order;
    QHash<QString, Entry> m_entries;
    quint64 m_hits = 0;
    quint64 m_misses = 0;
    quint64 m_evictions = 0;
    quint64 m_rejections = 0;
};

} // namespace averunie
