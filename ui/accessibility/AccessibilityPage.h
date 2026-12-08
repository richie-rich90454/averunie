#pragma once

#include <QWidget>

#include "core/domain/AccessibilityFinding.h"
#include "core/domain/DocumentModel.h"
#include "pdf/accessibility/PdfRemediationWriter.h"
#include "processing/accessibility/RemediationTypes.h"

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QTextBrowser;

namespace averunie {

class ContrastReportWidget;

/// Accessibility inspection workspace: document summary, a filterable list of
/// findings, the evidence, explanation, and remediation for the selected
/// finding, and a contrast section that measures the current document.
class AccessibilityPage : public QWidget
{
    Q_OBJECT

public:
    explicit AccessibilityPage(QWidget *parent = nullptr);

    void setDocument(const Document &document);
    void clearDocument();

signals:
    void navigateToLocation(int pageIndex, quint64 blockId);

private:
    void buildUi();
    void runCheck();
    void runContrastCheck();
    void openRemediation();
    void refreshSummary();
    void refreshFindings();
    void showFinding(int findingIndex);
    void showContrastFinding(int findingIndex);
    void navigateToContrastFinding(int findingIndex);
    void clearDetail();
    void navigateToFinding(int findingIndex);
    void updateWriteButton();
    void writeRemediatedPdf();

    Document m_document;
    bool m_hasDocument = false;
    QVector<AccessibilityFinding> m_findings;
    QVector<AccessibilityFinding> m_contrastFindings;
    QVector<AppliedRemediation> m_appliedChanges;
    int m_shownFinding = -1;

    QLabel *m_documentLabel = nullptr;
    QLabel *m_summaryLabel = nullptr;
    QComboBox *m_severityFilter = nullptr;
    QComboBox *m_statusFilter = nullptr;
    QListWidget *m_findingsList = nullptr;
    QTextBrowser *m_detailView = nullptr;
    QPushButton *m_recheckButton = nullptr;
    QPushButton *m_remediateButton = nullptr;
    QPushButton *m_writePdfButton = nullptr;
    QPushButton *m_navigateButton = nullptr;

    QLabel *m_contrastSummary = nullptr;
    QListWidget *m_contrastList = nullptr;
    ContrastReportWidget *m_contrastReport = nullptr;
    QPushButton *m_contrastButton = nullptr;
};

} // namespace averunie
