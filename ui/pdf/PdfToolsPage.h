#pragma once

#include <QWidget>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>

#include "pdf/compression/CompressionSettings.h"
#include "pdf/compression/PdfCompressor.h"
#include "pdf/metadata/PdfMetadataEditor.h"
#include "pdf/metadata/PdfMetadataInspector.h"
#include "pdf/operations/PdfOperations.h"
#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/redaction/RedactionTypes.h"
#include "pdf/security/PdfEncryption.h"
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
class QToolButton;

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
    QWidget *buildMetadataTab();
    QWidget *buildSecurityTab();

    void addInputFiles();
    void removeSelectedInput();
    void browseOperationOutput();
    void browseCompressionInput();
    void browseCompressionOutput();
    void browseGhostscript();
    void browseMetadataInput();
    void browseMetadataOutput();
    void browseEncryptInput();
    void browseEncryptOutput();
    void browseDecryptInput();
    void browseDecryptOutput();
    void browseRedactInput();
    void browseRedactOutput();
    void updateOperationControls();
    void updateCompressionControls();
    void updateMetadataControls();
    void updateSecurityControls();
    void updatePageLabelControls();
    void updateSizeLabel();
    void updateComparisonControls();
    void openComparison(const QString &input, const QString &output,
                        const QString &presetLabel);

    void runPageOperation();
    void runCompression();
    void inspectMetadata();
    void saveMetadata();
    void removeMetadata();
    void runEncrypt();
    void runDecrypt();
    void runRedact();
    void addRedactionRegion();
    void removeRedactionRegion();
    void refreshRedactionRegions();
    void addPageLabelRange();
    void removePageLabelRange();
    void refreshPageLabelRanges();
    void refreshPageLabelPreview();
    [[nodiscard]] int pageLabelPageCount();
    void cancelCurrentWork();

    void startWorker(std::function<void()> work, bool cancelable = true);
    void joinWorker();
    void setBusy(bool busy);
    void finishOperation(const Result<QStringList> &result);
    void showPreservationReports(const QVector<OperationPreservation> &reports);
    void finishCompression(const Result<CompressionReport> &result);
    void finishMetadataInspection(const Result<PdfMetadataInspection> &result,
                                  const QString &language);
    void finishMetadataWrite(const Result<PdfMetadataEditReport> &report, bool validated,
                             const QString &validationText, bool removal);
    void finishEncryption(const Result<PdfEncryptionReport> &report, bool decryption);
    void finishRedaction(const Result<RedactionReport> &report);

    void showText(const QString &text);
    void showError(const Error &error);
    [[nodiscard]] QStringList selectedInputs() const;
    [[nodiscard]] Result<int> pageCountFor(const QString &path) const;
    [[nodiscard]] CompressionSettings currentCompressionSettings() const;
    [[nodiscard]] PdfInfoMetadata currentMetadata() const;
    [[nodiscard]] PdfPermissions currentPermissions() const;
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
    QPushButton *m_compareOperation = nullptr;
    QString m_compareOperationInput;
    QString m_compareOperationOutput;

    // Preservation report
    QGroupBox *m_preservationBox = nullptr;
    QLabel *m_preservationIcon = nullptr;
    QLabel *m_preservationSummary = nullptr;
    QToolButton *m_preservationToggle = nullptr;
    QTextBrowser *m_preservationDetails = nullptr;

    // Page labels
    QGroupBox *m_pageLabelBox = nullptr;
    QLineEdit *m_pageLabelPrefix = nullptr;
    QComboBox *m_pageLabelStyle = nullptr;
    QSpinBox *m_pageLabelStartNumber = nullptr;
    QSpinBox *m_pageLabelRangeStart = nullptr;
    QComboBox *m_pageLabelRangeStyle = nullptr;
    QLineEdit *m_pageLabelRangePrefix = nullptr;
    QSpinBox *m_pageLabelRangeStartNumber = nullptr;
    QPushButton *m_pageLabelAddRange = nullptr;
    QPushButton *m_pageLabelRemoveRange = nullptr;
    QListWidget *m_pageLabelRanges = nullptr;
    QLabel *m_pageLabelPreview = nullptr;
    QLabel *m_pageLabelReport = nullptr;
    QVector<PageLabelRange> m_pageLabelOverrides;
    QString m_pageLabelCountPath;
    int m_pageLabelCount = -1;
    std::shared_ptr<QString> m_pendingPageLabelReport;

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
    QPushButton *m_compareCompression = nullptr;
    QString m_compareCompressionInput;
    QString m_compareCompressionOutput;
    QString m_compareCompressionPreset;

    // Metadata
    QLineEdit *m_metadataInput = nullptr;
    QLineEdit *m_metadataPassword = nullptr;
    QLineEdit *m_metadataOutput = nullptr;
    std::array<QLineEdit *, 8> m_metadataFields{};
    QCheckBox *m_updateXmp = nullptr;
    QPushButton *m_inspectMetadata = nullptr;
    QPushButton *m_saveMetadata = nullptr;
    QPushButton *m_removeMetadata = nullptr;
    QPushButton *m_metadataOutputBrowse = nullptr;
    QLabel *m_metadataInspection = nullptr;
    QLabel *m_metadataAvailability = nullptr;
    QString m_inspectedPath;
    int m_inspectedPageCount = -1;

    // Security
    QLineEdit *m_encryptInput = nullptr;
    QLineEdit *m_encryptOutput = nullptr;
    QLineEdit *m_encryptUserPassword = nullptr;
    QLineEdit *m_encryptOwnerPassword = nullptr;
    std::array<QCheckBox *, 6> m_permissionChecks{};
    QPushButton *m_runEncrypt = nullptr;
    QLabel *m_encryptReport = nullptr;

    QLineEdit *m_decryptInput = nullptr;
    QLineEdit *m_decryptOutput = nullptr;
    QLineEdit *m_decryptPassword = nullptr;
    QPushButton *m_runDecrypt = nullptr;
    QLabel *m_decryptReport = nullptr;

    QLineEdit *m_redactInput = nullptr;
    QLineEdit *m_redactOutput = nullptr;
    QSpinBox *m_redactPage = nullptr;
    std::array<QDoubleSpinBox *, 4> m_redactRect{};
    QListWidget *m_redactRegions = nullptr;
    QPushButton *m_addRegion = nullptr;
    QPushButton *m_removeRegion = nullptr;
    QCheckBox *m_redactRemoveMetadata = nullptr;
    QPushButton *m_runRedact = nullptr;
    QLabel *m_redactReport = nullptr;
    QLabel *m_securityAvailability = nullptr;
    QVector<RedactionRegion> m_redactionRegions;

    // Shared progress and report
    QTabWidget *m_tabs = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QTextBrowser *m_report = nullptr;

    PdfOperations m_operations;
    PdfCompressor m_compressor;
    std::thread m_worker;
    bool m_busy = false;
    bool m_cancelable = true;
};

} // namespace averunie
