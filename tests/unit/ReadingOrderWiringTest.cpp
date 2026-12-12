#include <gtest/gtest.h>

#include <QApplication>
#include <QListWidget>
#include <QRectF>
#include <QString>
#include <QVector>

#include <utility>

#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"
#include "pdf/accessibility/PdfStructureReport.h"
#include "processing/accessibility/AccessibilityEngine.h"
#include "processing/accessibility/RemediationEngine.h"
#include "processing/accessibility/RemediationTypes.h"
#include "ui/accessibility/AccessibilityPage.h"

namespace averunie {
namespace {

QApplication &application()
{
    static int argc = 1;
    static char name[] = "ReadingOrderWiringTest";
    static char *argv[] = {name, nullptr};
    static QApplication instance(argc, argv);
    return instance;
}

void addBlock(Page &page, ObjectId id, int readingOrder, double top)
{
    Block block;
    block.id = id;
    block.type = BlockType::Paragraph;
    block.text = QStringLiteral("Block %1").arg(id);
    block.readingOrder = readingOrder;
    block.bounds.normalized = QRectF(0.0, top, 0.5, 0.1);
    block.bounds.valid = true;
    page.blocks.append(block);
}

/// One page whose block vector is out of visual order: the blocks are stored
/// as 3, 1, 2 while the eye reads 1, 2, 3 from top to bottom.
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
    page.plainText = QStringLiteral("Block 1 Block 2 Block 3");
    addBlock(page, 3, 3, 0.4);
    addBlock(page, 1, 1, 0.0);
    addBlock(page, 2, 2, 0.2);
    document.pages.append(page);
    return document;
}

const AccessibilityFinding *findReadingOrder(const QVector<AccessibilityFinding> &findings)
{
    for (const AccessibilityFinding &finding : findings) {
        if (finding.ruleId == QStringLiteral("reading-order/sequence")) {
            return &finding;
        }
    }
    return nullptr;
}

QVector<ObjectId> blockIds(const Page &page)
{
    QVector<ObjectId> ids;
    ids.reserve(page.blocks.size());
    for (const Block &block : page.blocks) {
        ids.append(block.id);
    }
    return ids;
}

void addStructureElement(PdfStructureReport &report, int pageIndex, QVector<int> mcids)
{
    StructureElement element;
    element.index = report.tree.elements.size();
    element.role = QStringLiteral("P");
    element.roleKind = StructureRole::Paragraph;
    element.pageIndex = pageIndex;
    element.mcids = std::move(mcids);
    report.tree.elements.append(element);
}

TEST(ReadingOrderWiringTest, StructureHintTriggersReadingOrderRule)
{
    const Document document = makeDocument();

    const QVector<AccessibilityFinding> findings =
        AccessibilityEngine().evaluate(document, {ReadingOrderHint{0, {3, 1, 2}}});

    const AccessibilityFinding *finding = findReadingOrder(findings);
    ASSERT_NE(finding, nullptr);
    EXPECT_EQ(finding->status, FindingStatus::NeedsReview);
    EXPECT_EQ(finding->pageIndex, 0);
}

TEST(ReadingOrderWiringTest, EmptyHintSetDoesNotTriggerReadingOrderRule)
{
    const Document document = makeDocument();

    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document, {});

    EXPECT_EQ(findReadingOrder(findings), nullptr);
}

TEST(ReadingOrderWiringTest, StructureReportHintsMapToPages)
{
    Document document = makeDocument();
    Page second;
    second.id = 2;
    second.index = 1;
    second.plainText = QStringLiteral("Second page");
    addBlock(second, 2001, 1, 0.0);
    document.pages.append(second);

    PdfStructureReport report;
    addStructureElement(report, 0, {0, 1});
    addStructureElement(report, 0, {2});
    addStructureElement(report, 1, {0});

    const QVector<ReadingOrderHint> hints = readingOrderHintsFromStructure(report, document);

    ASSERT_EQ(hints.size(), 2);
    EXPECT_EQ(hints[0].pageIndex, 0);
    EXPECT_EQ(hints[0].blockIds, (QVector<ObjectId>{1, 2, 3}));
    EXPECT_EQ(hints[1].pageIndex, 1);
    EXPECT_EQ(hints[1].blockIds, (QVector<ObjectId>{2001}));
}

TEST(ReadingOrderWiringTest, ReadingOrderRemediationReordersAndUndoRestores)
{
    const Document document = makeDocument();
    const QVector<AccessibilityFinding> findings =
        AccessibilityEngine().evaluate(document, {ReadingOrderHint{0, {3, 1, 2}}});

    const QVector<RemediationProposal> proposals =
        RemediationEngine().buildProposals(document, findings);

    const RemediationProposal *proposal = nullptr;
    for (const RemediationProposal &candidate : proposals) {
        if (candidate.kind == RemediationKind::ReorderReadingOrder) {
            proposal = &candidate;
            break;
        }
    }
    ASSERT_NE(proposal, nullptr);
    EXPECT_EQ(proposal->pageIndex, 0);
    EXPECT_EQ(proposal->before, QStringLiteral("3,1,2"));
    EXPECT_EQ(proposal->after, QStringLiteral("1,2,3"));

    const Document preview = RemediationEngine().preview(document, *proposal);
    EXPECT_EQ(blockIds(preview.pages[0]), (QVector<ObjectId>{1, 2, 3}));
    EXPECT_EQ(blockIds(document.pages[0]), (QVector<ObjectId>{3, 1, 2}));

    const RemediationResult result =
        RemediationEngine().apply(document, QVector<RemediationProposal>{*proposal});
    ASSERT_EQ(result.undoLog.size(), 1);
    EXPECT_EQ(result.undoLog[0].kind, RemediationKind::ReorderReadingOrder);
    EXPECT_EQ(blockIds(result.document.pages[0]), (QVector<ObjectId>{1, 2, 3}));

    const Document restored = RemediationEngine::undo(result.document, result.undoLog);
    EXPECT_EQ(blockIds(restored.pages[0]), (QVector<ObjectId>{3, 1, 2}));
}

TEST(ReadingOrderWiringTest, AccessibilityPagePassesHintsToEngine)
{
    (void)application();

    AccessibilityPage page;
    page.setDocument(makeDocument());

    auto *list = page.findChild<QListWidget *>(QStringLiteral("findingsList"));
    ASSERT_NE(list, nullptr);
    const auto showsReadingOrder = [list]() {
        for (int row = 0; row < list->count(); ++row) {
            if (list->item(row)->text().contains(
                    QStringLiteral("Reading order follows the visual order"))) {
                return true;
            }
        }
        return false;
    };

    EXPECT_FALSE(showsReadingOrder());
    page.setStructureHints({ReadingOrderHint{0, {3, 1, 2}}});
    EXPECT_TRUE(showsReadingOrder());
    page.setStructureHints({});
    EXPECT_FALSE(showsReadingOrder());
}

} // namespace
} // namespace averunie
