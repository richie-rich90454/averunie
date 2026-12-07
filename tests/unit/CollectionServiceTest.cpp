#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QString>
#include <QStringList>
#include <QVector>

#include "../support/TestDatabase.h"
#include "core/services/CollectionService.h"

using namespace averunie;
using namespace averunie::test;

namespace {

QVector<CollectionRecord> listedCollections(CollectionService &service)
{
    auto collections = service.collections();
    EXPECT_TRUE(collections.has_value())
        << (collections ? std::string() : collections.error().toString().toStdString());
    return collections ? *collections : QVector<CollectionRecord>{};
}

qint64 createCollection(CollectionService &service, const QString &name)
{
    const Status status = service.createCollection(name);
    EXPECT_TRUE(status.has_value()) << statusMessage(status);
    for (const CollectionRecord &collection : listedCollections(service)) {
        if (collection.name == name) {
            return collection.id;
        }
    }
    return 0;
}

} // namespace

TEST_F(TestDatabase, CollectionServiceCreatesRenamesAndDeletes)
{
    CollectionService service(databasePath());
    ASSERT_TRUE(service.isAvailable()) << service.lastError().toStdString();

    EXPECT_TRUE(service.collections()->isEmpty());

    const qint64 id = createCollection(service, QStringLiteral("Work"));
    ASSERT_GT(id, 0);

    QVector<CollectionRecord> collections = listedCollections(service);
    ASSERT_EQ(collections.size(), 1);
    EXPECT_EQ(collections[0].name, QStringLiteral("Work"));
    EXPECT_TRUE(collections[0].createdAt.isValid());

    const Status renamed = service.renameCollection(id, QStringLiteral("  Projects  "));
    ASSERT_TRUE(renamed.has_value()) << statusMessage(renamed);
    collections = listedCollections(service);
    ASSERT_EQ(collections.size(), 1);
    EXPECT_EQ(collections[0].name, QStringLiteral("Projects"));

    const Status removed = service.deleteCollection(id);
    ASSERT_TRUE(removed.has_value()) << statusMessage(removed);
    EXPECT_TRUE(service.collections()->isEmpty());
}

TEST_F(TestDatabase, CollectionServiceRejectsDuplicateNames)
{
    CollectionService service(databasePath());
    ASSERT_TRUE(service.isAvailable());
    const qint64 work = createCollection(service, QStringLiteral("Work"));
    const qint64 archive = createCollection(service, QStringLiteral("Archive"));
    ASSERT_GT(work, 0);
    ASSERT_GT(archive, 0);

    EXPECT_FALSE(service.createCollection(QStringLiteral("Work")).has_value());
    EXPECT_FALSE(service.createCollection(QStringLiteral("  Work  ")).has_value());
    EXPECT_FALSE(service.renameCollection(archive, QStringLiteral("Work")).has_value());

    // Renaming a collection to its own name is a no-op, not a duplicate.
    EXPECT_TRUE(service.renameCollection(work, QStringLiteral("Work")).has_value());

    EXPECT_EQ(listedCollections(service).size(), 2);
}

TEST_F(TestDatabase, CollectionServiceRejectsEmptyNames)
{
    CollectionService service(databasePath());
    ASSERT_TRUE(service.isAvailable());

    EXPECT_FALSE(service.createCollection(QString()).has_value());
    EXPECT_FALSE(service.createCollection(QStringLiteral("   ")).has_value());

    const qint64 id = createCollection(service, QStringLiteral("Work"));
    ASSERT_GT(id, 0);
    EXPECT_FALSE(service.renameCollection(id, QStringLiteral("   ")).has_value());
    EXPECT_EQ(listedCollections(service).first().name, QStringLiteral("Work"));
}

TEST_F(TestDatabase, CollectionServiceAddsAndRemovesDocuments)
{
    CollectionService service(databasePath());
    ASSERT_TRUE(service.isAvailable());
    const qint64 id = createCollection(service, QStringLiteral("Reading"));
    ASSERT_GT(id, 0);

    const QString first = filePath(QStringLiteral("first.pdf"));
    const QString second = filePath(QStringLiteral("second.txt"));

    EXPECT_TRUE(service.documents(id)->isEmpty());

    Status status = service.addDocument(id, first);
    ASSERT_TRUE(status.has_value()) << statusMessage(status);
    status = service.addDocument(id, second);
    ASSERT_TRUE(status.has_value()) << statusMessage(status);
    // Adding the same document twice is harmless.
    status = service.addDocument(id, first);
    ASSERT_TRUE(status.has_value()) << statusMessage(status);

    auto documents = service.documents(id);
    ASSERT_TRUE(documents.has_value());
    ASSERT_EQ(documents->size(), 2);
    QStringList paths;
    for (const RecentDocument &document : *documents) {
        paths.append(document.path);
        EXPECT_FALSE(document.displayName.isEmpty());
    }
    EXPECT_TRUE(paths.contains(first));
    EXPECT_TRUE(paths.contains(second));

    status = service.removeDocument(id, first);
    ASSERT_TRUE(status.has_value()) << statusMessage(status);
    documents = service.documents(id);
    ASSERT_TRUE(documents.has_value());
    ASSERT_EQ(documents->size(), 1);
    EXPECT_EQ(documents->first().path, second);

    EXPECT_FALSE(service.removeDocument(id, first).has_value());
    EXPECT_FALSE(service.addDocument(id, QString()).has_value());
    EXPECT_FALSE(service.removeDocument(id, QString()).has_value());
}

TEST_F(TestDatabase, CollectionServiceReportsMissingCollections)
{
    CollectionService service(databasePath());
    ASSERT_TRUE(service.isAvailable());

    const qint64 missing = 4242;
    EXPECT_FALSE(service.renameCollection(missing, QStringLiteral("Ghost")).has_value());
    EXPECT_FALSE(service.deleteCollection(missing).has_value());
    EXPECT_FALSE(service.documents(missing).has_value());
    EXPECT_FALSE(service.addDocument(missing, filePath(QStringLiteral("doc.pdf"))).has_value());
    EXPECT_FALSE(service.removeDocument(missing, filePath(QStringLiteral("doc.pdf"))).has_value());
}

TEST_F(TestDatabase, CollectionServiceDeletionRemovesItsDocuments)
{
    CollectionService service(databasePath());
    ASSERT_TRUE(service.isAvailable());
    const qint64 id = createCollection(service, QStringLiteral("Temporary"));
    ASSERT_GT(id, 0);
    ASSERT_TRUE(service.addDocument(id, filePath(QStringLiteral("doc.pdf"))).has_value());
    ASSERT_EQ(service.documents(id)->size(), 1);

    ASSERT_TRUE(service.deleteCollection(id).has_value());
    EXPECT_FALSE(service.documents(id).has_value());
}

TEST_F(TestDatabase, CollectionServiceHandlesUnavailableDatabase)
{
    CollectionService missing{QString()};
    EXPECT_FALSE(missing.isAvailable());
    EXPECT_FALSE(missing.createCollection(QStringLiteral("Work")).has_value());
    EXPECT_FALSE(missing.collections().has_value());
    EXPECT_FALSE(missing.documents(1).has_value());
    EXPECT_FALSE(missing.addDocument(1, QStringLiteral("doc.pdf")).has_value());
    EXPECT_FALSE(missing.renameCollection(1, QStringLiteral("Other")).has_value());
    EXPECT_FALSE(missing.deleteCollection(1).has_value());
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
