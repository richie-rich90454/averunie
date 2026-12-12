#include <gtest/gtest.h>

#include <QFile>
#include <QTemporaryDir>

#include "pdf/forms/PdfFormInspector.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFWriter.hh>

#include <memory>
#include <string>
#include <vector>
#endif

namespace {

using namespace averunie;

#ifdef AVERUNIE_HAVE_QPDF

QPDFObjectHandle name(const char *value)
{
    return QPDFObjectHandle::newName(value);
}

QPDFObjectHandle text(const QString &value)
{
    return QPDFObjectHandle::newUnicodeString(value.toStdString());
}

QPDFObjectHandle rect()
{
    return QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{
        QPDFObjectHandle::newInteger(72), QPDFObjectHandle::newInteger(700),
        QPDFObjectHandle::newInteger(272), QPDFObjectHandle::newInteger(720)});
}

QPDFObjectHandle makeWidget(QPDF *pdf)
{
    QPDFObjectHandle annotation = QPDFObjectHandle::newDictionary();
    annotation.replaceKey("/Type", name("/Annot"));
    annotation.replaceKey("/Subtype", name("/Widget"));
    annotation.replaceKey("/Rect", rect());
    return pdf->makeIndirectObject(annotation);
}

/// One synthetic document with every tree shape the inspector must survive:
/// non-widget intermediate nodes, inherited /FT and /Ff, a missing /T segment,
/// a self-referencing cycle and a chain deeper than the inspector's bound.
std::shared_ptr<QPDF> buildFieldTree()
{
    auto pdf = QPDF::create();
    pdf->emptyPDF();

    // form.city: the /T segment lives one node down, below a nameless node.
    QPDFObjectHandle city = QPDFObjectHandle::newDictionary();
    city.replaceKey("/T", text(QStringLiteral("city")));
    city.replaceKey("/V", text(QStringLiteral("Paris")));
    city.replaceKey("/DV", text(QStringLiteral("Rome")));
    city.replaceKey("/TU", text(QStringLiteral("City name")));
    city.replaceKey("/MaxLen", QPDFObjectHandle::newInteger(20));
    city.replaceKey("/Kids",
                    QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{makeWidget(pdf.get())}));
    city = pdf->makeIndirectObject(city);

    QPDFObjectHandle nameless = QPDFObjectHandle::newDictionary();
    nameless.replaceKey("/Kids", QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{city}));
    nameless = pdf->makeIndirectObject(nameless);

    QPDFObjectHandle root = QPDFObjectHandle::newDictionary();
    root.replaceKey("/T", text(QStringLiteral("form")));
    root.replaceKey("/FT", name("/Tx"));
    root.replaceKey("/Ff", QPDFObjectHandle::newInteger(kFieldFlagRequired));
    root.replaceKey("/Kids",
                    QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{nameless}));

    // options.color: /FT and /Ff overridden below the root.
    QPDFObjectHandle color = QPDFObjectHandle::newDictionary();
    color.replaceKey("/T", text(QStringLiteral("color")));
    color = pdf->makeIndirectObject(color);

    QPDFObjectHandle choice = QPDFObjectHandle::newDictionary();
    choice.replaceKey("/T", text(QStringLiteral("options")));
    choice.replaceKey("/FT", name("/Ch"));
    choice.replaceKey("/Ff", QPDFObjectHandle::newInteger(kFieldFlagReadOnly));
    choice.replaceKey("/V", text(QStringLiteral("Green")));
    choice.replaceKey("/Opt",
                      QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{
                          text(QStringLiteral("red")),
                          QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{
                              text(QStringLiteral("g")), text(QStringLiteral("Green"))}),
                          text(QStringLiteral("blue"))}));
    choice.replaceKey("/I", QPDFObjectHandle::newArray(
                                std::vector<QPDFObjectHandle>{QPDFObjectHandle::newInteger(1)}));
    choice.replaceKey("/Kids", QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{color}));
    choice = pdf->makeIndirectObject(choice);

    QPDFObjectHandle fields =
        QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{root, choice});

    // A node that is its own child.
    QPDFObjectHandle loop = QPDFObjectHandle::newDictionary();
    loop.replaceKey("/T", text(QStringLiteral("loop")));
    loop.replaceKey("/FT", name("/Tx"));
    loop = pdf->makeIndirectObject(loop);
    loop.replaceKey("/Kids", QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{loop}));
    fields.appendItem(loop);

    // A chain longer than the depth bound, with a terminal field at the end.
    QPDFObjectHandle deep = QPDFObjectHandle::newDictionary();
    deep.replaceKey("/T", text(QStringLiteral("leaf")));
    deep.replaceKey("/FT", name("/Tx"));
    deep.replaceKey("/V", text(QStringLiteral("too deep")));
    deep = pdf->makeIndirectObject(deep);
    for (int level = 0; level < 70; ++level) {
        QPDFObjectHandle parent = QPDFObjectHandle::newDictionary();
        if (level == 0) {
            parent.replaceKey("/T", text(QStringLiteral("deep")));
        }
        parent.replaceKey("/Kids", QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{deep}));
        deep = pdf->makeIndirectObject(parent);
    }
    fields.appendItem(deep);

    QPDFObjectHandle acroForm = QPDFObjectHandle::newDictionary();
    acroForm.replaceKey("/Fields", fields);
    pdf->getRoot().replaceKey("/AcroForm", acroForm);
    return pdf;
}

QString writePdf(const QTemporaryDir &directory, const QString &fileName, bool encrypted)
{
    const QString path = directory.filePath(fileName);
    std::shared_ptr<QPDF> pdf = buildFieldTree();
    QPDFWriter writer(*pdf, path.toStdString().c_str());
    if (encrypted) {
        writer.setR6EncryptionParameters("secret-password", "owner-password", true, true, true,
                                         true, true, true, qpdf_r3p_full, true);
    }
    writer.write();
    return path;
}

const PdfFormField *findField(const PdfFormInspection &inspection, const QString &fieldName)
{
    for (const PdfFormField &field : inspection.fields) {
        if (field.fullyQualifiedName == fieldName) {
            return &field;
        }
    }
    return nullptr;
}

TEST(FormInheritance, ResolvesEffectiveValuesThroughTheTree)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePdf(directory, QStringLiteral("tree.pdf"), false);

    const auto inspection = PdfFormInspector::inspect({path, {}});
    ASSERT_TRUE(inspection) << inspection.error().toString().toStdString();

    const PdfFormField *city = findField(*inspection, QStringLiteral("form.city"));
    ASSERT_NE(city, nullptr);
    EXPECT_EQ(city->type, FormFieldType::Text);
    EXPECT_EQ(city->value, QStringLiteral("Paris"));
    EXPECT_EQ(city->defaultValue, QStringLiteral("Rome"));
    EXPECT_EQ(city->alternativeName, QStringLiteral("City name"));
    EXPECT_EQ(city->maxLength, 20);
    EXPECT_TRUE(city->required);
    EXPECT_FALSE(city->readOnly);
    EXPECT_EQ(city->pageIndex, -1);
    EXPECT_TRUE(city->isWritable());

    const PdfFormField *color = findField(*inspection, QStringLiteral("options.color"));
    ASSERT_NE(color, nullptr);
    EXPECT_EQ(color->type, FormFieldType::Choice);
    EXPECT_EQ(color->value, QStringLiteral("Green"));
    ASSERT_EQ(color->options.size(), 3);
    EXPECT_EQ(color->options.at(0), QStringLiteral("red"));
    EXPECT_EQ(color->options.at(1), QStringLiteral("Green"));
    EXPECT_EQ(color->options.at(2), QStringLiteral("blue"));
    ASSERT_EQ(color->selectedIndexes.size(), 1);
    EXPECT_EQ(color->selectedIndexes.first(), 1);
    EXPECT_TRUE(color->readOnly);
    EXPECT_FALSE(color->isWritable());
}

TEST(FormInheritance, SurvivesCyclesAndStopsAtTheDepthBound)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePdf(directory, QStringLiteral("limits.pdf"), false);

    const auto inspection = PdfFormInspector::inspect({path, {}});
    ASSERT_TRUE(inspection) << inspection.error().toString().toStdString();

    // The cycle is not followed forever and produces no bogus field.
    EXPECT_EQ(findField(*inspection, QStringLiteral("loop")), nullptr);
    // The field beyond the bound is dropped instead of overflowing the stack.
    EXPECT_EQ(findField(*inspection, QStringLiteral("deep.leaf")), nullptr);
}

TEST(FormInheritance, EncryptedFormsNeedThePassword)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePdf(directory, QStringLiteral("encrypted.pdf"), true);
    const QString password = QStringLiteral("secret-password");

    const auto missing = PdfFormInspector::inspect({path, {}});
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, ErrorCode::PasswordRequired);
    EXPECT_FALSE(missing.error().message.isEmpty());

    const QString wrongPassword = QStringLiteral("not-the-password");
    const auto wrong = PdfFormInspector::inspect({path, wrongPassword});
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code, ErrorCode::InvalidDocument);
    EXPECT_FALSE(wrong.error().message.isEmpty());
    // The password never leaks into the reported error.
    EXPECT_FALSE(wrong.error().toString().contains(wrongPassword));

    const auto opened = PdfFormInspector::inspect({path, password});
    ASSERT_TRUE(opened) << opened.error().toString().toStdString();
    EXPECT_TRUE(opened->opened);
    EXPECT_NE(findField(*opened, QStringLiteral("form.city")), nullptr);

    PdfFormValueRequest request;
    request.inputPath = path;
    request.outputPath = directory.filePath(QStringLiteral("updated.pdf"));
    request.fieldName = QStringLiteral("form.city");
    request.value = QStringLiteral("Lyon");
    request.password = password;

    const Status status = PdfFormInspector::setFieldValue(request);
    ASSERT_TRUE(status) << status.error().toString().toStdString();

    const auto reopened = PdfFormInspector::inspect({request.outputPath, password});
    ASSERT_TRUE(reopened) << reopened.error().toString().toStdString();
    const PdfFormField *city = findField(*reopened, QStringLiteral("form.city"));
    ASSERT_NE(city, nullptr);
    EXPECT_EQ(city->value, QStringLiteral("Lyon"));

    // The copy stays protected: the password is still needed to open it.
    const auto locked = PdfFormInspector::inspect({request.outputPath, {}});
    ASSERT_FALSE(locked);
    EXPECT_EQ(locked.error().code, ErrorCode::PasswordRequired);
}

#else // AVERUNIE_HAVE_QPDF

TEST(FormInheritanceUnavailable, ReportsExternalToolUnavailable)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("document.pdf"));
    // The file must exist, otherwise FileNotFound is reported before the
    // missing qpdf engine.
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("%PDF-1.4\n");
    file.close();
    const auto inspection = PdfFormInspector::inspect({path, {}});
    ASSERT_FALSE(inspection);
    EXPECT_EQ(inspection.error().code, ErrorCode::ExternalToolUnavailable);
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace
