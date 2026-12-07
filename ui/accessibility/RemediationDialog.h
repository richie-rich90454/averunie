#pragma once

#include <QDialog>
#include <QVector>

#include "core/domain/DocumentModel.h"
#include "processing/accessibility/RemediationTypes.h"

class QListWidget;
class QPushButton;
class QTextBrowser;

namespace averunie {

/// Reviews proposed accessibility remediations before they are applied.
///
/// The dialog only edits an in-memory copy of the document: the opened file is
/// never written. Applying emits the remediated document through `applied`, and
/// the exact changes stay available through `undoLog`.
class RemediationDialog : public QDialog
{
    Q_OBJECT

public:
    RemediationDialog(const Document &document,
                      const QVector<RemediationProposal> &proposals,
                      QWidget *parent = nullptr);

    /// The exact changes made by the last Apply, in application order.
    [[nodiscard]] const QVector<AppliedRemediation> &undoLog() const { return m_undoLog; }

signals:
    void applied(const Document &document);

private:
    void buildUi();
    void refreshDetails();
    void updateApplyButton();
    void applySelected();
    [[nodiscard]] QVector<RemediationProposal> selectedProposals() const;

    Document m_document;
    QVector<RemediationProposal> m_proposals;
    QVector<AppliedRemediation> m_undoLog;
    QListWidget *m_proposalList = nullptr;
    QTextBrowser *m_details = nullptr;
    QPushButton *m_applyButton = nullptr;
};

} // namespace averunie
