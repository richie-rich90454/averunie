#include "AccessibilityEngine.h"

#include <algorithm>
#include <utility>

namespace averunie {
namespace {

enum class RuleId
{
    Title,
    Language,
    HeadingSequence,
    EmptyHeading,
    ImageAltText,
    TableHeaders,
    LinkLabels,
    PageText
};

struct RuleDefinition
{
    QString id;
    QString title;
    QString description;
    FindingSeverity severity;
    QString remediation;
};

RuleDefinition ruleFor(RuleId ruleId)
{
    switch (ruleId) {
    case RuleId::Title:
        return {
            QStringLiteral("document/title"),
            QStringLiteral("Document title is present"),
            QStringLiteral("The document provides a descriptive title in its metadata."),
            FindingSeverity::Serious,
            QStringLiteral("Set a descriptive title in the document properties.")};
    case RuleId::Language:
        return {
            QStringLiteral("document/language"),
            QStringLiteral("Document language is set"),
            QStringLiteral("The document declares its primary language."),
            FindingSeverity::Serious,
            QStringLiteral("Set the document language in the document properties, for example en-US.")};
    case RuleId::HeadingSequence:
        return {
            QStringLiteral("headings/sequence"),
            QStringLiteral("Heading levels are valid and sequential"),
            QStringLiteral("Headings use levels from 1 to 6 without skipping a level."),
            FindingSeverity::Serious,
            QStringLiteral("Adjust heading levels so each heading is at most one level deeper than the heading before it.")};
    case RuleId::EmptyHeading:
        return {
            QStringLiteral("headings/empty"),
            QStringLiteral("Headings contain text"),
            QStringLiteral("Every heading has readable text."),
            FindingSeverity::Moderate,
            QStringLiteral("Remove the empty heading or give it text.")};
    case RuleId::ImageAltText:
        return {
            QStringLiteral("images/alt-text"),
            QStringLiteral("Images have alternative text"),
            QStringLiteral("Every image provides alternative text for users who cannot see it."),
            FindingSeverity::Serious,
            QStringLiteral("Add a short description of the image, or mark it as decorative.")};
    case RuleId::TableHeaders:
        return {
            QStringLiteral("tables/headers"),
            QStringLiteral("Tables have header cells"),
            QStringLiteral("Every table identifies its header cells."),
            FindingSeverity::Serious,
            QStringLiteral("Mark the first row or column of the table as header cells.")};
    case RuleId::LinkLabels:
        return {
            QStringLiteral("links/labels"),
            QStringLiteral("Links have labels"),
            QStringLiteral("Every link has text that describes its destination."),
            FindingSeverity::Moderate,
            QStringLiteral("Give the link descriptive text instead of leaving it empty.")};
    case RuleId::PageText:
        return {
            QStringLiteral("pages/text"),
            QStringLiteral("Pages contain extractable text"),
            QStringLiteral("Every page exposes machine-readable text."),
            FindingSeverity::Serious,
            QStringLiteral("Run OCR on pages that contain only images, or remove pages that are intentionally blank.")};
    }
    return {};
}

AccessibilityFinding makeFinding(const RuleDefinition &rule, FindingStatus status, int pageIndex,
                                 ObjectId blockId, const QString &evidence,
                                 const QString &explanation, Confidence confidence)
{
    AccessibilityFinding finding;
    finding.ruleId = rule.id;
    finding.title = rule.title;
    finding.description = rule.description;
    finding.severity = rule.severity;
    finding.status = status;
    finding.pageIndex = pageIndex;
    finding.blockId = blockId;
    finding.evidence = evidence;
    finding.explanation = explanation;
    finding.remediation = rule.remediation;
    finding.confidence = confidence;
    finding.reviewStatus = (status == FindingStatus::Passed
                            || status == FindingStatus::NotApplicable)
        ? QStringLiteral("Automatic")
        : QStringLiteral("Unreviewed");
    return finding;
}

bool spanHasText(const QVector<TextSpan> &spans)
{
    return std::any_of(spans.cbegin(), spans.cend(), [](const TextSpan &span) {
        return !span.text.trimmed().isEmpty();
    });
}

bool blockHasText(const Block &block)
{
    if (!block.text.trimmed().isEmpty()) {
        return true;
    }
    if (spanHasText(block.spans)) {
        return true;
    }
    for (const TableCell &cell : block.table.cells) {
        if (!cell.text.trimmed().isEmpty()) {
            return true;
        }
    }
    for (const ListItem &item : block.listItems) {
        if (!item.marker.trimmed().isEmpty() || spanHasText(item.spans)) {
            return true;
        }
    }
    return false;
}

bool pageHasText(const Page &page)
{
    if (!page.plainText.trimmed().isEmpty()) {
        return true;
    }
    return std::any_of(page.blocks.cbegin(), page.blocks.cend(), blockHasText);
}

void checkTitle(const Document &document, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(RuleId::Title);
    const QString title = document.metadata.title.trimmed();
    if (title.isEmpty()) {
        findings.append(makeFinding(
            rule, FindingStatus::Failed, -1, 0,
            QStringLiteral("The document metadata contains no title."),
            QStringLiteral("A title lets assistive technology announce the document by name and helps users identify it among open windows."),
            Confidence::certain()));
        return;
    }
    findings.append(makeFinding(
        rule, FindingStatus::Passed, -1, 0,
        QStringLiteral("Title: \"%1\"").arg(title),
        QStringLiteral("The document declares a title."),
        Confidence::certain()));
}

void checkLanguage(const Document &document, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(RuleId::Language);
    const QString language = document.metadata.language.trimmed();
    if (language.isEmpty()) {
        findings.append(makeFinding(
            rule, FindingStatus::Failed, -1, 0,
            QStringLiteral("The document metadata contains no language."),
            QStringLiteral("Without a language, screen readers may pronounce the document with the wrong voice or rules."),
            Confidence::certain()));
        return;
    }
    findings.append(makeFinding(
        rule, FindingStatus::Passed, -1, 0,
        QStringLiteral("Language: %1").arg(language),
        QStringLiteral("The document declares its primary language."),
        Confidence::certain()));
}

void checkHeadingSequence(const Document &document, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(RuleId::HeadingSequence);
    int previousLevel = 0;
    bool sawHeading = false;
    bool reportedProblem = false;

    for (int pageIndex = 0; pageIndex < document.pages.size(); ++pageIndex) {
        for (const Block &block : document.pages[pageIndex].blocks) {
            if (block.type != BlockType::Heading) {
                continue;
            }
            sawHeading = true;
            const int level = block.headingLevel;
            const QString text = block.text.trimmed().isEmpty()
                ? QStringLiteral("(empty heading)")
                : block.text.trimmed();

            if (level < 1 || level > 6) {
                reportedProblem = true;
                findings.append(makeFinding(
                    rule, FindingStatus::Failed, pageIndex, block.id,
                    QStringLiteral("Heading \"%1\" uses level %2.").arg(text, QString::number(level)),
                    QStringLiteral("Heading levels must be between 1 and 6. Level %1 is not a valid outline level.").arg(level),
                    Confidence::certain()));
                continue;
            }

            if (previousLevel == 0 && level > 1) {
                reportedProblem = true;
                findings.append(makeFinding(
                    rule, FindingStatus::NeedsReview, pageIndex, block.id,
                    QStringLiteral("The first heading \"%1\" uses level %2.").arg(text, QString::number(level)),
                    QStringLiteral("The document may intentionally begin below level 1, but a skipped level can confuse screen-reader navigation."),
                    Confidence::fromValue(0.6)));
            } else if (previousLevel > 0 && level > previousLevel + 1) {
                reportedProblem = true;
                findings.append(makeFinding(
                    rule, FindingStatus::Failed, pageIndex, block.id,
                    QStringLiteral("Heading \"%1\" uses level %2 after level %3.")
                        .arg(text, QString::number(level), QString::number(previousLevel)),
                    QStringLiteral("A heading that jumps more than one level breaks the outline that assistive technology relies on."),
                    Confidence::certain()));
            }
            previousLevel = level;
        }
    }

    if (!sawHeading) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1, 0,
            QStringLiteral("The document contains no headings."),
            QStringLiteral("There is no heading structure to evaluate."),
            Confidence::certain()));
    } else if (!reportedProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1, 0,
            QStringLiteral("All headings use sequential levels."),
            QStringLiteral("The heading outline is consistent."),
            Confidence::certain()));
    }
}

void checkEmptyHeadings(const Document &document, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(RuleId::EmptyHeading);
    bool sawHeading = false;
    bool sawProblem = false;

    for (int pageIndex = 0; pageIndex < document.pages.size(); ++pageIndex) {
        for (const Block &block : document.pages[pageIndex].blocks) {
            if (block.type != BlockType::Heading) {
                continue;
            }
            sawHeading = true;
            if (!block.text.trimmed().isEmpty()) {
                continue;
            }
            sawProblem = true;
            findings.append(makeFinding(
                rule, FindingStatus::Failed, pageIndex, block.id,
                QStringLiteral("Heading block %1 has no text.").arg(block.id),
                QStringLiteral("An empty heading adds a stop in the outline that announces nothing to the reader."),
                Confidence::certain()));
        }
    }

    if (!sawHeading) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1, 0,
            QStringLiteral("The document contains no headings."),
            QStringLiteral("There are no headings to check for text."),
            Confidence::certain()));
    } else if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1, 0,
            QStringLiteral("Every heading contains text."),
            QStringLiteral("No empty headings were found."),
            Confidence::certain()));
    }
}

void checkImageAltText(const Document &document, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(RuleId::ImageAltText);
    bool sawImage = false;
    bool sawProblem = false;

    for (int pageIndex = 0; pageIndex < document.pages.size(); ++pageIndex) {
        for (const Block &block : document.pages[pageIndex].blocks) {
            if (block.type != BlockType::Image) {
                continue;
            }
            sawImage = true;
            if (!block.image.altText.trimmed().isEmpty()) {
                continue;
            }
            sawProblem = true;
            findings.append(makeFinding(
                rule, FindingStatus::Failed, pageIndex, block.id,
                QStringLiteral("Image block %1 has no alternative text.").arg(block.id),
                QStringLiteral("A screen reader has nothing to announce for this image. If it is decorative, it should be excluded from the structure."),
                Confidence::fromValue(0.9)));
        }
    }

    if (!sawImage) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1, 0,
            QStringLiteral("The document contains no images."),
            QStringLiteral("There are no images to describe."),
            Confidence::certain()));
    } else if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1, 0,
            QStringLiteral("Every image has alternative text."),
            QStringLiteral("No image is missing a description."),
            Confidence::certain()));
    }
}

void checkTableHeaders(const Document &document, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(RuleId::TableHeaders);
    bool sawTable = false;
    bool sawProblem = false;

    for (int pageIndex = 0; pageIndex < document.pages.size(); ++pageIndex) {
        for (const Block &block : document.pages[pageIndex].blocks) {
            if (block.type != BlockType::Table) {
                continue;
            }
            sawTable = true;
            const TableData &table = block.table;
            if (table.rows <= 0 || table.columns <= 0 || table.cells.isEmpty()) {
                sawProblem = true;
                findings.append(makeFinding(
                    rule, FindingStatus::NeedsReview, pageIndex, block.id,
                    QStringLiteral("Table block %1 has no cell structure.").arg(block.id),
                    QStringLiteral("The table geometry could not be read, so header cells cannot be verified automatically."),
                    Confidence::fromValue(0.4)));
                continue;
            }
            const bool hasHeader = std::any_of(
                table.cells.cbegin(), table.cells.cend(),
                [](const TableCell &cell) { return cell.header; });
            if (hasHeader) {
                continue;
            }
            sawProblem = true;
            findings.append(makeFinding(
                rule, FindingStatus::Failed, pageIndex, block.id,
                QStringLiteral("Table block %1 has %2 rows and %3 columns but no header cells.")
                    .arg(block.id)
                    .arg(table.rows)
                    .arg(table.columns),
                QStringLiteral("Header cells let a screen reader associate each value with its row and column."),
                Confidence::fromValue(0.8)));
        }
    }

    if (!sawTable) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1, 0,
            QStringLiteral("The document contains no tables."),
            QStringLiteral("There are no tables to check."),
            Confidence::certain()));
    } else if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1, 0,
            QStringLiteral("Every table has header cells."),
            QStringLiteral("No table is missing header cells."),
            Confidence::certain()));
    }
}

void checkLinkLabels(const Document &document, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(RuleId::LinkLabels);
    bool sawLink = false;
    bool sawProblem = false;

    for (int pageIndex = 0; pageIndex < document.pages.size(); ++pageIndex) {
        for (const Block &block : document.pages[pageIndex].blocks) {
            if (block.type != BlockType::Link) {
                continue;
            }
            sawLink = true;
            QString label = block.link.label.trimmed();
            if (label.isEmpty()) {
                label = block.text.trimmed();
            }
            if (!label.isEmpty()) {
                continue;
            }
            sawProblem = true;
            findings.append(makeFinding(
                rule, FindingStatus::Failed, pageIndex, block.id,
                QStringLiteral("Link block %1 has neither a label nor link text.").arg(block.id),
                QStringLiteral("A link without text cannot be understood or activated reliably by a screen reader."),
                Confidence::fromValue(0.9)));
        }
    }

    if (!sawLink) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1, 0,
            QStringLiteral("The document contains no links."),
            QStringLiteral("There are no links to check."),
            Confidence::certain()));
    } else if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1, 0,
            QStringLiteral("Every link has a label."),
            QStringLiteral("No link is missing its text."),
            Confidence::certain()));
    }
}

void checkPageText(const Document &document, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(RuleId::PageText);
    bool sawPage = false;
    bool sawProblem = false;

    for (int pageIndex = 0; pageIndex < document.pages.size(); ++pageIndex) {
        sawPage = true;
        const Page &page = document.pages[pageIndex];
        if (pageHasText(page)) {
            continue;
        }
        sawProblem = true;
        if (page.blocks.isEmpty()) {
            findings.append(makeFinding(
                rule, FindingStatus::NeedsReview, pageIndex, 0,
                QStringLiteral("Page %1 contains no text and no content blocks.").arg(pageIndex + 1),
                QStringLiteral("The page may be intentionally blank. Confirm before treating it as an error."),
                Confidence::fromValue(0.5)));
            continue;
        }
        findings.append(makeFinding(
            rule, FindingStatus::Failed, pageIndex, 0,
            QStringLiteral("Page %1 has content but no extractable text.").arg(pageIndex + 1),
            QStringLiteral("The page may be a scanned image. Text is required for screen readers, search, and selection."),
            Confidence::fromValue(0.85)));
    }

    if (!sawPage) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1, 0,
            QStringLiteral("The document contains no pages."),
            QStringLiteral("There are no pages to check for text."),
            Confidence::certain()));
    } else if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1, 0,
            QStringLiteral("Every page contains extractable text."),
            QStringLiteral("No page is missing machine-readable text."),
            Confidence::certain()));
    }
}

} // namespace

QVector<AccessibilityFinding> AccessibilityEngine::evaluate(const Document &document) const
{
    QVector<AccessibilityFinding> findings;
    checkTitle(document, findings);
    checkLanguage(document, findings);
    checkHeadingSequence(document, findings);
    checkEmptyHeadings(document, findings);
    checkImageAltText(document, findings);
    checkTableHeaders(document, findings);
    checkLinkLabels(document, findings);
    checkPageText(document, findings);
    return findings;
}

QStringList AccessibilityEngine::ruleIds()
{
    return {
        QStringLiteral("document/title"),
        QStringLiteral("document/language"),
        QStringLiteral("headings/sequence"),
        QStringLiteral("headings/empty"),
        QStringLiteral("images/alt-text"),
        QStringLiteral("tables/headers"),
        QStringLiteral("links/labels"),
        QStringLiteral("pages/text")};
}

} // namespace averunie
