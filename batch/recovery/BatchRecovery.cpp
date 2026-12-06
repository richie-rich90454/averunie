#include "BatchRecovery.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>

#include <utility>

namespace averunie {

QString RecoveryReport::summary() const
{
    if (interruptedItems == 0) {
        return QStringLiteral("No interrupted jobs were found.");
    }
    return QStringLiteral("%1 interrupted job%2 recovered, %3 partial output%4 removed.")
        .arg(interruptedItems)
        .arg(interruptedItems == 1 ? QString() : QStringLiteral("s"))
        .arg(partialOutputsRemoved)
        .arg(partialOutputsRemoved == 1 ? QString() : QStringLiteral("s"));
}

Status BatchRecovery::writeJournal(const QString &journalPath, const QVector<BatchItem> &items)
{
    QJsonArray array;
    for (const BatchItem &item : items) {
        array.append(batchItemToJson(item));
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("updatedAt"),
                QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    root.insert(QStringLiteral("items"), array);

    const QFileInfo info(journalPath);
    if (!info.absolutePath().isEmpty() && !QDir().mkpath(info.absolutePath())) {
        return fail(QStringLiteral("Cannot create journal directory"), info.absolutePath());
    }

    QSaveFile file(journalPath);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(QStringLiteral("Cannot write journal"), file.errorString());
    }
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(data) != data.size()) {
        file.cancelWriting();
        return fail(QStringLiteral("Cannot write journal"), file.errorString());
    }
    if (!file.commit()) {
        return fail(QStringLiteral("Cannot commit journal"), file.errorString());
    }
    return {};
}

Result<QVector<BatchItem>> BatchRecovery::readJournal(const QString &journalPath)
{
    QFile file(journalPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(QStringLiteral("Cannot read journal"), file.errorString());
    }

    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError) {
        return fail(QStringLiteral("Invalid journal"), error.errorString());
    }
    if (!document.isObject()) {
        return fail(QStringLiteral("Invalid journal"), QStringLiteral("Expected a JSON object."));
    }

    QVector<BatchItem> items;
    for (const QJsonValue &value : document.object().value(QStringLiteral("items")).toArray()) {
        std::optional<BatchItem> item = batchItemFromJson(value.toObject());
        if (item) {
            items.append(std::move(*item));
        }
    }
    return items;
}

Result<RecoveryReport> BatchRecovery::recover(const QString &journalPath,
                                              bool removePartialOutputs)
{
    Result<QVector<BatchItem>> journal = readJournal(journalPath);
    if (!journal) {
        return std::unexpected(journal.error());
    }

    RecoveryReport report;
    for (BatchItem &item : *journal) {
        if (item.status != BatchStatus::Running) {
            continue;
        }

        ++report.interruptedItems;
        if (removePartialOutputs) {
            for (const QString &path : item.partialOutputs) {
                if (path.isEmpty()) {
                    continue;
                }
                if (!QFileInfo::exists(path)) {
                    ++report.missingPartialOutputs;
                    continue;
                }
                if (QFile::remove(path)) {
                    ++report.partialOutputsRemoved;
                    report.removedFiles.append(path);
                } else {
                    report.messages.append(
                        QStringLiteral("Could not remove partial output: %1").arg(path));
                }
            }
        }

        item.status = BatchStatus::Failed;
        item.progress = 0;
        item.errorMessage = QStringLiteral("Interrupted before completion.");
        report.items.append(item);
    }

    if (report.interruptedItems == 0) {
        report.messages.append(QStringLiteral("No interrupted jobs were found."));
    }
    return report;
}

} // namespace averunie
