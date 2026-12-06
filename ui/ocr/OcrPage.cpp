#include "OcrPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QThread>
#include <QVBoxLayout>

#include <atomic>
#include <utility>

#include "processing/ocr/OcrEngine.h"

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

namespace averunie {

/// Runs one recognition request off the GUI thread. QThread keeps the worker
/// simple: no signals are needed from it, only its stored outcome.
class OcrWorkerThread : public QThread
{
public:
    OcrWorkerThread(QImage image, OcrOptions options, QObject *parent = nullptr)
        : QThread(parent), m_image(std::move(image)), m_options(std::move(options))
    {
    }

    void requestCancel() { m_cancel.store(true, std::memory_order_relaxed); }

    [[nodiscard]] bool succeeded() const { return m_succeeded; }
    [[nodiscard]] bool wasCancelled() const { return m_cancelled; }
    [[nodiscard]] OcrPageResult result() const { return m_result; }
    [[nodiscard]] QString errorMessage() const { return m_error; }

protected:
    void run() override
    {
        if (m_cancel.load(std::memory_order_relaxed)) {
            m_cancelled = true;
            return;
        }

        OcrEngine engine;
        auto outcome = engine.recognize(m_image, m_options);

        if (m_cancel.load(std::memory_order_relaxed)) {
            m_cancelled = true;
            return;
        }
        if (outcome) {
            m_result = std::move(*outcome);
            m_succeeded = true;
        } else {
            m_error = outcome.error().toString();
        }
    }

private:
    QImage m_image;
    OcrOptions m_options;
    std::atomic_bool m_cancel{false};
    OcrPageResult m_result;
    QString m_error;
    bool m_succeeded = false;
    bool m_cancelled = false;
};

OcrPage::OcrPage(QWidget *parent) : QWidget(parent)
{
    buildUi();
    refreshEngineState();
}

OcrPage::~OcrPage()
{
    if (m_worker != nullptr) {
        m_worker->requestCancel();
        m_worker->wait();
        delete m_worker;
        m_worker = nullptr;
    }
}

void OcrPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(10);

    auto *title = new QLabel(QStringLiteral("OCR"), this);
    title->setObjectName(QStringLiteral("pageTitle"));
    auto *subtitle = new QLabel(
        QStringLiteral("Recognize text from page images locally. Review and correct the "
                       "result before saving."),
        this);
    subtitle->setObjectName(QStringLiteral("subtle"));
    subtitle->setWordWrap(true);
    layout->addWidget(title);
    layout->addWidget(subtitle);

    auto *controls = new QGroupBox(QStringLiteral("Recognition"), this);
    auto *grid = new QGridLayout(controls);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(8);

    m_languageCombo = new QComboBox(controls);
    const struct
    {
        const char *code;
        const char *label;
    } languages[] = {
        {"eng", "English"},
        {"chi_sim", "Simplified Chinese"},
        {"chi_tra", "Traditional Chinese"},
        {"spa", "Spanish"},
        {"fra", "French"},
        {"deu", "German"},
        {"jpn", "Japanese"},
        {"kor", "Korean"},
    };
    for (const auto &language : languages) {
        m_languageCombo->addItem(QString::fromUtf8(language.label),
                                 QString::fromUtf8(language.code));
    }

    m_engineCombo = new QComboBox(controls);

    m_modeCombo = new QComboBox(controls);
    m_modeCombo->addItem(QStringLiteral("Fast"), static_cast<int>(OcrMode::Fast));
    m_modeCombo->addItem(QStringLiteral("Balanced"), static_cast<int>(OcrMode::Balanced));
    m_modeCombo->addItem(QStringLiteral("Accuracy"), static_cast<int>(OcrMode::Accuracy));
    m_modeCombo->setCurrentIndex(1);

    m_pageSpin = new QSpinBox(controls);
    m_pageSpin->setMinimum(1);
    m_pageSpin->setMaximum(1);
    m_pageSpin->setPrefix(QStringLiteral("Page "));
    m_pageSpin->setEnabled(false);

    grid->addWidget(new QLabel(QStringLiteral("Language"), controls), 0, 0);
    grid->addWidget(m_languageCombo, 0, 1);
    grid->addWidget(new QLabel(QStringLiteral("Engine"), controls), 0, 2);
    grid->addWidget(m_engineCombo, 0, 3);
    grid->addWidget(new QLabel(QStringLiteral("Mode"), controls), 0, 4);
    grid->addWidget(m_modeCombo, 0, 5);
    grid->addWidget(m_pageSpin, 0, 6);
    grid->setColumnStretch(7, 1);

    auto *preprocessBox = new QGroupBox(QStringLiteral("Preprocessing"), controls);
    auto *preprocessLayout = new QHBoxLayout(preprocessBox);
    m_grayscaleCheck = new QCheckBox(QStringLiteral("Grayscale"), preprocessBox);
    m_thresholdCheck = new QCheckBox(QStringLiteral("Threshold"), preprocessBox);
    m_deskewCheck = new QCheckBox(QStringLiteral("Deskew"), preprocessBox);
    m_denoiseCheck = new QCheckBox(QStringLiteral("Denoise"), preprocessBox);
    m_contrastCheck = new QCheckBox(QStringLiteral("Contrast stretch"), preprocessBox);
    m_grayscaleCheck->setChecked(true);
    m_thresholdCheck->setChecked(true);
    m_deskewCheck->setChecked(true);
    m_contrastCheck->setChecked(true);
    preprocessLayout->addWidget(m_grayscaleCheck);
    preprocessLayout->addWidget(m_thresholdCheck);
    preprocessLayout->addWidget(m_deskewCheck);
    preprocessLayout->addWidget(m_denoiseCheck);
    preprocessLayout->addWidget(m_contrastCheck);
    preprocessLayout->addStretch(1);
    grid->addWidget(preprocessBox, 1, 0, 1, 7);

    layout->addWidget(controls);

    auto *splitter = new QSplitter(Qt::Horizontal, this);

    auto *previewScroll = new QScrollArea(splitter);
    previewScroll->setWidgetResizable(true);
    previewScroll->setFrameShape(QFrame::NoFrame);
    m_preview = new QLabel(previewScroll);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setWordWrap(true);
    m_preview->setText(QStringLiteral("Open a document to preview its pages."));
    previewScroll->setWidget(m_preview);

    auto *textPanel = new QWidget(splitter);
    auto *textLayout = new QVBoxLayout(textPanel);
    textLayout->setContentsMargins(0, 0, 0, 0);
    textLayout->setSpacing(6);
    m_textEdit = new QPlainTextEdit(textPanel);
    m_textEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_textEdit->setPlaceholderText(
        QStringLiteral("Recognized text appears here and can be corrected before export."));
    m_confidenceLabel = new QLabel(QStringLiteral("No OCR result for this page."), textPanel);
    m_confidenceLabel->setObjectName(QStringLiteral("subtle"));
    m_confidenceLabel->setWordWrap(true);
    textLayout->addWidget(m_textEdit, 1);
    textLayout->addWidget(m_confidenceLabel);

    splitter->addWidget(previewScroll);
    splitter->addWidget(textPanel);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({480, 480});
    layout->addWidget(splitter, 1);

    auto *footer = new QHBoxLayout();
    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("subtle"));
    m_statusLabel->setWordWrap(true);
    m_exportButton = new QPushButton(QStringLiteral("Save text\u2026"), this);
    m_cancelButton = new QPushButton(QStringLiteral("Cancel"), this);
    m_runButton = new QPushButton(QStringLiteral("Run OCR"), this);
    m_runButton->setObjectName(QStringLiteral("primaryButton"));
    m_cancelButton->setEnabled(false);
    m_exportButton->setEnabled(false);
    footer->addWidget(m_statusLabel, 1);
    footer->addWidget(m_exportButton);
    footer->addWidget(m_cancelButton);
    footer->addWidget(m_runButton);
    layout->addLayout(footer);

    connect(m_runButton, &QPushButton::clicked, this, &OcrPage::startRecognition);
    connect(m_cancelButton, &QPushButton::clicked, this, &OcrPage::cancelRecognition);
    connect(m_exportButton, &QPushButton::clicked, this, &OcrPage::exportText);
    connect(m_pageSpin, &QSpinBox::valueChanged, this,
            [this](int value) { displayPage(value - 1); });
    connect(m_textEdit, &QPlainTextEdit::textChanged, this, [this] {
        m_exportButton->setEnabled(!m_textEdit->toPlainText().isEmpty());
    });
}

void OcrPage::refreshEngineState()
{
    OcrEngine engine;
    m_engineAvailable = engine.isAvailable();
    m_unavailableReason = engine.unavailableReason();

    {
        const QSignalBlocker blocker(m_engineCombo);
        m_engineCombo->clear();
        m_engineCombo->addItem(QStringLiteral("Automatic"),
                              static_cast<int>(OcrEngineKind::Automatic));
        if (engine.isAvailable(OcrEngineKind::Tesseract)) {
            m_engineCombo->addItem(QStringLiteral("Tesseract"),
                                  static_cast<int>(OcrEngineKind::Tesseract));
        }
        if (engine.isAvailable(OcrEngineKind::Onnx)) {
            m_engineCombo->addItem(QStringLiteral("ONNX Runtime"),
                                  static_cast<int>(OcrEngineKind::Onnx));
        }
    }

    m_languageCombo->setEnabled(m_engineAvailable);
    m_engineCombo->setEnabled(m_engineAvailable);
    m_modeCombo->setEnabled(m_engineAvailable);
    m_grayscaleCheck->setEnabled(m_engineAvailable);
    m_thresholdCheck->setEnabled(m_engineAvailable);
    m_deskewCheck->setEnabled(m_engineAvailable);
    m_denoiseCheck->setEnabled(m_engineAvailable);
    m_contrastCheck->setEnabled(m_engineAvailable);

    if (!m_engineAvailable) {
        m_statusLabel->setText(m_unavailableReason);
        m_textEdit->setPlaceholderText(m_unavailableReason);
    } else {
        m_statusLabel->clear();
        m_textEdit->setPlaceholderText(
            QStringLiteral("Recognized text appears here and can be corrected before export."));
    }
    updateRunButton();
}

void OcrPage::setDocument(const Document &document)
{
    if (m_worker != nullptr) {
        // A running QThread must be joined before it is destroyed.
        m_worker->requestCancel();
        m_worker->wait();
        delete m_worker;
        m_worker = nullptr;
        setRunning(false);
    }

    m_document = document;
    m_hasDocument = true;
    m_activePage = -1;
    m_currentImage = {};
    m_results.clear();
    m_results.resize(qMax(0, document.pageCount()));

#ifdef AVERUNIE_HAVE_QT_PDF
    delete m_pdfDocument;
    m_pdfDocument = nullptr;
    if (document.format == QStringLiteral("pdf")) {
        m_pdfDocument = new QPdfDocument(this);
        m_pdfDocument->load(document.sourcePath);
    }
#endif

    {
        const QSignalBlocker blocker(m_pageSpin);
        m_pageSpin->setMaximum(qMax(1, document.pageCount()));
        m_pageSpin->setValue(1);
    }
    m_pageSpin->setEnabled(document.pageCount() > 1);

    refreshEngineState();

    if (document.pageCount() > 0) {
        displayPage(0);
    } else {
        m_preview->setPixmap(QPixmap());
        m_preview->setText(QStringLiteral("This document has no pages."));
        m_textEdit->clear();
        m_confidenceLabel->setText(QStringLiteral("No OCR result for this page."));
        updateRunButton();
    }
}

void OcrPage::clear()
{
    if (m_worker != nullptr) {
        m_worker->requestCancel();
        m_worker->wait();
        delete m_worker;
        m_worker = nullptr;
    }
#ifdef AVERUNIE_HAVE_QT_PDF
    delete m_pdfDocument;
    m_pdfDocument = nullptr;
#endif
    m_document = {};
    m_hasDocument = false;
    m_activePage = -1;
    m_results.clear();
    m_currentImage = {};
    m_preview->setPixmap(QPixmap());
    m_preview->setText(QStringLiteral("Open a document to preview its pages."));
    m_textEdit->clear();
    m_confidenceLabel->setText(QStringLiteral("No OCR result for this page."));
    m_pageSpin->setMaximum(1);
    m_pageSpin->setValue(1);
    m_pageSpin->setEnabled(false);
    setRunning(false);
}

void OcrPage::displayPage(int pageIndex)
{
    if (!m_hasDocument || pageIndex < 0 || pageIndex >= m_document.pageCount()) {
        return;
    }

    // Keep corrections the user made before navigating away.
    if (m_activePage >= 0 && m_activePage < m_results.size()
        && !m_results[m_activePage].engineName.isEmpty()) {
        m_results[m_activePage].text = m_textEdit->toPlainText();
    }

    m_activePage = pageIndex;
    {
        const QSignalBlocker blocker(m_pageSpin);
        m_pageSpin->setValue(pageIndex + 1);
    }

    m_currentImage = pageImage(pageIndex);
    if (m_currentImage.isNull()) {
        m_preview->setPixmap(QPixmap());
        m_preview->setText(QStringLiteral("No page image is available for this document."));
    } else {
        const QSize limit(720, 900);
        const QPixmap pixmap = QPixmap::fromImage(
            m_currentImage.scaled(limit, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        m_preview->setPixmap(pixmap);
        m_preview->setText(QString());
    }

    {
        const QSignalBlocker blocker(m_textEdit);
        if (hasPageResult(pageIndex)) {
            m_textEdit->setPlainText(m_results[pageIndex].text);
        } else {
            m_textEdit->clear();
        }
    }

    updateSummary();
    updateRunButton();
}

void OcrPage::updateSummary()
{
    if (hasPageResult(m_activePage)) {
        const OcrPageResult &result = m_results[m_activePage];
        m_confidenceLabel->setText(
            QStringLiteral("Mean confidence %1% \u00b7 %2 lines \u00b7 %3 words \u00b7 %4")
                .arg(QString::number(result.meanConfidence * 100.0, 'f', 1))
                .arg(result.lines.size())
                .arg(result.words.size())
                .arg(result.engineName));
    } else {
        m_confidenceLabel->setText(QStringLiteral("No OCR result for this page."));
    }
    m_exportButton->setEnabled(!m_textEdit->toPlainText().isEmpty());
}

void OcrPage::updateRunButton()
{
    const bool canRun = m_engineAvailable && m_hasDocument && !m_running
        && m_activePage >= 0 && !m_currentImage.isNull();
    m_runButton->setEnabled(canRun);
    m_cancelButton->setEnabled(m_running);
}

void OcrPage::setRunning(bool running)
{
    m_running = running;

    const bool controlsEnabled = !running && m_engineAvailable;
    m_languageCombo->setEnabled(controlsEnabled);
    m_engineCombo->setEnabled(controlsEnabled);
    m_modeCombo->setEnabled(controlsEnabled);
    m_grayscaleCheck->setEnabled(controlsEnabled);
    m_thresholdCheck->setEnabled(controlsEnabled);
    m_deskewCheck->setEnabled(controlsEnabled);
    m_denoiseCheck->setEnabled(controlsEnabled);
    m_contrastCheck->setEnabled(controlsEnabled);
    m_pageSpin->setEnabled(!running && m_hasDocument && m_document.pageCount() > 1);
    m_textEdit->setReadOnly(running);

    updateRunButton();
}

void OcrPage::startRecognition()
{
    if (m_running || !m_engineAvailable || m_currentImage.isNull() || m_activePage < 0) {
        return;
    }

    m_worker = new OcrWorkerThread(m_currentImage, currentOptions(), this);
    connect(m_worker, &QThread::finished, this, &OcrPage::finishRecognition);

    setRunning(true);
    m_statusLabel->setText(
        QStringLiteral("Running OCR on page %1\u2026").arg(m_activePage + 1));
    m_worker->start();
}

void OcrPage::cancelRecognition()
{
    if (m_worker == nullptr || !m_running) {
        return;
    }
    m_worker->requestCancel();
    m_cancelButton->setEnabled(false);
    m_statusLabel->setText(
        QStringLiteral("Cancelling after the current page finishes\u2026"));
}

void OcrPage::finishRecognition()
{
    if (m_worker == nullptr) {
        return;
    }
    m_worker->wait();

    const int page = m_activePage;
    if (m_worker->wasCancelled()) {
        m_statusLabel->setText(QStringLiteral("OCR cancelled."));
    } else if (m_worker->succeeded()) {
        if (page >= 0 && page < m_results.size()) {
            m_results[page] = m_worker->result();
            if (page == m_activePage) {
                const QSignalBlocker blocker(m_textEdit);
                m_textEdit->setPlainText(m_results[page].text);
                updateSummary();
            }
        }
        m_statusLabel->setText(
            QStringLiteral("OCR finished on page %1.").arg(page + 1));
    } else {
        m_statusLabel->setText(m_worker->errorMessage());
    }

    m_worker->deleteLater();
    m_worker = nullptr;
    setRunning(false);
}

void OcrPage::exportText()
{
    const QString text = m_textEdit->toPlainText();
    if (text.isEmpty()) {
        return;
    }

    QString baseName = m_document.displayName;
    if (baseName.isEmpty()) {
        baseName = QFileInfo(m_document.sourcePath).completeBaseName();
    }
    if (baseName.isEmpty()) {
        baseName = QStringLiteral("ocr");
    }
    const QString suggested =
        QStringLiteral("%1-page-%2.txt").arg(baseName).arg(qMax(1, m_activePage + 1));

    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save recognized text"), suggested,
        QStringLiteral("Text files (*.txt);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, QStringLiteral("Save failed"), file.errorString());
        return;
    }
    file.write(text.toUtf8());
    if (!file.commit()) {
        QMessageBox::warning(this, QStringLiteral("Save failed"), file.errorString());
        return;
    }
    m_statusLabel->setText(
        QStringLiteral("Saved text to %1.").arg(QFileInfo(path).fileName()));
}

QImage OcrPage::pageImage(int pageIndex) const
{
    if (!m_hasDocument || pageIndex < 0 || pageIndex >= m_document.pageCount()) {
        return {};
    }

#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_document.format == QStringLiteral("pdf") && m_pdfDocument != nullptr) {
        const QSizeF points = m_pdfDocument->pagePointSize(pageIndex);
        if (!points.isEmpty()) {
            constexpr double pointsToPixels = 150.0 / 72.0;
            const QSize target(
                qBound(1, static_cast<int>(points.width() * pointsToPixels), 4000),
                qBound(1, static_cast<int>(points.height() * pointsToPixels), 4000));
            const QImage rendered = m_pdfDocument->render(pageIndex, target);
            if (!rendered.isNull()) {
                return rendered;
            }
        }
        return {};
    }
#endif

    const QString suffix = QFileInfo(m_document.sourcePath).suffix().toLower();
    if (suffix == QStringLiteral("png") || suffix == QStringLiteral("jpg")
        || suffix == QStringLiteral("jpeg") || suffix == QStringLiteral("tif")
        || suffix == QStringLiteral("tiff") || suffix == QStringLiteral("bmp")
        || suffix == QStringLiteral("webp")) {
        QImageReader reader(m_document.sourcePath);
        reader.setAutoTransform(true);
        if (pageIndex > 0 && pageIndex < reader.imageCount()) {
            (void)reader.jumpToImage(pageIndex);
        }
        const QImage image = reader.read();
        if (!image.isNull()) {
            return image;
        }
    }

    if (pageIndex < m_document.pages.size()) {
        for (const Block &block : m_document.pages[pageIndex].blocks) {
            if (block.type == BlockType::Image && !block.image.sourceReference.isEmpty()) {
                const QImage image(block.image.sourceReference);
                if (!image.isNull()) {
                    return image;
                }
            }
        }
    }
    return {};
}

OcrOptions OcrPage::currentOptions() const
{
    OcrOptions options;
    options.language = m_languageCombo->currentData().toString();
    options.mode = static_cast<OcrMode>(m_modeCombo->currentData().toInt());
    options.engine = static_cast<OcrEngineKind>(m_engineCombo->currentData().toInt());
    options.preprocessGrayscale = m_grayscaleCheck->isChecked();
    options.preprocessThreshold = m_thresholdCheck->isChecked();
    options.preprocessAdaptiveThreshold = true;
    options.preprocessDeskew = m_deskewCheck->isChecked();
    options.preprocessDenoise = m_denoiseCheck->isChecked();
    options.preprocessContrast = m_contrastCheck->isChecked();
    options.maxDimension = 4000;
    return options;
}

bool OcrPage::hasPageResult(int pageIndex) const
{
    return pageIndex >= 0 && pageIndex < m_results.size()
        && !m_results[pageIndex].engineName.isEmpty();
}

} // namespace averunie
