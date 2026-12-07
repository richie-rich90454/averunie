#include "ZipArchive.h"

#include <QFile>
#include <QHash>

#include <limits>
#include <utility>

#if defined(AVERUNIE_HAVE_MINIZIP)
#include <minizip-ng/mz.h>
#include <minizip-ng/mz_strm.h>
#include <minizip-ng/mz_zip.h>
#include <minizip-ng/mz_zip_rw.h>
#elif defined(__has_include)
#    if __has_include(<private/qzipreader_p.h>)
#        include <private/qzipreader_p.h>
#        define AVERUNIE_HAVE_QZIPREADER 1
#    endif
#endif

namespace averunie {

struct ZipArchive::Impl
{
#if defined(AVERUNIE_HAVE_MINIZIP)
    void *reader = nullptr;
#elif defined(AVERUNIE_HAVE_QZIPREADER)
    std::unique_ptr<QZipReader> reader;
#endif
    QHash<QString, ZipEntryInfo> entries;
    QHash<QString, QString> storedNames;
    QStringList names;
    ZipLimits limits;
    bool open = false;

    ~Impl() { closeBackend(); }

    void closeBackend()
    {
#if defined(AVERUNIE_HAVE_MINIZIP)
        if (reader != nullptr) {
            mz_zip_reader_close(reader);
            mz_zip_reader_delete(&reader);
        }
#elif defined(AVERUNIE_HAVE_QZIPREADER)
        reader.reset();
#endif
        entries.clear();
        storedNames.clear();
        names.clear();
        open = false;
    }

    Status addEntry(const QString &rawName, qint64 uncompressed, qint64 compressed, bool directory,
                    qint64 &total)
    {
        const QString normalized = ZipArchive::normalizeEntryName(rawName);
        QString reason;
        if (!ZipArchive::isSafeEntryPath(normalized, &reason)) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The archive contains an unsafe entry"), reason);
        }
        if (entries.contains(normalized)) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The archive contains duplicate entries"), normalized);
        }
        if (names.size() >= limits.maximumEntries) {
            return fail(ErrorCode::ResourceLimit,
                        QStringLiteral("The archive contains too many entries"), normalized);
        }
        if (uncompressed > limits.maximumEntryUncompressed) {
            return fail(ErrorCode::ResourceLimit,
                        QStringLiteral("An archive entry is too large"), normalized);
        }
        if (uncompressed > limits.maximumTotalUncompressed - total) {
            return fail(ErrorCode::ResourceLimit,
                        QStringLiteral("The archive expands beyond the allowed size"), normalized);
        }
        total += uncompressed;
        ZipEntryInfo info;
        info.path = normalized;
        info.uncompressedSize = uncompressed;
        info.compressedSize = compressed;
        info.directory = directory;
        entries.insert(normalized, info);
        storedNames.insert(normalized, rawName);
        names.append(normalized);
        return {};
    }

    Status collect()
    {
        qint64 total = 0;
#if defined(AVERUNIE_HAVE_MINIZIP)
        int32_t result = mz_zip_reader_goto_first_entry(reader);
        while (result == MZ_OK) {
            mz_zip_file *info = nullptr;
            if (mz_zip_reader_entry_get_info(reader, &info) != MZ_OK || info == nullptr
                || info->filename == nullptr) {
                return fail(ErrorCode::InvalidDocument,
                            QStringLiteral("The archive contains an unreadable entry"));
            }
            if (info->uncompressed_size < 0
                || static_cast<quint64>(info->uncompressed_size)
                    > static_cast<quint64>(std::numeric_limits<qint64>::max())) {
                return fail(ErrorCode::ResourceLimit,
                            QStringLiteral("An archive entry is too large"),
                            QString::fromUtf8(info->filename));
            }
            const QString rawName = QString::fromUtf8(info->filename);
            const qint64 uncompressed = static_cast<qint64>(info->uncompressed_size);
            const qint64 compressed = static_cast<qint64>(info->compressed_size);
            const bool directory = rawName.endsWith(QLatin1Char('/'));
            const Status status = addEntry(rawName, uncompressed, compressed, directory, total);
            if (!status) {
                return status;
            }
            result = mz_zip_reader_goto_next_entry(reader);
        }
        if (result != MZ_END_OF_LIST) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The archive directory could not be read"));
        }
#elif defined(AVERUNIE_HAVE_QZIPREADER)
        const QList<QZipReader::FileInfo> fileInfos = reader->fileInfoList();
        for (const QZipReader::FileInfo &entry : fileInfos) {
            const Status status = addEntry(entry.filePath, entry.size, entry.compressedSize,
                                           entry.isDir, total);
            if (!status) {
                return status;
            }
        }
#else
        Q_UNUSED(total);
#endif
        return {};
    }
};

ZipArchive::ZipArchive() = default;
ZipArchive::~ZipArchive() = default;
ZipArchive::ZipArchive(ZipArchive &&) noexcept = default;
ZipArchive &ZipArchive::operator=(ZipArchive &&) noexcept = default;

bool ZipArchive::isSupported()
{
#if defined(AVERUNIE_HAVE_MINIZIP) || defined(AVERUNIE_HAVE_QZIPREADER)
    return true;
#else
    return false;
#endif
}

QString ZipArchive::normalizeEntryName(const QString &name)
{
    QString normalized = name;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return normalized;
}

bool ZipArchive::isSafeEntryPath(const QString &name, QString *reason)
{
    auto reject = [reason](const QString &message) {
        if (reason != nullptr) {
            *reason = message;
        }
        return false;
    };

    if (name.isEmpty()) {
        return reject(QStringLiteral("The entry name is empty."));
    }
    const QString path = normalizeEntryName(name);
    if (path.startsWith(QLatin1Char('/'))) {
        return reject(QStringLiteral("The entry uses an absolute path."));
    }
    if (path.size() >= 2 && path.at(1) == QLatin1Char(':') && path.at(0).isLetter()) {
        return reject(QStringLiteral("The entry uses a drive letter."));
    }
    if (path.contains(QChar(0))) {
        return reject(QStringLiteral("The entry name contains a NUL byte."));
    }
    const QStringList segments = path.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    for (int index = 0; index < segments.size(); ++index) {
        const QString &segment = segments.at(index);
        if (segment.isEmpty()) {
            if (index == segments.size() - 1) {
                continue; // Trailing slash marks a directory.
            }
            return reject(QStringLiteral("The entry contains an empty path segment."));
        }
        if (segment == QLatin1String(".") || segment == QLatin1String("..")) {
            return reject(QStringLiteral("The entry attempts path traversal."));
        }
    }
    return true;
}

Status ZipArchive::open(const QString &path, const ZipLimits &limits)
{
    close();
    auto impl = std::make_unique<Impl>();
    impl->limits = limits;

#if defined(AVERUNIE_HAVE_MINIZIP)
    impl->reader = mz_zip_reader_create();
    if (impl->reader == nullptr) {
        return fail(ErrorCode::General, QStringLiteral("Could not initialize the ZIP reader"));
    }
    // Minizip-ng expects UTF-8 on every platform; the local 8-bit encoding is
    // not UTF-8 on a Chinese Windows installation.
    const QByteArray encoded = path.toUtf8();
    if (mz_zip_reader_open_file(impl->reader, encoded.constData()) != MZ_OK) {
        mz_zip_reader_delete(&impl->reader);
        return fail(ErrorCode::InvalidDocument, QStringLiteral("Could not open the archive"), path);
    }
    impl->open = true;
#elif defined(AVERUNIE_HAVE_QZIPREADER)
    impl->reader = std::make_unique<QZipReader>(path);
    if (!impl->reader->isReadable()) {
        impl->reader.reset();
        return fail(ErrorCode::InvalidDocument, QStringLiteral("Could not open the archive"), path);
    }
    impl->open = true;
#else
    Q_UNUSED(path);
    return fail(ErrorCode::UnsupportedFormat,
                QStringLiteral("ZIP support is not available in this build"));
#endif

    const Status status = impl->collect();
    if (!status) {
        impl->closeBackend();
        return status;
    }
    m_impl = std::move(impl);
    return {};
}

void ZipArchive::close()
{
    if (m_impl) {
        m_impl->closeBackend();
    }
    m_impl.reset();
}

bool ZipArchive::isOpen() const
{
    return m_impl != nullptr && m_impl->open;
}

QStringList ZipArchive::entryNames() const
{
    return m_impl ? m_impl->names : QStringList{};
}

bool ZipArchive::contains(const QString &name) const
{
    if (!m_impl) {
        return false;
    }
    return m_impl->entries.contains(normalizeEntryName(name));
}

const ZipLimits &ZipArchive::limits() const
{
    static const ZipLimits defaults;
    return m_impl ? m_impl->limits : defaults;
}

Result<QByteArray> ZipArchive::read(const QString &name) const
{
    if (!m_impl || !m_impl->open) {
        return fail(ErrorCode::General, QStringLiteral("The archive is not open"));
    }
    const QString normalized = normalizeEntryName(name);
    QString reason;
    if (!isSafeEntryPath(normalized, &reason)) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("Unsafe archive entry"), reason);
    }
    const auto entry = m_impl->entries.constFind(normalized);
    if (entry == m_impl->entries.constEnd()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("The archive entry was not found"), normalized);
    }
    if (entry->directory) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The entry is a directory"), normalized);
    }
    if (entry->uncompressedSize > m_impl->limits.maximumEntryUncompressed) {
        return fail(ErrorCode::ResourceLimit, QStringLiteral("The archive entry is too large"), normalized);
    }
    const QString stored = m_impl->storedNames.value(normalized, normalized);

#if defined(AVERUNIE_HAVE_MINIZIP)
    const QByteArray storedUtf8 = stored.toUtf8();
    if (mz_zip_reader_locate_entry(m_impl->reader, storedUtf8.constData(), 0) != MZ_OK) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The archive entry could not be located"), normalized);
    }
    mz_zip_file *info = nullptr;
    if (mz_zip_reader_entry_get_info(m_impl->reader, &info) != MZ_OK || info == nullptr) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The archive entry is unreadable"), normalized);
    }
    if (static_cast<qint64>(info->uncompressed_size) > m_impl->limits.maximumEntryUncompressed) {
        return fail(ErrorCode::ResourceLimit, QStringLiteral("The archive entry is too large"), normalized);
    }
    if (mz_zip_reader_entry_open(m_impl->reader) != MZ_OK) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The archive entry could not be opened"), normalized);
    }
    QByteArray data;
    data.reserve(static_cast<int>(qMin<qint64>(entry->uncompressedSize, 16 * 1024 * 1024)));
    char buffer[64 * 1024];
    int32_t bytesRead = 0;
    while ((bytesRead = mz_zip_reader_entry_read(m_impl->reader, buffer, static_cast<int32_t>(sizeof(buffer)))) > 0) {
        if (static_cast<qint64>(data.size()) + bytesRead > m_impl->limits.maximumEntryUncompressed) {
            mz_zip_reader_entry_close(m_impl->reader);
            return fail(ErrorCode::ResourceLimit, QStringLiteral("The archive entry is too large"), normalized);
        }
        data.append(buffer, bytesRead);
    }
    mz_zip_reader_entry_close(m_impl->reader);
    if (bytesRead < 0) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The archive entry could not be read"), normalized);
    }
    return data;
#elif defined(AVERUNIE_HAVE_QZIPREADER)
    const QByteArray data = m_impl->reader->fileData(stored);
    if (static_cast<qint64>(data.size()) > m_impl->limits.maximumEntryUncompressed) {
        return fail(ErrorCode::ResourceLimit, QStringLiteral("The archive entry is too large"), normalized);
    }
    return data;
#else
    Q_UNUSED(stored);
    return fail(ErrorCode::UnsupportedFormat,
                QStringLiteral("ZIP support is not available in this build"));
#endif
}

} // namespace averunie
