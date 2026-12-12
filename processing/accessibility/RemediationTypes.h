#pragma once

#include <QString>
#include <QVector>

#include "core/domain/DocumentModel.h"

namespace averunie {

/// The kind of change a remediation makes to the in-memory document model.
enum class RemediationKind
{
    SetDocumentTitle,
    SetDocumentLanguage,
    AddImageAltText,
    FixHeadingLevel,
    MarkTableHeaders,
    ImproveLinkDescription,
    AdjustTextColor,
    ReorderReadingOrder,
    SetDocumentMetadata
};

/// One reviewable change derived from an accessibility finding.
///
/// A proposal never touches the document by itself: it carries the value found
/// in the document in `before` and the proposed value in `after`, so a person
/// can compare both before anything is applied.
struct RemediationProposal
{
    QString id;
    RemediationKind kind = RemediationKind::SetDocumentMetadata;
    QString description;
    /// Zero-based page index, or -1 for a document-level proposal.
    int pageIndex = -1;
    /// Stable identifier of the affected block, or 0 when none applies.
    ObjectId blockId = 0;
    /// Index of the affected text span inside the block, or -1 when none.
    int spanIndex = -1;
    QString before;
    QString after;
    /// Contrast ratios around a color change, zero for other kinds.
    double beforeRatio = 0.0;
    double afterRatio = 0.0;
    Confidence confidence;
    bool reversible = true;
};

/// The record of one applied change.
///
/// `before` and `after` hold the exact values needed to restore the previous
/// state; they are not display text. A table header change stores the header
/// cell coordinates, for example.
struct AppliedRemediation
{
    QString proposalId;
    RemediationKind kind = RemediationKind::SetDocumentMetadata;
    int pageIndex = -1;
    ObjectId blockId = 0;
    int spanIndex = -1;
    QString before;
    QString after;
};

/// A remediated copy of a document together with the log that can undo it.
struct RemediationResult
{
    Document document;
    QVector<AppliedRemediation> undoLog;
};

} // namespace averunie
