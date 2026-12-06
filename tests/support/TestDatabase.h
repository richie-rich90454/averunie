#pragma once

#include <gtest/gtest.h>

#include <QString>
#include <QTemporaryDir>

#include <memory>
#include <string>

#include "core/errors/Result.h"
#include "storage/database/Database.h"

namespace averunie::test {

/// Formats a Status for assertion messages.
inline std::string statusMessage(const Status &status)
{
    return status ? std::string() : status.error().toString().toStdString();
}

/// GoogleTest fixture that owns a temporary directory and an open Database.
///
/// Each test gets its own database file. QTemporaryDir removes the directory,
/// the database and any SQLite side files when the test ends.
class TestDatabase : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_directory.isValid());
        m_databasePath = m_directory.filePath(QStringLiteral("averunie.db"));
        m_database = std::make_unique<Database>(m_databasePath);
        const Status status = m_database->open();
        ASSERT_TRUE(status.has_value()) << statusMessage(status);
    }

    void TearDown() override { m_database.reset(); }

    [[nodiscard]] QString filePath(const QString &name) const { return m_directory.filePath(name); }
    [[nodiscard]] QString databasePath() const { return m_databasePath; }

    QTemporaryDir m_directory;
    QString m_databasePath;
    std::unique_ptr<Database> m_database;
};

} // namespace averunie::test
