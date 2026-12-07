#include "BatchPage.h"

#include <QAbstractTableModel>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>

namespace averunie {

class BatchTableModel : public QAbstractTableModel
{
public:
    enum Column
    {
        FileColumn,
        FormatColumn,
        OperationColumn,
        ProgressColumn,
        StatusColumn,
        OutputColumn,
        DetailsColumn,
        ColumnCount
    };

    explicit BatchTableModel(BatchQueue *queue, QObject *parent = nullptr)
        : QAbstractTableModel(parent), m_queue(queue)
    {
        const auto reset = [this] {
            beginResetModel();
            endResetModel();
        };
        connect(queue, &BatchQueue::itemAdded, this, [reset](const QString &, int) { reset(); });
        connect(queue, &BatchQueue::itemRemoved, this, [reset](const QString &, int) { reset(); });
        connect(queue, &BatchQueue::queueReset, this, reset);
        connect(queue, &BatchQueue::itemUpdated, this, [this](const QString &id) {
            const int row = m_queue->indexOf(id);
            if (row >= 0) {
                emit dataChanged(index(row, 0), index(row, ColumnCount - 1));
            }
        });
    }

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : m_queue->count();
    }

    [[nodiscard]] int columnCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : ColumnCount;
    }

    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= m_queue->count()) {
            return {};
        }
        const BatchItem &item = m_queue->items().at(index.row());
        const QString details =
            item.errorMessage.isEmpty() ? item.validationSummary : item.errorMessage;

        if (role == Qt::DisplayRole) {
            switch (index.column()) {
            case FileColumn:
                return QFileInfo(item.inputPath).fileName();
            case FormatColumn: {
                const QString suffix = QFileInfo(item.inputPath).suffix();
                return suffix.isEmpty() ? QStringLiteral("Unknown") : suffix.toUpper();
            }
            case OperationColumn:
                return item.operationId;
            case ProgressColumn:
                return QStringLiteral("%1%").arg(item.progress);
            case StatusColumn:
                return batchStatusToString(item.status);
            case OutputColumn:
                return item.outputPath;
            case DetailsColumn:
                return details;
            default:
                break;
            }
        } else if (role == Qt::ToolTipRole) {
            if (index.column() == FileColumn) {
                return item.inputPath;
            }
            if (index.column() == OutputColumn) {
                return item.outputPath;
            }
            if (index.column() == DetailsColumn) {
                return details;
            }
        } else if (role == Qt::TextAlignmentRole && index.column() == ProgressColumn) {
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        }
        return {};
    }

    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                     int role) const override
    {
        if (role != Qt::DisplayRole || orientation != Qt::Horizontal) {
            return {};
        }
        switch (section) {
        case FileColumn:
            return tr("File");
        case FormatColumn:
            return tr("Format");
        case OperationColumn:
            return tr("Operation");
        case ProgressColumn:
            return tr("Progress");
        case StatusColumn:
            return tr("Status");
        case OutputColumn:
            return tr("Output");
        case DetailsColumn:
            return tr("Details");
        default:
            return {};
        }
    }

private:
    BatchQueue *m_queue = nullptr;
};

BatchPage::BatchPage(QWidget *parent) : QWidget(parent)
{
    m_queue = new BatchQueue(this);
    m_scheduler = new BatchScheduler(m_queue, this);
    buildUi();

    connect(m_queue, &BatchQueue::changed, this, [this] { m_progressTimer->start(); });
    connect(m_progressTimer, &QTimer::timeout, this, [this] {
        updateOverallProgress();
        updateActionState();
    });

    connect(m_scheduler, &BatchScheduler::started, this, [this](int) { updateActionState(); });
    connect(m_scheduler, &BatchScheduler::finished, this, [this](bool) {
        m_pauseButton->setText(tr("Pause"));
        updateOverallProgress();
        updateActionState();
    });

    updateOverallProgress();
    updateActionState();
}

BatchPage::~BatchPage() = default;

void BatchPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(8);

    auto *sourceRow = new QHBoxLayout();
    auto *addFilesButton = new QPushButton(tr("Add files"), this);
    auto *addDirectoryButton = new QPushButton(tr("Add directory"), this);
    m_operationCombo = new QComboBox(this);
    m_operationCombo->setEditable(true);
    m_operationCombo->setMinimumWidth(150);
    m_outputEdit = new QLineEdit(this);
    m_outputEdit->setPlaceholderText(tr("Output directory (optional)"));
    m_outputEdit->setAccessibleName(tr("Output directory"));
    auto *browseOutputButton = new QPushButton(tr("Browse"), this);
    m_concurrencySpin = new QSpinBox(this);
    m_concurrencySpin->setRange(1, 32);
    m_concurrencySpin->setValue(m_scheduler->concurrency());
    m_concurrencySpin->setPrefix(tr("Jobs: "));

    sourceRow->addWidget(addFilesButton);
    sourceRow->addWidget(addDirectoryButton);
    sourceRow->addSpacing(8);
    sourceRow->addWidget(new QLabel(tr("Operation"), this));
    sourceRow->addWidget(m_operationCombo);
    sourceRow->addSpacing(8);
    sourceRow->addWidget(m_outputEdit, 1);
    sourceRow->addWidget(browseOutputButton);
    sourceRow->addWidget(m_concurrencySpin);
    layout->addLayout(sourceRow);

    auto *controlRow = new QHBoxLayout();
    m_startButton = new QPushButton(tr("Start"), this);
    m_pauseButton = new QPushButton(tr("Pause"), this);
    m_cancelButton = new QPushButton(tr("Cancel"), this);
    m_retryButton = new QPushButton(tr("Retry failed"), this);
    m_removeButton = new QPushButton(tr("Remove"), this);
    m_overallProgress = new QProgressBar(this);
    m_overallProgress->setRange(0, 100);
    m_overallProgress->setTextVisible(true);
    m_overallLabel = new QLabel(this);

    controlRow->addWidget(m_startButton);
    controlRow->addWidget(m_pauseButton);
    controlRow->addWidget(m_cancelButton);
    controlRow->addWidget(m_retryButton);
    controlRow->addWidget(m_removeButton);
    controlRow->addSpacing(10);
    controlRow->addWidget(m_overallProgress, 1);
    controlRow->addWidget(m_overallLabel);
    layout->addLayout(controlRow);

    m_model = new BatchTableModel(m_queue, this);
    m_table = new QTableView(this);
    m_table->setModel(m_model);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->horizontalHeader()->setSectionResizeMode(BatchTableModel::FileColumn,
                                                     QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(BatchTableModel::OutputColumn,
                                                     QHeaderView::Stretch);
    layout->addWidget(m_table, 1);

    m_progressTimer = new QTimer(this);
    m_progressTimer->setSingleShot(true);
    m_progressTimer->setInterval(50);

    connect(addFilesButton, &QPushButton::clicked, this, [this] {
        const QString filter = tr("Supported documents (%1);;All files (*)")
                                   .arg(BatchQueue::defaultNameFilters().join(QLatin1Char(' ')));
        const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Add files"), {}, filter);
        addFiles(paths);
    });
    connect(addDirectoryButton, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Add directory"));
        addDirectory(path);
    });
    connect(browseOutputButton, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Output directory"));
        if (!path.isEmpty()) {
            m_outputEdit->setText(path);
        }
    });
    connect(m_concurrencySpin, &QSpinBox::valueChanged, m_scheduler,
            &BatchScheduler::setConcurrency);
    connect(m_startButton, &QPushButton::clicked, this, [this] {
        m_scheduler->start();
        m_pauseButton->setText(tr("Pause"));
        updateActionState();
    });
    connect(m_pauseButton, &QPushButton::clicked, this, [this] {
        if (m_scheduler->isPaused()) {
            m_scheduler->resume();
            m_pauseButton->setText(tr("Pause"));
        } else {
            m_scheduler->pause();
            m_pauseButton->setText(tr("Resume"));
        }
    });
    connect(m_cancelButton, &QPushButton::clicked, m_scheduler, &BatchScheduler::cancel);
    connect(m_retryButton, &QPushButton::clicked, this, [this] {
        m_queue->retryFailed();
        updateActionState();
    });
    connect(m_removeButton, &QPushButton::clicked, this, [this] {
        if (!m_table->selectionModel()) {
            return;
        }
        QList<int> rows;
        for (const QModelIndex &index : m_table->selectionModel()->selectedRows()) {
            rows.append(index.row());
        }
        std::sort(rows.begin(), rows.end(), std::greater<int>());
        for (int row : rows) {
            if (row < 0 || row >= m_queue->count()) {
                continue;
            }
            const BatchItem item = m_queue->items().at(row);
            if (item.status != BatchStatus::Running) {
                m_queue->remove(item.id);
            }
        }
        updateActionState();
    });
}

void BatchPage::setProcessor(Processor processor)
{
    m_scheduler->setProcessor(std::move(processor));
    updateActionState();
}

void BatchPage::setOperations(const QList<QPair<QString, QString>> &operations)
{
    const QString current = currentOperationId();
    m_operationCombo->clear();
    for (const auto &operation : operations) {
        m_operationCombo->addItem(operation.second, operation.first);
    }
    if (!current.isEmpty()) {
        const int index = m_operationCombo->findText(current);
        if (index >= 0) {
            m_operationCombo->setCurrentIndex(index);
        } else {
            m_operationCombo->setCurrentText(current);
        }
    }
}

void BatchPage::setOutputDirectory(const QString &path)
{
    m_outputEdit->setText(path);
}

QString BatchPage::currentOperationId() const
{
    const QVariant operationData = m_operationCombo->currentData();
    if (operationData.isValid()) {
        return operationData.toString();
    }
    return m_operationCombo->currentText().trimmed();
}

QString BatchPage::outputDirectory() const
{
    return m_outputEdit->text().trimmed();
}

void BatchPage::addFiles(const QStringList &paths)
{
    if (paths.isEmpty()) {
        return;
    }
    m_queue->addFiles(paths, currentOperationId(), outputDirectory());
    updateOverallProgress();
    updateActionState();
}

void BatchPage::addDirectory(const QString &path)
{
    if (path.isEmpty()) {
        return;
    }
    m_queue->addDirectory(path, {}, true, currentOperationId(), outputDirectory());
    updateOverallProgress();
    updateActionState();
}

void BatchPage::updateOverallProgress()
{
    const QVector<BatchItem> &items = m_queue->items();
    int progressSum = 0;
    int finished = 0;
    for (const BatchItem &item : items) {
        progressSum += std::clamp(item.progress, 0, 100);
        if (item.isFinished()) {
            ++finished;
        }
    }
    m_overallProgress->setValue(items.isEmpty() ? 0 : progressSum / items.size());
    m_overallLabel->setText(tr("%1 of %2 finished").arg(finished).arg(items.size()));
}

void BatchPage::updateActionState()
{
    const QVector<BatchItem> &items = m_queue->items();
    const bool running = m_scheduler->isRunning();
    const bool hasQueued = std::any_of(items.begin(), items.end(), [](const BatchItem &item) {
        return item.status == BatchStatus::Queued;
    });
    const bool hasFailed = std::any_of(items.begin(), items.end(), [](const BatchItem &item) {
        return item.status == BatchStatus::Failed;
    });

    m_startButton->setEnabled(m_scheduler->hasProcessor() && !running && hasQueued);
    m_pauseButton->setEnabled(running);
    m_cancelButton->setEnabled(running);
    m_retryButton->setEnabled(hasFailed);
    m_removeButton->setEnabled(!items.isEmpty());
}

} // namespace averunie
