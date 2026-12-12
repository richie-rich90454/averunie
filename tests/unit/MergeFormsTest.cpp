#include <gtest/gtest.h>

#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QMarginsF>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPointF>
#include <QTemporaryDir>

#include <string>
#include <vector>

#include "pdf/forms/PdfFormInspector.h"
#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/operations/PdfOperations.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace {

using averunie::MergeRequest;
using averunie::PdfFormInspection;
using averunie::PdfFormInspectionRequest;
using averunie::PdfFormInspector;
using averunie::PdfOperations;

QString writePlainPdf(const QTemporaryDir &directory, const QString &name, int pageCount)
{
    const QString path = directory.filePath(name);
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));

    QPainter painter(&writer);
    if (!painter.isActive()) {
        return {};
    }
    painter.setFont(QFont(QStringLiteral("Arial"), 12));
    for (int page = 0; page < pageCount; ++page) {
        if (page > 0) {
            writer.newPage();
        }
        painter.drawText(QPointF(72, 100),
                         QStringLiteral("Averunie merge forms fixture page %1").arg(page + 1));
    }
    painter.end();
    return path;
}

QByteArray fileBytes(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

#ifdef AVERUNIE_HAVE_QPDF

struct FieldSpec
{
    enum class Kind
    {
        Text,
        CheckBox
    };
    Kind kind = Kind::Text;
    QString name;
    QString value;
    bool checked = false;
    int pageIndex = 0;
};

struct FormSpec
{
    std::vector<FieldSpec> fields;
    QString fontKey = QStringLiteral("/Helv");
    QString xobjectKey = QStringLiteral("/MyX");
    QString defaultAppearance = QStringLiteral("/Helv 12 Tf 0 g");
    bool needAppearances = false;
    bool xfa = false;
};

QPDFObjectHandle makeAppearance(QPDF &pdf, const QString &fontKey, const QString &text)
{
    QPDFObjectHandle stream = pdf.newStream(
        "BT " + fontKey.toStdString() + " 12 Tf 2 5 Td (" + text.toStdString() + ") Tj ET");
    QPDFObjectHandle dictionary = stream.getDict();
    dictionary.replaceKey("/Type", QPDFObjectHandle::newName("/XObject"));
    dictionary.replaceKey("/Subtype", QPDFObjectHandle::newName("/Form"));
    QPDFObjectHandle box = QPDFObjectHandle::newArray();
    box.appendItem(QPDFObjectHandle::newInteger(0));
    box.appendItem(QPDFObjectHandle::newInteger(0));
    box.appendItem(QPDFObjectHandle::newInteger(128));
    box.appendItem(QPDFObjectHandle::newInteger(20));
    dictionary.replaceKey("/BBox", box);
    return stream;
}

bool injectForm(const QString &path, const FormSpec &spec)
{
    const QString temporary = path + QStringLiteral(".form");
    try {
        QPDF pdf;
        pdf.processFile(path.toStdString().c_str());

        QPDFPageDocumentHelper pageHelper(pdf);
        auto pages = pageHelper.getAllPages();

        QPDFObjectHandle acroForm = QPDFObjectHandle::newDictionary();
        QPDFObjectHandle fields = QPDFObjectHandle::newArray();
        QPDFObjectHandle resources = QPDFObjectHandle::newDictionary();

        QPDFObjectHandle font = pdf.makeIndirectObject(QPDFObjectHandle::newDictionary());
        font.replaceKey("/Type", QPDFObjectHandle::newName("/Font"));
        font.replaceKey("/Subtype", QPDFObjectHandle::newName("/Type1"));
        font.replaceKey("/BaseFont", QPDFObjectHandle::newName("/Helvetica"));
        QPDFObjectHandle fonts = QPDFObjectHandle::newDictionary();
        fonts.replaceKey(spec.fontKey.toStdString(), font);
        resources.replaceKey("/Font", pdf.makeIndirectObject(fonts));

        QPDFObjectHandle xobject = makeAppearance(pdf, spec.fontKey, QStringLiteral("X"));
        QPDFObjectHandle xobjects = QPDFObjectHandle::newDictionary();
        xobjects.replaceKey(spec.xobjectKey.toStdString(), xobject);
        resources.replaceKey("/XObject", pdf.makeIndirectObject(xobjects));

        acroForm.replaceKey("/DR", pdf.makeIndirectObject(resources));
        acroForm.replaceKey("/DA", QPDFObjectHandle::newString(spec.defaultAppearance.toStdString()));
        if (spec.needAppearances) {
            acroForm.replaceKey("/NeedAppearances", QPDFObjectHandle::newBool(true));
        }
        if (spec.xfa) {
            QPDFObjectHandle xfa = QPDFObjectHandle::newArray();
            xfa.appendItem(QPDFObjectHandle::newUnicodeString("<xfa:data/>"));
            acroForm.replaceKey("/XFA", xfa);
        }

        for (const FieldSpec &field : spec.fields) {
            const int pageIndex = std::min(std::max(field.pageIndex, 0),
                                           static_cast<int>(pages.size()) - 1);
            QPDFObjectHandle page = pages.at(static_cast<std::size_t>(pageIndex)).getObjectHandle();

            QPDFObjectHandle widget = QPDFObjectHandle::newDictionary();
            widget.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
            widget.replaceKey("/Subtype", QPDFObjectHandle::newName("/Widget"));
            widget.replaceKey("/P", page);
            widget.replaceKey("/F", QPDFObjectHandle::newInteger(4));
            QPDFObjectHandle rectangle = QPDFObjectHandle::newArray();
            rectangle.appendItem(QPDFObjectHandle::newInteger(72));
            rectangle.appendItem(QPDFObjectHandle::newInteger(700));
            rectangle.appendItem(QPDFObjectHandle::newInteger(200));
            rectangle.appendItem(QPDFObjectHandle::newInteger(720));
            widget.replaceKey("/Rect", rectangle);
            widget.replaceKey("/T", QPDFObjectHandle::newUnicodeString(field.name.toStdString()));

            if (field.kind == FieldSpec::Kind::Text) {
                widget.replaceKey("/FT", QPDFObjectHandle::newName("/Tx"));
                widget.replaceKey("/V", QPDFObjectHandle::newUnicodeString(field.value.toStdString()));
                widget.replaceKey("/DA",
                                  QPDFObjectHandle::newString("/Helv 12 Tf 0 g"));
                QPDFObjectHandle appearance = QPDFObjectHandle::newDictionary();
                appearance.replaceKey("/N", makeAppearance(pdf, spec.fontKey, field.value));
                widget.replaceKey("/AP", appearance);
            } else {
                widget.replaceKey("/FT", QPDFObjectHandle::newName("/Btn"));
                const QString state = field.checked ? QStringLiteral("/Yes") : QStringLiteral("/Off");
                widget.replaceKey("/V", QPDFObjectHandle::newName(state.toStdString()));
                widget.replaceKey("/AS", QPDFObjectHandle::newName(state.toStdString()));
                QPDFObjectHandle normal = QPDFObjectHandle::newDictionary();
                normal.replaceKey("/Yes", makeAppearance(pdf, spec.fontKey, QStringLiteral("Yes")));
                normal.replaceKey("/Off", makeAppearance(pdf, spec.fontKey, QStringLiteral("Off")));
                QPDFObjectHandle appearance = QPDFObjectHandle::newDictionary();
                appearance.replaceKey("/N", normal);
                widget.replaceKey("/AP", appearance);
            }

            widget = pdf.makeIndirectObject(widget);
            fields.appendItem(widget);

            QPDFObjectHandle annotations = page.getKey("/Annots");
            if (!annotations.isArray()) {
                annotations = pdf.makeIndirectObject(QPDFObjectHandle::newArray());
                page.replaceKey("/Annots", annotations);
            }
            annotations.appendItem(widget);
        }

        acroForm.replaceKey("/Fields", fields);
        pdf.getRoot().replaceKey("/AcroForm", pdf.makeIndirectObject(acroForm));

        QPDFWriter writer(pdf, temporary.toStdString().c_str());
        writer.write();
    } catch (...) {
        QFile::remove(temporary);
        return false;
    }
    QFile::remove(path);
    return QFile::rename(temporary, path);
}

PdfFormInspection inspect(const QString &path)
{
    const PdfFormInspectionRequest request{path, QString()};
    const auto result = PdfFormInspector::inspect(request);
    if (!result) {
        ADD_FAILURE() << result.error().toString().toStdString();
        return PdfFormInspection{};
    }
    return *result;
}

struct ReadForm
{
    bool present = false;
    bool hasXfa = false;
    QString defaultAppearance;
    bool needAppearances = false;
    QStringList fontKeys;
    QStringList xobjectKeys;
    int widgetsWithAppearance = 0;
};

ReadForm readForm(const QString &path)
{
    ReadForm form;
    QPDF pdf;
    pdf.processFile(path.toStdString().c_str());
    QPDFObjectHandle acroForm = pdf.getRoot().getKey("/AcroForm");
    form.present = acroForm.isDictionary();
    if (!form.present) {
        return form;
    }
    form.hasXfa = acroForm.hasKey("/XFA");
    QPDFObjectHandle appearance = acroForm.getKey("/DA");
    if (appearance.isString()) {
        form.defaultAppearance = QString::fromStdString(appearance.getStringValue());
    }
    QPDFObjectHandle needs = acroForm.getKey("/NeedAppearances");
    form.needAppearances = needs.isBool() && needs.getBoolValue();
    QPDFObjectHandle resources = acroForm.getKey("/DR");
    if (resources.isDictionary()) {
        const QPDFObjectHandle font = resources.getKey("/Font");
        if (font.isDictionary()) {
            for (const std::string &key : font.getKeys()) {
                form.fontKeys << QString::fromStdString(key);
            }
        }
        const QPDFObjectHandle xobjects = resources.getKey("/XObject");
        if (xobjects.isDictionary()) {
            for (const std::string &key : xobjects.getKeys()) {
                form.xobjectKeys << QString::fromStdString(key);
            }
        }
    }
    QPDFObjectHandle fields = acroForm.getKey("/Fields");
    if (fields.isArray()) {
        for (int index = 0; index < fields.getArrayNItems(); ++index) {
            QPDFObjectHandle field = fields.getArrayItem(index);
            if (field.getKey("/AP").getKey("/N").isInitialized()) {
                ++form.widgetsWithAppearance;
            }
        }
    }
    return form;
}

bool hasFinding(const averunie::OperationPreservation &report, const QString &item)
{
    for (const averunie::PreservationFinding &finding : report.diff.findings) {
        if (finding.item == item) {
            return true;
        }
    }
    return false;
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

#ifdef AVERUNIE_HAVE_QPDF

TEST(MergeForms, MergesTextAndCheckboxFields)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString first = writePlainPdf(directory, QStringLiteral("first.pdf"), 1);
    const QString second = writePlainPdf(directory, QStringLiteral("second.pdf"), 2);
    ASSERT_FALSE(first.isEmpty());
    ASSERT_FALSE(second.isEmpty());

    FormSpec firstSpec;
    firstSpec.fontKey = QStringLiteral("/Helv");
    firstSpec.xobjectKey = QStringLiteral("/Logo");
    firstSpec.fields = {{FieldSpec::Kind::Text, QStringLiteral("name"), QStringLiteral("Alice"), false, 0},
                        {FieldSpec::Kind::CheckBox, QStringLiteral("agree"), QString(), true, 0}};
    ASSERT_TRUE(injectForm(first, firstSpec));

    FormSpec secondSpec;
    secondSpec.fontKey = QStringLiteral("/HelvB");
    secondSpec.xobjectKey = QStringLiteral("/Stamp");
    secondSpec.defaultAppearance = QStringLiteral("/HelvB 10 Tf 1 0 0 rg");
    secondSpec.needAppearances = true;
    secondSpec.fields = {{FieldSpec::Kind::Text, QStringLiteral("name"), QStringLiteral("Bob"), false, 1},
                         {FieldSpec::Kind::Text, QStringLiteral("city"), QStringLiteral("Paris"), false, 1}};
    ASSERT_TRUE(injectForm(second, secondSpec));

    const QByteArray firstBytes = fileBytes(first);
    const QByteArray secondBytes = fileBytes(second);

    MergeRequest request;
    request.inputs = {first, second};
    request.outputPath = directory.filePath(QStringLiteral("merged.pdf"));

    PdfOperations operations;
    ASSERT_TRUE(operations.merge(request)) << operations.lastPreservation().summaryText().toStdString();

    const PdfFormInspection merged = inspect(request.outputPath);
    ASSERT_EQ(merged.fields.size(), 4);
    const QStringList names = {merged.fields[0].fullyQualifiedName, merged.fields[1].fullyQualifiedName,
                               merged.fields[2].fullyQualifiedName, merged.fields[3].fullyQualifiedName};
    EXPECT_EQ(names, (QStringList{QStringLiteral("name"), QStringLiteral("agree"),
                                  QStringLiteral("name (2)"), QStringLiteral("city")}));
    EXPECT_EQ(merged.fields[0].value, QStringLiteral("Alice"));
    EXPECT_TRUE(merged.fields[1].checked);
    EXPECT_EQ(merged.fields[2].value, QStringLiteral("Bob"));
    EXPECT_EQ(merged.fields[3].value, QStringLiteral("Paris"));
    EXPECT_EQ(merged.fields[0].pageIndex, 0);
    EXPECT_EQ(merged.fields[1].pageIndex, 0);
    EXPECT_EQ(merged.fields[2].pageIndex, 2);
    EXPECT_EQ(merged.fields[3].pageIndex, 2);

    const ReadForm form = readForm(request.outputPath);
    EXPECT_TRUE(form.present);
    EXPECT_FALSE(form.hasXfa);
    EXPECT_EQ(form.defaultAppearance, firstSpec.defaultAppearance);
    EXPECT_TRUE(form.needAppearances);
    QStringList fonts = form.fontKeys;
    fonts.sort();
    EXPECT_EQ(fonts, (QStringList{QStringLiteral("/Helv"), QStringLiteral("/HelvB")}));
    QStringList xobjects = form.xobjectKeys;
    xobjects.sort();
    EXPECT_EQ(xobjects, (QStringList{QStringLiteral("/Logo"), QStringLiteral("/Stamp")}));
    EXPECT_EQ(form.widgetsWithAppearance, 4);

    const averunie::OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(hasFinding(report, QStringLiteral("AcroForm")))
        << report.summaryText().toStdString();

    EXPECT_EQ(fileBytes(first), firstBytes);
    EXPECT_EQ(fileBytes(second), secondBytes);
}

TEST(MergeForms, SingleInputKeepsItsFields)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString input = writePlainPdf(directory, QStringLiteral("solo.pdf"), 1);
    ASSERT_FALSE(input.isEmpty());

    FormSpec spec;
    spec.fields = {{FieldSpec::Kind::Text, QStringLiteral("email"), QStringLiteral("a@b.c"), false, 0},
                   {FieldSpec::Kind::CheckBox, QStringLiteral("subscribe"), QString(), false, 0}};
    ASSERT_TRUE(injectForm(input, spec));

    const QByteArray inputBytes = fileBytes(input);

    MergeRequest request;
    request.inputs = {input};
    request.outputPath = directory.filePath(QStringLiteral("merged.pdf"));

    PdfOperations operations;
    ASSERT_TRUE(operations.merge(request)) << operations.lastPreservation().summaryText().toStdString();

    const PdfFormInspection merged = inspect(request.outputPath);
    ASSERT_EQ(merged.fields.size(), 2);
    EXPECT_EQ(merged.fields[0].fullyQualifiedName, QStringLiteral("email"));
    EXPECT_EQ(merged.fields[0].value, QStringLiteral("a@b.c"));
    EXPECT_EQ(merged.fields[0].pageIndex, 0);
    EXPECT_EQ(merged.fields[1].fullyQualifiedName, QStringLiteral("subscribe"));
    EXPECT_FALSE(merged.fields[1].checked);
    EXPECT_EQ(merged.fields[1].pageIndex, 0);

    const ReadForm form = readForm(request.outputPath);
    EXPECT_TRUE(form.present);
    EXPECT_EQ(form.widgetsWithAppearance, 2);

    EXPECT_EQ(fileBytes(input), inputBytes);
}

TEST(MergeForms, ReportsXfaAsUnsupported)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString input = writePlainPdf(directory, QStringLiteral("xfa.pdf"), 1);
    ASSERT_FALSE(input.isEmpty());

    FormSpec spec;
    spec.xfa = true;
    spec.fields = {{FieldSpec::Kind::Text, QStringLiteral("legacy"), QStringLiteral("kept"), false, 0}};
    ASSERT_TRUE(injectForm(input, spec));

    MergeRequest request;
    request.inputs = {input};
    request.outputPath = directory.filePath(QStringLiteral("merged.pdf"));

    PdfOperations operations;
    ASSERT_TRUE(operations.merge(request)) << operations.lastPreservation().summaryText().toStdString();

    const ReadForm form = readForm(request.outputPath);
    EXPECT_TRUE(form.present);
    EXPECT_FALSE(form.hasXfa);

    const PdfFormInspection merged = inspect(request.outputPath);
    EXPECT_FALSE(merged.xfaPresent);
    ASSERT_EQ(merged.fields.size(), 1);
    EXPECT_EQ(merged.fields[0].fullyQualifiedName, QStringLiteral("legacy"));
    EXPECT_EQ(merged.fields[0].value, QStringLiteral("kept"));

    const averunie::OperationPreservation &report = operations.lastPreservation();
    ASSERT_TRUE(hasFinding(report, QStringLiteral("XFA forms")))
        << report.summaryText().toStdString();
}

#endif // AVERUNIE_HAVE_QPDF

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
