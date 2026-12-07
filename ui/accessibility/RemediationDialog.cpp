#include "RemediationDialog.h"

#include "processing/accessibility/RemediationEngine.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QSplitter>
#include <QTextBrowser>
#include <QVBoxLayout>

namespace averunie {
namespace {

QString locationText(const RemediationProposal &proposal)
{
    if (proposal.pageIndex < 0) {
        return QStringLiteral("Document");
    }
    QString location = QStringLiteral("Page %1").arg(proposal.pageIndex + 1);
    if (proposal.blockId != 0) {
        location += QStringLiteral(" \u00b7 Block %1").arg(proposal.blockId);
    }
    return location;
}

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

QString detailRow(const QString &label, const QString &value)
{
    const QString shown = value.isEmpty() ? QStringLiteral("(empty)") : value;
    return QStringLiteral("<p><b>%1</b><br/>%2</p>")
        .arg(label.toHtmlEscaped(), shown.toHtmlEscaped());
}

} // namespace

RemediationDialog::RemediationDialog(const Document &document,
                                     const QVector<RemediationProposal> &proposals,
                                     QWidget *parent)
    : QDialog(parent)
    , m_document(document)
    , m_proposals(proposals)
{
    setWindowTitle(QStringLiteral("Accessibility remediation"));
    resize(760, 520);
    buildUi();
}

void RemediationDialog::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(12);

    auto *title = new QLabel(QStringLiteral("Review remediation proposals"), this);
    title->setObjectName(QStringLiteral("sectionTitle"));
    auto *note = new QLabel(
        QStringLiteral("The source file is not modified. Selected changes apply only to the "
                       "in-memory document representation and can be undone."),
        this);
    note->setObjectName(QStringLiteral("subtle"));
    note->setWordWrap(true);
    layout->addWidget(title);
    layout->addWidget(note);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    m_proposalList = new QListWidget(splitter);
    m_proposalList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_proposalList->setAlternatingRowColors(true);
    m_proposalList->setWordWrap(true);

    m_details = new QTextBrowser(splitter);
    m_details->setOpenExternalLinks(false);
    m_details->setFrameShape(QFrame::NoFrame);

    splitter->addWidget(m_proposalList);
    splitter->addWidget(m_details);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({300, 440});
    layout->addWidget(splitter, 1);

    auto *buttons = new QDialogButtonBox(this);
    m_applyButton = buttons->addButton(QStringLiteral("Apply"), QDialogButtonBox::AcceptRole);
    m_applyButton->setObjectName(QStringLiteral("primaryButton"));
    buttons->addButton(QDialogButtonBox::Cancel);
    layout->addWidget(buttons);

    for (int index = 0; index < m_proposals.size(); ++index) {
        const RemediationProposal &proposal = m_proposals[index];
        auto *item = new QListWidgetItem(m_proposalList);
        item->setText(QStringLiteral("%1\n%2").arg(proposal.description, locationText(proposal)));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
        item->setData(Qt::UserRole, index);
    }

    connect(m_proposalList, &QListWidget::currentRowChanged, this,
            [this](int) { refreshDetails(); });
    connect(m_proposalList, &QListWidget::itemChanged, this,
            [this](QListWidgetItem *) { updateApplyButton(); });
    connect(m_applyButton, &QPushButton::clicked, this, &RemediationDialog::applySelected);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    if (m_proposalList->count() > 0) {
        m_proposalList->setCurrentRow(0);
    } else {
        m_details->setHtml(
            QStringLiteral("<p>No automatic remediation is available for the current findings.</p>"));
    }
    updateApplyButton();
}

void RemediationDialog::refreshDetails()
{
    const int row = m_proposalList->currentRow();
    if (row < 0) {
        m_details->clear();
        return;
    }
    const int index = m_proposalList->item(row)->data(Qt::UserRole).toInt();
    if (index < 0 || index >= m_proposals.size()) {
        m_details->clear();
        return;
    }

    const RemediationProposal &proposal = m_proposals[index];
    QString html = QStringLiteral("<h3>%1</h3>").arg(proposal.description.toHtmlEscaped());
    html += detailRow(QStringLiteral("Location"), locationText(proposal));
    html += detailRow(QStringLiteral("Before"), proposal.before);
    html += detailRow(QStringLiteral("After"), proposal.after);
    html += detailRow(QStringLiteral("Confidence"), confidenceText(proposal.confidence));
    html += detailRow(QStringLiteral("Reversible"),
                      proposal.reversible ? QStringLiteral("Yes") : QStringLiteral("No"));
    m_details->setHtml(html);
}

void RemediationDialog::updateApplyButton()
{
    m_applyButton->setEnabled(!selectedProposals().isEmpty());
}

QVector<RemediationProposal> RemediationDialog::selectedProposals() const
{
    QVector<RemediationProposal> selected;
    for (int row = 0; row < m_proposalList->count(); ++row) {
        const QListWidgetItem *item = m_proposalList->item(row);
        if (item->checkState() != Qt::Checked) {
            continue;
        }
        const int index = item->data(Qt::UserRole).toInt();
        if (index >= 0 && index < m_proposals.size()) {
            selected.append(m_proposals[index]);
        }
    }
    return selected;
}

void RemediationDialog::applySelected()
{
    const QVector<RemediationProposal> selected = selectedProposals();
    if (selected.isEmpty()) {
        return;
    }

    const RemediationEngine engine;
    const RemediationResult result = engine.apply(m_document, selected);
    m_undoLog = result.undoLog;
    emit applied(result.document);
    accept();
}

} // namespace averunie
