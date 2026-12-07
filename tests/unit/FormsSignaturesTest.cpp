#include <gtest/gtest.h>

#include <QFile>
#include <QTemporaryDir>

#include "pdf/forms/PdfFormInspector.h"
#include "pdf/security/SignatureInspector.h"

namespace {

using averunie::byteRangeCoversWholeFile;
using averunie::classifyForm;
using averunie::classifyFormFieldType;
using averunie::ErrorCode;
using averunie::FormField;
using averunie::FormFieldType;
using averunie::formFieldTypeName;
using averunie::kFieldFlagPushButton;
using averunie::kFieldFlagRadio;
using averunie::PdfFormField;
using averunie::PdfFormInspection;
using averunie::PdfFormInspectionRequest;
using averunie::PdfFormKind;
using averunie::PdfFormStructure;
using averunie::PdfFormValueRequest;
using averunie::pdfFormKindDescription;
using averunie::PdfFormInspector;
using averunie::PdfSignatureField;
using averunie::PdfSignatureInspection;
using averunie::PdfSignatureInspectionRequest;
using averunie::signedPdfModificationWarning;
using averunie::SignatureInspector;

TEST(FormFieldType, ClassifiesStandardTypes)
{
    EXPECT_EQ(classifyFormFieldType(QStringLiteral("/Tx")), FormFieldType::Text);
    EXPECT_EQ(classifyFormFieldType(QStringLiteral("Tx")), FormFieldType::Text);
    EXPECT_EQ(classifyFormFieldType(QStringLiteral("/Ch")), FormFieldType::Choice);
    EXPECT_EQ(classifyFormFieldType(QStringLiteral("/Sig")), FormFieldType::Signature);
    EXPECT_EQ(classifyFormFieldType(QStringLiteral("/Btn")), FormFieldType::CheckBox);
    EXPECT_EQ(classifyFormFieldType(QStringLiteral("/Btn"), kFieldFlagRadio),
              FormFieldType::RadioButton);
    EXPECT_EQ(classifyFormFieldType(QStringLiteral("/Btn"), kFieldFlagPushButton),
              FormFieldType::PushButton);
    EXPECT_EQ(classifyFormFieldType(QStringLiteral("/Btn"),
                                    kFieldFlagRadio | kFieldFlagPushButton),
              FormFieldType::PushButton);
    EXPECT_EQ(classifyFormFieldType(QStringLiteral("/Nope")), FormFieldType::Unknown);
    EXPECT_EQ(classifyFormFieldType(QString()), FormFieldType::Unknown);
}

TEST(FormFieldType, NamesAreReadable)
{
    EXPECT_EQ(formFieldTypeName(FormFieldType::Text), QStringLiteral("Text"));
    EXPECT_EQ(formFieldTypeName(FormFieldType::CheckBox), QStringLiteral("Checkbox"));
    EXPECT_EQ(formFieldTypeName(FormFieldType::RadioButton), QStringLiteral("Radio button"));
    EXPECT_EQ(formFieldTypeName(FormFieldType::Signature), QStringLiteral("Signature"));
    EXPECT_EQ(formFieldTypeName(FormFieldType::Unknown), QStringLiteral("Unknown"));
}

TEST(PdfFormField, WritableOnlyForSimpleUnlockedFields)
{
    PdfFormField field;
    field.type = FormFieldType::Text;
    EXPECT_TRUE(field.isWritable());

    field.type = FormFieldType::CheckBox;
    EXPECT_TRUE(field.isWritable());

    field.readOnly = true;
    EXPECT_FALSE(field.isWritable());

    field.readOnly = false;
    field.type = FormFieldType::RadioButton;
    EXPECT_FALSE(field.isWritable());
    field.type = FormFieldType::Choice;
    EXPECT_FALSE(field.isWritable());
    field.type = FormFieldType::Signature;
    EXPECT_FALSE(field.isWritable());
}

TEST(PdfFormField, ConvertsToDocumentModel)
{
    PdfFormField field;
    field.fullyQualifiedName = QStringLiteral("person.city");
    field.type = FormFieldType::Text;
    field.value = QStringLiteral("Paris");
    field.required = true;
    field.pageIndex = 2;

    const FormField model = field.toDocumentField(42);
    EXPECT_EQ(model.id, 42u);
    EXPECT_EQ(model.name, QStringLiteral("person.city"));
    EXPECT_EQ(model.fieldType, QStringLiteral("Text"));
    EXPECT_EQ(model.value, QStringLiteral("Paris"));
    EXPECT_FALSE(model.readOnly);
    EXPECT_TRUE(model.required);
    EXPECT_EQ(model.pageIndex, 2);
}

TEST(PdfFormStructure, ClassifiesAcroFormXfaAndNone)
{
    EXPECT_EQ(classifyForm({false, false, 0}), PdfFormKind::None);
    EXPECT_EQ(classifyForm({true, false, 3}), PdfFormKind::AcroForm);
    // A hybrid file with both layers is treated as XFA.
    EXPECT_EQ(classifyForm({true, true, 3}), PdfFormKind::Xfa);
    EXPECT_EQ(classifyForm({false, true, 0}), PdfFormKind::Xfa);
}

TEST(PdfFormStructure, DescribesXfaAsUnsupported)
{
    const QString xfa = pdfFormKindDescription(PdfFormKind::Xfa);
    EXPECT_TRUE(xfa.contains(QStringLiteral("not supported")));
    EXPECT_FALSE(pdfFormKindDescription(PdfFormKind::AcroForm).isEmpty());
    EXPECT_FALSE(pdfFormKindDescription(PdfFormKind::None).isEmpty());
}

TEST(PdfFormInspection, SummaryListsFieldsAndKind)
{
    PdfFormInspection inspection;
    inspection.path = QStringLiteral("document.pdf");
    inspection.opened = true;
    inspection.acroFormChecked = true;
    inspection.acroFormPresent = true;

    PdfFormField text;
    text.fullyQualifiedName = QStringLiteral("name");
    text.type = FormFieldType::Text;
    text.value = QStringLiteral("Ada");
    inspection.fields.append(text);

    EXPECT_EQ(inspection.kind(), PdfFormKind::AcroForm);
    EXPECT_TRUE(inspection.hasFields());
    EXPECT_EQ(inspection.writableFieldCount(), 1);

    const QString summary = inspection.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("AcroForm: present.")));
    EXPECT_TRUE(summary.contains(QStringLiteral("Fields: 1 (1 writable).")));
}

TEST(PdfFormInspection, SummaryWarnsAboutXfa)
{
    PdfFormInspection inspection;
    inspection.path = QStringLiteral("document.pdf");
    inspection.opened = true;
    inspection.acroFormChecked = true;
    inspection.acroFormPresent = true;
    inspection.xfaPresent = true;

    EXPECT_EQ(inspection.kind(), PdfFormKind::Xfa);
    const QString summary = inspection.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("XFA form: present. XFA is not supported.")));
}

TEST(PdfFormInspection, UninspectedSummaryDoesNotClaimAbsence)
{
    PdfFormInspection inspection;
    inspection.path = QStringLiteral("document.pdf");

    const QString summary = inspection.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("Form structure: not inspected.")));
    EXPECT_FALSE(summary.contains(QStringLiteral("AcroForm: absent.")));
    EXPECT_FALSE(summary.contains(QStringLiteral("AcroForm: present.")));
}

TEST(PdfFormInspectionRequest, ValidatesPath)
{
    PdfFormInspectionRequest request;
    EXPECT_FALSE(request.validate());

    request.path = QStringLiteral("   ");
    EXPECT_FALSE(request.validate());

    request.path = QStringLiteral("document.pdf");
    EXPECT_TRUE(request.validate());
}

TEST(PdfFormValueRequest, ValidatesPathsNamesAndOverwrite)
{
    PdfFormValueRequest request;
    EXPECT_FALSE(request.validate());

    request.inputPath = QStringLiteral("in.pdf");
    EXPECT_FALSE(request.validate());

    request.outputPath = QStringLiteral("out.pdf");
    EXPECT_FALSE(request.validate());

    request.fieldName = QStringLiteral("name");
    EXPECT_TRUE(request.validate());

    request.outputPath = QStringLiteral("in.pdf");
    EXPECT_FALSE(request.validate());
}

TEST(SignatureInspection, DetectsSignedDocuments)
{
    PdfSignatureInspection inspection;
    EXPECT_FALSE(inspection.isSigned());
    EXPECT_EQ(inspection.signedFieldCount(), 0);
    EXPECT_TRUE(inspection.modificationWarning().isEmpty());

    PdfSignatureField unsignedField;
    unsignedField.fullyQualifiedName = QStringLiteral("sig1");
    inspection.signatures.append(unsignedField);
    EXPECT_FALSE(inspection.isSigned());

    inspection.signatures.first().signatureDictionaryPresent = true;
    inspection.signatures.first().pageIndex = 0;
    EXPECT_TRUE(inspection.isSigned());
    EXPECT_EQ(inspection.signedFieldCount(), 1);
    EXPECT_EQ(inspection.signatures.first().summaryLine(),
              QStringLiteral("sig1, signed, page 1"));
    EXPECT_TRUE(inspection.modificationWarning().contains(QStringLiteral("invalidate")));
}

TEST(SignatureInspection, ByteRangeCoverage)
{
    EXPECT_TRUE(byteRangeCoversWholeFile({0, 100, 200, 50}, 250));
    EXPECT_FALSE(byteRangeCoversWholeFile({0, 100, 200, 50}, 300));
    EXPECT_FALSE(byteRangeCoversWholeFile({10, 100, 200, 50}, 250));
    EXPECT_FALSE(byteRangeCoversWholeFile({0, 100}, 250));
    EXPECT_FALSE(byteRangeCoversWholeFile({}, 0));
    // The second range starts inside the first one.
    EXPECT_FALSE(byteRangeCoversWholeFile({0, 100, 90, 50}, 200));
}

TEST(SignatureInspection, WarningDoesNotClaimVerification)
{
    const QString one = signedPdfModificationWarning();
    EXPECT_TRUE(one.contains(QStringLiteral("will invalidate")));
    EXPECT_TRUE(one.contains(QStringLiteral("does not verify")));

    const QString two = signedPdfModificationWarning(2);
    EXPECT_TRUE(two.contains(QStringLiteral("2 digital signatures")));
    EXPECT_FALSE(two.contains(QStringLiteral("signature is valid"), Qt::CaseInsensitive));
}

TEST(SignatureInspection, SummaryIncludesTheWarning)
{
    PdfSignatureInspection inspection;
    inspection.path = QStringLiteral("document.pdf");
    inspection.opened = true;
    inspection.checked = true;

    PdfSignatureField field;
    field.fullyQualifiedName = QStringLiteral("approval");
    field.signatureDictionaryPresent = true;
    field.signerName = QStringLiteral("Ada Lovelace");
    inspection.signatures.append(field);

    const QString summary = inspection.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("Signature fields: 1 (1 signed).")));
    EXPECT_TRUE(summary.contains(QStringLiteral("signer: Ada Lovelace")));
    EXPECT_TRUE(summary.contains(QStringLiteral("invalidate")));
}

TEST(SignatureInspectionRequest, ValidatesPath)
{
    PdfSignatureInspectionRequest request;
    EXPECT_FALSE(request.validate());

    request.path = QStringLiteral("document.pdf");
    EXPECT_TRUE(request.validate());
}

TEST(PdfFormInspector, AvailabilityMatchesBuild)
{
#ifdef AVERUNIE_HAVE_QPDF
    EXPECT_TRUE(PdfFormInspector::isAvailable());
    EXPECT_TRUE(PdfFormInspector::canWriteFieldValues());
#else
    EXPECT_FALSE(PdfFormInspector::isAvailable());
    EXPECT_FALSE(PdfFormInspector::canWriteFieldValues());
    EXPECT_FALSE(PdfFormInspector::unavailableReason().isEmpty());
#endif
}

TEST(SignatureInspector, AvailabilityMatchesBuild)
{
#ifdef AVERUNIE_HAVE_QPDF
    EXPECT_TRUE(SignatureInspector::isAvailable());
#else
    EXPECT_FALSE(SignatureInspector::isAvailable());
    EXPECT_FALSE(SignatureInspector::unavailableReason().isEmpty());
#endif
}

#ifdef AVERUNIE_HAVE_QPDF

TEST(QpdfInspection, RejectsFilesThatAreNotPdfs)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("broken.pdf"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("this is not a pdf");
    file.close();

    const auto form = PdfFormInspector::inspect({path, {}});
    ASSERT_FALSE(form);
    // qpdf was actually tried: the failure is about the file, not a missing tool.
    EXPECT_NE(form.error().code, ErrorCode::ExternalToolUnavailable);
    EXPECT_FALSE(form.error().message.isEmpty());

    const auto signature = SignatureInspector::inspect({path, {}});
    ASSERT_FALSE(signature);
    EXPECT_NE(signature.error().code, ErrorCode::ExternalToolUnavailable);
    EXPECT_FALSE(signature.error().message.isEmpty());
}

#else

TEST(QpdfInspection, UnavailableWithoutQpdfIsExplicit)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("document.pdf"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("%PDF-1.4\n");
    file.close();

    const auto form = PdfFormInspector::inspect({path, {}});
    ASSERT_FALSE(form);
    EXPECT_EQ(form.error().code, ErrorCode::ExternalToolUnavailable);

    const auto signature = SignatureInspector::inspect({path, {}});
    ASSERT_FALSE(signature);
    EXPECT_EQ(signature.error().code, ErrorCode::ExternalToolUnavailable);

    PdfFormValueRequest request;
    request.inputPath = path;
    request.outputPath = directory.filePath(QStringLiteral("out.pdf"));
    request.fieldName = QStringLiteral("name");
    const auto status = PdfFormInspector::setFieldValue(request);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code, ErrorCode::ExternalToolUnavailable);
}

#endif

} // namespace
