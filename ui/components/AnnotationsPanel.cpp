#include "AnnotationsPanel.h"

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

constexpr int kColumnCount = 6;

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

AnnotationsPanel::AnnotationsPanel(QWidget *parent) : QWidget(parent)
{
    buildUi();
}

void AnnotationsPanel::buildUi()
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
    auto *inspectButton = new QPushButton(tr("Inspect annotations"), this);
    inspectButton->setAccessibleName(tr("Inspect annotations"));
    pathRow->addWidget(m_pathEdit, 1);
    pathRow->addWidget(browseButton);
    pathRow->addWidget(inspectButton);
    layout->addLayout(pathRow);

    // Authoring is not implemented, so say it before listing anything.
    m_authoringWarning = new QLabel(
        tr("Authoring annotations is not available yet. This panel only lists the annotations that already exist in the document."),
        this);
    m_authoringWarning->setWordWrap(true);
    m_authoringWarning->setObjectName(QStringLiteral("subtle"));
    m_authoringWarning->setAccessibleName(tr("Annotation authoring is not available"));
    layout->addWidget(m_authoringWarning);

    m_preservationLabel = new QLabel(this);
    m_preservationLabel->setWordWrap(true);
    m_preservationLabel->setObjectName(QStringLiteral("subtle"));
    m_preservationLabel->setAccessibleName(tr("Annotation preservation warning"));
    layout->addWidget(m_preservationLabel);

    m_annotationTable = new QTableWidget(0, kColumnCount, this);
    m_annotationTable->setHorizontalHeaderLabels(
        {tr("Type"), tr("Page"), tr("Author"), tr("Contents"), tr("Modified"), tr("Flags")});
    m_annotationTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_annotationTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_annotationTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_annotationTable->setAccessibleName(tr("Annotations in the document"));
    m_annotationTable->verticalHeader()->setVisible(false);
    m_annotationTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    layout->addWidget(m_annotationTable, 1);

    m_goToPageButton = new QPushButton(tr("Go to page"), this);
    m_goToPageButton->setAccessibleName(tr("Go to the annotation's page"));
    m_goToPageButton->setEnabled(false);
    layout->addWidget(m_goToPageButton, 0, Qt::AlignRight);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_statusLabel);

    connect(browseButton, &QPushButton::clicked, this, &AnnotationsPanel::browseForInput);
    connect(inspectButton, &QPushButton::clicked, this, &AnnotationsPanel::inspectDocument);
    connect(m_annotationTable, &QTableWidget::itemSelectionChanged,
            this, &AnnotationsPanel::updateNavigation);
    connect(m_annotationTable, &QTableWidget::cellDoubleClicked,
            this, [this](int, int) { activateCurrentRow(); });
    connect(m_goToPageButton, &QPushButton::clicked, this, &AnnotationsPanel::activateCurrentRow);
}

void AnnotationsPanel::setDocumentPath(const QString &path)
{
    m_pathEdit->setText(path);
    m_inspection = {};
    m_annotationTable->setRowCount(0);
    m_preservationLabel->clear();
    m_statusLabel->clear();
    updateNavigation();
}

void AnnotationsPanel::browseForInput()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a PDF"), m_pathEdit->text(),
        tr("PDF files (*.pdf);;All files (*)"));
    if (!path.isEmpty()) {
        setDocumentPath(path);
    }
}

void AnnotationsPanel::inspectDocument()
{
    const QString path = m_pathEdit->text().trimmed();
    m_inspection = {};
    m_annotationTable->setRowCount(0);
    m_preservationLabel->clear();
    if (path.isEmpty()) {
        m_statusLabel->setText(tr("Choose a PDF first."));
        updateNavigation();
        return;
    }

    const Result<PdfAnnotationInspection> result =
        PdfAnnotationInspector::inspect({path, {}});
    if (!result) {
        showError(result.error());
        updateNavigation();
        return;
    }
    showInspection(*result);
    updateNavigation();
}

void AnnotationsPanel::showInspection(const PdfAnnotationInspection &inspection)
{
    m_inspection = inspection;
    m_annotationTable->setRowCount(inspection.count());
    for (int row = 0; row < inspection.count(); ++row) {
        const PdfAnnotationInfo &annotation = inspection.annotations.at(row);
        m_annotationTable->setItem(row, 0, cell(dashFor(annotation.subtype)));
        m_annotationTable->setItem(row, 1, cell(annotation.pageIndex >= 0
                                                  ? QString::number(annotation.pageIndex + 1)
                                                  : QStringLiteral("-")));
        m_annotationTable->setItem(row, 2, cell(dashFor(annotation.author)));
        m_annotationTable->setItem(row, 3, cell(dashFor(annotation.contents)));
        m_annotationTable->setItem(row, 4, cell(dashFor(annotation.modifiedRaw)));
        m_annotationTable->setItem(row, 5, cell(annotationFlagsDescription(annotation.flags)));
    }
    m_preservationLabel->setText(inspection.preservationWarning());
    m_statusLabel->setText(inspection.summary());
}

void AnnotationsPanel::updateNavigation()
{
    const int row = m_annotationTable->currentRow();
    const bool hasPage = row >= 0 && row < m_inspection.count()
        && m_inspection.annotations.at(row).pageIndex >= 0;
    m_goToPageButton->setEnabled(hasPage);
}

void AnnotationsPanel::activateCurrentRow()
{
    const int row = m_annotationTable->currentRow();
    if (row < 0 || row >= m_inspection.count()) {
        return;
    }
    const int pageIndex = m_inspection.annotations.at(row).pageIndex;
    if (pageIndex >= 0) {
        emit pageActivated(pageIndex);
    }
}

void AnnotationsPanel::showError(const Error &error)
{
    QString text = QStringLiteral("Error: %1").arg(error.message);
    if (!error.detail.isEmpty()) {
        text += QLatin1Char('\n') + error.detail;
    }
    m_statusLabel->setText(text);
}

} // namespace averunie
