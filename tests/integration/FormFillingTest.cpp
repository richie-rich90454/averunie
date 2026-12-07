#include <gtest/gtest.h>

#include <QByteArray>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include "pdf/forms/PdfFormInspector.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QPDFWriter.hh>

#include <string>
#include <vector>
#endif

namespace {

using namespace averunie;

#ifdef AVERUNIE_HAVE_QPDF

/// SHA-256 of a whole file, used to prove that writes never touch the input.
QByteArray fileHash(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
}

QPDFObjectHandle rect(int x, int y, int width, int height)
{
    return QPDFObjectHandle::newArray(
        std::vector<QPDFObjectHandle>{QPDFObjectHandle::newInteger(x), QPDFObjectHandle::newInteger(y),
                                      QPDFObjectHandle::newInteger(x + width),
                                      QPDFObjectHandle::newInteger(y + height)});
}

QPDFObjectHandle widgetBase(QPDFObjectHandle page, const QString &name)
{
    QPDFObjectHandle field = QPDFObjectHandle::newDictionary();
    field.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
    field.replaceKey("/Subtype", QPDFObjectHandle::newName("/Widget"));
    field.replaceKey("/T", QPDFObjectHandle::newUnicodeString(name.toStdString()));
    field.replaceKey("/Rect", rect(72, 700, 200, 20));
    field.replaceKey("/P", page);
    field.replaceKey("/DA", QPDFObjectHandle::newString("/Helv 12 Tf 0 g"));
    return field;
}

QPDFObjectHandle makeTextField(QPDF *pdf, QPDFObjectHandle page, const QString &name,
                               const QString &value, int flags)
{
    QPDFObjectHandle field = widgetBase(page, name);
    field.replaceKey("/FT", QPDFObjectHandle::newName("/Tx"));
    field.replaceKey("/V", QPDFObjectHandle::newUnicodeString(value.toStdString()));
    field.replaceKey("/Ff", QPDFObjectHandle::newInteger(flags));
    return pdf->makeIndirectObject(field);
}

QPDFObjectHandle appearanceStream(QPDF *pdf, const std::string &drawing)
{
    QPDFObjectHandle stream = pdf->newStream(drawing);
    // A stream's entries live in its dictionary; replaceKey on the stream
    // itself is ignored with a warning.
    QPDFObjectHandle dictionary = stream.getDict();
    dictionary.replaceKey("/Type", QPDFObjectHandle::newName("/XObject"));
    dictionary.replaceKey("/Subtype", QPDFObjectHandle::newName("/Form"));
    dictionary.replaceKey("/BBox", rect(0, 0, 10, 10));
    return stream;
}

QPDFObjectHandle makeCheckBox(QPDF *pdf, QPDFObjectHandle page, const QString &name)
{
    QPDFObjectHandle field = widgetBase(page, name);
    field.replaceKey("/FT", QPDFObjectHandle::newName("/Btn"));
    field.replaceKey("/V", QPDFObjectHandle::newName("/Off"));
    field.replaceKey("/AS", QPDFObjectHandle::newName("/Off"));

    QPDFObjectHandle normal = QPDFObjectHandle::newDictionary();
    normal.replaceKey("/Yes", appearanceStream(pdf, "q 10 0 0 10 0 0 cm 1 0 0 rg f Q\n"));
    normal.replaceKey("/Off", appearanceStream(pdf, "q\n"));
    QPDFObjectHandle appearance = QPDFObjectHandle::newDictionary();
    appearance.replaceKey("/N", normal);
    field.replaceKey("/AP", appearance);
    return pdf->makeIndirectObject(field);
}

/// Build a one-page PDF with an AcroForm by hand.
///
/// QPdfWriter cannot create form fields, so the dictionaries are constructed
/// directly with qpdf: a page with three widget annotations (a text field, a
/// checkbox and a read-only text field), an /AcroForm whose /Fields array
/// points at the same objects, and optionally an /XFA entry to model an XFA
/// form. The field objects are made indirect so the /Fields and /Annots
/// references share one object instead of being written twice.
QString writeFormPdf(const QTemporaryDir &directory, const QString &name, bool withXfa)
{
    const QString path = directory.filePath(name);

    auto pdf = QPDF::create();
    pdf->emptyPDF();

    QPDFObjectHandle page = QPDFObjectHandle::newDictionary();
    page.replaceKey("/Type", QPDFObjectHandle::newName("/Page"));
    page.replaceKey("/MediaBox", rect(0, 0, 612, 792));
    page.replaceKey("/Resources", QPDFObjectHandle::newDictionary());

    QPDFPageDocumentHelper pages(*pdf);
    pages.addPage(QPDFPageObjectHelper(page), false);
    page = pages.getAllPages().front().getObjectHandle();

    QPDFObjectHandle text = makeTextField(pdf.get(), page, QStringLiteral("full_name"),
                                         QStringLiteral("Ada Lovelace"), 0);
    QPDFObjectHandle check = makeCheckBox(pdf.get(), page, QStringLiteral("agree"));
    QPDFObjectHandle locked = makeTextField(pdf.get(), page, QStringLiteral("locked_note"),
                                           QStringLiteral("cannot change"), kFieldFlagReadOnly);
    page.replaceKey("/Annots",
                    QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{text, check, locked}));

    QPDFObjectHandle font = QPDFObjectHandle::newDictionary();
    font.replaceKey("/Type", QPDFObjectHandle::newName("/Font"));
    font.replaceKey("/Subtype", QPDFObjectHandle::newName("/Type1"));
    font.replaceKey("/BaseFont", QPDFObjectHandle::newName("/Helvetica"));
    QPDFObjectHandle resources = QPDFObjectHandle::newDictionary();
    resources.replaceKey("/Helv", font);

    QPDFObjectHandle acroForm = QPDFObjectHandle::newDictionary();
    acroForm.replaceKey("/Fields",
                        QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{text, check, locked}));
    acroForm.replaceKey("/DA", QPDFObjectHandle::newString("/Helv 12 Tf 0 g"));
    acroForm.replaceKey("/DR", resources);
    if (withXfa) {
        acroForm.replaceKey("/XFA", QPDFObjectHandle::newArray(
                                       std::vector<QPDFObjectHandle>{
                                           QPDFObjectHandle::newString("template"),
                                           QPDFObjectHandle::newString("<xdp:xdp/>")}));
    }
    pdf->getRoot().replaceKey("/AcroForm", acroForm);

    QPDFWriter writer(*pdf, path.toStdString().c_str());
    writer.write();
    return path;
}

const PdfFormField *findField(const PdfFormInspection &inspection, const QString &name)
{
    for (const PdfFormField &field : inspection.fields) {
        if (field.fullyQualifiedName == name) {
            return &field;
        }
    }
    return nullptr;
}

class FormFillingTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_directory.isValid());
        m_form = writeFormPdf(m_directory, QStringLiteral("form.pdf"), false);
        ASSERT_TRUE(QFileInfo::exists(m_form));
        m_hash = fileHash(m_form);
        ASSERT_FALSE(m_hash.isEmpty());
    }

    QString output(const QString &name) const { return m_directory.filePath(name); }

    QTemporaryDir m_directory;
    QString m_form;
    QByteArray m_hash;
};

TEST_F(FormFillingTest, InspectsTheGeneratedAcroForm)
{
    const auto inspection = PdfFormInspector::inspect({m_form, {}});
    ASSERT_TRUE(inspection) << inspection.error().toString().toStdString();
    EXPECT_TRUE(inspection->opened);
    EXPECT_TRUE(inspection->inspectedWithQpdf);
    EXPECT_TRUE(inspection->acroFormChecked);
    EXPECT_TRUE(inspection->acroFormPresent);
    EXPECT_FALSE(inspection->xfaPresent);
    EXPECT_EQ(inspection->kind(), PdfFormKind::AcroForm);
    ASSERT_EQ(inspection->fields.size(), 3);
    // The read-only field is listed but not writable.
    EXPECT_EQ(inspection->writableFieldCount(), 2);

    const PdfFormField *text = findField(*inspection, QStringLiteral("full_name"));
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->type, FormFieldType::Text);
    EXPECT_EQ(text->value, QStringLiteral("Ada Lovelace"));
    EXPECT_EQ(text->pageIndex, 0);
    EXPECT_TRUE(text->isWritable());

    const PdfFormField *check = findField(*inspection, QStringLiteral("agree"));
    ASSERT_NE(check, nullptr);
    EXPECT_EQ(check->type, FormFieldType::CheckBox);
    EXPECT_FALSE(check->checked);

    const PdfFormField *locked = findField(*inspection, QStringLiteral("locked_note"));
    ASSERT_NE(locked, nullptr);
    EXPECT_TRUE(locked->readOnly);
    EXPECT_FALSE(locked->isWritable());
}

TEST_F(FormFillingTest, WritesTextAndTogglesCheckboxIntoNewFiles)
{
    PdfFormValueRequest textRequest;
    textRequest.inputPath = m_form;
    textRequest.outputPath = output(QStringLiteral("text.pdf"));
    textRequest.fieldName = QStringLiteral("full_name");
    textRequest.value = QStringLiteral("Grace Hopper");

    Status status = PdfFormInspector::setFieldValue(textRequest);
    ASSERT_TRUE(status) << status.error().toString().toStdString();

    PdfFormValueRequest checkRequest;
    checkRequest.inputPath = textRequest.outputPath;
    checkRequest.outputPath = output(QStringLiteral("checked.pdf"));
    checkRequest.fieldName = QStringLiteral("agree");
    checkRequest.checked = true;

    status = PdfFormInspector::setFieldValue(checkRequest);
    ASSERT_TRUE(status) << status.error().toString().toStdString();

    const auto inspection = PdfFormInspector::inspect({checkRequest.outputPath, {}});
    ASSERT_TRUE(inspection) << inspection.error().toString().toStdString();

    const PdfFormField *text = findField(*inspection, QStringLiteral("full_name"));
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->value, QStringLiteral("Grace Hopper"));

    const PdfFormField *check = findField(*inspection, QStringLiteral("agree"));
    ASSERT_NE(check, nullptr);
    EXPECT_TRUE(check->checked);

    // The original stays byte-for-byte unchanged; the copy is a new file.
    EXPECT_EQ(fileHash(m_form), m_hash);
    EXPECT_NE(fileHash(textRequest.outputPath), m_hash);

    // Toggling back off must also round-trip.
    PdfFormValueRequest uncheckRequest;
    uncheckRequest.inputPath = checkRequest.outputPath;
    uncheckRequest.outputPath = output(QStringLiteral("unchecked.pdf"));
    uncheckRequest.fieldName = QStringLiteral("agree");
    uncheckRequest.checked = false;

    status = PdfFormInspector::setFieldValue(uncheckRequest);
    ASSERT_TRUE(status) << status.error().toString().toStdString();

    const auto unchecked = PdfFormInspector::inspect({uncheckRequest.outputPath, {}});
    ASSERT_TRUE(unchecked) << unchecked.error().toString().toStdString();
    const PdfFormField *uncheckedField = findField(*unchecked, QStringLiteral("agree"));
    ASSERT_NE(uncheckedField, nullptr);
    EXPECT_FALSE(uncheckedField->checked);
    EXPECT_EQ(fileHash(m_form), m_hash);
}

TEST_F(FormFillingTest, RejectsUnknownFieldName)
{
    PdfFormValueRequest request;
    request.inputPath = m_form;
    request.outputPath = output(QStringLiteral("unknown.pdf"));
    request.fieldName = QStringLiteral("no.such.field");
    request.value = QStringLiteral("value");

    const Status status = PdfFormInspector::setFieldValue(request);
    ASSERT_FALSE(status);
    EXPECT_TRUE(status.error().message.contains(QStringLiteral("Field not found")))
        << status.error().toString().toStdString();
    EXPECT_FALSE(QFileInfo::exists(request.outputPath));
    EXPECT_EQ(fileHash(m_form), m_hash);
}

TEST_F(FormFillingTest, RejectsReadOnlyField)
{
    PdfFormValueRequest request;
    request.inputPath = m_form;
    request.outputPath = output(QStringLiteral("locked.pdf"));
    request.fieldName = QStringLiteral("locked_note");
    request.value = QStringLiteral("changed");

    const Status status = PdfFormInspector::setFieldValue(request);
    ASSERT_FALSE(status);
    EXPECT_TRUE(status.error().message.contains(QStringLiteral("read-only"), Qt::CaseInsensitive))
        << status.error().toString().toStdString();
    EXPECT_FALSE(QFileInfo::exists(request.outputPath));
    EXPECT_EQ(fileHash(m_form), m_hash);
}

TEST_F(FormFillingTest, RejectsOutputThatWouldOverwriteTheInput)
{
    PdfFormValueRequest request;
    request.inputPath = m_form;
    request.outputPath = m_form;
    request.fieldName = QStringLiteral("full_name");
    request.value = QStringLiteral("changed");

    const Status status = PdfFormInspector::setFieldValue(request);
    ASSERT_FALSE(status);
    EXPECT_EQ(fileHash(m_form), m_hash);
}

TEST(FormFillingXfa, ReportsXfaAsUnsupported)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writeFormPdf(directory, QStringLiteral("xfa.pdf"), true);

    const auto inspection = PdfFormInspector::inspect({path, {}});
    ASSERT_TRUE(inspection) << inspection.error().toString().toStdString();
    EXPECT_TRUE(inspection->xfaPresent);
    EXPECT_EQ(inspection->kind(), PdfFormKind::Xfa);
    EXPECT_TRUE(inspection->summary().contains(QStringLiteral("not supported")));
    EXPECT_TRUE(inspection->notes.join(QLatin1Char('\n')).contains(QStringLiteral("not supported")));

    PdfFormValueRequest request;
    request.inputPath = path;
    request.outputPath = directory.filePath(QStringLiteral("xfa-out.pdf"));
    request.fieldName = QStringLiteral("full_name");
    request.value = QStringLiteral("changed");

    const Status status = PdfFormInspector::setFieldValue(request);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code, ErrorCode::UnsupportedFormat);
    EXPECT_TRUE(status.error().message.contains(QStringLiteral("XFA")))
        << status.error().toString().toStdString();
    EXPECT_FALSE(QFileInfo::exists(request.outputPath));
}

#else // AVERUNIE_HAVE_QPDF

/// Without qpdf the form engine is unavailable, and every operation must say
/// so explicitly instead of silently doing nothing.
TEST(FormFillingUnavailable, ReportsExternalToolUnavailable)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("document.pdf"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("%PDF-1.4\n");
    file.close();

    EXPECT_FALSE(PdfFormInspector::isAvailable());
    EXPECT_FALSE(PdfFormInspector::canWriteFieldValues());
    EXPECT_FALSE(PdfFormInspector::unavailableReason().isEmpty());

    const auto inspection = PdfFormInspector::inspect({path, {}});
    ASSERT_FALSE(inspection);
    EXPECT_EQ(inspection.error().code, ErrorCode::ExternalToolUnavailable);

    PdfFormValueRequest request;
    request.inputPath = path;
    request.outputPath = directory.filePath(QStringLiteral("out.pdf"));
    request.fieldName = QStringLiteral("name");
    request.value = QStringLiteral("value");

    const Status status = PdfFormInspector::setFieldValue(request);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code, ErrorCode::ExternalToolUnavailable);
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace
