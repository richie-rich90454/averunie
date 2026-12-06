#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include "batch/queue/BatchQueue.h"
#include "core/errors/Result.h"

namespace averunie {

/// What an interrupted batch run left behind.
struct RecoveryReport
{
    int interruptedItems = 0;
    int partialOutputsRemoved = 0;
    int missingPartialOutputs = 0;
    QStringList removedFiles;
    QStringList messages;
    /// Interrupted items reset to a restartable state.
    QVector<BatchItem> items;

    [[nodiscard]] bool hasRecovery() const { return interruptedItems > 0; }
    [[nodiscard]] QString summary() const;
};

/// Journal-backed crash recovery for batch runs.
class BatchRecovery
{
public:
    /// Writes the journal atomically. Items still Running when the process dies
    /// are treated as interrupted on the next start.
    static Status writeJournal(const QString &journalPath, const QVector<BatchItem> &items);

    static Result<QVector<BatchItem>> readJournal(const QString &journalPath);

    /// Reads the journal, cleans the declared partial outputs of interrupted
    /// items, and returns them marked as failed so they can be retried.
    static Result<RecoveryReport> recover(const QString &journalPath,
                                          bool removePartialOutputs = true);
};

} // namespace averunie
