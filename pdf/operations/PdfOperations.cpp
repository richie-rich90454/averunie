#include "PdfOperations.h"

#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <exception>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "pdf/attachments/PageLabels.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFOutlineDocumentHelper.hh>
#include <qpdf/QPDFOutlineObjectHelper.hh>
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

constexpr int kMaxOutlineDepth = 64;

/// One bookmark read from an input document. `pageIndex` is 0-based within
/// that document, or -1 when the destination could not be resolved.
struct OutlineNode
{
    QString title;
    int pageIndex = -1;
    std::vector<OutlineNode> children;
};

/// The outline of one merge input plus where its pages start in the output.
struct InputOutline
{
    QString title;
    int pageOffset = 0;
    int pageCount = 0;
    std::vector<OutlineNode> items;
};

QString pdfText(QPDFObjectHandle object)
{
    if (!object.isString()) {
        return {};
    }
    try {
        return QString::fromStdString(object.getUTF8Value()).trimmed();
    } catch (const std::exception &) {
        return QString::fromStdString(object.getStringValue()).trimmed();
    }
}

std::map<QPDFObjGen, int> pageIndexMap(const std::vector<PageHelper> &pages)
{
    std::map<QPDFObjGen, int> index;
    for (int position = 0; position < static_cast<int>(pages.size()); ++position) {
        const QPDFObjectHandle object = pages.at(static_cast<std::size_t>(position)).getObjectHandle();
        if (object.isIndirect()) {
            index.emplace(object.getObjGen(), position);
        }
    }
    return index;
}

void readOutlineItems(std::vector<QPDFOutlineObjectHelper> items,
                      const std::map<QPDFObjGen, int> &pageIndex, int depth,
                      std::vector<OutlineNode> &result)
{
    if (depth > kMaxOutlineDepth) {
        return;
    }
    for (QPDFOutlineObjectHelper item : items) {
        OutlineNode node;
        node.title = QString::fromStdString(item.getTitle());
        const QPDFObjectHandle page = item.getDestPage();
        if (page.isInitialized() && page.isIndirect()) {
            const auto found = pageIndex.find(page.getObjGen());
            if (found != pageIndex.end()) {
                node.pageIndex = found->second;
            }
        }
        readOutlineItems(item.getKids(), pageIndex, depth + 1, node.children);
        result.push_back(std::move(node));
    }
}

std::vector<OutlineNode> readOutline(QPDF &pdf, const std::map<QPDFObjGen, int> &pageIndex)
{
    std::vector<OutlineNode> result;
    try {
        QPDFOutlineDocumentHelper helper(pdf);
        if (helper.hasOutlines()) {
            readOutlineItems(helper.getTopLevelOutlines(), pageIndex, 0, result);
        }
    } catch (const std::exception &) {
        // A malformed outline must not fail the whole merge: the entries are
        // dropped (and the preservation report shows the loss) but the pages
        // still merge.
        result.clear();
    }
    return result;
}

QString documentTitle(QPDF &pdf, const QString &path)
{
    const QPDFObjectHandle info = pdf.getTrailer().getKey("/Info");
    if (info.isDictionary()) {
        const QString title = pdfText(info.getKey("/Title"));
        if (!title.isEmpty()) {
            return title;
        }
    }
    return QFileInfo(path).fileName();
}

void remapOutline(std::vector<OutlineNode> &items, int pageOffset)
{
    for (OutlineNode &item : items) {
        if (item.pageIndex >= 0) {
            item.pageIndex += pageOffset;
        }
        remapOutline(item.children, pageOffset);
    }
}

/// The first/last item of one sibling list and how many entries it holds,
/// including every descendant.
struct OutlineList
{
    QPDFObjectHandle first;
    QPDFObjectHandle last;
    int count = 0;
};

/// Writes a sibling list as indirect outline items under `parent`.
///
/// Entries whose destination could not be resolved are kept without /Dest
/// rather than pointing at a page they never meant: the bookmark stays
/// visible and the reader simply has nothing to jump to.
OutlineList writeOutlineItems(QPDF &output, const std::vector<OutlineNode> &items,
                              const std::vector<PageHelper> &pages,
                              const QPDFObjectHandle &parent, int depth)
{
    OutlineList list;
    if (depth > kMaxOutlineDepth) {
        return list;
    }
    QPDFObjectHandle previous;
    for (const OutlineNode &node : items) {
        QPDFObjectHandle dictionary = QPDFObjectHandle::newDictionary();
        dictionary.replaceKey("/Title",
                              QPDFObjectHandle::newUnicodeString(node.title.toStdString()));
        if (node.pageIndex >= 0 && node.pageIndex < static_cast<int>(pages.size())) {
            QPDFObjectHandle destination = QPDFObjectHandle::newArray();
            destination.appendItem(pages.at(static_cast<std::size_t>(node.pageIndex)).getObjectHandle());
            destination.appendItem(QPDFObjectHandle::newName("/Fit"));
            dictionary.replaceKey("/Dest", destination);
        }
        dictionary.replaceKey("/Parent", parent);
        QPDFObjectHandle item = output.makeIndirectObject(dictionary);

        const OutlineList kids = writeOutlineItems(output, node.children, pages, item, depth + 1);
        if (kids.count > 0) {
            item.replaceKey("/First", kids.first);
            item.replaceKey("/Last", kids.last);
            item.replaceKey("/Count", QPDFObjectHandle::newInteger(kids.count));
        }

        list.count += 1 + kids.count;
        if (!previous.isInitialized()) {
            list.first = item;
        } else {
            previous.replaceKey("/Next", item);
            item.replaceKey("/Prev", previous);
        }
        previous = item;
        list.last = item;
    }
    return list;
}

/// Builds the merged outline: one top-level bookmark per input document,
/// titled from /Title (file name when absent), with the input outline nested
/// underneath and every destination moved to its merged page index.
void writeMergedOutline(QPDF &output, const std::vector<InputOutline> &documents,
                        const std::vector<PageHelper> &pages)
{
    std::vector<OutlineNode> topLevel;
    topLevel.reserve(documents.size());
    for (const InputOutline &document : documents) {
        OutlineNode node;
        node.title = document.title;
        node.pageIndex = document.pageCount > 0 ? document.pageOffset : -1;
        node.children = document.items;
        remapOutline(node.children, document.pageOffset);
        topLevel.push_back(std::move(node));
    }

    QPDFObjectHandle dictionary = QPDFObjectHandle::newDictionary();
    dictionary.replaceKey("/Type", QPDFObjectHandle::newName("/Outlines"));
    QPDFObjectHandle root = output.makeIndirectObject(dictionary);
    const OutlineList list = writeOutlineItems(output, topLevel, pages, root, 0);
    if (list.count == 0) {
        return;
    }
    root.replaceKey("/First", list.first);
    root.replaceKey("/Last", list.last);
    root.replaceKey("/Count", QPDFObjectHandle::newInteger(list.count));
    output.getRoot().replaceKey("/Outlines", root);
}

void collectTitles(const std::vector<OutlineNode> &items, QStringList &titles)
{
    for (const OutlineNode &item : items) {
        titles << item.title;
        collectTitles(item.children, titles);
    }
}

QStringList expectedOutlineTitles(const std::vector<InputOutline> &documents)
{
    QStringList titles;
    for (const InputOutline &document : documents) {
        titles << document.title;
        collectTitles(document.items, titles);
    }
    return titles;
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

        std::vector<InputOutline> documents;
        documents.reserve(static_cast<std::size_t>(request.inputs.size()));
        int pageOffset = 0;
        for (const QString &input : request.inputs) {
            if (m_cancelRequested.load()) {
                return canceled();
            }
            QPDF source;
            openInput(source, input);
            QPDFPageDocumentHelper sourcePages(source);
            const auto pages = sourcePages.getAllPages();

            InputOutline document;
            document.title = documentTitle(source, input);
            document.pageOffset = pageOffset;
            document.pageCount = static_cast<int>(pages.size());
            document.items = readOutline(source, pageIndexMap(pages));
            documents.push_back(std::move(document));
            pageOffset += static_cast<int>(pages.size());

            for (const PageHelper &page : pages) {
                if (m_cancelRequested.load()) {
                    return canceled();
                }
                outputPages.addPage(page, false);
            }
        }

        const auto mergedPages = outputPages.getAllPages();
        if (mergedPages.empty()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The merged PDF would have no pages"),
                        QStringLiteral("Add at least one PDF with pages."));
        }

        writeMergedOutline(output, documents, mergedPages);
        writeOutput(output, request.outputPath);
        const QVector<DocumentSnapshot> inputs = snapshotAll(request.inputs);
        int expectedPages = 0;
        for (const DocumentSnapshot &input : inputs) {
            expectedPages += std::max(input.pageCount, 0);
        }
        recordPreservation(PageOperation::Merge, inputs, {request.outputPath}, {expectedPages});

        // The merged outline deliberately holds more bookmarks than the inputs
        // (one extra top-level item per document), so that growth is expected
        // rather than an unexplained change.
        for (PreservationFinding &finding : m_preservationReports.last().diff.findings) {
            if (finding.item == QLatin1String("Outline entries")
                && finding.state == PreservationState::Changed) {
                finding.state = PreservationState::Expected;
                finding.explanation = QStringLiteral(
                    "Merge rebuilt the outline with one bookmark per input document, so the output has more entries.");
            }
        }

        // Reopen the written file and prove the outline reads back as built.
        QPDF check;
        openInput(check, request.outputPath);
        const std::vector<OutlineNode> readBack = readOutline(check, pageIndexMap(pagesOf(check)));
        QStringList actualTitles;
        collectTitles(readBack, actualTitles);
        const QStringList expectedTitles = expectedOutlineTitles(documents);
        if (actualTitles != expectedTitles) {
            return fail(QStringLiteral("The output did not validate"),
                        QStringLiteral("The merged outline reads back as \"%1\" instead of \"%2\".")
                            .arg(actualTitles.join(QStringLiteral(", ")),
                                 expectedTitles.join(QStringLiteral(", "))));
        }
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


