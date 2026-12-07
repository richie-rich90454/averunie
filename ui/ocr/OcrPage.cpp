#include "OcrPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStringList>
#include <QSplitter>
#include <QTextCursor>
#include <QThread>
#include <QVBoxLayout>

#include <atomic>
#include <cmath>
#include <functional>
#include <utility>

#include "processing/ocr/OcrEngine.h"
#include "processing/ocr/SearchablePdfWriter.h"

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

namespace averunie {

/// Page image with word overlays. Confidence colors are derived from the
/// widget palette, so they stay readable in light, dark and high-contrast
/// themes. When selection is enabled it turns into a rubber-band region picker.
class OcrImageLabel : public QLabel
{
public:
    explicit OcrImageLabel(QWidget *parent = nullptr) : QLabel(parent)
    {
        setMouseTracking(true);
    }

    void setWords(const QVector<OcrCorrectedWord> &words)
    {
        m_words = words;
        update();
    }

    void setActiveWord(int index)
    {
        if (m_activeWord == index) {
            return;
        }
        m_activeWord = index;
        update();
    }

    void setSelectionEnabled(bool enabled)
    {
        m_selectionEnabled = enabled;
        m_dragging = false;
        setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
        update();
    }

    std::function<void(const QRectF &)> onRegionSelected;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QLabel::paintEvent(event);
        const QRect area = displayedPixmapRect();
        if (area.isEmpty()) {
            return;
        }

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        for (int i = 0; i < m_words.size(); ++i) {
            const OcrCorrectedWord &word = m_words[i];
            if (word.boundingBox.isNull()) {
                continue;
            }
            const QRectF rect(area.x() + word.boundingBox.x() * area.width(),
                              area.y() + word.boundingBox.y() * area.height(),
                              word.boundingBox.width() * area.width(),
                              word.boundingBox.height() * area.height());
            if (rect.isEmpty()) {
                continue;
            }
            const bool active = i == m_activeWord;
            const QColor color = active ? palette().color(QPalette::Highlight)
                                       : confidenceColor(word.confidence);
            QColor fill = color;
            fill.setAlpha(active ? 80 : 36);
            painter.fillRect(rect, fill);
            QPen pen(color, active ? 2.0 : 1.0);
            if (word.reviewed) {
                pen.setStyle(Qt::DashLine);
            }
            painter.setPen(pen);
            painter.drawRect(rect);
        }

        if (m_dragging) {
            const QRect rubber = QRect(m_dragStart, m_dragEnd).normalized();
            const QColor color = palette().color(QPalette::Highlight);
            painter.setPen(QPen(color, 1.0, Qt::DashLine));
            QColor fill = color;
            fill.setAlpha(40);
            painter.fillRect(rubber, fill);
            painter.drawRect(rubber);
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (m_selectionEnabled && event->button() == Qt::LeftButton) {
            m_dragging = true;
            m_dragStart = event->position().toPoint();
            m_dragEnd = m_dragStart;
            update();
            return;
        }
        QLabel::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (m_dragging) {
            m_dragEnd = event->position().toPoint();
            update();
            return;
        }
        QLabel::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (m_dragging && event->button() == Qt::LeftButton) {
            m_dragging = false;
            const QRect rubber = QRect(m_dragStart, event->position().toPoint()).normalized();
            update();

            const QRect area = displayedPixmapRect();
            const QRect clipped = rubber.intersected(area);
            if (!area.isEmpty() && clipped.width() >= 4 && clipped.height() >= 4) {
                const QRectF normalized(
                    static_cast<double>(clipped.x() - area.x()) / area.width(),
                    static_cast<double>(clipped.y() - area.y()) / area.height(),
                    static_cast<double>(clipped.width()) / area.width(),
                    static_cast<double>(clipped.height()) / area.height());
                if (onRegionSelected) {
                    onRegionSelected(normalized);
                }
            }
            return;
        }
        QLabel::mouseReleaseEvent(event);
    }

private:
    [[nodiscard]] QRect displayedPixmapRect() const
    {
        const QPixmap pixmap = this->pixmap();
        if (pixmap.isNull()) {
            return {};
        }
        const QRect content = contentsRect();
        const QSize size = pixmap.deviceIndependentSize().toSize();
        const int x = content.x() + (content.width() - size.width()) / 2;
        const int y = content.y() + (content.height() - size.height()) / 2;
        return QRect(QPoint(x, y), size);
    }

    [[nodiscard]] QColor confidenceColor(double confidence) const
    {
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        if (confidence >= 0.8) {
            return dark ? QColor(110, 200, 130) : QColor(40, 130, 70);
        }
        if (confidence >= 0.5) {
            return dark ? QColor(230, 190, 90) : QColor(170, 120, 20);
        }
        return dark ? QColor(240, 120, 110) : QColor(180, 60, 50);
    }

    QVector<OcrCorrectedWord> m_words;
    int m_activeWord = -1;
    bool m_selectionEnabled = false;
    bool m_dragging = false;
    QPoint m_dragStart;
    QPoint m_dragEnd;
};

/// Runs one recognition request off the GUI thread. QThread keeps the worker
/// simple: no signals are needed from it, only its stored outcome.
class OcrWorkerThread : public QThread
{
public:
    OcrWorkerThread(QImage image, OcrOptions options, QRectF region = {},
                    QObject *parent = nullptr)
        : QThread(parent), m_image(std::move(image)), m_options(std::move(options)),
          m_region(std::move(region))
    {
        m_regionMode = m_region.width() > 0.0 && m_region.height() > 0.0;
    }

    void requestCancel() { m_cancel.store(true, std::memory_order_relaxed); }

    [[nodiscard]] bool succeeded() const { return m_succeeded; }
    [[nodiscard]] bool wasCancelled() const { return m_cancelled; }
    [[nodiscard]] OcrPageResult result() const { return m_result; }
    [[nodiscard]] QString errorMessage() const { return m_error; }
    [[nodiscard]] bool isRegionReprocess() const { return m_regionMode; }
    [[nodiscard]] QRectF region() const { return m_region; }

protected:
    void run() override
    {
        if (m_cancel.load(std::memory_order_relaxed)) {
            m_cancelled = true;
            return;
        }

        QImage input = m_image;
        if (m_regionMode && !input.isNull()) {
            const int left = qBound(0, static_cast<int>(std::floor(m_region.left()
                                                                  * input.width())),
                                    input.width() - 1);
            const int top = qBound(0, static_cast<int>(std::floor(m_region.top()
                                                                 * input.height())),
                                   input.height() - 1);
            const int right = qBound(left + 1,
                                     static_cast<int>(std::ceil(m_region.right()
                                                               * input.width())),
                                     input.width());
            const int bottom = qBound(top + 1,
                                      static_cast<int>(std::ceil(m_region.bottom()
                                                                * input.height())),
                                      input.height());
            input = input.copy(QRect(left, top, right - left, bottom - top));
        }

        OcrEngine engine;
        auto outcome = engine.recognize(input, m_options);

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
    QRectF m_region;
    bool m_regionMode = false;
    std::atomic_bool m_cancel{false};
    OcrPageResult m_result;
    QString m_error;
    bool m_succeeded = false;
    bool m_cancelled = false;
};

/// Writes one searchable PDF off the GUI thread. The writer validates the file
/// it produced, so the stored outcome carries both warnings and validation.
class OcrPdfExportWorker : public QThread
{
public:
    OcrPdfExportWorker(QString outputPath, QImage image, OcrPageResult page,
                       SearchablePdfWriter::Options options, QObject *parent = nullptr)
        : QThread(parent), m_outputPath(std::move(outputPath)), m_image(std::move(image)),
          m_page(std::move(page)), m_options(std::move(options))
    {
    }

    [[nodiscard]] Result<SearchablePdfResult> outcome() const { return m_outcome; }

protected:
    void run() override
    {
        m_outcome = SearchablePdfWriter::write(m_outputPath, m_image, m_page, m_options);
    }

private:
    QString m_outputPath;
    QImage m_image;
    OcrPageResult m_page;
    SearchablePdfWriter::Options m_options;
    Result<SearchablePdfResult> m_outcome;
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
    if (m_exportWorker != nullptr) {
        m_exportWorker->wait();
        delete m_exportWorker;
        m_exportWorker = nullptr;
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
    m_preview = new OcrImageLabel(previewScroll);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setWordWrap(true);
    m_preview->setText(QStringLiteral("Open a document to preview its pages."));
    m_preview->onRegionSelected = [this](const QRectF &region) {
        handleRegionSelected(region);
    };
    previewScroll->setWidget(m_preview);

    auto *textPanel = new QWidget(splitter);
    auto *textLayout = new QVBoxLayout(textPanel);
    textLayout->setContentsMargins(0, 0, 0, 0);
    textLayout->setSpacing(6);
    m_textEdit = new QPlainTextEdit(textPanel);
    m_textEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_textEdit->setPlaceholderText(
        QStringLiteral("Recognized text appears here and can be corrected before export."));

    auto *wordRow = new QHBoxLayout();
    m_wordEdit = new QLineEdit(textPanel);
    m_wordEdit->setPlaceholderText(QStringLiteral("Selected word"));
    m_wordEdit->setAccessibleName(QStringLiteral("Selected word"));
    m_applyWordButton = new QPushButton(QStringLiteral("Apply"), textPanel);
    m_splitWordButton = new QPushButton(QStringLiteral("Split"), textPanel);
    m_mergeWordButton = new QPushButton(QStringLiteral("Merge"), textPanel);
    m_deleteWordButton = new QPushButton(QStringLiteral("Delete"), textPanel);
    m_reviewButton = new QPushButton(QStringLiteral("Reviewed"), textPanel);
    m_reviewButton->setCheckable(true);
    wordRow->addWidget(m_wordEdit, 1);
    wordRow->addWidget(m_applyWordButton);
    wordRow->addWidget(m_splitWordButton);
    wordRow->addWidget(m_mergeWordButton);
    wordRow->addWidget(m_deleteWordButton);
    wordRow->addWidget(m_reviewButton);

    auto *navRow = new QHBoxLayout();
    m_wordStatus = new QLabel(textPanel);
    m_wordStatus->setObjectName(QStringLiteral("subtle"));
    m_wordStatus->setWordWrap(true);
    m_prevLowButton = new QPushButton(QStringLiteral("Previous low confidence"), textPanel);
    m_nextLowButton = new QPushButton(QStringLiteral("Next low confidence"), textPanel);
    m_reprocessButton = new QPushButton(QStringLiteral("Reprocess region"), textPanel);
    navRow->addWidget(m_wordStatus, 1);
    navRow->addWidget(m_prevLowButton);
    navRow->addWidget(m_nextLowButton);
    navRow->addWidget(m_reprocessButton);

    m_confidenceLabel = new QLabel(QStringLiteral("No OCR result for this page."), textPanel);
    m_confidenceLabel->setObjectName(QStringLiteral("subtle"));
    m_confidenceLabel->setWordWrap(true);
    textLayout->addWidget(m_textEdit, 1);
    textLayout->addLayout(wordRow);
    textLayout->addLayout(navRow);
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
    m_exportPdfButton = new QPushButton(QStringLiteral("Export searchable PDF\u2026"), this);
    m_exportPdfButton->setAccessibleName(QStringLiteral("Export searchable PDF"));
    m_cancelButton = new QPushButton(QStringLiteral("Cancel"), this);
    m_runButton = new QPushButton(QStringLiteral("Run OCR"), this);
    m_runButton->setObjectName(QStringLiteral("primaryButton"));
    m_cancelButton->setEnabled(false);
    m_exportButton->setEnabled(false);
    m_exportPdfButton->setEnabled(false);
    footer->addWidget(m_statusLabel, 1);
    footer->addWidget(m_exportPdfButton);
    footer->addWidget(m_exportButton);
    footer->addWidget(m_cancelButton);
    footer->addWidget(m_runButton);
    layout->addLayout(footer);

    connect(m_runButton, &QPushButton::clicked, this, &OcrPage::startRecognition);
    connect(m_cancelButton, &QPushButton::clicked, this, &OcrPage::cancelRecognition);
    connect(m_exportButton, &QPushButton::clicked, this, &OcrPage::exportText);
    connect(m_exportPdfButton, &QPushButton::clicked, this, &OcrPage::exportSearchablePdf);
    connect(m_pageSpin, &QSpinBox::valueChanged, this,
            [this](int value) { displayPage(value - 1); });
    connect(m_textEdit, &QPlainTextEdit::textChanged, this, [this] {
        syncCorrectionFromTextEdit();
        m_exportButton->setEnabled(!m_textEdit->toPlainText().isEmpty());
    });
    connect(m_textEdit, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        setActiveWord(wordIndexForCursor(m_textEdit->textCursor().position()), false);
    });
    connect(m_wordEdit, &QLineEdit::returnPressed, this, &OcrPage::applyWordEdit);
    connect(m_applyWordButton, &QPushButton::clicked, this, &OcrPage::applyWordEdit);
    connect(m_splitWordButton, &QPushButton::clicked, this, &OcrPage::splitActiveWord);
    connect(m_mergeWordButton, &QPushButton::clicked, this, &OcrPage::mergeActiveWord);
    connect(m_deleteWordButton, &QPushButton::clicked, this, &OcrPage::deleteActiveWord);
    connect(m_reviewButton, &QPushButton::clicked, this, &OcrPage::toggleActiveWordReviewed);
    connect(m_prevLowButton, &QPushButton::clicked, this,
            [this] { goToLowConfidence(-1); });
    connect(m_nextLowButton, &QPushButton::clicked, this,
            [this] { goToLowConfidence(1); });
    connect(m_reprocessButton, &QPushButton::clicked, this, &OcrPage::beginRegionReprocess);

    auto *nextShortcut = new QShortcut(QKeySequence(QStringLiteral("Alt+Down")), this);
    connect(nextShortcut, &QShortcut::activated, this, [this] { goToLowConfidence(1); });
    auto *previousShortcut = new QShortcut(QKeySequence(QStringLiteral("Alt+Up")), this);
    connect(previousShortcut, &QShortcut::activated, this,
            [this] { goToLowConfidence(-1); });

    updateWordActions();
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
    updateWordActions();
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
    if (m_exportWorker != nullptr) {
        m_exportWorker->wait();
        delete m_exportWorker;
        m_exportWorker = nullptr;
        setExporting(false);
    }

    m_document = document;
    m_hasDocument = true;
    m_activePage = -1;
    m_activeWord = -1;
    m_currentImage = {};
    m_results.clear();
    m_results.resize(qMax(0, document.pageCount()));
    m_resultImages.clear();
    m_resultImages.resize(qMax(0, document.pageCount()));
    m_corrections.clear();
    m_corrections.resize(qMax(0, document.pageCount()));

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
        m_preview->setWords({});
        m_activeWord = -1;
        m_wordEdit->clear();
        m_confidenceLabel->setText(QStringLiteral("No OCR result for this page."));
        updateWordActions();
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
    if (m_exportWorker != nullptr) {
        m_exportWorker->wait();
        delete m_exportWorker;
        m_exportWorker = nullptr;
    }
#ifdef AVERUNIE_HAVE_QT_PDF
    delete m_pdfDocument;
    m_pdfDocument = nullptr;
#endif
    m_document = {};
    m_hasDocument = false;
    m_activePage = -1;
    m_activeWord = -1;
    m_results.clear();
    m_resultImages.clear();
    m_corrections.clear();
    m_currentImage = {};
    m_selectingRegion = false;
    m_preview->setSelectionEnabled(false);
    setExporting(false);
    m_preview->setPixmap(QPixmap());
    m_preview->setText(QStringLiteral("Open a document to preview its pages."));
    m_preview->setWords({});
    m_textEdit->clear();
    m_wordEdit->clear();
    m_confidenceLabel->setText(QStringLiteral("No OCR result for this page."));
    m_wordStatus->clear();
    m_pageSpin->setMaximum(1);
    m_pageSpin->setValue(1);
    m_pageSpin->setEnabled(false);
    updateWordActions();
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
        if (hasPageCorrection(m_activePage) && !m_updatingText) {
            syncCorrectionFromTextEdit();
        } else {
            m_results[m_activePage].text = m_textEdit->toPlainText();
        }
    }

    m_activePage = pageIndex;
    m_activeWord = -1;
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

    if (hasPageResult(pageIndex)) {
        ensureCorrection(pageIndex);
    }

    {
        const QSignalBlocker blocker(m_textEdit);
        if (hasPageResult(pageIndex)) {
            m_textEdit->setPlainText(m_results[pageIndex].text);
        } else {
            m_textEdit->clear();
        }
        m_textEdit->moveCursor(QTextCursor::Start);
    }

    if (hasPageCorrection(pageIndex)) {
        m_preview->setWords(m_corrections[pageIndex].words());
    } else {
        m_preview->setWords({});
    }
    m_preview->setActiveWord(-1);
    m_wordEdit->clear();

    updateSummary();
    updateRunButton();
    updateWordActions();
}

void OcrPage::updateSummary()
{
    if (hasPageResult(m_activePage)) {
        const OcrPageResult &result = m_results[m_activePage];
        QString summary =
            QStringLiteral("Mean confidence %1% \u00b7 %2 lines \u00b7 %3 words \u00b7 %4")
                .arg(QString::number(result.meanConfidence * 100.0, 'f', 1))
                .arg(result.lines.size())
                .arg(result.words.size())
                .arg(result.engineName);
        if (hasPageCorrection(m_activePage)) {
            const OcrCorrection &correction = m_corrections[m_activePage];
            int reviewed = 0;
            for (const OcrCorrectedWord &word : correction.words()) {
                if (word.reviewed) {
                    ++reviewed;
                }
            }
            summary += QStringLiteral(" \u00b7 %1 low confidence \u00b7 %2/%3 reviewed")
                           .arg(correction.lowConfidenceWordIndices().size())
                           .arg(reviewed)
                           .arg(correction.words().size());
        }
        m_confidenceLabel->setText(summary);
    } else {
        m_confidenceLabel->setText(QStringLiteral("No OCR result for this page."));
    }
    m_exportButton->setEnabled(!m_textEdit->toPlainText().isEmpty());
}

void OcrPage::updateRunButton()
{
    const bool idle = !m_running && !m_exporting;
    const bool canRun = m_engineAvailable && m_hasDocument && idle
        && m_activePage >= 0 && !m_currentImage.isNull();
    m_runButton->setEnabled(canRun);
    m_cancelButton->setEnabled(m_running);

    const bool canExportPdf = m_engineAvailable && idle && hasPageResult(m_activePage)
        && m_activePage >= 0 && m_activePage < m_resultImages.size()
        && !m_resultImages[m_activePage].isNull();
    m_exportPdfButton->setEnabled(canExportPdf);
}

void OcrPage::setRunning(bool running)
{
    m_running = running;

    const bool controlsEnabled = !running && !m_exporting && m_engineAvailable;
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
    if (running) {
        m_selectingRegion = false;
        m_preview->setSelectionEnabled(false);
    }

    updateRunButton();
    updateWordActions();
}

void OcrPage::startRecognition()
{
    if (m_running || m_exporting || !m_engineAvailable || m_currentImage.isNull()
        || m_activePage < 0) {
        return;
    }

    m_worker = new OcrWorkerThread(m_currentImage, currentOptions(), {}, this);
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
    const bool regionMode = m_worker->isRegionReprocess();
    if (m_worker->wasCancelled()) {
        m_statusLabel->setText(QStringLiteral("OCR cancelled."));
    } else if (m_worker->succeeded()) {
        if (regionMode) {
            if (hasPageCorrection(page)) {
                const int added = m_corrections[page].applyRegionResult(
                    m_worker->region(), m_worker->result());
                refreshCorrectionView();
                m_statusLabel->setText(
                    added > 0
                        ? QStringLiteral("Reprocessed region on page %1: %2 word(s).")
                              .arg(page + 1)
                              .arg(added)
                        : QStringLiteral("No text was recognized in the selected region; "
                                         "existing text was kept."));
            }
        } else if (page >= 0 && page < m_results.size()) {
            m_results[page] = m_worker->result();
            if (page < m_resultImages.size()) {
                m_resultImages[page] = m_currentImage;
            }
            if (page < m_corrections.size()) {
                m_corrections[page] = OcrCorrection(m_results[page]);
            }
            if (page == m_activePage) {
                m_activeWord = -1;
                const QSignalBlocker blocker(m_textEdit);
                m_textEdit->setPlainText(m_results[page].text);
                if (hasPageCorrection(page)) {
                    m_preview->setWords(m_corrections[page].words());
                }
                m_preview->setActiveWord(-1);
                m_wordEdit->clear();
                updateSummary();
            }
            m_statusLabel->setText(
                QStringLiteral("OCR finished on page %1.").arg(page + 1));
        }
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

void OcrPage::exportSearchablePdf()
{
    if (m_running || m_exporting || !m_engineAvailable || m_activePage < 0
        || !hasPageResult(m_activePage) || m_activePage >= m_resultImages.size()
        || m_resultImages[m_activePage].isNull()) {
        return;
    }

    QString baseName = m_document.displayName;
    if (baseName.isEmpty()) {
        baseName = QFileInfo(m_document.sourcePath).completeBaseName();
    }
    if (baseName.isEmpty()) {
        baseName = QStringLiteral("ocr");
    }
    const QString suggested = QStringLiteral("%1-page-%2-searchable.pdf")
                                  .arg(baseName)
                                  .arg(m_activePage + 1);

    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export searchable PDF"), suggested,
        QStringLiteral("PDF files (*.pdf);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }

    const QString targetPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const QString sourcePath =
        QDir::cleanPath(QFileInfo(m_document.sourcePath).absoluteFilePath());
#ifdef Q_OS_WIN
    const bool sameAsSource = targetPath.compare(sourcePath, Qt::CaseInsensitive) == 0;
#else
    const bool sameAsSource = targetPath == sourcePath;
#endif
    if (!m_document.sourcePath.isEmpty() && sameAsSource) {
        QMessageBox::warning(this, QStringLiteral("Choose another file"),
                             QStringLiteral("The searchable PDF cannot overwrite the source "
                                            "document."));
        return;
    }

    SearchablePdfWriter::Options options;
    options.title = QStringLiteral("%1 page %2").arg(baseName).arg(m_activePage + 1);

    m_exportWorker = new OcrPdfExportWorker(path, m_resultImages[m_activePage],
                                           m_results[m_activePage], options, this);
    connect(m_exportWorker, &QThread::finished, this, &OcrPage::finishPdfExport);

    setExporting(true);
    m_statusLabel->setText(
        QStringLiteral("Exporting searchable PDF for page %1\u2026").arg(m_activePage + 1));
    m_exportWorker->start();
}

void OcrPage::finishPdfExport()
{
    if (m_exportWorker == nullptr) {
        return;
    }
    m_exportWorker->wait();

    const Result<SearchablePdfResult> outcome = m_exportWorker->outcome();
    m_exportWorker->deleteLater();
    m_exportWorker = nullptr;
    setExporting(false);

    if (!outcome) {
        m_statusLabel->setText(outcome.error().toString());
        QMessageBox::warning(this, QStringLiteral("Searchable PDF export failed"),
                             outcome.error().toString());
        return;
    }

    const SearchablePdfResult &result = *outcome;
    QStringList details;
    for (const SearchablePdfWarning &warning : result.warnings) {
        QString label;
        switch (warning.code) {
        case SearchablePdfWarningCode::UnmappedText:
            label = QStringLiteral("Unmapped text");
            break;
        case SearchablePdfWarningCode::UnicodeFontUnavailable:
            label = QStringLiteral("Unicode font unavailable");
            break;
        case SearchablePdfWarningCode::ValidationFailed:
            label = QStringLiteral("Validation failed");
            break;
        case SearchablePdfWarningCode::ValidationSkipped:
            label = QStringLiteral("Validation skipped");
            break;
        }
        QString line = label + QStringLiteral(": ") + warning.message;
        if (!warning.detail.isEmpty()) {
            line += QStringLiteral(" (") + warning.detail + QLatin1Char(')');
        }
        details.append(line);
    }
    if (result.validation.performed && result.validation.opened) {
        if (!result.validation.pageCountMatches) {
            details.append(QStringLiteral("Validation: expected 1 page but the PDF has %1.")
                               .arg(result.validation.actualPageCount));
        }
        if (!result.validation.textExtractionMatches) {
            details.append(QStringLiteral("Validation: extracted text did not contain: %1")
                               .arg(result.validation.missingSamples.join(
                                   QStringLiteral(", "))));
        }
    }
    if (result.placedWords == 0) {
        details.append(QStringLiteral(
            "No words were placed, so the PDF has no searchable text layer."));
    }

    QString summary = QStringLiteral("Exported searchable PDF to %1: %2 word(s) placed")
                          .arg(QFileInfo(result.path).fileName())
                          .arg(result.placedWords);
    if (result.unmappedWords > 0) {
        summary += QStringLiteral(", %1 skipped").arg(result.unmappedWords);
    }
    summary += QLatin1Char('.');
    m_statusLabel->setText(summary);

    if (!details.isEmpty()) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("Searchable PDF exported with warnings"));
        box.setText(summary);
        box.setInformativeText(
            QStringLiteral("Some content could not be represented. Review the details for "
                           "each warning."));
        box.setDetailedText(details.join(QLatin1Char('\n')));
        box.setStandardButtons(QMessageBox::Ok);
        box.exec();
    }
}

void OcrPage::setExporting(bool exporting)
{
    m_exporting = exporting;
    updateRunButton();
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

void OcrPage::ensureCorrection(int pageIndex)
{
    if (pageIndex < 0 || pageIndex >= m_corrections.size()) {
        return;
    }
    if (!m_corrections[pageIndex].hasOriginal() && hasPageResult(pageIndex)) {
        m_corrections[pageIndex] = OcrCorrection(m_results[pageIndex]);
    }
}

bool OcrPage::hasPageCorrection(int pageIndex) const
{
    return pageIndex >= 0 && pageIndex < m_corrections.size()
        && m_corrections[pageIndex].hasOriginal();
}

void OcrPage::syncResultFromCorrection(int pageIndex)
{
    if (!hasPageCorrection(pageIndex) || pageIndex >= m_results.size()) {
        return;
    }
    const OcrCorrection &correction = m_corrections[pageIndex];
    OcrPageResult &result = m_results[pageIndex];
    result.words.clear();
    double confidenceSum = 0.0;
    for (const OcrCorrectedWord &word : correction.words()) {
        OcrWord converted;
        converted.text = word.text;
        converted.boundingBox = word.boundingBox;
        converted.confidence = word.confidence;
        result.words.append(converted);
        confidenceSum += word.confidence;
    }
    result.text = correction.text();
    result.meanConfidence = result.words.isEmpty()
        ? 0.0
        : confidenceSum / static_cast<double>(result.words.size());
}

void OcrPage::refreshCorrectionView()
{
    const int page = m_activePage;
    if (!hasPageCorrection(page)) {
        updateWordActions();
        return;
    }

    const OcrCorrection &correction = m_corrections[page];
    syncResultFromCorrection(page);

    if (m_activeWord >= correction.words().size()) {
        m_activeWord = static_cast<int>(correction.words().size()) - 1;
    }

    m_updatingText = true;
    {
        const QSignalBlocker blocker(m_textEdit);
        m_textEdit->setPlainText(correction.text());
        if (m_activeWord >= 0) {
            QTextCursor cursor = m_textEdit->textCursor();
            cursor.setPosition(tokenStartPosition(m_activeWord));
            m_textEdit->setTextCursor(cursor);
        } else {
            m_textEdit->moveCursor(QTextCursor::Start);
        }
    }
    m_updatingText = false;

    m_preview->setWords(correction.words());
    m_preview->setActiveWord(m_activeWord);
    m_wordEdit->setText(m_activeWord >= 0 ? correction.words()[m_activeWord].text : QString());

    updateSummary();
    updateWordActions();
}

void OcrPage::setActiveWord(int index, bool moveCursor)
{
    if (!hasPageCorrection(m_activePage)) {
        return;
    }
    const int count = static_cast<int>(m_corrections[m_activePage].words().size());
    if (index >= count) {
        index = count - 1;
    }
    if (index < 0) {
        index = -1;
    }
    if (m_activeWord == index && !moveCursor) {
        return;
    }

    m_activeWord = index;
    m_preview->setActiveWord(index);
    if (index >= 0) {
        m_wordEdit->setText(m_corrections[m_activePage].words()[index].text);
        if (moveCursor) {
            const QSignalBlocker blocker(m_textEdit);
            QTextCursor cursor = m_textEdit->textCursor();
            cursor.setPosition(tokenStartPosition(index));
            m_textEdit->setTextCursor(cursor);
        }
    } else {
        m_wordEdit->clear();
    }
    updateWordActions();
}

void OcrPage::updateWordActions()
{
    const bool hasCorrection = hasPageCorrection(m_activePage);
    const bool idle = !m_running && !m_exporting;
    const bool hasWords = hasCorrection && !m_corrections[m_activePage].words().isEmpty();
    const bool wordSelected = hasWords && m_activeWord >= 0
        && m_activeWord < m_corrections[m_activePage].words().size();

    m_wordEdit->setEnabled(wordSelected && idle);
    m_applyWordButton->setEnabled(wordSelected && idle);
    m_splitWordButton->setEnabled(wordSelected && idle);
    m_mergeWordButton->setEnabled(wordSelected && idle
        && m_activeWord + 1 < m_corrections[m_activePage].words().size());
    m_deleteWordButton->setEnabled(wordSelected && idle);
    m_reviewButton->setEnabled(wordSelected && idle);
    m_reviewButton->setChecked(
        wordSelected && m_corrections[m_activePage].words()[m_activeWord].reviewed);

    const QVector<int> low = hasCorrection
        ? m_corrections[m_activePage].lowConfidenceWordIndices()
        : QVector<int>();
    m_prevLowButton->setEnabled(hasCorrection && idle && !low.isEmpty());
    m_nextLowButton->setEnabled(hasCorrection && idle && !low.isEmpty());
    m_reprocessButton->setEnabled(
        hasCorrection && idle && m_engineAvailable && !m_currentImage.isNull());

    if (wordSelected) {
        const OcrCorrectedWord &word = m_corrections[m_activePage].words()[m_activeWord];
        m_wordStatus->setText(
            QStringLiteral("Word %1 of %2 \u00b7 confidence %3% \u00b7 %4")
                .arg(m_activeWord + 1)
                .arg(m_corrections[m_activePage].words().size())
                .arg(QString::number(word.confidence * 100.0, 'f', 0))
                .arg(word.reviewed ? QStringLiteral("reviewed")
                                   : QStringLiteral("not reviewed")));
    } else if (hasCorrection) {
        m_wordStatus->setText(
            QStringLiteral("Place the cursor in the text to select a word."));
    } else {
        m_wordStatus->clear();
    }
}

void OcrPage::applyWordEdit()
{
    if (!hasPageCorrection(m_activePage) || m_activeWord < 0) {
        return;
    }
    syncCorrectionFromTextEdit();
    m_corrections[m_activePage].replaceWord(m_activeWord, m_wordEdit->text());
    refreshCorrectionView();
}

void OcrPage::splitActiveWord()
{
    if (!hasPageCorrection(m_activePage) || m_activeWord < 0) {
        return;
    }
    syncCorrectionFromTextEdit();
    if (m_activeWord < 0
        || m_activeWord >= m_corrections[m_activePage].words().size()) {
        return;
    }
    const QString word = m_corrections[m_activePage].words()[m_activeWord].text;
    int offset = m_wordEdit->cursorPosition();
    if (offset <= 0 || offset >= word.size()) {
        offset = word.size() / 2;
    }
    if (!m_corrections[m_activePage].splitWord(m_activeWord, offset)) {
        m_statusLabel->setText(
            QStringLiteral("This word cannot be split at that position."));
        return;
    }
    refreshCorrectionView();
}

void OcrPage::mergeActiveWord()
{
    if (!hasPageCorrection(m_activePage) || m_activeWord < 0) {
        return;
    }
    syncCorrectionFromTextEdit();
    m_corrections[m_activePage].mergeWithNext(m_activeWord);
    refreshCorrectionView();
}

void OcrPage::deleteActiveWord()
{
    if (!hasPageCorrection(m_activePage) || m_activeWord < 0) {
        return;
    }
    syncCorrectionFromTextEdit();
    m_corrections[m_activePage].deleteWord(m_activeWord);
    if (m_activeWord >= m_corrections[m_activePage].words().size()) {
        m_activeWord = static_cast<int>(m_corrections[m_activePage].words().size()) - 1;
    }
    refreshCorrectionView();
}

void OcrPage::toggleActiveWordReviewed()
{
    if (!hasPageCorrection(m_activePage) || m_activeWord < 0) {
        return;
    }
    const bool reviewed =
        m_corrections[m_activePage].words()[m_activeWord].reviewed;
    m_corrections[m_activePage].setReviewed(m_activeWord, !reviewed);
    refreshCorrectionView();
}

void OcrPage::goToLowConfidence(int direction)
{
    if (!hasPageCorrection(m_activePage)) {
        return;
    }
    const QVector<int> low = m_corrections[m_activePage].lowConfidenceWordIndices();
    if (low.isEmpty()) {
        m_statusLabel->setText(
            QStringLiteral("No low-confidence words on this page."));
        return;
    }

    int target = direction >= 0 ? low.first() : low.last();
    if (direction >= 0) {
        for (int index : low) {
            if (index > m_activeWord) {
                target = index;
                break;
            }
        }
    } else {
        for (int i = low.size() - 1; i >= 0; --i) {
            if (low[i] < m_activeWord) {
                target = low[i];
                break;
            }
        }
    }
    setActiveWord(target, true);
    m_textEdit->setFocus();
}

void OcrPage::beginRegionReprocess()
{
    if (!m_reprocessButton->isEnabled()) {
        return;
    }
    m_selectingRegion = true;
    m_preview->setSelectionEnabled(true);
    m_statusLabel->setText(
        QStringLiteral("Drag a rectangle over the page image to run OCR on it again."));
}

void OcrPage::handleRegionSelected(const QRectF &region)
{
    m_selectingRegion = false;
    m_preview->setSelectionEnabled(false);
    if (m_running || m_exporting || !m_engineAvailable
        || !hasPageCorrection(m_activePage)) {
        return;
    }
    syncCorrectionFromTextEdit();

    m_worker = new OcrWorkerThread(m_currentImage, currentOptions(), region, this);
    connect(m_worker, &QThread::finished, this, &OcrPage::finishRecognition);

    setRunning(true);
    m_statusLabel->setText(
        QStringLiteral("Reprocessing the selected region on page %1\u2026")
            .arg(m_activePage + 1));
    m_worker->start();
}

void OcrPage::syncCorrectionFromTextEdit()
{
    if (m_updatingText || !hasPageCorrection(m_activePage)) {
        return;
    }
    OcrCorrection &correction = m_corrections[m_activePage];
    const QString text = m_textEdit->toPlainText();
    if (text == correction.text()) {
        return;
    }
    correction.setText(text);
    syncResultFromCorrection(m_activePage);
    m_preview->setWords(correction.words());
    if (m_activeWord >= correction.words().size()) {
        m_activeWord = static_cast<int>(correction.words().size()) - 1;
    }
    m_preview->setActiveWord(m_activeWord);
    updateSummary();
}

int OcrPage::wordIndexForCursor(int position) const
{
    const QString text = m_textEdit->toPlainText();
    int index = 0;
    int i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i].isSpace()) {
            ++i;
        }
        const int start = i;
        while (i < text.size() && !text[i].isSpace()) {
            ++i;
        }
        if (i > start) {
            if (position >= start && position <= i) {
                return index;
            }
            ++index;
        }
    }
    return index > 0 ? index - 1 : -1;
}

int OcrPage::tokenStartPosition(int wordIndex) const
{
    const QString text = m_textEdit->toPlainText();
    int index = 0;
    int i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i].isSpace()) {
            ++i;
        }
        const int start = i;
        while (i < text.size() && !text[i].isSpace()) {
            ++i;
        }
        if (i > start) {
            if (index == wordIndex) {
                return start;
            }
            ++index;
        }
    }
    return text.size();
}

} // namespace averunie
