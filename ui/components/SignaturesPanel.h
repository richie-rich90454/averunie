#pragma once

#include <QWidget>

#include "pdf/security/SignatureInspector.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace averunie {

/// Read-only inspection of PDF signatures.
///
/// It shows signature fields and warns before any modification. It never
/// claims that a signature is valid or trusted; only its structure is checked.
class SignaturesPanel : public QWidget
{
    Q_OBJECT

public:
    explicit SignaturesPanel(QWidget *parent = nullptr);

    void setDocumentPath(const QString &path);

private:
    void buildUi();
    void browseForInput();
    void inspectDocument();
    void showInspection(const PdfSignatureInspection &inspection);
    void showError(const Error &error);

    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_warningLabel = nullptr;
    QTableWidget *m_signatureTable = nullptr;
    QPushButton *m_modifyButton = nullptr;
    QLabel *m_statusLabel = nullptr;
};

} // namespace averunie
