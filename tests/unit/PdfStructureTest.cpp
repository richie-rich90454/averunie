#include <gtest/gtest.h>

#include "pdf/accessibility/PdfStructureReport.h"
#include "pdf/accessibility/PdfStructureTree.h"

namespace {

using averunie::AccessibilityFinding;
using averunie::FindingStatus;
using averunie::HeadingSequenceResult;
using averunie::PdfStructureAnalyzer;
using averunie::PdfStructureReport;
using averunie::PdfStructureTree;
using averunie::StructureElement;
using averunie::StructureFormField;
using averunie::StructureLimits;
using averunie::StructureNode;
using averunie::StructureRole;
using averunie::buildStructureTree;
using averunie::classifyStructureRole;
using averunie::structureHeadingLevel;
using averunie::validateHeadingSequence;

StructureNode makeNode(const QString &role, QVector<int> kids = {}, QVector<int> mcids = {},
                       const QString &alt = QString())
{
    StructureNode node;
    node.role = role;
    node.kids = std::move(kids);
    node.mcids = std::move(mcids);
    node.altText = alt;
    return node;
}

const AccessibilityFinding *findRule(const PdfStructureReport &report, const QString &ruleId)
{
    for (const AccessibilityFinding &finding : report.findings) {
        if (finding.ruleId == ruleId) {
            return &finding;
        }
    }
    return nullptr;
}

int countRuleStatus(const PdfStructureReport &report, const QString &ruleId, FindingStatus status)
{
    int count = 0;
    for (const AccessibilityFinding &finding : report.findings) {
        if (finding.ruleId == ruleId && finding.status == status) {
            ++count;
        }
    }
    return count;
}

PdfStructureTree taggedTree(QVector<StructureNode> nodes, QVector<int> roots)
{
    PdfStructureTree tree = buildStructureTree(nodes, roots);
    tree.tagged = true;
    tree.hasMarkInfo = true;
    tree.marked = true;
    tree.documentTitle = QStringLiteral("Test document");
    tree.documentLanguage = QStringLiteral("en-US");
    return tree;
}

} // namespace

TEST(StructureRoleClassification, MapsKnownPdfRoles)
{
    EXPECT_EQ(classifyStructureRole(QStringLiteral("Document")), StructureRole::Document);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("/P")), StructureRole::Paragraph);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("H1")), StructureRole::Heading);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("/H6")), StructureRole::Heading);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("Figure")), StructureRole::Figure);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("Table")), StructureRole::Table);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("TH")), StructureRole::TableHeader);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("TD")), StructureRole::TableData);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("TR")), StructureRole::TableRow);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("L")), StructureRole::List);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("LI")), StructureRole::ListItem);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("Link")), StructureRole::Link);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("Span")), StructureRole::Span);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("Sect")), StructureRole::Section);
}

TEST(StructureRoleClassification, KeepsUnknownRolesUnclassified)
{
    EXPECT_EQ(classifyStructureRole(QString()), StructureRole::Unknown);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("H7")), StructureRole::Other);
    EXPECT_EQ(classifyStructureRole(QStringLiteral("SomethingNew")), StructureRole::Other);
}

TEST(StructureRoleClassification, ReadsHeadingLevels)
{
    EXPECT_EQ(structureHeadingLevel(QStringLiteral("H1")), 1);
    EXPECT_EQ(structureHeadingLevel(QStringLiteral("/H3")), 3);
    EXPECT_EQ(structureHeadingLevel(QStringLiteral("H6")), 6);
    EXPECT_EQ(structureHeadingLevel(QStringLiteral("H")), 0);
    EXPECT_EQ(structureHeadingLevel(QStringLiteral("H7")), 0);
    EXPECT_EQ(structureHeadingLevel(QStringLiteral("P")), 0);
}

TEST(HeadingSequenceValidation, AcceptsSequentialLevels)
{
    const HeadingSequenceResult result = validateHeadingSequence({1, 2, 3, 2, 1});
    EXPECT_TRUE(result.isValid());
}

TEST(HeadingSequenceValidation, ReportsSkippedLevel)
{
    const HeadingSequenceResult result = validateHeadingSequence({1, 3});
    EXPECT_EQ(result.skipIndex, 1);
    EXPECT_EQ(result.invalidLevelIndex, -1);
    EXPECT_EQ(result.firstHeadingIndex, -1);
}

TEST(HeadingSequenceValidation, FlagsFirstHeadingBelowH1ForReview)
{
    const HeadingSequenceResult result = validateHeadingSequence({2, 3});
    EXPECT_EQ(result.firstHeadingIndex, 0);
    EXPECT_EQ(result.skipIndex, -1);
}

TEST(HeadingSequenceValidation, RejectsLevelsOutsideOneToSix)
{
    const HeadingSequenceResult result = validateHeadingSequence({1, 7});
    EXPECT_EQ(result.invalidLevelIndex, 1);
}

TEST(StructureBuilding, CutsCyclicReferences)
{
    const QVector<StructureNode> nodes{makeNode(QStringLiteral("Document"), {1}),
                                      makeNode(QStringLiteral("Sect"), {0})};
    const PdfStructureTree tree = buildStructureTree(nodes, {0});

    EXPECT_TRUE(tree.cycleDetected);
    EXPECT_EQ(tree.elements.size(), 2);
    EXPECT_GT(tree.truncatedBranches, 0);
}

TEST(StructureBuilding, CutsSelfReference)
{
    const QVector<StructureNode> nodes{makeNode(QStringLiteral("Sect"), {0})};
    const PdfStructureTree tree = buildStructureTree(nodes, {0});

    EXPECT_TRUE(tree.cycleDetected);
    EXPECT_EQ(tree.elements.size(), 1);
}

TEST(StructureBuilding, EnforcesDepthLimit)
{
    QVector<StructureNode> nodes;
    for (int index = 0; index < 100; ++index) {
        nodes.append(makeNode(QStringLiteral("Sect"), index + 1 < 100 ? QVector<int>{index + 1}
                                                                    : QVector<int>{}));
    }
    StructureLimits limits;
    limits.maxDepth = 8;
    const PdfStructureTree tree = buildStructureTree(nodes, {0}, limits);

    EXPECT_LE(tree.maxDepth, 8);
    EXPECT_LE(tree.elements.size(), 8);
    EXPECT_GT(tree.truncatedBranches, 0);
}

TEST(StructureBuilding, DropsDuplicateReferences)
{
    const QVector<StructureNode> nodes{makeNode(QStringLiteral("Document"), {1, 1}),
                                      makeNode(QStringLiteral("P"), {}, {0})};
    const PdfStructureTree tree = buildStructureTree(nodes, {0});

    EXPECT_EQ(tree.elements.size(), 2);
    EXPECT_GT(tree.truncatedBranches, 0);
}

TEST(StructureFindings, ReportsDocumentLevelProblemsOnEmptyTree)
{
    const PdfStructureReport report = PdfStructureAnalyzer::evaluate(PdfStructureTree{});

    ASSERT_NE(findRule(report, QStringLiteral("pdf-structure/title")), nullptr);
    EXPECT_EQ(findRule(report, QStringLiteral("pdf-structure/title"))->status, FindingStatus::Failed);
    EXPECT_EQ(findRule(report, QStringLiteral("pdf-structure/language"))->status, FindingStatus::Failed);
    EXPECT_EQ(findRule(report, QStringLiteral("pdf-structure/marked"))->status, FindingStatus::Failed);
    EXPECT_EQ(findRule(report, QStringLiteral("pdf-structure/tagged"))->status, FindingStatus::Failed);
    EXPECT_EQ(findRule(report, QStringLiteral("pdf-structure/headings"))->status,
              FindingStatus::NotApplicable);
    EXPECT_FALSE(report.claimsPdfUaCertification());
    EXPECT_TRUE(report.summary().contains(QStringLiteral("not a PDF/UA")));
}

TEST(StructureFindings, FiguresNeedAlternativeText)
{
    PdfStructureTree tree = taggedTree({makeNode(QStringLiteral("Figure"))}, {0});
    PdfStructureReport report = PdfStructureAnalyzer::evaluate(tree);
    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/figure-alt"), FindingStatus::Failed), 1);

    tree = taggedTree({makeNode(QStringLiteral("Figure"), {}, {}, QStringLiteral("A chart"))}, {0});
    report = PdfStructureAnalyzer::evaluate(tree);
    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/figure-alt"), FindingStatus::Passed), 1);
}

TEST(StructureFindings, TablesNeedHeaderCells)
{
    PdfStructureTree tree = taggedTree(
        {makeNode(QStringLiteral("Table"), {1}), makeNode(QStringLiteral("TR"), {2}),
         makeNode(QStringLiteral("TD"), {}, {0})},
        {0});
    PdfStructureReport report = PdfStructureAnalyzer::evaluate(tree);
    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/table-headers"), FindingStatus::Failed), 1);

    tree = taggedTree(
        {makeNode(QStringLiteral("Table"), {1}), makeNode(QStringLiteral("TR"), {2}),
         makeNode(QStringLiteral("TH"), {}, {0})},
        {0});
    report = PdfStructureAnalyzer::evaluate(tree);
    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/table-headers"), FindingStatus::Passed), 1);
}

TEST(StructureFindings, LinksNeedContentOrAlternativeText)
{
    PdfStructureTree tree = taggedTree({makeNode(QStringLiteral("Link"))}, {0});
    PdfStructureReport report = PdfStructureAnalyzer::evaluate(tree);
    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/link-description"), FindingStatus::Failed), 1);

    tree = taggedTree({makeNode(QStringLiteral("Link"), {}, {3})}, {0});
    report = PdfStructureAnalyzer::evaluate(tree);
    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/link-description"), FindingStatus::Passed), 1);
}

TEST(StructureFindings, FormFieldsNeedTooltips)
{
    PdfStructureTree tree;
    tree.formFields.append(StructureFormField{QStringLiteral("person.name"), QString(), -1});
    PdfStructureReport report = PdfStructureAnalyzer::evaluate(tree);
    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/form-labels"), FindingStatus::Failed), 1);

    tree.formFields.first().tooltip = QStringLiteral("Full name");
    report = PdfStructureAnalyzer::evaluate(tree);
    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/form-labels"), FindingStatus::Passed), 1);
}

TEST(StructureFindings, HeadingSkipsAreReported)
{
    const PdfStructureTree tree = taggedTree(
        {makeNode(QStringLiteral("Document"), {1, 2, 3}), makeNode(QStringLiteral("H1"), {}, {0}),
         makeNode(QStringLiteral("H2"), {}, {1}), makeNode(QStringLiteral("H4"), {}, {2})},
        {0});
    const PdfStructureReport report = PdfStructureAnalyzer::evaluate(tree);

    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/headings"), FindingStatus::Failed), 1);
}

TEST(StructureFindings, FirstHeadingBelowH1NeedsReview)
{
    const PdfStructureTree tree = taggedTree(
        {makeNode(QStringLiteral("Document"), {1}), makeNode(QStringLiteral("H2"), {}, {0})}, {0});
    const PdfStructureReport report = PdfStructureAnalyzer::evaluate(tree);

    EXPECT_EQ(countRuleStatus(report, QStringLiteral("pdf-structure/headings"), FindingStatus::NeedsReview), 1);
}
