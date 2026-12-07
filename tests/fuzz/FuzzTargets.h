#pragma once

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstddef>
#include <cstdint>

#include "document/detection/FormatDetector.h"
#include "formats/archive/ZipArchive.h"
#include "formats/office/OfficePackage.h"
#include "formats/text/TextAdapter.h"

namespace averunie::fuzz {

/// Inputs larger than this are ignored so a fuzzer cannot make a single run
/// allocate an unbounded amount of memory.
inline constexpr std::size_t kMaximumInput = 4u * 1024u * 1024u;

inline bool writeFile(const QString &path, const std::uint8_t *data, std::size_t size)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(reinterpret_cast<const char *>(data), static_cast<qint64>(size))
        == static_cast<qint64>(size);
}

/// Opens the input as a ZIP package with tight limits and reads every safe
/// entry. Nothing is ever extracted to disk outside the temporary directory.
inline int zip(const std::uint8_t *data, std::size_t size)
{
    if (size > kMaximumInput) {
        return 0;
    }
    QTemporaryDir workspace;
    if (!workspace.isValid()) {
        return 0;
    }
    const QString path = workspace.filePath(QStringLiteral("input.zip"));
    if (!writeFile(path, data, size)) {
        return 0;
    }

    ZipLimits limits;
    limits.maximumEntries = 256;
    limits.maximumEntryUncompressed = 1024 * 1024;
    limits.maximumTotalUncompressed = 4 * 1024 * 1024;

    ZipArchive archive;
    if (archive.open(path, limits)) {
        for (const QString &name : archive.entryNames()) {
            (void)archive.read(name);
        }
    }
    return 0;
}

/// Parses the input with the secure XML reader. External entities are never
/// fetched and every entity declaration is rejected by the reader.
inline int xml(const std::uint8_t *data, std::size_t size)
{
    if (size > kMaximumInput) {
        return 0;
    }
    XmlLimits limits;
    limits.maximumBytes = 1024 * 1024;
    limits.maximumDepth = 128;

    SecureXmlReader reader(QByteArray(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size)),
                           limits);
    qint64 consumed = 0;
    while (reader.readNext()) {
        consumed += reader.stream().text().size();
        if (consumed > limits.maximumBytes * 4) {
            break;
        }
    }
    return 0;
}

/// Runs magic-byte and extension detection on the input.
inline int detect(const std::uint8_t *data, std::size_t size)
{
    if (size > kMaximumInput) {
        return 0;
    }
    const QByteArray header(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
    (void)FormatDetector::detect(QStringLiteral("input.bin"), header);
    return 0;
}

/// Decodes the input through the text adapter. The file lives only inside a
/// temporary directory.
inline int text(const std::uint8_t *data, std::size_t size)
{
    if (size > kMaximumInput) {
        return 0;
    }
    QTemporaryDir workspace;
    if (!workspace.isValid()) {
        return 0;
    }
    const QString path = workspace.filePath(QStringLiteral("input.txt"));
    if (!writeFile(path, data, size)) {
        return 0;
    }
    TextAdapter adapter;
    (void)adapter.load(path, {});
    return 0;
}

} // namespace averunie::fuzz

/// Each libFuzzer target is the same translation unit compiled with
/// -DAVERUNIE_FUZZ_ENTRY=averunie::fuzz::<target>.
#if defined(AVERUNIE_FUZZ_ENTRY)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    return AVERUNIE_FUZZ_ENTRY(data, size);
}
#endif
