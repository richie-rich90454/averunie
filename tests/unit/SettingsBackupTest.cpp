#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include "../support/TestDatabase.h"
#include "core/services/SettingsBackup.h"
#include "core/services/SettingsService.h"

using namespace averunie;
using namespace averunie::test;

namespace {

void writeFile(const QString &path, const QByteArray &content)
{
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    ASSERT_EQ(file.write(content), content.size());
}

QJsonObject readBackup(const QString &path)
{
    QFile file(path);
    EXPECT_TRUE(file.open(QIODevice::ReadOnly));
    return QJsonDocument::fromJson(file.readAll()).object();
}

QJsonObject backupDocument(const QJsonObject &settings, int schemaVersion = SettingsBackup::kSchemaVersion)
{
    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), schemaVersion);
    root.insert(QStringLiteral("settings"), settings);
    return root;
}

} // namespace

TEST_F(TestDatabase, SettingsBackupRoundTrip)
{
    SettingsService settings(m_database.get());
    settings.setValue(SettingsService::kTheme, QStringLiteral("dark"));
    settings.setValue(SettingsService::kReaderFontSize, 18);
    settings.setValue(SettingsService::kGhostscriptPath, QStringLiteral("C:/tools/gs.exe"));

    SettingsBackup backup(&settings);
    const QString path = filePath(QStringLiteral("backup.json"));
    const Status exported = backup.exportTo(path);
    ASSERT_TRUE(exported) << statusMessage(exported);

    const QJsonObject root = readBackup(path);
    EXPECT_EQ(root.value(QStringLiteral("schemaVersion")).toInt(), SettingsBackup::kSchemaVersion);
    EXPECT_TRUE(root.contains(QStringLiteral("productVersion")));
    EXPECT_TRUE(root.contains(QStringLiteral("exportedAt")));

    settings.setValue(SettingsService::kTheme, QStringLiteral("light"));
    settings.setValue(SettingsService::kReaderFontSize, 9);
    settings.setValue(SettingsService::kGhostscriptPath, QString());

    const Result<SettingsBackup::ImportReport> imported = backup.importFrom(path);
    ASSERT_TRUE(imported) << imported.error().toString().toStdString();
    EXPECT_EQ(imported->applied, 3);
    EXPECT_TRUE(imported->unknownKeys.isEmpty());
    EXPECT_EQ(settings.stringValue(SettingsService::kTheme), QStringLiteral("dark"));
    EXPECT_EQ(settings.intValue(SettingsService::kReaderFontSize), 18);
    EXPECT_EQ(settings.stringValue(SettingsService::kGhostscriptPath), QStringLiteral("C:/tools/gs.exe"));
}

TEST_F(TestDatabase, SettingsBackupReportsAndPreservesUnknownKeys)
{
    SettingsService settings(m_database.get());

    const QJsonObject values{
        {QStringLiteral("appearance/theme"), QStringLiteral("dark")},
        {QStringLiteral("future/experimental"), QStringLiteral("kept")},
    };
    const QString path = filePath(QStringLiteral("unknown.json"));
    writeFile(path, QJsonDocument(backupDocument(values)).toJson());

    SettingsBackup backup(&settings);
    const Result<SettingsBackup::ImportReport> imported = backup.importFrom(path);
    ASSERT_TRUE(imported) << imported.error().toString().toStdString();

    EXPECT_EQ(imported->applied, 1);
    ASSERT_EQ(imported->unknownKeys.size(), 1);
    EXPECT_EQ(imported->unknownKeys.first(), QStringLiteral("future/experimental"));
    EXPECT_EQ(settings.stringValue(SettingsService::kTheme), QStringLiteral("dark"));
    EXPECT_EQ(m_database->setting(QStringLiteral("future/experimental")), QStringLiteral("kept"));
}

TEST_F(TestDatabase, SettingsBackupRejectsInvalidJson)
{
    SettingsService settings(m_database.get());
    SettingsBackup backup(&settings);

    const QString path = filePath(QStringLiteral("broken.json"));
    writeFile(path, QByteArrayLiteral("{ this is not json"));

    const Result<SettingsBackup::ImportReport> imported = backup.importFrom(path);
    ASSERT_FALSE(imported);
    EXPECT_EQ(imported.error().code, ErrorCode::InvalidDocument);
}

TEST_F(TestDatabase, SettingsBackupRejectsSchemaMismatch)
{
    SettingsService settings(m_database.get());
    settings.setValue(SettingsService::kTheme, QStringLiteral("light"));

    const QJsonObject values{{QStringLiteral("appearance/theme"), QStringLiteral("dark")}};
    const QString path = filePath(QStringLiteral("future.json"));
    writeFile(path, QJsonDocument(backupDocument(values, SettingsBackup::kSchemaVersion + 1)).toJson());

    SettingsBackup backup(&settings);
    const Result<SettingsBackup::ImportReport> imported = backup.importFrom(path);
    ASSERT_FALSE(imported);
    EXPECT_EQ(imported.error().code, ErrorCode::UnsupportedFormat);
    EXPECT_EQ(settings.stringValue(SettingsService::kTheme), QStringLiteral("light"));
}

TEST_F(TestDatabase, SettingsBackupResetRequiresToken)
{
    SettingsService settings(m_database.get());
    settings.setValue(SettingsService::kTheme, QStringLiteral("dark"));
    settings.setValue(SettingsService::kBatchConcurrency, 8);

    SettingsBackup backup(&settings);

    const Status rejected = backup.resetToDefaults(QStringLiteral("wrong"));
    ASSERT_FALSE(rejected);
    EXPECT_EQ(settings.stringValue(SettingsService::kTheme), QStringLiteral("dark"));

    const Status reset = backup.resetToDefaults(SettingsBackup::kResetConfirmation);
    ASSERT_TRUE(reset) << statusMessage(reset);
    EXPECT_EQ(settings.stringValue(SettingsService::kTheme), QStringLiteral("light"));
    EXPECT_EQ(settings.intValue(SettingsService::kBatchConcurrency), 1);
    EXPECT_EQ(settings.stringValue(SettingsService::kReaderFontFamily), QStringLiteral("Noto Sans"));
}

TEST_F(TestDatabase, SettingsBackupHandlesEmptySettings)
{
    SettingsService settings(m_database.get());
    SettingsBackup backup(&settings);

    const QString path = filePath(QStringLiteral("empty.json"));
    const Status exported = backup.exportTo(path);
    ASSERT_TRUE(exported) << statusMessage(exported);

    const QJsonObject root = readBackup(path);
    ASSERT_TRUE(root.value(QStringLiteral("settings")).isObject());
    EXPECT_TRUE(root.value(QStringLiteral("settings")).toObject().isEmpty());

    const Result<SettingsBackup::ImportReport> imported = backup.importFrom(path);
    ASSERT_TRUE(imported) << imported.error().toString().toStdString();
    EXPECT_EQ(imported->applied, 0);
    EXPECT_TRUE(imported->unknownKeys.isEmpty());
}

TEST_F(TestDatabase, SettingsBackupOmitsNonPreferenceData)
{
    SettingsService settings(m_database.get());
    BookmarkRecord bookmark;
    bookmark.documentPath = QStringLiteral("C:/documents/private.pdf");
    bookmark.label = QStringLiteral("Secret bookmark");
    bookmark.pageIndex = 3;
    ASSERT_TRUE(m_database->addBookmark(bookmark));

    SettingsBackup backup(&settings);
    const QString path = filePath(QStringLiteral("preferences-only.json"));
    ASSERT_TRUE(backup.exportTo(path));

    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const QString content = QString::fromUtf8(file.readAll());
    EXPECT_FALSE(content.contains(QStringLiteral("private.pdf")));
    EXPECT_FALSE(content.contains(QStringLiteral("Secret bookmark")));
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
