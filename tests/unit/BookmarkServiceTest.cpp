#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QString>
#include <QVector>

#include "../support/TestDatabase.h"
#include "core/services/BookmarkService.h"

using namespace averunie;
using namespace averunie::test;

TEST_F(TestDatabase, BookmarkServiceAddsAndListsBookmarks)
{
    BookmarkService service(m_database.get());
    const QString document = filePath(QStringLiteral("alpha.pdf"));

    EXPECT_TRUE(service.bookmarks(document).isEmpty());

    Status status = service.addBookmark(document, QStringLiteral("  Introduction  "), 3,
                                        QStringLiteral("page=3"));
    ASSERT_TRUE(status.has_value()) << statusMessage(status);
    status = service.addBookmark(document, QStringLiteral("Results"), 10);
    ASSERT_TRUE(status.has_value()) << statusMessage(status);

    const QVector<BookmarkRecord> bookmarks = service.bookmarks(document);
    ASSERT_EQ(bookmarks.size(), 2);
    EXPECT_GT(bookmarks[0].id, 0);
    EXPECT_EQ(bookmarks[0].documentPath, document);
    EXPECT_EQ(bookmarks[0].label, QStringLiteral("Introduction"));
    EXPECT_EQ(bookmarks[0].pageIndex, 3);
    EXPECT_EQ(bookmarks[0].location, QStringLiteral("page=3"));
    EXPECT_TRUE(bookmarks[0].createdAt.isValid());
    EXPECT_EQ(bookmarks[1].label, QStringLiteral("Results"));
    EXPECT_EQ(bookmarks[1].pageIndex, 10);
}

TEST_F(TestDatabase, BookmarkServiceRejectsInvalidInput)
{
    BookmarkService service(m_database.get());
    const QString document = filePath(QStringLiteral("alpha.pdf"));

    EXPECT_FALSE(service.addBookmark(QString(), QStringLiteral("Label"), 0).has_value());
    EXPECT_FALSE(service.addBookmark(document, QStringLiteral("   "), 0).has_value());
    EXPECT_FALSE(service.addBookmark(document, QStringLiteral("Label"), -1).has_value());

    EXPECT_TRUE(service.bookmarks(document).isEmpty());
}

TEST_F(TestDatabase, BookmarkServiceScopesBookmarksToDocument)
{
    BookmarkService service(m_database.get());
    const QString first = filePath(QStringLiteral("first.pdf"));
    const QString second = filePath(QStringLiteral("second.pdf"));

    ASSERT_TRUE(service.addBookmark(first, QStringLiteral("One"), 1).has_value());
    ASSERT_TRUE(service.addBookmark(second, QStringLiteral("Two"), 2).has_value());

    const QVector<BookmarkRecord> firstBookmarks = service.bookmarks(first);
    ASSERT_EQ(firstBookmarks.size(), 1);
    EXPECT_EQ(firstBookmarks[0].label, QStringLiteral("One"));

    const QVector<BookmarkRecord> secondBookmarks = service.bookmarks(second);
    ASSERT_EQ(secondBookmarks.size(), 1);
    EXPECT_EQ(secondBookmarks[0].label, QStringLiteral("Two"));

    EXPECT_TRUE(service.bookmarks(filePath(QStringLiteral("third.pdf"))).isEmpty());
    EXPECT_TRUE(service.bookmarks(QString()).isEmpty());
}

TEST_F(TestDatabase, BookmarkServiceRenamesAndRemovesBookmarks)
{
    BookmarkService service(m_database.get());
    const QString document = filePath(QStringLiteral("book.pdf"));
    ASSERT_TRUE(service.addBookmark(document, QStringLiteral("Old"), 4,
                                    QStringLiteral("page=4")).has_value());
    const qint64 originalId = service.bookmarks(document).first().id;

    const Status renamed = service.renameBookmark(document, originalId,
                                                  QStringLiteral("  New name  "));
    ASSERT_TRUE(renamed.has_value()) << statusMessage(renamed);

    QVector<BookmarkRecord> bookmarks = service.bookmarks(document);
    ASSERT_EQ(bookmarks.size(), 1);
    EXPECT_EQ(bookmarks[0].label, QStringLiteral("New name"));
    EXPECT_EQ(bookmarks[0].pageIndex, 4);
    EXPECT_EQ(bookmarks[0].location, QStringLiteral("page=4"));
    // Renaming replaces the row, so the id changes.
    EXPECT_NE(bookmarks[0].id, originalId);

    EXPECT_FALSE(service.renameBookmark(document, originalId, QStringLiteral("Gone")).has_value());
    EXPECT_FALSE(service.renameBookmark(document, bookmarks[0].id, QStringLiteral("   ")).has_value());
    EXPECT_FALSE(service.renameBookmark(filePath(QStringLiteral("other.pdf")), bookmarks[0].id,
                                       QStringLiteral("Wrong document")).has_value());

    const Status removed = service.removeBookmark(bookmarks[0].id);
    ASSERT_TRUE(removed.has_value()) << statusMessage(removed);
    EXPECT_TRUE(service.bookmarks(document).isEmpty());
}

TEST_F(TestDatabase, BookmarkServiceSavesAndRestoresReadingPosition)
{
    BookmarkService service(m_database.get());
    const QString document = filePath(QStringLiteral("read.pdf"));
    EXPECT_FALSE(service.readingPosition(document).has_value());

    ASSERT_TRUE(service.saveReadingPosition(document, 7,
                                            QStringLiteral("anchor/chapter-3")).has_value());
    std::optional<QPair<int, QString>> position = service.readingPosition(document);
    ASSERT_TRUE(position.has_value());
    EXPECT_EQ(position->first, 7);
    EXPECT_EQ(position->second, QStringLiteral("anchor/chapter-3"));

    ASSERT_TRUE(service.saveReadingPosition(document, 12,
                                            QStringLiteral("anchor/chapter-7")).has_value());
    position = service.readingPosition(document);
    ASSERT_TRUE(position.has_value());
    EXPECT_EQ(position->first, 12);
    EXPECT_EQ(position->second, QStringLiteral("anchor/chapter-7"));

    EXPECT_FALSE(service.readingPosition(filePath(QStringLiteral("other.pdf"))).has_value());
    EXPECT_FALSE(service.saveReadingPosition(document, -1).has_value());
    EXPECT_FALSE(service.saveReadingPosition(QString(), 1).has_value());
}

TEST_F(TestDatabase, BookmarkServiceHandlesUnavailableDatabase)
{
    Database closed(filePath(QStringLiteral("closed.db")));
    BookmarkService service(&closed);

    EXPECT_TRUE(service.bookmarks(QStringLiteral("doc.pdf")).isEmpty());
    EXPECT_FALSE(service.addBookmark(QStringLiteral("doc.pdf"), QStringLiteral("Label"), 0).has_value());
    EXPECT_FALSE(service.removeBookmark(1).has_value());
    EXPECT_FALSE(service.saveReadingPosition(QStringLiteral("doc.pdf"), 0).has_value());
    EXPECT_FALSE(service.readingPosition(QStringLiteral("doc.pdf")).has_value());

    BookmarkService missing(nullptr);
    EXPECT_TRUE(missing.bookmarks(QStringLiteral("doc.pdf")).isEmpty());
    EXPECT_FALSE(missing.addBookmark(QStringLiteral("doc.pdf"), QStringLiteral("Label"), 0).has_value());
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
