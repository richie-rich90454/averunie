#include "PdfOperations.h"

#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

#include "pdf/attachments/PageLabels.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/Pl_Flate.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace averunie {
namespace {

#ifdef AVERUNIE_HAVE_QPDF

using PageHelper = QPDFPageObjectHelper;

std::unexpected<Error> canceled()
{
    return fail(QStringLiteral("Operation canceled"),
                QStringLiteral("No output was written."));
}

template <typename T, typename Function>
Result<T> guard(Function &&function)
{
    try {
        return function();
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The PDF operation failed"),
                    QString::fromUtf8(exception.what()));
    }
}

void openInput(QPDF &pdf, const QString &path)
{
    const std::string filename = path.toStdString();
    pdf.processFile(filename.c_str());
}

std::vector<PageHelper> pagesOf(QPDF &pdf)
{
    QPDFPageDocumentHelper helper(pdf);
    helper.pushInheritedAttributesToPage();
    return helper.getAllPages();
}

/// Rebuilds the page tree in the given order inside the same document.
///
/// The page objects are removed and re-added, never copied into a new file:
/// the catalog, the trailer, the outline, the form tree and every page
/// dictionary stay the same objects, so document-level structure survives a
/// pure page reordering. Repeating a handle duplicates the page, because qpdf
/// shallow-copies a page that is already in the tree.
void rewritePageOrder(QPDF &pdf, const std::vector<PageHelper> &ordered)
{
    QPDFPageDocumentHelper helper(pdf);
    helper.pushInheritedAttributesToPage();
    const std::vector<PageHelper> current = helper.getAllPages();
    for (const PageHelper &page : current) {
        helper.removePage(page);
    }
    for (const PageHelper &page : ordered) {
        helper.addPage(page, false);
    }
}

/// True when the diff shows that the operation removed pages on purpose.
bool removedPages(const PreservationDiff &diff)
{
    for (const PreservationFinding &finding : diff.findings) {
        if (finding.item == QLatin1String("Pages")
            && finding.state == PreservationState::Expected
            && finding.before.toInt() > finding.after.toInt()) {
            return true;
        }
    }
    return false;
}

/// Reclassifies losses that a page-removing operation cannot avoid.
///
/// Outline entries, links, form fields and annotations are bound to the pages
/// that carry them. Once pages are removed, the entries that pointed at them
/// are gone by design, so reporting them as unexplained losses would be
/// dishonest in the other direction. Attachments, language and metadata are
/// not page-bound and stay Lost when they disappear.
void classifyPageBoundLosses(PreservationDiff &diff, const QString &operation)
{
    if (!removedPages(diff)) {
        return;
    }
    for (PreservationFinding &finding : diff.findings) {
        if (finding.state != PreservationState::Lost) {
            continue;
        }
        if (finding.item != QLatin1String("Outline entries")
            && finding.item != QLatin1String("Link annotations")
            && finding.item != QLatin1String("Form fields")
            && finding.item != QLatin1String("Annotations")) {
            continue;
        }
        finding.state = PreservationState::Expected;
        finding.explanation += QStringLiteral(
            " The %1 removed pages, so structure tied to them is expected to disappear.")
            .arg(operation);
    }
}

Status ensureOutputFolder(const QString &path)
{
    const QFileInfo info(path);
    if (!info.absoluteDir().exists()) {
        return fail(QStringLiteral("Output folder does not exist"),
                    info.absolutePath());
    }
    return {};
}

void writeOutput(QPDF &pdf, const QString &path)
{
    const std::string filename = path.toStdString();
    QPDFWriter writer(pdf, filename.c_str());
    Pl_Flate::setCompressionLevel(9);
    writer.setStreamDataMode(qpdf_s_compress);
    writer.write();
}

QVector<DocumentSnapshot> snapshotAll(const QStringList &paths)
{
    QVector<DocumentSnapshot> snapshots;
    snapshots.reserve(paths.size());
    for (const QString &path : paths) {
        const auto snapshot = DocumentPreservation::snapshot(path);
        if (snapshot) {
            snapshots.append(*snapshot);
        } else {
            DocumentSnapshot failed;
            failed.path = QFileInfo(path).absoluteFilePath();
            failed.opened = false;
            snapshots.append(failed);
        }
    }
    return snapshots;
}

/// Folds several input snapshots into one, so a merge can be compared with its
/// single output.
DocumentSnapshot combineSnapshots(const QVector<DocumentSnapshot> &snapshots)
{
    DocumentSnapshot combined;
    combined.opened = !snapshots.isEmpty();
    combined.pageCount = 0;
    bool metadataTaken = false;
    for (const DocumentSnapshot &snapshot : snapshots) {
        combined.opened = combined.opened && snapshot.opened;
        combined.pageCount += std::max(snapshot.pageCount, 0);
        combined.pageSizes += snapshot.pageSizes;
        combined.pageContentHashes += snapshot.pageContentHashes;
        combined.outlineEntryCount += snapshot.outlineEntryCount;
        combined.linkAnnotationCount += snapshot.linkAnnotationCount;
        combined.formFieldNames += snapshot.formFieldNames;
        combined.annotationKeys += snapshot.annotationKeys;
        combined.attachmentNames += snapshot.attachmentNames;
        combined.signatureFieldNames += snapshot.signatureFieldNames;
        if (combined.documentLanguage.isEmpty()) {
            combined.documentLanguage = snapshot.documentLanguage;
        }
        if (!metadataTaken && snapshot.opened) {
            combined.metadata = snapshot.metadata;
            metadataTaken = true;
        }
        if (combined.encryption == PdfEncryptionState::Unknown) {
            combined.encryption = snapshot.encryption;
        }
    }
    if (!snapshots.isEmpty()) {
        combined.path = snapshots.first().path;
    }
    return combined;
}


void rotatePage(PageHelper &page, int degrees)
{
    QPDFObjectHandle dictionary = page.getObjectHandle();
    int current = 0;
    if (dictionary.hasKey("/Rotate")) {
        const QPDFObjectHandle rotate = dictionary.getKey("/Rotate");
        if (rotate.isInteger()) {
            current = static_cast<int>(rotate.getIntValue());
        }
    }
    const int updated = ((current + degrees) % 360 + 360) % 360;
    dictionary.replaceKey("/Rotate", QPDFObjectHandle::newInteger(updated));
}

QPDFObjectHandle copyRectangle(const QPDFObjectHandle &source)
{
    QPDFObjectHandle result = QPDFObjectHandle::newArray();
    if (!source.isArray() || source.getArrayNItems() != 4) {
        result.appendItem(QPDFObjectHandle::newInteger(0));
        result.appendItem(QPDFObjectHandle::newInteger(0));
        result.appendItem(QPDFObjectHandle::newInteger(612));
        result.appendItem(QPDFObjectHandle::newInteger(792));
        return result;
    }
    for (int index = 0; index < 4; ++index) {
        const QPDFObjectHandle item = source.getArrayItem(index);
        if (item.isInteger()) {
            result.appendItem(QPDFObjectHandle::newInteger(item.getIntValue()));
        } else {
            result.appendItem(QPDFObjectHandle::newReal(std::to_string(item.getNumericValue())));
        }
    }
    return result;
}

void cropPage(PageHelper &page, const QMarginsF &margins)
{
    QPDFObjectHandle dictionary = page.getObjectHandle();
    QPDFObjectHandle box = dictionary.getKey("/CropBox");
    if (!box.isArray() || box.getArrayNItems() != 4) {
        box = dictionary.getKey("/MediaBox");
    }
    if (!box.isArray() || box.getArrayNItems() != 4) {
        throw std::runtime_error("The page has no usable page box.");
    }

    const double x1 = std::min(box.getArrayItem(0).getNumericValue(), box.getArrayItem(2).getNumericValue());
    const double y1 = std::min(box.getArrayItem(1).getNumericValue(), box.getArrayItem(3).getNumericValue());
    const double x2 = std::max(box.getArrayItem(0).getNumericValue(), box.getArrayItem(2).getNumericValue());
    const double y2 = std::max(box.getArrayItem(1).getNumericValue(), box.getArrayItem(3).getNumericValue());

    const double left = x1 + margins.left();
    const double bottom = y1 + margins.bottom();
    const double right = x2 - margins.right();
    const double top = y2 - margins.top();
    if (right <= left || top <= bottom) {
        throw std::runtime_error("The crop margins remove the whole page.");
    }

    QPDFObjectHandle cropped = QPDFObjectHandle::newArray();
    cropped.appendItem(QPDFObjectHandle::newReal(std::to_string(left)));
    cropped.appendItem(QPDFObjectHandle::newReal(std::to_string(bottom)));
    cropped.appendItem(QPDFObjectHandle::newReal(std::to_string(right)));
    cropped.appendItem(QPDFObjectHandle::newReal(std::to_string(top)));
    dictionary.replaceKey("/CropBox", cropped);
}

QPDFObjectHandle blankPage(QPDF &pdf, const QPDFObjectHandle &mediaBox)
{
    QPDFObjectHandle page = QPDFObjectHandle::newDictionary();
    page.replaceKey("/Type", QPDFObjectHandle::newName("/Page"));
    page.replaceKey("/MediaBox", copyRectangle(mediaBox));
    page.replaceKey("/Resources", QPDFObjectHandle::newDictionary());
    return pdf.makeIndirectObject(page);
}

QString uniqueOutputPath(const QDir &directory, const QString &baseName, const QString &suffix)
{
    QString candidate = directory.filePath(baseName + suffix);
    int counter = 1;
    while (QFileInfo::exists(candidate)) {
        candidate = directory.filePath(QStringLiteral("%1-%2%3").arg(baseName).arg(counter).arg(suffix));
        ++counter;
    }
    return candidate;
}

int pageCountOf(QPDF &pdf)
{
    QPDFPageDocumentHelper helper(pdf);
    return static_cast<int>(helper.getAllPages().size());
}

QPDFObjectHandle pageLabelDictionary(const PageLabelRange &range)
{
    QPDFObjectHandle dictionary = QPDFObjectHandle::newDictionary();
    switch (range.style) {
    case PageLabelStyle::Decimal:
        dictionary.replaceKey("/S", QPDFObjectHandle::newName("/D"));
        break;
    case PageLabelStyle::RomanUppercase:
        dictionary.replaceKey("/S", QPDFObjectHandle::newName("/R"));
        break;
    case PageLabelStyle::RomanLowercase:
        dictionary.replaceKey("/S", QPDFObjectHandle::newName("/r"));
        break;
    case PageLabelStyle::LettersUppercase:
        dictionary.replaceKey("/S", QPDFObjectHandle::newName("/A"));
        break;
    case PageLabelStyle::LettersLowercase:
        dictionary.replaceKey("/S", QPDFObjectHandle::newName("/a"));
        break;
    case PageLabelStyle::None:
        break;
    }
    if (!range.prefix.isEmpty()) {
        dictionary.replaceKey("/P", QPDFObjectHandle::newUnicodeString(range.prefix.toStdString()));
    }
    if (range.startNumber != 1) {
        dictionary.replaceKey("/St", QPDFObjectHandle::newInteger(range.startNumber));
    }
    return dictionary;
}

QString describeRange(const PageLabelRange &range)
{
    return QStringLiteral("page %1: %2%3 starting at %4")
        .arg(range.startPageIndex + 1)
        .arg(range.prefix, pageLabelStyleName(range.style))
        .arg(range.startNumber);
}

#endif // AVERUNIE_HAVE_QPDF

[[maybe_unused]] std::unexpected<Error> qpdfUnavailable()
{
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF processing is not available"),
                PdfOperations::unavailableReason());
}

} // namespace

bool PdfOperations::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfOperations::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral("This build was compiled without qpdf. Install qpdf and rebuild to enable PDF page operations.");
#endif
}

Result<int> PdfOperations::pageCount(const QString &path)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(path);
    return qpdfUnavailable();
#else
    return guard<int>([&path]() -> Result<int> {
        if (!QFileInfo(path).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), path);
        }
        QPDF pdf;
        openInput(pdf, path);
        return static_cast<int>(pagesOf(pdf).size());
    });
#endif
}

void PdfOperations::recordPreservation(PageOperation operation,
                                       const QVector<DocumentSnapshot> &inputs,
                                       const QStringList &outputs,
                                       const QVector<int> &expectedPageCounts)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(operation);
    Q_UNUSED(inputs);
    Q_UNUSED(outputs);
    Q_UNUSED(expectedPageCounts);
#else
    const DocumentSnapshot before = combineSnapshots(inputs);
    for (int index = 0; index < outputs.size(); ++index) {
        OperationPreservation report;
        report.operation = operation;
        for (const DocumentSnapshot &input : inputs) {
            report.inputPaths << input.path;
        }
        report.outputPaths << outputs.at(index);

        PreservationExpectation expectation;
        expectation.operation = pageOperationName(operation);
        expectation.expectedPageCount = expectedPageCounts.value(index, -1);

        const auto after = DocumentPreservation::snapshot(outputs.at(index));
        if (after) {
            report.diff = DocumentPreservation::compare(before, *after, expectation);
            classifyPageBoundLosses(report.diff, expectation.operation);
        } else {
            report.diff.operation = expectation.operation;
            report.diff.checked = false;
            report.diff.findings.append(PreservationFinding{
                QStringLiteral("Document"), PreservationState::Changed, QString(), QString(),
                QStringLiteral("The output could not be inspected: %1")
                    .arg(after.error().toString())});
        }
        m_preservationReports.append(report);
    }
#endif
}

Status PdfOperations::merge(const MergeRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        for (const QString &input : request.inputs) {
            if (!QFileInfo(input).isFile()) {
                return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), input);
            }
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF output;
        output.emptyPDF();
        QPDFPageDocumentHelper outputPages(output);

        for (const QString &input : request.inputs) {
            if (m_cancelRequested.load()) {
                return canceled();
            }
            QPDF source;
            openInput(source, input);
            QPDFPageDocumentHelper sourcePages(source);
            const auto pages = sourcePages.getAllPages();
            for (const PageHelper &page : pages) {
                if (m_cancelRequested.load()) {
                    return canceled();
                }
                outputPages.addPage(page, false);
            }
        }

        if (outputPages.getAllPages().empty()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The merged PDF would have no pages"),
                        QStringLiteral("Add at least one PDF with pages."));
        }

        writeOutput(output, request.outputPath);
        const QVector<DocumentSnapshot> inputs = snapshotAll(request.inputs);
        int expectedPages = 0;
        for (const DocumentSnapshot &input : inputs) {
            expectedPages += std::max(input.pageCount, 0);
        }
        recordPreservation(PageOperation::Merge, inputs, {request.outputPath}, {expectedPages});
        return {};
    });
#endif
}

Result<QStringList> PdfOperations::split(const SplitRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    return guard<QStringList>([this, &request]() -> Result<QStringList> {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        const QDir directory(request.outputDirectory);
        if (!directory.exists()) {
            return fail(QStringLiteral("Output folder does not exist"), request.outputDirectory);
        }

        QPDF source;
        openInput(source, request.inputPath);
        const auto pages = pagesOf(source);
        const int total = static_cast<int>(pages.size());
        if (total == 0) {
            return fail(ErrorCode::InvalidDocument, QStringLiteral("The PDF has no pages"), request.inputPath);
        }

        const QFileInfo inputInfo(request.inputPath);
        const QString baseName = inputInfo.completeBaseName();
        const QVector<DocumentSnapshot> inputs = snapshotAll({request.inputPath});
        QStringList created;
        for (int start = 0; start < total; start += request.pagesPerFile) {
            if (m_cancelRequested.load()) {
                return canceled();
            }
            const int end = std::min(start + request.pagesPerFile, total);

            QPDF output;
            output.emptyPDF();
            QPDFPageDocumentHelper outputPages(output);
            for (int index = start; index < end; ++index) {
                outputPages.addPage(pages.at(static_cast<std::size_t>(index)), false);
            }

            const QString suffix = QStringLiteral("_pages_%1-%2.pdf").arg(start + 1).arg(end);
            const QString path = uniqueOutputPath(directory, baseName, suffix);
            writeOutput(output, path);
            recordPreservation(PageOperation::Split, inputs, {path}, {end - start});
            created.append(path);
        }
        return created;
    });
#endif
}

Status PdfOperations::extract(const ExtractRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF source;
        openInput(source, request.inputPath);
        const auto pages = pagesOf(source);
        const int total = static_cast<int>(pages.size());
        if (!request.range.fits(total)) {
            return fail(QStringLiteral("Page range does not fit this document"),
                        QStringLiteral("The PDF has %1 pages.").arg(total));
        }

        QPDF output;
        output.emptyPDF();
        QPDFPageDocumentHelper outputPages(output);
        for (const int index : request.range.pages()) {
            if (m_cancelRequested.load()) {
                return canceled();
            }
            outputPages.addPage(pages.at(static_cast<std::size_t>(index)), false);
        }
        writeOutput(output, request.outputPath);
        recordPreservation(PageOperation::Extract, snapshotAll({request.inputPath}),
                           {request.outputPath}, {request.range.count()});
        return {};
    });
#endif
}

Status PdfOperations::reorder(const ReorderRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF source;
        openInput(source, request.inputPath);
        const auto pages = pagesOf(source);
        const int total = static_cast<int>(pages.size());
        if (request.order.size() != total) {
            return fail(QStringLiteral("Page order is incomplete"),
                        QStringLiteral("List all %1 pages exactly once.").arg(total));
        }
        QSet<int> seen;
        for (const int page : request.order) {
            if (page < 1 || page > total) {
                return fail(QStringLiteral("Page is out of bounds"),
                            QStringLiteral("Page %1 does not exist; the document has %2 pages.")
                                .arg(page)
                                .arg(total));
            }
            if (seen.contains(page)) {
                return fail(QStringLiteral("Duplicate page number"),
                            QStringLiteral("Page %1 appears more than once.").arg(page));
            }
            seen.insert(page);
        }

        std::vector<PageHelper> ordered;
        ordered.reserve(pages.size());
        for (const int page : request.order) {
            if (m_cancelRequested.load()) {
                return canceled();
            }
            ordered.push_back(pages.at(static_cast<std::size_t>(page - 1)));
        }
        rewritePageOrder(source, ordered);
        writeOutput(source, request.outputPath);
        recordPreservation(PageOperation::Reorder, snapshotAll({request.inputPath}),
                           {request.outputPath}, {total});
        return {};
    });
#endif
}

Status PdfOperations::rotate(const RotateRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF source;
        openInput(source, request.inputPath);
        const auto pages = pagesOf(source);
        const int total = static_cast<int>(pages.size());
        if (!request.range.fits(total)) {
            return fail(QStringLiteral("Page range does not fit this document"),
                        QStringLiteral("The PDF has %1 pages.").arg(total));
        }

        // Rotate the pages of the document itself instead of rebuilding it from
        // an empty file: the outline, form tree, attachments, language and
        // metadata live on the catalog and must survive the operation.
        for (const int index : request.range.pages()) {
            if (m_cancelRequested.load()) {
                return canceled();
            }
            PageHelper page = pages.at(static_cast<std::size_t>(index));
            rotatePage(page, request.degrees);
        }
        writeOutput(source, request.outputPath);
        recordPreservation(PageOperation::Rotate, snapshotAll({request.inputPath}),
                           {request.outputPath}, {total});
        return {};
    });
#endif
}

Status PdfOperations::removePages(const DeleteRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF source;
        openInput(source, request.inputPath);
        const auto pages = pagesOf(source);
        const int total = static_cast<int>(pages.size());
        if (!request.range.fits(total)) {
            return fail(QStringLiteral("Page range does not fit this document"),
                        QStringLiteral("The PDF has %1 pages.").arg(total));
        }
        if (request.range.count() >= total) {
            return fail(QStringLiteral("Cannot delete every page"),
                        QStringLiteral("Keep at least one page."));
        }

        QPDF output;
        output.emptyPDF();
        QPDFPageDocumentHelper outputPages(output);
        for (int index = 0; index < total; ++index) {
            if (request.range.contains(index)) {
                continue;
            }
            if (m_cancelRequested.load()) {
                return canceled();
            }
            outputPages.addPage(pages.at(static_cast<std::size_t>(index)), false);
        }
        writeOutput(output, request.outputPath);
        recordPreservation(PageOperation::Delete, snapshotAll({request.inputPath}),
                           {request.outputPath}, {total - request.range.count()});
        return {};
    });
#endif
}

Status PdfOperations::duplicate(const DuplicateRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF source;
        openInput(source, request.inputPath);
        const auto pages = pagesOf(source);
        const int total = static_cast<int>(pages.size());
        if (!request.range.fits(total)) {
            return fail(QStringLiteral("Page range does not fit this document"),
                        QStringLiteral("The PDF has %1 pages.").arg(total));
        }

        std::vector<PageHelper> ordered;
        ordered.reserve(pages.size());
        for (int index = 0; index < static_cast<int>(pages.size()); ++index) {
            const PageHelper page = pages.at(static_cast<std::size_t>(index));
            if (m_cancelRequested.load()) {
                return canceled();
            }
            ordered.push_back(page);
            if (request.range.contains(index)) {
                for (int copy = 0; copy < request.copies; ++copy) {
                    if (m_cancelRequested.load()) {
                        return canceled();
                    }
                    ordered.push_back(page);
                }
            }
        }
        rewritePageOrder(source, ordered);
        writeOutput(source, request.outputPath);
        recordPreservation(PageOperation::Duplicate, snapshotAll({request.inputPath}),
                           {request.outputPath}, {total + request.range.count() * request.copies});
        return {};
    });
#endif
}

Status PdfOperations::insertBlank(const InsertBlankRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF source;
        openInput(source, request.inputPath);
        const auto pages = pagesOf(source);
        const int total = static_cast<int>(pages.size());

        QMap<int, int> insertAt;
        for (const int page : request.beforePages) {
            if (page < 1 || page > total + 1) {
                return fail(QStringLiteral("Insertion point is out of bounds"),
                            QStringLiteral("Use a page between 1 and %1.").arg(total + 1));
            }
            insertAt[page] += request.count;
        }

        std::vector<PageHelper> ordered;
        ordered.reserve(pages.size());

        auto insertBlanks = [&](int position, const QPDFObjectHandle &mediaBox) -> Status {
            for (int copy = 0; copy < insertAt.value(position); ++copy) {
                if (m_cancelRequested.load()) {
                    return canceled();
                }
                ordered.push_back(PageHelper(blankPage(source, mediaBox)));
            }
            return {};
        };

        for (int index = 0; index < total; ++index) {
            PageHelper page = pages.at(static_cast<std::size_t>(index));
            if (const Status status = insertBlanks(index + 1, page.getObjectHandle().getKey("/MediaBox")); !status) {
                return status;
            }
            if (m_cancelRequested.load()) {
                return canceled();
            }
            ordered.push_back(page);
        }
        QPDFObjectHandle lastBox;
        if (total > 0) {
            PageHelper lastPage = pages.back();
            lastBox = lastPage.getObjectHandle().getKey("/MediaBox");
        }
        if (const Status status = insertBlanks(total + 1, lastBox); !status) {
            return status;
        }

        rewritePageOrder(source, ordered);
        writeOutput(source, request.outputPath);
        recordPreservation(PageOperation::InsertBlank, snapshotAll({request.inputPath}),
                           {request.outputPath},
                           {total + static_cast<int>(request.beforePages.size()) * request.count});
        return {};
    });
#endif
}

Status PdfOperations::reverse(const ReverseRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF source;
        openInput(source, request.inputPath);
        const auto pages = pagesOf(source);
        const int total = static_cast<int>(pages.size());
        if (!request.range.fits(total)) {
            return fail(QStringLiteral("Page range does not fit this document"),
                        QStringLiteral("The PDF has %1 pages.").arg(total));
        }

        QVector<int> order;
        order.reserve(total);
        for (int index = 0; index < total; ++index) {
            order.append(index);
        }
        QVector<int> positions;
        for (int index = 0; index < total; ++index) {
            if (request.range.contains(index)) {
                positions.append(index);
            }
        }
        for (int left = 0, right = static_cast<int>(positions.size()) - 1; left < right; ++left, --right) {
            std::swap(order[positions.at(left)], order[positions.at(right)]);
        }

        std::vector<PageHelper> ordered;
        ordered.reserve(pages.size());
        for (const int index : order) {
            if (m_cancelRequested.load()) {
                return canceled();
            }
            ordered.push_back(pages.at(static_cast<std::size_t>(index)));
        }
        rewritePageOrder(source, ordered);
        writeOutput(source, request.outputPath);
        recordPreservation(PageOperation::Reverse, snapshotAll({request.inputPath}),
                           {request.outputPath}, {total});
        return {};
    });
#endif
}

Status PdfOperations::crop(const CropRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF source;
        openInput(source, request.inputPath);
        const auto pages = pagesOf(source);
        const int total = static_cast<int>(pages.size());
        if (!request.range.fits(total)) {
            return fail(QStringLiteral("Page range does not fit this document"),
                        QStringLiteral("The PDF has %1 pages.").arg(total));
        }

        // Crop the pages of the document itself so the catalog-level structure
        // survives unchanged.
        for (const int index : request.range.pages()) {
            if (m_cancelRequested.load()) {
                return canceled();
            }
            PageHelper page = pages.at(static_cast<std::size_t>(index));
            cropPage(page, request.margins);
        }
        writeOutput(source, request.outputPath);
        recordPreservation(PageOperation::Crop, snapshotAll({request.inputPath}),
                           {request.outputPath}, {total});
        return {};
    });
#endif
}

Status PdfOperations::setPageLabels(const SetPageLabelsRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return status;
    }
    return guard<void>([this, &request]() -> Status {
        m_preservationReports.clear();
        if (!QFileInfo(request.inputPath).isFile()) {
            return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
        }
        if (const Status status = ensureOutputFolder(request.outputPath); !status) {
            return status;
        }

        QPDF source;
        const std::string filename = request.inputPath.toStdString();
        const std::string secret = request.password.toStdString();
        source.processFile(filename.c_str(), secret.c_str());

        const int total = pageCountOf(source);
        if (const Status status = request.validateForPageCount(total); !status) {
            return status;
        }

        const QVector<PageLabelRange> ranges = request.normalizedRanges();
        QPDFObjectHandle numbers = QPDFObjectHandle::newArray();
        for (const PageLabelRange &range : ranges) {
            numbers.appendItem(QPDFObjectHandle::newInteger(range.startPageIndex));
            numbers.appendItem(pageLabelDictionary(range));
        }
        QPDFObjectHandle labels = QPDFObjectHandle::newDictionary();
        labels.replaceKey("/Nums", numbers);
        source.getRoot().replaceKey("/PageLabels", source.makeIndirectObject(labels));

        if (m_cancelRequested.load()) {
            return canceled();
        }
        writeOutput(source, request.outputPath);
        recordPreservation(PageOperation::PageLabels, snapshotAll({request.inputPath}),
                           {request.outputPath}, {total});

        // Reopen the written file instead of trusting the writer.
        QPDF check;
        const std::string outputName = request.outputPath.toStdString();
        check.processFile(outputName.c_str(), secret.c_str());
        const int checkTotal = pageCountOf(check);
        if (checkTotal != total) {
            return fail(QStringLiteral("The output did not validate"),
                        QStringLiteral("It has %1 pages instead of %2.").arg(checkTotal).arg(total));
        }

        // Read the labels back through the same reader the UI uses.
        PageLabelRequest readRequest;
        readRequest.path = request.outputPath;
        readRequest.password = request.password;
        const Result<PageLabelMapping> readBack = PageLabelReader::read(readRequest);
        if (!readBack) {
            return fail(QStringLiteral("The output did not validate"), readBack.error().toString());
        }
        if (!readBack->inspected) {
            return fail(QStringLiteral("The output did not validate"),
                        readBack->reason.isEmpty()
                            ? QStringLiteral("The page labels could not be read back.")
                            : readBack->reason);
        }
        if (readBack->ranges.size() != ranges.size()) {
            return fail(QStringLiteral("The output did not validate"),
                        QStringLiteral("Expected %1 label range(s) but read back %2.")
                            .arg(ranges.size())
                            .arg(readBack->ranges.size()));
        }
        for (int index = 0; index < ranges.size(); ++index) {
            const PageLabelRange &expected = ranges.at(index);
            const PageLabelRange &actual = readBack->ranges.at(index);
            if (expected.startPageIndex != actual.startPageIndex
                || expected.style != actual.style
                || expected.prefix != actual.prefix
                || expected.startNumber != actual.startNumber) {
                return fail(QStringLiteral("The output did not validate"),
                            QStringLiteral("Range %1 read back as %2.")
                                .arg(describeRange(expected), describeRange(actual)));
            }
        }

        PageLabelMapping expectedMapping;
        expectedMapping.pageCount = total;
        expectedMapping.inspected = true;
        expectedMapping.ranges = ranges;
        for (int page = 0; page < total; ++page) {
            const QString expected = expectedMapping.labelForPage(page);
            const QString actual = readBack->labelForPage(page);
            if (expected != actual) {
                return fail(QStringLiteral("The output did not validate"),
                            QStringLiteral("Page %1 reads \"%2\" but \"%3\" was expected.")
                                .arg(page + 1)
                                .arg(actual, expected));
            }
        }
        return {};
    });
#endif
}

} // namespace averunie


