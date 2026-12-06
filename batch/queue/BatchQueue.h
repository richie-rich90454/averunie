#pragma once

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

#include "core/errors/Result.h"

namespace averunie {

/// Lifecycle of a single batch item.
enum class BatchStatus
{
    Queued,
    Running,
    Succeeded,
    Failed,
    Cancelled,
    Skipped
};

[[nodiscard]] QString batchStatusToString(BatchStatus status);
[[nodiscard]] BatchStatus batchStatusFromString(const QString &value);

/// One unit of batch work.
struct BatchItem
{
    QString id;
    QString inputPath;
    QString outputPath;
    QString operationId;
    BatchStatus status = BatchStatus::Queued;
    int progress = 0;
    QString errorMessage;
    QString validationSummary;
    /// Files the processor may write incrementally. They are removed when the
    /// item finally fails so that no partial output survives.
    QStringList partialOutputs;
    qint64 durationMs = 0;

    [[nodiscard]] bool isFinished() const
    {
        return status == BatchStatus::Succeeded || status == BatchStatus::Failed
            || status == BatchStatus::Cancelled || status == BatchStatus::Skipped;
    }
};

[[nodiscard]] QJsonObject batchItemToJson(const BatchItem &item);
[[nodiscard]] std::optional<BatchItem> batchItemFromJson(const QJsonObject &object);

/// Ordered queue of batch items with duplicate detection and JSON persistence.
class BatchQueue : public QObject
{
    Q_OBJECT

public:
    explicit BatchQueue(QObject *parent = nullptr);

    /// Adds one file. Returns the new item id, or an empty string when the file
    /// is missing or already queued.
    QString addFile(const QString &path, const QString &operationId = {},
                    const QString &outputPath = {});
    /// Adds several files, placing each under `outputDirectory` when given.
    /// Returns the number of items actually added.
    int addFiles(const QStringList &paths, const QString &operationId = {},
                 const QString &outputDirectory = {});
    /// Scans a directory (recursively by default) and queues matching files.
    /// An empty filter list means the default document filters.
    int addDirectory(const QString &path, const QStringList &nameFilters = {},
                     bool recursive = true, const QString &operationId = {},
                     const QString &outputDirectory = {});

    [[nodiscard]] bool contains(const QString &inputPath) const;

    [[nodiscard]] const QVector<BatchItem> &items() const { return m_items; }
    [[nodiscard]] int count() const { return m_items.size(); }
    [[nodiscard]] bool isEmpty() const { return m_items.isEmpty(); }
    [[nodiscard]] int indexOf(const QString &id) const;
    [[nodiscard]] std::optional<BatchItem> item(const QString &id) const;

    bool remove(const QString &id);
    bool move(int from, int to);
    void clear();
    /// Resets failed items to Queued so the scheduler can run them again.
    int retryFailed();
    /// Removes succeeded, skipped, and cancelled items.
    int clearCompleted();

    bool updateItem(const BatchItem &item);
    bool setStatus(const QString &id, BatchStatus status, const QString &errorMessage = {});
    bool setProgress(const QString &id, int progress);
    bool setOutputPath(const QString &id, const QString &outputPath);

    [[nodiscard]] QJsonObject toJson() const;
    void fromJson(const QJsonObject &object);
    Status save(const QString &path) const;
    Status load(const QString &path);

    [[nodiscard]] static QStringList defaultNameFilters();

signals:
    void changed();
    void itemAdded(const QString &id, int index);
    void itemRemoved(const QString &id, int index);
    void itemUpdated(const QString &id);
    void queueReset();

private:
    [[nodiscard]] static QString nextId();
    [[nodiscard]] static QString normalizedPath(const QString &path);

    QVector<BatchItem> m_items;
    QSet<QString> m_knownPaths;
};

} // namespace averunie
