#pragma once

#include <QList>
#include <QPair>
#include <QStringList>
#include <QWidget>

#include "batch/queue/BatchQueue.h"
#include "batch/scheduling/BatchScheduler.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableView;
class QTimer;

namespace averunie {

class BatchTableModel;

/// Batch workspace: queue, scheduling controls, and live per-item progress.
///
/// The page owns the queue and the scheduler but knows nothing about PDF, OCR,
/// or any other processing backend: the caller installs a processor callback.
class BatchPage : public QWidget
{
    Q_OBJECT

public:
    using Processor = BatchScheduler::Processor;

    explicit BatchPage(QWidget *parent = nullptr);
    ~BatchPage() override;

    void setProcessor(Processor processor);
    void setOperations(const QList<QPair<QString, QString>> &operations);
    void setOutputDirectory(const QString &path);
    void addFiles(const QStringList &paths);
    void addDirectory(const QString &path);

    [[nodiscard]] BatchQueue *queue() const { return m_queue; }
    [[nodiscard]] BatchScheduler *scheduler() const { return m_scheduler; }

private:
    void buildUi();
    void updateOverallProgress();
    void updateActionState();
    [[nodiscard]] QString currentOperationId() const;
    [[nodiscard]] QString outputDirectory() const;

    BatchQueue *m_queue = nullptr;
    BatchScheduler *m_scheduler = nullptr;
    BatchTableModel *m_model = nullptr;

    QTableView *m_table = nullptr;
    QComboBox *m_operationCombo = nullptr;
    QLineEdit *m_outputEdit = nullptr;
    QSpinBox *m_concurrencySpin = nullptr;
    QProgressBar *m_overallProgress = nullptr;
    QLabel *m_overallLabel = nullptr;
    QPushButton *m_startButton = nullptr;
    QPushButton *m_pauseButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_retryButton = nullptr;
    QPushButton *m_removeButton = nullptr;
    QTimer *m_progressTimer = nullptr;
};

} // namespace averunie
