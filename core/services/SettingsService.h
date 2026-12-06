#pragma once

#include <QString>
#include <QVariant>

namespace averunie {

class Database;

/// Typed access to user preferences stored in the application database.
///
/// Only settings that have a real implementation are exposed. Values are
/// cached in memory and written through to SQLite immediately.
class SettingsService
{
public:
    explicit SettingsService(Database *database);

    [[nodiscard]] QString stringValue(const QString &key, const QString &defaultValue = {}) const;
    [[nodiscard]] bool boolValue(const QString &key, bool defaultValue = false) const;
    [[nodiscard]] int intValue(const QString &key, int defaultValue = 0) const;
    [[nodiscard]] double doubleValue(const QString &key, double defaultValue = 0.0) const;

    void setValue(const QString &key, const QVariant &value);
    void remove(const QString &key);

    // Well-known keys.
    static constexpr const char *kTheme = "appearance/theme";
    static constexpr const char *kUiFontSize = "appearance/fontSize";
    static constexpr const char *kReaderFontFamily = "reader/fontFamily";
    static constexpr const char *kReaderFontSize = "reader/fontSize";
    static constexpr const char *kReaderLineHeight = "reader/lineHeight";
    static constexpr const char *kReaderMargin = "reader/margin";
    static constexpr const char *kReaderTheme = "reader/theme";
    static constexpr const char *kOcrLanguage = "ocr/language";
    static constexpr const char *kOcrEngine = "ocr/engine";
    static constexpr const char *kOcrMode = "ocr/mode";
    static constexpr const char *kCompressionPreset = "pdf/compressionPreset";
    static constexpr const char *kBatchConcurrency = "batch/concurrency";
    static constexpr const char *kCacheBudgetMb = "performance/cacheBudgetMb";
    static constexpr const char *kGhostscriptPath = "integrations/ghostscriptPath";
    static constexpr const char *kLibreOfficePath = "integrations/libreOfficePath";

private:
    Database *m_database;
};

} // namespace averunie
