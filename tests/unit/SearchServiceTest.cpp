#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QVector>

#include "../support/TestDatabase.h"
#include "core/domain/DocumentModel.h"
#include "core/services/SearchService.h"

using namespace averunie;
using namespace averunie::test;

namespace {

void writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    ASSERT_EQ(file.write(contents), contents.size());
    file.close();
}

Document makeDocument(const QString &path, const QStringList &pages)
{
    Document document;
    document.sourcePath = path;
    document.displayName = QFileInfo(path).fileName();
    document.format = QStringLiteral("text");
    int index = 0;
    for (const QString &text : pages) {
        Page page;
        page.index = index++;
        page.plainText = text;
        document.pages.append(page);
    }
    return document;
}

QString filler()
{
    return QStringLiteral("lorem ipsum dolor sit amet consectetur adipiscing elit ");
}

QVector<SearchHit> searchHits(const SearchService &service, const QString &query, int limit = 50)
{
    const Result<QVector<SearchHit>> result = service.search(query, limit);
    if (!result.has_value()) {
        ADD_FAILURE() << result.error().toString().toStdString();
        return {};
    }
    return *result;
}

double scoreFor(const QVector<SearchHit> &hits, const QString &path)
{
    for (const SearchHit &hit : hits) {
        if (hit.documentPath == path) {
            return hit.score;
        }
    }
    return 0.0;
}

} // namespace

TEST_F(TestDatabase, SearchServiceIndexesPagesAndFindsText)
{
    SearchService service(databasePath());
    ASSERT_TRUE(service.open());

    const QString path = filePath(QStringLiteral("alpha.txt"));
    writeFile(path, "alpha beta gamma");
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("The introduction mentions apples."),
        QStringLiteral("The results discuss bananas."),
    })).has_value());

    Result<QVector<SearchHit>> result = service.search(QStringLiteral("apples"));
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    ASSERT_EQ(result->size(), 1);
    EXPECT_EQ(result->at(0).documentPath, path);
    EXPECT_EQ(result->at(0).pageIndex, 0);
    EXPECT_TRUE(result->at(0).snippet.contains(QStringLiteral("apples")));
    EXPECT_TRUE(result->at(0).snippet.contains(QChar(kSnippetHighlightStart)));

    result = service.search(QStringLiteral("bananas"));
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1);
    EXPECT_EQ(result->at(0).pageIndex, 1);

    result = service.search(QStringLiteral("missing"));
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->isEmpty());
}

TEST_F(TestDatabase, SearchServiceMatchesPhraseQueries)
{
    SearchService service(databasePath());
    ASSERT_TRUE(service.open());

    const QString path = filePath(QStringLiteral("phrase.txt"));
    writeFile(path, "the quick brown fox");
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("the quick brown fox jumps over the lazy dog"),
    })).has_value());

    Result<QVector<SearchHit>> result = service.search(QStringLiteral("\"quick brown\""));
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->size(), 1);

    result = service.search(QStringLiteral("\"brown quick\""));
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->isEmpty());
}

TEST_F(TestDatabase, SearchServiceMatchesPrefixQueries)
{
    SearchService service(databasePath());
    ASSERT_TRUE(service.open());

    const QString path = filePath(QStringLiteral("prefix.txt"));
    writeFile(path, "quick quotation");
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("quick quotation for the quarterly report"),
    })).has_value());

    EXPECT_EQ(searchHits(service, QStringLiteral("quic*")).size(), 1);
    EXPECT_EQ(searchHits(service, QStringLiteral("quot*")).size(), 1);
    EXPECT_TRUE(searchHits(service, QStringLiteral("quack*")).isEmpty());
}

TEST_F(TestDatabase, SearchServiceRanksRelevantPagesFirst)
{
    SearchService service(databasePath());
    ASSERT_TRUE(service.open());

    const QString sparse = filePath(QStringLiteral("sparse.txt"));
    const QString dense = filePath(QStringLiteral("dense.txt"));
    writeFile(sparse, "sparse");
    writeFile(dense, "dense");

    ASSERT_TRUE(service.indexDocument(makeDocument(sparse, {
        QStringLiteral("needle ") + filler(),
    })).has_value());
    ASSERT_TRUE(service.indexDocument(makeDocument(dense, {
        QStringLiteral("needle needle needle needle needle ") + filler(),
    })).has_value());

    const Result<QVector<SearchHit>> result = service.search(QStringLiteral("needle"));
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2);
    EXPECT_EQ(result->at(0).documentPath, dense);
    EXPECT_GT(scoreFor(*result, dense), scoreFor(*result, sparse));
}

TEST_F(TestDatabase, SearchServiceReindexesChangedFilesAndRemovesStaleText)
{
    SearchService service(databasePath());
    ASSERT_TRUE(service.open());

    const QString path = filePath(QStringLiteral("stale.txt"));
    writeFile(path, "version one");
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("version one"),
    })).has_value());
    EXPECT_EQ(searchHits(service, QStringLiteral("one")).size(), 1);

    // The file did not change, so the stored index is kept even if the caller
    // hands over different in-memory text.
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("ignored text"),
    })).has_value());
    EXPECT_TRUE(searchHits(service, QStringLiteral("ignored")).isEmpty());
    EXPECT_EQ(searchHits(service, QStringLiteral("one")).size(), 1);

    // The file changed, so the old entries must be gone.
    writeFile(path, "version two with more words");
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("version two with more words"),
    })).has_value());
    EXPECT_TRUE(searchHits(service, QStringLiteral("one")).isEmpty());
    EXPECT_EQ(searchHits(service, QStringLiteral("two")).size(), 1);

    // Forcing re-indexes even when the file is unchanged.
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("forced replacement"),
    }), true).has_value());
    EXPECT_EQ(searchHits(service, QStringLiteral("forced")).size(), 1);
    EXPECT_TRUE(searchHits(service, QStringLiteral("two")).isEmpty());
}

TEST_F(TestDatabase, SearchServiceRemovesDocuments)
{
    SearchService service(databasePath());
    ASSERT_TRUE(service.open());

    const QString path = filePath(QStringLiteral("remove.txt"));
    writeFile(path, "removable");
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("removable content"),
    })).has_value());
    EXPECT_EQ(service.search(QStringLiteral("removable"))->size(), 1);

    ASSERT_TRUE(service.removeDocument(path).has_value());
    EXPECT_TRUE(service.search(QStringLiteral("removable"))->isEmpty());

    // Removing an unknown document is a successful no-op.
    EXPECT_TRUE(service.removeDocument(filePath(QStringLiteral("unknown.txt"))).has_value());

    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("removable content"),
    })).has_value());
    ASSERT_TRUE(service.clear().has_value());
    EXPECT_TRUE(service.search(QStringLiteral("removable"))->isEmpty());
}

TEST_F(TestDatabase, SearchServiceHandlesEmptyQueries)
{
    SearchService service(databasePath());
    ASSERT_TRUE(service.open());

    for (const QString &query : {QString(), QStringLiteral("   "), QStringLiteral("\"\""),
                                 QStringLiteral("---")}) {
        const Result<QVector<SearchHit>> result = service.search(query);
        ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
        EXPECT_TRUE(result->isEmpty());
    }
}

TEST_F(TestDatabase, SearchServiceBoundsResultCount)
{
    SearchService service(databasePath());
    ASSERT_TRUE(service.open());

    const QString path = filePath(QStringLiteral("many.txt"));
    writeFile(path, "many");
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("needle one"),
        QStringLiteral("needle two"),
        QStringLiteral("needle three"),
        QStringLiteral("needle four"),
    })).has_value());

    EXPECT_EQ(searchHits(service, QStringLiteral("needle"), 2).size(), 2);
    EXPECT_EQ(searchHits(service, QStringLiteral("needle"), 0).size(), 1);
    EXPECT_EQ(searchHits(service, QStringLiteral("needle"), 1000).size(), 4);
}

TEST_F(TestDatabase, SearchServiceHandlesSqlInjectionShapedQueries)
{
    SearchService service(databasePath());
    ASSERT_TRUE(service.open());

    const QString path = filePath(QStringLiteral("safe.txt"));
    writeFile(path, "safe");
    ASSERT_TRUE(service.indexDocument(makeDocument(path, {
        QStringLiteral("safe content about apples"),
    })).has_value());

    const QStringList payloads{
        QStringLiteral("'; DROP TABLE search_index; --"),
        QStringLiteral("\" OR 1=1 --"),
        QStringLiteral("NEAR("),
        QStringLiteral("*"),
        QStringLiteral("\"unterminated"),
        QStringLiteral("page:("),
        QStringLiteral("apples\" OR \"*"),
    };
    for (const QString &payload : payloads) {
        const Result<QVector<SearchHit>> result = service.search(payload);
        ASSERT_TRUE(result.has_value())
            << payload.toStdString() << ": " << result.error().toString().toStdString();
    }

    // The index still exists and still works after the hostile input.
    const Result<QVector<SearchHit>> result = service.search(QStringLiteral("apples"));
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->size(), 1);

    // A payload that only contains operators matches nothing.
    EXPECT_TRUE(searchHits(service, QStringLiteral("'; DROP TABLE search_index; --")).isEmpty());
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
