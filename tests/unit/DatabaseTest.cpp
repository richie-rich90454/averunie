#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QTimeZone>
#include <QFileInfo>
#include <QStringList>
#include <QTime>

#include <chrono>
#include <optional>
#include <thread>

#include "../support/TestDatabase.h"

using namespace averunie;
using namespace averunie::test;

namespace {

/// ISO timestamps have second resolution, so ordering assertions need a gap
/// larger than one second between writes.
void advanceClock()
{
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
}

} // namespace

TEST_F(TestDatabase, OpensAndMigratesFreshDatabase)
{
    ASSERT_TRUE(m_database->isOpen());
    EXPECT_TRUE(QFileInfo::exists(databasePath()));

    const Status integrity = m_database->integrityCheck();
    EXPECT_TRUE(integrity.has_value()) << statusMessage(integrity);

    // The migrated schema is usable.
    ASSERT_TRUE(m_database->setSetting(QStringLiteral("smoke"), QStringLiteral("ok")).has_value());
    EXPECT_EQ(m_database->setting(QStringLiteral("smoke")), QStringLiteral("ok"));

    // Opening an already open database is a successful no-op.
    const Status reopened = m_database->open();
    EXPECT_TRUE(reopened.has_value()) << statusMessage(reopened);
    EXPECT_TRUE(m_database->isOpen());
}

TEST_F(TestDatabase, OpenFailsWhenDirectoryIsMissing)
{
    Database database(filePath(QStringLiteral("missing/sub/application.db")));
    EXPECT_FALSE(database.isOpen());

    const Status status = database.open();
    EXPECT_FALSE(status.has_value());
    EXPECT_FALSE(database.isOpen());
    EXPECT_FALSE(database.lastError().isEmpty());
}

TEST_F(TestDatabase, RecentDocumentsUpsertOrderAndRemove)
{
    const QString first = filePath(QStringLiteral("first.pdf"));
    const QString second = filePath(QStringLiteral("second.epub"));

    ASSERT_TRUE(m_database->addRecentDocument(first, QStringLiteral("First"), QStringLiteral("pdf")).has_value());
    ASSERT_TRUE(m_database->addRecentDocument(second, QStringLiteral("Second"), QStringLiteral("epub")).has_value());

    advanceClock();
    // Re-adding an existing path updates it instead of inserting a duplicate.
    ASSERT_TRUE(m_database->addRecentDocument(first, QStringLiteral("First renamed"), QStringLiteral("txt")).has_value());

    const QVector<RecentDocument> documents = m_database->recentDocuments();
    ASSERT_EQ(documents.size(), 2);
    EXPECT_EQ(documents[0].path, first);
    EXPECT_EQ(documents[0].displayName, QStringLiteral("First renamed"));
    EXPECT_EQ(documents[0].format, QStringLiteral("txt"));
    EXPECT_TRUE(documents[0].openedAt.isValid());
    EXPECT_EQ(documents[1].path, second);

    const QVector<RecentDocument> limited = m_database->recentDocuments(1);
    ASSERT_EQ(limited.size(), 1);
    EXPECT_EQ(limited[0].path, first);

    ASSERT_TRUE(m_database->removeRecentDocument(first).has_value());
    const QVector<RecentDocument> remaining = m_database->recentDocuments();
    ASSERT_EQ(remaining.size(), 1);
    EXPECT_EQ(remaining[0].path, second);

    // Removing a document that is no longer stored is a successful no-op.
    EXPECT_TRUE(m_database->removeRecentDocument(first).has_value());

    ASSERT_TRUE(m_database->clearRecentDocuments().has_value());
    EXPECT_TRUE(m_database->recentDocuments().isEmpty());
}

TEST_F(TestDatabase, SettingsRoundTripAndOverwrite)
{
    EXPECT_EQ(m_database->setting(QStringLiteral("missing")), QString());
    EXPECT_EQ(m_database->setting(QStringLiteral("missing"), QStringLiteral("fallback")), QStringLiteral("fallback"));

    ASSERT_TRUE(m_database->setSetting(QStringLiteral("appearance/theme"), QStringLiteral("dark")).has_value());
    EXPECT_EQ(m_database->setting(QStringLiteral("appearance/theme")), QStringLiteral("dark"));

    ASSERT_TRUE(m_database->setSetting(QStringLiteral("appearance/theme"), QStringLiteral("light")).has_value());
    EXPECT_EQ(m_database->setting(QStringLiteral("appearance/theme")), QStringLiteral("light"));

    const QString unicode = QStringLiteral("Grüße – naïve ✓");
    ASSERT_TRUE(m_database->setSetting(QStringLiteral("unicode"), unicode).has_value());
    EXPECT_EQ(m_database->setting(QStringLiteral("unicode")), unicode);

    ASSERT_TRUE(m_database->setSetting(QStringLiteral("empty"), QString()).has_value());
    EXPECT_EQ(m_database->setting(QStringLiteral("empty"), QStringLiteral("fallback")), QString());
}

TEST_F(TestDatabase, JobRecordsAndUpdates)
{
    JobRecord extract;
    extract.kind = QStringLiteral("extract");
    extract.inputPath = filePath(QStringLiteral("input.pdf"));
    extract.outputPath = filePath(QStringLiteral("output.txt"));
    extract.status = QStringLiteral("running");
    extract.details = QStringLiteral("started");
    extract.createdAt = QDateTime(QDate(2026, 1, 2), QTime(3, 4, 5), QTimeZone::UTC);

    JobRecord ocr;
    ocr.kind = QStringLiteral("ocr");
    ocr.inputPath = filePath(QStringLiteral("scan.pdf"));
    ocr.status = QStringLiteral("queued");

    ASSERT_TRUE(m_database->recordJob(extract).has_value());
    ASSERT_TRUE(m_database->recordJob(ocr).has_value());

    QVector<JobRecord> jobs = m_database->recentJobs();
    ASSERT_EQ(jobs.size(), 2);
    EXPECT_EQ(jobs[0].kind, QStringLiteral("ocr")); // newest first
    EXPECT_EQ(jobs[1].kind, QStringLiteral("extract"));
    EXPECT_EQ(jobs[1].inputPath, extract.inputPath);
    EXPECT_EQ(jobs[1].outputPath, extract.outputPath);
    EXPECT_EQ(jobs[1].status, QStringLiteral("running"));
    EXPECT_EQ(jobs[1].details, QStringLiteral("started"));
    EXPECT_EQ(jobs[1].createdAt.toSecsSinceEpoch(), extract.createdAt.toSecsSinceEpoch());
    EXPECT_FALSE(jobs[1].finishedAt.isValid());

    const qint64 id = jobs[0].id;
    ASSERT_GT(id, 0);
    ASSERT_TRUE(m_database->updateJob(id, QStringLiteral("completed"), QStringLiteral("done")).has_value());

    jobs = m_database->recentJobs(1);
    ASSERT_EQ(jobs.size(), 1);
    EXPECT_EQ(jobs[0].id, id);
    EXPECT_EQ(jobs[0].status, QStringLiteral("completed"));
    EXPECT_EQ(jobs[0].details, QStringLiteral("done"));
    EXPECT_TRUE(jobs[0].finishedAt.isValid());
}

TEST_F(TestDatabase, BookmarksAreScopedToDocumentAndRemovable)
{
    const QString document = filePath(QStringLiteral("book.pdf"));
    const QString other = filePath(QStringLiteral("other.pdf"));

    BookmarkRecord first;
    first.documentPath = document;
    first.label = QStringLiteral("Introduction");
    first.pageIndex = 3;
    first.location = QStringLiteral("page=3");

    BookmarkRecord second;
    second.documentPath = document;
    second.label = QStringLiteral("Results");
    second.pageIndex = 10;
    second.location = QStringLiteral("page=10");

    BookmarkRecord elsewhere;
    elsewhere.documentPath = other;
    elsewhere.label = QStringLiteral("Appendix");
    elsewhere.pageIndex = 1;

    ASSERT_TRUE(m_database->addBookmark(first).has_value());
    ASSERT_TRUE(m_database->addBookmark(second).has_value());
    ASSERT_TRUE(m_database->addBookmark(elsewhere).has_value());

    QVector<BookmarkRecord> bookmarks = m_database->bookmarks(document);
    ASSERT_EQ(bookmarks.size(), 2);
    EXPECT_GT(bookmarks[0].id, 0);
    EXPECT_LT(bookmarks[0].id, bookmarks[1].id);
    EXPECT_EQ(bookmarks[0].documentPath, document);
    EXPECT_EQ(bookmarks[0].label, QStringLiteral("Introduction"));
    EXPECT_EQ(bookmarks[0].pageIndex, 3);
    EXPECT_EQ(bookmarks[0].location, QStringLiteral("page=3"));
    EXPECT_TRUE(bookmarks[0].createdAt.isValid());

    EXPECT_EQ(m_database->bookmarks(other).size(), 1);

    ASSERT_TRUE(m_database->removeBookmark(bookmarks[0].id).has_value());
    bookmarks = m_database->bookmarks(document);
    ASSERT_EQ(bookmarks.size(), 1);
    EXPECT_EQ(bookmarks[0].label, QStringLiteral("Results"));

    // Removing an unknown bookmark id is a successful no-op.
    EXPECT_TRUE(m_database->removeBookmark(9999).has_value());
}

TEST_F(TestDatabase, ReadingPositionsRoundTripAndOverwrite)
{
    const QString document = filePath(QStringLiteral("book.pdf"));
    EXPECT_FALSE(m_database->readingPosition(document).has_value());

    ASSERT_TRUE(m_database->saveReadingPosition(document, 5, QStringLiteral("anchors/chapter-2")).has_value());
    std::optional<QPair<int, QString>> position = m_database->readingPosition(document);
    ASSERT_TRUE(position.has_value());
    EXPECT_EQ(position->first, 5);
    EXPECT_EQ(position->second, QStringLiteral("anchors/chapter-2"));

    ASSERT_TRUE(m_database->saveReadingPosition(document, 12, QStringLiteral("anchors/chapter-5")).has_value());
    position = m_database->readingPosition(document);
    ASSERT_TRUE(position.has_value());
    EXPECT_EQ(position->first, 12);
    EXPECT_EQ(position->second, QStringLiteral("anchors/chapter-5"));

    EXPECT_FALSE(m_database->readingPosition(filePath(QStringLiteral("other.pdf"))).has_value());
}

TEST_F(TestDatabase, CollectionsTrackDocuments)
{
    ASSERT_TRUE(m_database->addCollection(QStringLiteral("Work")).has_value());
    ASSERT_TRUE(m_database->addCollection(QStringLiteral("Archive")).has_value());
    ASSERT_TRUE(m_database->addCollection(QStringLiteral("Work")).has_value()); // duplicate ignored

    QVector<CollectionRecord> collections = m_database->collections();
    ASSERT_EQ(collections.size(), 2);
    EXPECT_EQ(collections[0].name, QStringLiteral("Archive")); // ordered by name
    EXPECT_EQ(collections[1].name, QStringLiteral("Work"));
    EXPECT_TRUE(collections[0].createdAt.isValid());
    const qint64 workId = collections[1].id;

    const QString first = filePath(QStringLiteral("first.pdf"));
    const QString second = filePath(QStringLiteral("second.pdf"));

    ASSERT_TRUE(m_database->addDocumentToCollection(workId, first).has_value());
    ASSERT_TRUE(m_database->addDocumentToCollection(workId, second).has_value());
    ASSERT_TRUE(m_database->addDocumentToCollection(workId, first).has_value()); // duplicate ignored

    QVector<RecentDocument> documents = m_database->collectionDocuments(workId);
    ASSERT_EQ(documents.size(), 2);
    QStringList paths;
    for (const RecentDocument &document : documents) {
        paths.append(document.path);
        // Without a recent-document entry the display name falls back to the path.
        EXPECT_EQ(document.displayName, document.path);
    }
    paths.sort();
    QStringList expected{first, second};
    expected.sort();
    EXPECT_EQ(paths.join(QLatin1Char('\n')), expected.join(QLatin1Char('\n')));

    // A matching recent-document entry supplies the display name and format.
    ASSERT_TRUE(m_database->addRecentDocument(first, QStringLiteral("First"), QStringLiteral("pdf")).has_value());
    documents = m_database->collectionDocuments(workId);
    ASSERT_EQ(documents.size(), 2);
    for (const RecentDocument &document : documents) {
        if (document.path == first) {
            EXPECT_EQ(document.displayName, QStringLiteral("First"));
            EXPECT_EQ(document.format, QStringLiteral("pdf"));
        }
    }

    EXPECT_TRUE(m_database->collectionDocuments(collections[0].id).isEmpty());
}

TEST_F(TestDatabase, CreatesUsableBackup)
{
    ASSERT_TRUE(m_database->setSetting(QStringLiteral("backup/key"), QStringLiteral("value")).has_value());
    const QString backupPath = filePath(QStringLiteral("backup.db"));

    const Status backupStatus = m_database->backupTo(backupPath);
    ASSERT_TRUE(backupStatus.has_value()) << statusMessage(backupStatus);
    ASSERT_TRUE(QFileInfo::exists(backupPath));

    Database backup(backupPath);
    const Status openStatus = backup.open();
    ASSERT_TRUE(openStatus.has_value()) << statusMessage(openStatus);
    EXPECT_EQ(backup.setting(QStringLiteral("backup/key")), QStringLiteral("value"));
    EXPECT_TRUE(backup.integrityCheck().has_value());
}

TEST_F(TestDatabase, BackupAndIntegrityCheckFailWhenClosed)
{
    Database closed(filePath(QStringLiteral("closed.db")));
    EXPECT_FALSE(closed.isOpen());

    EXPECT_FALSE(closed.backupTo(filePath(QStringLiteral("closed-backup.db"))).has_value());
    EXPECT_FALSE(closed.integrityCheck().has_value());
    EXPECT_EQ(closed.setting(QStringLiteral("key"), QStringLiteral("fallback")), QStringLiteral("fallback"));
    EXPECT_FALSE(closed.setSetting(QStringLiteral("key"), QStringLiteral("value")).has_value());
}

TEST_F(TestDatabase, ReopeningExistingDatabaseIsIdempotent)
{
    const QString document = filePath(QStringLiteral("keep.pdf"));
    ASSERT_TRUE(m_database->setSetting(QStringLiteral("persist"), QStringLiteral("value")).has_value());
    ASSERT_TRUE(m_database->addRecentDocument(document, QStringLiteral("Keep"), QStringLiteral("pdf")).has_value());

    m_database->close();
    ASSERT_FALSE(m_database->isOpen());

    // Reopening the same handle runs the migration again; it must be a no-op.
    const Status reopened = m_database->open();
    ASSERT_TRUE(reopened.has_value()) << statusMessage(reopened);
    EXPECT_EQ(m_database->setting(QStringLiteral("persist")), QStringLiteral("value"));
    EXPECT_EQ(m_database->recentDocuments().size(), 1);
    EXPECT_TRUE(m_database->integrityCheck().has_value());

    // A separate handle on the same file sees the same schema and data.
    Database second(databasePath());
    const Status secondOpen = second.open();
    ASSERT_TRUE(secondOpen.has_value()) << statusMessage(secondOpen);
    EXPECT_EQ(second.setting(QStringLiteral("persist")), QStringLiteral("value"));
    EXPECT_EQ(second.recentDocuments().size(), 1);
    EXPECT_TRUE(second.integrityCheck().has_value());
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

