#include "PdfStructureReport.h"

#include <QHash>
#include <QSet>

#include <algorithm>

namespace averunie {
namespace {

struct RuleDefinition
{
    QString id;
    QString title;
    QString description;
    FindingSeverity severity;
    QString remediation;
};

RuleDefinition ruleFor(StructureCheck check)
{
    switch (check) {
    case StructureCheck::DocumentTitle:
        return {
            QStringLiteral("pdf-structure/title"),
            QStringLiteral("Document title is present"),
            QStringLiteral("The PDF provides a descriptive title for the document."),
            FindingSeverity::Serious,
            QStringLiteral("Set a descriptive title in the document properties.")};
    case StructureCheck::DocumentLanguage:
        return {
            QStringLiteral("pdf-structure/language"),
            QStringLiteral("Document language is set"),
            QStringLiteral("The PDF declares its primary language."),
            FindingSeverity::Serious,
            QStringLiteral("Set the document language, for example en-US, on the catalog.")};
    case StructureCheck::MarkInfo:
        return {
            QStringLiteral("pdf-structure/marked"),
            QStringLiteral("Document is marked as tagged"),
            QStringLiteral("The catalog sets /MarkInfo /Marked to true."),
            FindingSeverity::Serious,
            QStringLiteral("Mark the document as tagged when the structure tree is complete.")};
    case StructureCheck::TaggedStructure:
        return {
            QStringLiteral("pdf-structure/tagged"),
            QStringLiteral("Tagged structure exists"),
            QStringLiteral("The PDF carries a /StructTreeRoot with readable structure elements."),
            FindingSeverity::Critical,
            QStringLiteral("Add tags to the document or repair its structure tree.")};
    case StructureCheck::HeadingHierarchy:
        return {
            QStringLiteral("pdf-structure/headings"),
            QStringLiteral("Heading hierarchy is sequential"),
            QStringLiteral("Headings use H1..H6 without skipping a level."),
            FindingSeverity::Serious,
            QStringLiteral("Adjust heading levels so each heading is at most one level deeper than the one before it.")};
    case StructureCheck::FigureAltText:
        return {
            QStringLiteral("pdf-structure/figure-alt"),
            QStringLiteral("Figures have alternative text"),
            QStringLiteral("Every Figure structure element provides /Alt text or is marked decorative."),
            FindingSeverity::Serious,
            QStringLiteral("Add /Alt to the Figure element, or mark a decorative figure as an artifact.")};
    case StructureCheck::TableHeaders:
        return {
            QStringLiteral("pdf-structure/table-headers"),
            QStringLiteral("Tables have header cells"),
            QStringLiteral("Every Table element contains at least one TH cell."),
            FindingSeverity::Serious,
            QStringLiteral("Mark the header cells of the table as TH.")};
    case StructureCheck::LinkDescriptions:
        return {
            QStringLiteral("pdf-structure/link-description"),
            QStringLiteral("Links have a description or content"),
            QStringLiteral("Every Link element has /Alt text or tagged content."),
            FindingSeverity::Moderate,
            QStringLiteral("Give the link descriptive text or an /Alt entry.")};
    case StructureCheck::ReadingOrder:
        return {
            QStringLiteral("pdf-structure/reading-order"),
            QStringLiteral("Reading order is coherent"),
            QStringLiteral("Content elements reference page MCIDs and no MCID is used twice."),
            FindingSeverity::Serious,
            QStringLiteral("Reconnect empty structure elements to their content and remove duplicate MCID references.")};
    case StructureCheck::FormFieldLabels:
        return {
            QStringLiteral("pdf-structure/form-labels"),
            QStringLiteral("Form fields have tooltips"),
            QStringLiteral("Every form field provides a /TU tooltip."),
            FindingSeverity::Moderate,
            QStringLiteral("Add a short /TU tooltip to each form field.")};
    }
    return {};
}

AccessibilityFinding makeFinding(const RuleDefinition &rule, FindingStatus status, int pageIndex,
                                 const QString &evidence, const QString &explanation,
                                 Confidence confidence)
{
    AccessibilityFinding finding;
    finding.ruleId = rule.id;
    finding.title = rule.title;
    finding.description = rule.description;
    finding.severity = rule.severity;
    finding.status = status;
    finding.pageIndex = pageIndex;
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

bool isContentBearing(StructureRole role)
{
    switch (role) {
    case StructureRole::Heading:
    case StructureRole::Paragraph:
    case StructureRole::ListItem:
    case StructureRole::ListLabel:
    case StructureRole::ListBody:
    case StructureRole::TableHeader:
    case StructureRole::TableData:
    case StructureRole::Figure:
    case StructureRole::Formula:
    case StructureRole::Link:
    case StructureRole::Caption:
    case StructureRole::Note:
    case StructureRole::Quote:
    case StructureRole::Span:
    case StructureRole::Ruby:
    case StructureRole::Math:
        return true;
    default:
        return false;
    }
}

/// True when the element or one of its descendants references page content.
bool subtreeHasContent(const PdfStructureTree &tree, int elementIndex)
{
    QVector<int> stack{elementIndex};
    QSet<int> seen;
    int guard = 0;
    while (!stack.isEmpty() && guard < tree.elements.size() + 1) {
        const int index = stack.takeLast();
        if (seen.contains(index) || index < 0 || index >= tree.elements.size()) {
            continue;
        }
        seen.insert(index);
        ++guard;
        const StructureElement &element = tree.elements.at(index);
        if (!element.mcids.isEmpty()) {
            return true;
        }
        for (int child : element.children) {
            stack.append(child);
        }
    }
    return false;
}

bool subtreeHasRole(const PdfStructureTree &tree, int elementIndex, StructureRole role)
{
    QVector<int> stack{elementIndex};
    QSet<int> seen;
    int guard = 0;
    while (!stack.isEmpty() && guard < tree.elements.size() + 1) {
        const int index = stack.takeLast();
        if (seen.contains(index) || index < 0 || index >= tree.elements.size()) {
            continue;
        }
        seen.insert(index);
        ++guard;
        const StructureElement &element = tree.elements.at(index);
        if (element.roleKind == role) {
            return true;
        }
        for (int child : element.children) {
            stack.append(child);
        }
    }
    return false;
}

void checkTitle(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::DocumentTitle);
    const QString title = tree.documentTitle.trimmed();
    if (title.isEmpty()) {
        findings.append(makeFinding(
            rule, FindingStatus::Failed, -1,
            QStringLiteral("The PDF info dictionary contains no /Title."),
            QStringLiteral("A title lets assistive technology announce the document by name."),
            Confidence::certain()));
        return;
    }
    findings.append(makeFinding(
        rule, FindingStatus::Passed, -1,
        QStringLiteral("Title: \"%1\"").arg(title),
        QStringLiteral("The document declares a title."),
        Confidence::certain()));
}

void checkLanguage(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::DocumentLanguage);
    QString language = tree.documentLanguage.trimmed();
    QString source = QStringLiteral("/Lang on the catalog");
    if (language.isEmpty()) {
        language = tree.structTreeRootLanguage.trimmed();
        source = QStringLiteral("/Lang on the structure tree root");
    }
    if (language.isEmpty()) {
        findings.append(makeFinding(
            rule, FindingStatus::Failed, -1,
            QStringLiteral("Neither the catalog nor the structure tree root declares a language."),
            QStringLiteral("Without a language, a screen reader may use the wrong pronunciation rules."),
            Confidence::certain()));
        return;
    }
    findings.append(makeFinding(
        rule, FindingStatus::Passed, -1,
        QStringLiteral("Language: %1 (%2)").arg(language, source),
        QStringLiteral("The document declares its primary language."),
        Confidence::certain()));
}

void checkMarkInfo(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::MarkInfo);
    if (!tree.hasMarkInfo) {
        findings.append(makeFinding(
            rule, FindingStatus::Failed, -1,
            QStringLiteral("The catalog has no /MarkInfo dictionary."),
            QStringLiteral("Without /MarkInfo /Marked true, consumers may ignore the structure tree."),
            Confidence::certain()));
        return;
    }
    if (!tree.marked) {
        findings.append(makeFinding(
            rule, FindingStatus::Failed, -1,
            QStringLiteral("The catalog has /MarkInfo but /Marked is not true."),
            QStringLiteral("A document is only treated as tagged when /Marked is true."),
            Confidence::certain()));
        return;
    }
    findings.append(makeFinding(
        rule, FindingStatus::Passed, -1,
        QStringLiteral("/MarkInfo /Marked is true."),
        QStringLiteral("The document is marked as tagged."),
        Confidence::certain()));
}

void checkTaggedStructure(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::TaggedStructure);
    if (!tree.tagged) {
        findings.append(makeFinding(
            rule, FindingStatus::Failed, -1,
            QStringLiteral("The catalog has no /StructTreeRoot dictionary."),
            QStringLiteral("Untagged PDFs have no document structure for assistive technology to follow."),
            Confidence::certain()));
        return;
    }
    if (tree.elements.isEmpty()) {
        findings.append(makeFinding(
            rule, FindingStatus::Failed, -1,
            QStringLiteral("/StructTreeRoot exists but contains no readable structure elements."),
            QStringLiteral("An empty structure tree provides no reading order or semantics."),
            Confidence::certain()));
        return;
    }
    findings.append(makeFinding(
        rule, FindingStatus::Passed, -1,
        QStringLiteral("/StructTreeRoot contains %1 structure element(s).").arg(tree.elementCount()),
        QStringLiteral("The document carries a tagged structure tree."),
        Confidence::certain()));
}

void checkHeadings(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::HeadingHierarchy);
    if (tree.elements.isEmpty()) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1,
            QStringLiteral("There is no structure tree to inspect."),
            QStringLiteral("Heading hierarchy can only be checked in a tagged document."),
            Confidence::certain()));
        return;
    }

    QVector<int> levels;
    QVector<int> elementIndices;
    bool sawHeading = false;
    bool sawLevelProblem = false;
    for (const StructureElement &element : tree.elements) {
        if (element.roleKind != StructureRole::Heading) {
            continue;
        }
        sawHeading = true;
        if (element.headingLevel == 0) {
            sawLevelProblem = true;
            findings.append(makeFinding(
                rule, FindingStatus::NeedsReview, element.pageIndex,
                QStringLiteral("Heading \"%1\" does not state a level.").arg(element.role),
                QStringLiteral("A bare H role has no H1..H6 level, so the outline cannot be validated."),
                Confidence::fromValue(0.5)));
            continue;
        }
        levels.append(element.headingLevel);
        elementIndices.append(element.index);
    }

    if (!sawHeading) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1,
            QStringLiteral("The structure tree contains no headings."),
            QStringLiteral("There is no heading outline to evaluate."),
            Confidence::certain()));
        return;
    }

    const HeadingSequenceResult result = validateHeadingSequence(levels);
    auto pageFor = [&](int sequenceIndex) {
        if (sequenceIndex < 0 || sequenceIndex >= elementIndices.size()) {
            return -1;
        }
        return tree.elements.at(elementIndices.at(sequenceIndex)).pageIndex;
    };

    if (result.invalidLevelIndex >= 0) {
        sawLevelProblem = true;
        findings.append(makeFinding(
            rule, FindingStatus::Failed, pageFor(result.invalidLevelIndex),
            QStringLiteral("Heading level %1 is outside H1..H6.").arg(levels.at(result.invalidLevelIndex)),
            QStringLiteral("Only levels 1 to 6 are valid heading levels."),
            Confidence::certain()));
    }
    if (result.skipIndex >= 0) {
        sawLevelProblem = true;
        findings.append(makeFinding(
            rule, FindingStatus::Failed, pageFor(result.skipIndex),
            QStringLiteral("Heading level %1 follows level %2.")
                .arg(levels.at(result.skipIndex))
                .arg(levels.at(result.skipIndex - 1)),
            QStringLiteral("A jump of more than one level breaks the outline assistive technology relies on."),
            Confidence::certain()));
    }
    if (result.firstHeadingIndex >= 0) {
        sawLevelProblem = true;
        findings.append(makeFinding(
            rule, FindingStatus::NeedsReview, pageFor(result.firstHeadingIndex),
            QStringLiteral("The first heading is H%1.").arg(levels.at(result.firstHeadingIndex)),
            QStringLiteral("The document may intentionally begin below H1, but a skipped level can confuse navigation."),
            Confidence::fromValue(0.6)));
    }

    if (!sawLevelProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1,
            QStringLiteral("All %1 heading(s) use sequential levels.").arg(levels.size()),
            QStringLiteral("The heading outline is consistent."),
            Confidence::certain()));
    }
}

void checkFigures(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::FigureAltText);
    bool sawFigure = false;
    bool sawProblem = false;
    for (const StructureElement &element : tree.elements) {
        if (element.roleKind != StructureRole::Figure) {
            continue;
        }
        sawFigure = true;
        if (!element.altText.trimmed().isEmpty()) {
            continue;
        }
        sawProblem = true;
        findings.append(makeFinding(
            rule, FindingStatus::Failed, element.pageIndex,
            QStringLiteral("Figure element %1 has no /Alt.").arg(element.index),
            QStringLiteral("A screen reader has nothing to announce for this figure."),
            Confidence::fromValue(0.9)));
    }
    if (!sawFigure) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1,
            QStringLiteral("The structure tree contains no figures."),
            QStringLiteral("There are no figures to describe."),
            Confidence::certain()));
    } else if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1,
            QStringLiteral("Every figure has alternative text."),
            QStringLiteral("No figure is missing a description."),
            Confidence::certain()));
    }
}

void checkTables(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::TableHeaders);
    bool sawTable = false;
    bool sawProblem = false;
    for (const StructureElement &element : tree.elements) {
        if (element.roleKind != StructureRole::Table) {
            continue;
        }
        sawTable = true;
        if (subtreeHasRole(tree, element.index, StructureRole::TableHeader)) {
            continue;
        }
        sawProblem = true;
        findings.append(makeFinding(
            rule, FindingStatus::Failed, element.pageIndex,
            QStringLiteral("Table element %1 contains no TH cell.").arg(element.index),
            QStringLiteral("Header cells let a screen reader associate each value with its row and column."),
            Confidence::fromValue(0.9)));
    }
    if (!sawTable) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1,
            QStringLiteral("The structure tree contains no tables."),
            QStringLiteral("There are no tables to check."),
            Confidence::certain()));
    } else if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1,
            QStringLiteral("Every table has at least one header cell."),
            QStringLiteral("No table is missing header cells."),
            Confidence::certain()));
    }
}

void checkLinks(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::LinkDescriptions);
    bool sawLink = false;
    bool sawProblem = false;
    for (const StructureElement &element : tree.elements) {
        if (element.roleKind != StructureRole::Link) {
            continue;
        }
        sawLink = true;
        if (!element.altText.trimmed().isEmpty() || subtreeHasContent(tree, element.index)) {
            continue;
        }
        sawProblem = true;
        findings.append(makeFinding(
            rule, FindingStatus::Failed, element.pageIndex,
            QStringLiteral("Link element %1 has neither /Alt nor tagged content.").arg(element.index),
            QStringLiteral("A link without text cannot be understood or activated reliably by a screen reader."),
            Confidence::fromValue(0.9)));
    }
    if (!sawLink) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1,
            QStringLiteral("The structure tree contains no links."),
            QStringLiteral("There are no links to check."),
            Confidence::certain()));
    } else if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1,
            QStringLiteral("Every link has a description or content."),
            QStringLiteral("No link is empty."),
            Confidence::certain()));
    }
}

void checkReadingOrder(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::ReadingOrder);
    if (tree.elements.isEmpty()) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1,
            QStringLiteral("There is no structure tree to inspect."),
            QStringLiteral("Reading order can only be checked in a tagged document."),
            Confidence::certain()));
        return;
    }

    bool sawProblem = false;
    QHash<int, QSet<int>> mcidsByPage;
    for (const StructureElement &element : tree.elements) {
        if (element.children.isEmpty() && isContentBearing(element.roleKind)
            && element.mcids.isEmpty() && element.altText.trimmed().isEmpty()
            && !element.malformed) {
            sawProblem = true;
            findings.append(makeFinding(
                rule, FindingStatus::Failed, element.pageIndex,
                QStringLiteral("Element %1 (%2) has no content reference.").arg(element.index).arg(element.role),
                QStringLiteral("An empty content element adds a stop in the reading order that announces nothing."),
                Confidence::fromValue(0.8)));
        }

        for (int mcid : element.mcids) {
            QSet<int> &seen = mcidsByPage[element.pageIndex];
            if (seen.contains(mcid)) {
                sawProblem = true;
                findings.append(makeFinding(
                    rule, FindingStatus::Failed, element.pageIndex,
                    QStringLiteral("MCID %1 is referenced more than once on page %2.")
                        .arg(mcid).arg(element.pageIndex + 1),
                    QStringLiteral("A content item can only belong to one structure element; duplicates scramble the reading order."),
                    Confidence::fromValue(0.9)));
            } else {
                seen.insert(mcid);
            }
        }

        if (!element.mcids.isEmpty() && element.pageIndex < 0) {
            sawProblem = true;
            findings.append(makeFinding(
                rule, FindingStatus::NeedsReview, -1,
                QStringLiteral("Element %1 references MCIDs but its page could not be resolved.").arg(element.index),
                QStringLiteral("The reading order on that page cannot be verified automatically."),
                Confidence::fromValue(0.5)));
        }
    }

    if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1,
            QStringLiteral("Every content element resolves to a unique MCID."),
            QStringLiteral("No empty element or duplicate MCID was found."),
            Confidence::certain()));
    }
}

void checkFormFields(const PdfStructureTree &tree, QVector<AccessibilityFinding> &findings)
{
    const RuleDefinition rule = ruleFor(StructureCheck::FormFieldLabels);
    if (tree.formFields.isEmpty()) {
        findings.append(makeFinding(
            rule, FindingStatus::NotApplicable, -1,
            QStringLiteral("The document contains no form fields."),
            QStringLiteral("There are no form fields to check."),
            Confidence::certain()));
        return;
    }

    bool sawProblem = false;
    for (const StructureFormField &field : tree.formFields) {
        if (!field.tooltip.trimmed().isEmpty()) {
            continue;
        }
        sawProblem = true;
        const QString name = field.name.trimmed().isEmpty()
            ? QStringLiteral("(unnamed field)")
            : field.name;
        findings.append(makeFinding(
            rule, FindingStatus::Failed, field.pageIndex,
            QStringLiteral("Form field \"%1\" has no /TU tooltip.").arg(name),
            QStringLiteral("A field without a tooltip is announced by its internal name, which users may not understand."),
            Confidence::fromValue(0.9)));
    }
    if (!sawProblem) {
        findings.append(makeFinding(
            rule, FindingStatus::Passed, -1,
            QStringLiteral("Every form field has a tooltip."),
            QStringLiteral("No form field is missing its /TU entry."),
            Confidence::certain()));
    }
}

} // namespace

HeadingSequenceResult validateHeadingSequence(const QVector<int> &levels)
{
    HeadingSequenceResult result;
    int previous = 0;
    for (int index = 0; index < levels.size(); ++index) {
        const int level = levels.at(index);
        if (level < 1 || level > 6) {
            if (result.invalidLevelIndex < 0) {
                result.invalidLevelIndex = index;
            }
            continue;
        }
        if (previous == 0 && level > 1 && result.firstHeadingIndex < 0) {
            result.firstHeadingIndex = index;
        } else if (previous > 0 && level > previous + 1 && result.skipIndex < 0) {
            result.skipIndex = index;
        }
        previous = level;
    }
    return result;
}

int PdfStructureReport::count(FindingStatus status) const
{
    return static_cast<int>(std::count_if(
        findings.cbegin(), findings.cend(),
        [status](const AccessibilityFinding &finding) { return finding.status == status; }));
}

int PdfStructureReport::passedCount() const
{
    return count(FindingStatus::Passed);
}

int PdfStructureReport::failedCount() const
{
    return count(FindingStatus::Failed);
}

int PdfStructureReport::needsReviewCount() const
{
    return count(FindingStatus::NeedsReview);
}

QString PdfStructureReport::summary() const
{
    QStringList lines;
    lines << (tree.tagged ? QStringLiteral("Tagged structure tree: present.")
                          : QStringLiteral("Tagged structure tree: absent."));
    lines << QStringLiteral("Checks: %1 passed, %2 failed, %3 need review.")
                 .arg(passedCount())
                 .arg(failedCount())
                 .arg(needsReviewCount());
    lines << QStringLiteral("Automated checks only. This is not a PDF/UA conformance determination or certification.");
    for (const QString &note : notes) {
        lines << note;
    }
    for (const QString &note : tree.notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

PdfStructureReport PdfStructureAnalyzer::evaluate(const PdfStructureTree &tree)
{
    PdfStructureReport report;
    report.tree = tree;
    checkTitle(tree, report.findings);
    checkLanguage(tree, report.findings);
    checkMarkInfo(tree, report.findings);
    checkTaggedStructure(tree, report.findings);
    checkHeadings(tree, report.findings);
    checkFigures(tree, report.findings);
    checkTables(tree, report.findings);
    checkLinks(tree, report.findings);
    checkReadingOrder(tree, report.findings);
    checkFormFields(tree, report.findings);
    return report;
}

QStringList PdfStructureAnalyzer::ruleIds()
{
    return {
        QStringLiteral("pdf-structure/title"),
        QStringLiteral("pdf-structure/language"),
        QStringLiteral("pdf-structure/marked"),
        QStringLiteral("pdf-structure/tagged"),
        QStringLiteral("pdf-structure/headings"),
        QStringLiteral("pdf-structure/figure-alt"),
        QStringLiteral("pdf-structure/table-headers"),
        QStringLiteral("pdf-structure/link-description"),
        QStringLiteral("pdf-structure/reading-order"),
        QStringLiteral("pdf-structure/form-labels")};
}

} // namespace averunie
