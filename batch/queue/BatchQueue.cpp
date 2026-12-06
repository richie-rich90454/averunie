#include "BatchQueue.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace averunie {

QString batchStatusToString(BatchStatus status)
{
    switch (status) {
    case BatchStatus::Queued:
        return QStringLiteral("Queued");
    case BatchStatus::Running:
        return QStringLiteral("Running");
    case BatchStatus::Succeeded:
        return QStringLiteral("Succeeded");
    case BatchStatus::Failed:
        return QStringLiteral("Failed");
    case BatchStatus::Cancelled:
        return QStringLiteral("Cancelled");
    case BatchStatus::Skipped:
        return QStringLiteral("Skipped");
    }
    return QStringLiteral("Unknown");
}

BatchStatus batchStatusFromString(const QString &value)
{
    if (value == QStringLiteral("Running")) {
        return BatchStatus::Running;
    }
    if (value == QStringLiteral("Succeeded")) {
        return BatchStatus::Succeeded;
    }
    if (value == QStringLiteral("Failed")) {
        return BatchStatus::Failed;
    }
    if (value == QStringLiteral("Cancelled")) {
        return BatchStatus::Cancelled;
    }
    if (value == QStringLiteral("Skipped")) {
        return BatchStatus::Skipped;
    }
    return BatchStatus::Queued;
}

QJsonObject batchItemToJson(const BatchItem &item)
{
    QJsonArray partials;
    for (const QString &path : item.partialOutputs) {
        partials.append(path);
    }

    QJsonObject object;
    object.insert(QStringLiteral("id"), item.id);
    object.insert(QStringLiteral("inputPath"), item.inputPath);
    object.insert(QStringLiteral("outputPath"), item.outputPath);
    object.insert(QStringLiteral("operationId"), item.operationId);
    object.insert(QStringLiteral("status"), batchStatusToString(item.status));
    object.insert(QStringLiteral("progress"), item.progress);
    object.insert(QStringLiteral("errorMessage"), item.errorMessage);
    object.insert(QStringLiteral("validationSummary"), item.validationSummary);
    object.insert(QStringLiteral("partialOutputs"), partials);
    object.insert(QStringLiteral("durationMs"), item.durationMs);
    return object;
}

std::optional<BatchItem> batchItemFromJson(const QJsonObject &object)
{
    const QString inputPath = object.value(QStringLiteral("inputPath")).toString();
    if (inputPath.isEmpty()) {
        return std::nullopt;
    }

    BatchItem item;
    item.id = object.value(QStringLiteral("id")).toString();
    item.inputPath = inputPath;
    item.outputPath = object.value(QStringLiteral("outputPath")).toString();
    item.operationId = object.value(QStringLiteral("operationId")).toString();
    item.status = batchStatusFromString(object.value(QStringLiteral("status")).toString());
    item.progress = object.value(QStringLiteral("progress")).toInt();
    item.errorMessage = object.value(QStringLiteral("errorMessage")).toString();
    item.validationSummary = object.value(QStringLiteral("validationSummary")).toString();
    for (const QJsonValue &value : object.value(QStringLiteral("partialOutputs")).toArray()) {
        item.partialOutputs.append(value.toString());
    }
    item.durationMs = object.value(QStringLiteral("durationMs")).toInteger();
    return item;
}

BatchQueue::BatchQueue(QObject *parent) : QObject(parent) {}

QString BatchQueue::nextId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString BatchQueue::normalizedPath(const QString &path)
{
    const QFileInfo info(path);
    QString result = info.canonicalFilePath();
    if (result.isEmpty()) {
        result = info.absoluteFilePath();
    }
    result = QDir::cleanPath(result);
#ifdef Q_OS_WIN
    result = result.toCaseFolded();
#endif
    return result;
}

QStringList BatchQueue::defaultNameFilters()
{
    return {
        QStringLiteral("*.pdf"),  QStringLiteral("*.png"),  QStringLiteral("*.jpg"),
        QStringLiteral("*.jpeg"), QStringLiteral("*.tif"),  QStringLiteral("*.tiff"),
        QStringLiteral("*.bmp"),  QStringLiteral("*.svg"),  QStringLiteral("*.docx"),
        QStringLiteral("*.xlsx"), QStringLiteral("*.pptx"), QStringLiteral("*.odt"),
        QStringLiteral("*.ods"),  QStringLiteral("*.odp"),  QStringLiteral("*.epub"),
        QStringLiteral("*.html"), QStringLiteral("*.htm"),  QStringLiteral("*.md"),
        QStringLiteral("*.txt"),  QStringLiteral("*.csv"),  QStringLiteral("*.tsv"),
        QStringLiteral("*.xml"),  QStringLiteral("*.json"), QStringLiteral("*.yaml"),
        QStringLiteral("*.yml"),  QStringLiteral("*.rtf"),
    };
}

QString BatchQueue::addFile(const QString &path, const QString &operationId,
                            const QString &outputPath)
{
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        return {};
    }
    const QString key = normalizedPath(path);
    if (m_knownPaths.contains(key)) {
        return {};
    }

    BatchItem item;
    item.id = nextId();
    item.inputPath = QDir::cleanPath(info.absoluteFilePath());
    item.outputPath = outputPath;
    item.operationId = operationId;

    const int index = m_items.size();
    m_items.append(item);
    m_knownPaths.insert(key);
    emit itemAdded(item.id, index);
    emit changed();
    return item.id;
}

int BatchQueue::addFiles(const QStringList &paths, const QString &operationId,
                         const QString &outputDirectory)
{
    int added = 0;
    for (const QString &path : paths) {
        QString outputPath;
        if (!outputDirectory.isEmpty()) {
            outputPath = QDir(outputDirectory).filePath(QFileInfo(path).fileName());
        }
        if (!addFile(path, operationId, outputPath).isEmpty()) {
            ++added;
        }
    }
    return added;
}

int BatchQueue::addDirectory(const QString &path, const QStringList &nameFilters,
                             bool recursive, const QString &operationId,
                             const QString &outputDirectory)
{
    QDir root(path);
    if (!root.exists()) {
        return 0;
    }

    const QStringList filters =
        nameFilters.isEmpty() ? defaultNameFilters() : nameFilters;
    const QDirIterator::IteratorFlags flags =
        recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags;

    QStringList files;
    QDirIterator iterator(root.absolutePath(), filters, QDir::Files | QDir::Readable, flags);
    while (iterator.hasNext()) {
        files.append(iterator.next());
    }
    files.sort();

    int added = 0;
    for (const QString &file : files) {
        QString outputPath;
        if (!outputDirectory.isEmpty()) {
            outputPath = QDir(outputDirectory).filePath(root.relativeFilePath(file));
        }
        if (!addFile(file, operationId, outputPath).isEmpty()) {
            ++added;
        }
    }
    return added;
}

bool BatchQueue::contains(const QString &inputPath) const
{
    return m_knownPaths.contains(normalizedPath(inputPath));
}

int BatchQueue::indexOf(const QString &id) const
{
    for (int index = 0; index < m_items.size(); ++index) {
        if (m_items.at(index).id == id) {
            return index;
        }
    }
    return -1;
}

std::optional<BatchItem> BatchQueue::item(const QString &id) const
{
    const int index = indexOf(id);
    if (index < 0) {
        return std::nullopt;
    }
    return m_items.at(index);
}

bool BatchQueue::remove(const QString &id)
{
    const int index = indexOf(id);
    if (index < 0) {
        return false;
    }
    const QString key = normalizedPath(m_items.at(index).inputPath);
    m_items.removeAt(index);
    m_knownPaths.remove(key);
    emit itemRemoved(id, index);
    emit changed();
    return true;
}

bool BatchQueue::move(int from, int to)
{
    if (from < 0 || from >= m_items.size() || to < 0 || to >= m_items.size() || from == to) {
        return false;
    }
    m_items.move(from, to);
    emit queueReset();
    emit changed();
    return true;
}

void BatchQueue::clear()
{
    if (m_items.isEmpty()) {
        return;
    }
    m_items.clear();
    m_knownPaths.clear();
    emit queueReset();
    emit changed();
}

int BatchQueue::retryFailed()
{
    int retried = 0;
    for (BatchItem &item : m_items) {
        if (item.status != BatchStatus::Failed) {
            continue;
        }
        item.status = BatchStatus::Queued;
        item.progress = 0;
        item.errorMessage.clear();
        item.durationMs = 0;
        ++retried;
        emit itemUpdated(item.id);
    }
    if (retried > 0) {
        emit changed();
    }
    return retried;
}

int BatchQueue::clearCompleted()
{
    const int before = m_items.size();
    QVector<BatchItem> remaining;
    remaining.reserve(before);
    for (const BatchItem &item : std::as_const(m_items)) {
        const bool completed = item.status == BatchStatus::Succeeded
            || item.status == BatchStatus::Skipped || item.status == BatchStatus::Cancelled;
        if (!completed) {
            remaining.append(item);
        }
    }
    const int removed = before - remaining.size();
    if (removed == 0) {
        return 0;
    }
    m_items = std::move(remaining);
    m_knownPaths.clear();
    for (const BatchItem &item : std::as_const(m_items)) {
        m_knownPaths.insert(normalizedPath(item.inputPath));
    }
    emit queueReset();
    emit changed();
    return removed;
}

bool BatchQueue::updateItem(const BatchItem &item)
{
    const int index = indexOf(item.id);
    if (index < 0) {
        return false;
    }
    BatchItem updated = item;
    updated.progress = std::clamp(updated.progress, 0, 100);
    m_items[index] = updated;
    emit itemUpdated(updated.id);
    emit changed();
    return true;
}

bool BatchQueue::setStatus(const QString &id, BatchStatus status, const QString &errorMessage)
{
    const std::optional<BatchItem> existing = item(id);
    if (!existing) {
        return false;
    }
    BatchItem updated = *existing;
    updated.status = status;
    if (!errorMessage.isNull()) {
        updated.errorMessage = errorMessage;
    }
    if (status == BatchStatus::Succeeded) {
        updated.progress = 100;
    }
    return updateItem(updated);
}

bool BatchQueue::setProgress(const QString &id, int progress)
{
    const std::optional<BatchItem> existing = item(id);
    if (!existing) {
        return false;
    }
    const int clamped = std::clamp(progress, 0, 100);
    if (existing->progress == clamped) {
        return true;
    }
    BatchItem updated = *existing;
    updated.progress = clamped;
    return updateItem(updated);
}

bool BatchQueue::setOutputPath(const QString &id, const QString &outputPath)
{
    const std::optional<BatchItem> existing = item(id);
    if (!existing || existing->outputPath == outputPath) {
        return existing.has_value();
    }
    BatchItem updated = *existing;
    updated.outputPath = outputPath;
    return updateItem(updated);
}

QJsonObject BatchQueue::toJson() const
{
    QJsonArray items;
    for (const BatchItem &item : m_items) {
        items.append(batchItemToJson(item));
    }
    QJsonObject object;
    object.insert(QStringLiteral("version"), 1);
    object.insert(QStringLiteral("items"), items);
    return object;
}

void BatchQueue::fromJson(const QJsonObject &object)
{
    QVector<BatchItem> loaded;
    QSet<QString> paths;
    for (const QJsonValue &value : object.value(QStringLiteral("items")).toArray()) {
        std::optional<BatchItem> parsed = batchItemFromJson(value.toObject());
        if (!parsed) {
            continue;
        }
        BatchItem item = std::move(*parsed);
        if (item.id.isEmpty()) {
            item.id = nextId();
        }
        const QString key = normalizedPath(item.inputPath);
        if (paths.contains(key)) {
            continue;
        }
        paths.insert(key);
        loaded.append(std::move(item));
    }

    m_items = std::move(loaded);
    m_knownPaths = std::move(paths);
    emit queueReset();
    emit changed();
}

Status BatchQueue::save(const QString &path) const
{
    const QFileInfo info(path);
    if (!info.absolutePath().isEmpty() && !QDir().mkpath(info.absolutePath())) {
        return fail(QStringLiteral("Cannot create queue directory"), info.absolutePath());
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(QStringLiteral("Cannot write queue file"), file.errorString());
    }
    const QByteArray data = QJsonDocument(toJson()).toJson(QJsonDocument::Indented);
    if (file.write(data) != data.size()) {
        file.cancelWriting();
        return fail(QStringLiteral("Cannot write queue file"), file.errorString());
    }
    if (!file.commit()) {
        return fail(QStringLiteral("Cannot commit queue file"), file.errorString());
    }
    return {};
}

Status BatchQueue::load(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(QStringLiteral("Cannot read queue file"), file.errorString());
    }
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError) {
        return fail(QStringLiteral("Invalid queue file"), error.errorString());
    }
    if (!document.isObject()) {
        return fail(QStringLiteral("Invalid queue file"), QStringLiteral("Expected a JSON object."));
    }
    fromJson(document.object());
    return {};
}

} // namespace averunie
