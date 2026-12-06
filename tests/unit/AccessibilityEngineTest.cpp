#include <gtest/gtest.h>

#include <QString>
#include <QVector>

#include <algorithm>
#include <utility>

#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"
#include "processing/accessibility/AccessibilityEngine.h"

namespace averunie {
namespace {

Document makeDocument()
{
    Document document;
    document.sourcePath = QStringLiteral("example.pdf");
    document.displayName = QStringLiteral("example.pdf");
    document.format = QStringLiteral("pdf");
    document.metadata.title = QStringLiteral("Example document");
    document.metadata.language = QStringLiteral("en-US");

    Page page;
    page.id = 1;
    page.index = 0;
    page.plainText = QStringLiteral("Hello world");
    document.pages.append(page);
    return document;
}

Block heading(const QString &text, int level)
{
    Block block;
    block.type = BlockType::Heading;
    block.text = text;
    block.headingLevel = level;
    return block;
}

Block image(const QString &altText)
{
    Block block;
    block.type = BlockType::Image;
    block.image.altText = altText;
    return block;
}

Block table(bool headerRow)
{
    Block block;
    block.type = BlockType::Table;
    block.table.rows = 2;
    block.table.columns = 2;
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            TableCell cell;
            cell.row = row;
            cell.column = column;
            cell.header = headerRow && row == 0;
            cell.text = QStringLiteral("r%1c%2").arg(row).arg(column);
            block.table.cells.append(cell);
        }
    }
    return block;
}

Block link(const QString &label)
{
    Block block;
    block.type = BlockType::Link;
    block.link.label = label;
    return block;
}

void addBlock(Page &page, Block block)
{
    block.id = static_cast<ObjectId>(page.blocks.size() + 1);
    page.blocks.append(std::move(block));
}

bool hasFinding(const QVector<AccessibilityFinding> &findings, const char *ruleId, FindingStatus status)
{
    return std::any_of(findings.cbegin(), findings.cend(), [&](const AccessibilityFinding &finding) {
        return finding.ruleId == QString::fromLatin1(ruleId) && finding.status == status;
    });
}

int countStatus(const QVector<AccessibilityFinding> &findings, FindingStatus status)
{
    return static_cast<int>(std::count_if(
        findings.cbegin(), findings.cend(),
        [status](const AccessibilityFinding &finding) { return finding.status == status; }));
}

} // namespace

TEST(AccessibilityEngineTest, CleanDocumentProducesNoFailures)
{
    Document document = makeDocument();
    Page &page = document.pages[0];
    addBlock(page, heading(QStringLiteral("Introduction"), 1));
    addBlock(page, heading(QStringLiteral("Details"), 2));
    addBlock(page, image(QStringLiteral("A flow chart of the process")));
    addBlock(page, table(true));
    addBlock(page, link(QStringLiteral("Project website")));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);

    EXPECT_EQ(countStatus(findings, FindingStatus::Failed), 0);
    EXPECT_EQ(countStatus(findings, FindingStatus::NeedsReview), 0);
    EXPECT_TRUE(hasFinding(findings, "document/title", FindingStatus::Passed));
    EXPECT_TRUE(hasFinding(findings, "document/language", FindingStatus::Passed));
    EXPECT_TRUE(hasFinding(findings, "headings/sequence", FindingStatus::Passed));
    EXPECT_TRUE(hasFinding(findings, "headings/empty", FindingStatus::Passed));
    EXPECT_TRUE(hasFinding(findings, "images/alt-text", FindingStatus::Passed));
    EXPECT_TRUE(hasFinding(findings, "tables/headers", FindingStatus::Passed));
    EXPECT_TRUE(hasFinding(findings, "links/labels", FindingStatus::Passed));
    EXPECT_TRUE(hasFinding(findings, "pages/text", FindingStatus::Passed));
}

TEST(AccessibilityEngineTest, MissingTitleAndLanguageAreReported)
{
    Document document = makeDocument();
    document.metadata.title.clear();
    document.metadata.language.clear();

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);

    EXPECT_TRUE(hasFinding(findings, "document/title", FindingStatus::Failed));
    EXPECT_TRUE(hasFinding(findings, "document/language", FindingStatus::Failed));
}

TEST(AccessibilityEngineTest, SkippedHeadingLevelIsReported)
{
    Document document = makeDocument();
    Page &page = document.pages[0];
    addBlock(page, heading(QStringLiteral("Top"), 1));
    addBlock(page, heading(QStringLiteral("Deep"), 3));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);

    EXPECT_TRUE(hasFinding(findings, "headings/sequence", FindingStatus::Failed));
}

TEST(AccessibilityEngineTest, MissingImageAltTextIsReported)
{
    Document document = makeDocument();
    addBlock(document.pages[0], image(QString()));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);

    EXPECT_TRUE(hasFinding(findings, "images/alt-text", FindingStatus::Failed));
}

TEST(AccessibilityEngineTest, TableWithoutHeaderCellsIsReported)
{
    Document document = makeDocument();
    addBlock(document.pages[0], table(false));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);

    EXPECT_TRUE(hasFinding(findings, "tables/headers", FindingStatus::Failed));
}

TEST(AccessibilityEngineTest, EmptyHeadingIsReported)
{
    Document document = makeDocument();
    addBlock(document.pages[0], heading(QString(), 2));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);

    EXPECT_TRUE(hasFinding(findings, "headings/empty", FindingStatus::Failed));
}

TEST(AccessibilityEngineTest, LinkWithoutLabelIsReported)
{
    Document document = makeDocument();
    addBlock(document.pages[0], link(QString()));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);

    EXPECT_TRUE(hasFinding(findings, "links/labels", FindingStatus::Failed));
}

TEST(AccessibilityEngineTest, PageWithoutTextIsReported)
{
    Document document = makeDocument();
    document.pages[0].plainText.clear();
    addBlock(document.pages[0], image(QStringLiteral("An illustration")));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);

    EXPECT_TRUE(hasFinding(findings, "pages/text", FindingStatus::Failed));
}

TEST(AccessibilityEngineTest, BlankPageNeedsReview)
{
    Document document = makeDocument();
    document.pages[0].plainText.clear();

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);

    EXPECT_TRUE(hasFinding(findings, "pages/text", FindingStatus::NeedsReview));
}

} // namespace averunie
