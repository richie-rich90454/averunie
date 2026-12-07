#include "PdfToolsPage.h"

#include "PagePreviewDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMap>
#include <QMetaObject>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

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

} // namespace

PdfToolsPage::PdfToolsPage(QWidget *parent) : QWidget(parent)
{
    buildUi();
    updateOperationControls();
    updateCompressionControls();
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
                                          PageOperation::Reverse, PageOperation::Crop}) {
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

    m_operationAvailability = new QLabel(tab);
    m_operationAvailability->setWordWrap(true);
    m_operationAvailability->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(m_operationAvailability);

    m_runOperation = new QPushButton(QStringLiteral("Run operation"), tab);
    layout->addWidget(m_runOperation, 0, Qt::AlignRight);
    layout->addStretch(1);

    connect(addButton, &QPushButton::clicked, this, &PdfToolsPage::addInputFiles);
    connect(removeButton, &QPushButton::clicked, this, &PdfToolsPage::removeSelectedInput);
    connect(m_browseOutput, &QPushButton::clicked, this, &PdfToolsPage::browseOperationOutput);
    connect(m_operationCombo, &QComboBox::currentIndexChanged, this, &PdfToolsPage::updateOperationControls);
    connect(m_runOperation, &QPushButton::clicked, this, &PdfToolsPage::runPageOperation);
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
    layout->addWidget(m_runCompression, 0, Qt::AlignRight);
    layout->addStretch(1);

    connect(inputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseCompressionInput);
    connect(outputBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseCompressionOutput);
    connect(ghostscriptBrowse, &QPushButton::clicked, this, &PdfToolsPage::browseGhostscript);
    connect(m_presetCombo, &QComboBox::currentIndexChanged, this, &PdfToolsPage::updateCompressionControls);
    connect(m_runCompression, &QPushButton::clicked, this, &PdfToolsPage::runCompression);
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
        return;
    }
    for (const QString &file : files) {
        m_inputList->addItem(file);
    }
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

void PdfToolsPage::runPageOperation()
{
    if (m_busy) {
        return;
    }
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

void PdfToolsPage::cancelCurrentWork()
{
    if (!m_busy) {
        return;
    }
    m_operations.requestCancel();
    m_compressor.requestCancel();
    m_cancelButton->setEnabled(false);
    m_report->append(QStringLiteral("Canceling..."));
}

void PdfToolsPage::startWorker(std::function<void()> work)
{
    if (m_busy) {
        return;
    }
    joinWorker();
    m_operations.resetCancel();
    m_compressor.resetCancel();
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
    m_cancelButton->setEnabled(busy);
    if (busy) {
        m_progress->setRange(0, 0);
    } else {
        m_progress->setRange(0, 1);
        m_progress->setValue(1);
    }
    updateOperationControls();
    updateCompressionControls();
}

void PdfToolsPage::finishOperation(const Result<QStringList> &result)
{
    joinWorker();
    setBusy(false);
    if (!result) {
        showError(result.error());
        return;
    }
    QStringList lines;
    lines << QStringLiteral("Operation completed. Created:");
    for (const QString &path : *result) {
        lines << QStringLiteral("- %1").arg(path);
    }
    showText(lines.join(QLatin1Char('\n')));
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
