#pragma once

#include <QList>
#include <QMarginsF>
#include <QPageSize>
#include <QString>

#include <stop_token>

#include "core/errors/Result.h"

class QPagedPaintDevice;
class QPrinter;
class QRectF;
class QTextDocument;

namespace averunie {

/// How a print job is laid out. Defaults target an A4 sheet with ordinary
/// office margins, rendering every page.
struct PrintOptions
{
    /// 1-based page ranges as typed by a user, for example "1-3,5,8-".
    /// Empty means every page.
    QString pageRanges;
    QPageSize pageSize{QPageSize::A4};
    QMarginsF margins{10.0, 10.0, 10.0, 10.0}; // points
    /// Extra clockwise rotation applied to every rendered page.
    int rotationDegrees = 0;
    /// Byte budget of the rendered-page cache. Only a few pages are ever
    /// resident, even for a thousand-page document.
    qint64 cacheBudgetBytes = 64LL * 1024 * 1024;
    /// Upper bound on either side of a rendered page bitmap. The printable
    /// area is fitted first; this cap only prevents huge bitmaps at very high
    /// printer resolutions.
    int maxRenderDimension = 2048;
};

/// Successful print job summary.
struct PrintOutcome
{
    /// Output file for PDF output, otherwise the printer name.
    QString outputPath;
    /// Pages in the source document.
    int pageCount = 0;
    /// Pages actually sent to the device.
    int pagesPrinted = 0;
};

using PrintResult = Result<PrintOutcome>;

/// Turns a document into pages on a QPrinter. PDF documents are rendered one
/// page at a time through a bounded cache; text is laid out with
/// QTextDocument. Cancellation is checked between pages.
///
/// Printing to QPrinter::PdfFormat writes a real PDF file, which is how the
/// unit tests exercise the pipeline without a physical printer.
class PrintPipeline
{
public:
    explicit PrintPipeline(PrintOptions options = {});

    [[nodiscard]] const PrintOptions &options() const { return m_options; }
    void setOptions(const PrintOptions &options) { m_options = options; }

    /// Expands 1-based ranges ("1-3,5") to 0-based page indexes. An empty
    /// string selects every page. Fails on malformed, reversed, zero, or
    /// out-of-bounds ranges.
    [[nodiscard]] static Result<QList<int>> parsePageRanges(const QString &ranges,
                                                           int pageCount);

    /// Prints the PDF at @p pdfPath. Requires Qt PDF support.
    PrintResult printPdf(const QString &pdfPath, QPrinter &printer,
                         std::stop_token stopToken = {});

    /// Convenience overload that prints a PDF into a new PDF file.
    PrintResult printPdfToFile(const QString &pdfPath, const QString &outputPath,
                               std::stop_token stopToken = {});

    /// Prints text laid out by @p document. The document is not modified.
    PrintResult printText(const QTextDocument &document, QPrinter &printer,
                          std::stop_token stopToken = {});

    /// Prints text onto an already configured paged device. @p printable is
    /// the device's printable area in device pixels. printText and
    /// printTextToFile build on this, and custom devices can use it directly.
    PrintResult printTextToDevice(const QTextDocument &document, QPagedPaintDevice &device,
                                  const QRectF &printable, std::stop_token stopToken = {});

    /// Convenience overload that prints text into a new PDF file.
    PrintResult printTextToFile(const QTextDocument &document, const QString &outputPath,
                                std::stop_token stopToken = {});

private:
    PrintOptions m_options;
};

} // namespace averunie
