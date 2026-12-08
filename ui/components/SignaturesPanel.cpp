#include "SignaturesPanel.h"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace averunie {
namespace {

constexpr int kColumnCount = 7;

QTableWidgetItem *cell(const QString &text)
{
    auto *item = new QTableWidgetItem(text);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    return item;
}

QString dashFor(const QString &text)
{
    return text.isEmpty() ? QStringLiteral("-") : text;
}

} // namespace

SignaturesPanel::SignaturesPanel(QWidget *parent) : QWidget(parent)
{
    buildUi();
}

SignaturesPanel::~SignaturesPanel()
{
    if (m_verifyThread.joinable()) {
        m_verifyThread.join();
    }
}

void SignaturesPanel::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *pathRow = new QHBoxLayout();
    m_pathEdit = new QLineEdit(this);
    m_pathEdit->setPlaceholderText(tr("PDF file"));
    m_pathEdit->setAccessibleName(tr("PDF file"));
    auto *browseButton = new QPushButton(tr("Browse..."), this);
    auto *inspectButton = new QPushButton(tr("Inspect signatures"), this);
    m_verifyButton = new QPushButton(tr("Verify signatures"), this);
    m_verifyButton->setAccessibleName(tr("Verify signatures cryptographically"));
    if (!SignatureVerifier::isAvailable()) {
        m_verifyButton->setEnabled(false);
        m_verifyButton->setToolTip(SignatureVerifier::unavailableReason());
    }
    pathRow->addWidget(m_pathEdit, 1);
    pathRow->addWidget(browseButton);
    pathRow->addWidget(inspectButton);
    pathRow->addWidget(m_verifyButton);
    layout->addLayout(pathRow);

    m_warningLabel = new QLabel(this);
    m_warningLabel->setWordWrap(true);
    m_warningLabel->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_warningLabel);

    m_signatureTable = new QTableWidget(0, kColumnCount, this);
    m_signatureTable->setHorizontalHeaderLabels(
        {tr("Field"), tr("Page"), tr("Signed"), tr("Signer"), tr("Reason"),
         tr("Signed at"), tr("SubFilter")});
    m_signatureTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_signatureTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_signatureTable->setAccessibleName(tr("Signature fields"));
    m_signatureTable->verticalHeader()->setVisible(false);
    m_signatureTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    layout->addWidget(m_signatureTable, 1);

    m_verificationLabel = new QLabel(this);
    m_verificationLabel->setWordWrap(true);
    m_verificationLabel->setObjectName(QStringLiteral("subtle"));
    m_verificationLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_verificationLabel);

    m_verificationTable = new QTableWidget(0, 6, this);
    m_verificationTable->setHorizontalHeaderLabels(
        {tr("Field"), tr("Cryptographic"), tr("Certificate trust"), tr("Coverage"),
         tr("Signer"), tr("Summary")});
    m_verificationTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_verificationTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_verificationTable->setAccessibleName(tr("Signature verification results"));
    m_verificationTable->verticalHeader()->setVisible(false);
    m_verificationTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
    layout->addWidget(m_verificationTable, 1);

    m_modifyButton = new QPushButton(tr("Modify document..."), this);
    m_modifyButton->setEnabled(false);
    m_modifyButton->setToolTip(
        tr("Editing a signed PDF invalidates its signature. Use the PDF tools only after deciding to break it."));
    layout->addWidget(m_modifyButton, 0, Qt::AlignRight);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_statusLabel);

    connect(browseButton, &QPushButton::clicked, this, &SignaturesPanel::browseForInput);
    connect(inspectButton, &QPushButton::clicked, this, &SignaturesPanel::inspectDocument);
    connect(m_verifyButton, &QPushButton::clicked, this, &SignaturesPanel::verifySignatures);
}

void SignaturesPanel::setDocumentPath(const QString &path)
{
    m_pathEdit->setText(path);
    m_signatureTable->setRowCount(0);
    m_verificationTable->setRowCount(0);
    m_verificationLabel->clear();
    m_warningLabel->clear();
    m_statusLabel->clear();
}

void SignaturesPanel::browseForInput()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a PDF"), m_pathEdit->text(),
        tr("PDF files (*.pdf);;All files (*)"));
    if (!path.isEmpty()) {
        setDocumentPath(path);
    }
}

void SignaturesPanel::inspectDocument()
{
    const QString path = m_pathEdit->text().trimmed();
    m_signatureTable->setRowCount(0);
    m_warningLabel->clear();
    if (path.isEmpty()) {
        m_statusLabel->setText(tr("Choose a PDF first."));
        return;
    }

    const Result<PdfSignatureInspection> result =
        SignatureInspector::inspect({path, {}});
    if (!result) {
        showError(result.error());
        return;
    }
    showInspection(*result);
}

void SignaturesPanel::showInspection(const PdfSignatureInspection &inspection)
{
    m_signatureTable->setRowCount(static_cast<int>(inspection.signatures.size()));
    for (int row = 0; row < inspection.signatures.size(); ++row) {
        const PdfSignatureField &field = inspection.signatures.at(row);
        m_signatureTable->setItem(row, 0, cell(field.fullyQualifiedName));
        m_signatureTable->setItem(row, 1, cell(field.pageIndex >= 0
                                                 ? QString::number(field.pageIndex + 1)
                                                 : QStringLiteral("-")));
        m_signatureTable->setItem(row, 2, cell(field.signatureDictionaryPresent ? tr("Yes") : tr("No")));
        m_signatureTable->setItem(row, 3, cell(dashFor(field.signerName)));
        m_signatureTable->setItem(row, 4, cell(dashFor(field.reason)));
        m_signatureTable->setItem(row, 5, cell(dashFor(field.signingTime)));
        m_signatureTable->setItem(row, 6, cell(dashFor(field.subFilter)));
    }

    if (inspection.isSigned()) {
        m_warningLabel->setText(inspection.modificationWarning());
    } else if (inspection.checked) {
        m_warningLabel->setText(tr("No signed signature field was detected. This does not prove the document was never signed."));
    } else {
        m_warningLabel->setText(tr("Signatures were not inspected."));
    }
    m_statusLabel->setText(inspection.summary());
}

void SignaturesPanel::verifySignatures()
{
    const QString path = m_pathEdit->text().trimmed();
    m_verificationTable->setRowCount(0);
    if (path.isEmpty()) {
        m_verificationLabel->setText(tr("Choose a PDF first."));
        return;
    }
    if (!SignatureVerifier::isAvailable()) {
        m_verificationLabel->setText(SignatureVerifier::unavailableReason());
        return;
    }
    if (m_verifyThread.joinable()) {
        m_verifyThread.join();
    }
    m_verifyButton->setEnabled(false);
    m_verificationLabel->setText(tr("Verifying signatures..."));
    m_verifyThread = std::jthread([this, path](std::stop_token) {
        Result<PdfSignatureVerificationReport> report = SignatureVerifier::verify({path, {}});
        QMetaObject::invokeMethod(
            this,
            [this, report = std::move(report)]() {
                m_verifyButton->setEnabled(true);
                if (!report) {
                    m_verificationLabel->setText(
                        tr("Verification failed: %1").arg(report.error().toString()));
                    return;
                }
                showVerification(*report);
            },
            Qt::QueuedConnection);
    });
}

void SignaturesPanel::showVerification(const PdfSignatureVerificationReport &report)
{
    m_verificationTable->setRowCount(static_cast<int>(report.signatures.size()));
    for (int row = 0; row < report.signatures.size(); ++row) {
        const PdfSignatureVerification &signature = report.signatures.at(row);
        QString cryptographic = signature.cryptographicallyVerified() ? tr("Verified")
                                                                     : tr("Not verified");
        if (!signature.cms.failure.isEmpty()) {
            cryptographic += QStringLiteral(" - ") + signature.cms.failure;
        }
        QString coverage = tr("Partial");
        if (signature.coverage.coversWholeFile) {
            coverage = tr("Whole file");
        } else if (signature.coverage.modifiedAfterSigning) {
            coverage = signature.coverage.trailingDataLooksLikeIncrementalUpdate
                ? tr("Incremental update after signing")
                : tr("Modified after signing");
        }
        m_verificationTable->setItem(row, 0, cell(signature.fieldName));
        m_verificationTable->setItem(row, 1, cell(cryptographic));
        m_verificationTable->setItem(row, 2, cell(certificateTrustName(signature.cms.trust)));
        m_verificationTable->setItem(row, 3, cell(coverage));
        m_verificationTable->setItem(row, 4, cell(dashFor(signature.cms.signerSubject)));
        m_verificationTable->setItem(row, 5, cell(signature.summaryLine()));
    }

    QString summary = report.summary();
    if (!report.notes.isEmpty()) {
        summary += QLatin1Char('\n') + report.notes.join(QLatin1Char('\n'));
    }
    summary += QLatin1Char('\n')
        + tr("Cryptographic validity and certificate trust are independent: a valid signature "
             "does not prove who signed the document, and a trusted certificate does not prove "
             "the signature is valid.");
    m_verificationLabel->setText(summary);
}

void SignaturesPanel::showError(const Error &error)
{
    QString text = QStringLiteral("Error: %1").arg(error.message);
    if (!error.detail.isEmpty()) {
        text += QLatin1Char('\n') + error.detail;
    }
    m_statusLabel->setText(text);
}

} // namespace averunie
