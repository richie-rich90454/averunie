#include "SettingsService.h"

#include "storage/database/Database.h"

#include <QDebug>

namespace averunie {

SettingsService::SettingsService(Database *database) : m_database(database) {}

QString SettingsService::stringValue(const QString &key, const QString &defaultValue) const
{
    if (m_database == nullptr || !m_database->isOpen()) {
        return defaultValue;
    }
    return m_database->setting(key, defaultValue);
}

bool SettingsService::boolValue(const QString &key, bool defaultValue) const
{
    const QString value = stringValue(key, defaultValue ? QStringLiteral("true") : QStringLiteral("false"));
    return value == QStringLiteral("true") || value == QStringLiteral("1");
}

int SettingsService::intValue(const QString &key, int defaultValue) const
{
    bool ok = false;
    const int value = stringValue(key).toInt(&ok);
    return ok ? value : defaultValue;
}

double SettingsService::doubleValue(const QString &key, double defaultValue) const
{
    bool ok = false;
    const double value = stringValue(key).toDouble(&ok);
    return ok ? value : defaultValue;
}

void SettingsService::setValue(const QString &key, const QVariant &value)
{
    if (m_database == nullptr || !m_database->isOpen()) {
        return;
    }
    if (auto status = m_database->setSetting(key, value.toString()); !status) {
        qWarning() << "Could not save the setting" << key << ":" << status.error().toString();
    }
}

void SettingsService::remove(const QString &key)
{
    if (m_database == nullptr || !m_database->isOpen()) {
        return;
    }
    if (auto status = m_database->setSetting(key, QString()); !status) {
        qWarning() << "Could not remove the setting" << key << ":" << status.error().toString();
    }
}

} // namespace averunie
