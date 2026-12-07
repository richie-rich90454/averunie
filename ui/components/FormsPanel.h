#pragma once

#include <QWidget>

#include "pdf/forms/PdfFormInspector.h"

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace averunie {

/// Read-only inspection of PDF form fields.
///
/// The table lists every field qpdf can find. Editing controls are enabled only
/// for simple text and checkbox fields when this build can actually write them;
/// otherwise they stay disabled and say why.
class FormsPanel : public QWidget
{
    Q_OBJECT

public:
    explicit FormsPanel(QWidget *parent = nullptr);

    /// Set the file to inspect. It is not inspected until the user asks.
    void setDocumentPath(const QString &path);

private:
    void buildUi();
    void browseForInput();
    void browseForOutput();
    void inspectDocument();
    void updateEditingControls();
    void applyFieldValue();

    void showInspection(const PdfFormInspection &inspection);
    void showError(const Error &error);

    PdfFormInspection m_inspection;
    QLineEdit *m_pathEdit = nullptr;
    QPushButton *m_inspectButton = nullptr;
    QLabel *m_warningLabel = nullptr;
    QTableWidget *m_fieldTable = nullptr;
    QLineEdit *m_fieldName = nullptr;
    QLineEdit *m_fieldValue = nullptr;
    QCheckBox *m_checkedBox = nullptr;
    QLineEdit *m_outputPath = nullptr;
    QPushButton *m_browseOutput = nullptr;
    QPushButton *m_applyButton = nullptr;
    QLabel *m_statusLabel = nullptr;
};

} // namespace averunie
