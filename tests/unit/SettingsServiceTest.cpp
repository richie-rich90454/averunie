#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QSet>
#include <QString>
#include <QVariant>

#include <array>

#include "../support/TestDatabase.h"
#include "core/services/SettingsService.h"

using namespace averunie;
using namespace averunie::test;

TEST_F(TestDatabase, SettingsServiceAppliesTypeFallbacks)
{
    SettingsService settings(m_database.get());

    EXPECT_EQ(settings.stringValue(QStringLiteral("missing")), QString());
    EXPECT_EQ(settings.stringValue(QStringLiteral("missing"), QStringLiteral("fallback")), QStringLiteral("fallback"));

    EXPECT_FALSE(settings.boolValue(QStringLiteral("missing")));
    EXPECT_TRUE(settings.boolValue(QStringLiteral("missing"), true));

    EXPECT_EQ(settings.intValue(QStringLiteral("missing"), 42), 42);
    EXPECT_DOUBLE_EQ(settings.doubleValue(QStringLiteral("missing"), 2.5), 2.5);
}

TEST_F(TestDatabase, SettingsServiceConvertsStoredValues)
{
    SettingsService settings(m_database.get());

    settings.setValue(QStringLiteral("text"), QStringLiteral("hello"));
    EXPECT_EQ(settings.stringValue(QStringLiteral("text")), QStringLiteral("hello"));

    settings.setValue(QStringLiteral("flag/true"), true);
    settings.setValue(QStringLiteral("flag/one"), QStringLiteral("1"));
    settings.setValue(QStringLiteral("flag/false"), false);
    settings.setValue(QStringLiteral("flag/zero"), QStringLiteral("0"));
    settings.setValue(QStringLiteral("flag/garbage"), QStringLiteral("yes"));
    EXPECT_TRUE(settings.boolValue(QStringLiteral("flag/true")));
    EXPECT_TRUE(settings.boolValue(QStringLiteral("flag/one")));
    EXPECT_FALSE(settings.boolValue(QStringLiteral("flag/false")));
    EXPECT_FALSE(settings.boolValue(QStringLiteral("flag/zero")));
    EXPECT_FALSE(settings.boolValue(QStringLiteral("flag/garbage")));

    settings.setValue(QStringLiteral("number/int"), 7);
    settings.setValue(QStringLiteral("number/invalid-int"), QStringLiteral("seven"));
    EXPECT_EQ(settings.intValue(QStringLiteral("number/int")), 7);
    EXPECT_EQ(settings.intValue(QStringLiteral("number/invalid-int"), -1), -1);

    settings.setValue(QStringLiteral("number/double"), 3.25);
    settings.setValue(QStringLiteral("number/invalid-double"), QStringLiteral("not-a-number"));
    EXPECT_DOUBLE_EQ(settings.doubleValue(QStringLiteral("number/double")), 3.25);
    EXPECT_DOUBLE_EQ(settings.doubleValue(QStringLiteral("number/invalid-double"), 1.5), 1.5);
}

TEST_F(TestDatabase, SettingsServicePersistsThroughDatabase)
{
    SettingsService settings(m_database.get());
    settings.setValue(SettingsService::kTheme, QStringLiteral("dark"));
    settings.setValue(SettingsService::kUiFontSize, 14);

    EXPECT_EQ(m_database->setting(SettingsService::kTheme), QStringLiteral("dark"));
    EXPECT_EQ(m_database->setting(SettingsService::kUiFontSize), QStringLiteral("14"));

    // A new service instance reads the same values back from SQLite.
    SettingsService reloaded(m_database.get());
    EXPECT_EQ(reloaded.stringValue(SettingsService::kTheme), QStringLiteral("dark"));
    EXPECT_EQ(reloaded.intValue(SettingsService::kUiFontSize), 14);
}

TEST_F(TestDatabase, SettingsServiceRemoveClearsValue)
{
    SettingsService settings(m_database.get());
    settings.setValue(QStringLiteral("key"), QStringLiteral("value"));
    ASSERT_EQ(settings.stringValue(QStringLiteral("key")), QStringLiteral("value"));

    settings.remove(QStringLiteral("key"));
    // remove stores an empty string, so the key no longer has a usable value.
    EXPECT_EQ(settings.stringValue(QStringLiteral("key"), QStringLiteral("fallback")), QString());
    EXPECT_FALSE(settings.boolValue(QStringLiteral("key")));
    EXPECT_EQ(settings.intValue(QStringLiteral("key"), 5), 5);
}

TEST_F(TestDatabase, SettingsServiceWellKnownKeysAreUniqueAndUsable)
{
    const std::array<const char *, 15> keys{
        SettingsService::kTheme,          SettingsService::kUiFontSize,
        SettingsService::kReaderFontFamily, SettingsService::kReaderFontSize,
        SettingsService::kReaderLineHeight, SettingsService::kReaderMargin,
        SettingsService::kReaderTheme,    SettingsService::kOcrLanguage,
        SettingsService::kOcrEngine,      SettingsService::kOcrMode,
        SettingsService::kCompressionPreset, SettingsService::kBatchConcurrency,
        SettingsService::kCacheBudgetMb,  SettingsService::kGhostscriptPath,
        SettingsService::kLibreOfficePath,
    };

    SettingsService settings(m_database.get());
    QSet<QString> unique;
    for (const char *key : keys) {
        const QString name = QString::fromUtf8(key);
        EXPECT_FALSE(name.isEmpty());
        EXPECT_FALSE(unique.contains(name)) << name.toStdString();
        unique.insert(name);
        settings.setValue(name, name);
    }
    EXPECT_EQ(unique.size(), static_cast<int>(keys.size()));

    for (const char *key : keys) {
        const QString name = QString::fromUtf8(key);
        EXPECT_EQ(settings.stringValue(name), name);
    }
}

TEST_F(TestDatabase, SettingsServiceIgnoresClosedDatabase)
{
    Database closed(filePath(QStringLiteral("closed.db")));
    SettingsService settings(&closed);

    EXPECT_EQ(settings.stringValue(QStringLiteral("key"), QStringLiteral("fallback")), QStringLiteral("fallback"));
    EXPECT_TRUE(settings.boolValue(QStringLiteral("key"), true));
    settings.setValue(QStringLiteral("key"), QStringLiteral("value"));
    settings.remove(QStringLiteral("key"));
    EXPECT_FALSE(closed.isOpen());
}

TEST(SettingsServiceTest, HandlesMissingDatabase)
{
    SettingsService settings(nullptr);

    EXPECT_EQ(settings.stringValue(QStringLiteral("key"), QStringLiteral("fallback")), QStringLiteral("fallback"));
    EXPECT_TRUE(settings.boolValue(QStringLiteral("key"), true));
    EXPECT_EQ(settings.intValue(QStringLiteral("key"), 3), 3);
    EXPECT_DOUBLE_EQ(settings.doubleValue(QStringLiteral("key"), 4.5), 4.5);

    settings.setValue(QStringLiteral("key"), QStringLiteral("value"));
    settings.remove(QStringLiteral("key"));
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
