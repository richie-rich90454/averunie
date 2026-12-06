#pragma once

#include <QStringList>
#include <QVector>

#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"

namespace averunie {

/// Evaluates the canonical document model against a fixed set of explicit
/// accessibility rules.
///
/// The engine is widget-free and deterministic: the same document always
/// produces the same findings. It reports what it can prove, asks for human
/// review when a rule cannot be decided automatically, and never claims that a
/// document is PDF/UA certified.
class AccessibilityEngine
{
public:
    AccessibilityEngine() = default;

    [[nodiscard]] QVector<AccessibilityFinding> evaluate(const Document &document) const;

    /// The stable identifiers of every rule the engine evaluates.
    [[nodiscard]] static QStringList ruleIds();
};

} // namespace averunie
