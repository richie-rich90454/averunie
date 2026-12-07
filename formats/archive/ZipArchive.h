#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <memory>

#include "core/errors/Result.h"

namespace averunie {

/// Defensive limits applied while a ZIP package is opened. They exist so that a
/// malicious document cannot exhaust memory through a huge entry, a very large
/// number of entries, or an enormous total expansion.
struct ZipLimits
{
    int maximumEntries = 10000;
    qint64 maximumEntryUncompressed = 256LL * 1024 * 1024;
    qint64 maximumTotalUncompressed = 1024LL * 1024 * 1024;
};

struct ZipEntryInfo
{
    QString path;
    qint64 uncompressedSize = 0;
    qint64 compressedSize = 0;
    bool directory = false;
};

/// Read-only access to a ZIP package. The archive is never extracted to disk;
/// entries are validated and then read into memory on demand.
///
/// Minizip-ng is used when it is available. Otherwise the Qt private
/// QZipReader is used, but only when its header is actually installed.
class ZipArchive
{
public:
    ZipArchive();
    ~ZipArchive();

    ZipArchive(const ZipArchive &) = delete;
    ZipArchive &operator=(const ZipArchive &) = delete;
    ZipArchive(ZipArchive &&) noexcept;
    ZipArchive &operator=(ZipArchive &&) noexcept;

    /// True when this build has a usable ZIP backend.
    [[nodiscard]] static bool isSupported();

    Status open(const QString &path, const ZipLimits &limits = {});
    void close();

    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] QStringList entryNames() const;
    [[nodiscard]] bool contains(const QString &name) const;
    [[nodiscard]] Result<QByteArray> read(const QString &name) const;
    [[nodiscard]] const ZipLimits &limits() const;

    /// Converts Windows separators to the forward slashes used by ZIP.
    [[nodiscard]] static QString normalizeEntryName(const QString &name);

    /// Rejects absolute paths, drive letters, parent traversal, empty
    /// segments, and NUL bytes. A trailing slash marks a directory entry.
    [[nodiscard]] static bool isSafeEntryPath(const QString &name, QString *reason = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace averunie
