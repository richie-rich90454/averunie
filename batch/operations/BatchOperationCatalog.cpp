#include "BatchOperationCatalog.h"

#include <utility>

#include "pdf/compression/PdfCompressor.h"
#include "pdf/operations/PdfOperations.h"
#include "pdf/validation/PdfValidator.h"
#include "processing/ocr/OcrEngine.h"

namespace averunie {
namespace {

BatchOperation makeOperation(QString id, QString displayName, QString description,
                             BatchInputKind inputKind, QString outputExtension,
                             bool requiresQpdf = false, bool requiresOcr = false,
                             bool requiresGhostscript = false,
                             bool requiresPdfRendering = false)
{
    BatchOperation operation;
    operation.id = std::move(id);
    operation.displayName = std::move(displayName);
    operation.description = std::move(description);
    operation.inputKind = inputKind;
    operation.outputExtension = std::move(outputExtension);
    operation.requiresQpdf = requiresQpdf;
    operation.requiresOcr = requiresOcr;
    operation.requiresGhostscript = requiresGhostscript;
    operation.requiresPdfRendering = requiresPdfRendering;
    return operation;
}

} // namespace

QString batchInputKindName(BatchInputKind kind)
{
    switch (kind) {
    case BatchInputKind::Document:
        return QStringLiteral("Document");
    case BatchInputKind::Pdf:
        return QStringLiteral("PDF");
    }
    return QStringLiteral("Unknown");
}

QVector<BatchOperation> BatchOperationCatalog::operations()
{
    return {
        makeOperation(QStringLiteral("extract-text"), QStringLiteral("Extract text"),
                      QStringLiteral("Write the document's reading-order text to a plain text file."),
                      BatchInputKind::Document, QStringLiteral("txt")),
        makeOperation(QStringLiteral("export-html"), QStringLiteral("Export accessible HTML"),
                      QStringLiteral("Write a structured HTML document with headings, tables, and image alternative text."),
                      BatchInputKind::Document, QStringLiteral("html")),
        makeOperation(QStringLiteral("export-markdown"), QStringLiteral("Export Markdown"),
                      QStringLiteral("Write headings, lists, and tables as Markdown."),
                      BatchInputKind::Document, QStringLiteral("md")),
        makeOperation(QStringLiteral("export-json"), QStringLiteral("Export JSON"),
                      QStringLiteral("Write metadata, pages, and blocks as a JSON object."),
                      BatchInputKind::Document, QStringLiteral("json")),
        makeOperation(QStringLiteral("accessibility-report"),
                      QStringLiteral("Accessibility report"),
                      QStringLiteral("Summarize accessibility findings and processing notes as Markdown."),
                      BatchInputKind::Document, QStringLiteral("md")),
        makeOperation(QStringLiteral("compress-pdf"), QStringLiteral("Compress PDF"),
                      QStringLiteral("Optimize PDF structure with qpdf. Image downsampling needs Ghostscript and a lossy preset."),
                      BatchInputKind::Pdf, QStringLiteral("pdf"), true),
        makeOperation(QStringLiteral("ocr-to-text"), QStringLiteral("OCR pages to text"),
                      QStringLiteral("Render every PDF page and write the recognized text."),
                      BatchInputKind::Pdf, QStringLiteral("txt"), false, true, false, true),
        makeOperation(QStringLiteral("searchable-pdf"), QStringLiteral("Searchable PDF"),
                      QStringLiteral("Keep each page image and add an invisible recognized text layer."),
                      BatchInputKind::Document, QStringLiteral("pdf"), false, true, false, true),
    };
}

std::optional<BatchOperation> BatchOperationCatalog::find(const QString &id)
{
    for (const BatchOperation &operation : operations()) {
        if (operation.id == id) {
            return operation;
        }
    }
    return std::nullopt;
}

bool BatchOperationCatalog::isAvailable(const BatchOperation &operation, QString *reason)
{
    const auto reject = [reason](const QString &text) {
        if (reason != nullptr) {
            *reason = text;
        }
        return false;
    };

    if (operation.requiresQpdf && !PdfOperations::isAvailable()) {
        return reject(PdfOperations::unavailableReason());
    }

    if (operation.requiresOcr) {
        OcrEngine engine;
        if (!engine.isAvailable()) {
            QString detail = engine.unavailableReason();
            if (detail.isEmpty()) {
                detail = QStringLiteral("No OCR engine is compiled into this build.");
            }
            return reject(detail);
        }
    }

    if (operation.requiresGhostscript && PdfCompressor::findGhostscript().isEmpty()) {
        return reject(QStringLiteral("Ghostscript was not found on this system."));
    }

    if (operation.requiresPdfRendering && !PdfValidator::isQtPdfAvailable()) {
        return reject(QStringLiteral(
            "This build has no Qt PDF support, so PDF pages cannot be rendered."));
    }

    if (reason != nullptr) {
        reason->clear();
    }
    return true;
}

QStringList BatchOperationCatalog::availableIds()
{
    QStringList ids;
    for (const BatchOperation &operation : operations()) {
        if (isAvailable(operation)) {
            ids << operation.id;
        }
    }
    return ids;
}

} // namespace averunie
