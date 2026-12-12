#pragma once

#include <QStringList>
#include <QVector>

#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"

namespace averunie {

/// One page's logical reading order, as read from a structure tree.
///
/// The engine compares `blockIds` (structure-tree order) with the geometric
/// order of the same blocks on the page. Geometry cannot always separate
/// blocks reliably, so an out-of-order result is reported for review rather
/// than failed.
struct ReadingOrderHint
{
    int pageIndex = -1;
    /// Block identifiers in structure-tree order.
    QVector<ObjectId> blockIds;
};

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

    /// Evaluates the document rules and, in addition, compares each supplied
    /// structure-tree reading order against the geometric order of the same
    /// blocks. Pages without a hint are not checked for reading order.
    [[nodiscard]] QVector<AccessibilityFinding> evaluate(
        const Document &document, const QVector<ReadingOrderHint> &readingOrder) const;

    /// The stable identifiers of every rule the engine evaluates.
    [[nodiscard]] static QStringList ruleIds();
};

/// The identifiers of `page`'s blocks in geometric reading order: rows from
/// top to bottom, each row left to right. Blocks without usable geometry keep
/// their relative order at the end.
[[nodiscard]] QVector<ObjectId> geometricBlockOrder(const Page &page);

} // namespace averunie
