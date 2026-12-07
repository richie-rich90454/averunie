#include "AttachmentsPanel.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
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

AttachmentsPanel::AttachmentsPanel(QWidget *parent) : QWidget(parent)
{
    buildUi();
    updateExtractionControls();
}

void AttachmentsPanel::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *pathRow = new QHBoxLayout();
    m_pathEdit = new QLineEdit(this);
    m_pathEdit->setPlaceholderText(tr("PDF file"));
    m_pathEdit->setAccessibleName(tr("PDF file"));
    auto *browseButton = new QPushButton(tr("Browse..."), this);
    browseButton->setAccessibleName(tr("Browse for a PDF"));
    auto *inspectButton = new QPushButton(tr("Inspect attachments"), this);
    inspectButton->setAccessibleName(tr("Inspect attachments"));
    pathRow->addWidget(m_pathEdit, 1);
    pathRow->addWidget(browseButton);
    pathRow->addWidget(inspectButton);
    layout->addLayout(pathRow);

    m_warningLabel = new QLabel(
        tr("Attachments are only saved to disk. Averunie never opens or runs them."),
        this);
    m_warningLabel->setWordWrap(true);
    m_warningLabel->setObjectName(QStringLiteral("subtle"));
    m_warningLabel->setAccessibleName(tr("Attachment safety warning"));
    layout->addWidget(m_warningLabel);

    m_attachmentTable = new QTableWidget(0, kColumnCount, this);
    m_attachmentTable->setHorizontalHeaderLabels(
        {tr("Name"), tr("Type"), tr("Size"), tr("MIME type"), tr("Created"),
         tr("Modified"), tr("Description")});
    m_attachmentTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_attachmentTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_attachmentTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_attachmentTable->setAccessibleName(tr("Attachments in the document"));
    m_attachmentTable->verticalHeader()->setVisible(false);
    m_attachmentTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_attachmentTable->horizontalHeader()->setSectionResizeMode(6, QHeaderView::Stretch);
    layout->addWidget(m_attachmentTable, 1);

    m_extractButton = new QPushButton(tr("Extract..."), this);
    m_extractButton->setAccessibleName(tr("Extract the selected attachment"));
    m_extractButton->setEnabled(false);
    layout->addWidget(m_extractButton, 0, Qt::AlignRight);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setObjectName(QStringLiteral("subtle"));
    m_statusLabel->setAccessibleName(tr("Attachment status"));
    layout->addWidget(m_statusLabel);

    connect(browseButton, &QPushButton::clicked, this, &AttachmentsPanel::browseForInput);
    connect(inspectButton, &QPushButton::clicked, this, &AttachmentsPanel::inspectDocument);
    connect(m_attachmentTable, &QTableWidget::itemSelectionChanged,
            this, &AttachmentsPanel::updateExtractionControls);
    connect(m_extractButton, &QPushButton::clicked, this, &AttachmentsPanel::extractCurrent);
}

void AttachmentsPanel::setDocumentPath(const QString &path)
{
    m_pathEdit->setText(path);
    m_inspection = {};
    m_attachmentTable->setRowCount(0);
    m_statusLabel->clear();
    updateExtractionControls();
}

void AttachmentsPanel::browseForInput()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a PDF"), m_pathEdit->text(),
        tr("PDF files (*.pdf);;All files (*)"));
    if (!path.isEmpty()) {
        setDocumentPath(path);
    }
}

void AttachmentsPanel::inspectDocument()
{
    const QString path = m_pathEdit->text().trimmed();
    m_inspection = {};
    m_attachmentTable->setRowCount(0);
    if (path.isEmpty()) {
        m_statusLabel->setText(tr("Choose a PDF first."));
        updateExtractionControls();
        return;
    }

    const Result<PdfAttachmentInspection> result =
        PdfAttachmentInspector::inspect({path, {}});
    if (!result) {
        showError(result.error());
        updateExtractionControls();
        return;
    }
    showInspection(*result);
    updateExtractionControls();
}

void AttachmentsPanel::showInspection(const PdfAttachmentInspection &inspection)
{
    m_inspection = inspection;
    m_attachmentTable->setRowCount(inspection.count());
    for (int row = 0; row < inspection.count(); ++row) {
        const PdfAttachment &attachment = inspection.attachments.at(row);
        m_attachmentTable->setItem(row, 0, cell(attachment.name));
        m_attachmentTable->setItem(row, 1, cell(attachmentKindName(attachment.kind())));
        m_attachmentTable->setItem(row, 2, cell(attachment.sizeText()));
        m_attachmentTable->setItem(row, 3, cell(dashFor(attachment.mimeType)));
        m_attachmentTable->setItem(row, 4, cell(dashFor(attachment.creationDate)));
        m_attachmentTable->setItem(row, 5, cell(dashFor(attachment.modificationDate)));
        m_attachmentTable->setItem(row, 6, cell(dashFor(attachment.description)));
    }

    QStringList warnings;
    warnings << tr("Attachments are only saved to disk. Averunie never opens or runs them.");
    if (inspection.isPortfolio) {
        warnings << tr("This PDF is a portfolio collection; its items are listed like ordinary attachments.");
    }
    if (!PdfAttachmentInspector::isAvailable()) {
        warnings << PdfAttachmentInspector::unavailableReason();
    }
    m_warningLabel->setText(warnings.join(QLatin1Char('\n')));
    m_statusLabel->setText(inspection.summary());
}

void AttachmentsPanel::updateExtractionControls()
{
    const int row = m_attachmentTable->currentRow();
    m_extractButton->setEnabled(PdfAttachmentInspector::isAvailable()
                                && row >= 0 && row < m_inspection.count());
}

void AttachmentsPanel::extractCurrent()
{
    const int row = m_attachmentTable->currentRow();
    if (row < 0 || row >= m_inspection.count()) {
        return;
    }
    const PdfAttachment &attachment = m_inspection.attachments.at(row);

    if (attachment.isExecutable()) {
        const auto answer = QMessageBox::warning(
            this, tr("Executable attachment"),
            tr("\"%1\" is an executable or script. It is saved as a file and is never run by Averunie. "
               "Only open it if you trust where it came from.\n\nExtract it anyway?")
                .arg(attachment.name),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            return;
        }
    }

    const QString directory = QFileDialog::getExistingDirectory(
        this, tr("Choose a folder for the attachment"),
        QFileInfo(m_pathEdit->text().trimmed()).absolutePath());
    if (directory.isEmpty()) {
        return;
    }

    PdfAttachmentExtractionRequest request;
    request.pdfPath = m_pathEdit->text().trimmed();
    request.attachmentName = attachment.name;
    request.destinationDirectory = directory;

    const Result<QString> result = PdfAttachmentInspector::extract(request);
    if (!result) {
        showError(result.error());
        return;
    }
    m_statusLabel->setText(
        tr("Saved \"%1\" to %2. It was not opened.").arg(attachment.name, *result));
}

void AttachmentsPanel::showError(const Error &error)
{
    QString text = QStringLiteral("Error: %1").arg(error.message);
    if (!error.detail.isEmpty()) {
        text += QLatin1Char('\n') + error.detail;
    }
    m_statusLabel->setText(text);
}

} // namespace averunie
