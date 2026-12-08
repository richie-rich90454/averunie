#pragma once

#include <QWidget>

#include <thread>

#include "pdf/security/SignatureInspector.h"
#include "pdf/security/SignatureVerifier.h"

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
    ~SignaturesPanel() override;

    void setDocumentPath(const QString &path);

private:
    void buildUi();
    void browseForInput();
    void inspectDocument();
    void verifySignatures();
    void showInspection(const PdfSignatureInspection &inspection);
    void showVerification(const PdfSignatureVerificationReport &report);
    void showError(const Error &error);

    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_warningLabel = nullptr;
    QTableWidget *m_signatureTable = nullptr;
    QPushButton *m_verifyButton = nullptr;
    QTableWidget *m_verificationTable = nullptr;
    QLabel *m_verificationLabel = nullptr;
    QPushButton *m_modifyButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    std::jthread m_verifyThread;
};

} // namespace averunie
