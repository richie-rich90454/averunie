#pragma once

#include <QVector>

#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"
#include "processing/accessibility/RemediationTypes.h"

namespace averunie {

/// Turns accessibility findings into reviewable remediation proposals and
/// applies the ones a user selects.
///
/// The engine is widget-free and always works on copies: the source document
/// and the file it came from are never modified. Every applied change is logged
/// with its exact previous value so it can be undone. Automated remediation
/// never claims PDF/UA certification.
class RemediationEngine
{
public:
    RemediationEngine() = default;

    /// Builds one proposal per finding that can be remediated reliably.
    [[nodiscard]] QVector<RemediationProposal> buildProposals(
        const Document &document, const QVector<AccessibilityFinding> &findings) const;

    /// Returns a remediated copy for review, leaving `document` untouched.
    [[nodiscard]] Document preview(const Document &document,
                                   const RemediationProposal &proposal) const;

    /// Applies only `proposals` to a copy of `document` and returns the result
    /// with an undo log.
    [[nodiscard]] RemediationResult apply(
        const Document &document, const QVector<RemediationProposal> &proposals) const;

    /// Restores the values recorded in `undoLog`, newest change first.
    [[nodiscard]] static Document undo(Document document,
                                       const QVector<AppliedRemediation> &undoLog);
};

} // namespace averunie
