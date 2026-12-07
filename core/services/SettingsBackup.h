#pragma once

#include <QString>
#include <QStringList>

#include "core/errors/Result.h"

namespace averunie {

class SettingsService;

/// Exports, restores and resets user preferences.
///
/// Only preference keys are ever written to a backup. Document content,
/// bookmarks, collections, reading history and search index data are not
/// settings and are deliberately out of scope.
class SettingsBackup
{
public:
    /// Version of the JSON layout produced by exportTo().
    static constexpr int kSchemaVersion = 1;

    /// Token the caller has to pass to resetToDefaults() so a reset can never
    /// happen by accident.
    static constexpr const char *kResetConfirmation = "reset-settings";

    struct ImportReport
    {
        int applied = 0;
        QStringList unknownKeys;
    };

    explicit SettingsBackup(SettingsService *settings);

    /// Every preference key that is part of a backup.
    [[nodiscard]] static QStringList knownKeys();
    /// Built-in default for a known key, empty for an unknown one.
    [[nodiscard]] static QString defaultValue(const QString &key);

    /// Writes a human-readable JSON file with schema version, product version
    /// and timestamp.
    Status exportTo(const QString &path) const;

    /// Reads a backup. The whole import is rejected when the JSON is invalid
    /// or the schema version does not match, so a partial file can never
    /// corrupt the stored preferences.
    Result<ImportReport> importFrom(const QString &path);

    /// Restores the built-in default of every known preference. Requires the
    /// exact confirmation token.
    Status resetToDefaults(const QString &confirmation);

private:
    SettingsService *m_settings = nullptr;
};

} // namespace averunie
