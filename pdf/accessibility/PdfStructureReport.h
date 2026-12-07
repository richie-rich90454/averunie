#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include "core/domain/AccessibilityFinding.h"
#include "pdf/accessibility/PdfStructureTree.h"

namespace averunie {

/// The checks the structure report evaluates. Each one maps to a stable rule
/// identifier in the produced findings.
enum class StructureCheck
{
    DocumentTitle,
    DocumentLanguage,
    MarkInfo,
    TaggedStructure,
    HeadingHierarchy,
    FigureAltText,
    TableHeaders,
    LinkDescriptions,
    ReadingOrder,
    FormFieldLabels
};

/// The first problem found in a heading level sequence.
///
/// Indices refer to positions in the level vector passed to
/// validateHeadingSequence, not to structure element indices.
struct HeadingSequenceResult
{
    /// First level outside 1..6.
    int invalidLevelIndex = -1;
    /// First heading that jumps more than one level deeper than its predecessor.
    int skipIndex = -1;
    /// Set when the first heading is deeper than H1: a review problem, not a
    /// hard failure, because a document may legitimately start below H1.
    int firstHeadingIndex = -1;

    [[nodiscard]] bool isValid() const
    {
        return invalidLevelIndex < 0 && skipIndex < 0 && firstHeadingIndex < 0;
    }
};

[[nodiscard]] HeadingSequenceResult validateHeadingSequence(const QVector<int> &levels);

/// The outcome of evaluating one structure tree.
///
/// Findings are ordinary AccessibilityFinding values so they can be shown next
/// to document-model findings. Automated inspection never certifies PDF/UA
/// conformance, and the summary always says so.
struct PdfStructureReport
{
    PdfStructureTree tree;
    QVector<AccessibilityFinding> findings;
    QStringList notes;

    [[nodiscard]] int count(FindingStatus status) const;
    [[nodiscard]] int passedCount() const;
    [[nodiscard]] int failedCount() const;
    [[nodiscard]] int needsReviewCount() const;
    [[nodiscard]] QString summary() const;

    /// Always false: this report is an automated inspection, not a
    /// conformance determination or certification.
    [[nodiscard]] bool claimsPdfUaCertification() const { return false; }
};

/// Evaluates a structure tree against the PDF accessibility checks.
class PdfStructureAnalyzer
{
public:
    PdfStructureAnalyzer() = default;

    [[nodiscard]] static PdfStructureReport evaluate(const PdfStructureTree &tree);

    /// The stable identifiers of every rule the analyzer evaluates.
    [[nodiscard]] static QStringList ruleIds();
};

} // namespace averunie
