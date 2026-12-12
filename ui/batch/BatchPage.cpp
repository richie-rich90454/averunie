#include "BatchPage.h"

#include <QAbstractTableModel>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>

#include "batch/operations/BatchOperationProcessor.h"
#include "batch/reporting/BatchReport.h"
#include "storage/filesystem/AppPaths.h"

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
            case OperationColumn: {
                const std::optional<BatchOperation> operation =
                    BatchOperationCatalog::find(item.operationId);
                return operation ? operation->displayName : item.operationId;
            }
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
    m_journalPath = journalPath();
    buildUi();
    populateCatalog();

    connect(m_queue, &BatchQueue::changed, this, [this] {
        m_progressTimer->start();
        updateItemDetails();
    });
    connect(m_progressTimer, &QTimer::timeout, this, [this] {
        updateOverallProgress();
        updateActionState();
    });

    connect(m_scheduler, &BatchScheduler::started, this, [this](int) { updateActionState(); });
    connect(m_scheduler, &BatchScheduler::itemStarted, this,
            [this](const QString &) { writeJournalNow(); });
    connect(m_scheduler, &BatchScheduler::itemFinished, this,
            [this](const QString &, BatchStatus) { writeJournalNow(); });
    connect(m_scheduler, &BatchScheduler::finished, this, [this](bool) {
        finalizeJournal();
        m_pauseButton->setText(tr("Pause"));
        updateOverallProgress();
        updateItemDetails();
        updateActionState();
    });

    refreshRecoveryBanner();
    updateOverallProgress();
    updateActionState();
}

BatchPage::~BatchPage() = default;

void BatchPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(8);

    m_recoveryBanner = new QFrame(this);
    m_recoveryBanner->setObjectName(QStringLiteral("recoveryBanner"));
    m_recoveryBanner->setFrameShape(QFrame::StyledPanel);
    m_recoveryBanner->setAccessibleName(tr("Batch recovery"));
    auto *bannerLayout = new QHBoxLayout(m_recoveryBanner);
    bannerLayout->setContentsMargins(10, 6, 10, 6);
    m_recoveryLabel = new QLabel(tr("A previous batch was interrupted"), m_recoveryBanner);
    m_recoveryLabel->setObjectName(QStringLiteral("recoveryLabel"));
    m_recoveryLabel->setWordWrap(true);
    m_resumeButton = new QPushButton(tr("Resume"), m_recoveryBanner);
    m_resumeButton->setObjectName(QStringLiteral("resumeRecoveryButton"));
    m_resumeButton->setAccessibleName(tr("Resume interrupted batch"));
    m_reviewButton = new QPushButton(tr("Review"), m_recoveryBanner);
    m_reviewButton->setObjectName(QStringLiteral("reviewRecoveryButton"));
    m_reviewButton->setAccessibleName(tr("Review interrupted batch"));
    m_discardButton = new QPushButton(tr("Discard"), m_recoveryBanner);
    m_discardButton->setObjectName(QStringLiteral("discardRecoveryButton"));
    m_discardButton->setAccessibleName(tr("Discard interrupted batch"));
    bannerLayout->addWidget(m_recoveryLabel, 1);
    bannerLayout->addWidget(m_resumeButton);
    bannerLayout->addWidget(m_reviewButton);
    bannerLayout->addWidget(m_discardButton);
    m_recoveryBanner->setVisible(false);
    layout->addWidget(m_recoveryBanner);

    connect(m_resumeButton, &QPushButton::clicked, this, &BatchPage::resumeRecoveredBatch);
    connect(m_reviewButton, &QPushButton::clicked, this, &BatchPage::reviewRecoveredBatch);
    connect(m_discardButton, &QPushButton::clicked, this, &BatchPage::discardRecoveredBatch);

    auto *sourceRow = new QHBoxLayout();
    auto *addFilesButton = new QPushButton(tr("Add files"), this);
    auto *addDirectoryButton = new QPushButton(tr("Add directory"), this);
    m_operationCombo = new QComboBox(this);
    m_operationCombo->setAccessibleName(tr("Batch operation"));
    m_operationCombo->setMinimumWidth(190);
    m_operationInfoLabel = new QLabel(this);
    m_operationInfoLabel->setObjectName(QStringLiteral("operationInfoLabel"));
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
    sourceRow->addWidget(m_operationInfoLabel);
    sourceRow->addSpacing(8);
    sourceRow->addWidget(m_outputEdit, 1);
    sourceRow->addWidget(browseOutputButton);
    sourceRow->addWidget(m_concurrencySpin);
    layout->addLayout(sourceRow);

    auto *resourceRow = new QHBoxLayout();
    m_memorySpin = new QSpinBox(this);
    m_memorySpin->setRange(0, 65536);
    m_memorySpin->setSuffix(tr(" MB"));
    m_memorySpin->setSpecialValueText(tr("Unlimited"));
    m_memorySpin->setValue(m_scheduler->memoryBudgetMb());
    m_memorySpin->setToolTip(
        tr("Advisory budget for the declared memory estimates of running jobs."));
    m_memorySpin->setAccessibleName(tr("Memory budget"));
    m_dpiSpin = new QSpinBox(this);
    m_dpiSpin->setRange(72, 600);
    m_dpiSpin->setSuffix(tr(" DPI"));
    m_dpiSpin->setValue(m_scheduler->maxRenderDpi());
    m_dpiSpin->setToolTip(tr("Maximum resolution used to render PDF pages."));
    m_dpiSpin->setAccessibleName(tr("Maximum render resolution"));
    m_timeoutSpin = new QSpinBox(this);
    m_timeoutSpin->setRange(0, 86400);
    m_timeoutSpin->setSuffix(tr(" s"));
    m_timeoutSpin->setSpecialValueText(tr("No limit"));
    m_timeoutSpin->setValue(m_scheduler->itemTimeoutMs() / 1000);
    m_timeoutSpin->setToolTip(
        tr("Maximum processing time per item before it is cancelled and marked failed."));
    m_timeoutSpin->setAccessibleName(tr("Maximum processing time"));

    resourceRow->addWidget(new QLabel(tr("Memory budget"), this));
    resourceRow->addWidget(m_memorySpin);
    resourceRow->addSpacing(8);
    resourceRow->addWidget(new QLabel(tr("Render DPI"), this));
    resourceRow->addWidget(m_dpiSpin);
    resourceRow->addSpacing(8);
    resourceRow->addWidget(new QLabel(tr("Time limit"), this));
    resourceRow->addWidget(m_timeoutSpin);
    resourceRow->addStretch(1);
    layout->addLayout(resourceRow);

    auto *controlRow = new QHBoxLayout();
    m_startButton = new QPushButton(tr("Start"), this);
    m_pauseButton = new QPushButton(tr("Pause"), this);
    m_cancelButton = new QPushButton(tr("Cancel"), this);
    m_retryButton = new QPushButton(tr("Retry failed"), this);
    m_removeButton = new QPushButton(tr("Remove"), this);
    m_saveQueueButton = new QPushButton(tr("Save queue"), this);
    m_loadQueueButton = new QPushButton(tr("Load queue"), this);
    m_saveReportButton = new QPushButton(tr("Save report"), this);
    m_overallProgress = new QProgressBar(this);
    m_overallProgress->setRange(0, 100);
    m_overallProgress->setTextVisible(true);
    m_overallLabel = new QLabel(this);

    controlRow->addWidget(m_startButton);
    controlRow->addWidget(m_pauseButton);
    controlRow->addWidget(m_cancelButton);
    controlRow->addWidget(m_retryButton);
    controlRow->addWidget(m_removeButton);
    controlRow->addWidget(m_saveQueueButton);
    controlRow->addWidget(m_loadQueueButton);
    controlRow->addWidget(m_saveReportButton);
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

    m_detailsView = new QPlainTextEdit(this);
    m_detailsView->setObjectName(QStringLiteral("itemDetailsView"));
    m_detailsView->setAccessibleName(tr("Item details"));
    m_detailsView->setReadOnly(true);
    m_detailsView->setMaximumHeight(140);
    m_detailsView->setPlaceholderText(
        tr("Select an item to see its validation summary and error."));
    layout->addWidget(m_detailsView);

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
    connect(m_memorySpin, &QSpinBox::valueChanged, m_scheduler,
            &BatchScheduler::setMemoryBudgetMb);
    connect(m_dpiSpin, &QSpinBox::valueChanged, m_scheduler,
            &BatchScheduler::setMaxRenderDpi);
    connect(m_timeoutSpin, &QSpinBox::valueChanged, m_scheduler,
            [this](int seconds) { m_scheduler->setItemTimeoutMs(seconds * 1000); });
    connect(m_operationCombo, &QComboBox::currentIndexChanged, this,
            [this](int) { updateOperationDetails(); });
    connect(m_startButton, &QPushButton::clicked, this, [this] {
        ensureProcessor();
        m_journalActive = true;
        writeJournalNow();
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
    connect(m_saveQueueButton, &QPushButton::clicked, this, [this] {
        const QString directory =
            outputDirectory().isEmpty() ? QDir::homePath() : outputDirectory();
        QString path = QFileDialog::getSaveFileName(
            this, tr("Save queue"), QDir(directory).filePath(QStringLiteral("batch-queue.json")),
            tr("Batch queue (*.json)"));
        if (path.isEmpty()) {
            return;
        }
        if (QFileInfo(path).suffix().isEmpty()) {
            path += QStringLiteral(".json");
        }
        QSaveFile file(path);
        const QByteArray data =
            QJsonDocument(queueJsonWithLimits()).toJson(QJsonDocument::Indented);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()
            || !file.commit()) {
            QMessageBox::warning(this, tr("Save queue"),
                                 tr("Could not write %1: %2").arg(path, file.errorString()));
        }
    });
    connect(m_loadQueueButton, &QPushButton::clicked, this, [this] {
        const QString directory =
            outputDirectory().isEmpty() ? QDir::homePath() : outputDirectory();
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Load queue"), directory, tr("Batch queue (*.json);;All files (*)"));
        if (path.isEmpty()) {
            return;
        }
        QFile file(path);
        QJsonParseError error;
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, tr("Load queue"), file.errorString());
            return;
        }
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) {
            QMessageBox::warning(this, tr("Load queue"),
                                 tr("Invalid queue file: %1").arg(error.errorString()));
            return;
        }
        if (!applyQueueJson(document.object())) {
            QMessageBox::warning(this, tr("Load queue"), tr("The queue could not be loaded."));
        }
        updateOverallProgress();
        updateActionState();
    });
    connect(m_saveReportButton, &QPushButton::clicked, this, [this] {
        const QString directory =
            outputDirectory().isEmpty() ? QDir::homePath() : outputDirectory();
        QString selectedFilter = tr("Markdown (*.md)");
        QString path = QFileDialog::getSaveFileName(
            this, tr("Save batch report"),
            QDir(directory).filePath(QStringLiteral("batch-report.md")),
            tr("Markdown (*.md);;JSON (*.json)"), &selectedFilter);
        if (path.isEmpty()) {
            return;
        }
        if (QFileInfo(path).suffix().isEmpty()) {
            path += selectedFilter.contains(QStringLiteral("JSON")) ? QStringLiteral(".json")
                                                                    : QStringLiteral(".md");
        }
        if (!saveReport(path)) {
            QMessageBox::warning(this, tr("Save report"),
                                 tr("The report could not be written to %1.").arg(path));
        }
    });

    connect(m_table->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex &, const QModelIndex &) { updateItemDetails(); });
}

void BatchPage::populateCatalog()
{
    const QString previous = currentOperationId();
    m_operations = BatchOperationCatalog::operations();
    m_operationCombo->clear();

    auto *model = qobject_cast<QStandardItemModel *>(m_operationCombo->model());
    int firstAvailable = -1;
    int restore = -1;
    for (const BatchOperation &operation : m_operations) {
        QString reason;
        const bool available = BatchOperationCatalog::isAvailable(operation, &reason);
        m_operationCombo->addItem(operation.displayName, operation.id);
        const int index = m_operationCombo->count() - 1;

        if (model != nullptr) {
            if (QStandardItem *item = model->item(index)) {
                item->setEnabled(available);
                item->setToolTip(available
                    ? operation.description
                    : tr("%1 is unavailable: %2").arg(operation.displayName, reason));
            }
        }
        if (available && firstAvailable < 0) {
            firstAvailable = index;
        }
        if (operation.id == previous) {
            restore = index;
        }
    }

    if (restore >= 0) {
        m_operationCombo->setCurrentIndex(restore);
    } else if (firstAvailable >= 0) {
        m_operationCombo->setCurrentIndex(firstAvailable);
    }
    updateOperationDetails();
}

void BatchPage::updateOperationDetails()
{
    const std::optional<BatchOperation> operation =
        BatchOperationCatalog::find(currentOperationId());
    if (!operation) {
        m_operationInfoLabel->clear();
        m_operationInfoLabel->setToolTip({});
        m_operationCombo->setToolTip({});
        updateActionState();
        return;
    }

    QString reason;
    const bool available = BatchOperationCatalog::isAvailable(*operation, &reason);
    m_operationInfoLabel->setText(tr("Output: .%1 · %2")
                                     .arg(operation->outputExtension,
                                          batchInputKindName(operation->inputKind)));
    const QString tooltip = available
        ? operation->description
        : tr("%1 is unavailable: %2").arg(operation->displayName, reason);
    m_operationInfoLabel->setToolTip(tooltip);
    m_operationCombo->setToolTip(tooltip);
    updateActionState();
}

void BatchPage::setProcessor(Processor processor)
{
    m_processorOverride = static_cast<bool>(processor);
    m_scheduler->setProcessor(trackPartialOutputs(std::move(processor)));
    updateActionState();
}

void BatchPage::setWorkerOcr(BatchOperationProcessor::WorkerOcr callback)
{
    m_workerOcr = std::move(callback);
}

void BatchPage::setOperations(const QList<QPair<QString, QString>> &operations)
{
    const QString current = currentOperationId();
    m_operationCombo->clear();
    for (const auto &operation : operations) {
        m_operationCombo->addItem(operation.second, operation.first);
    }
    if (!current.isEmpty()) {
        const int index = m_operationCombo->findData(current);
        if (index >= 0) {
            m_operationCombo->setCurrentIndex(index);
        }
    }
    updateOperationDetails();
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

void BatchPage::syncLimitControls()
{
    const BatchResourceLimits limits = m_scheduler->resourceLimits();
    const QSignalBlocker concurrencyBlocker(m_concurrencySpin);
    const QSignalBlocker memoryBlocker(m_memorySpin);
    const QSignalBlocker dpiBlocker(m_dpiSpin);
    const QSignalBlocker timeoutBlocker(m_timeoutSpin);
    m_concurrencySpin->setValue(limits.concurrency);
    m_memorySpin->setValue(limits.memoryBudgetMb);
    m_dpiSpin->setValue(limits.maxRenderDpi);
    m_timeoutSpin->setValue(limits.itemTimeoutMs / 1000);
}

QJsonObject BatchPage::queueJsonWithLimits() const
{
    QJsonObject object = m_queue->toJson();
    object.insert(QStringLiteral("resourceLimits"), m_scheduler->resourceLimits().toJson());
    return object;
}

bool BatchPage::applyQueueJson(const QJsonObject &object)
{
    const QJsonValue limitsValue = object.value(QStringLiteral("resourceLimits"));
    if (limitsValue.isObject()) {
        m_scheduler->applyResourceLimits(
            BatchResourceLimits::fromJson(limitsValue.toObject()));
        syncLimitControls();
    }
    m_queue->fromJson(object);
    return true;
}

void BatchPage::ensureProcessor()
{
    if (m_processorOverride) {
        return;
    }
    const QString output = outputDirectory();
    const int renderDpi = m_scheduler->maxRenderDpi();
    m_scheduler->setProcessor(trackPartialOutputs(
        [output, renderDpi, workerOcr = m_workerOcr](BatchItem &item,
                                          BatchScheduler::ProgressCallback progress,
                                          std::stop_token token) -> Result<QString> {
            BatchOperationProcessor::Options options;
            options.workerOcr = workerOcr;
            options.renderDpi = renderDpi;
            const BatchScheduler::Processor processor =
                BatchOperationProcessor::create(item.operationId, output, options);
            return processor(item, progress, token);
        }));
}

BatchPage::Processor BatchPage::trackPartialOutputs(Processor processor)
{
    if (!processor) {
        return {};
    }
    return [this, processor = std::move(processor)](
               BatchItem &item, BatchScheduler::ProgressCallback progress,
               std::stop_token token) -> Result<QString> {
        // The processor declares its temporary files on the mutable item copy it
        // owns. Mirror them into the queue so a crash journal can declare them.
        auto trackedProgress = [this, &item, progress](int value) {
            syncPartialOutputs(item.id, item.partialOutputs);
            if (progress) {
                progress(value);
            }
        };
        Result<QString> result = processor(item, trackedProgress, token);
        syncPartialOutputs(item.id, item.partialOutputs);
        return result;
    };
}

void BatchPage::syncPartialOutputs(const QString &id, const QStringList &partials)
{
    QMetaObject::invokeMethod(
        this,
        [this, id, partials] {
            const std::optional<BatchItem> existing = m_queue->item(id);
            if (!existing || existing->partialOutputs == partials) {
                return;
            }
            BatchItem updated = *existing;
            updated.partialOutputs = partials;
            m_queue->updateItem(updated);
            writeJournalNow();
        },
        Qt::QueuedConnection);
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

bool BatchPage::saveReport(const QString &path)
{
    const BatchReport report = BatchReport::aggregate(m_queue->items());
    const BatchResourceLimits limits = m_scheduler->resourceLimits();
    QByteArray bytes;
    if (QFileInfo(path).suffix().compare(QStringLiteral("json"), Qt::CaseInsensitive) == 0) {
        QJsonObject object = report.toJson();
        object.insert(QStringLiteral("resourceLimits"), limits.toJson());
        if (m_lastRecovery) {
            object.insert(QStringLiteral("recovery"), recoveryReportJson(*m_lastRecovery));
        }
        bytes = QJsonDocument(object).toJson(QJsonDocument::Indented);
    } else {
        QString markdown = report.toMarkdown();
        markdown += QStringLiteral("\n## Resource limits\n\n");
        markdown += QStringLiteral("| Limit | Value |\n");
        markdown += QStringLiteral("| --- | --- |\n");
        markdown += QStringLiteral("| Concurrent jobs | %1 |\n").arg(limits.concurrency);
        markdown += QStringLiteral("| Memory budget | %1 |\n")
                        .arg(limits.memoryBudgetMb > 0
                                 ? QStringLiteral("%1 MB").arg(limits.memoryBudgetMb)
                                 : QStringLiteral("Unlimited"));
        markdown += QStringLiteral("| Render DPI cap | %1 |\n").arg(limits.maxRenderDpi);
        markdown += QStringLiteral("| Time limit | %1 |\n")
                        .arg(limits.itemTimeoutMs > 0
                                 ? QStringLiteral("%1 s").arg(limits.itemTimeoutMs / 1000)
                                 : QStringLiteral("No limit"));
        if (m_lastRecovery) {
            markdown += QStringLiteral("\n") + recoveryReportMarkdown(*m_lastRecovery);
        }
        bytes = markdown.toUtf8();
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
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

void BatchPage::updateItemDetails()
{
    if (m_detailsView == nullptr || m_table == nullptr || m_table->selectionModel() == nullptr) {
        return;
    }
    const QModelIndex current = m_table->selectionModel()->currentIndex();
    if (!current.isValid() || current.row() < 0 || current.row() >= m_queue->count()) {
        m_detailsView->clear();
        return;
    }

    const BatchItem &item = m_queue->items().at(current.row());
    QString operation = item.operationId;
    if (const std::optional<BatchOperation> found =
            BatchOperationCatalog::find(item.operationId)) {
        operation = found->displayName;
    }

    QStringList lines;
    lines << tr("File: %1").arg(item.inputPath);
    lines << tr("Operation: %1").arg(operation);
    lines << tr("Status: %1").arg(batchStatusToString(item.status));
    if (!item.outputPath.isEmpty()) {
        lines << tr("Output: %1").arg(item.outputPath);
    }
    lines << tr("Validation: %1")
                 .arg(item.validationSummary.isEmpty() ? tr("No validation summary")
                                                       : item.validationSummary);
    lines << tr("Error: %1")
                 .arg(item.errorMessage.isEmpty() ? tr("No error") : item.errorMessage);
    if (item.durationMs > 0) {
        lines << tr("Duration: %1 ms").arg(item.durationMs);
    }
    m_detailsView->setPlainText(lines.join(QLatin1Char('\n')));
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
    const bool operationsRunnable =
        std::all_of(items.begin(), items.end(), [](const BatchItem &item) {
            if (item.status != BatchStatus::Queued) {
                return true;
            }
            const std::optional<BatchOperation> operation =
                BatchOperationCatalog::find(item.operationId);
            return operation && BatchOperationCatalog::isAvailable(*operation);
        });

    // An unrecovered journal must be resumed, reviewed, or discarded first so a
    // fresh run cannot overwrite it (and lose its declared partial outputs).
    const bool recoveryPending =
        !m_journalActive && m_recoveryBanner != nullptr && m_recoveryBanner->isVisible();
    m_startButton->setEnabled((m_processorOverride || operationsRunnable) && !running
                              && hasQueued && !recoveryPending);
    m_pauseButton->setEnabled(running);
    m_cancelButton->setEnabled(running);
    m_retryButton->setEnabled(hasFailed);
    m_removeButton->setEnabled(!items.isEmpty());
}

QString BatchPage::journalPath() const
{
    const QString dataDirectory = AppPaths::dataDirectory();
    if (dataDirectory.isEmpty()) {
        return {};
    }
    return QDir(dataDirectory).filePath(QStringLiteral("batch/journal.json"));
}

void BatchPage::refreshRecoveryBanner()
{
    if (m_recoveryBanner == nullptr) {
        return;
    }
    if (m_journalPath.isEmpty() || !QFileInfo::exists(m_journalPath)) {
        m_recoveryBanner->setVisible(false);
        return;
    }

    const Result<QVector<BatchItem>> journal = BatchRecovery::readJournal(m_journalPath);
    if (!journal) {
        m_recoveryLabel->setText(tr("A previous batch was interrupted."));
    } else {
        m_recoveryLabel->setText(tr("A previous batch was interrupted. %1 saved item(s).")
                                    .arg(journal->size()));
    }
    m_recoveryBanner->setVisible(true);
}

void BatchPage::resumeRecoveredBatch()
{
    applyRecovery(true);
}

void BatchPage::reviewRecoveredBatch()
{
    applyRecovery(false);
}

void BatchPage::discardRecoveredBatch()
{
    if (m_journalPath.isEmpty()) {
        return;
    }
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, tr("Discard interrupted batch"),
        tr("Discard the saved batch and remove its partial outputs?\n\n"
           "Input files and completed outputs are kept."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }

    const Result<RecoveryReport> recovered = BatchRecovery::recover(m_journalPath, true);
    if (recovered) {
        m_lastRecovery = *recovered;
        showRecoveryReport(*recovered);
    }
    QFile::remove(m_journalPath);
    m_recoveryBanner->setVisible(false);
    updateActionState();
}

void BatchPage::applyRecovery(bool startAfter)
{
    if (m_journalPath.isEmpty()) {
        return;
    }

    const Result<QVector<BatchItem>> journal = BatchRecovery::readJournal(m_journalPath);
    if (!journal) {
        QMessageBox::warning(this, tr("Batch recovery"), journal.error().toString());
        return;
    }
    const Result<RecoveryReport> recovered = BatchRecovery::recover(m_journalPath, true);
    if (!recovered) {
        QMessageBox::warning(this, tr("Batch recovery"), recovered.error().toString());
        return;
    }

    QHash<QString, BatchItem> recoveredItems;
    for (const BatchItem &item : recovered->items) {
        recoveredItems.insert(item.id, item);
    }
    QVector<BatchItem> restored;
    restored.reserve(journal->size());
    for (BatchItem item : *journal) {
        const auto recoveredItem = recoveredItems.constFind(item.id);
        if (recoveredItem != recoveredItems.constEnd()) {
            item = *recoveredItem;
        }
        restored.append(item);
    }

    m_recoveryBanner->setVisible(false);
    restoreQueue(restored);
    m_lastRecovery = *recovered;
    showRecoveryReport(*recovered);

    if (startAfter) {
        m_queue->retryFailed();
        ensureProcessor();
        m_journalActive = true;
        writeJournalNow();
        m_scheduler->start();
        m_pauseButton->setText(tr("Pause"));
        updateActionState();
    }
}

void BatchPage::restoreQueue(const QVector<BatchItem> &items)
{
    QJsonArray array;
    for (const BatchItem &item : items) {
        array.append(batchItemToJson(item));
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("items"), array);
    m_queue->fromJson(root);

    if (!items.isEmpty() && !items.first().operationId.isEmpty()) {
        const int index = m_operationCombo->findData(items.first().operationId);
        if (index >= 0) {
            m_operationCombo->setCurrentIndex(index);
        }
    }
    for (const BatchItem &item : items) {
        if (!item.outputPath.isEmpty()) {
            m_outputEdit->setText(QFileInfo(item.outputPath).absolutePath());
            break;
        }
    }
    updateOverallProgress();
    updateActionState();
}

void BatchPage::writeJournalNow()
{
    if (!m_journalActive || m_journalPath.isEmpty()) {
        return;
    }
    const Status status = BatchRecovery::writeJournal(m_journalPath, m_queue->items());
    if (!status && m_detailsView != nullptr) {
        m_detailsView->appendPlainText(
            tr("Could not update the recovery journal: %1").arg(status.error().toString()));
    }
}

void BatchPage::finalizeJournal()
{
    m_journalActive = false;
    if (m_journalPath.isEmpty()) {
        return;
    }
    const bool anyRunning =
        std::any_of(m_queue->items().begin(), m_queue->items().end(),
                    [](const BatchItem &item) { return item.status == BatchStatus::Running; });
    if (anyRunning) {
        const Status status = BatchRecovery::writeJournal(m_journalPath, m_queue->items());
        if (!status && m_detailsView != nullptr) {
            m_detailsView->appendPlainText(tr("Could not keep the recovery journal: %1")
                                               .arg(status.error().toString()));
        }
    } else {
        QFile::remove(m_journalPath);
    }
}

void BatchPage::showRecoveryReport(const RecoveryReport &report)
{
    if (m_detailsView != nullptr) {
        m_detailsView->setPlainText(recoveryReportMarkdown(report));
    }
}

QString BatchPage::recoveryReportMarkdown(const RecoveryReport &report) const
{
    QString markdown;
    markdown += QStringLiteral("# Batch recovery report\n\n");
    markdown += QStringLiteral("- Interrupted items: %1\n").arg(report.interruptedItems);
    markdown += QStringLiteral("- Partial outputs removed: %1\n")
                    .arg(report.partialOutputsRemoved);
    markdown += QStringLiteral("- Partial outputs already missing: %1\n\n")
                    .arg(report.missingPartialOutputs);

    markdown += QStringLiteral("## Removed\n\n");
    if (report.removedFiles.isEmpty()) {
        markdown += QStringLiteral("No files were removed.\n\n");
    } else {
        for (const QString &path : report.removedFiles) {
            markdown += QStringLiteral("- `%1`\n").arg(path);
        }
        markdown += QLatin1Char('\n');
    }

    markdown += QStringLiteral("## Kept\n\n");
    markdown += QStringLiteral("- Input files and completed outputs were kept.\n");
    markdown += QStringLiteral("- Only files declared as partial outputs are ever removed.\n\n");

    if (!report.messages.isEmpty()) {
        markdown += QStringLiteral("## Notes\n\n");
        for (const QString &message : report.messages) {
            markdown += QStringLiteral("- %1\n").arg(message);
        }
        markdown += QLatin1Char('\n');
    }

    if (!report.items.isEmpty()) {
        markdown += QStringLiteral("## Recovered items\n\n");
        markdown += QStringLiteral("| File | Operation | Status |\n");
        markdown += QStringLiteral("| --- | --- | --- |\n");
        for (const BatchItem &item : report.items) {
            markdown += QStringLiteral("| `%1` | %2 | %3 |\n")
                            .arg(QFileInfo(item.inputPath).fileName(), item.operationId,
                                 batchStatusToString(item.status));
        }
    }
    return markdown;
}

QJsonObject BatchPage::recoveryReportJson(const RecoveryReport &report) const
{
    QJsonObject object;
    object.insert(QStringLiteral("interruptedItems"), report.interruptedItems);
    object.insert(QStringLiteral("partialOutputsRemoved"), report.partialOutputsRemoved);
    object.insert(QStringLiteral("missingPartialOutputs"), report.missingPartialOutputs);

    QJsonArray removed;
    for (const QString &path : report.removedFiles) {
        removed.append(path);
    }
    object.insert(QStringLiteral("removedFiles"), removed);

    QJsonArray messages;
    for (const QString &message : report.messages) {
        messages.append(message);
    }
    object.insert(QStringLiteral("messages"), messages);

    QJsonArray items;
    for (const BatchItem &item : report.items) {
        items.append(batchItemToJson(item));
    }
    object.insert(QStringLiteral("items"), items);
    return object;
}

} // namespace averunie
