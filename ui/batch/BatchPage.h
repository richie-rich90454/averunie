#pragma once

#include <QList>
#include <QPair>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <optional>

#include "batch/operations/BatchOperationCatalog.h"
#include "batch/operations/BatchOperationProcessor.h"
#include "batch/queue/BatchQueue.h"
#include "batch/recovery/BatchRecovery.h"
#include "batch/scheduling/BatchScheduler.h"

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableView;
class QTimer;

namespace averunie {

class BatchTableModel;

/// Batch workspace: queue, scheduling controls, and live per-item progress.
///
/// The operation list comes from BatchOperationCatalog and the default
/// processor is built from it when a run starts. A caller may still install
/// its own processor (tests, embedders) and that override is used instead.
class BatchPage : public QWidget
{
    Q_OBJECT

public:
    using Processor = BatchScheduler::Processor;

    explicit BatchPage(QWidget *parent = nullptr);
    ~BatchPage() override;

    void setProcessor(Processor processor);
    /// Installs the worker used for OCR operations. It is passed into the
    /// processor options when a run starts; an empty callback disables it.
    void setWorkerOcr(BatchOperationProcessor::WorkerOcr callback);
    /// Legacy override kept for callers that supply their own operation ids.
    /// Without it the page shows the real catalog.
    void setOperations(const QList<QPair<QString, QString>> &operations);
    void setOutputDirectory(const QString &path);
    void addFiles(const QStringList &paths);
    void addDirectory(const QString &path);

    /// Writes the current queue as a BatchReport. The suffix selects the
    /// format: `.json` writes JSON, anything else writes Markdown.
    bool saveReport(const QString &path);

    [[nodiscard]] BatchQueue *queue() const { return m_queue; }
    [[nodiscard]] BatchScheduler *scheduler() const { return m_scheduler; }

private:
    void buildUi();
    void populateCatalog();
    void updateOperationDetails();
    void updateOverallProgress();
    void updateActionState();
    void updateItemDetails();
    void ensureProcessor();
    void syncLimitControls();
    [[nodiscard]] QJsonObject queueJsonWithLimits() const;
    bool applyQueueJson(const QJsonObject &object);
    [[nodiscard]] QString currentOperationId() const;
    [[nodiscard]] QString outputDirectory() const;

    // Recovery journal and banner.
    [[nodiscard]] QString journalPath() const;
    void refreshRecoveryBanner();
    void resumeRecoveredBatch();
    void reviewRecoveredBatch();
    void discardRecoveredBatch();
    void applyRecovery(bool startAfter);
    void restoreQueue(const QVector<BatchItem> &items);
    void writeJournalNow();
    void finalizeJournal();
    void syncPartialOutputs(const QString &id, const QStringList &partials);
    [[nodiscard]] Processor trackPartialOutputs(Processor processor);
    void showRecoveryReport(const RecoveryReport &report);
    [[nodiscard]] QString recoveryReportMarkdown(const RecoveryReport &report) const;
    [[nodiscard]] QJsonObject recoveryReportJson(const RecoveryReport &report) const;

    BatchQueue *m_queue = nullptr;
    BatchScheduler *m_scheduler = nullptr;
    BatchTableModel *m_model = nullptr;

    QVector<BatchOperation> m_operations;
    bool m_processorOverride = false;
    BatchOperationProcessor::WorkerOcr m_workerOcr;

    QFrame *m_recoveryBanner = nullptr;
    QLabel *m_recoveryLabel = nullptr;
    QPushButton *m_resumeButton = nullptr;
    QPushButton *m_reviewButton = nullptr;
    QPushButton *m_discardButton = nullptr;

    QString m_journalPath;
    bool m_journalActive = false;
    std::optional<RecoveryReport> m_lastRecovery;

    QTableView *m_table = nullptr;
    QComboBox *m_operationCombo = nullptr;
    QLabel *m_operationInfoLabel = nullptr;
    QLineEdit *m_outputEdit = nullptr;
    QSpinBox *m_concurrencySpin = nullptr;
    QSpinBox *m_memorySpin = nullptr;
    QSpinBox *m_dpiSpin = nullptr;
    QSpinBox *m_timeoutSpin = nullptr;
    QProgressBar *m_overallProgress = nullptr;
    QLabel *m_overallLabel = nullptr;
    QPlainTextEdit *m_detailsView = nullptr;
    QPushButton *m_startButton = nullptr;
    QPushButton *m_pauseButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_retryButton = nullptr;
    QPushButton *m_removeButton = nullptr;
    QPushButton *m_saveReportButton = nullptr;
    QPushButton *m_saveQueueButton = nullptr;
    QPushButton *m_loadQueueButton = nullptr;
    QTimer *m_progressTimer = nullptr;
};

} // namespace averunie
