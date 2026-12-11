#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"

namespace averunie {

/// Field flags from ISO 32000 (the /Ff entry).
inline constexpr int kFieldFlagReadOnly = 1 << 0;
inline constexpr int kFieldFlagRequired = 1 << 1;
inline constexpr int kFieldFlagPushButton = 1 << 15;
inline constexpr int kFieldFlagRadio = 1 << 16;

/// The field types Averunie can tell apart. Anything else stays Unknown
/// instead of being guessed.
enum class FormFieldType
{
    Unknown,
    Text,
    CheckBox,
    RadioButton,
    PushButton,
    Choice,
    Signature
};

/// Classify a PDF field type name ("/Tx", "/Btn", "/Ch", "/Sig") together with
/// the button field flags. A leading slash is optional.
[[nodiscard]] FormFieldType classifyFormFieldType(const QString &fieldType, int fieldFlags = 0);
[[nodiscard]] QString formFieldTypeName(FormFieldType type);

/// What an AcroForm dictionary exposes, independent of any PDF backend.
struct PdfFormStructure
{
    bool acroFormPresent = false;
    bool xfaPresent = false;
    int fieldCount = 0;
};

enum class PdfFormKind
{
    None,
    AcroForm,
    Xfa
};

/// XFA wins over AcroForm: a hybrid file may carry both, but the XFA layer is
/// the one Averunie cannot handle.
[[nodiscard]] PdfFormKind classifyForm(const PdfFormStructure &structure);
[[nodiscard]] QString pdfFormKindDescription(PdfFormKind kind);

/// One form field as discovered in a PDF.
///
/// Values are effective values: /FT, /Ff, /V, /DV, /TU and /MaxLen are
/// inherited from ancestors in the field tree, as ISO 32000 requires.
struct PdfFormField
{
    QString fullyQualifiedName;
    FormFieldType type = FormFieldType::Unknown;
    QString value;
    /// Effective /DV default value, if any.
    QString defaultValue;
    /// Effective /TU user-facing alternative name, if any.
    QString alternativeName;
    /// Effective /MaxLen for text fields, or -1 when unset.
    int maxLength = -1;
    /// /Opt display strings for choice fields.
    QStringList options;
    /// /I selected option indexes for choice fields.
    QVector<int> selectedIndexes;
    /// For checkboxes and radio buttons: whether the value is an on state.
    bool checked = false;
    bool readOnly = false;
    bool required = false;
    int pageIndex = -1;

    /// Only simple text and checkbox fields are ever writable. Choice fields
    /// are inspection-only until writing them is implemented safely.
    [[nodiscard]] bool isWritable() const;
    /// Convert to the format-independent document model.
    [[nodiscard]] FormField toDocumentField(ObjectId id = 0) const;
};

/// The result of inspecting a PDF's forms.
///
/// The `checked` flags distinguish "checked and absent" from "the backend
/// could not tell". Without qpdf nothing is inspected.
struct PdfFormInspection
{
    QString path;
    bool opened = false;
    bool inspectedWithQpdf = false;
    bool acroFormChecked = false;
    bool acroFormPresent = false;
    bool xfaPresent = false;
    QVector<PdfFormField> fields;
    QStringList notes;

    [[nodiscard]] PdfFormKind kind() const;
    [[nodiscard]] bool hasFields() const { return !fields.isEmpty(); }
    [[nodiscard]] int writableFieldCount() const;
    [[nodiscard]] QString summary() const;
};

struct PdfFormInspectionRequest
{
    QString path;
    /// Password for an encrypted document. It is never logged or stored.
    QString password;

    [[nodiscard]] Status validate() const;
};

struct PdfFormValueRequest
{
    QString inputPath;
    QString outputPath;
    /// Fully qualified field name, for example "person.address.city".
    QString fieldName;
    /// New text for a text field.
    QString value;
    /// New state for a checkbox.
    bool checked = false;
    QString password;

    [[nodiscard]] Status validate() const;
};

/// Inspects AcroForms through qpdf and can write simple field values.
///
/// Inspection lists fields and identifies XFA forms as unsupported. Writing is
/// limited to simple text and checkbox fields; every other type is refused.
/// Without qpdf all operations fail with ExternalToolUnavailable.
class PdfFormInspector
{
public:
    PdfFormInspector() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();
    /// True only when this build can write simple text and checkbox values.
    [[nodiscard]] static bool canWriteFieldValues();

    [[nodiscard]] static Result<PdfFormInspection> inspect(const PdfFormInspectionRequest &request);

    /// Write one field value to a new file. The input is never modified.
    [[nodiscard]] static Status setFieldValue(const PdfFormValueRequest &request);
};

} // namespace averunie
