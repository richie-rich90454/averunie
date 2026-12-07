#include "LanguagePacks.h"

#include "storage/filesystem/AppPaths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QtEndian>

namespace averunie {
namespace {

// Tesseract's traineddata container begins with a little-endian entry count
// followed by one int64 offset per entry (-1 for an absent component). Files
// written on a big-endian host are byte-swapped, which Tesseract detects by
// the count being implausibly large.
constexpr quint32 kMaxTessdataEntries = 64;
constexpr qint64 kEntryCountSize = 4;
constexpr qint64 kEntryOffsetSize = 8;
constexpr qint64 kMinimumSize = kEntryCountSize + kEntryOffsetSize;

bool readExact(QFile &file, qint64 offset, char *buffer, qint64 size)
{
    return file.seek(offset) && file.read(buffer, size) == size;
}

Result<QString> invalid(const QString &detail)
{
    return fail(ErrorCode::InvalidDocument,
                QStringLiteral("The language data file is not usable."), detail);
}

Result<QString> truncated(const QString &path, qint64 size)
{
    return invalid(QStringLiteral("%1 is truncated (%2 bytes).").arg(QFileInfo(path).fileName())
                       .arg(size));
}

} // namespace

QStringList LanguagePacks::priorityLanguageCodes()
{
    return {
        QStringLiteral("eng"),
        QStringLiteral("chi_sim"),
        QStringLiteral("chi_tra"),
        QStringLiteral("spa"),
        QStringLiteral("fra"),
        QStringLiteral("deu"),
        QStringLiteral("jpn"),
        QStringLiteral("kor"),
    };
}

QString LanguagePacks::displayName(const QString &code)
{
    static const QMap<QString, QString> names = {
        {QStringLiteral("eng"), QStringLiteral("English")},
        {QStringLiteral("chi_sim"), QStringLiteral("Simplified Chinese")},
        {QStringLiteral("chi_tra"), QStringLiteral("Traditional Chinese")},
        {QStringLiteral("spa"), QStringLiteral("Spanish")},
        {QStringLiteral("fra"), QStringLiteral("French")},
        {QStringLiteral("deu"), QStringLiteral("German")},
        {QStringLiteral("jpn"), QStringLiteral("Japanese")},
        {QStringLiteral("kor"), QStringLiteral("Korean")},
    };
    return names.value(code, code);
}

QStringList LanguagePacks::searchDirectories(const QStringList &extraDirectories)
{
    QStringList directories;
    const QString modelDirectory = AppPaths::modelDirectory();
    if (!modelDirectory.isEmpty()) {
        directories.append(QDir(modelDirectory).filePath(QStringLiteral("tesseract")));
    }
    for (const QString &directory : extraDirectories) {
        if (!directory.isEmpty() && !directories.contains(directory)) {
            directories.append(directory);
        }
    }
    return directories;
}

QVector<LanguagePack> LanguagePacks::discover(const QStringList &directories)
{
    QMap<QString, LanguagePack> found;
    for (const QString &directory : directories) {
        if (directory.isEmpty()) {
            continue;
        }
        const QDir tessdataDirectory(directory);
        if (!tessdataDirectory.exists()) {
            continue;
        }
        const QFileInfoList entries = tessdataDirectory.entryInfoList(
            {QStringLiteral("*.traineddata")}, QDir::Files, QDir::Name);
        for (const QFileInfo &entry : entries) {
            const QString code = entry.completeBaseName();
            if (code.isEmpty() || found.contains(code)) {
                continue;
            }
            LanguagePack pack;
            pack.code = code;
            pack.displayName = displayName(code);
            pack.filePath = entry.absoluteFilePath();
            pack.fileSize = entry.size();
            pack.present = true;
            found.insert(code, pack);
        }
    }

    QVector<LanguagePack> packs;
    packs.reserve(found.size() + priorityLanguageCodes().size());
    for (const QString &code : priorityLanguageCodes()) {
        if (found.contains(code)) {
            packs.append(found.take(code));
        } else {
            LanguagePack missing;
            missing.code = code;
            missing.displayName = displayName(code);
            packs.append(missing);
        }
    }
    for (auto it = found.cbegin(); it != found.cend(); ++it) {
        packs.append(it.value());
    }
    return packs;
}

QVector<LanguagePack> LanguagePacks::discoverInstalled(const QStringList &extraDirectories)
{
    return discover(searchDirectories(extraDirectories));
}

Result<QString> LanguagePacks::validateFile(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        return fail(ErrorCode::FileNotFound,
                    QStringLiteral("The language data file was not found."), path);
    }
    if (info.suffix().compare(QStringLiteral("traineddata"), Qt::CaseInsensitive) != 0) {
        return fail(ErrorCode::UnsupportedFormat,
                    QStringLiteral("The file is not a Tesseract traineddata file."),
                    info.fileName());
    }
    const QString code = info.completeBaseName();
    if (code.isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The language data file has no language code."),
                    info.fileName());
    }

    const qint64 size = info.size();
    if (size < kMinimumSize) {
        return truncated(path, size);
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("The language data file could not be opened."),
                    file.errorString());
    }

    char countBytes[kEntryCountSize];
    if (!readExact(file, 0, countBytes, kEntryCountSize)) {
        return truncated(path, size);
    }
    quint32 entries = qFromLittleEndian<quint32>(countBytes);
    bool swapped = false;
    if (entries > kMaxTessdataEntries) {
        entries = qFromBigEndian<quint32>(countBytes);
        swapped = true;
    }
    if (entries == 0 || entries > kMaxTessdataEntries) {
        return invalid(QStringLiteral("%1 has an unknown header.").arg(info.fileName()));
    }

    const qint64 headerSize = kEntryCountSize + static_cast<qint64>(entries) * kEntryOffsetSize;
    if (size < headerSize) {
        return truncated(path, size);
    }

    qint64 previousOffset = -1;
    bool hasComponent = false;
    for (quint32 index = 0; index < entries; ++index) {
        char offsetBytes[kEntryOffsetSize];
        if (!readExact(file, kEntryCountSize + static_cast<qint64>(index) * kEntryOffsetSize,
                       offsetBytes, kEntryOffsetSize)) {
            return truncated(path, size);
        }
        const qint64 offset = swapped
            ? qFromBigEndian<qint64>(offsetBytes)
            : qFromLittleEndian<qint64>(offsetBytes);
        if (offset < 0) {
            continue; // -1 marks an absent component.
        }
        if (offset < headerSize || offset >= size) {
            return truncated(path, size);
        }
        if (hasComponent && offset <= previousOffset) {
            return invalid(QStringLiteral("%1 has an invalid component table.")
                               .arg(info.fileName()));
        }
        previousOffset = offset;
        hasComponent = true;
    }
    if (!hasComponent) {
        return invalid(QStringLiteral("%1 contains no components.").arg(info.fileName()));
    }

    return code;
}

Result<QString> LanguagePacks::importFile(const QString &sourcePath, bool overwrite)
{
    const Result<QString> validation = validateFile(sourcePath);
    if (!validation) {
        return std::unexpected(validation.error());
    }
    const QString code = *validation;

    const QString modelDirectory = AppPaths::modelDirectory();
    if (modelDirectory.isEmpty()) {
        return fail(ErrorCode::General,
                    QStringLiteral("The model directory is not available."));
    }
    const QString targetDirectory = QDir(modelDirectory).filePath(QStringLiteral("tesseract"));
    if (!QDir().mkpath(targetDirectory)) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("The language data directory could not be created."),
                    targetDirectory);
    }

    const QString targetPath =
        QDir(targetDirectory).filePath(code + QStringLiteral(".traineddata"));
    if (QFileInfo::exists(targetPath)
        && QFileInfo(targetPath).canonicalFilePath() == QFileInfo(sourcePath).canonicalFilePath()) {
        return targetPath;
    }
    if (QFileInfo::exists(targetPath)) {
        if (!overwrite) {
            return fail(ErrorCode::General,
                        QStringLiteral("That language is already installed."), targetPath);
        }
        if (!QFile::remove(targetPath)) {
            return fail(ErrorCode::PermissionDenied,
                        QStringLiteral("The installed language data could not be replaced."),
                        targetPath);
        }
    }
    if (!QFile::copy(sourcePath, targetPath)) {
        return fail(ErrorCode::General,
                    QStringLiteral("The language data file could not be copied."), targetPath);
    }
    return targetPath;
}

bool LanguagePacks::tesseractCompiledIn()
{
#ifdef AVERUNIE_HAVE_TESSERACT
    return true;
#else
    return false;
#endif
}

QStringList LanguagePacks::usableLanguages(const QVector<LanguagePack> &packs,
                                           bool engineCompiledIn)
{
    QStringList languages;
    if (!engineCompiledIn) {
        return languages;
    }
    for (const LanguagePack &pack : packs) {
        if (pack.present && !pack.code.isEmpty() && !languages.contains(pack.code)) {
            languages.append(pack.code);
        }
    }
    return languages;
}

QStringList LanguagePacks::usableLanguages(const QVector<LanguagePack> &packs)
{
    return usableLanguages(packs, tesseractCompiledIn());
}

QStringList LanguagePacks::usableLanguages(const QStringList &extraDirectories)
{
    return usableLanguages(discoverInstalled(extraDirectories));
}

QString LanguagePacks::unavailableReason(const QVector<LanguagePack> &packs,
                                         bool engineCompiledIn)
{
    if (!engineCompiledIn) {
        return QStringLiteral("This build was compiled without the Tesseract OCR engine, "
                              "so no OCR languages are available.");
    }
    if (usableLanguages(packs, true).isEmpty()) {
        return QStringLiteral("No Tesseract language data is installed. "
                              "Import a .traineddata file to enable OCR.");
    }
    return {};
}

QString LanguagePacks::unavailableReason(const QVector<LanguagePack> &packs)
{
    return unavailableReason(packs, tesseractCompiledIn());
}

} // namespace averunie
