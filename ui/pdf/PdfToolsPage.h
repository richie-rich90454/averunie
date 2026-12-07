#pragma once

#include <QWidget>

#include <atomic>
#include <functional>
#include <thread>

#include "pdf/compression/CompressionSettings.h"
#include "pdf/compression/PdfCompressor.h"
#include "pdf/operations/PdfOperations.h"
#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/validation/PdfValidator.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTextBrowser;

namespace averunie {

/// PDF tools workspace: page operations and compression with honest progress.
///
/// Work runs on a worker thread so the window stays responsive. The progress
/// bar is indeterminate because neither qpdf nor Ghostscript reports
/// trustworthy progress; cancel stops Ghostscript and is cooperative for
/// qpdf.
class PdfToolsPage : public QWidget
{
    Q_OBJECT

public:
    explicit PdfToolsPage(QWidget *parent = nullptr);
    ~PdfToolsPage() override;

private:
    void buildUi();
    QWidget *buildOperationsTab();
    QWidget *buildCompressionTab();

    void addInputFiles();
    void removeSelectedInput();
    void browseOperationOutput();
    void browseCompressionInput();
    void browseCompressionOutput();
    void browseGhostscript();
    void updateOperationControls();
    void updateCompressionControls();
    void updateSizeLabel();

    void runPageOperation();
    void runCompression();
    void cancelCurrentWork();

    void startWorker(std::function<void()> work);
    void joinWorker();
    void setBusy(bool busy);
    void finishOperation(const Result<QStringList> &result);
    void finishCompression(const Result<CompressionReport> &result);

    void showText(const QString &text);
    void showError(const Error &error);
    [[nodiscard]] QStringList selectedInputs() const;
    [[nodiscard]] Result<int> pageCountFor(const QString &path) const;
    [[nodiscard]] CompressionSettings currentCompressionSettings() const;
    [[nodiscard]] QString linearizationSummary(const QString &path) const;

    // Page operations
    QListWidget *m_inputList = nullptr;
    QComboBox *m_operationCombo = nullptr;
    QLabel *m_operationDescription = nullptr;
    QLabel *m_operationAvailability = nullptr;
    QLineEdit *m_outputPath = nullptr;
    QPushButton *m_browseOutput = nullptr;
    QLineEdit *m_pageRange = nullptr;
    QLineEdit *m_reorderOrder = nullptr;
    QComboBox *m_rotateDegrees = nullptr;
    QSpinBox *m_duplicateCopies = nullptr;
    QSpinBox *m_splitPagesPerFile = nullptr;
    QLineEdit *m_insertPositions = nullptr;
    QSpinBox *m_insertCount = nullptr;
    QDoubleSpinBox *m_cropLeft = nullptr;
    QDoubleSpinBox *m_cropTop = nullptr;
    QDoubleSpinBox *m_cropRight = nullptr;
    QDoubleSpinBox *m_cropBottom = nullptr;
    QPushButton *m_runOperation = nullptr;

    // Compression
    QLineEdit *m_compressInput = nullptr;
    QLineEdit *m_compressOutput = nullptr;
    QComboBox *m_presetCombo = nullptr;
    QGroupBox *m_customPanel = nullptr;
    QSpinBox *m_jpegQuality = nullptr;
    QSpinBox *m_colorDpi = nullptr;
    QSpinBox *m_grayDpi = nullptr;
    QSpinBox *m_monoDpi = nullptr;
    QCheckBox *m_optimizeImages = nullptr;
    QCheckBox *m_objectStreams = nullptr;
    QCheckBox *m_recompressStreams = nullptr;
    QCheckBox *m_linearize = nullptr;
    QLabel *m_webOptimizationStatus = nullptr;
    QComboBox *m_metadataCombo = nullptr;
    QSpinBox *m_flateLevel = nullptr;
    QLineEdit *m_ghostscriptPath = nullptr;
    QLabel *m_engineLabel = nullptr;
    QLabel *m_lossyLabel = nullptr;
    QLabel *m_compressionSummary = nullptr;
    QLabel *m_compressionAvailability = nullptr;
    QLabel *m_sizeLabel = nullptr;
    QPushButton *m_runCompression = nullptr;

    // Shared progress and report
    QTabWidget *m_tabs = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QTextBrowser *m_report = nullptr;

    PdfOperations m_operations;
    PdfCompressor m_compressor;
    std::thread m_worker;
    bool m_busy = false;
};

} // namespace averunie
