#pragma once

#include <QCoreApplication>
#include <QEventLoop>
#include <QProgressDialog>
#include <QString>
#include <QWidget>

#include <atomic>
#include <exception>
#include <functional>
#include <stop_token>
#include <thread>
#include <utility>

#include "core/errors/Result.h"
#include "pdf/printing/PrintPipeline.h"

namespace averunie {

/// Outcome of a cancellable print job.
struct PrintJobOutcome
{
    PrintResult result;
    /// True when the user cancelled; the pipeline then reports a cancelled
    /// error rather than a printer failure.
    bool cancelled = false;
};

/// Runs a print job on a worker thread while a cancellable progress dialog
/// keeps the GUI responsive.
///
/// Qt supports painting on a QPrinter from a thread other than the GUI thread,
/// so the job gets the printer the dialog configured. Cancelling requests the
/// stop token; the pipeline checks it between pages. The job must not touch
/// widgets.
inline PrintJobOutcome runPrintJobWithProgress(
    QWidget *parent, const QString &title,
    const std::function<PrintResult(std::stop_token)> &job)
{
    QProgressDialog progress(QStringLiteral("Printing\u2026"), QStringLiteral("Cancel"),
                             0, 0, parent);
    progress.setWindowTitle(title);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    progress.setAccessibleName(title);

    std::stop_source stopSource;
    std::atomic_bool finished{false};
    PrintResult result{std::unexpected(Error{})};
    std::thread worker([&result, &finished, &job, token = stopSource.get_token()]() {
        try {
            result = job(token);
        } catch (const std::exception &exception) {
            result = fail(ErrorCode::General, QStringLiteral("The print job failed"),
                          QString::fromUtf8(exception.what()));
        } catch (...) {
            result = fail(ErrorCode::General, QStringLiteral("The print job failed"),
                          QStringLiteral("An unknown error occurred while printing."));
        }
        finished.store(true, std::memory_order_release);
    });

    progress.show();
    while (!finished.load(std::memory_order_acquire)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents
                                           | QEventLoop::WaitForMoreEvents,
                                       50);
        if (progress.wasCanceled()) {
            stopSource.request_stop();
        }
    }
    worker.join();
    progress.close();
    return {std::move(result), stopSource.stop_requested()};
}

} // namespace averunie
