#include "pdf/viewer/PageCache.h"

#include <algorithm>

namespace averunie {

PageCache::PageCache(qint64 budgetBytes)
    : m_budgetBytes(std::max<qint64>(0, budgetBytes))
{
}

void PageCache::setBudget(qint64 budgetBytes)
{
    QMutexLocker<QMutex> locker(&m_mutex);
    m_budgetBytes = std::max<qint64>(0, budgetBytes);
    while (m_bytes > m_budgetBytes && !m_order.empty()) {
        removeLocked(m_order.back());
        ++m_evictions;
    }
}

qint64 PageCache::budgetBytes() const
{
    QMutexLocker<QMutex> locker(&m_mutex);
    return m_budgetBytes;
}

bool PageCache::insert(const QString &key, const QImage &image)
{
    if (key.isEmpty() || image.isNull()) {
        return false;
    }

    const qint64 bytes = static_cast<qint64>(image.sizeInBytes());

    QMutexLocker<QMutex> locker(&m_mutex);
    if (bytes > m_budgetBytes) {
        ++m_rejections;
        return false;
    }

    if (m_entries.contains(key)) {
        removeLocked(key);
    }
    evictToBudgetLocked(bytes);

    m_order.push_front(key);
    m_entries.insert(key, Entry{image, bytes, m_order.begin()});
    m_bytes += bytes;
    return true;
}

std::optional<QImage> PageCache::get(const QString &key)
{
    QMutexLocker<QMutex> locker(&m_mutex);
    const auto it = m_entries.find(key);
    if (it == m_entries.end()) {
        ++m_misses;
        return std::nullopt;
    }

    ++m_hits;
    m_order.splice(m_order.begin(), m_order, it->position);
    return it->image;
}

bool PageCache::contains(const QString &key) const
{
    QMutexLocker<QMutex> locker(&m_mutex);
    return m_entries.contains(key);
}

void PageCache::clear()
{
    QMutexLocker<QMutex> locker(&m_mutex);
    m_entries.clear();
    m_order.clear();
    m_bytes = 0;
    m_hits = 0;
    m_misses = 0;
    m_evictions = 0;
    m_rejections = 0;
}

PageCacheStats PageCache::statistics() const
{
    QMutexLocker<QMutex> locker(&m_mutex);
    PageCacheStats stats;
    stats.hits = m_hits;
    stats.misses = m_misses;
    stats.evictions = m_evictions;
    stats.rejections = m_rejections;
    stats.entries = static_cast<int>(m_entries.size());
    stats.bytes = static_cast<quint64>(m_bytes);
    stats.budgetBytes = static_cast<quint64>(m_budgetBytes);
    return stats;
}

void PageCache::removeLocked(const QString &key)
{
    const auto it = m_entries.find(key);
    if (it == m_entries.end()) {
        return;
    }
    m_bytes -= it->bytes;
    m_order.erase(it->position);
    m_entries.erase(it);
}

void PageCache::evictToBudgetLocked(qint64 incomingBytes)
{
    while (m_bytes + incomingBytes > m_budgetBytes && !m_order.empty()) {
        removeLocked(m_order.back());
        ++m_evictions;
    }
}

} // namespace averunie
