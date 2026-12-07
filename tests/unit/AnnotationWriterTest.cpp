#include <gtest/gtest.h>

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QMarginsF>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPointF>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QVector>

#include <cmath>
#include <limits>
#include <string>

#include "pdf/annotations/PdfAnnotationInspector.h"
#include "pdf/annotations/PdfAnnotationWriter.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace {

using averunie::AnnotationSpec;
using averunie::AnnotationType;
using averunie::AnnotationWriteRequest;
using averunie::annotationTypeName;
using averunie::annotationTypeSubtype;
using averunie::ErrorCode;
using averunie::isValidNormalizedRectangle;
using averunie::PdfAnnotationInspector;
using averunie::PdfAnnotationWriter;

[[maybe_unused]] QByteArray fileHash(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
}

[[maybe_unused]] bool writeTestPdf(const QString &path)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));

    QPainter painter(&writer);
    if (!painter.isActive()) {
        return false;
    }
    painter.setFont(QFont(QStringLiteral("Arial"), 12));
    painter.drawText(QPointF(72, 100), QStringLiteral("Averunie annotation writer fixture"));
    painter.end();
    return true;
}

AnnotationSpec makeSpec(AnnotationType type, const QRectF &rectangle, const QString &contents)
{
    AnnotationSpec spec;
    spec.type = type;
    spec.pageIndex = 0;
    spec.rectangle = rectangle;
    spec.contents = contents;
    spec.author = QStringLiteral("Averunie test");
    spec.creationDate = QDateTime(QDate(2024, 1, 31), QTime(12, 0), QTimeZone::UTC);
    return spec;
}

TEST(AnnotationWriterRectangles, AcceptsOnlyNormalizedRectangles)
{
    EXPECT_TRUE(isValidNormalizedRectangle(QRectF(0.1, 0.2, 0.3, 0.4)));
    EXPECT_TRUE(isValidNormalizedRectangle(QRectF(0.0, 0.0, 1.0, 1.0)));

    EXPECT_FALSE(isValidNormalizedRectangle(QRectF(-0.1, 0.2, 0.3, 0.4)));
    EXPECT_FALSE(isValidNormalizedRectangle(QRectF(0.1, 0.2, 0.95, 0.4)));
    EXPECT_FALSE(isValidNormalizedRectangle(QRectF(0.1, 0.2, 0.0, 0.4)));
    EXPECT_FALSE(isValidNormalizedRectangle(QRectF(0.1, 0.2, 0.3, -0.4)));
    EXPECT_FALSE(isValidNormalizedRectangle(
        QRectF(std::numeric_limits<double>::quiet_NaN(), 0.2, 0.3, 0.4)));
}

TEST(AnnotationWriterRequest, RejectsIncompleteOrInvalidRequests)
{
    AnnotationWriteRequest request;
    EXPECT_FALSE(request.validate());

    request.inputPath = QStringLiteral("input.pdf");
    request.outputPath = QStringLiteral("output.pdf");
    EXPECT_FALSE(request.validate()); // no annotations

    request.annotations.append(makeSpec(AnnotationType::Highlight, QRectF(2, 2, 1, 1),
                                        QStringLiteral("outside")));
    EXPECT_FALSE(request.validate());

    request.annotations.first().rectangle = QRectF(0.1, 0.1, 0.2, 0.2);
    request.annotations.first().pageIndex = -1;
    EXPECT_FALSE(request.validate());

    request.annotations.first().pageIndex = 0;
    EXPECT_TRUE(request.validate());

    request.outputPath = request.inputPath;
    EXPECT_FALSE(request.validate());
}

TEST(AnnotationWriteReport, SummaryMentionsOutputAndVerification)
{
    averunie::AnnotationWriteReport report;
    report.inputPath = QStringLiteral("in.pdf");
    report.outputPath = QStringLiteral("out.pdf");
    report.annotationCount = 2;
    report.reinspectionChecked = true;
    report.reinspectionMatches = true;
    const QString summary = report.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("out.pdf")));
    EXPECT_TRUE(summary.contains(QStringLiteral("Annotations written: 2")));
    EXPECT_TRUE(summary.contains(QStringLiteral("found again")));
}

#ifndef AVERUNIE_HAVE_QPDF

TEST(AnnotationWriter, ReportsUnavailableWithoutQpdf)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    QFile file(input);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("%PDF-1.4\n");
    file.close();

    AnnotationWriteRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("output.pdf"));
    request.annotations.append(makeSpec(AnnotationType::Highlight, QRectF(0.1, 0.1, 0.2, 0.2),
                                        QStringLiteral("note")));

    const auto result = PdfAnnotationWriter::write(request);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::ExternalToolUnavailable);
    EXPECT_FALSE(PdfAnnotationWriter::isAvailable());
}

#else

QPDFObjectHandle arrayOf(std::initializer_list<QPDFObjectHandle> items)
{
    QPDFObjectHandle array = QPDFObjectHandle::newArray();
    for (const QPDFObjectHandle &item : items) {
        array.appendItem(item);
    }
    return array;
}

/// Adds a synthetic signature widget and AcroForm field, so the writer's
/// signature refusal can be exercised without a signed fixture.
bool addSyntheticSignature(const QString &input, const QString &output)
{
    QPDF pdf;
    pdf.processFile(input.toStdString().c_str());

    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    if (pages.empty()) {
        return false;
    }
    QPDFObjectHandle page = pages.front().getObjectHandle();

    QPDFObjectHandle annotations = page.getKey("/Annots");
    if (!annotations.isArray()) {
        annotations = pdf.makeIndirectObject(QPDFObjectHandle::newArray());
        page.replaceKey("/Annots", annotations);
    }

    QPDFObjectHandle widget = QPDFObjectHandle::newDictionary();
    widget.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
    widget.replaceKey("/Subtype", QPDFObjectHandle::newName("/Widget"));
    widget.replaceKey("/FT", QPDFObjectHandle::newName("/Sig"));
    widget.replaceKey("/T", QPDFObjectHandle::newString("Signature1"));
    widget.replaceKey("/Rect", arrayOf({QPDFObjectHandle::newInteger(10),
                                        QPDFObjectHandle::newInteger(10),
                                        QPDFObjectHandle::newInteger(110),
                                        QPDFObjectHandle::newInteger(50)}));

    QPDFObjectHandle value = QPDFObjectHandle::newDictionary();
    value.replaceKey("/Type", QPDFObjectHandle::newName("/Sig"));
    value.replaceKey("/Filter", QPDFObjectHandle::newName("/Adobe.PPKLite"));
    value.replaceKey("/SubFilter", QPDFObjectHandle::newName("/adbe.pkcs7.detached"));
    value.replaceKey("/ByteRange", arrayOf({QPDFObjectHandle::newInteger(0),
                                            QPDFObjectHandle::newInteger(1),
                                            QPDFObjectHandle::newInteger(2),
                                            QPDFObjectHandle::newInteger(3)}));
    value.replaceKey("/Contents", QPDFObjectHandle::newString(std::string(16, '0')));
    widget.replaceKey("/V", value);
    widget = pdf.makeIndirectObject(widget);
    annotations.appendItem(widget);

    QPDFObjectHandle acroForm = pdf.getRoot().getKey("/AcroForm");
    if (!acroForm.isDictionary()) {
        acroForm = pdf.makeIndirectObject(QPDFObjectHandle::newDictionary());
        pdf.getRoot().replaceKey("/AcroForm", acroForm);
    }
    QPDFObjectHandle fields = acroForm.getKey("/Fields");
    if (!fields.isArray()) {
        fields = pdf.makeIndirectObject(QPDFObjectHandle::newArray());
        acroForm.replaceKey("/Fields", fields);
    }
    fields.appendItem(widget);

    QPDFWriter writer(pdf, output.toStdString().c_str());
    writer.write();
    return true;
}

TEST(AnnotationWriter, AddsEverySupportedType)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(input));
    const QByteArray inputHash = fileHash(input);
    ASSERT_FALSE(inputHash.isEmpty());

    QVector<AnnotationSpec> specs;
    specs << makeSpec(AnnotationType::Highlight, QRectF(0.05, 0.05, 0.35, 0.06), QStringLiteral("highlight"));
    specs << makeSpec(AnnotationType::Underline, QRectF(0.05, 0.15, 0.35, 0.06), QStringLiteral("underline"));
    specs << makeSpec(AnnotationType::StrikeOut, QRectF(0.05, 0.25, 0.35, 0.06), QStringLiteral("strikeout"));
    specs << makeSpec(AnnotationType::TextNote, QRectF(0.05, 0.35, 0.04, 0.05), QStringLiteral("text note"));
    specs << makeSpec(AnnotationType::FreeText, QRectF(0.05, 0.45, 0.40, 0.12), QStringLiteral("free text"));
    specs << makeSpec(AnnotationType::Square, QRectF(0.55, 0.05, 0.20, 0.15), QStringLiteral("square"));
    specs << makeSpec(AnnotationType::Circle, QRectF(0.55, 0.30, 0.20, 0.15), QStringLiteral("circle"));
    AnnotationSpec ink = makeSpec(AnnotationType::Ink, QRectF(0.55, 0.55, 0.30, 0.20), QStringLiteral("ink"));
    ink.inkPath = {QPointF(0.57, 0.60), QPointF(0.70, 0.72), QPointF(0.82, 0.58)};
    specs << ink;

    AnnotationWriteRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.annotations = specs;
    ASSERT_TRUE(request.validate());

    const auto result = PdfAnnotationWriter::write(request);
    ASSERT_TRUE(result) << (result ? "" : result.error().toString().toStdString());
    EXPECT_EQ(result->annotationCount, specs.size());
    EXPECT_EQ(result->pageCount, 1);
    EXPECT_FALSE(result->signaturePresent);
    EXPECT_TRUE(result->reinspectionChecked);
    EXPECT_TRUE(result->reinspectionMatches);

    // The input is never modified.
    EXPECT_EQ(fileHash(input), inputHash);

    const auto inspection = PdfAnnotationInspector::inspect({output, {}});
    ASSERT_TRUE(inspection);
    ASSERT_EQ(inspection->annotations.size(), specs.size());

    for (const AnnotationSpec &spec : specs) {
        bool found = false;
        for (const averunie::PdfAnnotationInfo &info : inspection->annotations) {
            if (info.subtype != annotationTypeSubtype(spec.type)
                || info.contents != spec.contents || info.pageIndex != spec.pageIndex) {
                continue;
            }
            const QRectF normalized = info.normalizedRectangle();
            if (std::abs(normalized.left() - spec.rectangle.left()) > 0.002
                || std::abs(normalized.top() - spec.rectangle.top()) > 0.002
                || std::abs(normalized.width() - spec.rectangle.width()) > 0.002
                || std::abs(normalized.height() - spec.rectangle.height()) > 0.002) {
                continue;
            }
            EXPECT_TRUE(info.hasAppearance) << annotationTypeName(spec.type).toStdString();
            if (spec.type == AnnotationType::Highlight) {
                ASSERT_TRUE(info.modified.isValid());
                EXPECT_EQ(info.modified.toUTC().date(), QDate(2024, 1, 31));
                EXPECT_EQ(info.modified.toUTC().time(), QTime(12, 0));
            }
            found = true;
            break;
        }
        EXPECT_TRUE(found) << annotationTypeName(spec.type).toStdString();
    }
}

TEST(AnnotationWriter, KeepsExistingAnnotations)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString first = directory.filePath(QStringLiteral("first.pdf"));
    const QString second = directory.filePath(QStringLiteral("second.pdf"));
    const QString third = directory.filePath(QStringLiteral("third.pdf"));
    ASSERT_TRUE(writeTestPdf(first));

    AnnotationWriteRequest request;
    request.inputPath = first;
    request.outputPath = second;
    request.annotations.append(makeSpec(AnnotationType::Square, QRectF(0.1, 0.1, 0.2, 0.2),
                                       QStringLiteral("first pass")));
    ASSERT_TRUE(PdfAnnotationWriter::write(request));

    request.inputPath = second;
    request.outputPath = third;
    request.annotations = {makeSpec(AnnotationType::Circle, QRectF(0.5, 0.5, 0.2, 0.2),
                                    QStringLiteral("second pass"))};
    ASSERT_TRUE(PdfAnnotationWriter::write(request));

    const auto inspection = PdfAnnotationInspector::inspect({third, {}});
    ASSERT_TRUE(inspection);
    EXPECT_EQ(inspection->annotations.size(), 2);
}

TEST(AnnotationWriter, RefusesSignedDocumentUnlessExplicitlyAllowed)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString signedInput = directory.filePath(QStringLiteral("signed.pdf"));
    const QString refusedOutput = directory.filePath(QStringLiteral("refused.pdf"));
    const QString allowedOutput = directory.filePath(QStringLiteral("allowed.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(addSyntheticSignature(plain, signedInput));

    AnnotationWriteRequest request;
    request.inputPath = signedInput;
    request.outputPath = refusedOutput;
    request.annotations.append(makeSpec(AnnotationType::Highlight, QRectF(0.1, 0.1, 0.2, 0.2),
                                        QStringLiteral("signed refusal")));

    const auto refused = PdfAnnotationWriter::write(request);
    ASSERT_FALSE(refused);
    EXPECT_TRUE(refused.error().message.contains(QStringLiteral("signed"))
                || refused.error().message.contains(QStringLiteral("signature"), Qt::CaseInsensitive));
    EXPECT_TRUE(refused.error().detail.contains(QStringLiteral("signature"), Qt::CaseInsensitive));
    EXPECT_FALSE(QFile::exists(refusedOutput));

    request.outputPath = allowedOutput;
    request.allowSignatureInvalidation = true;
    request.validateOutput = false;
    const auto allowed = PdfAnnotationWriter::write(request);
    ASSERT_TRUE(allowed) << (allowed ? "" : allowed.error().toString().toStdString());
    EXPECT_TRUE(allowed->signaturePresent);
    EXPECT_TRUE(allowed->signatureInvalidated);
    EXPECT_FALSE(allowed->warning.isEmpty());
    EXPECT_TRUE(QFile::exists(allowedOutput));
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
