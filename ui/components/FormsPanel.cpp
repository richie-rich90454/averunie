#include "FormsPanel.h"

#include <QCheckBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include "pdf/security/SignatureInspector.h"

namespace averunie {
namespace {

constexpr int kColumnCount = 6;

QTableWidgetItem *cell(const QString &text)
{
    auto *item = new QTableWidgetItem(text);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    return item;
}

} // namespace

FormsPanel::FormsPanel(QWidget *parent) : QWidget(parent)
{
    buildUi();
    updateEditingControls();
}

void FormsPanel::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *pathRow = new QHBoxLayout();
    m_pathEdit = new QLineEdit(this);
    m_pathEdit->setPlaceholderText(tr("PDF file"));
    m_pathEdit->setAccessibleName(tr("PDF file"));
    auto *browseButton = new QPushButton(tr("Browse..."), this);
    m_inspectButton = new QPushButton(tr("Inspect forms"), this);
    pathRow->addWidget(m_pathEdit, 1);
    pathRow->addWidget(browseButton);
    pathRow->addWidget(m_inspectButton);
    layout->addLayout(pathRow);

    m_warningLabel = new QLabel(this);
    m_warningLabel->setWordWrap(true);
    m_warningLabel->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_warningLabel);

    m_fieldTable = new QTableWidget(0, kColumnCount, this);
    m_fieldTable->setHorizontalHeaderLabels(
        {tr("Name"), tr("Type"), tr("Value"), tr("Read-only"), tr("Required"), tr("Page")});
    m_fieldTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_fieldTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_fieldTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_fieldTable->setAccessibleName(tr("Form fields"));
    m_fieldTable->verticalHeader()->setVisible(false);
    m_fieldTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_fieldTable->horizontalHeader()->setStretchLastSection(false);
    layout->addWidget(m_fieldTable, 1);

    auto *editBox = new QGroupBox(tr("Edit a field value"), this);
    auto *form = new QFormLayout(editBox);
    m_fieldName = new QLineEdit(editBox);
    m_fieldName->setAccessibleName(tr("Field name"));
    m_fieldName->setReadOnly(true);
    form->addRow(tr("Field"), m_fieldName);

    m_fieldValue = new QLineEdit(editBox);
    m_fieldValue->setAccessibleName(tr("Field value"));
    form->addRow(tr("Text value"), m_fieldValue);

    m_checkedBox = new QCheckBox(tr("Checked"), editBox);
    form->addRow(QString(), m_checkedBox);

    auto *outputRow = new QWidget(editBox);
    auto *outputLayout = new QHBoxLayout(outputRow);
    outputLayout->setContentsMargins(0, 0, 0, 0);
    m_outputPath = new QLineEdit(outputRow);
    m_outputPath->setPlaceholderText(tr("New PDF file"));
    m_outputPath->setAccessibleName(tr("Output PDF file"));
    m_browseOutput = new QPushButton(tr("Browse..."), outputRow);
    outputLayout->addWidget(m_outputPath, 1);
    outputLayout->addWidget(m_browseOutput);
    form->addRow(tr("Write to"), outputRow);

    m_applyButton = new QPushButton(tr("Write updated copy"), editBox);
    form->addRow(QString(), m_applyButton);
    layout->addWidget(editBox);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_statusLabel);

    connect(browseButton, &QPushButton::clicked, this, &FormsPanel::browseForInput);
    connect(m_inspectButton, &QPushButton::clicked, this, &FormsPanel::inspectDocument);
    connect(m_fieldTable, &QTableWidget::itemSelectionChanged,
            this, &FormsPanel::updateEditingControls);
    connect(m_browseOutput, &QPushButton::clicked, this, &FormsPanel::browseForOutput);
    connect(m_outputPath, &QLineEdit::textChanged, this, &FormsPanel::updateEditingControls);
    connect(m_applyButton, &QPushButton::clicked, this, &FormsPanel::applyFieldValue);
}

void FormsPanel::setDocumentPath(const QString &path)
{
    m_pathEdit->setText(path);
    m_inspection = {};
    m_fieldTable->setRowCount(0);
    m_warningLabel->clear();
    m_statusLabel->clear();
    updateEditingControls();
}

void FormsPanel::browseForInput()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a PDF"), m_pathEdit->text(),
        tr("PDF files (*.pdf);;All files (*)"));
    if (!path.isEmpty()) {
        setDocumentPath(path);
    }
}

void FormsPanel::browseForOutput()
{
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Choose the output PDF"), m_outputPath->text(),
        tr("PDF files (*.pdf)"));
    if (path.isEmpty()) {
        return;
    }
    m_outputPath->setText(path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)
                              ? path
                              : path + QStringLiteral(".pdf"));
}

void FormsPanel::inspectDocument()
{
    const QString path = m_pathEdit->text().trimmed();
    m_inspection = {};
    m_fieldTable->setRowCount(0);
    m_warningLabel->clear();
    if (path.isEmpty()) {
        m_statusLabel->setText(tr("Choose a PDF first."));
        updateEditingControls();
        return;
    }

    const Result<PdfFormInspection> result = PdfFormInspector::inspect({path, {}});
    if (!result) {
        showError(result.error());
        updateEditingControls();
        return;
    }
    showInspection(*result);
    updateEditingControls();
}

void FormsPanel::showInspection(const PdfFormInspection &inspection)
{
    m_inspection = inspection;
    m_fieldTable->setRowCount(static_cast<int>(inspection.fields.size()));
    for (int row = 0; row < inspection.fields.size(); ++row) {
        const PdfFormField &field = inspection.fields.at(row);
        m_fieldTable->setItem(row, 0, cell(field.fullyQualifiedName));
        m_fieldTable->setItem(row, 1, cell(formFieldTypeName(field.type)));
        m_fieldTable->setItem(row, 2, cell(field.value));
        m_fieldTable->setItem(row, 3, cell(field.readOnly ? tr("Yes") : tr("No")));
        m_fieldTable->setItem(row, 4, cell(field.required ? tr("Yes") : tr("No")));
        m_fieldTable->setItem(row, 5, cell(field.pageIndex >= 0
                                              ? QString::number(field.pageIndex + 1)
                                              : QStringLiteral("-")));
    }

    QStringList warnings;
    if (inspection.xfaPresent) {
        warnings << tr("An XFA form was detected. XFA forms are not supported; only a basic AcroForm layer, if any, is listed.");
    } else if (inspection.acroFormChecked && !inspection.acroFormPresent) {
        warnings << tr("No AcroForm was found, so there are no interactive fields.");
    }
    warnings << tr("Only simple text and checkbox fields can be written. Every other field type is read-only.");
    if (!PdfFormInspector::canWriteFieldValues()) {
        warnings << PdfFormInspector::unavailableReason();
    }
    m_warningLabel->setText(warnings.join(QLatin1Char('\n')));
    m_statusLabel->setText(inspection.summary());
}

void FormsPanel::updateEditingControls()
{
    const bool writable = PdfFormInspector::canWriteFieldValues();
    const int row = m_fieldTable->currentRow();
    const PdfFormField *field = (row >= 0 && row < m_inspection.fields.size())
        ? &m_inspection.fields.at(row)
        : nullptr;
    const bool simple = field != nullptr && field->isWritable();
    const FormFieldType type = field != nullptr ? field->type : FormFieldType::Unknown;

    m_fieldName->setText(field != nullptr ? field->fullyQualifiedName : QString());
    m_fieldValue->setText(field != nullptr ? field->value : QString());
    m_checkedBox->setChecked(field != nullptr && field->checked);
    m_fieldValue->setEnabled(writable && simple && type == FormFieldType::Text);
    m_checkedBox->setEnabled(writable && simple && type == FormFieldType::CheckBox);
    m_outputPath->setEnabled(writable && simple);
    m_browseOutput->setEnabled(writable && simple);
    m_applyButton->setEnabled(writable && simple &&
                             !m_outputPath->text().trimmed().isEmpty());
}

void FormsPanel::applyFieldValue()
{
    const int row = m_fieldTable->currentRow();
    if (row < 0 || row >= m_inspection.fields.size()) {
        return;
    }
    const PdfFormField &field = m_inspection.fields.at(row);

    PdfFormValueRequest request;
    request.inputPath = m_pathEdit->text().trimmed();
    request.outputPath = m_outputPath->text().trimmed();
    request.fieldName = field.fullyQualifiedName;
    request.value = m_fieldValue->text();
    request.checked = m_checkedBox->isChecked();

    if (SignatureInspector::isAvailable()) {
        const Result<PdfSignatureInspection> signatures =
            SignatureInspector::inspect({request.inputPath, {}});
        if (signatures && signatures->isSigned()) {
            const auto answer = QMessageBox::warning(
                this, tr("Signed document"),
                signatures->modificationWarning() + QStringLiteral("\n\n") + tr("Write the updated copy anyway?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (answer != QMessageBox::Yes) {
                return;
            }
        }
    }

    const Status status = PdfFormInspector::setFieldValue(request);
    if (!status) {
        showError(status.error());
        return;
    }
    m_statusLabel->setText(
        tr("Wrote the updated copy to %1. Any existing signature is now invalid.").arg(request.outputPath));
}

void FormsPanel::showError(const Error &error)
{
    QString text = QStringLiteral("Error: %1").arg(error.message);
    if (!error.detail.isEmpty()) {
        text += QLatin1Char('\n') + error.detail;
    }
    m_statusLabel->setText(text);
}

} // namespace averunie
