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
#include "pdf/forms/PdfFormInspector.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/Buffer.hh>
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

/// A string or name object as trimmed text. /Lang is a text string in practice
/// but the name form is tolerated.
QString textValue(QPDFObjectHandle object)
{
    if (object.isString()) {
        return pdfText(object);
    }
    if (object.isName()) {
        QString name = QString::fromStdString(object.getName());
        if (name.startsWith(QLatin1Char('/'))) {
            name.remove(0, 1);
        }
        return name;
    }
    return {};
}

PdfInfoMetadata readInfoDictionary(QPDF &pdf)
{
    PdfInfoMetadata metadata;
    const QPDFObjectHandle info = pdf.getTrailer().getKey("/Info");
    if (!info.isDictionary()) {
        return metadata;
    }
    metadata.title = pdfText(info.getKey("/Title"));
    metadata.author = pdfText(info.getKey("/Author"));
    metadata.subject = pdfText(info.getKey("/Subject"));
    metadata.keywords = pdfText(info.getKey("/Keywords"));
    metadata.creator = pdfText(info.getKey("/Creator"));
    metadata.producer = pdfText(info.getKey("/Producer"));
    metadata.creationDate = pdfText(info.getKey("/CreationDate"));
    metadata.modificationDate = pdfText(info.getKey("/ModDate"));
    return metadata;
}

QByteArray xmpData(QPDF &pdf)
{
    QPDFObjectHandle metadata = pdf.getRoot().getKey("/Metadata");
    if (!metadata.isStream()) {
        return {};
    }
    const std::shared_ptr<Buffer> data = metadata.getStreamData(qpdf_dl_all);
    if (!data) {
        return {};
    }
    return QByteArray(reinterpret_cast<const char *>(data->getBuffer()),
                      static_cast<qsizetype>(data->getSize()));
}

/// Joins the comma/semicolon-separated values in input order, dropping repeats.
QString joinUniqueValues(const QStringList &values)
{
    QStringList unique;
    for (const QString &raw : values) {
        QString normalized = raw;
        normalized.replace(QLatin1Char(';'), QLatin1Char(','));
        const QStringList parts = normalized.split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const QString &part : parts) {
            const QString value = part.trimmed();
            if (!value.isEmpty() && !unique.contains(value)) {
                unique.append(value);
            }
        }
    }
    return unique.join(QStringLiteral(", "));
}

struct EmbeddedFile
{
    QString name;
    QPDFObjectHandle fileSpec;
};

void collectEmbeddedFiles(QPDFObjectHandle node, int depth, std::vector<EmbeddedFile> &files)
{
    constexpr int kMaxNameTreeDepth = 64;
    if (depth > kMaxNameTreeDepth || !node.isDictionary()) {
        return;
    }
    const QPDFObjectHandle names = node.getKey("/Names");
    if (names.isArray()) {
        for (int index = 0; index + 1 < names.getArrayNItems(); index += 2) {
            const QPDFObjectHandle fileSpec = names.getArrayItem(index + 1);
            if (!fileSpec.isDictionary()) {
                continue;
            }
            QString name = pdfText(fileSpec.getKey("/UF"));
            if (name.isEmpty()) {
                name = pdfText(fileSpec.getKey("/F"));
            }
            if (name.isEmpty()) {
                name = pdfText(names.getArrayItem(index));
            }
            files.push_back(EmbeddedFile{name, fileSpec});
        }
    }
    const QPDFObjectHandle kids = node.getKey("/Kids");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectEmbeddedFiles(kids.getArrayItem(index), depth + 1, files);
        }
    }
}

std::vector<EmbeddedFile> embeddedFiles(QPDF &pdf)
{
    std::vector<EmbeddedFile> files;
    const QPDFObjectHandle names = pdf.getRoot().getKey("/Names");
    if (names.isDictionary()) {
        collectEmbeddedFiles(names.getKey("/EmbeddedFiles"), 0, files);
    }
    return files;
}

QStringList embeddedFileNames(QPDF &pdf)
{
    QStringList names;
    for (const EmbeddedFile &file : embeddedFiles(pdf)) {
        names << file.name;
    }
    return names;
}

/// Appends " (2)", " (3)" before the extension until the name is unused.
QString uniqueAttachmentName(const QString &name, QSet<QString> &used)
{
    QString baseName = name;
    QString suffix;
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    if (dot > 0) {
        baseName = name.left(dot);
        suffix = name.mid(dot);
    }
    QString candidate = name;
    int counter = 2;
    while (used.contains(candidate)) {
        candidate = QStringLiteral("%1 (%2)%3").arg(baseName).arg(counter).arg(suffix);
        ++counter;
    }
    used.insert(candidate);
    return candidate;
}

void installInfo(QPDF &output, const PdfInfoMetadata &metadata)
{
    QPDFObjectHandle info = QPDFObjectHandle::newDictionary();
    const auto setText = [&info](const char *key, const QString &value) {
        if (!value.isEmpty()) {
            info.replaceKey(key, QPDFObjectHandle::newUnicodeString(value.toStdString()));
        }
    };
    setText("/Title", metadata.title);
    setText("/Author", metadata.author);
    setText("/Subject", metadata.subject);
    setText("/Keywords", metadata.keywords);
    setText("/Creator", metadata.creator);
    setText("/Producer", metadata.producer);
    if (!metadata.creationDate.isEmpty()) {
        info.replaceKey("/CreationDate",
                        QPDFObjectHandle::newString(metadata.creationDate.toStdString()));
    }
    if (!metadata.modificationDate.isEmpty()) {
        info.replaceKey("/ModDate",
                        QPDFObjectHandle::newString(metadata.modificationDate.toStdString()));
    }
    output.getTrailer().replaceKey("/Info", output.makeIndirectObject(info));
}

void installXmp(QPDF &output, const QByteArray &xmp)
{
    QPDFObjectHandle metadata =
        output.newStream(std::string(xmp.constData(), static_cast<std::size_t>(xmp.size())));
    QPDFObjectHandle dictionary = metadata.getDict();
    dictionary.replaceKey("/Type", QPDFObjectHandle::newName("/Metadata"));
    dictionary.replaceKey("/Subtype", QPDFObjectHandle::newName("/XML"));
    output.getRoot().replaceKey("/Metadata", metadata);
}

void installEmbeddedFiles(QPDF &output, const QPDFObjectHandle &namesArray)
{
    if (!namesArray.isArray() || namesArray.getArrayNItems() == 0) {
        return;
    }
    QPDFObjectHandle names = output.getRoot().getKey("/Names");
    if (!names.isDictionary()) {
        names = QPDFObjectHandle::newDictionary();
    }
    QPDFObjectHandle embedded = QPDFObjectHandle::newDictionary();
    embedded.replaceKey("/Names", namesArray);
    names.replaceKey("/EmbeddedFiles", output.makeIndirectObject(embedded));
    output.getRoot().replaceKey("/Names", output.makeIndirectObject(names));
}

/// Metadata, language and attachments are rebuilt by Merge on purpose; a plain
/// diff would call every one of those changes a loss or an unexplained change.
void classifyMergeFindings(OperationPreservation &report, const QStringList &declaredLanguages,
                           const QString &mergedLanguage, int xmpInputs,
                           int discoveredAttachments, int carriedAttachments)
{
    for (PreservationFinding &finding : report.diff.findings) {
        if (finding.item.startsWith(QLatin1String("Metadata: "))) {
            if (finding.state == PreservationState::Preserved) {
                continue;
            }
            finding.state = PreservationState::Expected;
            finding.explanation =
                QStringLiteral("Merge rebuilt the information dictionary on purpose.");
        } else if (finding.item == QLatin1String("Attachments")) {
            if (carriedAttachments < discoveredAttachments) {
                finding.state = PreservationState::Lost;
                finding.explanation =
                    QStringLiteral("%1 of %2 embedded file(s) could not be carried into the output.")
                        .arg(discoveredAttachments - carriedAttachments)
                        .arg(discoveredAttachments);
            } else if (finding.state != PreservationState::Preserved) {
                finding.state = PreservationState::Expected;
                finding.explanation = QStringLiteral(
                    "Every embedded file was carried over; duplicate names got a numeric suffix.");
            }
        }
    }
    if (declaredLanguages.size() > 1) {
        report.diff.findings.append(PreservationFinding{
            QStringLiteral("Document language choice"), PreservationState::Expected,
            declaredLanguages.join(QStringLiteral(", ")), mergedLanguage,
            QStringLiteral("The inputs declare different languages; the first declaration (%1) was kept.")
                .arg(mergedLanguage)});
    }
    if (xmpInputs > 1) {
        report.diff.findings.append(PreservationFinding{
            QStringLiteral("XMP metadata"), PreservationState::Expected,
            QStringLiteral("%1 inputs").arg(xmpInputs), QStringLiteral("omitted"),
            QStringLiteral("More than one input carries XMP metadata, so it was omitted instead of picking one.")});
    }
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

// ---------------------------------------------------------------------------
// AcroForm merging
// ---------------------------------------------------------------------------

constexpr int kMaxFormDepth = 64;

QString objectKey(QPDFObjectHandle object)
{
    const QPDFObjGen id = object.getObjGen();
    return QStringLiteral("%1.%2").arg(id.getObj()).arg(id.getGen());
}

bool isWidgetAnnotation(QPDFObjectHandle node)
{
    const QPDFObjectHandle subtype = node.getKey("/Subtype");
    return subtype.isName() && subtype.getName() == "/Widget";
}

/// The same split the form inspector uses: a kid with a name, a type or its own
/// kids is a field; any other typed kid is a widget annotation.
bool isFieldKid(QPDFObjectHandle kid)
{
    return kid.hasKey("/T") || kid.hasKey("/FT") || kid.hasKey("/Kids");
}

std::vector<QPDFObjectHandle> fieldKids(QPDFObjectHandle node)
{
    std::vector<QPDFObjectHandle> result;
    const QPDFObjectHandle kids = node.getKey("/Kids");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            const QPDFObjectHandle kid = kids.getArrayItem(index);
            if (kid.isDictionary() && isFieldKid(kid)) {
                result.push_back(kid);
            }
        }
    }
    return result;
}

/// Appends " (2)", " (3)" until the name is unused, like attachment renaming.
QString uniqueFieldName(const QString &name, QSet<QString> &used)
{
    if (!used.contains(name)) {
        used.insert(name);
        return name;
    }
    QString candidate;
    int counter = 2;
    do {
        candidate = QStringLiteral("%1 (%2)").arg(name).arg(counter);
        ++counter;
    } while (used.contains(candidate));
    used.insert(candidate);
    return candidate;
}

/// Renames terminal fields whose fully qualified name repeats. The /T entry
/// is updated so the tree stays consistent with the new name.
void renameDuplicateFields(QPDFObjectHandle node, const QString &prefix, bool inheritedType,
                          QSet<QString> &used, int &renamed, int depth)
{
    if (depth > kMaxFormDepth || !node.isDictionary()) {
        return;
    }
    const QString partial = pdfText(node.getKey("/T"));
    QString name = prefix;
    if (!partial.isEmpty()) {
        name = prefix.isEmpty() ? partial : prefix + QLatin1Char('.') + partial;
    }

    const std::vector<QPDFObjectHandle> children = fieldKids(node);
    const bool terminal = children.empty() && (node.hasKey("/FT") || inheritedType);
    if (terminal) {
        const QString assigned = uniqueFieldName(name, used);
        if (assigned != name) {
            ++renamed;
            QString newPartial;
            if (!partial.isEmpty()) {
                newPartial = assigned.mid(prefix.isEmpty() ? 0 : prefix.size() + 1);
            } else {
                // No partial name to extend; the full name becomes the new /T.
                newPartial = assigned;
            }
            node.replaceKey("/T", QPDFObjectHandle::newUnicodeString(newPartial.toStdString()));
            name = assigned;
        }
    }
    const bool type = inheritedType || node.hasKey("/FT");
    for (QPDFObjectHandle child : children) {
        renameDuplicateFields(child, name, type, used, renamed, depth + 1);
    }
}

QHash<QString, int> annotationPageMap(const std::vector<PageHelper> &pages)
{
    QHash<QString, int> map;
    for (int index = 0; index < static_cast<int>(pages.size()); ++index) {
        const QPDFObjectHandle annotations = pages.at(static_cast<std::size_t>(index)).getObjectHandle().getKey("/Annots");
        if (!annotations.isArray()) {
            continue;
        }
        for (int item = 0; item < annotations.getArrayNItems(); ++item) {
            map.insert(objectKey(annotations.getArrayItem(item)), index);
        }
    }
    return map;
}

/// Points every widget at the merged page that carries it. Widgets copied with
/// their page already reference the copied page; this also repairs widgets whose
/// /P was missing or pointed somewhere else in the input.
void remapWidgetPages(QPDFObjectHandle node, const QHash<QString, int> &annotationPages,
                      const std::vector<PageHelper> &pages, int depth)
{
    if (depth > kMaxFormDepth || !node.isDictionary()) {
        return;
    }
    const auto remap = [&annotationPages, &pages](QPDFObjectHandle widget) {
        const auto found = annotationPages.constFind(objectKey(widget));
        if (found != annotationPages.constEnd()) {
            widget.replaceKey("/P", pages.at(static_cast<std::size_t>(*found)).getObjectHandle());
        }
    };
    if (isWidgetAnnotation(node)) {
        remap(node);
    }
    const QPDFObjectHandle kids = node.getKey("/Kids");
    if (!kids.isArray()) {
        return;
    }
    for (int index = 0; index < kids.getArrayNItems(); ++index) {
        const QPDFObjectHandle kid = kids.getArrayItem(index);
        if (!kid.isDictionary()) {
            continue;
        }
        if (isWidgetAnnotation(kid)) {
            remap(kid);
        }
        if (isFieldKid(kid)) {
            remapWidgetPages(kid, annotationPages, pages, depth + 1);
        }
    }
}

/// Copies a /DR dictionary into the merged one, keeping the first object for
/// every resource name so keys stay unique.
void mergeDefaultResources(QPDF &source, QPDF &output, QPDFObjectHandle sourceDr,
                           QPDFObjectHandle targetDr)
{
    if (!sourceDr.isDictionary()) {
        return;
    }
    for (const std::string &category : sourceDr.getKeys()) {
        const QPDFObjectHandle sourceCategory = sourceDr.getKey(category);
        if (!sourceCategory.isDictionary()) {
            continue;
        }
        QPDFObjectHandle targetCategory = targetDr.getKey(category);
        if (!targetCategory.isDictionary()) {
            targetCategory = QPDFObjectHandle::newDictionary();
            targetDr.replaceKey(category, targetCategory);
        }
        for (const std::string &key : sourceCategory.getKeys()) {
            if (targetCategory.hasKey(key)) {
                continue;
            }
            QPDFObjectHandle value = sourceCategory.getKey(key);
            if (!value.isIndirect()) {
                value = source.makeIndirectObject(value);
            }
            targetCategory.replaceKey(key, output.copyForeignObject(value));
        }
    }
}

struct ExpectedFormField
{
    QString name;
    QString value;
    int pageIndex = -1;
};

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

        struct InputFacts
        {
            QString language;
            PdfInfoMetadata info;
            bool hasXmp = false;
        };
        std::vector<InputFacts> facts;
        QStringList declaredLanguages;
        QString mergedLanguage;
        QByteArray carriedXmp;
        int xmpInputs = 0;

        QPDFObjectHandle attachmentNames = QPDFObjectHandle::newArray();
        QStringList expectedAttachments;
        QSet<QString> usedAttachmentNames;
        int discoveredAttachments = 0;

        QPDFObjectHandle mergedFields = QPDFObjectHandle::newArray();
        QPDFObjectHandle mergedDr = QPDFObjectHandle::newDictionary();
        QString mergedDefaultAppearance;
        bool needAppearances = false;
        int xfaInputs = 0;
        int sourceFieldCount = 0;
        int renamedFieldCount = 0;
        QVector<ExpectedFormField> expectedFields;
        QSet<QString> usedExpectedFieldNames;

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

            InputFacts inputFacts;
            inputFacts.language = textValue(source.getRoot().getKey("/Lang"));
            inputFacts.info = readInfoDictionary(source);
            inputFacts.hasXmp = source.getRoot().getKey("/Metadata").isStream();
            if (!inputFacts.language.isEmpty()) {
                if (mergedLanguage.isEmpty()) {
                    mergedLanguage = inputFacts.language;
                }
                if (!declaredLanguages.contains(inputFacts.language)) {
                    declaredLanguages.append(inputFacts.language);
                }
            }
            if (inputFacts.hasXmp) {
                ++xmpInputs;
                if (xmpInputs == 1) {
                    carriedXmp = xmpData(source);
                }
            }

            for (const EmbeddedFile &file : embeddedFiles(source)) {
                ++discoveredAttachments;
                const QString name = uniqueAttachmentName(
                    file.name.isEmpty() ? QStringLiteral("attachment") : file.name,
                    usedAttachmentNames);
                QPDFObjectHandle copyable = file.fileSpec.isIndirect()
                    ? file.fileSpec
                    : source.makeIndirectObject(file.fileSpec);
                QPDFObjectHandle copied = output.copyForeignObject(copyable);
                // The name tree key and the file spec name must agree, so a
                // de-duplicated name is written into the copied file spec too.
                copied.replaceKey("/UF", QPDFObjectHandle::newUnicodeString(name.toStdString()));
                if (copied.hasKey("/F")) {
                    copied.replaceKey("/F", QPDFObjectHandle::newString(name.toStdString()));
                }
                attachmentNames.appendItem(
                    QPDFObjectHandle::newUnicodeString(name.toStdString()));
                attachmentNames.appendItem(copied);
                expectedAttachments.append(name);
            }
            facts.push_back(std::move(inputFacts));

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

            // Forms are copied only after this input's pages exist in the
            // output: qpdf then maps shared widget annotations and their /P
            // page references onto the already-copied pages instead of
            // duplicating them.
            const QPDFObjectHandle acroForm = source.getRoot().getKey("/AcroForm");
            if (acroForm.isDictionary()) {
                if (acroForm.hasKey("/XFA")) {
                    ++xfaInputs;
                }
                const QPDFObjectHandle fields = acroForm.getKey("/Fields");
                if (fields.isArray()) {
                    for (int index = 0; index < fields.getArrayNItems(); ++index) {
                        const QPDFObjectHandle field = fields.getArrayItem(index);
                        if (field.isDictionary()) {
                            QPDFObjectHandle copyable =
                                field.isIndirect() ? field : source.makeIndirectObject(field);
                            mergedFields.appendItem(output.copyForeignObject(copyable));
                        }
                    }
                }
                mergeDefaultResources(source, output, acroForm.getKey("/DR"), mergedDr);
                if (mergedDefaultAppearance.isEmpty()) {
                    const QPDFObjectHandle appearance = acroForm.getKey("/DA");
                    if (appearance.isString()) {
                        mergedDefaultAppearance = QString::fromStdString(appearance.getStringValue());
                    }
                }
                const QPDFObjectHandle appearances = acroForm.getKey("/NeedAppearances");
                if (appearances.isBool() && appearances.getBoolValue()) {
                    needAppearances = true;
                }
            }
            const PdfFormInspectionRequest inspectInput{input, QString()};
            if (const auto inspection = PdfFormInspector::inspect(inspectInput); inspection) {
                for (const PdfFormField &field : inspection->fields) {
                    ++sourceFieldCount;
                    ExpectedFormField expected;
                    expected.name = uniqueFieldName(field.fullyQualifiedName, usedExpectedFieldNames);
                    expected.value = field.value;
                    expected.pageIndex = field.pageIndex >= 0 ? field.pageIndex + document.pageOffset
                                                              : -1;
                    expectedFields.append(std::move(expected));
                }
            }
        }

        const auto mergedPages = outputPages.getAllPages();
        if (mergedPages.empty()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The merged PDF would have no pages"),
                        QStringLiteral("Add at least one PDF with pages."));
        }

        // Duplicate fully qualified names get a deterministic suffix, then
        // every widget is pointed at the merged page that carries it.
        QSet<QString> usedFieldNames;
        for (int index = 0; index < mergedFields.getArrayNItems(); ++index) {
            renameDuplicateFields(mergedFields.getArrayItem(index), QString(), false,
                                  usedFieldNames, renamedFieldCount, 0);
        }
        const QHash<QString, int> annotationPages = annotationPageMap(mergedPages);
        for (int index = 0; index < mergedFields.getArrayNItems(); ++index) {
            remapWidgetPages(mergedFields.getArrayItem(index), annotationPages, mergedPages, 0);
        }

        if (mergedFields.getArrayNItems() > 0) {
            QPDFObjectHandle acroForm = QPDFObjectHandle::newDictionary();
            acroForm.replaceKey("/Fields", mergedFields);
            if (!mergedDr.getKeys().empty()) {
                acroForm.replaceKey("/DR", output.makeIndirectObject(mergedDr));
            }
            if (!mergedDefaultAppearance.isEmpty()) {
                acroForm.replaceKey("/DA",
                                    QPDFObjectHandle::newString(mergedDefaultAppearance.toStdString()));
            }
            if (needAppearances) {
                acroForm.replaceKey("/NeedAppearances", QPDFObjectHandle::newBool(true));
            }
            output.getRoot().replaceKey("/AcroForm", output.makeIndirectObject(acroForm));
        }

        // The first non-empty title wins; with several inputs the count is
        // appended so the merged title is honest about what it covers.
        PdfInfoMetadata mergedInfo;
        QStringList titles;
        QStringList authors;
        QStringList subjects;
        QStringList keywords;
        for (const InputFacts &inputFacts : facts) {
            if (!inputFacts.info.title.isEmpty()) {
                titles.append(inputFacts.info.title);
            }
            authors.append(inputFacts.info.author);
            subjects.append(inputFacts.info.subject);
            keywords.append(inputFacts.info.keywords);
        }
        if (titles.isEmpty()) {
            mergedInfo.title = QStringLiteral("Merged document");
        } else if (facts.size() == 1) {
            mergedInfo.title = titles.first();
        } else {
            mergedInfo.title =
                QStringLiteral("%1 (%2 documents)").arg(titles.first()).arg(facts.size());
        }
        mergedInfo.author = joinUniqueValues(authors);
        mergedInfo.subject = joinUniqueValues(subjects);
        mergedInfo.keywords = joinUniqueValues(keywords);
        mergedInfo.creator = QStringLiteral("Averunie");
        mergedInfo.producer = QStringLiteral("Averunie");

        // Creation and modification dates come as a pair from the newest input.
        QDateTime newest;
        bool haveNewest = false;
        for (const InputFacts &inputFacts : facts) {
            const QDateTime modified = parsePdfDate(inputFacts.info.modificationDate);
            const QDateTime created = parsePdfDate(inputFacts.info.creationDate);
            const QDateTime candidate = modified.isValid() ? modified : created;
            if (candidate.isValid() && (!haveNewest || candidate > newest)) {
                newest = candidate;
                haveNewest = true;
                mergedInfo.creationDate = inputFacts.info.creationDate;
                mergedInfo.modificationDate = inputFacts.info.modificationDate;
            }
        }
        if (!haveNewest) {
            for (const InputFacts &inputFacts : facts) {
                if (!inputFacts.info.creationDate.isEmpty()
                    || !inputFacts.info.modificationDate.isEmpty()) {
                    mergedInfo.creationDate = inputFacts.info.creationDate;
                    mergedInfo.modificationDate = inputFacts.info.modificationDate;
                    break;
                }
            }
        }

        if (!mergedLanguage.isEmpty()) {
            output.getRoot().replaceKey("/Lang",
                                        QPDFObjectHandle::newUnicodeString(mergedLanguage.toStdString()));
        }
        installInfo(output, mergedInfo);
        if (xmpInputs == 1) {
            installXmp(output, carriedXmp);
        }
        installEmbeddedFiles(output, attachmentNames);

        writeMergedOutline(output, documents, mergedPages);
        writeOutput(output, request.outputPath);

        // Read the written file back through the same inspector the UI uses,
        // so the merged form is proven, not just assumed.
        const PdfFormInspectionRequest inspectOutput{request.outputPath, QString()};
        const auto outputInspection = PdfFormInspector::inspect(inspectOutput);
        if (!outputInspection) {
            return fail(QStringLiteral("The output did not validate"),
                        outputInspection.error().toString());
        }
        if (outputInspection->xfaPresent) {
            return fail(QStringLiteral("The output did not validate"),
                        QStringLiteral("The merged output still carries an XFA form."));
        }
        if (static_cast<int>(outputInspection->fields.size()) != expectedFields.size()) {
            return fail(QStringLiteral("The output did not validate"),
                        QStringLiteral("The merged form has %1 field(s) instead of %2.")
                            .arg(outputInspection->fields.size())
                            .arg(expectedFields.size()));
        }
        for (int index = 0; index < expectedFields.size(); ++index) {
            const PdfFormField &actual = outputInspection->fields.at(index);
            const ExpectedFormField &expected = expectedFields.at(index);
            if (actual.fullyQualifiedName != expected.name || actual.value != expected.value
                || actual.pageIndex != expected.pageIndex) {
                return fail(QStringLiteral("The output did not validate"),
                            QStringLiteral("Field %1 reads back as \"%2\" = \"%3\" on page %4 instead of \"%5\" = \"%6\" on page %7.")
                                .arg(index + 1)
                                .arg(actual.fullyQualifiedName, actual.value)
                                .arg(actual.pageIndex + 1)
                                .arg(expected.name, expected.value)
                                .arg(expected.pageIndex + 1));
            }
        }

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
        classifyMergeFindings(m_preservationReports.last(), declaredLanguages, mergedLanguage,
                              xmpInputs, discoveredAttachments,
                              static_cast<int>(expectedAttachments.size()));

        OperationPreservation &mergedReport = m_preservationReports.last();
        for (PreservationFinding &finding : mergedReport.diff.findings) {
            if (finding.item == QLatin1String("Form fields")
                && (finding.state == PreservationState::Lost
                    || finding.state == PreservationState::Changed)) {
                finding.state = PreservationState::Expected;
                finding.explanation = QStringLiteral(
                    "Merge combined the AcroForm field trees; duplicate fully qualified names were renamed deterministically.");
            }
        }
        mergedReport.diff.findings.append(PreservationFinding{
            QStringLiteral("AcroForm"), PreservationState::Expected,
            QStringLiteral("%1 field(s)").arg(sourceFieldCount),
            QStringLiteral("%1 field(s)").arg(outputInspection->fields.size()),
            QStringLiteral("Fields, default resources and appearance streams were merged; %1 name(s) were renamed.")
                .arg(renamedFieldCount)});
        if (xfaInputs > 0) {
            mergedReport.diff.findings.append(PreservationFinding{
                QStringLiteral("XFA forms"), PreservationState::Expected,
                QStringLiteral("%1 input(s)").arg(xfaInputs), QStringLiteral("not carried"),
                QStringLiteral("XFA is not supported, so the XFA layer was left out of the merged document.")});
        }

        // Reopen the written file and prove the document-level structure reads
        // back as built, not just that qpdf wrote something.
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
        const QString actualLanguage = textValue(check.getRoot().getKey("/Lang"));
        if (actualLanguage != mergedLanguage) {
            return fail(QStringLiteral("The output did not validate"),
                        QStringLiteral("The merged language reads back as \"%1\" instead of \"%2\".")
                            .arg(actualLanguage, mergedLanguage));
        }
        const QString actualTitle =
            pdfText(check.getTrailer().getKey("/Info").getKey("/Title"));
        if (actualTitle != mergedInfo.title) {
            return fail(QStringLiteral("The output did not validate"),
                        QStringLiteral("The merged title reads back as \"%1\" instead of \"%2\".")
                            .arg(actualTitle, mergedInfo.title));
        }
        QStringList actualAttachments = embeddedFileNames(check);
        actualAttachments.sort();
        QStringList expectedAttachmentNames = expectedAttachments;
        expectedAttachmentNames.sort();
        if (actualAttachments != expectedAttachmentNames) {
            return fail(QStringLiteral("The output did not validate"),
                        QStringLiteral("The merged attachments read back as \"%1\" instead of \"%2\".")
                            .arg(actualAttachments.join(QStringLiteral(", ")),
                                 expectedAttachmentNames.join(QStringLiteral(", "))));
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


