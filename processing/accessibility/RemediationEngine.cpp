#include "RemediationEngine.h"

#include <QFileInfo>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <utility>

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
        if (finding.status != FindingStatus::Failed && !fixableHeading) {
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
