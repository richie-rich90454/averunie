#include "MappedFile.h"

namespace averunie {

MappedFile::~MappedFile()
{
    close();
}

Status MappedFile::open(const QString &path, const MappedFileLimits &limits)
{
    close();

    m_file.setFileName(path);
    if (!m_file.open(QIODevice::ReadOnly)) {
        m_errorString = m_file.errorString();
        return fail(ErrorCode::FileNotFound, QStringLiteral("Could not open the file"),
                    QStringLiteral("%1: %2").arg(path, m_errorString));
    }

    m_size = m_file.size();
    if (m_size < 0) {
        m_errorString = m_file.errorString();
        m_file.close();
        m_size = 0;
        return fail(QStringLiteral("Could not determine the file size"), path);
    }
    if (m_size > limits.maximumMappedBytes) {
        m_errorString = QStringLiteral("The file is larger than the %1 byte limit")
                            .arg(limits.maximumMappedBytes);
        m_file.close();
        m_size = 0;
        return fail(ErrorCode::ResourceLimit, QStringLiteral("The file is too large"),
                    m_errorString);
    }

    if (m_size >= limits.minimumMappedBytes) {
        m_data = m_file.map(0, m_size, QFileDevice::MapPrivateOption);
    }
    if (m_data) {
        m_mode = Mode::MemoryMapped;
        m_open = true;
        return {};
    }

    // Fallback for empty files, small files, and mappings the platform refused.
    m_buffer = m_file.readAll();
    if (m_buffer.size() != m_size) {
        m_errorString = m_file.errorString();
        m_file.close();
        m_buffer.clear();
        m_size = 0;
        return fail(QStringLiteral("Could not read the file"),
                    QStringLiteral("%1: %2").arg(path, m_errorString));
    }
    m_file.close();
    m_mode = Mode::ReadIntoMemory;
    m_open = true;
    return {};
}

void MappedFile::close()
{
    if (m_data) {
        m_file.unmap(m_data);
        m_data = nullptr;
    }
    if (m_file.isOpen()) {
        m_file.close();
    }
    m_buffer.clear();
    m_size = 0;
    m_mode = Mode::ReadIntoMemory;
    m_open = false;
    m_errorString.clear();
}

QByteArrayView MappedFile::bytes() const
{
    if (m_mode == Mode::MemoryMapped) {
        return QByteArrayView(reinterpret_cast<const char *>(m_data), static_cast<qsizetype>(m_size));
    }
    return QByteArrayView(m_buffer);
}

} // namespace averunie
