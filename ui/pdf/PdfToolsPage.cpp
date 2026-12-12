#include "PdfToolsPage.h"

#include "PdfComparisonDialog.h"
#include "PagePreviewDialog.h"

#include "pdf/attachments/PageLabels.h"
#include "pdf/redaction/PdfRedactor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMap>
#include <QMessageBox>
#include <QMetaObject>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStyle>
#include <QTabWidget>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>
#include <utility>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#endif

namespace averunie {
namespace {

QString suggestedOutput(const QString &input, const QString &suffix)
{
    const QFileInfo info(input);
    if (!info.isFile()) {
        return {};
    }
    return info.absoluteDir().filePath(info.completeBaseName() + suffix);
}

/// The palette role used for attention-worthy text.
///
/// Accent is the theme's emphasis color; when a style leaves it unset the
/// selection color is the next best role. Both come from the active theme, so
/// the report never hard-codes a color.
QPalette::ColorRole attentionRole(const QPalette &palette)
{
    const QColor accent = palette.color(QPalette::Accent);
    if (accent.isValid() && accent != palette.color(QPalette::Window)
        && accent != palette.color(QPalette::WindowText)) {
        return QPalette::Accent;
    }
    return QPalette::Highlight;
}

QString chosenPdfOutput(QWidget *parent, const QString &title, const QString &suggested)
{
    QString path = QFileDialog::getSaveFileName(parent, title, suggested,
                                               QStringLiteral("PDF files (*.pdf)"));
    if (!path.isEmpty() && !path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".pdf");
    }
    return path;
}

/// A line edit plus a Browse button, wired into a form row.
QWidget *pathRow(QWidget *parent, QLineEdit *&edit, QPushButton *&button,
                 const QString &placeholder, const QString &accessibleName)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    edit = new QLineEdit(row);
    edit->setPlaceholderText(placeholder);
    edit->setAccessibleName(accessibleName);
    button = new QPushButton(QStringLiteral("Browse..."), row);
    button->setAccessibleName(QStringLiteral("Browse for %1").arg(accessibleName.toLower()));
    layout->addWidget(edit, 1);
    layout->addWidget(button);
    return row;
}

Result<QStringList> filesAfter(Status status, const QString &path)
{
    if (!status) {
        return std::unexpected(status.error());
    }
    return QStringList{path};
}

QWidget *cropMarginRow(QDoubleSpinBox *&left, QDoubleSpinBox *&top,
                       QDoubleSpinBox *&right, QDoubleSpinBox *&bottom)
{
    auto *row = new QWidget;
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    const QStringList names{QStringLiteral("Left"), QStringLiteral("Top"),
                            QStringLiteral("Right"), QStringLiteral("Bottom")};
    QList<QDoubleSpinBox *> spins;
    for (const QString &name : names) {
        auto *spin = new QDoubleSpinBox(row);
        spin->setRange(0.0, 2000.0);
        spin->setDecimals(1);
        spin->setSuffix(QStringLiteral(" pt"));
        spin->setToolTip(name + QStringLiteral(" margin"));
        layout->addWidget(new QLabel(name, row));
        layout->addWidget(spin);
        spins.append(spin);
    }
    left = spins.at(0);
    top = spins.at(1);
    right = spins.at(2);
    bottom = spins.at(3);
    return row;
}

PreviewSource previewSource(const QString &path)
{
    return {path, QFileInfo(path).fileName()};
}

QString previewPageText(int zeroBasedPage)
{
    return QStringLiteral("p. %1").arg(zeroBasedPage + 1);
}

void appendPreviewPage(PagePreviewModel &model, int source, int page, const QString &suffix = {})
{
    PreviewPage entry;
    entry.source = source;
    entry.page = page;
    entry.label = suffix.isEmpty()
                      ? previewPageText(page)
                      : QStringLiteral("%1 (%2)").arg(previewPageText(page), suffix);
    model.pages.append(entry);
}

void appendBlankPages(PagePreviewModel &model, int count)
{
    for (int index = 0; index < count; ++index) {
        PreviewPage entry;
        entry.source = -1;
        entry.label = count > 1 ? QStringLiteral("Blank page %1").arg(index + 1)
                                : QStringLiteral("Blank page");
        model.pages.append(entry);
    }
}

constexpr int kPageLabelPreviewCount = 10;

void populateLabelStyles(QComboBox *combo)
{
    for (const PageLabelStyle style : {PageLabelStyle::Decimal, PageLabelStyle::RomanUppercase,
                                       PageLabelStyle::RomanLowercase, PageLabelStyle::LettersUppercase,
                                       PageLabelStyle::LettersLowercase, PageLabelStyle::None}) {
        combo->addItem(pageLabelStyleName(style), static_cast<int>(style));
    }
}

QString rangeText(const PageLabelRange &range)
{
    return QStringLiteral("Page %1: %2%3 starting at %4")
        .arg(range.startPageIndex + 1)
        .arg(range.prefix, pageLabelStyleName(range.style))
        .arg(range.startNumber);
}

constexpr std::array<PdfInfoField, 8> metadataFields{
    PdfInfoField::Title,      PdfInfoField::Author,
    PdfInfoField::Subject,    PdfInfoField::Keywords,
    PdfInfoField::Creator,    PdfInfoField::Producer,
    PdfInfoField::CreationDate, PdfInfoField::ModificationDate};

void setMetadataField(PdfInfoMetadata &metadata, PdfInfoField field, const QString &value)
{
    switch (field) {
    case PdfInfoField::Title:
        metadata.title = value;
        break;
    case PdfInfoField::Author:
        metadata.author = value;
        break;
    case PdfInfoField::Subject:
        metadata.subject = value;
        break;
    case PdfInfoField::Keywords:
        metadata.keywords = value;
        break;
    case PdfInfoField::Creator:
        metadata.creator = value;
        break;
    case PdfInfoField::Producer:
        metadata.producer = value;
        break;
    case PdfInfoField::CreationDate:
        metadata.creationDate = value;
        break;
    case PdfInfoField::ModificationDate:
        metadata.modificationDate = value;
        break;
    }
}

/// Reads /Lang from the document catalog. The password is used only to open it.
QString documentLanguage(const QString &path, const QString &password)
{
#ifdef AVERUNIE_HAVE_QPDF
    try {
        QPDF pdf;
        const std::string filename = path.toStdString();
        const std::string secret = password.toStdString();
        pdf.processFile(filename.c_str(), secret.c_str());
        const QPDFObjectHandle language = pdf.getRoot().getKey("/Lang");
        if (language.isString()) {
            return QString::fromStdString(language.getUTF8Value()).trimmed();
        }
    } catch (const std::exception &) {
        return {};
    }
#else
    Q_UNUSED(path);
    Q_UNUSED(password);
#endif
    return {};
}

struct OutputValidation
{
    bool ok = false;
    QString text;
};

/// Reopens a written file so a report never claims success for a broken output.
OutputValidation validateMetadataOutput(const QString &outputPath, const QString &password,
                                        int expectedPages)
{
    OutputValidation validation;
    if (!QFileInfo(outputPath).isFile()) {
        validation.text = QStringLiteral("Validation failed: the output file was not created.");
        return validation;
    }
    const Result<PdfMetadataInspection> check =
        PdfMetadataInspector::inspect(PdfInspectionRequest{outputPath, password, false});
    if (!check) {
        validation.text =
            QStringLiteral("Validation failed: %1").arg(check.error().toString());
        return validation;
    }
    if (!check->opened) {
        validation.text = QStringLiteral("Validation failed: the output could not be opened.");
        return validation;
    }
    QStringList lines;
    if (check->pageCount >= 0) {
        lines << QStringLiteral("Validation: the output opens with %1 pages.").arg(check->pageCount);
    } else {
        lines << QStringLiteral("Validation: the output opens.");
    }
    if (expectedPages >= 0 && check->pageCount >= 0 && check->pageCount != expectedPages) {
        validation.text = QStringLiteral(
                              "Validation failed: the input has %1 pages but the output has %2.")
                              .arg(expectedPages)
                              .arg(check->pageCount);
        return validation;
    }
    if (check->isEncrypted()) {
        lines << QStringLiteral("Note: the output is encrypted; the supplied password opens it.");
    }
    validation.ok = true;
    validation.text = lines.join(QLatin1Char('\n'));
    return validation;
}

} // namespace

PdfToolsPage::PdfToolsPage(QWidget *parent) : QWidget(parent)
{
    buildUi();
    updateOperationControls();
    updateCompressionControls();
    updateMetadataControls();
    updateSecurityControls();
    updateComparisonControls();
    showText(QStringLiteral("Choose a PDF tool, set its options, and run it. Every operation writes a new file; the input is never overwritten."));
}

PdfToolsPage::~PdfToolsPage()
{
    m_operations.requestCancel();
    m_compressor.requestCancel();
    joinWorker();
}

void PdfToolsPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(buildOperationsTab(), QStringLiteral("Page operations"));
    m_tabs->addTab(buildCompressionTab(), QStringLiteral("Compression"));
    m_tabs->addTab(buildMetadataTab(), QStringLiteral("Metadata"));
    m_tabs->addTab(buildSecurityTab(), QStringLiteral("Security"));
    layout->addWidget(m_tabs, 1);

    auto *footer = new QWidget(this);
    auto *footerLayout = new QVBoxLayout(footer);
    footerLayout->setContentsMargins(14, 8, 14, 14);
    footerLayout->setSpacing(6);

    auto *progressRow = new QHBoxLayout();
    m_progress = new QProgressBar(footer);
    m_progress->setRange(0, 1);
    m_progress->setValue(1);
    m_progress->setTextVisible(false);
    m_cancelButton = new QPushButton(QStringLiteral("Cancel"), footer);
    m_cancelButton->setEnabled(false);
    progressRow->addWidget(m_progress, 1);
    progressRow->addWidget(m_cancelButton);
    footerLayout->addLayout(progressRow);

    m_report = new QTextBrowser(footer);
    m_report->setOpenExternalLinks(false);
    m_report->setMinimumHeight(130);
    footerLayout->addWidget(m_report);
    layout->addWidget(footer);

    connect(m_cancelButton, &QPushButton::clicked, this, &PdfToolsPage::cancelCurrentWork);
}

QWidget *PdfToolsPage::buildOperationsTab()
{
    auto *tab = new QWidget;
    auto *layout = new QVBoxLayout(tab);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *inputsBox = new QGroupBox(QStringLiteral("Input PDFs"), tab);
    auto *inputsLayout = new QVBoxLayout(inputsBox);
    m_inputList = new QListWidget(inputsBox);
    m_inputList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_inputList->setMinimumHeight(80);
    inputsLayout->addWidget(m_inputList);
    auto *inputButtons = new QHBoxLayout();
    auto *addButton = new QPushButton(QStringLiteral("Add files..."), inputsBox);
    auto *removeButton = new QPushButton(QStringLiteral("Remove"), inputsBox);
    inputButtons->addWidget(addButton);
    inputButtons->addWidget(removeButton);
    inputButtons->addStretch(1);
    inputsLayout->addLayout(inputButtons);
    layout->addWidget(inputsBox);

    auto *operationRow = new QHBoxLayout();
    operationRow->addWidget(new QLabel(QStringLiteral("Operation"), tab));
    m_operationCombo = new QComboBox(tab);
    for (const PageOperation operation : {PageOperation::Merge, PageOperation::Split,
                                          PageOperation::Extract, PageOperation::Reorder,
                                          PageOperation::Rotate, PageOperation::Delete,
                                          PageOperation::Duplicate, PageOperation::InsertBlank,
                                          PageOperation::Reverse, PageOperation::Crop,
                                          PageOperation::PageLabels}) {
        m_operationCombo->addItem(pageOperationName(operation), static_cast<int>(operation));
    }
    operationRow->addWidget(m_operationCombo, 1);
    layout->addLayout(operationRow);

    m_operationDescription = new QLabel(tab);
    m_operationDescription->setWordWrap(true);
    m_operationDescription->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_operationDescription);

    auto *outputRow = new QHBoxLayout();
    outputRow->addWidget(new QLabel(QStringLiteral("Output"), tab));
    m_outputPath = new QLineEdit(tab);
    m_outputPath->setPlaceholderText(QStringLiteral("Output PDF, or folder when splitting"));
    m_browseOutput = new QPushButton(QStringLiteral("Browse..."), tab);
    outputRow->addWidget(m_outputPath, 1);
    outputRow->addWidget(m_browseOutput);
    layout->addLayout(outputRow);

    auto *parameters = new QGroupBox(QStringLiteral("Parameters"), tab);
    auto *form = new QFormLayout(parameters);
    m_pageRange = new QLineEdit(parameters);
    m_pageRange->setPlaceholderText(QStringLiteral("1-3,7,10-"));
    form->addRow(QStringLiteral("Page range"), m_pageRange);

    m_reorderOrder = new QLineEdit(parameters);
    m_reorderOrder->setPlaceholderText(QStringLiteral("3,1,2"));
    form->addRow(QStringLiteral("New page order"), m_reorderOrder);

    m_rotateDegrees = new QComboBox(parameters);
    m_rotateDegrees->addItem(QStringLiteral("90 clockwise"), 90);
    m_rotateDegrees->addItem(QStringLiteral("180"), 180);
    m_rotateDegrees->addItem(QStringLiteral("270 clockwise"), 270);
    form->addRow(QStringLiteral("Rotation"), m_rotateDegrees);

    m_duplicateCopies = new QSpinBox(parameters);
    m_duplicateCopies->setRange(1, 100);
    form->addRow(QStringLiteral("Extra copies"), m_duplicateCopies);

    m_splitPagesPerFile = new QSpinBox(parameters);
    m_splitPagesPerFile->setRange(1, 10000);
    form->addRow(QStringLiteral("Pages per file"), m_splitPagesPerFile);

    auto *insertRow = new QWidget(parameters);
    auto *insertLayout = new QHBoxLayout(insertRow);
    insertLayout->setContentsMargins(0, 0, 0, 0);
    m_insertPositions = new QLineEdit(insertRow);
    m_insertPositions->setPlaceholderText(QStringLiteral("Insert before pages: 1,3,5"));
    m_insertCount = new QSpinBox(insertRow);
    m_insertCount->setRange(1, 100);
    m_insertCount->setPrefix(QStringLiteral("x"));
    insertLayout->addWidget(m_insertPositions, 1);
    insertLayout->addWidget(m_insertCount);
    form->addRow(QStringLiteral("Blank pages"), insertRow);

    form->addRow(QStringLiteral("Crop margins"),
                 cropMarginRow(m_cropLeft, m_cropTop, m_cropRight, m_cropBottom));

    layout->addWidget(parameters);

    m_pageLabelBox = new QGroupBox(QStringLiteral("Page labels"), tab);
    auto *labelForm = new QFormLayout(m_pageLabelBox);
    m_pageLabelStyle = new QComboBox(m_pageLabelBox);
    m_pageLabelStyle->setAccessibleName(QStringLiteral("Page label numbering style"));
    populateLabelStyles(m_pageLabelStyle);
    labelForm->addRow(QStringLiteral("Numbering style"), m_pageLabelStyle);

    m_pageLabelPrefix = new QLineEdit(m_pageLabelBox);
    m_pageLabelPrefix->setAccessibleName(QStringLiteral("Page label prefix"));
    m_pageLabelPrefix->setPlaceholderText(QStringLiteral("For example \"Intro-\" or a section letter"));
    labelForm->addRow(QStringLiteral("Prefix"), m_pageLabelPrefix);

    m_pageLabelStartNumber = new QSpinBox(m_pageLabelBox);
    m_pageLabelStartNumber->setRange(1, 999999);
    m_pageLabelStartNumber->setAccessibleName(QStringLiteral("Page label start number"));
    labelForm->addRow(QStringLiteral("Start number"), m_pageLabelStartNumber);

    auto *rangeRow = new QWidget(m_pageLabelBox);
    auto *rangeLayout = new QHBoxLayout(rangeRow);
    rangeLayout->setContentsMargins(0, 0, 0, 0);
    m_pageLabelRangeStart = new QSpinBox(rangeRow);
    m_pageLabelRangeStart->setRange(1, 999999);
    m_pageLabelRangeStart->setPrefix(QStringLiteral("Page "));
    m_pageLabelRangeStart->setAccessibleName(QStringLiteral("Label range start page"));
    m_pageLabelRangeStyle = new QComboBox(rangeRow);
    m_pageLabelRangeStyle->setAccessibleName(QStringLiteral("Label range numbering style"));
    populateLabelStyles(m_pageLabelRangeStyle);
    rangeLayout->addWidget(m_pageLabelRangeStart);
    rangeLayout->addWidget(m_pageLabelRangeStyle, 1);
    labelForm->addRow(QStringLiteral("Range from"), rangeRow);

    m_pageLabelRangePrefix = new QLineEdit(m_pageLabelBox);
    m_pageLabelRangePrefix->setAccessibleName(QStringLiteral("Label range prefix"));
    labelForm->addRow(QStringLiteral("Range prefix"), m_pageLabelRangePrefix);

    m_pageLabelRangeStartNumber = new QSpinBox(m_pageLabelBox);
    m_pageLabelRangeStartNumber->setRange(1, 999999);
    m_pageLabelRangeStartNumber->setAccessibleName(QStringLiteral("Label range start number"));
    labelForm->addRow(QStringLiteral("Range start number"), m_pageLabelRangeStartNumber);

    auto *rangeButtons = new QWidget(m_pageLabelBox);
    auto *rangeButtonLayout = new QHBoxLayout(rangeButtons);
    rangeButtonLayout->setContentsMargins(0, 0, 0, 0);
    m_pageLabelAddRange = new QPushButton(QStringLiteral("Add range"), rangeButtons);
    m_pageLabelAddRange->setAccessibleName(QStringLiteral("Add page label range"));
    m_pageLabelRemoveRange = new QPushButton(QStringLiteral("Remove selected range"), rangeButtons);
    m_pageLabelRemoveRange->setAccessibleName(QStringLiteral("Remove selected page label range"));
    rangeButtonLayout->addWidget(m_pageLabelAddRange);
    rangeButtonLayout->addWidget(m_pageLabelRemoveRange);
    rangeButtonLayout->addStretch(1);
    labelForm->addRow(rangeButtons);

    m_pageLabelRanges = new QListWidget(m_pageLabelBox);
    m_pageLabelRanges->setAccessibleName(QStringLiteral("Page label ranges"));
    m_pageLabelRanges->setSelectionMode(QAbstractItemView::SingleSelection);
    m_pageLabelRanges->setMinimumHeight(70);
    labelForm->addRow(QStringLiteral("Ranges"), m_pageLabelRanges);

    m_pageLabelPreview = new QLabel(m_pageLabelBox);
    m_pageLabelPreview->setWordWrap(true);
    m_pageLabelPreview->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_pageLabelPreview->setObjectName(QStringLiteral("subtle"));
    m_pageLabelPreview->setAccessibleName(QStringLiteral("Page label preview"));
    labelForm->addRow(QStringLiteral("Preview"), m_pageLabelPreview);

    m_pageLabelReport = new QLabel(m_pageLabelBox);
    m_pageLabelReport->setWordWrap(true);
    m_pageLabelReport->setTextInteractionFlags(Qt::TextSelectableByMouse
                                               | Qt::TextSelectableByKeyboard);
    m_pageLabelReport->setObjectName(QStringLiteral("subtle"));
    m_pageLabelReport->setAccessibleName(QStringLiteral("Page label read-back report"));
    labelForm->addRow(QStringLiteral("Read back"), m_pageLabelReport);

    m_pageLabelBox->setVisible(false);
    layout->addWidget(m_pageLabelBox);

    m_operationAvailability = new QLabel(tab);
    m_operationAvailability->setWordWrap(true);
    m_operationAvailability->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_operationAvailability);

    m_runOperation = new QPushButton(QStringLiteral("Run operation"), tab);
    m_compareOperation = new QPushButton(QStringLiteral("Compare before and after"), tab);
    m_compareOperation->setAccessibleName(
        QStringLiteral("Compare the input and output of the last operation"));
    auto *operationActions = new QHBoxLayout();
    operationActions->addWidget(m_compareOperation);
    operationActions->addStretch(1);
    operationActions->addWidget(m_runOperation);
    layout->addLayout(operationActions);

    m_preservationBox = new QGroupBox(QStringLiteral("Preservation report"), tab);
    auto *preservationLayout = new QVBoxLayout(m_preservationBox);
    auto *preservationSummaryRow = new QHBoxLayout();
    m_preservationIcon = new QLabel(m_preservationBox);
    m_preservationIcon->setAccessibleName(QStringLiteral("Preservation warning"));
    m_preservationSummary = new QLabel(m_preservationBox);
    m_preservationSummary->setWordWrap(true);
    m_preservationSummary->setTextInteractionFlags(Qt::TextSelectableByMouse
                                                   | Qt::TextSelectableByKeyboard);
    m_preservationSummary->setAccessibleName(QStringLiteral("Preservation summary"));
    m_preservationToggle = new QToolButton(m_preservationBox);
    m_preservationToggle->setText(QStringLiteral("Details"));
    m_preservationToggle->setCheckable(true);
    m_preservationToggle->setChecked(false);
    m_preservationToggle->setArrowType(Qt::RightArrow);
    m_preservationToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_preservationToggle->setAccessibleName(QStringLiteral("Show preservation details"));
    preservationSummaryRow->addWidget(m_preservationIcon, 0, Qt::AlignTop);
    preservationSummaryRow->addWidget(m_preservationSummary, 1);
    preservationSummaryRow->addWidget(m_preservationToggle, 0, Qt::AlignTop);
    preservationLayout->addLayout(preservationSummaryRow);
    m_preservationDetails = new QTextBrowser(m_preservationBox);
    m_preservationDetails->setAccessibleName(QStringLiteral("Preservation details"));
    m_preservationDetails->setMinimumHeight(80);
    m_preservationDetails->setVisible(false);
    preservationLayout->addWidget(m_preservationDetails);
    m_preservationBox->setVisible(false);
    layout->addWidget(m_preservationBox);
    layout->addStretch(1);

    connect(addButton, &QPushButton::clicked, this, &PdfToolsPage::addInputFiles);
    connect(removeButton, &QPushButton::clicked, this, &PdfToolsPage::removeSelectedInput);
    connect(m_browseOutput, &QPushButton::clicked, this, &PdfToolsPage::browseOperationOutput);
    connect(m_operationCombo, &QComboBox::currentIndexChanged, this, &PdfToolsPage::updateOperationControls);
    connect(m_runOperation, &QPushButton::clicked, this, &PdfToolsPage::runPageOperation);
    connect(m_compareOperation, &QPushButton::clicked, this, [this] {
        openComparison(m_compareOperationInput, m_compareOperationOutput, QString());
    });
    connect(m_pageLabelPrefix, &QLineEdit::textChanged, this, &PdfToolsPage::refreshPageLabelPreview);
    connect(m_pageLabelStyle, &QComboBox::currentIndexChanged, this, &PdfToolsPage::refreshPageLabelPreview);
    connect(m_pageLabelStartNumber, &QSpinBox::valueChanged, this, &PdfToolsPage::refreshPageLabelPreview);
    connect(m_pageLabelAddRange, &QPushButton::clicked, this, &PdfToolsPage::addPageLabelRange);
    connect(m_pageLabelRemoveRange, &QPushButton::clicked, this, &PdfToolsPage::removePageLabelRange);
    connect(m_pageLabelRanges, &QListWidget::currentRowChanged, this,
            [this](int) { updatePageLabelControls(); });
    connect(m_preservationToggle, &QToolButton::toggled, this, [this](bool checked) {
        m_preservationDetails->setVisible(checked);
        m_preservationToggle->setArrowType(checked ? Qt::DownArrow : Qt::RightArrow);
        m_preservationToggle->setAccessibleName(
            checked ? QStringLiteral("Hide preservation details")
                    : QStringLiteral("Show preservation details"));
    });
    return tab;
}

QWidget *PdfToolsPage::buildCompressionTab()
{
    auto *tab = new QWidget;
    auto *layout = new QVBoxLayout(tab);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *paths = new QGroupBox(QStringLiteral("File"), tab);
    auto *pathsForm = new QFormLayout(paths);
    auto *inputRow = new QWidget(paths);
    auto *inputLayout = new QHBoxLayout(inputRow);
    inputLayout->setContentsMargins(0, 0, 0, 0);
    m_compressInput = new QLineEdit(inputRow);
    m_compressInput->setAccessibleName(QStringLiteral("Input PDF for compression"));
    auto *inputBrowse = new QPushButton(QStringLiteral("Browse..."), inputRow);
    inputLayout->addWidget(m_compressInput, 1);
    inputLayout->addWidget(inputBrowse);
    pathsForm->addRow(QStringLiteral("Input"), inputRow);

    auto *outputRow = new QWidget(paths);
    auto *outputLayout = new QHBoxLayout(outputRow);
    outputLayout->setContentsMargins(0, 0, 0, 0);
    m_compressOutput = new QLineEdit(outputRow);
    m_compressOutput->setAccessibleName(QStringLiteral("Compressed output PDF"));
    auto *outputBrowse = new QPushButton(QStringLiteral("Browse..."), outputRow);
    outputLayout->addWidget(m_compressOutput, 1);
    outputLayout->addWidget(outputBrowse);
    pathsForm->addRow(QStringLiteral("Output"), outputRow);

    m_sizeLabel = new QLabel(QStringLiteral("Input size: unknown"), paths);
    m_sizeLabel->setObjectName(QStringLiteral("subtle"));
    pathsForm->addRow(QString(), m_sizeLabel);
    layout->addWidget(paths);

    auto *presetRow = new QHBoxLayout();
    presetRow->addWidget(new QLabel(QStringLiteral("Preset"), tab));
    m_presetCombo = new QComboBox(tab);
    for (const CompressionPreset preset : {CompressionPreset::Lossless, CompressionPreset::Balanced,
                                            CompressionPreset::SmallFile, CompressionPreset::Maximum,
                                            CompressionPreset::Custom}) {
        m_presetCombo->addItem(compressionPresetName(preset), static_cast<int>(preset));
    }
    presetRow->addWidget(m_presetCombo, 1);
    layout->addLayout(presetRow);

    m_engineLabel = new QLabel(tab);
    m_lossyLabel = new QLabel(tab);
    m_compressionSummary = new QLabel(tab);
    m_compressionSummary->setWordWrap(true);
    m_compressionSummary->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_engineLabel);
    layout->addWidget(m_lossyLabel);
    layout->addWidget(m_compressionSummary);

    auto *webBox = new QGroupBox(QStringLiteral("Web optimization"), tab);
    auto *webLayout = new QVBoxLayout(webBox);
    m_linearize = new QCheckBox(QStringLiteral("Linearize for web (progressive access)"), webBox);
    m_linearize->setAccessibleName(QStringLiteral("Linearize PDF for web delivery"));
    m_linearize->setToolTip(QStringLiteral("Rearrange the PDF so a viewer can show the first page before the whole file arrives."));
    webLayout->addWidget(m_linearize);
    auto *webExplanation = new QLabel(
        QStringLiteral("Linearization is not a size reduction. It reorders the file for progressive access over HTTP, and the linearized output may be larger than the input."),
        webBox);
    webExplanation->setWordWrap(true);
    webExplanation->setObjectName(QStringLiteral("subtle"));
    webLayout->addWidget(webExplanation);
    m_webOptimizationStatus = new QLabel(webBox);
    m_webOptimizationStatus->setWordWrap(true);
    m_webOptimizationStatus->setObjectName(QStringLiteral("subtle"));
    m_webOptimizationStatus->setAccessibleName(QStringLiteral("Web optimization status"));
    webLayout->addWidget(m_webOptimizationStatus);
    layout->addWidget(webBox);

    auto *metadataBox = new QGroupBox(QStringLiteral("Metadata"), tab);
    auto *metadataForm = new QFormLayout(metadataBox);
    m_metadataCombo = new QComboBox(metadataBox);
    m_metadataCombo->setAccessibleName(QStringLiteral("Metadata handling"));
    for (const MetadataHandling handling : {MetadataHandling::Preserve, MetadataHandling::StripAll,
                                             MetadataHandling::RemoveXmp}) {
        m_metadataCombo->addItem(metadataHandlingName(handling), static_cast<int>(handling));
    }
    metadataForm->addRow(QStringLiteral("Handling"), m_metadataCombo);
    auto *metadataWarning = new QLabel(
        QStringLiteral("Removing metadata reduces embedded identifiers such as author, title and XMP, but it does not guarantee that every embedded identifier is gone. Document content, fonts, images and embedded files may still contain identifying data."),
        metadataBox);
    metadataWarning->setWordWrap(true);
    metadataWarning->setObjectName(QStringLiteral("subtle"));
    metadataForm->addRow(QString(), metadataWarning);
    layout->addWidget(metadataBox);

    m_customPanel = new QGroupBox(QStringLiteral("Custom settings"), tab);
    auto *customForm = new QFormLayout(m_customPanel);
    m_jpegQuality = new QSpinBox(m_customPanel);
    m_jpegQuality->setRange(1, 100);
    customForm->addRow(QStringLiteral("JPEG quality"), m_jpegQuality);

    m_colorDpi = new QSpinBox(m_customPanel);
    m_colorDpi->setRange(0, 2400);
    m_colorDpi->setSpecialValueText(QStringLiteral("Unchanged"));
    customForm->addRow(QStringLiteral("Color image DPI"), m_colorDpi);

    m_grayDpi = new QSpinBox(m_customPanel);
    m_grayDpi->setRange(0, 2400);
    m_grayDpi->setSpecialValueText(QStringLiteral("Unchanged"));
    customForm->addRow(QStringLiteral("Grayscale DPI"), m_grayDpi);

    m_monoDpi = new QSpinBox(m_customPanel);
    m_monoDpi->setRange(0, 2400);
    m_monoDpi->setSpecialValueText(QStringLiteral("Unchanged"));
    customForm->addRow(QStringLiteral("Monochrome DPI"), m_monoDpi);

    m_optimizeImages = new QCheckBox(QStringLiteral("Optimize images (requires Ghostscript)"), m_customPanel);
    customForm->addRow(QString(), m_optimizeImages);

    m_objectStreams = new QCheckBox(QStringLiteral("Generate object streams"), m_customPanel);
    customForm->addRow(QString(), m_objectStreams);

    m_recompressStreams = new QCheckBox(QStringLiteral("Recompress streams"), m_customPanel);
    customForm->addRow(QString(), m_recompressStreams);

    m_flateLevel = new QSpinBox(m_customPanel);
    m_flateLevel->setRange(0, 9);
    customForm->addRow(QStringLiteral("Flate level"), m_flateLevel);

    const CompressionSettings customDefaults =
        CompressionSettings::forPreset(CompressionPreset::Custom);
    m_jpegQuality->setValue(customDefaults.jpegQuality);
    m_colorDpi->setValue(customDefaults.colorImageDpi);
    m_grayDpi->setValue(customDefaults.grayImageDpi);
    m_monoDpi->setValue(customDefaults.monoImageDpi);
    m_objectStreams->setChecked(customDefaults.generateObjectStreams);
    m_recompressStreams->setChecked(customDefaults.recompressStreams);
    m_flateLevel->setValue(customDefaults.flateCompressionLevel);
    layout->addWidget(m_customPanel);

    auto *ghostscriptRow = new QHBoxLayout();
    ghostscriptRow->addWidget(new QLabel(QStringLiteral("Ghostscript"), tab));
    m_ghostscriptPath = new QLineEdit(tab);
    m_ghostscriptPath->setPlaceholderText(QStringLiteral("Path to gswin64c.exe or gs"));
    auto *ghostscriptBrowse = new QPushButton(QStringLiteral("Browse..."), tab);
    ghostscriptRow->addWidget(m_ghostscriptPath, 1);
    ghostscriptRow->addWidget(ghostscriptBrowse);
    layout->addLayout(ghostscriptRow);

    m_compressionAvailability = new QLabel(tab);
    m_compressionAvailability->setWordWrap(true);
    m_compressionAvailability->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_compressionAvailability);

    m_runCompression = new QPushButton(QStringLiteral("Compress"), tab);
    m_compareCompression = new QPushButton(QStringLiteral("Compare before and after"), tab);
    m_compareCompression->setAccessibleName(
        QStringLiteral("Compare the compressed output with the input"));
    auto *compressionActions = new QHBoxLayout();
    compressionActions->addWidget(m_compareCompression);
    compressionActions->addStretch(1);
    compressionActions->addWidget(m_runCompression);
    layout->addLayout(compressionActions);
    layout->addStretch(1);

    connect(inputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseCompressionInput);
    connect(outputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseCompressionOutput);
    connect(ghostscriptBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseGhostscript);
    connect(m_presetCombo, &QComboBox::currentIndexChanged, this, &PdfToolsPage::updateCompressionControls);
    connect(m_runCompression, &QPushButton::clicked, this, &PdfToolsPage::runCompression);
    connect(m_compareCompression, &QPushButton::clicked, this, [this] {
        openComparison(m_compareCompressionInput, m_compareCompressionOutput,
                       m_compareCompressionPreset);
    });
    connect(m_compressInput, &QLineEdit::textChanged, this, &PdfToolsPage::updateSizeLabel);
    for (QSpinBox *spin : {m_jpegQuality, m_colorDpi, m_grayDpi, m_monoDpi, m_flateLevel}) {
        connect(spin, &QSpinBox::valueChanged, this, &PdfToolsPage::updateCompressionControls);
    }
    for (QCheckBox *check : {m_optimizeImages, m_objectStreams, m_recompressStreams, m_linearize}) {
        connect(check, &QCheckBox::toggled, this, &PdfToolsPage::updateCompressionControls);
    }
    connect(m_metadataCombo, &QComboBox::currentIndexChanged, this, &PdfToolsPage::updateCompressionControls);
    connect(m_ghostscriptPath, &QLineEdit::textChanged, this, &PdfToolsPage::updateCompressionControls);

    m_ghostscriptPath->setText(PdfCompressor::findGhostscript());
    return tab;
}

QWidget *PdfToolsPage::buildMetadataTab()
{
    auto *tab = new QWidget;
    auto *layout = new QVBoxLayout(tab);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *documentBox = new QGroupBox(QStringLiteral("Document"), tab);
    auto *documentForm = new QFormLayout(documentBox);

    auto *inputRow = new QWidget(documentBox);
    auto *inputLayout = new QHBoxLayout(inputRow);
    inputLayout->setContentsMargins(0, 0, 0, 0);
    m_metadataInput = new QLineEdit(inputRow);
    m_metadataInput->setAccessibleName(QStringLiteral("Input PDF for metadata"));
    m_metadataInput->setPlaceholderText(QStringLiteral("Choose a PDF to inspect or edit"));
    auto *inputBrowse = new QPushButton(QStringLiteral("Browse..."), inputRow);
    inputBrowse->setAccessibleName(QStringLiteral("Choose input PDF for metadata"));
    inputLayout->addWidget(m_metadataInput, 1);
    inputLayout->addWidget(inputBrowse);
    documentForm->addRow(QStringLiteral("Input"), inputRow);

    m_metadataPassword = new QLineEdit(documentBox);
    m_metadataPassword->setEchoMode(QLineEdit::Password);
    m_metadataPassword->setAccessibleName(QStringLiteral("PDF password"));
    m_metadataPassword->setPlaceholderText(
        QStringLiteral("Password for an encrypted PDF (optional)"));
    documentForm->addRow(QStringLiteral("Password"), m_metadataPassword);
    auto *passwordNote = new QLabel(
        QStringLiteral("The password is used only to open the document. It is never logged or saved."),
        documentBox);
    passwordNote->setWordWrap(true);
    passwordNote->setObjectName(QStringLiteral("subtle"));
    documentForm->addRow(QString(), passwordNote);
    layout->addWidget(documentBox);

    auto *inspectionBox = new QGroupBox(QStringLiteral("Inspection"), tab);
    auto *inspectionLayout = new QVBoxLayout(inspectionBox);
    m_inspectMetadata = new QPushButton(QStringLiteral("Inspect metadata"), inspectionBox);
    m_inspectMetadata->setAccessibleName(QStringLiteral("Inspect PDF metadata"));
    m_metadataInspection = new QLabel(QStringLiteral("No document inspected yet."), inspectionBox);
    m_metadataInspection->setWordWrap(true);
    m_metadataInspection->setTextInteractionFlags(Qt::TextSelectableByMouse
                                                 | Qt::TextSelectableByKeyboard);
    m_metadataInspection->setAccessibleName(QStringLiteral("Metadata inspection results"));
    inspectionLayout->addWidget(m_metadataInspection);
    inspectionLayout->addWidget(m_inspectMetadata, 0, Qt::AlignRight);
    layout->addWidget(inspectionBox);

    auto *editBox = new QGroupBox(QStringLiteral("Standard metadata"), tab);
    auto *editForm = new QFormLayout(editBox);
    for (const PdfInfoField field : metadataFields) {
        auto *edit = new QLineEdit(editBox);
        edit->setAccessibleName(
            QStringLiteral("Metadata %1").arg(pdfInfoFieldName(field).toLower()));
        if (field == PdfInfoField::CreationDate || field == PdfInfoField::ModificationDate) {
            edit->setPlaceholderText(QStringLiteral("D:YYYYMMDDHHmmSS+HH'mm'"));
        }
        editForm->addRow(pdfInfoFieldName(field), edit);
        m_metadataFields[static_cast<std::size_t>(field)] = edit;
    }

    m_updateXmp = new QCheckBox(QStringLiteral("Update the XMP packet from these fields"), editBox);
    m_updateXmp->setChecked(true);
    m_updateXmp->setAccessibleName(QStringLiteral("Update XMP metadata from the fields"));
    editForm->addRow(QString(), m_updateXmp);

    auto *outputRow = new QWidget(editBox);
    auto *outputLayout = new QHBoxLayout(outputRow);
    outputLayout->setContentsMargins(0, 0, 0, 0);
    m_metadataOutput = new QLineEdit(outputRow);
    m_metadataOutput->setAccessibleName(QStringLiteral("Metadata output PDF"));
    m_metadataOutputBrowse = new QPushButton(QStringLiteral("Browse..."), outputRow);
    m_metadataOutputBrowse->setAccessibleName(QStringLiteral("Choose metadata output PDF"));
    outputLayout->addWidget(m_metadataOutput, 1);
    outputLayout->addWidget(m_metadataOutputBrowse);
    editForm->addRow(QStringLiteral("Output"), outputRow);
    layout->addWidget(editBox);

    auto *actions = new QHBoxLayout();
    m_saveMetadata = new QPushButton(QStringLiteral("Save as new PDF"), tab);
    m_saveMetadata->setAccessibleName(QStringLiteral("Save metadata to a new PDF"));
    m_removeMetadata = new QPushButton(QStringLiteral("Remove metadata..."), tab);
    m_removeMetadata->setAccessibleName(QStringLiteral("Remove metadata and write a new PDF"));
    actions->addWidget(m_saveMetadata);
    actions->addWidget(m_removeMetadata);
    actions->addStretch(1);
    layout->addLayout(actions);

    m_metadataAvailability = new QLabel(tab);
    m_metadataAvailability->setWordWrap(true);
    m_metadataAvailability->setObjectName(QStringLiteral("subtle"));
    m_metadataAvailability->setAccessibleName(QStringLiteral("Metadata availability"));
    layout->addWidget(m_metadataAvailability);

    auto *removalWarning = new QLabel(metadataRemovalWarning(), tab);
    removalWarning->setWordWrap(true);
    removalWarning->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(removalWarning);
    layout->addStretch(1);

    connect(inputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseMetadataInput);
    connect(m_metadataOutputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseMetadataOutput);
    connect(m_inspectMetadata, &QPushButton::clicked, this, &PdfToolsPage::inspectMetadata);
    connect(m_saveMetadata, &QPushButton::clicked, this, &PdfToolsPage::saveMetadata);
    connect(m_removeMetadata, &QPushButton::clicked, this, &PdfToolsPage::removeMetadata);
    connect(m_metadataInput, &QLineEdit::textChanged, this, &PdfToolsPage::updateMetadataControls);
    connect(m_metadataOutput, &QLineEdit::textChanged, this, &PdfToolsPage::updateMetadataControls);
    return tab;
}

QWidget *PdfToolsPage::buildSecurityTab()
{
    auto *tab = new QWidget;
    auto *outer = new QVBoxLayout(tab);
    outer->setContentsMargins(0, 0, 0, 0);

    auto *scroll = new QScrollArea(tab);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    // Encryption
    auto *encryptBox = new QGroupBox(QStringLiteral("Encryption"), content);
    auto *encryptForm = new QFormLayout(encryptBox);
    QPushButton *encryptInputBrowse = nullptr;
    QPushButton *encryptOutputBrowse = nullptr;
    encryptForm->addRow(QStringLiteral("Input"),
                        pathRow(encryptBox, m_encryptInput, encryptInputBrowse,
                                QStringLiteral("PDF to protect"),
                                QStringLiteral("Input PDF for encryption")));
    encryptForm->addRow(QStringLiteral("Output"),
                        pathRow(encryptBox, m_encryptOutput, encryptOutputBrowse,
                                QStringLiteral("Encrypted output PDF"),
                                QStringLiteral("Encrypted output PDF")));

    m_encryptUserPassword = new QLineEdit(encryptBox);
    m_encryptUserPassword->setEchoMode(QLineEdit::Password);
    m_encryptUserPassword->setAccessibleName(QStringLiteral("User password"));
    m_encryptUserPassword->setPlaceholderText(
        QStringLiteral("Password readers must supply to open the PDF"));
    encryptForm->addRow(QStringLiteral("User password"), m_encryptUserPassword);

    m_encryptOwnerPassword = new QLineEdit(encryptBox);
    m_encryptOwnerPassword->setEchoMode(QLineEdit::Password);
    m_encryptOwnerPassword->setAccessibleName(QStringLiteral("Owner password"));
    m_encryptOwnerPassword->setPlaceholderText(
        QStringLiteral("Password that grants full access"));
    encryptForm->addRow(QStringLiteral("Owner password"), m_encryptOwnerPassword);

    auto *passwordNote = new QLabel(
        QStringLiteral("Passwords are used only for this operation. They are never logged or saved."),
        encryptBox);
    passwordNote->setWordWrap(true);
    passwordNote->setObjectName(QStringLiteral("subtle"));
    encryptForm->addRow(QString(), passwordNote);

    auto *permissionBox = new QGroupBox(QStringLiteral("Permissions for the user password"), encryptBox);
    auto *permissionLayout = new QVBoxLayout(permissionBox);
    const QStringList permissionNames{
        QStringLiteral("Print"),
        QStringLiteral("High-quality print"),
        QStringLiteral("Modify content"),
        QStringLiteral("Extract text and images"),
        QStringLiteral("Annotate and fill forms"),
        QStringLiteral("Assemble pages")};
    for (int index = 0; index < permissionNames.size(); ++index) {
        auto *check = new QCheckBox(permissionNames.at(index), permissionBox);
        check->setChecked(true);
        check->setAccessibleName(permissionNames.at(index));
        m_permissionChecks[static_cast<std::size_t>(index)] = check;
        permissionLayout->addWidget(check);
    }
    encryptForm->addRow(permissionBox);

    m_runEncrypt = new QPushButton(QStringLiteral("Encrypt"), encryptBox);
    m_runEncrypt->setAccessibleName(QStringLiteral("Encrypt the PDF"));
    encryptForm->addRow(m_runEncrypt);

    m_encryptReport = new QLabel(encryptBox);
    m_encryptReport->setWordWrap(true);
    m_encryptReport->setTextInteractionFlags(Qt::TextSelectableByMouse
                                             | Qt::TextSelectableByKeyboard);
    m_encryptReport->setObjectName(QStringLiteral("subtle"));
    m_encryptReport->setAccessibleName(QStringLiteral("Encryption result"));
    encryptForm->addRow(m_encryptReport);
    layout->addWidget(encryptBox);

    // Decryption
    auto *decryptBox = new QGroupBox(QStringLiteral("Decryption"), content);
    auto *decryptForm = new QFormLayout(decryptBox);
    QPushButton *decryptInputBrowse = nullptr;
    QPushButton *decryptOutputBrowse = nullptr;
    decryptForm->addRow(QStringLiteral("Input"),
                        pathRow(decryptBox, m_decryptInput, decryptInputBrowse,
                                QStringLiteral("Protected PDF"),
                                QStringLiteral("Encrypted input PDF")));
    m_decryptPassword = new QLineEdit(decryptBox);
    m_decryptPassword->setEchoMode(QLineEdit::Password);
    m_decryptPassword->setAccessibleName(QStringLiteral("Password for the protected PDF"));
    m_decryptPassword->setPlaceholderText(
        QStringLiteral("User or owner password of the input"));
    decryptForm->addRow(QStringLiteral("Password"), m_decryptPassword);
    decryptForm->addRow(QStringLiteral("Output"),
                        pathRow(decryptBox, m_decryptOutput, decryptOutputBrowse,
                                QStringLiteral("Unprotected output PDF"),
                                QStringLiteral("Decrypted output PDF")));
    m_runDecrypt = new QPushButton(QStringLiteral("Decrypt"), decryptBox);
    m_runDecrypt->setAccessibleName(QStringLiteral("Decrypt the PDF"));
    decryptForm->addRow(m_runDecrypt);

    m_decryptReport = new QLabel(decryptBox);
    m_decryptReport->setWordWrap(true);
    m_decryptReport->setTextInteractionFlags(Qt::TextSelectableByMouse
                                             | Qt::TextSelectableByKeyboard);
    m_decryptReport->setObjectName(QStringLiteral("subtle"));
    m_decryptReport->setAccessibleName(QStringLiteral("Decryption result"));
    decryptForm->addRow(m_decryptReport);
    layout->addWidget(decryptBox);

    // Redaction
    auto *redactBox = new QGroupBox(QStringLiteral("Redaction"), content);
    auto *redactForm = new QFormLayout(redactBox);
    QPushButton *redactInputBrowse = nullptr;
    QPushButton *redactOutputBrowse = nullptr;
    redactForm->addRow(QStringLiteral("Input"),
                       pathRow(redactBox, m_redactInput, redactInputBrowse,
                               QStringLiteral("PDF to redact"),
                               QStringLiteral("Input PDF for redaction")));

    m_redactPage = new QSpinBox(redactBox);
    m_redactPage->setRange(1, 99999);
    m_redactPage->setAccessibleName(QStringLiteral("Redaction region page"));
    redactForm->addRow(QStringLiteral("Page"), m_redactPage);

    auto *rectRow = new QWidget(redactBox);
    auto *rectLayout = new QHBoxLayout(rectRow);
    rectLayout->setContentsMargins(0, 0, 0, 0);
    const QStringList rectNames{QStringLiteral("x"), QStringLiteral("y"),
                                QStringLiteral("width"), QStringLiteral("height")};
    for (int index = 0; index < rectNames.size(); ++index) {
        auto *spin = new QDoubleSpinBox(rectRow);
        spin->setRange(0.0, 1.0);
        spin->setDecimals(3);
        spin->setSingleStep(0.01);
        spin->setValue(index >= 2 ? 0.1 : 0.0);
        spin->setAccessibleName(QStringLiteral("Redaction region %1").arg(rectNames.at(index)));
        rectLayout->addWidget(new QLabel(rectNames.at(index), rectRow));
        rectLayout->addWidget(spin);
        m_redactRect[static_cast<std::size_t>(index)] = spin;
    }
    redactForm->addRow(QStringLiteral("Region (normalized)"), rectRow);

    auto *regionButtons = new QWidget(redactBox);
    auto *regionButtonLayout = new QHBoxLayout(regionButtons);
    regionButtonLayout->setContentsMargins(0, 0, 0, 0);
    m_addRegion = new QPushButton(QStringLiteral("Add region"), regionButtons);
    m_addRegion->setAccessibleName(QStringLiteral("Add redaction region"));
    m_removeRegion = new QPushButton(QStringLiteral("Remove selected"), regionButtons);
    m_removeRegion->setAccessibleName(QStringLiteral("Remove selected redaction region"));
    regionButtonLayout->addWidget(m_addRegion);
    regionButtonLayout->addWidget(m_removeRegion);
    regionButtonLayout->addStretch(1);
    redactForm->addRow(regionButtons);

    m_redactRegions = new QListWidget(redactBox);
    m_redactRegions->setAccessibleName(QStringLiteral("Redaction regions"));
    m_redactRegions->setSelectionMode(QAbstractItemView::SingleSelection);
    m_redactRegions->setMinimumHeight(90);
    redactForm->addRow(QStringLiteral("Regions"), m_redactRegions);

    m_redactRemoveMetadata = new QCheckBox(QStringLiteral("Also remove document metadata"), redactBox);
    m_redactRemoveMetadata->setAccessibleName(QStringLiteral("Remove metadata during redaction"));
    redactForm->addRow(m_redactRemoveMetadata);

    redactForm->addRow(QStringLiteral("Output"),
                       pathRow(redactBox, m_redactOutput, redactOutputBrowse,
                               QStringLiteral("Redacted output PDF"),
                               QStringLiteral("Redacted output PDF")));

    auto *redactWarning = new QLabel(
        QStringLiteral("Redaction permanently removes content from the output PDF. Removed text, images and vector content cannot be recovered, and the operation cannot be undone."),
        redactBox);
    redactWarning->setWordWrap(true);
    redactWarning->setObjectName(QStringLiteral("subtle"));
    redactForm->addRow(redactWarning);

    m_runRedact = new QPushButton(QStringLiteral("Redact"), redactBox);
    m_runRedact->setAccessibleName(QStringLiteral("Redact the PDF"));
    redactForm->addRow(m_runRedact);

    m_redactReport = new QLabel(redactBox);
    m_redactReport->setWordWrap(true);
    m_redactReport->setTextInteractionFlags(Qt::TextSelectableByMouse
                                            | Qt::TextSelectableByKeyboard);
    m_redactReport->setObjectName(QStringLiteral("subtle"));
    m_redactReport->setAccessibleName(QStringLiteral("Redaction result"));
    redactForm->addRow(m_redactReport);
    layout->addWidget(redactBox);

    m_securityAvailability = new QLabel(content);
    m_securityAvailability->setWordWrap(true);
    m_securityAvailability->setObjectName(QStringLiteral("subtle"));
    m_securityAvailability->setAccessibleName(QStringLiteral("Security tools availability"));
    layout->addWidget(m_securityAvailability);
    layout->addStretch(1);

    scroll->setWidget(content);
    outer->addWidget(scroll);

    connect(encryptInputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseEncryptInput);
    connect(encryptOutputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseEncryptOutput);
    connect(m_runEncrypt, &QPushButton::clicked, this, &PdfToolsPage::runEncrypt);
    connect(decryptInputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseDecryptInput);
    connect(decryptOutputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseDecryptOutput);
    connect(m_runDecrypt, &QPushButton::clicked, this, &PdfToolsPage::runDecrypt);
    connect(redactInputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseRedactInput);
    connect(redactOutputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseRedactOutput);
    connect(m_addRegion, &QPushButton::clicked, this, &PdfToolsPage::addRedactionRegion);
    connect(m_removeRegion, &QPushButton::clicked, this, &PdfToolsPage::removeRedactionRegion);
    connect(m_runRedact, &QPushButton::clicked, this, &PdfToolsPage::runRedact);
    connect(m_redactRegions, &QListWidget::currentRowChanged, this,
            [this](int) { updateSecurityControls(); });
    connect(m_permissionChecks[0], &QCheckBox::toggled, this,
            [this](bool) { updateSecurityControls(); });
    return tab;
}


void PdfToolsPage::addInputFiles()
{
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Add PDF files"), QString(),
        QStringLiteral("PDF files (*.pdf);;All files (*)"));
    if (files.isEmpty() || m_busy) {
        return;
    }
    const PageOperation operation = static_cast<PageOperation>(m_operationCombo->currentData().toInt());
    if (operation != PageOperation::Merge) {
        m_inputList->clear();
        m_inputList->addItem(files.first());
    } else {
        for (const QString &file : files) {
            m_inputList->addItem(file);
        }
    }
    m_pageLabelCountPath.clear();
    m_pageLabelCount = -1;
    refreshPageLabelPreview();
}

void PdfToolsPage::removeSelectedInput()
{
    if (m_busy) {
        return;
    }
    const auto selected = m_inputList->selectedItems();
    for (QListWidgetItem *item : selected) {
        delete m_inputList->takeItem(m_inputList->row(item));
    }
    m_pageLabelCountPath.clear();
    m_pageLabelCount = -1;
    refreshPageLabelPreview();
}

void PdfToolsPage::browseOperationOutput()
{
    const PageOperation operation = static_cast<PageOperation>(m_operationCombo->currentData().toInt());
    if (operation == PageOperation::Split) {
        const QString directory = QFileDialog::getExistingDirectory(
            this, QStringLiteral("Choose output folder"), m_outputPath->text());
        if (!directory.isEmpty()) {
            m_outputPath->setText(directory);
        }
        return;
    }

    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Choose output PDF"),
        suggestedOutput(selectedInputs().value(0), QStringLiteral("_out.pdf")),
        QStringLiteral("PDF files (*.pdf)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".pdf");
    }
    m_outputPath->setText(path);
}

void PdfToolsPage::browseCompressionInput()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Choose a PDF to compress"), QString(),
        QStringLiteral("PDF files (*.pdf);;All files (*)"));
    if (!path.isEmpty()) {
        m_compressInput->setText(path);
        if (m_compressOutput->text().isEmpty()) {
            m_compressOutput->setText(suggestedOutput(path, QStringLiteral("_compressed.pdf")));
        }
    }
}

void PdfToolsPage::browseCompressionOutput()
{
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Choose output PDF"),
        suggestedOutput(m_compressInput->text(), QStringLiteral("_compressed.pdf")),
        QStringLiteral("PDF files (*.pdf)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".pdf");
    }
    m_compressOutput->setText(path);
}

void PdfToolsPage::browseGhostscript()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Choose the Ghostscript executable"), QString(),
        QStringLiteral("Executables (*.exe);;All files (*)"));
    if (!path.isEmpty()) {
        m_ghostscriptPath->setText(path);
    }
}

void PdfToolsPage::browseMetadataInput()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Choose a PDF for metadata"), QString(),
        QStringLiteral("PDF files (*.pdf);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    m_metadataInput->setText(path);
    m_metadataOutput->setText(suggestedOutput(path, QStringLiteral("_metadata.pdf")));
    m_inspectedPath.clear();
    m_inspectedPageCount = -1;
}

void PdfToolsPage::browseMetadataOutput()
{
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Choose metadata output PDF"),
        suggestedOutput(m_metadataInput->text(), QStringLiteral("_metadata.pdf")),
        QStringLiteral("PDF files (*.pdf)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".pdf");
    }
    m_metadataOutput->setText(path);
}

void PdfToolsPage::browseEncryptInput()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Choose a PDF to encrypt"), QString(),
        QStringLiteral("PDF files (*.pdf);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    m_encryptInput->setText(path);
    if (m_encryptOutput->text().isEmpty()) {
        m_encryptOutput->setText(suggestedOutput(path, QStringLiteral("_encrypted.pdf")));
    }
}

void PdfToolsPage::browseEncryptOutput()
{
    const QString path = chosenPdfOutput(
        this, QStringLiteral("Choose encrypted output PDF"),
        suggestedOutput(m_encryptInput->text(), QStringLiteral("_encrypted.pdf")));
    if (!path.isEmpty()) {
        m_encryptOutput->setText(path);
    }
}

void PdfToolsPage::browseDecryptInput()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Choose a protected PDF"), QString(),
        QStringLiteral("PDF files (*.pdf);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    m_decryptInput->setText(path);
    if (m_decryptOutput->text().isEmpty()) {
        m_decryptOutput->setText(suggestedOutput(path, QStringLiteral("_decrypted.pdf")));
    }
}

void PdfToolsPage::browseDecryptOutput()
{
    const QString path = chosenPdfOutput(
        this, QStringLiteral("Choose decrypted output PDF"),
        suggestedOutput(m_decryptInput->text(), QStringLiteral("_decrypted.pdf")));
    if (!path.isEmpty()) {
        m_decryptOutput->setText(path);
    }
}

void PdfToolsPage::browseRedactInput()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Choose a PDF to redact"), QString(),
        QStringLiteral("PDF files (*.pdf);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    m_redactInput->setText(path);
    if (m_redactOutput->text().isEmpty()) {
        m_redactOutput->setText(suggestedOutput(path, QStringLiteral("_redacted.pdf")));
    }
}

void PdfToolsPage::browseRedactOutput()
{
    const QString path = chosenPdfOutput(
        this, QStringLiteral("Choose redacted output PDF"),
        suggestedOutput(m_redactInput->text(), QStringLiteral("_redacted.pdf")));
    if (!path.isEmpty()) {
        m_redactOutput->setText(path);
    }
}

void PdfToolsPage::updateOperationControls()
{
    const PageOperation operation = static_cast<PageOperation>(m_operationCombo->currentData().toInt());
    m_operationDescription->setText(pageOperationDescription(operation));

    m_pageRange->setEnabled(pageOperationUsesPageRange(operation));
    m_reorderOrder->setEnabled(operation == PageOperation::Reorder);
    m_rotateDegrees->setEnabled(operation == PageOperation::Rotate);
    m_duplicateCopies->setEnabled(operation == PageOperation::Duplicate);
    m_splitPagesPerFile->setEnabled(operation == PageOperation::Split);
    m_insertPositions->setEnabled(operation == PageOperation::InsertBlank);
    m_insertCount->setEnabled(operation == PageOperation::InsertBlank);
    const bool crop = operation == PageOperation::Crop;
    for (QDoubleSpinBox *spin : {m_cropLeft, m_cropTop, m_cropRight, m_cropBottom}) {
        spin->setEnabled(crop);
    }
    m_browseOutput->setToolTip(operation == PageOperation::Split
                                   ? QStringLiteral("Choose the output folder")
                                   : QStringLiteral("Choose the output PDF"));

    const bool labels = operation == PageOperation::PageLabels;
    m_pageLabelBox->setVisible(labels);
    if (labels) {
        updatePageLabelControls();
        refreshPageLabelPreview();
    }

    const bool available = PdfOperations::isAvailable();
    m_operationAvailability->setText(available
        ? QStringLiteral("qpdf is available. Each operation writes a new file and never overwrites the input.")
        : PdfOperations::unavailableReason());
    m_runOperation->setEnabled(!m_busy && available);
}

void PdfToolsPage::updateCompressionControls()
{
    const CompressionSettings settings = currentCompressionSettings();
    const bool custom = settings.preset == CompressionPreset::Custom;
    m_customPanel->setVisible(custom);

    const bool qpdfAvailable = PdfCompressor::isQpdfAvailable();
    const bool ghostscriptAvailable = PdfCompressor::isGhostscriptAvailable(m_ghostscriptPath->text());

    m_engineLabel->setText(QStringLiteral("Engine: %1").arg(compressionBackendName(settings.backend())));
    m_lossyLabel->setText(QStringLiteral("Lossy: %1").arg(settings.isLossy() ? QStringLiteral("yes") : QStringLiteral("no")));
    m_compressionSummary->setText(settings.summary());

    m_presetCombo->setEnabled(!m_busy);
    m_compressInput->setEnabled(!m_busy);
    m_compressOutput->setEnabled(!m_busy);
    m_ghostscriptPath->setEnabled(!m_busy && settings.backend() == CompressionBackend::Ghostscript);

    for (QSpinBox *spin : {m_jpegQuality, m_colorDpi, m_grayDpi, m_monoDpi, m_flateLevel}) {
        spin->setEnabled(!m_busy && custom);
    }
    for (QCheckBox *check : {m_optimizeImages, m_objectStreams, m_recompressStreams}) {
        check->setEnabled(!m_busy && custom);
    }
    m_metadataCombo->setEnabled(!m_busy);
    m_linearize->setEnabled(!m_busy && qpdfAvailable);
    if (!qpdfAvailable) {
        m_webOptimizationStatus->setText(QStringLiteral("Web optimization is unavailable: this build was compiled without qpdf, which performs and verifies linearization."));
    } else if (m_linearize->isChecked()) {
        m_webOptimizationStatus->setText(QStringLiteral("The output will be linearized for progressive access. This can increase the file size; the report shows the before and after sizes."));
    } else {
        m_webOptimizationStatus->setText(QStringLiteral("Linearization is off. Turn it on to reorder the output for progressive access over HTTP."));
    }

    bool canRun = false;
    if (settings.backend() == CompressionBackend::Ghostscript) {
        if (ghostscriptAvailable) {
            m_compressionAvailability->setText(QStringLiteral("Ghostscript is available. Image downsampling and re-encoding may reduce quality."));
            canRun = true;
        } else {
            m_compressionAvailability->setText(QStringLiteral("Ghostscript is required for image optimization but was not found. Install it or choose its executable."));
        }
    } else if (qpdfAvailable) {
        m_compressionAvailability->setText(QStringLiteral("qpdf is available. Structural optimization is lossless and may not shrink every file."));
        canRun = true;
    } else {
        m_compressionAvailability->setText(QStringLiteral("qpdf is not available in this build."));
    }
    m_runCompression->setEnabled(!m_busy && canRun);
    updateSizeLabel();
}

void PdfToolsPage::updateMetadataControls()
{
    const bool editorAvailable = PdfMetadataEditor::isAvailable();
    const bool inspectorAvailable =
        PdfMetadataInspector::isQpdfAvailable() || PdfMetadataInspector::isQtPdfAvailable();
    const bool hasInput = !m_metadataInput->text().trimmed().isEmpty();

    m_metadataInput->setEnabled(!m_busy);
    m_metadataPassword->setEnabled(!m_busy);
    m_inspectMetadata->setEnabled(!m_busy && hasInput && inspectorAvailable);
    for (QLineEdit *edit : m_metadataFields) {
        edit->setEnabled(!m_busy && editorAvailable);
    }
    m_updateXmp->setEnabled(!m_busy && editorAvailable);
    m_metadataOutput->setEnabled(!m_busy && editorAvailable);
    m_metadataOutputBrowse->setEnabled(!m_busy && editorAvailable);
    m_saveMetadata->setEnabled(!m_busy && editorAvailable && hasInput);
    m_removeMetadata->setEnabled(!m_busy && editorAvailable && hasInput);

    if (!editorAvailable) {
        QString text = QStringLiteral("Metadata editing is unavailable: %1")
                           .arg(PdfMetadataEditor::unavailableReason());
        text += PdfMetadataInspector::isQtPdfAvailable()
                    ? QStringLiteral(" Inspection still works through Qt PDF, but it cannot report encryption, XMP metadata, language or attachments.")
                    : QStringLiteral(" Inspection is unavailable too, because neither qpdf nor Qt PDF is available.");
        m_metadataAvailability->setText(text);
    } else {
        m_metadataAvailability->setText(QStringLiteral(
            "qpdf is available. Edits and removals are written to a new file; the input is never modified."));
    }
}

void PdfToolsPage::updateSecurityControls()
{
    const bool encryptionAvailable = PdfEncryption::isAvailable();
    const bool redactionAvailable = PdfRedactor::isAvailable();

    for (QLineEdit *edit : {m_encryptInput, m_encryptOutput, m_encryptUserPassword,
                            m_encryptOwnerPassword, m_decryptInput, m_decryptOutput,
                            m_decryptPassword, m_redactInput, m_redactOutput}) {
        edit->setEnabled(!m_busy);
    }
    for (QCheckBox *check : m_permissionChecks) {
        check->setEnabled(!m_busy && encryptionAvailable);
    }
    m_permissionChecks[1]->setEnabled(!m_busy && encryptionAvailable
                                     && m_permissionChecks[0]->isChecked());
    m_runEncrypt->setEnabled(!m_busy && encryptionAvailable);
    m_runDecrypt->setEnabled(!m_busy && encryptionAvailable);

    m_redactPage->setEnabled(!m_busy && redactionAvailable);
    for (QDoubleSpinBox *spin : m_redactRect) {
        spin->setEnabled(!m_busy && redactionAvailable);
    }
    m_addRegion->setEnabled(!m_busy && redactionAvailable);
    m_removeRegion->setEnabled(!m_busy && redactionAvailable
                               && m_redactRegions->currentRow() >= 0);
    m_redactRegions->setEnabled(!m_busy && redactionAvailable);
    m_redactRemoveMetadata->setEnabled(!m_busy && redactionAvailable);
    m_runRedact->setEnabled(!m_busy && redactionAvailable && !m_redactionRegions.isEmpty());
    m_runRedact->setToolTip(m_redactionRegions.isEmpty()
                                ? QStringLiteral("Add at least one region to redact.")
                                : QString());

    QStringList notes;
    if (encryptionAvailable && redactionAvailable) {
        notes << QStringLiteral("qpdf is available. Encryption uses AES-256 and redaction removes content from a new output copy; the input is never modified.");
        notes << QStringLiteral("These operations cannot be canceled once started, because the engine does not report progress or accept a cancel request.");
    } else {
        if (!encryptionAvailable) {
            notes << QStringLiteral("Encryption and decryption are unavailable: %1")
                         .arg(PdfEncryption::unavailableReason());
        }
        if (!redactionAvailable) {
            notes << QStringLiteral("Redaction is unavailable: %1")
                         .arg(PdfRedactor::unavailableReason());
        }
    }
    m_securityAvailability->setText(notes.join(QLatin1Char('\n')));
}

void PdfToolsPage::updateSizeLabel()
{
    const QString input = m_compressInput->text().trimmed();
    const QFileInfo info(input);
    if (!input.isEmpty() && info.isFile()) {
        m_sizeLabel->setText(QStringLiteral("Input size: %1")
                                 .arg(QLocale().formattedDataSize(info.size())));
    } else {
        m_sizeLabel->setText(QStringLiteral("Input size: unknown"));
    }
}

void PdfToolsPage::updateComparisonControls()
{
    const bool qtPdfAvailable = PdfValidator::isQtPdfAvailable();
    const bool operationReady = QFileInfo(m_compareOperationInput).isFile()
                                && QFileInfo(m_compareOperationOutput).isFile();
    const bool compressionReady = QFileInfo(m_compareCompressionInput).isFile()
                                  && QFileInfo(m_compareCompressionOutput).isFile();

    m_compareOperation->setEnabled(qtPdfAvailable && operationReady && !m_busy);
    m_compareCompression->setEnabled(qtPdfAvailable && compressionReady && !m_busy);

    const QString unavailable = qtPdfAvailable
        ? QStringLiteral("Available after an operation that produced an output PDF.")
        : QStringLiteral("Comparison needs Qt PDF, which is not available in this build.");
    m_compareOperation->setToolTip(operationReady ? QString() : unavailable);
    m_compareCompression->setToolTip(
        compressionReady
            ? QString()
            : (qtPdfAvailable
                   ? QStringLiteral("Available after a successful compression that produced an output file.")
                   : unavailable));
}

void PdfToolsPage::openComparison(const QString &input, const QString &output,
                                  const QString &presetLabel)
{
    if (!PdfValidator::isQtPdfAvailable()) {
        showText(QStringLiteral("Comparison needs Qt PDF, which is not available in this build."));
        return;
    }
    if (input.isEmpty() || output.isEmpty() || !QFileInfo(input).isFile()
        || !QFileInfo(output).isFile()) {
        showText(QStringLiteral("Comparison needs an existing input and output PDF."));
        return;
    }
    PdfComparisonRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.presetLabel = presetLabel;
    PdfComparisonDialog dialog(request, this);
    dialog.exec();
}

void PdfToolsPage::runPageOperation()
{
    if (m_busy) {
        return;
    }
    m_pendingPageLabelReport.reset();
    const PageOperation operation = static_cast<PageOperation>(m_operationCombo->currentData().toInt());
    const QStringList inputs = selectedInputs();
    if (inputs.isEmpty()) {
        showText(QStringLiteral("Choose at least one input PDF."));
        return;
    }
    if (operation != PageOperation::Merge && inputs.size() > 1) {
        showText(QStringLiteral("This operation works on one PDF at a time. Remove the extra inputs, or use Merge."));
        return;
    }

    std::function<Result<QStringList>()> action;
    PagePreviewModel preview;
    bool previewReady = false;

    if (operation == PageOperation::Merge) {
        MergeRequest request;
        request.inputs = inputs;
        request.outputPath = m_outputPath->text().trimmed();
        if (const Status status = request.validate(); !status) {
            showError(status.error());
            return;
        }

        preview.title = QStringLiteral("Merge preview");
        int total = 0;
        for (int index = 0; index < inputs.size(); ++index) {
            const QString &path = inputs.at(index);
            preview.sources.append(previewSource(path));
            const Result<int> count = PdfOperations::isAvailable()
                                          ? PdfOperations::pageCount(path)
                                          : pageCountFor(path);
            if (!count) {
                preview.details << QStringLiteral("%1: %2")
                                       .arg(QFileInfo(path).fileName(), count.error().message);
                continue;
            }
            for (int page = 0; page < *count; ++page) {
                PreviewPage entry;
                entry.source = index;
                entry.page = page;
                entry.label = QStringLiteral("%1 · %2")
                                  .arg(QFileInfo(path).fileName(), previewPageText(page));
                preview.pages.append(entry);
            }
            total += *count;
        }
        preview.summary = QStringLiteral("%1 files, %2 pages, in input order.")
                              .arg(inputs.size())
                              .arg(total);
        previewReady = true;
        action = [this, request] { return filesAfter(m_operations.merge(request), request.outputPath); };
    } else {
        const QString input = inputs.first();
        const QString output = m_outputPath->text().trimmed();

        if (operation == PageOperation::Split) {
            SplitRequest request;
            request.inputPath = input;
            request.outputDirectory = output;
            request.pagesPerFile = m_splitPagesPerFile->value();
            if (const Status status = request.validate(); !status) {
                showError(status.error());
                return;
            }

            preview.title = QStringLiteral("Split preview");
            preview.sources.append(previewSource(input));
            const Result<int> count = pageCountFor(input);
            if (count) {
                int file = 1;
                for (int page = 0; page < *count; ++page) {
                    if (page > 0 && page % request.pagesPerFile == 0) {
                        ++file;
                    }
                    PreviewPage entry;
                    entry.source = 0;
                    entry.page = page;
                    entry.label = QStringLiteral("File %1 · %2")
                                      .arg(file)
                                      .arg(previewPageText(page % request.pagesPerFile));
                    preview.pages.append(entry);
                }
                preview.summary = QStringLiteral("%1 pages into %2 files of at most %3 pages.")
                                      .arg(*count)
                                      .arg(file)
                                      .arg(request.pagesPerFile);
            } else {
                preview.summary = QStringLiteral("Page count could not be read: %1")
                                      .arg(count.error().message);
                preview.details << count.error().detail;
            }
            previewReady = true;
            action = [this, request] { return m_operations.split(request); };
        } else if (operation == PageOperation::Reorder) {
            const auto order = parsePageNumbers(m_reorderOrder->text());
            if (!order) {
                showError(order.error());
                return;
            }
            ReorderRequest request;
            request.inputPath = input;
            request.outputPath = output;
            request.order = *order;
            if (const Status status = request.validate(); !status) {
                showError(status.error());
                return;
            }

            preview.title = QStringLiteral("Reorder preview");
            preview.sources.append(previewSource(input));
            for (const int page : *order) {
                appendPreviewPage(preview, 0, page - 1);
            }
            preview.summary = QStringLiteral("%1 pages in the requested order.").arg(order->size());
            if (const Result<int> count = pageCountFor(input); count && order->size() != *count) {
                preview.details << QStringLiteral("The order lists %1 of %2 pages.")
                                       .arg(order->size())
                                       .arg(*count);
            }
            previewReady = true;
            action = [this, request] { return filesAfter(m_operations.reorder(request), request.outputPath); };
        } else if (operation == PageOperation::InsertBlank) {
            const auto positions = parsePageNumbers(m_insertPositions->text());
            if (!positions) {
                showError(positions.error());
                return;
            }
            InsertBlankRequest request;
            request.inputPath = input;
            request.outputPath = output;
            request.beforePages = *positions;
            request.count = m_insertCount->value();
            if (const Status status = request.validate(); !status) {
                showError(status.error());
                return;
            }

            preview.title = QStringLiteral("Insert blank pages preview");
            preview.sources.append(previewSource(input));
            const Result<int> count = pageCountFor(input);
            if (count) {
                QMap<int, int> insertAt;
                for (const int position : *positions) {
                    if (position <= *count + 1) {
                        insertAt[position] += request.count;
                    } else {
                        preview.details << QStringLiteral("Page %1 is out of bounds; the document has %2 pages.")
                                               .arg(position)
                                               .arg(*count);
                    }
                }
                for (int page = 1; page <= *count; ++page) {
                    appendBlankPages(preview, insertAt.value(page));
                    appendPreviewPage(preview, 0, page - 1);
                }
                appendBlankPages(preview, insertAt.value(*count + 1));
                preview.summary = QStringLiteral("%1 pages plus the inserted blank pages.").arg(*count);
            } else {
                preview.summary = QStringLiteral("Page count could not be read: %1")
                                      .arg(count.error().message);
                preview.details << count.error().detail;
            }
            previewReady = true;
            action = [this, request] { return filesAfter(m_operations.insertBlank(request), request.outputPath); };
        } else if (operation == PageOperation::PageLabels) {
            SetPageLabelsRequest request;
            request.inputPath = input;
            request.outputPath = output;
            request.scheme.style = static_cast<PageLabelStyle>(m_pageLabelStyle->currentData().toInt());
            request.scheme.prefix = m_pageLabelPrefix->text();
            request.scheme.startNumber = m_pageLabelStartNumber->value();
            request.overrides = m_pageLabelOverrides;
            if (const Status status = request.validate(); !status) {
                showError(status.error());
                return;
            }
            const Result<int> count = pageCountFor(input);
            if (!count) {
                showError(count.error());
                return;
            }
            if (const Status status = request.validateForPageCount(*count); !status) {
                showError(status.error());
                return;
            }

            PageLabelMapping mapping;
            mapping.pageCount = *count;
            mapping.inspected = true;
            mapping.ranges = request.normalizedRanges();

            preview.title = QStringLiteral("Page labels preview");
            preview.summary =
                QStringLiteral("%1 pages get new labels; the pages themselves are unchanged.")
                    .arg(*count);
            preview.sources.append(previewSource(input));
            for (int page = 0; page < *count; ++page) {
                PreviewPage entry;
                entry.source = 0;
                entry.page = page;
                entry.label = QStringLiteral("p. %1 · %2")
                                  .arg(page + 1)
                                  .arg(mapping.labelForPage(page));
                preview.pages.append(entry);
            }
            for (const PageLabelRange &range : mapping.ranges) {
                preview.details << rangeText(range);
            }
            previewReady = true;

            auto labelReport = std::make_shared<QString>();
            m_pendingPageLabelReport = labelReport;
            action = [this, request, labelReport] {
                const Status status = m_operations.setPageLabels(request);
                if (status) {
                    if (const Result<PageLabelMapping> read =
                            PageLabelReader::read({request.outputPath, {}});
                        read) {
                        *labelReport = read->summary();
                    } else {
                        *labelReport = read.error().toString();
                    }
                }
                return filesAfter(status, request.outputPath);
            };
        } else {
            const Result<int> pageCount = pageCountFor(input);
            if (!pageCount) {
                showError(pageCount.error());
                return;
            }
            const auto range = PageRange::parse(m_pageRange->text(), *pageCount);
            if (!range) {
                showError(range.error());
                return;
            }

            switch (operation) {
            case PageOperation::Extract: {
                ExtractRequest request{input, output, *range};
                if (const Status status = request.validate(); !status) {
                    showError(status.error());
                    return;
                }
                preview.title = QStringLiteral("Extract preview");
                preview.sources.append(previewSource(input));
                for (const int page : range->pages()) {
                    appendPreviewPage(preview, 0, page);
                }
                preview.summary = QStringLiteral("%1 of %2 pages kept, in document order.")
                                      .arg(range->count())
                                      .arg(*pageCount);
                previewReady = true;
                action = [this, request] { return filesAfter(m_operations.extract(request), request.outputPath); };
                break;
            }
            case PageOperation::Rotate: {
                RotateRequest request{input, output, *range, m_rotateDegrees->currentData().toInt()};
                if (const Status status = request.validate(); !status) {
                    showError(status.error());
                    return;
                }
                preview.title = QStringLiteral("Rotate preview");
                preview.sources.append(previewSource(input));
                for (int page = 0; page < *pageCount; ++page) {
                    if (range->contains(page)) {
                        PreviewPage entry;
                        entry.source = 0;
                        entry.page = page;
                        entry.rotation = request.degrees;
                        entry.label = QStringLiteral("%1 (rotated %2 degrees)")
                                          .arg(previewPageText(page))
                                          .arg(request.degrees);
                        preview.pages.append(entry);
                    } else {
                        appendPreviewPage(preview, 0, page);
                    }
                }
                preview.summary = QStringLiteral("All %1 pages kept; %2 pages rotated %3 degrees clockwise.")
                                      .arg(*pageCount)
                                      .arg(range->count())
                                      .arg(request.degrees);
                previewReady = true;
                action = [this, request] { return filesAfter(m_operations.rotate(request), request.outputPath); };
                break;
            }
            case PageOperation::Delete: {
                DeleteRequest request{input, output, *range};
                if (const Status status = request.validate(); !status) {
                    showError(status.error());
                    return;
                }
                preview.title = QStringLiteral("Delete preview");
                preview.sources.append(previewSource(input));
                for (int page = 0; page < *pageCount; ++page) {
                    if (!range->contains(page)) {
                        appendPreviewPage(preview, 0, page);
                    }
                }
                preview.summary = QStringLiteral("%1 of %2 pages kept; %3 removed.")
                                      .arg(*pageCount - range->count())
                                      .arg(*pageCount)
                                      .arg(range->count());
                previewReady = true;
                action = [this, request] { return filesAfter(m_operations.removePages(request), request.outputPath); };
                break;
            }
            case PageOperation::Duplicate: {
                DuplicateRequest request{input, output, *range, m_duplicateCopies->value()};
                if (const Status status = request.validate(); !status) {
                    showError(status.error());
                    return;
                }
                preview.title = QStringLiteral("Duplicate preview");
                preview.sources.append(previewSource(input));
                for (int page = 0; page < *pageCount; ++page) {
                    appendPreviewPage(preview, 0, page);
                    if (range->contains(page)) {
                        for (int copy = 1; copy <= request.copies; ++copy) {
                            appendPreviewPage(preview, 0, page,
                                              QStringLiteral("copy %1").arg(copy));
                        }
                    }
                }
                preview.summary = QStringLiteral("%1 pages become %2.")
                                      .arg(*pageCount)
                                      .arg(preview.pages.size());
                previewReady = true;
                action = [this, request] { return filesAfter(m_operations.duplicate(request), request.outputPath); };
                break;
            }
            case PageOperation::Reverse: {
                ReverseRequest request{input, output, *range};
                if (const Status status = request.validate(); !status) {
                    showError(status.error());
                    return;
                }
                preview.title = QStringLiteral("Reverse preview");
                preview.sources.append(previewSource(input));
                QVector<int> order;
                order.reserve(*pageCount);
                for (int index = 0; index < *pageCount; ++index) {
                    order.append(index);
                }
                QVector<int> positions;
                for (int index = 0; index < *pageCount; ++index) {
                    if (range->contains(index)) {
                        positions.append(index);
                    }
                }
                for (int left = 0, right = positions.size() - 1; left < right; ++left, --right) {
                    std::swap(order[positions.at(left)], order[positions.at(right)]);
                }
                for (const int index : order) {
                    appendPreviewPage(preview, 0, index);
                }
                preview.summary = QStringLiteral("All %1 pages kept; %2 selected pages reversed in place.")
                                      .arg(*pageCount)
                                      .arg(range->count());
                previewReady = true;
                action = [this, request] { return filesAfter(m_operations.reverse(request), request.outputPath); };
                break;
            }
            case PageOperation::Crop: {
                const QMarginsF margins(m_cropLeft->value(), m_cropTop->value(),
                                        m_cropRight->value(), m_cropBottom->value());
                CropRequest request{input, output, *range, margins};
                if (const Status status = request.validate(); !status) {
                    showError(status.error());
                    return;
                }
                preview.title = QStringLiteral("Crop preview");
                preview.sources.append(previewSource(input));
                for (int page = 0; page < *pageCount; ++page) {
                    appendPreviewPage(preview, 0, page,
                                      range->contains(page) ? QStringLiteral("cropped") : QString());
                }
                preview.summary = QStringLiteral("All %1 pages kept; %2 cropped by left %3, top %4, right %5, bottom %6 pt.")
                                      .arg(*pageCount)
                                      .arg(range->count())
                                      .arg(margins.left(), 0, 'g', 6)
                                      .arg(margins.top(), 0, 'g', 6)
                                      .arg(margins.right(), 0, 'g', 6)
                                      .arg(margins.bottom(), 0, 'g', 6);
                previewReady = true;
                action = [this, request] { return filesAfter(m_operations.crop(request), request.outputPath); };
                break;
            }
            case PageOperation::Merge:
            case PageOperation::Split:
            case PageOperation::Reorder:
            case PageOperation::InsertBlank:
            case PageOperation::PageLabels:
                break;
            }
        }
    }

    if (!action) {
        return;
    }
    if (previewReady) {
        PagePreviewDialog dialog(preview, this);
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
    }
    startWorker([this, action = std::move(action)] {
        const Result<QStringList> result = action();
        QMetaObject::invokeMethod(this, [this, result] { finishOperation(result); },
                                  Qt::QueuedConnection);
    });
}

void PdfToolsPage::runCompression()
{
    if (m_busy) {
        return;
    }
    CompressionRequest request;
    request.inputPath = m_compressInput->text().trimmed();
    request.outputPath = m_compressOutput->text().trimmed();
    request.settings = currentCompressionSettings();
    request.ghostscriptExecutable = m_ghostscriptPath->text().trimmed();

    if (const Status status = request.validate(); !status) {
        showError(status.error());
        return;
    }
    if (const Status status = request.settings.validate(); !status) {
        showError(status.error());
        return;
    }

    PagePreviewModel preview;
    preview.title = QStringLiteral("Compression preview");
    preview.summary = request.settings.summary();
    preview.structureOnly = true;
    preview.structurePath = request.inputPath;
    preview.details << QStringLiteral("Preset: %1").arg(compressionPresetName(request.settings.preset));
    preview.details << QStringLiteral("Backend: %1").arg(compressionBackendName(request.settings.backend()));
    preview.details << QStringLiteral("Lossy: %1").arg(request.settings.isLossy()
                                                          ? QStringLiteral("yes")
                                                          : QStringLiteral("no"));
    preview.details << QStringLiteral("Metadata: %1").arg(metadataHandlingName(request.settings.metadata));
    if (request.settings.linearize) {
        preview.details << QStringLiteral("Web optimization: linearization requested. The output may be larger than the input.");
    }
    const QFileInfo inputInfo(request.inputPath);
    if (inputInfo.isFile()) {
        preview.details << QStringLiteral("File size: %1").arg(QLocale().formattedDataSize(inputInfo.size()));
    }
    PagePreviewDialog dialog(preview, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    startWorker([this, request] {
        const Result<CompressionReport> result = m_compressor.compress(request);
        QMetaObject::invokeMethod(this, [this, result] { finishCompression(result); },
                                  Qt::QueuedConnection);
    });
}

void PdfToolsPage::inspectMetadata()
{
    if (m_busy) {
        return;
    }
    PdfInspectionRequest request;
    request.path = m_metadataInput->text().trimmed();
    request.password = m_metadataPassword->text();
    if (const Status status = request.validate(); !status) {
        showError(status.error());
        return;
    }

    startWorker(
        [this, request] {
            const Result<PdfMetadataInspection> result = PdfMetadataInspector::inspect(request);
            QString language;
            if (result) {
                language = documentLanguage(result->path, request.password);
            }
            QMetaObject::invokeMethod(
                this, [this, result, language] { finishMetadataInspection(result, language); },
                Qt::QueuedConnection);
        },
        false);
}

void PdfToolsPage::saveMetadata()
{
    if (m_busy) {
        return;
    }
    PdfMetadataEditRequest request;
    request.inputPath = m_metadataInput->text().trimmed();
    request.outputPath = m_metadataOutput->text().trimmed();
    request.metadata = currentMetadata();
    request.password = m_metadataPassword->text();
    request.updateXmp = m_updateXmp->isChecked();
    if (const Status status = request.validate(); !status) {
        showError(status.error());
        return;
    }

    const int expectedPages =
        m_inspectedPath == QFileInfo(request.inputPath).absoluteFilePath()
            ? m_inspectedPageCount
            : -1;
    startWorker(
        [this, request, expectedPages] {
            PdfMetadataEditor editor;
            const Result<PdfMetadataEditReport> result = editor.edit(request);
            OutputValidation validation;
            if (result) {
                validation = validateMetadataOutput(request.outputPath, request.password,
                                                    expectedPages);
            }
            QMetaObject::invokeMethod(
                this,
                [this, result, validation] {
                    finishMetadataWrite(result, validation.ok, validation.text, false);
                },
                Qt::QueuedConnection);
        },
        false);
}

void PdfToolsPage::removeMetadata()
{
    if (m_busy) {
        return;
    }
    PdfMetadataRemovalRequest request;
    request.inputPath = m_metadataInput->text().trimmed();
    request.outputPath = m_metadataOutput->text().trimmed();
    request.password = m_metadataPassword->text();
    if (const Status status = request.validate(); !status) {
        showError(status.error());
        return;
    }

    const auto answer = QMessageBox::warning(
        this, QStringLiteral("Remove metadata"),
        metadataRemovalWarning()
            + QStringLiteral("\n\nWrite the cleaned copy to:\n") + request.outputPath,
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }

    const int expectedPages =
        m_inspectedPath == QFileInfo(request.inputPath).absoluteFilePath()
            ? m_inspectedPageCount
            : -1;
    startWorker(
        [this, request, expectedPages] {
            PdfMetadataEditor editor;
            const Result<PdfMetadataEditReport> result = editor.removeMetadata(request);
            OutputValidation validation;
            if (result) {
                validation = validateMetadataOutput(request.outputPath, request.password,
                                                    expectedPages);
            }
            QMetaObject::invokeMethod(
                this,
                [this, result, validation] {
                    finishMetadataWrite(result, validation.ok, validation.text, true);
                },
                Qt::QueuedConnection);
        },
        false);
}

void PdfToolsPage::addRedactionRegion()
{
    const QRectF rect(m_redactRect[0]->value(), m_redactRect[1]->value(),
                      m_redactRect[2]->value(), m_redactRect[3]->value());
    if (rect.width() <= 0.0 || rect.height() <= 0.0) {
        showText(QStringLiteral("The region needs a positive width and height."));
        return;
    }
    if (rect.left() < 0.0 || rect.top() < 0.0 || rect.right() > 1.0 || rect.bottom() > 1.0) {
        showText(QStringLiteral("Normalized coordinates must stay between 0 and 1."));
        return;
    }
    RedactionRegion region;
    region.page = m_redactPage->value() - 1;
    region.rect = rect;
    m_redactionRegions.append(region);
    refreshRedactionRegions();
}

void PdfToolsPage::removeRedactionRegion()
{
    const int row = m_redactRegions->currentRow();
    if (row < 0 || row >= m_redactionRegions.size()) {
        return;
    }
    m_redactionRegions.remove(row);
    refreshRedactionRegions();
}

void PdfToolsPage::refreshRedactionRegions()
{
    m_redactRegions->clear();
    for (const RedactionRegion &region : m_redactionRegions) {
        m_redactRegions->addItem(
            QStringLiteral("Page %1: x %2, y %3, width %4, height %5")
                .arg(region.page + 1)
                .arg(region.rect.x(), 0, 'f', 3)
                .arg(region.rect.y(), 0, 'f', 3)
                .arg(region.rect.width(), 0, 'f', 3)
                .arg(region.rect.height(), 0, 'f', 3));
    }
    updateSecurityControls();
}

void PdfToolsPage::updatePageLabelControls()
{
    const bool available = PdfOperations::isAvailable() && PageLabelReader::isAvailable();
    const bool enabled = available && !m_busy;
    for (QWidget *widget : {static_cast<QWidget *>(m_pageLabelStyle),
                            static_cast<QWidget *>(m_pageLabelPrefix),
                            static_cast<QWidget *>(m_pageLabelStartNumber),
                            static_cast<QWidget *>(m_pageLabelRangeStart),
                            static_cast<QWidget *>(m_pageLabelRangeStyle),
                            static_cast<QWidget *>(m_pageLabelRangePrefix),
                            static_cast<QWidget *>(m_pageLabelRangeStartNumber),
                            static_cast<QWidget *>(m_pageLabelRanges)}) {
        widget->setEnabled(enabled);
    }
    m_pageLabelAddRange->setEnabled(enabled);
    m_pageLabelRemoveRange->setEnabled(enabled && m_pageLabelRanges->currentRow() >= 0);
    if (!available) {
        m_pageLabelPreview->setText(PageLabelReader::unavailableReason());
    }
}

void PdfToolsPage::addPageLabelRange()
{
    PageLabelRange range;
    range.startPageIndex = m_pageLabelRangeStart->value() - 1;
    range.style = static_cast<PageLabelStyle>(m_pageLabelRangeStyle->currentData().toInt());
    range.prefix = m_pageLabelRangePrefix->text();
    range.startNumber = m_pageLabelRangeStartNumber->value();
    if (range.style == PageLabelStyle::None && range.prefix.isEmpty()) {
        showText(QStringLiteral("A range needs a numbering style or a prefix."));
        return;
    }
    for (const PageLabelRange &existing : m_pageLabelOverrides) {
        if (existing.startPageIndex == range.startPageIndex) {
            showText(QStringLiteral("A range already starts at page %1.")
                         .arg(range.startPageIndex + 1));
            return;
        }
    }
    m_pageLabelOverrides.append(range);
    refreshPageLabelRanges();
}

void PdfToolsPage::removePageLabelRange()
{
    const int row = m_pageLabelRanges->currentRow();
    if (row < 0 || row >= m_pageLabelOverrides.size()) {
        return;
    }
    m_pageLabelOverrides.remove(row);
    refreshPageLabelRanges();
}

void PdfToolsPage::refreshPageLabelRanges()
{
    std::sort(m_pageLabelOverrides.begin(), m_pageLabelOverrides.end(),
              [](const PageLabelRange &left, const PageLabelRange &right) {
                  return left.startPageIndex < right.startPageIndex;
              });
    m_pageLabelRanges->clear();
    for (const PageLabelRange &range : m_pageLabelOverrides) {
        m_pageLabelRanges->addItem(rangeText(range));
    }
    refreshPageLabelPreview();
    updatePageLabelControls();
}

int PdfToolsPage::pageLabelPageCount()
{
    const QString input = selectedInputs().value(0);
    if (input.isEmpty()) {
        m_pageLabelCountPath.clear();
        m_pageLabelCount = -1;
        return -1;
    }
    if (input != m_pageLabelCountPath) {
        const Result<int> count = pageCountFor(input);
        m_pageLabelCountPath = input;
        m_pageLabelCount = count ? *count : -1;
    }
    return m_pageLabelCount;
}

void PdfToolsPage::refreshPageLabelPreview()
{
    if (m_pageLabelPreview == nullptr || m_pageLabelBox == nullptr
        || !m_pageLabelBox->isVisible()) {
        return;
    }
    if (!PdfOperations::isAvailable() || !PageLabelReader::isAvailable()) {
        m_pageLabelPreview->setText(PageLabelReader::unavailableReason());
        return;
    }
    const QString input = selectedInputs().value(0);
    if (input.isEmpty()) {
        m_pageLabelPreview->setText(
            QStringLiteral("Choose an input PDF to preview the resulting labels."));
        return;
    }
    const int count = pageLabelPageCount();
    if (count < 1) {
        m_pageLabelPreview->setText(
            QStringLiteral("The page count could not be read, so the labels cannot be previewed."));
        return;
    }

    SetPageLabelsRequest request;
    request.scheme.style = static_cast<PageLabelStyle>(m_pageLabelStyle->currentData().toInt());
    request.scheme.prefix = m_pageLabelPrefix->text();
    request.scheme.startNumber = m_pageLabelStartNumber->value();
    request.overrides = m_pageLabelOverrides;

    PageLabelMapping mapping;
    mapping.pageCount = count;
    mapping.inspected = true;
    mapping.ranges = request.normalizedRanges();

    QStringList lines;
    const int shown = std::min(count, kPageLabelPreviewCount);
    for (int page = 0; page < shown; ++page) {
        lines << QStringLiteral("Page %1: %2").arg(page + 1).arg(mapping.labelForPage(page));
    }
    if (count > shown) {
        lines << QStringLiteral("... and %1 more pages.").arg(count - shown);
    }
    m_pageLabelPreview->setText(lines.join(QLatin1Char('\n')));
}

void PdfToolsPage::runEncrypt()
{
    if (m_busy) {
        return;
    }
    PdfEncryptRequest request;
    request.inputPath = m_encryptInput->text().trimmed();
    request.outputPath = m_encryptOutput->text().trimmed();
    request.userPassword = m_encryptUserPassword->text();
    request.ownerPassword = m_encryptOwnerPassword->text();
    request.permissions = currentPermissions();
    if (const Status status = request.validate(); !status) {
        showError(status.error());
        return;
    }

    m_encryptReport->setText(QStringLiteral("Encrypting..."));
    startWorker(
        [this, request] {
            const Result<PdfEncryptionReport> result = PdfEncryption::encrypt(request);
            QMetaObject::invokeMethod(
                this, [this, result] { finishEncryption(result, false); },
                Qt::QueuedConnection);
        },
        false);
}

void PdfToolsPage::runDecrypt()
{
    if (m_busy) {
        return;
    }
    PdfDecryptRequest request;
    request.inputPath = m_decryptInput->text().trimmed();
    request.outputPath = m_decryptOutput->text().trimmed();
    request.password = m_decryptPassword->text();
    if (const Status status = request.validate(); !status) {
        showError(status.error());
        return;
    }

    m_decryptReport->setText(QStringLiteral("Decrypting..."));
    startWorker(
        [this, request] {
            const Result<PdfEncryptionReport> result = PdfEncryption::decrypt(request);
            QMetaObject::invokeMethod(
                this, [this, result] { finishEncryption(result, true); },
                Qt::QueuedConnection);
        },
        false);
}

void PdfToolsPage::runRedact()
{
    if (m_busy) {
        return;
    }
    RedactionRequest request;
    request.inputPath = m_redactInput->text().trimmed();
    request.outputPath = m_redactOutput->text().trimmed();
    request.regions = m_redactionRegions;
    request.removeMetadata = m_redactRemoveMetadata->isChecked();
    if (const Status status = request.validate(); !status) {
        showError(status.error());
        return;
    }
    if (const Result<int> pageCount = pageCountFor(request.inputPath); pageCount) {
        for (const RedactionRegion &region : request.regions) {
            if (region.page >= *pageCount) {
                showText(QStringLiteral("Region page %1 does not exist; the document has %2 pages.")
                             .arg(region.page + 1)
                             .arg(*pageCount));
                return;
            }
        }
    }

    QMessageBox warning(QMessageBox::Warning, QStringLiteral("Redact permanently?"),
                        QStringLiteral(
                            "Redaction permanently removes the marked content from the output PDF. "
                            "Removed text, images and vector content cannot be recovered, and the "
                            "operation cannot be undone.\n\nInput: %1\nOutput: %2\n\n"
                            "The input file is left unchanged.")
                            .arg(request.inputPath, request.outputPath),
                        QMessageBox::NoButton, this);
    QPushButton *redactButton =
        warning.addButton(QStringLiteral("Redact"), QMessageBox::DestructiveRole);
    warning.addButton(QMessageBox::Cancel);
    warning.setDefaultButton(QMessageBox::Cancel);
    warning.exec();
    if (warning.clickedButton() != redactButton) {
        return;
    }

    m_redactReport->setText(QStringLiteral("Redacting..."));
    startWorker(
        [this, request] {
            const Result<RedactionReport> result = PdfRedactor::redact(request);
            QMetaObject::invokeMethod(
                this, [this, result] { finishRedaction(result); }, Qt::QueuedConnection);
        },
        false);
}

void PdfToolsPage::cancelCurrentWork()
{
    if (!m_busy || !m_cancelable) {
        return;
    }
    m_operations.requestCancel();
    m_compressor.requestCancel();
    m_cancelButton->setEnabled(false);
    m_report->append(QStringLiteral("Canceling..."));
}

void PdfToolsPage::startWorker(std::function<void()> work, bool cancelable)
{
    if (m_busy) {
        return;
    }
    joinWorker();
    m_operations.resetCancel();
    m_compressor.resetCancel();
    m_cancelable = cancelable;
    setBusy(true);
    m_worker = std::thread([this, work = std::move(work)] { work(); });
}

void PdfToolsPage::joinWorker()
{
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void PdfToolsPage::setBusy(bool busy)
{
    m_busy = busy;
    m_tabs->setEnabled(!busy);
    m_cancelButton->setEnabled(busy && m_cancelable);
    if (busy) {
        m_progress->setRange(0, 0);
    } else {
        m_progress->setRange(0, 1);
        m_progress->setValue(1);
    }
    updateOperationControls();
    updateCompressionControls();
    updateMetadataControls();
    updateSecurityControls();
    updateComparisonControls();
}

void PdfToolsPage::finishOperation(const Result<QStringList> &result)
{
    joinWorker();
    setBusy(false);
    if (m_pendingPageLabelReport) {
        m_pageLabelReport->setText(result ? *m_pendingPageLabelReport : QString());
        m_pendingPageLabelReport.reset();
    }
    if (!result) {
        m_preservationBox->setVisible(false);
        showError(result.error());
        return;
    }

    const QVector<OperationPreservation> reports = m_operations.lastPreservationReports();
    const bool hasLosses =
        std::any_of(reports.cbegin(), reports.cend(), [](const OperationPreservation &report) {
            return report.diff.hasUnexpectedLosses();
        });

    QStringList lines;
    lines << (hasLosses
                  ? QStringLiteral("Operation finished with preservation losses. Created:")
                  : QStringLiteral("Operation completed. Created:"));
    for (const QString &path : *result) {
        lines << QStringLiteral("- %1").arg(path);
    }
    showText(lines.join(QLatin1Char('\n')));
    showPreservationReports(reports);

    const QStringList inputs = selectedInputs();
    if (inputs.size() == 1 && result->size() == 1 && QFileInfo(result->first()).isFile()) {
        m_compareOperationInput = inputs.first();
        m_compareOperationOutput = result->first();
    } else {
        m_compareOperationInput.clear();
        m_compareOperationOutput.clear();
    }
    updateComparisonControls();
}

void PdfToolsPage::showPreservationReports(const QVector<OperationPreservation> &reports)
{
    if (reports.isEmpty()) {
        m_preservationBox->setVisible(false);
        return;
    }

    int preserved = 0;
    int changed = 0;
    int expected = 0;
    int lost = 0;
    bool checked = true;
    QStringList details;
    for (const OperationPreservation &report : reports) {
        const PreservationSummary summary = report.summary();
        preserved += summary.preserved;
        changed += summary.changed;
        expected += summary.expected;
        lost += summary.lost;
        checked = checked && summary.checked;
        if (reports.size() > 1) {
            details << QStringLiteral("%1 - %2")
                           .arg(QFileInfo(report.outputPaths.value(0)).fileName(),
                                summary.headline);
        }
        for (const PreservationFinding &finding : report.diff.findings) {
            if (finding.state != PreservationState::Preserved) {
                details << finding.summaryLine();
            }
        }
    }

    const bool hasLosses = lost > 0;
    const bool needsAttention = hasLosses || !checked;
    QString summaryText =
        QStringLiteral("Preservation: %1 preserved, %2 changed, %3 expected, %4 lost.")
            .arg(preserved)
            .arg(changed)
            .arg(expected)
            .arg(lost);
    if (!checked) {
        summaryText += QLatin1Char(' ')
            + QStringLiteral("Not every output could be inspected.");
    }
    if (hasLosses) {
        summaryText += QLatin1Char(' ')
            + QStringLiteral("Review the losses before relying on the output.");
    }
    m_preservationSummary->setText(summaryText);
    m_preservationSummary->setForegroundRole(needsAttention ? attentionRole(palette())
                                                            : QPalette::WindowText);
    QFont summaryFont = m_preservationSummary->font();
    summaryFont.setBold(needsAttention);
    m_preservationSummary->setFont(summaryFont);

    m_preservationIcon->setPixmap(needsAttention
                                      ? style()->standardIcon(QStyle::SP_MessageBoxWarning)
                                            .pixmap(16, 16)
                                      : QPixmap());
    m_preservationIcon->setVisible(needsAttention);
    m_preservationDetails->setPlainText(details.isEmpty()
                                            ? QStringLiteral("All inspected items were preserved.")
                                            : details.join(QLatin1Char('\n')));
    m_preservationToggle->setChecked(needsAttention);
    m_preservationBox->setTitle(
        hasLosses ? QStringLiteral("Preservation report - losses found")
                  : (!checked ? QStringLiteral("Preservation report - not verified")
                              : QStringLiteral("Preservation report")));
    m_preservationBox->setVisible(true);
}

void PdfToolsPage::finishCompression(const Result<CompressionReport> &result)
{
    joinWorker();
    setBusy(false);
    if (!result) {
        showError(result.error());
        return;
    }
    const CompressionReport &report = *result;
    m_sizeLabel->setText(report.sizeSummary());
    showText(report.toPlainText() + QLatin1Char('\n') + linearizationSummary(report.outputPath));
    m_compareCompressionInput = report.inputPath;
    m_compareCompressionOutput = report.outputPath;
    m_compareCompressionPreset = QStringLiteral("Preset: %1")
                                     .arg(compressionPresetName(currentCompressionSettings().preset));
    updateComparisonControls();
}

void PdfToolsPage::finishMetadataInspection(const Result<PdfMetadataInspection> &result,
                                            const QString &language)
{
    joinWorker();
    setBusy(false);
    if (!result) {
        m_metadataInspection->setText(QStringLiteral("Inspection failed."));
        showError(result.error());
        if (result.error().code == ErrorCode::PasswordRequired) {
            m_metadataPassword->setFocus();
        }
        return;
    }

    const PdfMetadataInspection &inspection = *result;
    m_inspectedPath = inspection.path;
    m_inspectedPageCount = inspection.pageCount;
    for (const PdfInfoField field : metadataFields) {
        m_metadataFields[static_cast<std::size_t>(field)]->setText(
            pdfInfoFieldValue(inspection.info, field));
    }

    QStringList lines;
    lines << inspection.summary();
    lines << QStringLiteral("Language: %1")
                 .arg(language.isEmpty() ? QStringLiteral("not reported") : language);
    if (!inspection.embeddedFileNames.isEmpty()) {
        lines << QStringLiteral("Embedded file names:");
        for (const QString &name : inspection.embeddedFileNames) {
            lines << QStringLiteral("- %1").arg(name);
        }
    }
    const QString text = lines.join(QLatin1Char('\n'));
    m_metadataInspection->setText(text);
    showText(text);
}

void PdfToolsPage::finishMetadataWrite(const Result<PdfMetadataEditReport> &report,
                                       bool validated, const QString &validationText,
                                       bool removal)
{
    joinWorker();
    setBusy(false);
    if (!report) {
        showError(report.error());
        return;
    }

    QStringList lines;
    if (validated) {
        lines << (removal ? QStringLiteral("Metadata removed; the new file was validated.")
                          : QStringLiteral("Metadata saved to a new file; it was validated."));
    } else {
        lines << (removal
                      ? QStringLiteral("Metadata was removed into a new file, but validation failed.")
                      : QStringLiteral("Metadata was written to a new file, but validation failed."));
    }
    lines << report->toPlainText();
    if (!validationText.isEmpty()) {
        lines << validationText;
    }
    showText(lines.join(QLatin1Char('\n')));
}

void PdfToolsPage::finishEncryption(const Result<PdfEncryptionReport> &report, bool decryption)
{
    joinWorker();
    setBusy(false);
    QLabel *label = decryption ? m_decryptReport : m_encryptReport;
    if (!report) {
        QString text = QStringLiteral("Error: %1").arg(report.error().message);
        if (!report.error().detail.isEmpty()) {
            text += QLatin1Char('\n') + report.error().detail;
        }
        if (report.error().code == ErrorCode::PermissionDenied) {
            text += QStringLiteral(
                "\nThe password opened the document but does not allow removing its protection. "
                "Use the owner password, or a password that grants modification permission.");
        }
        label->setText(text);
        showError(report.error());
        return;
    }

    QString text = report->toPlainText();
    if (!report->valid()) {
        text = QStringLiteral("Warning: the report did not pass every check.\n") + text;
    }
    label->setText(text);
    showText(text);
}

void PdfToolsPage::finishRedaction(const Result<RedactionReport> &report)
{
    joinWorker();
    setBusy(false);
    if (!report) {
        m_redactReport->setText(QStringLiteral("Redaction failed: %1")
                                    .arg(report.error().toString()));
        showError(report.error());
        return;
    }

    const QString summary = report->summary();
    if (report->verified) {
        m_redactReport->setText(
            QStringLiteral("Redaction completed and the output was verified.\n") + summary);
        showText(m_redactReport->text());
    } else {
        m_redactReport->setText(
            QStringLiteral("Redaction did NOT verify. The output was rejected.\n") + summary);
        showText(m_redactReport->text());
    }
}

QString PdfToolsPage::linearizationSummary(const QString &path) const
{
#ifdef AVERUNIE_HAVE_QPDF
    if (!PdfCompressor::isQpdfAvailable()) {
        return QStringLiteral("Web optimization check: qpdf is not available, so linearization was not inspected.");
    }
    try {
        QPDF pdf;
        const std::string input = path.toStdString();
        pdf.processFile(input.c_str());
        return pdf.isLinearized()
            ? QStringLiteral("Web optimization check: the output is linearized (qpdf found a /Linearized structure).")
            : QStringLiteral("Web optimization check: the output is not linearized (qpdf found no /Linearized structure).");
    } catch (const std::exception &exception) {
        return QStringLiteral("Web optimization check: qpdf could not inspect the output (%1).")
            .arg(QString::fromUtf8(exception.what()));
    }
#else
    Q_UNUSED(path);
    return QStringLiteral("Web optimization check: this build was compiled without qpdf, so linearization could not be inspected.");
#endif
}

void PdfToolsPage::showText(const QString &text)
{
    m_report->setPlainText(text);
}

void PdfToolsPage::showError(const Error &error)
{
    QString text = QStringLiteral("Error: %1").arg(error.message);
    if (!error.detail.isEmpty()) {
        text += QLatin1Char('\n') + error.detail;
    }
    m_report->setPlainText(text);
}

QStringList PdfToolsPage::selectedInputs() const
{
    QStringList inputs;
    for (int row = 0; row < m_inputList->count(); ++row) {
        inputs << m_inputList->item(row)->text();
    }
    return inputs;
}

Result<int> PdfToolsPage::pageCountFor(const QString &path) const
{
    if (PdfValidator::isQtPdfAvailable()) {
        if (const auto geometry = PdfValidator::readPageGeometry(path); geometry) {
            return static_cast<int>(geometry->size());
        }
    }
    return PdfOperations::pageCount(path);
}

PdfInfoMetadata PdfToolsPage::currentMetadata() const
{
    PdfInfoMetadata metadata;
    for (const PdfInfoField field : metadataFields) {
        setMetadataField(metadata, field,
                         m_metadataFields[static_cast<std::size_t>(field)]->text());
    }
    return metadata;
}

PdfPermissions PdfToolsPage::currentPermissions() const
{
    PdfPermissions permissions;
    permissions.print = m_permissionChecks[0]->isChecked();
    permissions.printHighQuality = permissions.print && m_permissionChecks[1]->isChecked();
    permissions.modify = m_permissionChecks[2]->isChecked();
    permissions.extract = m_permissionChecks[3]->isChecked();
    permissions.annotate = m_permissionChecks[4]->isChecked();
    permissions.assemble = m_permissionChecks[5]->isChecked();
    return permissions;
}

CompressionSettings PdfToolsPage::currentCompressionSettings() const
{
    const auto preset = static_cast<CompressionPreset>(m_presetCombo->currentData().toInt());
    CompressionSettings settings = CompressionSettings::forPreset(preset);
    settings.linearize = m_linearize->isChecked();
    settings.metadata = static_cast<MetadataHandling>(m_metadataCombo->currentData().toInt());
    if (preset == CompressionPreset::Custom) {
        settings.preset = CompressionPreset::Custom;
        settings.jpegQuality = m_jpegQuality->value();
        settings.colorImageDpi = m_colorDpi->value();
        settings.grayImageDpi = m_grayDpi->value();
        settings.monoImageDpi = m_monoDpi->value();
        settings.optimizeImages = m_optimizeImages->isChecked();
        settings.generateObjectStreams = m_objectStreams->isChecked();
        settings.recompressStreams = m_recompressStreams->isChecked();
        settings.flateCompressionLevel = m_flateLevel->value();
    }
    return settings;
}

} // namespace averunie

