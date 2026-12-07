#include "SignatureInspector.h"

#include <QFileInfo>
#include <QHash>

#include <exception>
#include <string>
#include <utility>
#include <vector>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#endif

namespace averunie {
namespace {

constexpr int kMaxFieldDepth = 64;

#ifdef AVERUNIE_HAVE_QPDF

// qpdf's accessors are non-const, so handles are always taken and kept by
// value. A handle is a cheap reference to the underlying object.

using FieldList = std::vector<QPDFObjectHandle>;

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

QString objectKey(QPDFObjectHandle object)
{
    QPDFObjGen id = object.getObjGen();
    return QStringLiteral("%1.%2").arg(id.getObj()).arg(id.getGen());
}

QHash<QString, int> buildPageMap(QPDF &pdf)
{
    QHash<QString, int> pageMap;
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    int index = 0;
    for (auto &page : pages) {
        QPDFObjectHandle handle = page.getObjectHandle();
        pageMap.insert(objectKey(handle), index);
        QPDFObjectHandle annotations = handle.getKey("/Annots");
        if (annotations.isArray()) {
            for (int item = 0; item < annotations.getArrayNItems(); ++item) {
                pageMap.insert(objectKey(annotations.getArrayItem(item)), index);
            }
        }
        ++index;
    }
    return pageMap;
}

int pageIndexForWidgets(const FieldList &widgets, const QHash<QString, int> &pageMap)
{
    for (QPDFObjectHandle widget : widgets) {
        auto found = pageMap.constFind(objectKey(widget));
        if (found != pageMap.constEnd()) {
            return *found;
        }
        QPDFObjectHandle page = widget.getKey("/P");
        if (page.isDictionary()) {
            found = pageMap.constFind(objectKey(page));
            if (found != pageMap.constEnd()) {
                return *found;
            }
        }
    }
    return -1;
}

struct RawSignatureField
{
    QString name;
    QString fieldType;
    QPDFObjectHandle value;
    FieldList widgets;
};

void collectFieldTree(QPDFObjectHandle node, const QString &prefix,
                      QPDFObjectHandle inheritedType, QPDFObjectHandle inheritedValue,
                      int depth, std::vector<RawSignatureField> &fields)
{
    if (depth > kMaxFieldDepth || !node.isDictionary()) {
        return;
    }

    QString name = prefix;
    const QString partial = objectText(node.getKey("/T"));
    if (!partial.isEmpty()) {
        name = prefix.isEmpty() ? partial : prefix + QLatin1Char('.') + partial;
    }

    QPDFObjectHandle type = node.hasKey("/FT") ? node.getKey("/FT") : inheritedType;
    QPDFObjectHandle value = node.hasKey("/V") ? node.getKey("/V") : inheritedValue;

    std::vector<QPDFObjectHandle> childFields;
    FieldList widgets;
    QPDFObjectHandle kids = node.getKey("/Kids");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            QPDFObjectHandle kid = kids.getArrayItem(index);
            if (!kid.isDictionary()) {
                continue;
            }
            const bool isChildField = kid.hasKey("/T") || kid.hasKey("/FT") || kid.hasKey("/Kids");
            if (isChildField) {
                childFields.push_back(kid);
            } else if (kid.getKey("/Subtype").isName()) {
                widgets.push_back(kid);
            }
        }
    }
    if (node.getKey("/Subtype").isName()) {
        widgets.push_back(node);
    }

    if (childFields.empty() && type.isName()) {
        RawSignatureField field;
        field.name = name;
        field.fieldType = objectText(type);
        field.value = value;
        field.widgets = std::move(widgets);
        fields.push_back(std::move(field));
    }
    for (QPDFObjectHandle child : childFields) {
        collectFieldTree(child, name, type, value, depth + 1, fields);
    }
}

QVector<qint64> byteRangeValues(QPDFObjectHandle object)
{
    QVector<qint64> values;
    if (!object.isArray()) {
        return values;
    }
    for (int index = 0; index < object.getArrayNItems(); ++index) {
        QPDFObjectHandle item = object.getArrayItem(index);
        if (item.isInteger()) {
            values.append(static_cast<qint64>(item.getIntValue()));
        }
    }
    return values;
}

void openPdf(QPDF &pdf, const QString &path, const QString &password)
{
    const std::string filename = path.toStdString();
    const std::string secret = password.toStdString();
    pdf.processFile(filename.c_str(), secret.c_str());
}

std::unexpected<Error> openError(const QString &password)
{
    if (password.isEmpty()) {
        return fail(ErrorCode::PasswordRequired,
                    QStringLiteral("The PDF could not be opened"),
                    QStringLiteral("It may be password protected or damaged. If it is protected, supply the document password."));
    }
    return fail(ErrorCode::InvalidDocument,
                QStringLiteral("The PDF could not be opened"),
                QStringLiteral("The password may be incorrect, or the file may be damaged."));
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

QString PdfSignatureField::summaryLine() const
{
    QStringList parts;
    parts << (fullyQualifiedName.isEmpty() ? QStringLiteral("(unnamed field)")
                                          : fullyQualifiedName);
    parts << (signatureDictionaryPresent ? QStringLiteral("signed")
                                        : QStringLiteral("unsigned"));
    if (!signerName.isEmpty()) {
        parts << QStringLiteral("signer: %1").arg(signerName);
    }
    if (pageIndex >= 0) {
        parts << QStringLiteral("page %1").arg(pageIndex + 1);
    }
    return parts.join(QStringLiteral(", "));
}

bool PdfSignatureInspection::isSigned() const
{
    for (const PdfSignatureField &field : signatures) {
        if (field.signatureDictionaryPresent) {
            return true;
        }
    }
    return false;
}

int PdfSignatureInspection::signedFieldCount() const
{
    int count = 0;
    for (const PdfSignatureField &field : signatures) {
        if (field.signatureDictionaryPresent) {
            ++count;
        }
    }
    return count;
}

QString PdfSignatureInspection::modificationWarning() const
{
    if (!isSigned()) {
        return {};
    }
    return signedPdfModificationWarning(signedFieldCount());
}

QString PdfSignatureInspection::summary() const
{
    QStringList lines;
    lines << QStringLiteral("File: %1").arg(path);
    lines << (opened ? QStringLiteral("Opened: yes.") : QStringLiteral("Opened: no."));
    if (!checked) {
        lines << QStringLiteral("Signatures: not inspected.");
    } else if (signatures.isEmpty()) {
        lines << QStringLiteral("Signature fields: none.");
    } else {
        lines << QStringLiteral("Signature fields: %1 (%2 signed).")
                     .arg(static_cast<int>(signatures.size()))
                     .arg(signedFieldCount());
        for (const PdfSignatureField &field : signatures) {
            lines << QStringLiteral("- %1").arg(field.summaryLine());
        }
    }
    const QString warning = modificationWarning();
    if (!warning.isEmpty()) {
        lines << warning;
    }
    for (const QString &note : notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

Status PdfSignatureInspectionRequest::validate() const
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to inspect."));
    }
    return {};
}

bool byteRangeCoversWholeFile(const QVector<qint64> &byteRange, qint64 fileSize)
{
    if (byteRange.size() != 4 || fileSize <= 0) {
        return false;
    }
    const qint64 firstStart = byteRange.at(0);
    const qint64 firstLength = byteRange.at(1);
    const qint64 secondStart = byteRange.at(2);
    const qint64 secondLength = byteRange.at(3);
    if (firstStart != 0 || firstLength <= 0 || secondLength <= 0) {
        return false;
    }
    if (secondStart < firstStart + firstLength) {
        return false;
    }
    return secondStart + secondLength >= fileSize;
}

QString signedPdfModificationWarning(int signatureCount)
{
    const QString lead = signatureCount == 1
        ? QStringLiteral("This document contains a digital signature.")
        : QStringLiteral("This document contains %1 digital signatures.").arg(signatureCount);
    return lead + QStringLiteral(
        " Any modification will invalidate the existing signature and may be reported as a change by PDF readers."
        " Averunie does not verify certificate trust or cryptographic validity; it only reports the signature structures it can detect.");
}

bool SignatureInspector::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString SignatureInspector::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral("This build was compiled without qpdf. Install qpdf and rebuild to inspect PDF signatures.");
#endif
}

Result<PdfSignatureInspection> SignatureInspector::inspect(
    const PdfSignatureInspectionRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.path);
    }

    PdfSignatureInspection result;
    result.path = QFileInfo(request.path).absoluteFilePath();

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF signature inspection is not available"),
                unavailableReason());
#else
    QPDF pdf;
    try {
        openPdf(pdf, request.path, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    try {
        result.opened = true;
        result.inspectedWithQpdf = true;
        result.checked = true;

        QPDFObjectHandle acroForm = pdf.getRoot().getKey("/AcroForm");
        if (!acroForm.isDictionary()) {
            result.notes << QStringLiteral(
                "No AcroForm was found. Signatures that are not attached to form fields are not reported.");
        } else {
            const QHash<QString, int> pageMap = buildPageMap(pdf);
            QPDFObjectHandle entries = acroForm.getKey("/Fields");
            std::vector<RawSignatureField> raw;
            if (entries.isArray()) {
                for (int index = 0; index < entries.getArrayNItems(); ++index) {
                    collectFieldTree(entries.getArrayItem(index), QString(), {}, {}, 0, raw);
                }
            }
            const qint64 fileSize = QFileInfo(request.path).size();
            for (RawSignatureField &field : raw) {
                QString fieldType = field.fieldType;
                if (fieldType.startsWith(QLatin1Char('/'))) {
                    fieldType.remove(0, 1);
                }
                if (fieldType != QStringLiteral("Sig")) {
                    continue;
                }
                PdfSignatureField signature;
                signature.fullyQualifiedName = field.name;
                signature.pageIndex = pageIndexForWidgets(field.widgets, pageMap);
                signature.signatureDictionaryPresent = field.value.isDictionary();
                if (signature.signatureDictionaryPresent) {
                    signature.signerName = objectText(field.value.getKey("/Name"));
                    signature.reason = objectText(field.value.getKey("/Reason"));
                    signature.signingTime = objectText(field.value.getKey("/M"));
                    signature.filter = objectText(field.value.getKey("/Filter"));
                    signature.subFilter = objectText(field.value.getKey("/SubFilter"));
                    const QVector<qint64> byteRange =
                        byteRangeValues(field.value.getKey("/ByteRange"));
                    signature.byteRangePresent = !byteRange.isEmpty();
                    signature.coversWholeDocument = byteRangeCoversWholeFile(byteRange, fileSize);
                    if (!signature.byteRangePresent) {
                        result.notes << QStringLiteral(
                            "A signature dictionary without a byte range was found; its coverage cannot be determined.");
                    }
                } else {
                    result.notes << QStringLiteral(
                        "The signature field \"%1\" is empty; the document is not signed there.")
                                         .arg(field.name);
                }
                result.signatures.push_back(signature);
            }
        }
        return result;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF signatures could not be inspected"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

} // namespace averunie
