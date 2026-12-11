#include "PdfFormInspector.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>

#include <algorithm>
#include <exception>
#include <set>
#include <string>
#include <utility>
#include <vector>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/Pl_Flate.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace averunie {
namespace {

constexpr int kMaxFieldDepth = 64;

bool pathsReferToSameFile(const QString &first, const QString &second)
{
    if (first.trimmed().isEmpty() || second.trimmed().isEmpty()) {
        return false;
    }
    const QString left = QFileInfo(first).absoluteFilePath();
    const QString right = QFileInfo(second).absoluteFilePath();
#ifdef Q_OS_WIN
    return left.compare(right, Qt::CaseInsensitive) == 0;
#else
    return left == right;
#endif
}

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

QString valueText(QPDFObjectHandle value, FormFieldType type)
{
    if (value.isString()) {
        try {
            return QString::fromStdString(value.getUTF8Value());
        } catch (const std::exception &) {
            return QString::fromStdString(value.getStringValue());
        }
    }
    if (value.isName()) {
        return objectText(value);
    }
    if (value.isArray()) {
        QStringList parts;
        for (int index = 0; index < value.getArrayNItems(); ++index) {
            const QString part = valueText(value.getArrayItem(index), type);
            if (!part.isEmpty()) {
                parts << part;
            }
        }
        return parts.join(QStringLiteral(", "));
    }
    if (type == FormFieldType::Signature && value.isDictionary()) {
        const QString signer = objectText(value.getKey("/Name"));
        return signer.isEmpty() ? QStringLiteral("(signed)") : signer;
    }
    return {};
}

/// Maps page and annotation objects to zero-based page indexes.
struct PageLookup
{
    QHash<QString, int> pageByObject;
};

QString objectKey(QPDFObjectHandle object)
{
    QPDFObjGen id = object.getObjGen();
    return QStringLiteral("%1.%2").arg(id.getObj()).arg(id.getGen());
}

PageLookup buildPageLookup(QPDF &pdf)
{
    PageLookup lookup;
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    int index = 0;
    for (auto &page : pages) {
        QPDFObjectHandle handle = page.getObjectHandle();
        lookup.pageByObject.insert(objectKey(handle), index);
        QPDFObjectHandle annotations = handle.getKey("/Annots");
        if (annotations.isArray()) {
            for (int item = 0; item < annotations.getArrayNItems(); ++item) {
                lookup.pageByObject.insert(objectKey(annotations.getArrayItem(item)), index);
            }
        }
        ++index;
    }
    return lookup;
}

int pageIndexForWidgets(const FieldList &widgets, const PageLookup &lookup)
{
    for (QPDFObjectHandle widget : widgets) {
        auto found = lookup.pageByObject.constFind(objectKey(widget));
        if (found != lookup.pageByObject.constEnd()) {
            return *found;
        }
        QPDFObjectHandle page = widget.getKey("/P");
        if (page.isDictionary()) {
            found = lookup.pageByObject.constFind(objectKey(page));
            if (found != lookup.pageByObject.constEnd()) {
                return *found;
            }
        }
    }
    return -1;
}

struct RawField
{
    QString name;
    QPDFObjectHandle object;
    QString fieldType;
    int flags = 0;
    QPDFObjectHandle value;
    QPDFObjectHandle defaultValue;
    QString alternativeName;
    int maxLength = -1;
    QStringList options;
    QVector<int> selectedIndexes;
    FieldList widgets;
};

/// The inheritable attributes of ISO 32000 table 221 that Averunie cares
/// about, resolved down the field tree.
struct InheritedField
{
    QPDFObjectHandle type;
    QPDFObjectHandle flags;
    QPDFObjectHandle value;
    QPDFObjectHandle defaultValue;
    QPDFObjectHandle alternativeName;
    QPDFObjectHandle maxLength;
    QPDFObjectHandle options;
    QPDFObjectHandle selectedIndexes;
};

QPDFObjectHandle inheritedKey(QPDFObjectHandle node, const char *key,
                              QPDFObjectHandle parent)
{
    return node.hasKey(key) ? node.getKey(key) : parent;
}

QStringList choiceOptions(QPDFObjectHandle options)
{
    QStringList result;
    if (!options.isArray()) {
        return result;
    }
    for (int index = 0; index < options.getArrayNItems(); ++index) {
        QPDFObjectHandle option = options.getArrayItem(index);
        // [export, display] pairs show the display text; plain strings are
        // both the export and the display value.
        if (option.isArray() && option.getArrayNItems() > 1) {
            option = option.getArrayItem(1);
        }
        result << valueText(option, FormFieldType::Choice);
    }
    return result;
}

QVector<int> selectedIndexes(QPDFObjectHandle indexes)
{
    QVector<int> result;
    if (!indexes.isArray()) {
        return result;
    }
    for (int index = 0; index < indexes.getArrayNItems(); ++index) {
        QPDFObjectHandle item = indexes.getArrayItem(index);
        if (item.isInteger()) {
            result.append(static_cast<int>(item.getIntValue()));
        }
    }
    return result;
}

/// Walks the field tree, inheriting /FT, /Ff, /V, /DV, /TU and /MaxLen from
/// parents, and keeps the terminal fields. Widget annotations without their own
/// /T are attached to the field that owns them instead of becoming separate
/// entries. A repeated indirect node marks a cycle and is skipped, and the walk
/// stops beyond kMaxFieldDepth.
void collectFieldTree(QPDFObjectHandle node, const QString &prefix,
                      const InheritedField &inherited, int depth,
                      std::set<std::string> &ancestors, std::vector<RawField> &fields)
{
    if (depth > kMaxFieldDepth || !node.isDictionary()) {
        return;
    }

    std::string ancestorKey;
    if (node.isIndirect()) {
        ancestorKey = objectKey(node).toStdString();
        if (!ancestors.insert(ancestorKey).second) {
            return;
        }
    }

    QString name = prefix;
    const QString partial = objectText(node.getKey("/T"));
    if (!partial.isEmpty()) {
        name = prefix.isEmpty() ? partial : prefix + QLatin1Char('.') + partial;
    }

    InheritedField effective;
    effective.type = inheritedKey(node, "/FT", inherited.type);
    effective.flags = inheritedKey(node, "/Ff", inherited.flags);
    effective.value = inheritedKey(node, "/V", inherited.value);
    effective.defaultValue = inheritedKey(node, "/DV", inherited.defaultValue);
    effective.alternativeName = inheritedKey(node, "/TU", inherited.alternativeName);
    effective.maxLength = inheritedKey(node, "/MaxLen", inherited.maxLength);
    effective.options = inheritedKey(node, "/Opt", inherited.options);
    effective.selectedIndexes = inheritedKey(node, "/I", inherited.selectedIndexes);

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

    if (childFields.empty() && effective.type.isName()) {
        RawField field;
        field.name = name;
        field.object = node;
        field.fieldType = objectText(effective.type);
        field.flags = effective.flags.isInteger()
                          ? static_cast<int>(effective.flags.getIntValue())
                          : 0;
        field.value = effective.value;
        field.defaultValue = effective.defaultValue;
        field.alternativeName = objectText(effective.alternativeName);
        field.maxLength = effective.maxLength.isInteger()
                              ? static_cast<int>(effective.maxLength.getIntValue())
                              : -1;
        field.options = choiceOptions(effective.options);
        field.selectedIndexes = selectedIndexes(effective.selectedIndexes);
        field.widgets = std::move(widgets);
        fields.push_back(std::move(field));
    }
    for (QPDFObjectHandle child : childFields) {
        collectFieldTree(child, name, effective, depth + 1, ancestors, fields);
    }

    if (!ancestorKey.empty()) {
        ancestors.erase(ancestorKey);
    }
}

QString buttonState(const RawField &field)
{
    QPDFObjectHandle value = field.value;
    if (value.isName()) {
        return objectText(value);
    }
    for (QPDFObjectHandle widget : field.widgets) {
        const QString state = objectText(widget.getKey("/AS"));
        if (!state.isEmpty()) {
            return state;
        }
    }
    return {};
}

PdfFormField makeField(RawField &raw, const PageLookup &lookup)
{
    PdfFormField field;
    field.fullyQualifiedName = raw.name;
    field.type = classifyFormFieldType(raw.fieldType, raw.flags);
    field.readOnly = (raw.flags & kFieldFlagReadOnly) != 0;
    field.required = (raw.flags & kFieldFlagRequired) != 0;
    field.pageIndex = pageIndexForWidgets(raw.widgets, lookup);
    field.value = valueText(raw.value, field.type);
    field.defaultValue = valueText(raw.defaultValue, field.type);
    field.alternativeName = raw.alternativeName;
    field.maxLength = raw.maxLength;
    field.options = raw.options;
    field.selectedIndexes = raw.selectedIndexes;
    if (field.type == FormFieldType::CheckBox || field.type == FormFieldType::RadioButton) {
        const QString state = buttonState(raw);
        field.checked = !state.isEmpty() && state != QStringLiteral("Off");
        field.value = state.isEmpty() ? QStringLiteral("Off") : state;
    }
    return field;
}

std::vector<RawField> readFields(QPDFObjectHandle acroForm)
{
    std::vector<RawField> fields;
    QPDFObjectHandle entries = acroForm.getKey("/Fields");
    if (!entries.isArray()) {
        return fields;
    }
    for (int index = 0; index < entries.getArrayNItems(); ++index) {
        std::set<std::string> ancestors;
        collectFieldTree(entries.getArrayItem(index), QString(), InheritedField{}, 0,
                         ancestors, fields);
    }
    return fields;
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

QString checkboxOnState(const RawField &field)
{
    for (QPDFObjectHandle widget : field.widgets) {
        QPDFObjectHandle normal = widget.getKey("/AP").getKey("/N");
        if (normal.isDictionary()) {
            for (const std::string &key : normal.getKeys()) {
                if (key != "/Off") {
                    return QString::fromStdString(key);
                }
            }
        }
        QPDFObjectHandle state = widget.getKey("/AS");
        if (state.isName() && state.getName() != "/Off") {
            return QString::fromStdString(state.getName());
        }
    }
    QPDFObjectHandle value = field.value;
    if (value.isName() && value.getName() != "/Off") {
        return QString::fromStdString(value.getName());
    }
    return QStringLiteral("/Yes");
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

FormFieldType classifyFormFieldType(const QString &fieldType, int fieldFlags)
{
    QString name = fieldType.trimmed();
    if (name.startsWith(QLatin1Char('/'))) {
        name.remove(0, 1);
    }
    if (name == QStringLiteral("Tx")) {
        return FormFieldType::Text;
    }
    if (name == QStringLiteral("Btn")) {
        if ((fieldFlags & kFieldFlagPushButton) != 0) {
            return FormFieldType::PushButton;
        }
        if ((fieldFlags & kFieldFlagRadio) != 0) {
            return FormFieldType::RadioButton;
        }
        return FormFieldType::CheckBox;
    }
    if (name == QStringLiteral("Ch")) {
        return FormFieldType::Choice;
    }
    if (name == QStringLiteral("Sig")) {
        return FormFieldType::Signature;
    }
    return FormFieldType::Unknown;
}

QString formFieldTypeName(FormFieldType type)
{
    switch (type) {
    case FormFieldType::Text:
        return QStringLiteral("Text");
    case FormFieldType::CheckBox:
        return QStringLiteral("Checkbox");
    case FormFieldType::RadioButton:
        return QStringLiteral("Radio button");
    case FormFieldType::PushButton:
        return QStringLiteral("Push button");
    case FormFieldType::Choice:
        return QStringLiteral("Choice");
    case FormFieldType::Signature:
        return QStringLiteral("Signature");
    case FormFieldType::Unknown:
        break;
    }
    return QStringLiteral("Unknown");
}

PdfFormKind classifyForm(const PdfFormStructure &structure)
{
    if (structure.xfaPresent) {
        return PdfFormKind::Xfa;
    }
    if (structure.acroFormPresent) {
        return PdfFormKind::AcroForm;
    }
    return PdfFormKind::None;
}

QString pdfFormKindDescription(PdfFormKind kind)
{
    switch (kind) {
    case PdfFormKind::AcroForm:
        return QStringLiteral("AcroForm. Basic interactive fields can be inspected.");
    case PdfFormKind::Xfa:
        return QStringLiteral("XFA form. XFA forms are not supported; only a basic AcroForm layer, if present, can be inspected.");
    case PdfFormKind::None:
        break;
    }
    return QStringLiteral("No form was detected.");
}

bool PdfFormField::isWritable() const
{
    return !readOnly && (type == FormFieldType::Text || type == FormFieldType::CheckBox);
}

FormField PdfFormField::toDocumentField(ObjectId id) const
{
    FormField field;
    field.id = id;
    field.name = fullyQualifiedName;
    field.fieldType = formFieldTypeName(type);
    field.value = value;
    field.readOnly = readOnly;
    field.required = required;
    field.pageIndex = pageIndex;
    return field;
}

PdfFormKind PdfFormInspection::kind() const
{
    return classifyForm({acroFormChecked && acroFormPresent, xfaPresent,
                         static_cast<int>(fields.size())});
}

int PdfFormInspection::writableFieldCount() const
{
    int count = 0;
    for (const PdfFormField &field : fields) {
        if (field.isWritable()) {
            ++count;
        }
    }
    return count;
}

QString PdfFormInspection::summary() const
{
    QStringList lines;
    lines << QStringLiteral("File: %1").arg(path);
    lines << (opened ? QStringLiteral("Opened: yes.") : QStringLiteral("Opened: no."));
    if (!acroFormChecked) {
        lines << QStringLiteral("Form structure: not inspected.");
    } else if (xfaPresent) {
        lines << QStringLiteral("XFA form: present. XFA is not supported.");
        if (acroFormPresent) {
            lines << QStringLiteral("A basic AcroForm layer is also present and can be listed.");
        }
    } else if (acroFormPresent) {
        lines << QStringLiteral("AcroForm: present.");
    } else {
        lines << QStringLiteral("AcroForm: absent.");
    }
    if (!fields.isEmpty()) {
        lines << QStringLiteral("Fields: %1 (%2 writable).")
                     .arg(static_cast<int>(fields.size()))
                     .arg(writableFieldCount());
    }
    for (const QString &note : notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

Status PdfFormInspectionRequest::validate() const
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to inspect."));
    }
    return {};
}

Status PdfFormValueRequest::validate() const
{
    if (inputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF with a form."));
    }
    if (outputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No output file"),
                    QStringLiteral("Choose where to write the updated copy."));
    }
    if (fieldName.trimmed().isEmpty()) {
        return fail(QStringLiteral("No field selected"),
                    QStringLiteral("Choose a form field to update."));
    }
    if (pathsReferToSameFile(inputPath, outputPath)) {
        return fail(QStringLiteral("Output would overwrite the input"),
                    QStringLiteral("Choose a different output file; the original is never modified."));
    }
    return {};
}

bool PdfFormInspector::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfFormInspector::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral("This build was compiled without qpdf. Install qpdf and rebuild to inspect or edit PDF forms.");
#endif
}

bool PdfFormInspector::canWriteFieldValues()
{
    return isAvailable();
}

Result<PdfFormInspection> PdfFormInspector::inspect(const PdfFormInspectionRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.path);
    }

    PdfFormInspection result;
    result.path = QFileInfo(request.path).absoluteFilePath();

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF form inspection is not available"),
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

        QPDFObjectHandle acroForm = pdf.getRoot().getKey("/AcroForm");
        result.acroFormChecked = true;
        result.acroFormPresent = acroForm.isDictionary();
        result.xfaPresent = result.acroFormPresent && acroForm.hasKey("/XFA");

        if (result.acroFormPresent) {
            const PageLookup lookup = buildPageLookup(pdf);
            std::vector<RawField> fields = readFields(acroForm);
            for (RawField &field : fields) {
                result.fields.push_back(makeField(field, lookup));
            }
        }

        if (result.xfaPresent) {
            result.notes << QStringLiteral(
                "XFA form detected. XFA forms are not supported; field values shown here come only from the basic AcroForm layer.");
        } else if (!result.acroFormPresent) {
            result.notes << QStringLiteral("No AcroForm was found, so there are no interactive fields to list.");
        }
        return result;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF forms could not be inspected"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

Status PdfFormInspector::setFieldValue(const PdfFormValueRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return status;
    }

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF form editing is not available"),
                unavailableReason());
#else
    if (!QFileInfo(request.inputPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("Input file not found"), request.inputPath);
    }
    if (!QFileInfo(request.outputPath).absoluteDir().exists()) {
        return fail(QStringLiteral("Output folder does not exist"),
                    QFileInfo(request.outputPath).absolutePath());
    }

    QPDF pdf;
    try {
        openPdf(pdf, request.inputPath, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    if (pdf.isEncrypted() && !pdf.ownerPasswordMatched() && !pdf.allowModifyForm() &&
        !pdf.allowModifyAll()) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("The document does not allow form changes"),
                    QStringLiteral("It was opened with a password that does not grant form filling or modification."));
    }

    try {
        QPDFObjectHandle acroForm = pdf.getRoot().getKey("/AcroForm");
        if (!acroForm.isDictionary()) {
            return fail(ErrorCode::UnsupportedFormat,
                        QStringLiteral("The PDF has no AcroForm"),
                        QStringLiteral("There are no interactive fields to update."));
        }
        if (acroForm.hasKey("/XFA")) {
            return fail(ErrorCode::UnsupportedFormat,
                        QStringLiteral("XFA forms are not supported"),
                        QStringLiteral("Editing an XFA form could be ignored or overridden by the XFA layer, so Averunie refuses it."));
        }

        std::vector<RawField> fields = readFields(acroForm);
        auto found = std::find_if(fields.begin(), fields.end(), [&request](const RawField &field) {
            return field.name == request.fieldName;
        });
        if (found == fields.end()) {
            return fail(QStringLiteral("Field not found"),
                        QStringLiteral("No field is named \"%1\".").arg(request.fieldName));
        }

        const FormFieldType type = classifyFormFieldType(found->fieldType, found->flags);
        if (type != FormFieldType::Text && type != FormFieldType::CheckBox) {
            return fail(ErrorCode::UnsupportedFormat,
                        QStringLiteral("This field type cannot be written"),
                        QStringLiteral("%1 fields are read-only in Averunie; only simple text and checkbox fields can be updated.")
                            .arg(formFieldTypeName(type)));
        }
        if ((found->flags & kFieldFlagReadOnly) != 0) {
            return fail(QStringLiteral("The field is read-only"),
                        QStringLiteral("The document marks \"%1\" as read-only.").arg(request.fieldName));
        }

        if (type == FormFieldType::Text) {
            found->object.replaceKey("/V",
                                     QPDFObjectHandle::newUnicodeString(request.value.toStdString()));
            // Existing appearance streams are stale after the value changes.
            acroForm.replaceKey("/NeedAppearances", QPDFObjectHandle::newBool(true));
        } else {
            const QString onState = checkboxOnState(*found);
            const QString state = request.checked ? onState : QStringLiteral("/Off");
            found->object.replaceKey("/V", QPDFObjectHandle::newName(state.toStdString()));
            for (QPDFObjectHandle widget : found->widgets) {
                if (widget.getKey("/AP").getKey("/N").isDictionary()) {
                    widget.replaceKey("/AS", QPDFObjectHandle::newName(state.toStdString()));
                }
            }
        }

        const std::string output = request.outputPath.toStdString();
        QPDFWriter writer(pdf, output.c_str());
        Pl_Flate::setCompressionLevel(9);
        writer.setStreamDataMode(qpdf_s_compress);
        writer.write();
        return {};
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The form value could not be written"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

} // namespace averunie

