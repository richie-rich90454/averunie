#include <gtest/gtest.h>

#include <QColor>
#include <QRectF>
#include <QString>
#include <QVector>

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"
#include "processing/accessibility/AccessibilityEngine.h"
#include "processing/accessibility/ContrastAnalyzer.h"
#include "processing/accessibility/RemediationEngine.h"
#include "processing/accessibility/RemediationTypes.h"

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

void addBlock(Page &page, Block block)
{
    block.id = static_cast<ObjectId>(page.blocks.size() + 1);
    page.blocks.append(std::move(block));
}

Block heading(const QString &text, int level)
{
    Block block;
    block.type = BlockType::Heading;
    block.text = text;
    block.headingLevel = level;
    return block;
}

Block paragraph(const QString &text, const QRectF &bounds)
{
    Block block;
    block.type = BlockType::Paragraph;
    block.text = text;
    block.bounds.normalized = bounds;
    block.bounds.valid = true;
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

bool hasFinding(const QVector<AccessibilityFinding> &findings, const QString &ruleId,
                FindingStatus status)
{
    return std::any_of(findings.cbegin(), findings.cend(),
                       [&](const AccessibilityFinding &finding) {
                           return finding.ruleId == ruleId && finding.status == status;
                       });
}

const AccessibilityFinding *findFinding(const QVector<AccessibilityFinding> &findings,
                                        const QString &ruleId)
{
    for (const AccessibilityFinding &finding : findings) {
        if (finding.ruleId == ruleId) {
            return &finding;
        }
    }
    return nullptr;
}

int countStatus(const QVector<AccessibilityFinding> &findings, FindingStatus status)
{
    return static_cast<int>(std::count_if(
        findings.cbegin(), findings.cend(),
        [status](const AccessibilityFinding &finding) { return finding.status == status; }));
}

struct RuleFixture
{
    const char *name;
    std::function<void(Document &)> mutate;
    const char *ruleId;
    FindingStatus status;
};

TEST(AccessibilityDepthTest, SingleProblemFixtures)
{
    const std::vector<RuleFixture> fixtures = {
        {"title",
         [](Document &document) { document.metadata.title.clear(); },
         "document/title", FindingStatus::Failed},
        {"language",
         [](Document &document) { document.metadata.language.clear(); },
         "document/language", FindingStatus::Failed},
        {"heading skip",
         [](Document &document) {
             addBlock(document.pages[0], heading(QStringLiteral("Top"), 1));
             addBlock(document.pages[0], heading(QStringLiteral("Deep"), 3));
         },
         "headings/sequence", FindingStatus::Failed},
        {"image alt",
         [](Document &document) { addBlock(document.pages[0], image(QString())); },
         "images/alt-text", FindingStatus::Failed},
        {"table header",
         [](Document &document) { addBlock(document.pages[0], table(false)); },
         "tables/headers", FindingStatus::Failed},
        {"link label",
         [](Document &document) { addBlock(document.pages[0], link(QString())); },
         "links/labels", FindingStatus::Failed},
        {"empty page",
         [](Document &document) {
             Page blank;
             blank.id = 2;
             blank.index = 1;
             document.pages.append(blank);
         },
         "pages/text", FindingStatus::NeedsReview},
        {"empty heading",
         [](Document &document) { addBlock(document.pages[0], heading(QString(), 2)); },
         "headings/empty", FindingStatus::Failed},
    };

    for (const RuleFixture &fixture : fixtures) {
        SCOPED_TRACE(fixture.name);
        Document document = makeDocument();
        fixture.mutate(document);

        const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);
        EXPECT_TRUE(hasFinding(findings, QString::fromLatin1(fixture.ruleId), fixture.status))
            << "expected " << fixture.ruleId << " to be "
            << findingStatusName(fixture.status).toStdString();
    }
}

TEST(AccessibilityDepthTest, CleanDocumentHasNoFailedOrReviewRules)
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
}

TEST(AccessibilityDepthTest, ReadingOrderPassesWhenStructureMatchesGeometry)
{
    Document document = makeDocument();
    Page &page = document.pages[0];
    addBlock(page, paragraph(QStringLiteral("First"), QRectF(0.0, 0.0, 0.5, 0.1)));
    addBlock(page, paragraph(QStringLiteral("Second"), QRectF(0.0, 0.2, 0.5, 0.1)));
    addBlock(page, paragraph(QStringLiteral("Third"), QRectF(0.0, 0.4, 0.5, 0.1)));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(
        document, {ReadingOrderHint{0, {1, 2, 3}}});

    const AccessibilityFinding *finding = findFinding(findings, QStringLiteral("reading-order/sequence"));
    ASSERT_NE(finding, nullptr);
    EXPECT_EQ(finding->status, FindingStatus::Passed);
    EXPECT_DOUBLE_EQ(finding->confidence.value, 1.0);
}

TEST(AccessibilityDepthTest, ReadingOrderFlagsOutOfOrderContent)
{
    Document document = makeDocument();
    Page &page = document.pages[0];
    addBlock(page, paragraph(QStringLiteral("First"), QRectF(0.0, 0.0, 0.5, 0.1)));
    addBlock(page, paragraph(QStringLiteral("Second"), QRectF(0.0, 0.2, 0.5, 0.1)));
    addBlock(page, paragraph(QStringLiteral("Third"), QRectF(0.0, 0.4, 0.5, 0.1)));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(
        document, {ReadingOrderHint{0, {2, 1, 3}}});

    const AccessibilityFinding *finding = findFinding(findings, QStringLiteral("reading-order/sequence"));
    ASSERT_NE(finding, nullptr);
    EXPECT_EQ(finding->status, FindingStatus::NeedsReview);
    EXPECT_EQ(finding->pageIndex, 0);
    EXPECT_EQ(finding->blockId, ObjectId{2});
    EXPECT_LT(finding->confidence.value, 1.0);
}

TEST(AccessibilityDepthTest, ReadingOrderIsUncertainWhenBlocksOverlap)
{
    Document document = makeDocument();
    Page &page = document.pages[0];
    addBlock(page, paragraph(QStringLiteral("First"), QRectF(0.1, 0.1, 0.6, 0.2)));
    addBlock(page, paragraph(QStringLiteral("Second"), QRectF(0.15, 0.15, 0.6, 0.2)));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(
        document, {ReadingOrderHint{0, {2, 1}}});

    const AccessibilityFinding *finding = findFinding(findings, QStringLiteral("reading-order/sequence"));
    ASSERT_NE(finding, nullptr);
    EXPECT_EQ(finding->status, FindingStatus::NeedsReview);
    EXPECT_LE(finding->confidence.value, 0.4);
}

TEST(AccessibilityDepthTest, ReadingOrderNeedsReviewWithoutGeometry)
{
    Document document = makeDocument();
    addBlock(document.pages[0], paragraph(QStringLiteral("No bounds"), QRectF()));

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(
        document, {ReadingOrderHint{0, {1}}});

    const AccessibilityFinding *finding = findFinding(findings, QStringLiteral("reading-order/sequence"));
    ASSERT_NE(finding, nullptr);
    EXPECT_EQ(finding->status, FindingStatus::NeedsReview);
    EXPECT_LT(finding->confidence.value, 0.5);
}

const RemediationProposal *findProposal(const QVector<RemediationProposal> &proposals,
                                        RemediationKind kind)
{
    for (const RemediationProposal &proposal : proposals) {
        if (proposal.kind == kind) {
            return &proposal;
        }
    }
    return nullptr;
}

TEST(AccessibilityDepthTest, ContrastRemediationMeetsRatioAndIsReversible)
{
    Document document = makeDocument();
    Block block;
    block.id = 1;
    block.type = BlockType::Paragraph;
    block.text = QStringLiteral("Low contrast");
    TextSpan span;
    span.id = 10;
    span.text = QStringLiteral("Low contrast");
    span.fontSize = 12.0;
    span.color = QColor(0x99, 0x99, 0x99);
    block.spans.append(span);
    document.pages[0].blocks.append(block);

    const QVector<AccessibilityFinding> findings = ContrastAnalyzer().analyzeDocument(document);
    const QVector<RemediationProposal> proposals =
        RemediationEngine().buildProposals(document, findings);

    const RemediationProposal *proposal = findProposal(proposals, RemediationKind::AdjustTextColor);
    ASSERT_NE(proposal, nullptr);
    EXPECT_EQ(proposal->blockId, ObjectId{1});
    EXPECT_EQ(proposal->spanIndex, 0);
    EXPECT_LT(proposal->beforeRatio, 4.5);
    EXPECT_GE(proposal->afterRatio, 4.5);
    EXPECT_NE(proposal->before, proposal->after);
    EXPECT_GE(ContrastAnalyzer::contrastRatio(QColor::fromString(proposal->after), QColor(Qt::white)),
              4.5);

    const RemediationResult result =
        RemediationEngine().apply(document, QVector<RemediationProposal>{*proposal});
    ASSERT_EQ(result.undoLog.size(), 1);

    const QColor applied = result.document.pages[0].blocks[0].spans[0].color;
    EXPECT_GE(ContrastAnalyzer::contrastRatio(applied, QColor(Qt::white)), 4.5);

    const Document restored = RemediationEngine::undo(result.document, result.undoLog);
    EXPECT_EQ(restored.pages[0].blocks[0].spans[0].color, QColor(0x99, 0x99, 0x99));
}

} // namespace
} // namespace averunie
