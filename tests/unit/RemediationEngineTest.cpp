#include <gtest/gtest.h>

#include <QString>

#include "core/domain/DocumentModel.h"
#include "processing/accessibility/AccessibilityEngine.h"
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

    Page page;
    page.id = 1;
    page.index = 0;
    page.plainText = QStringLiteral("Hello world");

    Block image;
    image.id = 1;
    image.type = BlockType::Image;
    page.blocks.append(image);

    Block heading;
    heading.id = 2;
    heading.type = BlockType::Heading;
    heading.headingLevel = 2;
    heading.text = QStringLiteral("Section");
    page.blocks.append(heading);

    Block table;
    table.id = 3;
    table.type = BlockType::Table;
    table.table.rows = 2;
    table.table.columns = 2;
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            TableCell cell;
            cell.row = row;
            cell.column = column;
            cell.text = QStringLiteral("r%1c%2").arg(row).arg(column);
            table.table.cells.append(cell);
        }
    }
    page.blocks.append(table);

    Block link;
    link.id = 4;
    link.type = BlockType::Link;
    link.link.uri = QStringLiteral("https://example.com");
    page.blocks.append(link);

    document.pages.append(page);
    return document;
}

QVector<RemediationProposal> buildProposals(const Document &document)
{
    const QVector<AccessibilityFinding> findings = AccessibilityEngine().evaluate(document);
    return RemediationEngine().buildProposals(document, findings);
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

} // namespace

TEST(RemediationEngineTest, BuildsProposalsForMissingTitleAndLanguage)
{
    const Document document = makeDocument();
    const QVector<RemediationProposal> proposals = buildProposals(document);

    const RemediationProposal *title = findProposal(proposals, RemediationKind::SetDocumentTitle);
    ASSERT_NE(title, nullptr);
    EXPECT_TRUE(title->before.isEmpty());
    EXPECT_FALSE(title->after.isEmpty());

    const RemediationProposal *language =
        findProposal(proposals, RemediationKind::SetDocumentLanguage);
    ASSERT_NE(language, nullptr);
    EXPECT_TRUE(language->before.isEmpty());
    EXPECT_FALSE(language->after.isEmpty());
}

TEST(RemediationEngineTest, BuildsProposalForMissingImageAltText)
{
    const Document document = makeDocument();
    const QVector<RemediationProposal> proposals = buildProposals(document);

    const RemediationProposal *alt = findProposal(proposals, RemediationKind::AddImageAltText);
    ASSERT_NE(alt, nullptr);
    EXPECT_TRUE(alt->before.isEmpty());
    EXPECT_FALSE(alt->after.isEmpty());
    EXPECT_EQ(alt->pageIndex, 0);
    EXPECT_EQ(alt->blockId, ObjectId{1});
}

TEST(RemediationEngineTest, PreviewDoesNotModifySourceDocument)
{
    const Document document = makeDocument();
    const QVector<RemediationProposal> proposals = buildProposals(document);
    const RemediationProposal *title = findProposal(proposals, RemediationKind::SetDocumentTitle);
    ASSERT_NE(title, nullptr);

    const Document preview = RemediationEngine().preview(document, *title);

    EXPECT_TRUE(document.metadata.title.isEmpty());
    EXPECT_FALSE(preview.metadata.title.isEmpty());
}

TEST(RemediationEngineTest, ApplyChangesOnlySelectedProposals)
{
    const Document document = makeDocument();
    const QVector<RemediationProposal> proposals = buildProposals(document);
    const RemediationProposal *title = findProposal(proposals, RemediationKind::SetDocumentTitle);
    ASSERT_NE(title, nullptr);

    const RemediationResult result =
        RemediationEngine().apply(document, QVector<RemediationProposal>{*title});

    EXPECT_FALSE(result.document.metadata.title.isEmpty());
    EXPECT_TRUE(result.document.metadata.language.isEmpty());
    ASSERT_EQ(result.undoLog.size(), 1);
    EXPECT_EQ(result.undoLog[0].kind, RemediationKind::SetDocumentTitle);
}

TEST(RemediationEngineTest, UndoRestoresOriginalValues)
{
    const Document document = makeDocument();
    const QVector<RemediationProposal> proposals = buildProposals(document);
    const RemediationProposal *title = findProposal(proposals, RemediationKind::SetDocumentTitle);
    const RemediationProposal *language =
        findProposal(proposals, RemediationKind::SetDocumentLanguage);
    const RemediationProposal *alt = findProposal(proposals, RemediationKind::AddImageAltText);
    ASSERT_NE(title, nullptr);
    ASSERT_NE(language, nullptr);
    ASSERT_NE(alt, nullptr);

    const RemediationResult result = RemediationEngine().apply(
        document, QVector<RemediationProposal>{*title, *language, *alt});
    ASSERT_EQ(result.undoLog.size(), 3);

    const Document restored = RemediationEngine::undo(result.document, result.undoLog);

    EXPECT_EQ(restored.metadata.title, document.metadata.title);
    EXPECT_EQ(restored.metadata.language, document.metadata.language);
    EXPECT_EQ(restored.pages[0].blocks[0].image.altText, document.pages[0].blocks[0].image.altText);
}

TEST(RemediationEngineTest, UndoRestoresTableHeaderCells)
{
    const Document document = makeDocument();
    const QVector<RemediationProposal> proposals = buildProposals(document);
    const RemediationProposal *table = findProposal(proposals, RemediationKind::MarkTableHeaders);
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->blockId, ObjectId{3});

    const RemediationResult result =
        RemediationEngine().apply(document, QVector<RemediationProposal>{*table});
    ASSERT_EQ(result.undoLog.size(), 1);

    const Block &changed = result.document.pages[0].blocks[2];
    for (const TableCell &cell : changed.table.cells) {
        EXPECT_EQ(cell.header, cell.row == 0);
    }

    const Document restored = RemediationEngine::undo(result.document, result.undoLog);
    for (const TableCell &cell : restored.pages[0].blocks[2].table.cells) {
        EXPECT_FALSE(cell.header);
    }
}

} // namespace averunie
