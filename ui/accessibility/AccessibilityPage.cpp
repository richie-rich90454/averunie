#include "AccessibilityPage.h"

#include "processing/accessibility/AccessibilityEngine.h"
#include "processing/accessibility/ContrastAnalyzer.h"
#include "processing/accessibility/RemediationEngine.h"
#include "ui/accessibility/RemediationDialog.h"
#include "ui/components/ContrastReportWidget.h"

#include <QComboBox>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QTextBrowser>
#include <QVBoxLayout>

#include <limits>

namespace averunie {
namespace {

QString confidenceText(const Confidence &confidence)
{
    QString level;
    switch (confidence.level) {
    case ConfidenceLevel::Certain:
        level = QStringLiteral("Certain");
        break;
    case ConfidenceLevel::Probable:
        level = QStringLiteral("Probable");
        break;
    case ConfidenceLevel::Uncertain:
        level = QStringLiteral("Uncertain");
        break;
    case ConfidenceLevel::HumanReviewed:
        level = QStringLiteral("Human reviewed");
        break;
    }

    return QStringLiteral("%1% (%2)").arg(qRound(confidence.value * 100.0)).arg(level);
}

QString locationText(const AccessibilityFinding &finding)
{
    if (finding.pageIndex < 0) {
        return QStringLiteral("Document");
    }
    QString location = QStringLiteral("Page %1").arg(finding.pageIndex + 1);
    if (finding.blockId != 0) {
        location += QStringLiteral(" \u00b7 Block %1").arg(finding.blockId);
    }
    return location;
}

QString section(const QString &title, const QString &body)
{
    if (body.trimmed().isEmpty()) {
        return {};
    }
    return QStringLiteral("<p><b>%1</b><br/>%2</p>").arg(title, body.toHtmlEscaped());
}

} // namespace

AccessibilityPage::AccessibilityPage(QWidget *parent) : QWidget(parent)
{
    buildUi();
    clearDocument();
}

void AccessibilityPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(32, 28, 32, 28);
    layout->setSpacing(14);

    auto *title = new QLabel(QStringLiteral("Accessibility"), this);
    title->setObjectName(QStringLiteral("pageTitle"));
    auto *subtitle = new QLabel(
        QStringLiteral("Inspect a document against explicit accessibility rules. Findings describe potential problems; they are not a PDF/UA certification."),
        this);
    subtitle->setObjectName(QStringLiteral("subtle"));
    subtitle->setWordWrap(true);
    layout->addWidget(title);
    layout->addWidget(subtitle);

    auto *headerRow = new QHBoxLayout();
    m_documentLabel = new QLabel(this);
    m_documentLabel->setObjectName(QStringLiteral("sectionTitle"));
    m_recheckButton = new QPushButton(QStringLiteral("Re-check"), this);
    m_recheckButton->setObjectName(QStringLiteral("primaryButton"));
    m_remediateButton = new QPushButton(QStringLiteral("Remediate"), this);
    headerRow->addWidget(m_documentLabel, 1);
    headerRow->addWidget(m_recheckButton);
    headerRow->addWidget(m_remediateButton);
    layout->addLayout(headerRow);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setObjectName(QStringLiteral("subtle"));
    m_summaryLabel->setWordWrap(true);
    layout->addWidget(m_summaryLabel);

    auto *filters = new QHBoxLayout();
    filters->setSpacing(8);
    auto *severityLabel = new QLabel(QStringLiteral("Severity"), this);
    m_severityFilter = new QComboBox(this);
    m_severityFilter->addItem(QStringLiteral("All"), -1);
    const FindingSeverity severities[] = {
        FindingSeverity::Critical,
        FindingSeverity::Serious,
        FindingSeverity::Moderate,
        FindingSeverity::Minor,
        FindingSeverity::Info};
    for (const FindingSeverity severity : severities) {
        m_severityFilter->addItem(findingSeverityName(severity), static_cast<int>(severity));
    }
    auto *statusLabel = new QLabel(QStringLiteral("Status"), this);
    m_statusFilter = new QComboBox(this);
    m_statusFilter->addItem(QStringLiteral("All"), -1);
    const FindingStatus statuses[] = {
        FindingStatus::Failed,
        FindingStatus::NeedsReview,
        FindingStatus::Passed,
        FindingStatus::NotApplicable,
        FindingStatus::NotChecked};
    for (const FindingStatus status : statuses) {
        m_statusFilter->addItem(findingStatusName(status), static_cast<int>(status));
    }
    filters->addWidget(severityLabel);
    filters->addWidget(m_severityFilter);
    filters->addSpacing(12);
    filters->addWidget(statusLabel);
    filters->addWidget(m_statusFilter);
    filters->addStretch(1);
    layout->addLayout(filters);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    m_findingsList = new QListWidget(splitter);
    m_findingsList->setObjectName(QStringLiteral("findingsList"));
    m_findingsList->setAccessibleName(QStringLiteral("Accessibility findings"));
    m_findingsList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_findingsList->setAlternatingRowColors(true);
    m_findingsList->setWordWrap(true);

    auto *detailPanel = new QWidget(splitter);
    auto *detailLayout = new QVBoxLayout(detailPanel);
    detailLayout->setContentsMargins(12, 0, 0, 0);
    detailLayout->setSpacing(8);
    m_detailView = new QTextBrowser(detailPanel);
    m_detailView->setOpenExternalLinks(false);
    m_detailView->setFrameShape(QFrame::NoFrame);
    m_navigateButton = new QPushButton(QStringLiteral("Go to location"), detailPanel);
    m_navigateButton->setEnabled(false);
    detailLayout->addWidget(m_detailView, 1);
    detailLayout->addWidget(m_navigateButton, 0, Qt::AlignRight);

    splitter->addWidget(m_findingsList);
    splitter->addWidget(detailPanel);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({320, 480});
    layout->addWidget(splitter, 1);

    auto *contrastGroup = new QGroupBox(QStringLiteral("Contrast"), this);
    contrastGroup->setAccessibleName(QStringLiteral("Contrast analysis"));
    contrastGroup->setMaximumHeight(260);
    auto *contrastLayout = new QVBoxLayout(contrastGroup);
    contrastLayout->setSpacing(8);

    auto *contrastHeader = new QHBoxLayout();
    m_contrastSummary = new QLabel(
        QStringLiteral("Measure the contrast of colored text against the page background."),
        contrastGroup);
    m_contrastSummary->setObjectName(QStringLiteral("subtle"));
    m_contrastSummary->setWordWrap(true);
    m_contrastButton = new QPushButton(QStringLiteral("Check contrast"), contrastGroup);
    m_contrastButton->setAccessibleName(QStringLiteral("Check text contrast"));
    m_contrastButton->setAccessibleDescription(
        QStringLiteral("Runs the WCAG contrast analysis on the current document."));
    contrastHeader->addWidget(m_contrastSummary, 1);
    contrastHeader->addWidget(m_contrastButton);
    contrastLayout->addLayout(contrastHeader);

    auto *contrastBody = new QHBoxLayout();
    contrastBody->setSpacing(12);
    m_contrastList = new QListWidget(contrastGroup);
    m_contrastList->setAccessibleName(QStringLiteral("Contrast findings"));
    m_contrastList->setAccessibleDescription(QStringLiteral(
        "Contrast results for the current document. Press Enter on a finding to go to its location."));
    m_contrastList->setAlternatingRowColors(true);
    m_contrastList->setWordWrap(true);
    m_contrastList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_contrastReport = new ContrastReportWidget(contrastGroup);
    m_contrastReport->setMinimumWidth(300);
    contrastBody->addWidget(m_contrastList, 1);
    contrastBody->addWidget(m_contrastReport, 1);
    contrastLayout->addLayout(contrastBody);
    layout->addWidget(contrastGroup);

    connect(m_recheckButton, &QPushButton::clicked, this, &AccessibilityPage::runCheck);
    connect(m_remediateButton, &QPushButton::clicked, this, &AccessibilityPage::openRemediation);
    connect(m_severityFilter, &QComboBox::currentIndexChanged, this, &AccessibilityPage::refreshFindings);
    connect(m_statusFilter, &QComboBox::currentIndexChanged, this, &AccessibilityPage::refreshFindings);
    connect(m_findingsList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) {
            clearDetail();
            return;
        }
        showFinding(m_findingsList->item(row)->data(Qt::UserRole).toInt());
    });
    connect(m_findingsList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            navigateToFinding(item->data(Qt::UserRole).toInt());
        }
    });
    connect(m_navigateButton, &QPushButton::clicked, this, [this]() {
        navigateToFinding(m_shownFinding);
    });

    connect(m_contrastButton, &QPushButton::clicked, this, &AccessibilityPage::runContrastCheck);
    connect(m_contrastList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) {
            m_contrastReport->clear();
            return;
        }
        showContrastFinding(m_contrastList->item(row)->data(Qt::UserRole).toInt());
    });
    connect(m_contrastList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            navigateToContrastFinding(item->data(Qt::UserRole).toInt());
        }
    });
    connect(m_contrastList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            navigateToContrastFinding(item->data(Qt::UserRole).toInt());
        }
    });
}

void AccessibilityPage::setDocument(const Document &document)
{
    m_document = document;
    m_hasDocument = true;

    QString name = document.displayName;
    if (name.isEmpty()) {
        name = QFileInfo(document.sourcePath).fileName();
    }
    m_documentLabel->setText(name.isEmpty() ? QStringLiteral("Untitled document") : name);
    m_recheckButton->setEnabled(true);
    m_remediateButton->setEnabled(true);
    m_severityFilter->setEnabled(true);
    m_statusFilter->setEnabled(true);
    m_contrastButton->setEnabled(true);
    runCheck();
    runContrastCheck();
}

void AccessibilityPage::clearDocument()
{
    m_document = {};
    m_hasDocument = false;
    m_findings.clear();
    m_contrastFindings.clear();
    m_documentLabel->setText(QStringLiteral("No document open"));
    m_recheckButton->setEnabled(false);
    m_remediateButton->setEnabled(false);
    m_severityFilter->setEnabled(false);
    m_statusFilter->setEnabled(false);
    m_contrastButton->setEnabled(false);
    m_findingsList->clear();
    m_contrastList->clear();
    m_contrastReport->clear();
    m_contrastSummary->setText(
        QStringLiteral("Open a document to measure the contrast of its text."));
    clearDetail();
    refreshSummary();
}

void AccessibilityPage::runCheck()
{
    if (!m_hasDocument) {
        return;
    }
    const AccessibilityEngine engine;
    m_findings = engine.evaluate(m_document);
    m_shownFinding = -1;
    refreshFindings();
    refreshSummary();
}

void AccessibilityPage::runContrastCheck()
{
    m_contrastFindings.clear();
    m_contrastList->clear();
    m_contrastReport->clear();

    if (!m_hasDocument) {
        m_contrastSummary->setText(
            QStringLiteral("Open a document to measure the contrast of its text."));
        return;
    }

    const ContrastAnalyzer analyzer;
    m_contrastFindings = analyzer.analyzeDocument(m_document);

    int problems = 0;
    for (int index = 0; index < m_contrastFindings.size(); ++index) {
        const AccessibilityFinding &finding = m_contrastFindings[index];
        if (finding.status == FindingStatus::Failed
            || finding.status == FindingStatus::NeedsReview) {
            ++problems;
        }
        auto *item = new QListWidgetItem(m_contrastList);
        item->setText(QStringLiteral("%1  \u00b7  %2\n%3")
                          .arg(findingStatusName(finding.status), locationText(finding),
                               finding.evidence));
        item->setData(Qt::UserRole, index);
        item->setToolTip(finding.description);
    }

    const QString plural = m_contrastFindings.size() == 1 ? QString() : QStringLiteral("s");
    m_contrastSummary->setText(
        problems == 0
            ? QStringLiteral("%1 contrast finding%2; none need attention.")
                  .arg(m_contrastFindings.size())
                  .arg(plural)
            : QStringLiteral("%1 contrast finding%2; %3 failed or need review.")
                  .arg(m_contrastFindings.size())
                  .arg(plural)
                  .arg(problems));

    if (m_contrastList->count() > 0) {
        m_contrastList->setCurrentRow(0);
    }
}

void AccessibilityPage::showContrastFinding(int findingIndex)
{
    m_contrastReport->clear();
    if (findingIndex < 0 || findingIndex >= m_contrastFindings.size()) {
        return;
    }

    const AccessibilityFinding &finding = m_contrastFindings[findingIndex];
    if (finding.pageIndex < 0 || finding.pageIndex >= m_document.pages.size()
        || finding.blockId == 0) {
        return;
    }

    for (const Block &block : m_document.pages[finding.pageIndex].blocks) {
        if (block.id != finding.blockId) {
            continue;
        }
        const TextSpan *worst = nullptr;
        double worstRatio = std::numeric_limits<double>::max();
        for (const TextSpan &span : block.spans) {
            if (!span.color.isValid()) {
                continue;
            }
            const double ratio = ContrastAnalyzer::contrastRatio(span.color, QColor(Qt::white));
            if (worst == nullptr || ratio < worstRatio) {
                worst = &span;
                worstRatio = ratio;
            }
        }
        if (worst != nullptr) {
            const ContrastAnalyzer analyzer;
            m_contrastReport->setResult(analyzer.evaluate(
                worst->color, QColor(Qt::white), worst->fontSize, worst->bold));
        }
        return;
    }
}

void AccessibilityPage::navigateToContrastFinding(int findingIndex)
{
    if (findingIndex < 0 || findingIndex >= m_contrastFindings.size()) {
        return;
    }
    const AccessibilityFinding &finding = m_contrastFindings[findingIndex];
    if (finding.pageIndex < 0) {
        return;
    }
    emit navigateToLocation(finding.pageIndex, static_cast<quint64>(finding.blockId));
}

void AccessibilityPage::openRemediation()
{
    if (!m_hasDocument) {
        return;
    }
    const RemediationEngine engine;
    const QVector<RemediationProposal> proposals = engine.buildProposals(m_document, m_findings);
    if (proposals.isEmpty()) {
        QMessageBox::information(
            this, QStringLiteral("No automatic remediation"),
            QStringLiteral("None of the current findings can be remediated automatically. "
                           "Findings that need human review must be fixed in the source document."));
        return;
    }
    auto *dialog = new RemediationDialog(m_document, proposals, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &RemediationDialog::applied, this, [this](const Document &document) {
        m_document = document;
        runCheck();
    });
    dialog->open();
}

void AccessibilityPage::refreshSummary()
{
    if (!m_hasDocument) {
        m_summaryLabel->setText(QStringLiteral("Open a document to inspect its accessibility."));
        return;
    }

    int failed = 0;
    int needsReview = 0;
    int passed = 0;
    int notApplicable = 0;
    int notChecked = 0;
    for (const AccessibilityFinding &finding : m_findings) {
        switch (finding.status) {
        case FindingStatus::Failed:
            ++failed;
            break;
        case FindingStatus::NeedsReview:
            ++needsReview;
            break;
        case FindingStatus::Passed:
            ++passed;
            break;
        case FindingStatus::NotApplicable:
            ++notApplicable;
            break;
        case FindingStatus::NotChecked:
            ++notChecked;
            break;
        }
    }

    m_summaryLabel->setText(
        QStringLiteral("%1 page%2  \u00b7  %3 finding%4: %5 failed, %6 need review, %7 passed, %8 not applicable, %9 not checked")
            .arg(m_document.pageCount())
            .arg(m_document.pageCount() == 1 ? QString() : QStringLiteral("s"))
            .arg(m_findings.size())
            .arg(m_findings.size() == 1 ? QString() : QStringLiteral("s"))
            .arg(failed)
            .arg(needsReview)
            .arg(passed)
            .arg(notApplicable)
            .arg(notChecked));
}

void AccessibilityPage::refreshFindings()
{
    const int previous = m_shownFinding;
    const int severityValue = m_severityFilter->currentData().toInt();
    const int statusValue = m_statusFilter->currentData().toInt();

    m_findingsList->clear();
    for (int index = 0; index < m_findings.size(); ++index) {
        const AccessibilityFinding &finding = m_findings[index];
        if (severityValue >= 0 && static_cast<int>(finding.severity) != severityValue) {
            continue;
        }
        if (statusValue >= 0 && static_cast<int>(finding.status) != statusValue) {
            continue;
        }
        auto *item = new QListWidgetItem(m_findingsList);
        item->setText(QStringLiteral("%1  \u00b7  %2\n%3  \u00b7  %4")
                          .arg(findingStatusName(finding.status),
                               findingSeverityName(finding.severity),
                               finding.title,
                               locationText(finding)));
        item->setData(Qt::UserRole, index);
        item->setToolTip(finding.description);
    }

    if (previous >= 0) {
        for (int row = 0; row < m_findingsList->count(); ++row) {
            if (m_findingsList->item(row)->data(Qt::UserRole).toInt() == previous) {
                m_findingsList->setCurrentRow(row);
                return;
            }
        }
    }
    if (m_findingsList->count() > 0) {
        m_findingsList->setCurrentRow(0);
    } else {
        clearDetail();
    }
}

void AccessibilityPage::showFinding(int findingIndex)
{
    if (findingIndex < 0 || findingIndex >= m_findings.size()) {
        clearDetail();
        return;
    }

    m_shownFinding = findingIndex;
    const AccessibilityFinding &finding = m_findings[findingIndex];
    m_navigateButton->setEnabled(finding.pageIndex >= 0);

    QString html;
    html += QStringLiteral("<p style=\"font-size:15px; font-weight:600;\">%1</p>")
                .arg(finding.title.toHtmlEscaped());
    html += QStringLiteral("<p>%1</p>").arg(finding.description.toHtmlEscaped());
    html += QStringLiteral("<p><b>Rule:</b> %1<br/><b>Severity:</b> %2<br/><b>Status:</b> %3<br/><b>Location:</b> %4<br/><b>Confidence:</b> %5<br/><b>Review:</b> %6</p>")
                .arg(finding.ruleId.toHtmlEscaped(),
                     findingSeverityName(finding.severity),
                     findingStatusName(finding.status),
                     locationText(finding).toHtmlEscaped(),
                     confidenceText(finding.confidence),
                     finding.reviewStatus.toHtmlEscaped());
    html += section(QStringLiteral("Evidence"), finding.evidence);
    html += section(QStringLiteral("Explanation"), finding.explanation);
    html += section(QStringLiteral("Remediation"), finding.remediation);
    m_detailView->setHtml(html);
}

void AccessibilityPage::clearDetail()
{
    m_shownFinding = -1;
    m_navigateButton->setEnabled(false);
    m_detailView->setHtml(
        QStringLiteral("<p>Select a finding to see its evidence, explanation, and remediation.</p>"));
}

void AccessibilityPage::navigateToFinding(int findingIndex)
{
    if (findingIndex < 0 || findingIndex >= m_findings.size()) {
        return;
    }
    const AccessibilityFinding &finding = m_findings[findingIndex];
    if (finding.pageIndex < 0) {
        return;
    }
    emit navigateToLocation(finding.pageIndex, static_cast<quint64>(finding.blockId));
}

} // namespace averunie
