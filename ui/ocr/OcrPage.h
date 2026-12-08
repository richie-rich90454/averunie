#pragma once

#include <QImage>
#include <QWidget>

#include "core/domain/DocumentModel.h"
#include "processing/ocr/OcrCorrection.h"
#include "processing/ocr/OcrTypes.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;

#ifdef AVERUNIE_HAVE_QT_PDF
class QPdfDocument;
#endif

namespace averunie {

class OcrImageLabel;
class OcrWorkerThread;
class OcrPdfExportWorker;

/// OCR workspace: page image on the left, editable recognized text on the
/// right, with engine, language, mode, and preprocessing controls. Recognition
/// runs on a worker thread, so the GUI thread never blocks.
class OcrPage : public QWidget
{
    Q_OBJECT

public:
    explicit OcrPage(QWidget *parent = nullptr);
    ~OcrPage() override;

    void setDocument(const Document &document);
    void clear();

    /// True while a recognition worker is running.
    [[nodiscard]] bool isRecognitionRunning() const { return m_running; }
    /// Asks the running recognition to stop after the current page.
    void cancelRecognition();

private:
    void buildUi();
    void refreshEngineState();
    void displayPage(int pageIndex);
    void updateSummary();
    void updateRunButton();
    void setRunning(bool running);
    void startRecognition();
    void finishRecognition();
    void exportText();
    void exportSearchablePdf();
    void finishPdfExport();
    void setExporting(bool exporting);

    void ensureCorrection(int pageIndex);
    [[nodiscard]] bool hasPageCorrection(int pageIndex) const;
    void syncResultFromCorrection(int pageIndex);
    void refreshCorrectionView();
    void setActiveWord(int index, bool moveCursor);
    void updateWordActions();
    void applyWordEdit();
    void splitActiveWord();
    void mergeActiveWord();
    void deleteActiveWord();
    void toggleActiveWordReviewed();
    void goToLowConfidence(int direction);
    void beginRegionReprocess();
    void handleRegionSelected(const QRectF &region);
    void syncCorrectionFromTextEdit();
    [[nodiscard]] int wordIndexForCursor(int position) const;
    [[nodiscard]] int tokenStartPosition(int wordIndex) const;

    [[nodiscard]] QImage pageImage(int pageIndex) const;
    [[nodiscard]] OcrOptions currentOptions() const;
    [[nodiscard]] bool hasPageResult(int pageIndex) const;

    Document m_document;
    bool m_hasDocument = false;
    bool m_engineAvailable = false;
    bool m_running = false;
    bool m_exporting = false;
    bool m_updatingText = false;
    bool m_selectingRegion = false;
    int m_activePage = -1;
    int m_activeWord = -1;
    QString m_unavailableReason;
    QVector<OcrPageResult> m_results;
    QVector<QImage> m_resultImages;
    QVector<OcrCorrection> m_corrections;
    QImage m_currentImage;

    QComboBox *m_languageCombo = nullptr;
    QComboBox *m_engineCombo = nullptr;
    QComboBox *m_modeCombo = nullptr;
    QSpinBox *m_pageSpin = nullptr;
    QCheckBox *m_grayscaleCheck = nullptr;
    QCheckBox *m_thresholdCheck = nullptr;
    QCheckBox *m_deskewCheck = nullptr;
    QCheckBox *m_denoiseCheck = nullptr;
    QCheckBox *m_contrastCheck = nullptr;
    OcrImageLabel *m_preview = nullptr;
    QPlainTextEdit *m_textEdit = nullptr;
    QLineEdit *m_wordEdit = nullptr;
    QLabel *m_confidenceLabel = nullptr;
    QLabel *m_wordStatus = nullptr;
    QLabel *m_statusLabel = nullptr;
    QPushButton *m_runButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_exportButton = nullptr;
    QPushButton *m_exportPdfButton = nullptr;
    QPushButton *m_applyWordButton = nullptr;
    QPushButton *m_splitWordButton = nullptr;
    QPushButton *m_mergeWordButton = nullptr;
    QPushButton *m_deleteWordButton = nullptr;
    QPushButton *m_reviewButton = nullptr;
    QPushButton *m_reprocessButton = nullptr;
    QPushButton *m_prevLowButton = nullptr;
    QPushButton *m_nextLowButton = nullptr;
    OcrWorkerThread *m_worker = nullptr;
    OcrPdfExportWorker *m_exportWorker = nullptr;

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument *m_pdfDocument = nullptr;
#endif
};

} // namespace averunie
