#include "SettingsBackup.h"

#include "SettingsService.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QVariant>

#include <iterator>

namespace averunie {
namespace {

struct PreferenceEntry
{
    const char *key;
    const char *defaultValue;
};

// Single source of truth for what a backup contains. Anything that is not a
// preference (documents, bookmarks, collections, search index) is absent here
// on purpose.
const PreferenceEntry kPreferences[] = {
    {SettingsService::kTheme, "light"},
    {SettingsService::kUiFontSize, ""},
    {SettingsService::kReaderFontFamily, "Noto Sans"},
    {SettingsService::kReaderFontSize, "12"},
    {SettingsService::kReaderLineHeight, ""},
    {SettingsService::kReaderMargin, ""},
    {SettingsService::kReaderTheme, "light"},
    {SettingsService::kOcrLanguage, "eng"},
    {SettingsService::kOcrEngine, "automatic"},
    {SettingsService::kOcrMode, "balanced"},
    {SettingsService::kCompressionPreset, "lossless"},
    {SettingsService::kBatchConcurrency, "1"},
    {SettingsService::kCacheBudgetMb, "128"},
    {SettingsService::kGhostscriptPath, ""},
    {SettingsService::kLibreOfficePath, ""},
};

const PreferenceEntry *findPreference(const QString &key)
{
    for (const PreferenceEntry &entry : kPreferences) {
        if (key == QLatin1String(entry.key)) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace

SettingsBackup::SettingsBackup(SettingsService *settings) : m_settings(settings) {}

QStringList SettingsBackup::knownKeys()
{
    QStringList keys;
    keys.reserve(std::size(kPreferences));
    for (const PreferenceEntry &entry : kPreferences) {
        keys.append(QString::fromLatin1(entry.key));
    }
    return keys;
}

QString SettingsBackup::defaultValue(const QString &key)
{
    const PreferenceEntry *entry = findPreference(key);
    return entry != nullptr ? QString::fromLatin1(entry->defaultValue) : QString();
}

Status SettingsBackup::exportTo(const QString &path) const
{
    if (m_settings == nullptr) {
        return fail(QStringLiteral("Settings are not available"));
    }

    QJsonObject values;
    for (const PreferenceEntry &entry : kPreferences) {
        const QString key = QString::fromLatin1(entry.key);
        const QString value = m_settings->stringValue(key);
        if (!value.isEmpty()) {
            values.insert(key, value);
        }
    }

    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), kSchemaVersion);
    root.insert(QStringLiteral("product"), QStringLiteral("Averunie"));
    root.insert(QStringLiteral("productVersion"),
                QCoreApplication::applicationVersion().isEmpty()
                    ? QStringLiteral("unknown")
                    : QCoreApplication::applicationVersion());
    root.insert(QStringLiteral("exportedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    root.insert(QStringLiteral("settings"), values);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(ErrorCode::PermissionDenied, QStringLiteral("Could not open the settings file for writing"),
                    file.errorString());
    }
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(data) != data.size()) {
        return fail(QStringLiteral("Could not write the settings file"), file.errorString());
    }
    return {};
}

Result<SettingsBackup::ImportReport> SettingsBackup::importFrom(const QString &path)
{
    if (m_settings == nullptr) {
        return fail(QStringLiteral("Settings are not available"));
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("Could not open the settings file"),
                    file.errorString());
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The settings file is not valid JSON"),
                    parseError.errorString());
    }
    if (!document.isObject()) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The settings file has an unexpected layout"));
    }

    const QJsonObject root = document.object();
    const QJsonValue schemaVersion = root.value(QStringLiteral("schemaVersion"));
    if (!schemaVersion.isDouble() || schemaVersion.toInt() != kSchemaVersion) {
        return fail(ErrorCode::UnsupportedFormat, QStringLiteral("Unsupported settings schema version"),
                    QStringLiteral("This file was written for schema %1, but %2 is supported")
                        .arg(schemaVersion.toVariant().toString())
                        .arg(kSchemaVersion));
    }

    const QJsonValue settingsValue = root.value(QStringLiteral("settings"));
    if (!settingsValue.isObject()) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The settings file has an unexpected layout"));
    }

    ImportReport report;
    const QJsonObject values = settingsValue.toObject();
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        // Unknown keys are preserved because the schema version matched; a
        // file from a different schema is rejected above, before any write.
        m_settings->setValue(it.key(), it.value().toVariant());
        if (findPreference(it.key()) != nullptr) {
            ++report.applied;
        } else {
            report.unknownKeys.append(it.key());
        }
    }
    return report;
}

Status SettingsBackup::resetToDefaults(const QString &confirmation)
{
    if (confirmation != QLatin1String(kResetConfirmation)) {
        return fail(QStringLiteral("Settings were not reset"),
                    QStringLiteral("The confirmation token does not match"));
    }
    if (m_settings == nullptr) {
        return fail(QStringLiteral("Settings are not available"));
    }

    for (const PreferenceEntry &entry : kPreferences) {
        m_settings->setValue(QString::fromLatin1(entry.key),
                             QString::fromLatin1(entry.defaultValue));
    }
    return {};
}

} // namespace averunie
