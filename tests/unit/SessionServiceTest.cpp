#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "../support/TestDatabase.h"
#include "core/services/SessionService.h"
#include "core/services/SettingsService.h"

using namespace averunie;
using namespace averunie::test;

namespace {

QString createFile(const QString &directory, const QString &name)
{
    const QString path = QDir(directory).filePath(name);
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write("document");
    }
    return path;
}

QStringList sessionPaths(const SessionState &state)
{
    QStringList paths;
    for (const SessionDocument &document : state.documents) {
        paths.append(document.path);
    }
    return paths;
}

class SessionServiceTest : public TestDatabase
{
protected:
    SessionState makeState() const
    {
        SessionDocument first;
        first.path = createFile(m_directory.path(), QStringLiteral("first.txt"));
        first.pageIndex = 4;
        first.location = QStringLiteral("chapter-2");

        SessionDocument second;
        second.path = createFile(m_directory.path(), QStringLiteral("second.txt"));
        second.pageIndex = 1;

        SessionState state;
        state.documents = {first, second};
        state.activePath = second.path;
        return state;
    }
};

} // namespace

TEST_F(SessionServiceTest, RoundTripPreservesDocumentsPositionsAndActive)
{
    SettingsService settings(m_database.get());
    SessionService service(&settings);
    const SessionState saved = makeState();

    service.save(saved);
    const SessionState restored = service.load();

    ASSERT_EQ(restored.documents.size(), 2);
    EXPECT_EQ(restored.documents.at(0).pageIndex, 4);
    EXPECT_EQ(restored.documents.at(0).location, QStringLiteral("chapter-2"));
    EXPECT_EQ(restored.documents.at(1).pageIndex, 1);
    EXPECT_TRUE(SessionService::samePath(restored.activePath, saved.activePath));
    EXPECT_TRUE(restored.missingPaths.isEmpty());

    // A fresh service instance reads the same session back from the store.
    // The service stores canonical paths, so compare normalized forms: on
    // macOS a temporary directory lives behind the /var -> /private/var link.
    SessionService reloaded(&settings);
    QStringList expectedPaths;
    for (const QString &path : sessionPaths(saved)) {
        expectedPaths.append(SessionService::normalizedPath(path));
    }
    EXPECT_EQ(sessionPaths(reloaded.load()), expectedPaths);
}

TEST_F(SessionServiceTest, OrderOfDocumentsIsPreserved)
{
    SettingsService settings(m_database.get());
    SessionService service(&settings);

    const QString a = createFile(m_directory.path(), QStringLiteral("a.txt"));
    const QString b = createFile(m_directory.path(), QStringLiteral("b.txt"));
    const QString c = createFile(m_directory.path(), QStringLiteral("c.txt"));

    SessionState state;
    state.documents = {{c, 0, {}}, {a, 0, {}}, {b, 0, {}}};
    state.activePath = a;
    service.save(state);

    const SessionState restored = service.load();
    ASSERT_EQ(restored.documents.size(), 3);
    EXPECT_TRUE(SessionService::samePath(restored.documents.at(0).path, c));
    EXPECT_TRUE(SessionService::samePath(restored.documents.at(1).path, a));
    EXPECT_TRUE(SessionService::samePath(restored.documents.at(2).path, b));
    EXPECT_TRUE(SessionService::samePath(restored.activePath, a));
}

TEST_F(SessionServiceTest, MissingFilesAreDroppedAndActiveFallsBack)
{
    SettingsService settings(m_database.get());
    SessionService service(&settings);
    SessionState state = makeState();
    const QString missing = state.documents.at(1).path;
    QFile::remove(missing);

    service.save(state);
    const SessionState restored = service.load();

    ASSERT_EQ(restored.documents.size(), 1);
    EXPECT_TRUE(SessionService::samePath(restored.documents.at(0).path,
                                        state.documents.at(0).path));
    ASSERT_EQ(restored.missingPaths.size(), 1);
    EXPECT_TRUE(SessionService::samePath(restored.missingPaths.at(0), missing));
    // The saved active document is gone, so the first remaining one is active.
    EXPECT_TRUE(SessionService::samePath(restored.activePath, restored.documents.at(0).path));
}

TEST_F(SessionServiceTest, DuplicatePathsAreCollapsed)
{
    SettingsService settings(m_database.get());
    SessionService service(&settings);

    const QString a = createFile(m_directory.path(), QStringLiteral("a.txt"));
    const QString b = createFile(m_directory.path(), QStringLiteral("b.txt"));

    SessionState state;
    state.documents = {{a, 1, {}}, {b, 2, {}}, {a, 3, {}}};
    state.activePath = a;
    service.save(state);

    const SessionState restored = service.load();
    ASSERT_EQ(restored.documents.size(), 2);
    EXPECT_TRUE(SessionService::samePath(restored.documents.at(0).path, a));
    EXPECT_EQ(restored.documents.at(0).pageIndex, 1); // first occurrence wins
    EXPECT_TRUE(SessionService::samePath(restored.documents.at(1).path, b));
}

TEST_F(SessionServiceTest, CorruptedJsonRestoresEmptySession)
{
    SettingsService settings(m_database.get());
    SessionService service(&settings);

    settings.setValue(QString::fromLatin1(SessionService::kSessionKey),
                      QStringLiteral("{ this is not json"));
    SessionState restored = service.load();
    EXPECT_TRUE(restored.documents.isEmpty());
    EXPECT_TRUE(restored.activePath.isEmpty());

    settings.setValue(QString::fromLatin1(SessionService::kSessionKey),
                      QStringLiteral("{\"documents\": \"not an array\"}"));
    restored = service.load();
    EXPECT_TRUE(restored.documents.isEmpty());

    settings.setValue(QString::fromLatin1(SessionService::kSessionKey),
                      QStringLiteral("[1, 2, 3]"));
    restored = service.load();
    EXPECT_TRUE(restored.documents.isEmpty());

    // Malformed entries inside an otherwise valid array are skipped.
    const QString path = createFile(m_directory.path(), QStringLiteral("valid.txt"));
    QJsonArray entries;
    entries.append(QJsonValue());
    entries.append(QJsonObject{{QStringLiteral("path"), 7}});
    entries.append(QJsonObject{{QStringLiteral("path"), path}, {QStringLiteral("page"), -3}});
    const QJsonObject root{{QStringLiteral("documents"), entries}};
    settings.setValue(QString::fromLatin1(SessionService::kSessionKey),
                      QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact)));
    restored = service.load();
    ASSERT_EQ(restored.documents.size(), 1);
    EXPECT_EQ(restored.documents.at(0).pageIndex, 0);
}

TEST_F(SessionServiceTest, EmptyStoreRestoresEmptySession)
{
    SettingsService settings(m_database.get());
    SessionService service(&settings);

    const SessionState restored = service.load();
    EXPECT_TRUE(restored.documents.isEmpty());
    EXPECT_TRUE(restored.activePath.isEmpty());
    EXPECT_TRUE(restored.missingPaths.isEmpty());
}

TEST_F(SessionServiceTest, ClearRemovesSavedSession)
{
    SettingsService settings(m_database.get());
    SessionService service(&settings);
    service.save(makeState());
    ASSERT_FALSE(service.load().documents.isEmpty());

    service.clear();
    EXPECT_TRUE(service.load().documents.isEmpty());
}

TEST_F(SessionServiceTest, SamePathIgnoresCaseOnWindowsAndHandlesEmpty)
{
    const QString path = createFile(m_directory.path(), QStringLiteral("Case.txt"));
    EXPECT_TRUE(SessionService::samePath(path, path));
    EXPECT_FALSE(SessionService::samePath(path, QString()));
    EXPECT_FALSE(SessionService::samePath(QString(), QString()));
#ifdef Q_OS_WIN
    EXPECT_TRUE(SessionService::samePath(path, path.toUpper()));
#endif
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
