#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QString>

#include "reader/search/ReaderSearch.h"

using namespace averunie;

namespace {

SearchOptions literal(bool caseSensitive = false, bool wholeWord = false)
{
    SearchOptions options;
    options.caseSensitive = caseSensitive;
    options.wholeWord = wholeWord;
    return options;
}

SearchOptions regex(bool caseSensitive = false, bool wholeWord = false)
{
    SearchOptions options;
    options.caseSensitive = caseSensitive;
    options.wholeWord = wholeWord;
    options.regularExpression = true;
    return options;
}

} // namespace

TEST(ReaderSearch, CaseSensitivity)
{
    const QString text = QStringLiteral("Hello hello HELLO");
    ReaderSearch search;

    ASSERT_TRUE(search.search(text, QStringLiteral("hello"), literal(false)));
    EXPECT_EQ(search.count(), 3);

    ASSERT_TRUE(search.search(text, QStringLiteral("hello"), literal(true)));
    EXPECT_EQ(search.count(), 1);
    EXPECT_EQ(search.matches().at(0).position, 6);
}

TEST(ReaderSearch, WholeWord)
{
    const QString text = QStringLiteral("cat category cat scatter");
    ReaderSearch search;

    ASSERT_TRUE(search.search(text, QStringLiteral("cat"), literal(false, false)));
    EXPECT_EQ(search.count(), 4);

    ASSERT_TRUE(search.search(text, QStringLiteral("cat"), literal(false, true)));
    ASSERT_EQ(search.count(), 2);
    EXPECT_EQ(search.matches().at(0).position, 0);
    EXPECT_EQ(search.matches().at(1).position, 13);
}

TEST(ReaderSearch, RegularExpression)
{
    ReaderSearch search;
    ASSERT_TRUE(search.search(QStringLiteral("abc 123 def 456"),
                              QStringLiteral("\\d+"), regex()));
    ASSERT_EQ(search.count(), 2);
    EXPECT_EQ(search.matches().at(0).position, 4);
    EXPECT_EQ(search.matches().at(0).length, 3);
    EXPECT_EQ(search.matches().at(1).position, 12);

    ASSERT_TRUE(search.search(QStringLiteral("Word word"), QStringLiteral("word"), regex()));
    EXPECT_EQ(search.count(), 2);
    ASSERT_TRUE(search.search(QStringLiteral("Word word"), QStringLiteral("word"),
                              regex(true)));
    EXPECT_EQ(search.count(), 1);
}

TEST(ReaderSearch, InvalidRegularExpressionIsReported)
{
    ReaderSearch search;
    EXPECT_FALSE(search.search(QStringLiteral("text"), QStringLiteral("("), regex()));
    EXPECT_FALSE(search.ok());
    EXPECT_FALSE(search.errorString().isEmpty());
    EXPECT_EQ(search.count(), 0);
    EXPECT_EQ(search.current(), -1);

    const QString tooLong(ReaderSearch::kMaxRegexPatternLength + 1, QLatin1Char('a'));
    EXPECT_FALSE(search.search(QStringLiteral("text"), tooLong, regex()));
    EXPECT_FALSE(search.ok());
}

TEST(ReaderSearch, NavigationWrapsAround)
{
    ReaderSearch search;
    ASSERT_TRUE(search.search(QStringLiteral("a a a"), QStringLiteral("a"), literal()));
    ASSERT_EQ(search.count(), 3);
    EXPECT_EQ(search.current(), 0);

    EXPECT_EQ(search.next(), 1);
    EXPECT_EQ(search.next(), 2);
    EXPECT_EQ(search.next(), 0);
    EXPECT_EQ(search.previous(), 2);
    EXPECT_EQ(search.previous(), 1);
    EXPECT_EQ(search.previous(), 0);

    search.setCurrent(7);
    EXPECT_EQ(search.current(), 1);
}

TEST(ReaderSearch, EmptyTextAndQuery)
{
    ReaderSearch search;

    EXPECT_TRUE(search.search(QString(), QStringLiteral("anything"), literal()));
    EXPECT_EQ(search.count(), 0);
    EXPECT_EQ(search.current(), -1);
    EXPECT_EQ(search.next(), -1);
    EXPECT_EQ(search.previous(), -1);
    EXPECT_EQ(search.currentMatch(), nullptr);

    EXPECT_TRUE(search.search(QStringLiteral("some text"), QString(), literal()));
    EXPECT_EQ(search.count(), 0);

    search.setCurrent(0);
    EXPECT_EQ(search.current(), -1);
}

TEST(ReaderSearch, RegexInputLimitOnGuiThread)
{
    ReaderSearch search;
    const QString text(ReaderSearch::kMaxRegexGuiInputLength + 1, QLatin1Char('a'));
    EXPECT_FALSE(search.search(text, QStringLiteral("a+"), regex()));
    EXPECT_FALSE(search.ok());
    EXPECT_EQ(search.count(), 0);
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
