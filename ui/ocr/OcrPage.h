#pragma once

#include <QImage>
#include <QWidget>

#include "core/domain/DocumentModel.h"
#include "processing/ocr/OcrTypes.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;

#ifdef AVERUNIE_HAVE_QT_PDF
class QPdfDocument;
#endif

namespace averunie {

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

private:
    void buildUi();
    void refreshEngineState();
    void displayPage(int pageIndex);
    void updateSummary();
    void updateRunButton();
    void setRunning(bool running);
    void startRecognition();
    void cancelRecognition();
    void finishRecognition();
    void exportText();
    void exportSearchablePdf();
    void finishPdfExport();
    void setExporting(bool exporting);

    [[nodiscard]] QImage pageImage(int pageIndex) const;
    [[nodiscard]] OcrOptions currentOptions() const;
    [[nodiscard]] bool hasPageResult(int pageIndex) const;

    Document m_document;
    bool m_hasDocument = false;
    bool m_engineAvailable = false;
    bool m_running = false;
    bool m_exporting = false;
    int m_activePage = -1;
    QString m_unavailableReason;
    QVector<OcrPageResult> m_results;
    QVector<QImage> m_resultImages;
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
    QLabel *m_preview = nullptr;
    QPlainTextEdit *m_textEdit = nullptr;
    QLabel *m_confidenceLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    QPushButton *m_runButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_exportButton = nullptr;
    QPushButton *m_exportPdfButton = nullptr;
    OcrWorkerThread *m_worker = nullptr;
    OcrPdfExportWorker *m_exportWorker = nullptr;

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument *m_pdfDocument = nullptr;
#endif
};

} // namespace averunie
