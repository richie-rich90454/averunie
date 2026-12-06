#pragma once

#include <QString>

#include "core/domain/DocumentModel.h"

namespace averunie {

/// How much a finding can affect a user who relies on assistive technology.
enum class FindingSeverity
{
    Info,
    Minor,
    Moderate,
    Serious,
    Critical
};

/// The outcome of evaluating one accessibility rule at one location.
enum class FindingStatus
{
    Passed,
    Failed,
    NeedsReview,
    NotApplicable,
    NotChecked
};

/// One result produced by the accessibility engine.
///
/// A finding always carries the rule that produced it, where it was observed,
/// and enough evidence for a person to decide whether it is real. Automated
/// checks never claim PDF/UA certification.
struct AccessibilityFinding
{
    QString ruleId;
    QString title;
    QString description;
    FindingSeverity severity = FindingSeverity::Moderate;
    FindingStatus status = FindingStatus::NotChecked;
    /// Zero-based page index, or -1 for a document-level finding.
    int pageIndex = -1;
    /// Stable identifier of the affected block, or 0 when none applies.
    ObjectId blockId = 0;
    QString evidence;
    QString explanation;
    QString remediation;
    Confidence confidence;
    /// Human review state, kept separate from the automated status.
    QString reviewStatus = QStringLiteral("Unreviewed");
};

[[nodiscard]] inline QString findingSeverityName(FindingSeverity severity)
{
    switch (severity) {
    case FindingSeverity::Info:
        return QStringLiteral("Info");
    case FindingSeverity::Minor:
        return QStringLiteral("Minor");
    case FindingSeverity::Moderate:
        return QStringLiteral("Moderate");
    case FindingSeverity::Serious:
        return QStringLiteral("Serious");
    case FindingSeverity::Critical:
        return QStringLiteral("Critical");
    }
    return {};
}

[[nodiscard]] inline QString findingStatusName(FindingStatus status)
{
    switch (status) {
    case FindingStatus::Passed:
        return QStringLiteral("Passed");
    case FindingStatus::Failed:
        return QStringLiteral("Failed");
    case FindingStatus::NeedsReview:
        return QStringLiteral("Needs review");
    case FindingStatus::NotApplicable:
        return QStringLiteral("Not applicable");
    case FindingStatus::NotChecked:
        return QStringLiteral("Not checked");
    }
    return {};
}

} // namespace averunie
