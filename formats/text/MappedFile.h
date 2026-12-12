#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QFile>
#include <QString>

#include "core/errors/Result.h"

namespace averunie {

/// Size bounds that decide when a file is worth memory mapping.
///
/// Mapping pays off for large files: pages are loaded on demand and the bytes
/// live in address space rather than on the heap. Small files are cheaper to
/// simply read.
struct MappedFileLimits
{
    qint64 minimumMappedBytes = 4LL * 1024 * 1024;
    qint64 maximumMappedBytes = 2LL * 1024 * 1024 * 1024;
};

/// Read-only, RAII view of a file's contents.
///
/// Files between the configured limits are mapped with QFile::map using the
/// private, read-only mapping mode, so the source file is never modified and
/// writes never reach it. Empty files, small files, and files that cannot be
/// mapped (network shares, platforms without mapping) fall back to an
/// ordinary read into memory. Files above the maximum are rejected instead of
/// being read whole.
///
/// The file handle stays open and mapped for the object's lifetime; the
/// mapping is released in the destructor.
class MappedFile
{
public:
    enum class Mode
    {
        ReadIntoMemory,
        MemoryMapped
    };

    MappedFile() = default;
    ~MappedFile();

    MappedFile(const MappedFile &) = delete;
    MappedFile &operator=(const MappedFile &) = delete;

    Status open(const QString &path, const MappedFileLimits &limits = {});
    void close();

    [[nodiscard]] bool isOpen() const { return m_open; }
    [[nodiscard]] Mode mode() const { return m_mode; }
    [[nodiscard]] bool isMapped() const { return m_mode == Mode::MemoryMapped; }
    [[nodiscard]] qint64 size() const { return m_size; }

    /// Read-only view of the bytes. Valid until close() or destruction.
    [[nodiscard]] QByteArrayView bytes() const;

    [[nodiscard]] QString errorString() const { return m_errorString; }

private:
    QFile m_file;
    QByteArray m_buffer;
    uchar *m_data = nullptr;
    qint64 m_size = 0;
    Mode m_mode = Mode::ReadIntoMemory;
    bool m_open = false;
    QString m_errorString;
};

} // namespace averunie
