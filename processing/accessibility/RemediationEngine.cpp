#include "RemediationEngine.h"

#include <QFileInfo>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <utility>

#include "processing/accessibility/ContrastAnalyzer.h"
#include "processing/accessibility/AccessibilityEngine.h"

namespace averunie {
namespace {

const Block *findBlock(const Document &document, int pageIndex, ObjectId blockId)
{
    if (pageIndex < 0 || pageIndex >= document.pages.size() || blockId == 0) {
        return nullptr;
    }
    for (const Block &block : document.pages[pageIndex].blocks) {
        if (block.id == blockId) {
            return &block;
        }
    }
    return nullptr;
}

Block *findBlock(Document &document, int pageIndex, ObjectId blockId)
{
    return const_cast<Block *>(findBlock(std::as_const(document), pageIndex, blockId));
}

QString suggestedTitle(const Document &document)
{
    const QString name = document.displayName.isEmpty()
        ? QFileInfo(document.sourcePath).fileName()
        : document.displayName;
    const QString base = QFileInfo(name).completeBaseName().trimmed();
    return base.isEmpty() ? QStringLiteral("Untitled document") : base;
}

QString suggestedLanguage()
{
    // A concrete default the user can review; the proposal is not a claim
    // about the language actually used in the document.
    return QStringLiteral("en-US");
}

QString suggestedAltText(const Block &block, int pageIndex)
{
    const QString text = block.text.trimmed();
    if (!text.isEmpty()) {
        return text;
    }
    if (!block.image.sourceReference.isEmpty()) {
        const QString name = QFileInfo(block.image.sourceReference).completeBaseName().trimmed();
        if (!name.isEmpty()) {
            return name;
        }
    }
    return QStringLiteral("Image on page %1").arg(pageIndex + 1);
}

QString suggestedLinkLabel(const Block &block, int pageIndex)
{
    if (!block.link.uri.isEmpty()) {
        return QStringLiteral("Link to %1").arg(block.link.uri);
    }
    return QStringLiteral("Link on page %1").arg(pageIndex + 1);
}

/// The level a heading should use given the headings before it.
int correctedHeadingLevel(const Document &document, int pageIndex, ObjectId blockId, int level)
{
    int previous = 0;
    for (int page = 0; page <= pageIndex && page < document.pages.size(); ++page) {
        for (const Block &block : document.pages[page].blocks) {
            if (block.type != BlockType::Heading) {
                continue;
            }
            if (page == pageIndex && block.id == blockId) {
                if (previous == 0) {
                    return 1;
                }
                return std::min(previous + 1, 6);
            }
            previous = std::clamp(block.headingLevel, 1, 6);
        }
    }
    return std::clamp(level, 1, 6);
}

/// The closest darker color to `foreground` that meets `required` against
/// `background`, keeping hue and saturation and only lowering lightness.
/// Returns an invalid color when even black does not reach the ratio.
///
/// Only the foreground is adjusted: the document model stores text color and
/// has no background color to change.
QColor darkenForContrast(const QColor &foreground, const QColor &background, double required)
{
    const QColor front = foreground.toRgb();
    const QColor back = background.toRgb();
    if (ContrastAnalyzer::contrastRatio(front, back) + 0.001 >= required) {
        return front;
    }

    float hue = 0.0f;
    float saturation = 0.0f;
    float lightness = 0.0f;
    float alpha = 1.0f;
    front.getHslF(&hue, &saturation, &lightness, &alpha);
    if (hue < 0.0f) {
        hue = 0.0f;
    }

    const auto ratioOf = [&](const QColor &color) {
        return ContrastAnalyzer::contrastRatio(color, back);
    };
    const auto search = [&](double target) {
        QColor best;
        float low = 0.0f;
        float high = lightness;
        for (int step = 0; step < 40; ++step) {
            const float middle = (low + high) / 2.0f;
            const QColor adjusted = QColor::fromHslF(hue, saturation, middle, 1.0f);
            if (ratioOf(adjusted) + 0.001 >= target) {
                best = adjusted;
                low = middle;
            } else {
                high = middle;
            }
        }
        return best;
    };

    // Aim slightly above the threshold so that rounding to 8-bit hex does not
    // drop the applied color back below it.
    for (double target : {required + 0.05, required}) {
        const QColor found = search(target);
        if (found.isValid() && ratioOf(found) + 0.001 >= required) {
            return found;
        }
    }
    return {};
}

QString tableHeaderCoordinates(const TableData &table)
{
    QStringList coordinates;
    for (const TableCell &cell : table.cells) {
        if (cell.header) {
            coordinates.append(QStringLiteral("%1:%2").arg(cell.row).arg(cell.column));
        }
    }
    return coordinates.join(QLatin1Char(';'));
}

QString blockOrderText(const Page &page)
{
    QStringList ids;
    ids.reserve(page.blocks.size());
    for (const Block &block : page.blocks) {
        ids.append(QString::number(block.id));
    }
    return ids.join(QLatin1Char(','));
}

/// Puts the blocks named in `order` first, in that order, and keeps every block
/// not named there in its previous relative order.
void reorderBlocks(Page &page, const QString &order)
{
    QVector<ObjectId> ids;
    const QStringList parts = order.split(QLatin1Char(','), Qt::SkipEmptyParts);
    ids.reserve(parts.size());
    for (const QString &part : parts) {
        bool ok = false;
        const qulonglong id = part.toULongLong(&ok);
        if (ok) {
            ids.append(static_cast<ObjectId>(id));
        }
    }

    QVector<Block> reordered;
    reordered.reserve(page.blocks.size());
    QVector<bool> consumed(page.blocks.size(), false);
    for (ObjectId id : ids) {
        for (int index = 0; index < page.blocks.size(); ++index) {
            if (consumed[index] || page.blocks[index].id != id) {
                continue;
            }
            reordered.append(std::move(page.blocks[index]));
            consumed[index] = true;
            break;
        }
    }
    for (int index = 0; index < page.blocks.size(); ++index) {
        if (!consumed[index]) {
            reordered.append(std::move(page.blocks[index]));
        }
    }
    page.blocks = std::move(reordered);
}

QString currentValue(const Document &document, const RemediationProposal &proposal)
{
    switch (proposal.kind) {
    case RemediationKind::SetDocumentTitle:
        return document.metadata.title;
    case RemediationKind::SetDocumentLanguage:
    case RemediationKind::SetDocumentMetadata:
        return document.metadata.language;
    case RemediationKind::AddImageAltText: {
        const Block *block = findBlock(document, proposal.pageIndex, proposal.blockId);
        return block == nullptr ? QString() : block->image.altText;
    }
    case RemediationKind::FixHeadingLevel: {
        const Block *block = findBlock(document, proposal.pageIndex, proposal.blockId);
        return block == nullptr ? QString() : QString::number(block->headingLevel);
    }
    case RemediationKind::MarkTableHeaders: {
        const Block *block = findBlock(document, proposal.pageIndex, proposal.blockId);
        return block == nullptr ? QString() : tableHeaderCoordinates(block->table);
    }
    case RemediationKind::ImproveLinkDescription: {
        const Block *block = findBlock(document, proposal.pageIndex, proposal.blockId);
        return block == nullptr ? QString() : block->link.label;
    }
    case RemediationKind::AdjustTextColor: {
        const Block *block = findBlock(document, proposal.pageIndex, proposal.blockId);
        if (block == nullptr || proposal.spanIndex < 0
            || proposal.spanIndex >= block->spans.size()) {
            return {};
        }
        return block->spans[proposal.spanIndex].color.name(QColor::HexRgb);
    }
    case RemediationKind::ReorderReadingOrder:
        if (proposal.pageIndex < 0 || proposal.pageIndex >= document.pages.size()) {
            return {};
        }
        return blockOrderText(document.pages[proposal.pageIndex]);
    }
    return {};
}

void applyProposal(Document &document, const RemediationProposal &proposal)
{
    switch (proposal.kind) {
    case RemediationKind::SetDocumentTitle:
        document.metadata.title = proposal.after;
        break;
    case RemediationKind::SetDocumentLanguage:
    case RemediationKind::SetDocumentMetadata:
        document.metadata.language = proposal.after;
        break;
    case RemediationKind::AddImageAltText:
        if (Block *block = findBlock(document, proposal.pageIndex, proposal.blockId)) {
            block->image.altText = proposal.after;
        }
        break;
    case RemediationKind::FixHeadingLevel:
        if (Block *block = findBlock(document, proposal.pageIndex, proposal.blockId)) {
            block->headingLevel = proposal.after.toInt();
        }
        break;
    case RemediationKind::MarkTableHeaders:
        if (Block *block = findBlock(document, proposal.pageIndex, proposal.blockId)) {
            for (TableCell &cell : block->table.cells) {
                if (cell.row == 0) {
                    cell.header = true;
                }
            }
        }
        break;
    case RemediationKind::ImproveLinkDescription:
        if (Block *block = findBlock(document, proposal.pageIndex, proposal.blockId)) {
            block->link.label = proposal.after;
        }
        break;
    case RemediationKind::AdjustTextColor:
        if (Block *block = findBlock(document, proposal.pageIndex, proposal.blockId)) {
            if (proposal.spanIndex >= 0 && proposal.spanIndex < block->spans.size()) {
                block->spans[proposal.spanIndex].color = QColor::fromString(proposal.after);
            }
        }
        break;
    case RemediationKind::ReorderReadingOrder:
        if (proposal.pageIndex >= 0 && proposal.pageIndex < document.pages.size()) {
            reorderBlocks(document.pages[proposal.pageIndex], proposal.after);
        }
        break;
    }
}

void restoreValue(Document &document, const AppliedRemediation &change)
{
    switch (change.kind) {
    case RemediationKind::SetDocumentTitle:
        document.metadata.title = change.before;
        break;
    case RemediationKind::SetDocumentLanguage:
    case RemediationKind::SetDocumentMetadata:
        document.metadata.language = change.before;
        break;
    case RemediationKind::AddImageAltText:
        if (Block *block = findBlock(document, change.pageIndex, change.blockId)) {
            block->image.altText = change.before;
        }
        break;
    case RemediationKind::FixHeadingLevel:
        if (Block *block = findBlock(document, change.pageIndex, change.blockId)) {
            block->headingLevel = change.before.toInt();
        }
        break;
    case RemediationKind::MarkTableHeaders: {
        Block *block = findBlock(document, change.pageIndex, change.blockId);
        if (block == nullptr) {
            break;
        }
        QSet<QString> previous;
        const QStringList coordinates =
            change.before.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (const QString &coordinate : coordinates) {
            previous.insert(coordinate);
        }
        for (TableCell &cell : block->table.cells) {
            cell.header =
                previous.contains(QStringLiteral("%1:%2").arg(cell.row).arg(cell.column));
        }
        break;
    }
    case RemediationKind::ImproveLinkDescription:
        if (Block *block = findBlock(document, change.pageIndex, change.blockId)) {
            block->link.label = change.before;
        }
        break;
    case RemediationKind::AdjustTextColor:
        if (Block *block = findBlock(document, change.pageIndex, change.blockId)) {
            if (change.spanIndex >= 0 && change.spanIndex < block->spans.size()) {
                block->spans[change.spanIndex].color = QColor::fromString(change.before);
            }
        }
        break;
    case RemediationKind::ReorderReadingOrder:
        if (change.pageIndex >= 0 && change.pageIndex < document.pages.size()) {
            reorderBlocks(document.pages[change.pageIndex], change.before);
        }
        break;
    }
}

} // namespace

QVector<RemediationProposal> RemediationEngine::buildProposals(
    const Document &document, const QVector<AccessibilityFinding> &findings) const
{
    QVector<RemediationProposal> proposals;

    for (const AccessibilityFinding &finding : findings) {
        const bool fixableHeading = finding.ruleId == QStringLiteral("headings/sequence")
            && finding.status == FindingStatus::NeedsReview;
        const bool fixableContrast = finding.ruleId == ContrastAnalyzer::ruleId()
            && finding.status == FindingStatus::NeedsReview;
        const bool fixableReadingOrder = finding.ruleId == QStringLiteral("reading-order/sequence")
            && finding.status == FindingStatus::NeedsReview;
        if (finding.status != FindingStatus::Failed && !fixableHeading && !fixableContrast
            && !fixableReadingOrder) {
            continue;
        }

        RemediationProposal proposal;
        proposal.id = QStringLiteral("%1/%2/%3")
                          .arg(finding.ruleId)
                          .arg(finding.pageIndex)
                          .arg(finding.blockId);
        proposal.pageIndex = finding.pageIndex;
        proposal.blockId = finding.blockId;
        proposal.confidence = finding.confidence;

        if (finding.ruleId == QStringLiteral("document/title")) {
            proposal.kind = RemediationKind::SetDocumentTitle;
            proposal.before = document.metadata.title;
            proposal.after = suggestedTitle(document);
            proposal.description =
                QStringLiteral("Set the document title to \"%1\".").arg(proposal.after);
        } else if (finding.ruleId == QStringLiteral("document/language")) {
            proposal.kind = RemediationKind::SetDocumentLanguage;
            proposal.before = document.metadata.language;
            proposal.after = suggestedLanguage();
            proposal.description =
                QStringLiteral("Set the document language to %1.").arg(proposal.after);
        } else if (finding.ruleId == QStringLiteral("images/alt-text")) {
            const Block *block = findBlock(document, finding.pageIndex, finding.blockId);
            if (block == nullptr || !block->image.altText.trimmed().isEmpty()) {
                continue;
            }
            proposal.kind = RemediationKind::AddImageAltText;
            proposal.before = block->image.altText;
            proposal.after = suggestedAltText(*block, finding.pageIndex);
            proposal.confidence = Confidence::fromValue(0.3);
            proposal.description = QStringLiteral("Add alternative text to the image.");
        } else if (finding.ruleId == QStringLiteral("headings/sequence")) {
            const Block *block = findBlock(document, finding.pageIndex, finding.blockId);
            if (block == nullptr || block->type != BlockType::Heading) {
                continue;
            }
            const int corrected =
                correctedHeadingLevel(document, finding.pageIndex, finding.blockId,
                                      block->headingLevel);
            if (corrected == block->headingLevel) {
                continue;
            }
            proposal.kind = RemediationKind::FixHeadingLevel;
            proposal.before = QString::number(block->headingLevel);
            proposal.after = QString::number(corrected);
            proposal.description = QStringLiteral("Change the heading level from %1 to %2.")
                                       .arg(block->headingLevel)
                                       .arg(corrected);
        } else if (finding.ruleId == QStringLiteral("tables/headers")) {
            const Block *block = findBlock(document, finding.pageIndex, finding.blockId);
            if (block == nullptr || block->type != BlockType::Table) {
                continue;
            }
            const TableData &table = block->table;
            if (table.rows <= 0 || table.cells.isEmpty()) {
                continue;
            }
            const bool hasHeader =
                std::any_of(table.cells.cbegin(), table.cells.cend(),
                            [](const TableCell &cell) { return cell.header; });
            if (hasHeader) {
                continue;
            }
            proposal.kind = RemediationKind::MarkTableHeaders;
            proposal.before = QStringLiteral("No header cells");
            proposal.after = QStringLiteral("First row marked as header cells");
            proposal.description = QStringLiteral("Mark the first row of the table as header cells.");
        } else if (finding.ruleId == QStringLiteral("links/labels")) {
            const Block *block = findBlock(document, finding.pageIndex, finding.blockId);
            if (block == nullptr || block->type != BlockType::Link) {
                continue;
            }
            if (!block->link.label.trimmed().isEmpty() || !block->text.trimmed().isEmpty()) {
                continue;
            }
            proposal.kind = RemediationKind::ImproveLinkDescription;
            proposal.before = block->link.label;
            proposal.after = suggestedLinkLabel(*block, finding.pageIndex);
            proposal.description = QStringLiteral("Give the link a descriptive label.");
        } else if (finding.ruleId == ContrastAnalyzer::ruleId()) {
            const Block *block = findBlock(document, finding.pageIndex, finding.blockId);
            if (block == nullptr) {
                continue;
            }
            int worstIndex = -1;
            double worstRatio = 0.0;
            for (int index = 0; index < block->spans.size(); ++index) {
                const TextSpan &span = block->spans[index];
                if (!span.color.isValid() || span.color.alpha() < 255) {
                    continue;
                }
                const double ratio = ContrastAnalyzer::contrastRatio(span.color, QColor(Qt::white));
                if (worstIndex < 0 || ratio < worstRatio) {
                    worstIndex = index;
                    worstRatio = ratio;
                }
            }
            if (worstIndex < 0) {
                continue;
            }
            const TextSpan &span = block->spans[worstIndex];
            const double required = ContrastAnalyzer::requiredRatio(span.fontSize, span.bold);
            if (worstRatio + 0.001 >= required) {
                continue;
            }
            const QColor found = darkenForContrast(span.color, QColor(Qt::white), required);
            if (!found.isValid()) {
                continue;
            }
            // Measure the exact 8-bit color that will be applied.
            const QColor adjusted = QColor::fromString(found.name(QColor::HexRgb));
            const double afterRatio = ContrastAnalyzer::contrastRatio(adjusted, QColor(Qt::white));
            if (afterRatio < required) {
                continue;
            }
            proposal.kind = RemediationKind::AdjustTextColor;
            proposal.spanIndex = worstIndex;
            proposal.before = span.color.name(QColor::HexRgb);
            proposal.after = adjusted.name(QColor::HexRgb);
            proposal.beforeRatio = worstRatio;
            proposal.afterRatio = afterRatio;
            proposal.confidence = Confidence::fromValue(0.8);
            proposal.description =
                QStringLiteral("Change the text color from %1 (%2:1) to %3 (%4:1) to meet %5:1.")
                    .arg(proposal.before, QString::number(worstRatio, 'f', 2), proposal.after,
                         QString::number(afterRatio, 'f', 2), QString::number(required, 'f', 1));
        } else if (finding.ruleId == QStringLiteral("reading-order/sequence")) {
            if (finding.pageIndex < 0 || finding.pageIndex >= document.pages.size()) {
                continue;
            }
            const Page &page = document.pages[finding.pageIndex];
            QStringList currentIds;
            currentIds.reserve(page.blocks.size());
            for (const Block &block : page.blocks) {
                currentIds.append(QString::number(block.id));
            }
            QStringList geometricIds;
            const QVector<ObjectId> geometric = geometricBlockOrder(page);
            geometricIds.reserve(geometric.size());
            for (ObjectId id : geometric) {
                geometricIds.append(QString::number(id));
            }
            if (currentIds == geometricIds) {
                continue;
            }
            proposal.kind = RemediationKind::ReorderReadingOrder;
            proposal.before = currentIds.join(QLatin1Char(','));
            proposal.after = geometricIds.join(QLatin1Char(','));
            proposal.description =
                QStringLiteral("Reorder the content on page %1 to the visual reading order.")
                    .arg(finding.pageIndex + 1);
        } else {
            continue;
        }

        if (proposal.after == proposal.before) {
            continue;
        }
        proposals.append(std::move(proposal));
    }

    return proposals;
}

Document RemediationEngine::preview(const Document &document,
                                    const RemediationProposal &proposal) const
{
    return apply(document, QVector<RemediationProposal>{proposal}).document;
}

RemediationResult RemediationEngine::apply(
    const Document &document, const QVector<RemediationProposal> &proposals) const
{
    RemediationResult result;
    result.document = document;
    result.undoLog.reserve(proposals.size());

    for (const RemediationProposal &proposal : proposals) {
        AppliedRemediation change;
        change.proposalId = proposal.id;
        change.kind = proposal.kind;
        change.pageIndex = proposal.pageIndex;
        change.blockId = proposal.blockId;
        change.spanIndex = proposal.spanIndex;
        change.before = currentValue(result.document, proposal);
        applyProposal(result.document, proposal);
        change.after = currentValue(result.document, proposal);
        result.undoLog.append(std::move(change));
    }

    return result;
}

Document RemediationEngine::undo(Document document,
                                 const QVector<AppliedRemediation> &undoLog)
{
    for (auto change = undoLog.crbegin(); change != undoLog.crend(); ++change) {
        restoreValue(document, *change);
    }
    return document;
}

} // namespace averunie
