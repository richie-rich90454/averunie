#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include "core/errors/Result.h"

namespace averunie {

/// One Tesseract language pack on disk, or a priority language that is
/// missing from this installation.
struct LanguagePack
{
    QString code;          ///< Tesseract code, for example "eng" or "chi_sim".
    QString displayName;   ///< Human-readable name, for example "English".
    QString filePath;      ///< Absolute path when present.
    qint64 fileSize = 0;   ///< Bytes on disk, 0 when missing.
    bool present = false;
};

/// Discovers and imports offline Tesseract traineddata files.
///
/// Nothing is ever downloaded or installed automatically: packs are only
/// found on disk or copied from a file the user explicitly selected.
class LanguagePacks
{
public:
    LanguagePacks() = delete;

    /// Priority languages from PLAN.md 14.3, in display order.
    [[nodiscard]] static QStringList priorityLanguageCodes();
    [[nodiscard]] static QString displayName(const QString &code);

    /// modelDirectory()/tesseract first, then the extra directories.
    [[nodiscard]] static QStringList searchDirectories(
        const QStringList &extraDirectories = {});

    /// Scans the given directories for *.traineddata files. Missing priority
    /// languages are still reported, with present == false. On duplicate
    /// codes the first directory wins.
    [[nodiscard]] static QVector<LanguagePack> discover(const QStringList &directories);
    [[nodiscard]] static QVector<LanguagePack> discoverInstalled(
        const QStringList &extraDirectories = {});

    /// Validates a traineddata header. On success the value is the language
    /// code taken from the file name.
    [[nodiscard]] static Result<QString> validateFile(const QString &path);

    /// Validates sourcePath and copies it to
    /// modelDirectory()/tesseract/<code>.traineddata. Returns the destination.
    /// An existing file is only replaced when overwrite is true.
    [[nodiscard]] static Result<QString> importFile(const QString &sourcePath,
                                                   bool overwrite = false);

    /// Whether this build contains the Tesseract OCR engine.
    [[nodiscard]] static bool tesseractCompiledIn();

    /// Discovered languages the OCR engine can actually use: present packs
    /// intersected with what was compiled into this build.
    [[nodiscard]] static QStringList usableLanguages(const QVector<LanguagePack> &packs);
    [[nodiscard]] static QStringList usableLanguages(const QVector<LanguagePack> &packs,
                                                     bool engineCompiledIn);
    [[nodiscard]] static QStringList usableLanguages(
        const QStringList &extraDirectories = {});

    /// Empty while at least one language is usable, otherwise an honest
    /// explanation of why OCR has no language to work with.
    [[nodiscard]] static QString unavailableReason(const QVector<LanguagePack> &packs);
    [[nodiscard]] static QString unavailableReason(const QVector<LanguagePack> &packs,
                                                   bool engineCompiledIn);
};

} // namespace averunie
