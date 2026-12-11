#include "pdf/printing/PrintPipeline.h"

#include <QAbstractTextDocumentLayout>
#include <QFileInfo>
#include <QPageLayout>
#include <QPainter>
#include <QPdfWriter>
#include <QPrinter>
#include <QTextDocument>

#include <algorithm>
#include <memory>

#include "pdf/viewer/PageCache.h"
#include "pdf/viewer/PageRenderRequest.h"

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#endif

namespace averunie {
namespace {

PrintResult cancelled()
{
    return fail(ErrorCode::General, QStringLiteral("Print job cancelled"));
}

int normalizedRotation(int degrees)
{
    int rotation = degrees % 360;
    if (rotation < 0) {
        rotation += 360;
    }
    return rotation;
}

/// Applies the pipeline's sheet layout to a printer the caller supplied.
void applyLayout(QPrinter &printer, const PrintOptions &options)
{
    printer.setPageSize(options.pageSize);
    printer.setPageMargins(options.margins, QPageLayout::Point);
}

/// Turns the state of the device after painting into a result. For file output
/// a missing or empty PDF is a failure, not a silent success.
PrintResult finishJob(QPrinter &printer, int pageCount, int pagesPrinted)
{
    if (printer.outputFormat() == QPrinter::PdfFormat) {
        const QString path = printer.outputFileName();
        const QFileInfo info(path);
        if (path.isEmpty() || !info.exists() || info.size() <= 0) {
            return fail(ErrorCode::General,
                        QStringLiteral("The print job produced no output"),
                        path.isEmpty() ? QStringLiteral("No output file was configured") : path);
        }
        return PrintOutcome{info.absoluteFilePath(), pageCount, pagesPrinted};
    }

    const QPrinter::PrinterState state = printer.printerState();
    if (state == QPrinter::Error || state == QPrinter::Aborted) {
        return fail(ErrorCode::General, QStringLiteral("The printer reported an error"),
                    printer.printerName());
    }
    return PrintOutcome{printer.printerName(), pageCount, pagesPrinted};
}

} // namespace

PrintPipeline::PrintPipeline(PrintOptions options)
    : m_options(std::move(options))
{
}

Result<QList<int>> PrintPipeline::parsePageRanges(const QString &ranges, int pageCount)
{
    if (pageCount < 0) {
        return fail(ErrorCode::General, QStringLiteral("Invalid page count"),
                    QString::number(pageCount));
    }

    QList<int> pages;
    const QString trimmed = ranges.trimmed();
    if (trimmed.isEmpty()) {
        pages.reserve(pageCount);
        for (int page = 1; page <= pageCount; ++page) {
            pages.append(page - 1);
        }
        return pages;
    }

    const QStringList parts = trimmed.split(u',');
    if (parts.isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("No page range was given"), ranges);
    }

    for (const QString &rawPart : parts) {
        const QString part = rawPart.trimmed();
        if (part.isEmpty()) {
            return fail(ErrorCode::General, QStringLiteral("Empty page range entry"), ranges);
        }

        const int dash = part.indexOf(u'-');
        bool firstOk = false;
        bool lastOk = true;
        int first = 0;
        int last = 0;
        if (dash < 0) {
            first = part.toInt(&firstOk);
            last = first;
        } else {
            first = part.left(dash).trimmed().toInt(&firstOk);
            const QString right = part.mid(dash + 1).trimmed();
            if (right.isEmpty()) {
                last = pageCount;
            } else {
                last = right.toInt(&lastOk);
            }
        }

        if (!firstOk || !lastOk || first < 1 || last < first || last > pageCount) {
            return fail(ErrorCode::General,
                        QStringLiteral("Invalid page range"),
                        QStringLiteral("%1 (document has %2 pages)").arg(part).arg(pageCount));
        }
        for (int page = first; page <= last; ++page) {
            pages.append(page - 1);
        }
    }

    return pages;
}

namespace {

/// Renders selected PDF pages onto any paged paint device. The caller owns the
/// device configuration; this only writes pages and reports the counts.
PrintResult renderPdfDocument(const QString &pdfPath, QPagedPaintDevice &device,
                              const QRectF &printable, const PrintOptions &options,
                              std::stop_token stopToken)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    const QPdfDocument::Error loadError = document.load(pdfPath);
    if (loadError != QPdfDocument::Error::None) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("Could not open the PDF"),
                    QStringLiteral("%1 (error %2)").arg(pdfPath).arg(static_cast<int>(loadError)));
    }

    const int pageCount = document.pageCount();
    if (pageCount <= 0) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The PDF has no pages"), pdfPath);
    }

    const Result<QList<int>> parsed = PrintPipeline::parsePageRanges(options.pageRanges, pageCount);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    const QList<int> pages = *parsed;
    if (pages.isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("No pages were selected"), pdfPath);
    }
    if (stopToken.stop_requested()) {
        return cancelled();
    }
    if (printable.isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("The device has no printable area"));
    }

    QPainter painter;
    if (!painter.begin(&device)) {
        return fail(ErrorCode::General, QStringLiteral("Could not start the print job"));
    }

    const int rotation = normalizedRotation(options.rotationDegrees);
    PageCache cache(options.cacheBudgetBytes);
    int pagesPrinted = 0;

    for (const int page : pages) {
        if (stopToken.stop_requested()) {
            painter.end();
            return cancelled();
        }
        if (pagesPrinted > 0 && !device.newPage()) {
            painter.end();
            return fail(ErrorCode::General, QStringLiteral("Could not start a new printed page"),
                        QString::number(pagesPrinted + 1));
        }

        QSizeF pageSize = document.pagePointSize(page);
        if (rotation == 90 || rotation == 270) {
            pageSize = QSizeF(pageSize.height(), pageSize.width());
        }
        if (pageSize.isEmpty()) {
            painter.end();
            return fail(ErrorCode::InvalidDocument, QStringLiteral("The PDF page has no size"),
                        QString::number(page + 1));
        }

        const double scale = std::min(printable.width() / pageSize.width(),
                                      printable.height() / pageSize.height());
        QSize target(std::max(1, qRound(pageSize.width() * scale)),
                     std::max(1, qRound(pageSize.height() * scale)));
        if (options.maxRenderDimension > 0
            && (target.width() > options.maxRenderDimension
                || target.height() > options.maxRenderDimension)) {
            target.scale(QSize(options.maxRenderDimension, options.maxRenderDimension),
                         Qt::KeepAspectRatio);
        }

        PageRenderRequest request;
        request.documentPath = pdfPath;
        request.pageIndex = page;
        request.targetSize = target;
        request.rotation = rotation;

        QImage image;
        if (const std::optional<QImage> cached = cache.get(request.cacheKey())) {
            image = *cached;
        } else {
            QPdfDocumentRenderOptions renderOptions;
            renderOptions.setRotation(
                static_cast<QPdfDocumentRenderOptions::Rotation>(rotation / 90));
            image = document.render(page, target, renderOptions);
            if (!image.isNull()) {
                cache.insert(request.cacheKey(), image);
            }
        }

        if (image.isNull()) {
            painter.end();
            return fail(ErrorCode::General, QStringLiteral("Could not render the PDF page"),
                        QString::number(page + 1));
        }

        const QPointF origin(printable.x() + (printable.width() - image.width()) / 2.0,
                             printable.y() + (printable.height() - image.height()) / 2.0);
        painter.drawImage(origin, image);
        ++pagesPrinted;
    }

    painter.end();
    return PrintOutcome{QString(), pageCount, pagesPrinted};
#else
    Q_UNUSED(pdfPath);
    Q_UNUSED(device);
    Q_UNUSED(printable);
    Q_UNUSED(options);
    Q_UNUSED(stopToken);
    return fail(ErrorCode::UnsupportedFormat, QStringLiteral("PDF printing is unavailable"),
                QStringLiteral("This build was configured without Qt PDF."));
#endif
}

} // namespace

PrintResult PrintPipeline::printPdf(const QString &pdfPath, QPrinter &printer,
                                    std::stop_token stopToken)
{
    applyLayout(printer, m_options);
    const QRectF printable = printer.pageRect(QPrinter::DevicePixel);
    if (printable.isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("The printer has no printable area"),
                    printer.printerName());
    }
    PrintResult result = renderPdfDocument(pdfPath, printer, printable, m_options, stopToken);
    if (!result) {
        return result;
    }
    return finishJob(printer, result->pageCount, result->pagesPrinted);
}

PrintResult PrintPipeline::printPdfToFile(const QString &pdfPath, const QString &outputPath,
                                          std::stop_token stopToken)
{
    if (outputPath.isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("No output path was given"));
    }

    // QPdfWriter never contacts the printing subsystem, so exporting a PDF
    // cannot wait on a printer or pop up a connection dialog.
    QPdfWriter writer(outputPath);
    writer.setPageSize(m_options.pageSize);
    writer.setPageMargins(m_options.margins, QPageLayout::Point);
    writer.setResolution(300);
    const QRectF printable = writer.pageLayout().paintRectPixels(writer.resolution());

    PrintResult result = renderPdfDocument(pdfPath, writer, printable, m_options, stopToken);
    if (!result) {
        return result;
    }
    const QFileInfo info(outputPath);
    if (!info.exists() || info.size() <= 0) {
        return fail(ErrorCode::General, QStringLiteral("The PDF output was not written"),
                    outputPath);
    }
    result->outputPath = outputPath;
    return result;
}

PrintResult PrintPipeline::printText(const QTextDocument &document, QPrinter &printer,
                                     std::stop_token stopToken)
{
    applyLayout(printer, m_options);

    const QRectF printable = printer.pageRect(QPrinter::DevicePixel);
    if (printable.isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("The printer has no printable area"),
                    printer.printerName());
    }

    PrintResult result = printTextToDevice(document, printer, printable, stopToken);
    if (!result) {
        return result;
    }
    return finishJob(printer, result->pageCount, result->pagesPrinted);
}

PrintResult PrintPipeline::printTextToDevice(const QTextDocument &document,
                                             QPagedPaintDevice &device,
                                             const QRectF &printable,
                                             std::stop_token stopToken)
{
    if (stopToken.stop_requested()) {
        return cancelled();
    }
    if (printable.isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("The device has no printable area"));
    }

    const std::unique_ptr<QTextDocument> layout(document.clone());
    if (!layout) {
        return fail(ErrorCode::General, QStringLiteral("Could not lay out the text"));
    }
    const QSizeF pageSize = printable.size();
    layout->setPageSize(pageSize);
    const int pageCount = qMax(1, layout->pageCount());

    const Result<QList<int>> parsed = parsePageRanges(m_options.pageRanges, pageCount);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    const QList<int> pages = *parsed;
    if (pages.isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("No pages were selected"));
    }

    QAbstractTextDocumentLayout *textLayout = layout->documentLayout();
    QPainter painter;
    if (!painter.begin(&device)) {
        return fail(ErrorCode::General, QStringLiteral("Could not start the print job"));
    }

    int pagesPrinted = 0;
    for (const int page : pages) {
        if (pagesPrinted > 0 && !device.newPage()) {
            painter.end();
            return fail(ErrorCode::General, QStringLiteral("Could not start a new printed page"),
                        QString::number(pagesPrinted + 1));
        }
        if (stopToken.stop_requested()) {
            painter.end();
            return cancelled();
        }

        QAbstractTextDocumentLayout::PaintContext context;
        context.clip = QRectF(0, page * pageSize.height(), pageSize.width(), pageSize.height());

        painter.save();
        painter.translate(printable.topLeft());
        painter.setClipRect(QRectF(QPointF(0, 0), pageSize));
        painter.translate(0, -page * pageSize.height());
        textLayout->draw(&painter, context);
        painter.restore();
        ++pagesPrinted;
    }

    painter.end();
    return PrintOutcome{QString(), pageCount, pagesPrinted};
}

PrintResult PrintPipeline::printTextToFile(const QTextDocument &document,
                                           const QString &outputPath,
                                           std::stop_token stopToken)
{
    if (outputPath.isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("No output path was given"));
    }

    // QPdfWriter keeps text export entirely inside the PDF engine, with no
    // printer discovery or spooler interaction.
    QPdfWriter writer(outputPath);
    writer.setPageSize(m_options.pageSize);
    writer.setPageMargins(m_options.margins, QPageLayout::Point);
    const QRectF printable = writer.pageLayout().paintRectPixels(writer.resolution());

    PrintResult result = printTextToDevice(document, writer, printable, stopToken);
    if (!result) {
        return result;
    }

    const QFileInfo info(outputPath);
    if (!info.exists() || info.size() <= 0) {
        return fail(ErrorCode::General, QStringLiteral("The text output was not written"),
                    outputPath);
    }
    result->outputPath = outputPath;
    return result;
}

} // namespace averunie
