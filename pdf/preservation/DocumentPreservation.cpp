#include "DocumentPreservation.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QtMath>

#include <algorithm>
#include <exception>
#include <string>
#include <vector>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/Buffer.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#endif

namespace averunie {
namespace {

constexpr int kMaxOutlineDepth = 64;
constexpr int kMaxOutlineEntries = 100000;
constexpr int kMaxFieldDepth = 64;
constexpr double kPageSizeTolerancePoints = 1.0;

QString sizeText(const QSizeF &size)
{
    return QStringLiteral("%1 x %2 pt").arg(size.width(), 0, 'g', 6).arg(size.height(), 0, 'g', 6);
}

QString joinNames(const QStringList &names)
{
    return names.isEmpty() ? QStringLiteral("none") : names.join(QStringLiteral(", "));
}

/// Counts occurrences so duplicates are compared as a multiset.
QHash<QString, int> nameCounts(const QStringList &names)
{
    QHash<QString, int> counts;
    for (const QString &name : names) {
        ++counts[name];
    }
    return counts;
}

void compareNameLists(const QString &item, const QStringList &before, const QStringList &after,
                      PreservationDiff &diff, const QString &lostExplanation,
                      const QString &addedExplanation,
                      PreservationState additionState = PreservationState::Changed)
{
    const QHash<QString, int> beforeCounts = nameCounts(before);
    const QHash<QString, int> afterCounts = nameCounts(after);

    QSet<QString> keys;
    for (auto it = beforeCounts.constBegin(); it != beforeCounts.constEnd(); ++it) {
        keys.insert(it.key());
    }
    for (auto it = afterCounts.constBegin(); it != afterCounts.constEnd(); ++it) {
        keys.insert(it.key());
    }
    QStringList sorted(keys.cbegin(), keys.cend());
    sorted.sort();

    bool anyDifference = false;
    for (const QString &key : sorted) {
        const int oldCount = beforeCounts.value(key, 0);
        const int newCount = afterCounts.value(key, 0);
        if (newCount < oldCount) {
            anyDifference = true;
            diff.findings.append(PreservationFinding{item,
                                                     PreservationState::Lost,
                                                     QString::number(oldCount),
                                                     QString::number(newCount),
                                                     lostExplanation.arg(key)});
        } else if (newCount > oldCount) {
            anyDifference = true;
            diff.findings.append(PreservationFinding{item,
                                                     additionState,
                                                     QString::number(oldCount),
                                                     QString::number(newCount),
                                                     addedExplanation.arg(key)});
        }
    }
    if (!anyDifference) {
        diff.findings.append(PreservationFinding{item,
                                                 PreservationState::Preserved,
                                                 QString::number(before.size()),
                                                 QString::number(after.size()),
                                                 QString()});
    }
}

#ifdef AVERUNIE_HAVE_QPDF

QString objectText(QPDFObjectHandle object)
{
    if (object.isString()) {
        try {
            return QString::fromStdString(object.getUTF8Value()).trimmed();
        } catch (const std::exception &) {
            return QString::fromStdString(object.getStringValue()).trimmed();
        }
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

QSizeF pageSize(QPDFObjectHandle page)
{
    const QPDFObjectHandle box = page.getKey("/MediaBox");
    if (!box.isArray() || box.getArrayNItems() < 4) {
        return {};
    }
    const double x0 = box.getArrayItem(0).getNumericValue();
    const double y0 = box.getArrayItem(1).getNumericValue();
    const double x1 = box.getArrayItem(2).getNumericValue();
    const double y1 = box.getArrayItem(3).getNumericValue();
    return QSizeF(qAbs(x1 - x0), qAbs(y1 - y0));
}

/// Decoded /Contents bytes of one page, hashed. Recompression keeps the
/// decoded stream identical, so an equal hash proves the page body survived.
QByteArray pageContentHash(QPDFObjectHandle page)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto add = [&hash](QPDFObjectHandle stream) {
        if (!stream.isStream()) {
            return;
        }
        const std::shared_ptr<Buffer> buffer = stream.getStreamData();
        if (!buffer) {
            return;
        }
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(buffer->getBuffer()),
                                    static_cast<qsizetype>(buffer->getSize())));
    };
    try {
        const QPDFObjectHandle contents = page.getKey("/Contents");
        if (contents.isArray()) {
            for (int index = 0; index < contents.getArrayNItems(); ++index) {
                add(contents.getArrayItem(index));
            }
        } else {
            add(contents);
        }
    } catch (const std::exception &) {
        return {};
    }
    return hash.result();
}


int countOutlineItems(QPDFObjectHandle first, int depth)
{
    if (depth > kMaxOutlineDepth) {
        return 0;
    }
    int count = 0;
    QPDFObjectHandle item = first;
    while (item.isDictionary() && count < kMaxOutlineEntries) {
        ++count;
        count += countOutlineItems(item.getKey("/First"), depth + 1);
        item = item.getKey("/Next");
    }
    return count;
}

PdfInfoMetadata readInfo(QPDF &pdf)
{
    PdfInfoMetadata metadata;
    const QPDFObjectHandle info = pdf.getTrailer().getKey("/Info");
    if (!info.isDictionary()) {
        return metadata;
    }
    metadata.title = objectText(info.getKey("/Title"));
    metadata.author = objectText(info.getKey("/Author"));
    metadata.subject = objectText(info.getKey("/Subject"));
    metadata.keywords = objectText(info.getKey("/Keywords"));
    metadata.creator = objectText(info.getKey("/Creator"));
    metadata.producer = objectText(info.getKey("/Producer"));
    metadata.creationDate = objectText(info.getKey("/CreationDate"));
    metadata.modificationDate = objectText(info.getKey("/ModDate"));
    return metadata;
}

QStringList embeddedFileNames(QPDF &pdf)
{
    QStringList names;
    const QPDFObjectHandle namesDictionary = pdf.getRoot().getKey("/Names");
    if (!namesDictionary.isDictionary()) {
        return names;
    }
    const QPDFObjectHandle embeddedFiles = namesDictionary.getKey("/EmbeddedFiles");
    if (!embeddedFiles.isDictionary()) {
        return names;
    }
    const QPDFObjectHandle array = embeddedFiles.getKey("/Names");
    if (!array.isArray()) {
        return names;
    }
    for (int index = 0; index + 1 < array.getArrayNItems(); index += 2) {
        const QPDFObjectHandle fileSpec = array.getArrayItem(index + 1);
        if (!fileSpec.isDictionary()) {
            continue;
        }
        QPDFObjectHandle name = fileSpec.getKey("/UF");
        if (!name.isString()) {
            name = fileSpec.getKey("/F");
        }
        if (name.isString()) {
            names.append(objectText(name));
        }
    }
    return names;
}

/// Walks the field tree, collecting fully qualified field names and the ones
/// that carry a signature type or a signature value.
void collectFieldTree(QPDFObjectHandle node, const QString &prefix, int depth,
                      QStringList &names, QStringList &signatures)
{
    if (depth > kMaxFieldDepth || !node.isDictionary()) {
        return;
    }

    QString name = prefix;
    const QString partial = objectText(node.getKey("/T"));
    if (!partial.isEmpty()) {
        name = prefix.isEmpty() ? partial : prefix + QLatin1Char('.') + partial;
    }

    if (!name.isEmpty() && !names.contains(name)) {
        names.append(name);
    }

    const QPDFObjectHandle type = node.getKey("/FT");
    const QPDFObjectHandle value = node.getKey("/V");
    const bool signatureType = type.isName() && type.getName() == "/Sig";
    const bool signatureValue = value.isDictionary() && value.getKey("/Type").isName()
        && value.getKey("/Type").getName() == "/Sig";
    if (!name.isEmpty() && (signatureType || signatureValue) && !signatures.contains(name)) {
        signatures.append(name);
    }

    const QPDFObjectHandle kids = node.getKey("/Kids");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectFieldTree(kids.getArrayItem(index), name, depth + 1, names, signatures);
        }
    }
}

void collectAnnotations(QPDFObjectHandle page, int pageIndex, int &links, QStringList &annotations)
{
    const QPDFObjectHandle annots = page.getKey("/Annots");
    if (!annots.isArray()) {
        return;
    }
    for (int index = 0; index < annots.getArrayNItems(); ++index) {
        const QPDFObjectHandle annotation = annots.getArrayItem(index);
        if (!annotation.isDictionary()) {
            continue;
        }
        const QString subtype = objectText(annotation.getKey("/Subtype"));
        if (subtype == QLatin1String("Link")) {
            ++links;
        } else if (subtype != QLatin1String("Widget") && !subtype.isEmpty()) {
            annotations.append(QStringLiteral("page %1: %2").arg(pageIndex + 1).arg(subtype));
        }
    }
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

QString preservationStateName(PreservationState state)
{
    switch (state) {
    case PreservationState::Preserved:
        return QStringLiteral("Preserved");
    case PreservationState::Changed:
        return QStringLiteral("Changed");
    case PreservationState::Expected:
        return QStringLiteral("Expected");
    case PreservationState::Lost:
        return QStringLiteral("Lost");
    }
    return QStringLiteral("Unknown");
}

QString PreservationFinding::summaryLine() const
{
    QString line = QStringLiteral("%1: %2").arg(item, preservationStateName(state));
    if (!before.isEmpty() || !after.isEmpty()) {
        line += QStringLiteral(" (%1 -> %2)").arg(before, after);
    }
    if (!explanation.isEmpty()) {
        line += QStringLiteral(" - %1").arg(explanation);
    }
    return line;
}

bool PreservationDiff::hasChanges() const
{
    return std::any_of(findings.cbegin(), findings.cend(), [](const PreservationFinding &finding) {
        return finding.state != PreservationState::Preserved;
    });
}

bool PreservationDiff::hasLosses() const
{
    return count(PreservationState::Lost) > 0;
}

bool PreservationDiff::hasUnexpectedLosses() const
{
    return hasLosses();
}

bool PreservationDiff::pagesLost() const
{
    return std::any_of(findings.cbegin(), findings.cend(), [](const PreservationFinding &finding) {
        return finding.item == QLatin1String("Pages") && finding.state == PreservationState::Lost;
    });
}

bool PreservationDiff::signaturesLost() const
{
    return std::any_of(findings.cbegin(), findings.cend(), [](const PreservationFinding &finding) {
        return finding.item == QLatin1String("Digital signatures")
            && finding.state != PreservationState::Preserved;
    });
}

int PreservationDiff::count(PreservationState state) const
{
    return static_cast<int>(std::count_if(findings.cbegin(), findings.cend(),
                                          [state](const PreservationFinding &finding) {
                                              return finding.state == state;
                                          }));
}

QStringList PreservationDiff::problems() const
{
    QStringList lines;
    for (const PreservationFinding &finding : findings) {
        if (finding.state != PreservationState::Preserved
            && finding.state != PreservationState::Expected) {
            lines << finding.summaryLine();
        }
    }
    return lines;
}

QStringList PreservationDiff::warnings() const
{
    QStringList lines;
    if (!checked) {
        lines << QStringLiteral("Preservation was not checked: one of the documents could not be opened.");
        return lines;
    }
    for (const PreservationFinding &finding : findings) {
        if (finding.state == PreservationState::Lost) {
            lines << finding.summaryLine();
        }
    }
    return lines;
}

PreservationSummary PreservationDiff::summaryStruct() const
{
    PreservationSummary summary;
    summary.checked = checked;
    summary.operation = operation;
    summary.pagesBefore = pagesBefore;
    summary.pagesAfter = pagesAfter;
    summary.preserved = count(PreservationState::Preserved);
    summary.changed = count(PreservationState::Changed);
    summary.expected = count(PreservationState::Expected);
    summary.lost = count(PreservationState::Lost);
    for (const PreservationFinding &finding : findings) {
        switch (finding.state) {
        case PreservationState::Preserved:
            break;
        case PreservationState::Changed:
            summary.changedItems << finding.item;
            break;
        case PreservationState::Expected:
            if (finding.item == QLatin1String("Pages")) {
                summary.pagesExpected = true;
            }
            break;
        case PreservationState::Lost:
            summary.lostItems << finding.item;
            if (finding.item == QLatin1String("Pages")) {
                summary.pagesLost = true;
            }
            break;
        }
    }
    summary.warnings = warnings();

    const QString operationText = operation.isEmpty()
        ? QStringLiteral("Document")
        : operation;
    summary.headline = QStringLiteral("%1: %2 preserved, %3 changed, %4 expected, %5 lost.")
                           .arg(operationText)
                           .arg(summary.preserved)
                           .arg(summary.changed)
                           .arg(summary.expected)
                           .arg(summary.lost);
    summary.lines << summary.headline;
    for (const PreservationFinding &finding : findings) {
        if (finding.state != PreservationState::Preserved) {
            summary.lines << finding.summaryLine();
        }
    }
    if (summary.warnings.isEmpty() && checked) {
        summary.lines << QStringLiteral("No unexpected losses.");
    }
    return summary;
}

QString PreservationDiff::summary() const
{
    if (!checked) {
        return QStringLiteral("Preservation: not checked.");
    }
    const PreservationSummary structured = summaryStruct();
    QStringList parts;
    parts << QStringLiteral("Preservation: %1 changed, %2 expected, %3 lost.")
                 .arg(structured.changed)
                 .arg(structured.expected)
                 .arg(structured.lost);
    parts += problems();
    if (!hasChanges() && structured.expected == 0) {
        parts << QStringLiteral("All inspected items were preserved.");
    }
    return parts.join(QLatin1Char(' '));
}

bool DocumentPreservation::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString DocumentPreservation::unavailableReason()
{
    return QStringLiteral("This build was compiled without qpdf, so document preservation cannot be inspected.");
}

Result<DocumentSnapshot> DocumentPreservation::snapshot(const QString &path, const QString &password,
                                                      const SnapshotOptions &options)
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No PDF"), QStringLiteral("Choose a PDF to inspect."));
    }
    if (!QFileInfo(path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), path);
    }

#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(password);
    Q_UNUSED(options);
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("Preservation inspection is not available"),
                unavailableReason());
#else
    DocumentSnapshot snapshot;
    snapshot.path = QFileInfo(path).absoluteFilePath();

    QPDF pdf;
    try {
        const std::string filename = path.toStdString();
        const std::string openPassword = password.toStdString();
        pdf.processFile(filename.c_str(), openPassword.c_str());
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The PDF could not be opened"),
                    QString::fromUtf8(exception.what()));
    }

    try {
        snapshot.opened = true;
        snapshot.encryption = pdf.isEncrypted() ? PdfEncryptionState::Encrypted
                                                : PdfEncryptionState::NotEncrypted;
        snapshot.documentLanguage = objectText(pdf.getRoot().getKey("/Lang"));
        snapshot.metadata = readInfo(pdf);
        snapshot.attachmentNames = embeddedFileNames(pdf);
        const QPDFObjectHandle outlines = pdf.getRoot().getKey("/Outlines");
        snapshot.outlineEntryCount = outlines.isDictionary()
            ? countOutlineItems(outlines.getKey("/First"), 0)
            : 0;

        QPDFPageDocumentHelper pages(pdf);
        const auto allPages = pages.getAllPages();
        snapshot.pageCount = static_cast<int>(allPages.size());
        snapshot.pageSizes.reserve(snapshot.pageCount);
        for (int index = 0; index < snapshot.pageCount; ++index) {
            const QPDFObjectHandle page = allPages[static_cast<std::size_t>(index)].getObjectHandle();
            snapshot.pageSizes.append(pageSize(page));
            if (options.includePageContent) {
                snapshot.pageContentHashes.append(pageContentHash(page));
            }
            collectAnnotations(page, index, snapshot.linkAnnotationCount,
                               snapshot.annotationKeys);
        }

        const QPDFObjectHandle acroForm = pdf.getRoot().getKey("/AcroForm");
        const QPDFObjectHandle fields = acroForm.isDictionary() ? acroForm.getKey("/Fields")
                                                               : QPDFObjectHandle();
        if (fields.isArray()) {
            for (int index = 0; index < fields.getArrayNItems(); ++index) {
                collectFieldTree(fields.getArrayItem(index), QString(), 0,
                                 snapshot.formFieldNames, snapshot.signatureFieldNames);
            }
        }
        return snapshot;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("The PDF could not be inspected"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

PreservationDiff DocumentPreservation::compare(const DocumentSnapshot &before,
                                               const DocumentSnapshot &after)
{
    return compare(before, after, PreservationExpectation{});
}

PreservationDiff DocumentPreservation::compare(const DocumentSnapshot &before,
                                               const DocumentSnapshot &after,
                                               const PreservationExpectation &expectation)
{
    PreservationDiff diff;
    diff.operation = expectation.operation;
    diff.pagesBefore = before.pageCount;
    diff.pagesAfter = after.pageCount;
    diff.checked = before.opened && after.opened;
    if (!diff.checked) {
        diff.findings.append(PreservationFinding{QStringLiteral("Document"),
                                                 PreservationState::Changed,
                                                 QString(),
                                                 QString(),
                                                 QStringLiteral("One of the snapshots could not be opened, so preservation was not verified.")});
        return diff;
    }

    if (before.pageCount == after.pageCount) {
        diff.findings.append(PreservationFinding{QStringLiteral("Pages"),
                                                 PreservationState::Preserved,
                                                 QString::number(before.pageCount),
                                                 QString::number(after.pageCount),
                                                 QString()});
    } else if (expectation.expectedPageCount >= 0
               && after.pageCount == expectation.expectedPageCount) {
        const int difference = after.pageCount - before.pageCount;
        const QString operationText = expectation.operation.isEmpty()
            ? QStringLiteral("page operation")
            : expectation.operation;
        diff.findings.append(PreservationFinding{
            QStringLiteral("Pages"), PreservationState::Expected,
            QString::number(before.pageCount), QString::number(after.pageCount),
            difference < 0
                ? QStringLiteral("%1 page(s) were removed by the %2 as requested.")
                      .arg(-difference)
                      .arg(operationText)
                : QStringLiteral("%1 page(s) were added by the %2 as requested.")
                      .arg(difference)
                      .arg(operationText)});
    } else if (after.pageCount < before.pageCount) {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Pages"), PreservationState::Lost,
            QString::number(before.pageCount), QString::number(after.pageCount),
            QStringLiteral("%1 page(s) are missing from the output.")
                .arg(before.pageCount - after.pageCount)});
    } else {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Pages"), PreservationState::Changed,
            QString::number(before.pageCount), QString::number(after.pageCount),
            QStringLiteral("%1 page(s) were added to the output.")
                .arg(after.pageCount - before.pageCount)});
    }

    const int commonPages = std::min(static_cast<int>(before.pageSizes.size()),
                                     static_cast<int>(after.pageSizes.size()));
    bool sizesDiffer = false;
    for (int index = 0; index < commonPages; ++index) {
        const QSizeF oldSize = before.pageSizes.at(index);
        const QSizeF newSize = after.pageSizes.at(index);
        if (qAbs(oldSize.width() - newSize.width()) > kPageSizeTolerancePoints
            || qAbs(oldSize.height() - newSize.height()) > kPageSizeTolerancePoints) {
            sizesDiffer = true;
            diff.findings.append(PreservationFinding{
                QStringLiteral("Page %1 size").arg(index + 1), PreservationState::Changed,
                sizeText(oldSize), sizeText(newSize),
                QStringLiteral("The page dimensions changed.")});
        }
    }
    if (!sizesDiffer) {
        diff.findings.append(PreservationFinding{QStringLiteral("Page sizes"),
                                                 PreservationState::Preserved,
                                                 QStringLiteral("%1 page(s)").arg(commonPages),
                                                 QStringLiteral("%1 page(s)").arg(commonPages),
                                                 QString()});
    }

    if (expectation.checkPageContent) {
        const bool comparable = before.pageContentHashes.size() == before.pageCount
            && after.pageContentHashes.size() == after.pageCount
            && before.pageContentHashes.size() == after.pageContentHashes.size();
        if (!comparable) {
            diff.findings.append(PreservationFinding{
                QStringLiteral("Page content"), PreservationState::Changed,
                QString::number(before.pageContentHashes.size()),
                QString::number(after.pageContentHashes.size()),
                QStringLiteral("The page content could not be compared because the page counts differ or content hashing was unavailable.")});
        } else {
            bool contentDiffers = false;
            for (int index = 0; index < before.pageContentHashes.size(); ++index) {
                if (before.pageContentHashes.at(index) != after.pageContentHashes.at(index)) {
                    contentDiffers = true;
                    diff.findings.append(PreservationFinding{
                        QStringLiteral("Page %1 content").arg(index + 1),
                        PreservationState::Changed, QString(), QString(),
                        QStringLiteral("The decoded page content changed.")});
                }
            }
            if (!contentDiffers) {
                diff.findings.append(PreservationFinding{
                    QStringLiteral("Page content"), PreservationState::Preserved,
                    QStringLiteral("%1 page(s)").arg(before.pageCount),
                    QStringLiteral("%1 page(s)").arg(after.pageCount), QString()});
            }
        }
    }

    if (before.outlineEntryCount == after.outlineEntryCount) {
        diff.findings.append(PreservationFinding{QStringLiteral("Outline entries"),
                                                 PreservationState::Preserved,
                                                 QString::number(before.outlineEntryCount),
                                                 QString::number(after.outlineEntryCount),
                                                 QString()});
    } else if (after.outlineEntryCount < before.outlineEntryCount) {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Outline entries"), PreservationState::Lost,
            QString::number(before.outlineEntryCount),
            QString::number(after.outlineEntryCount),
            QStringLiteral("%1 bookmark(s) are missing from the output.")
                .arg(before.outlineEntryCount - after.outlineEntryCount)});
    } else {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Outline entries"), PreservationState::Changed,
            QString::number(before.outlineEntryCount),
            QString::number(after.outlineEntryCount),
            QStringLiteral("The output has %1 additional bookmark(s).")
                .arg(after.outlineEntryCount - before.outlineEntryCount)});
    }

    if (before.linkAnnotationCount == after.linkAnnotationCount) {
        diff.findings.append(PreservationFinding{QStringLiteral("Link annotations"),
                                                 PreservationState::Preserved,
                                                 QString::number(before.linkAnnotationCount),
                                                 QString::number(after.linkAnnotationCount),
                                                 QString()});
    } else if (after.linkAnnotationCount < before.linkAnnotationCount) {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Link annotations"), PreservationState::Lost,
            QString::number(before.linkAnnotationCount),
            QString::number(after.linkAnnotationCount),
            QStringLiteral("%1 link annotation(s) are missing from the output.")
                .arg(before.linkAnnotationCount - after.linkAnnotationCount)});
    } else {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Link annotations"), PreservationState::Changed,
            QString::number(before.linkAnnotationCount),
            QString::number(after.linkAnnotationCount),
            QStringLiteral("The output has %1 additional link annotation(s).")
                .arg(after.linkAnnotationCount - before.linkAnnotationCount)});
    }

    compareNameLists(QStringLiteral("Form fields"), before.formFieldNames, after.formFieldNames,
                     diff, QStringLiteral("The form field \"%1\" is missing from the output."),
                     QStringLiteral("The output has an additional form field \"%1\"."));

    compareNameLists(QStringLiteral("Annotations"), before.annotationKeys, after.annotationKeys,
                     diff, QStringLiteral("The annotation \"%1\" is missing from the output."),
                     expectation.expectAnnotationAdditions
                         ? QStringLiteral("The annotation \"%1\" was added by the operation.")
                         : QStringLiteral("The output has an additional annotation \"%1\"."),
                     expectation.expectAnnotationAdditions ? PreservationState::Expected
                                                           : PreservationState::Changed);

    compareNameLists(QStringLiteral("Attachments"), before.attachmentNames, after.attachmentNames,
                     diff, QStringLiteral("The attachment \"%1\" is missing from the output."),
                     QStringLiteral("The output has an additional attachment \"%1\"."));

    if (before.documentLanguage == after.documentLanguage) {
        diff.findings.append(PreservationFinding{QStringLiteral("Document language"),
                                                 PreservationState::Preserved,
                                                 before.documentLanguage,
                                                 after.documentLanguage,
                                                 QString()});
    } else if (!before.documentLanguage.isEmpty() && after.documentLanguage.isEmpty()) {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Document language"), PreservationState::Lost,
            before.documentLanguage, QString(),
            QStringLiteral("The document language declaration was removed.")});
    } else {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Document language"), PreservationState::Changed,
            before.documentLanguage, after.documentLanguage,
            QStringLiteral("The document language changed.")});
    }

    const struct
    {
        const char *label;
        PdfInfoField field;
    } metadataFields[] = {
        {"Title", PdfInfoField::Title},
        {"Author", PdfInfoField::Author},
        {"Subject", PdfInfoField::Subject},
        {"Keywords", PdfInfoField::Keywords},
        {"Creator", PdfInfoField::Creator},
        {"Producer", PdfInfoField::Producer},
        {"Creation date", PdfInfoField::CreationDate},
        {"Modification date", PdfInfoField::ModificationDate},
    };
    for (const auto &entry : metadataFields) {
        const QString item = QStringLiteral("Metadata: %1").arg(QLatin1String(entry.label));
        const QString oldValue = pdfInfoFieldValue(before.metadata, entry.field);
        const QString newValue = pdfInfoFieldValue(after.metadata, entry.field);
        if (oldValue == newValue) {
            diff.findings.append(PreservationFinding{item, PreservationState::Preserved,
                                                     oldValue, newValue, QString()});
        } else if (!oldValue.isEmpty() && newValue.isEmpty()) {
            diff.findings.append(PreservationFinding{
                item, PreservationState::Lost, oldValue, newValue,
                QStringLiteral("The metadata field was removed.")});
        } else {
            diff.findings.append(PreservationFinding{
                item, PreservationState::Changed, oldValue, newValue,
                QStringLiteral("The metadata value changed.")});
        }
    }

    if (before.signatureFieldNames.isEmpty() && after.signatureFieldNames.isEmpty()) {
        diff.findings.append(PreservationFinding{QStringLiteral("Digital signatures"),
                                                 PreservationState::Preserved,
                                                 QString(), QString(), QString()});
    } else if (!before.signatureFieldNames.isEmpty()
               && before.path != after.path) {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Digital signatures"), PreservationState::Lost,
            joinNames(before.signatureFieldNames), joinNames(after.signatureFieldNames),
            QStringLiteral("The document was rewritten, so the signed byte ranges no longer match the output and any existing signature is invalidated.")});
    } else {
        compareNameLists(QStringLiteral("Digital signatures"),
                         before.signatureFieldNames, after.signatureFieldNames, diff,
                         QStringLiteral("The signature field \"%1\" is missing from the output."),
                         QStringLiteral("The output has an additional signature field \"%1\"."));
    }

    if (before.encryption == after.encryption) {
        diff.findings.append(PreservationFinding{QStringLiteral("Encryption"),
                                                 PreservationState::Preserved,
                                                 pdfEncryptionStateName(before.encryption),
                                                 pdfEncryptionStateName(after.encryption),
                                                 QString()});
    } else {
        diff.findings.append(PreservationFinding{
            QStringLiteral("Encryption"), PreservationState::Changed,
            pdfEncryptionStateName(before.encryption),
            pdfEncryptionStateName(after.encryption),
            QStringLiteral("The encryption state changed.")});
    }

    return diff;
}

} // namespace averunie
