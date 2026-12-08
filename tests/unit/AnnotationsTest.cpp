#include <gtest/gtest.h>

#include <QFile>
#include <QRectF>
#include <QTemporaryDir>

#include "pdf/annotations/PdfAnnotationInspector.h"

namespace {

using averunie::Annotation;
using averunie::AnnotationPreservation;
using averunie::AnnotationSubtype;
using averunie::annotationFlagsDescription;
using averunie::annotationSubtypeName;
using averunie::classifyAnnotationSubtype;
using averunie::ErrorCode;
using averunie::kAnnotationFlagHidden;
using averunie::kAnnotationFlagNoView;
using averunie::kAnnotationFlagPrint;
using averunie::kAnnotationFlagReadOnly;
using averunie::parseAnnotationDate;
using averunie::PdfAnnotationInfo;
using averunie::PdfAnnotationInspection;
using averunie::PdfAnnotationInspectionRequest;
using averunie::PdfAnnotationInspector;

TEST(AnnotationSubtype, ClassifiesStandardSubtypes)
{
    EXPECT_EQ(classifyAnnotationSubtype(QStringLiteral("/Text")), AnnotationSubtype::Text);
    EXPECT_EQ(classifyAnnotationSubtype(QStringLiteral("Highlight")), AnnotationSubtype::Highlight);
    EXPECT_EQ(classifyAnnotationSubtype(QStringLiteral("/Underline")), AnnotationSubtype::Underline);
    EXPECT_EQ(classifyAnnotationSubtype(QStringLiteral("/StrikeOut")), AnnotationSubtype::StrikeOut);
    EXPECT_EQ(classifyAnnotationSubtype(QStringLiteral("/Widget")), AnnotationSubtype::Widget);
    EXPECT_EQ(classifyAnnotationSubtype(QStringLiteral("/3D")), AnnotationSubtype::Model3D);
    EXPECT_EQ(classifyAnnotationSubtype(QStringLiteral("/FreeText")), AnnotationSubtype::FreeText);
    EXPECT_EQ(classifyAnnotationSubtype(QString()), AnnotationSubtype::Unknown);
    EXPECT_EQ(classifyAnnotationSubtype(QStringLiteral("/Nope")), AnnotationSubtype::Unknown);
}

TEST(AnnotationSubtype, ClassificationIsCaseSensitive)
{
    // PDF names are case-sensitive, so a wrong-case name is not guessed.
    EXPECT_EQ(classifyAnnotationSubtype(QStringLiteral("/highlight")), AnnotationSubtype::Unknown);
}

TEST(AnnotationSubtype, NamesAreReadable)
{
    EXPECT_EQ(annotationSubtypeName(AnnotationSubtype::Highlight), QStringLiteral("Highlight"));
    EXPECT_EQ(annotationSubtypeName(AnnotationSubtype::Widget), QStringLiteral("Form widget"));
    EXPECT_EQ(annotationSubtypeName(AnnotationSubtype::Unknown), QStringLiteral("Unknown"));
    EXPECT_FALSE(annotationSubtypeName(AnnotationSubtype::Redact).isEmpty());
}

TEST(AnnotationFlags, DescribesSetFlags)
{
    EXPECT_EQ(annotationFlagsDescription(0), QStringLiteral("None"));

    const QString both = annotationFlagsDescription(kAnnotationFlagPrint | kAnnotationFlagHidden);
    EXPECT_TRUE(both.contains(QStringLiteral("Print")));
    EXPECT_TRUE(both.contains(QStringLiteral("Hidden")));

    const QString readOnly = annotationFlagsDescription(kAnnotationFlagReadOnly);
    EXPECT_EQ(readOnly, QStringLiteral("Read-only"));
}

TEST(AnnotationDate, ParsesPdfDates)
{
    const QDateTime utc = parseAnnotationDate(QStringLiteral("D:20240131120000Z"));
    ASSERT_TRUE(utc.isValid());
    EXPECT_EQ(utc.date(), QDate(2024, 1, 31));
    EXPECT_EQ(utc.time(), QTime(12, 0, 0));
    EXPECT_EQ(utc.timeSpec(), Qt::UTC);

    // A positive offset means the stored time is ahead of UTC.
    const QDateTime offset = parseAnnotationDate(QStringLiteral("D:20240131120000+01'00'"));
    ASSERT_TRUE(offset.isValid());
    EXPECT_EQ(offset.time(), QTime(11, 0, 0));

    const QDateTime negative = parseAnnotationDate(QStringLiteral("D:20240131120000-02'30'"));
    ASSERT_TRUE(negative.isValid());
    EXPECT_EQ(negative.time(), QTime(14, 30, 0));

    // Missing components default to the start of the period.
    const QDateTime yearOnly = parseAnnotationDate(QStringLiteral("D:2024"));
    ASSERT_TRUE(yearOnly.isValid());
    EXPECT_EQ(yearOnly.date(), QDate(2024, 1, 1));
    EXPECT_EQ(yearOnly.time(), QTime(0, 0, 0));

    EXPECT_FALSE(parseAnnotationDate(QString()).isValid());
    EXPECT_FALSE(parseAnnotationDate(QStringLiteral("not a date")).isValid());
    EXPECT_FALSE(parseAnnotationDate(QStringLiteral("D:20241301")).isValid());
}

TEST(PdfAnnotationInfo, NormalizesFromBottomLeftOrigin)
{
    PdfAnnotationInfo annotation;
    annotation.pageBox = QRectF(0, 0, 600, 800);
    annotation.rectangle = QRectF(60, 700, 120, 50);

    const QRectF normalized = annotation.normalizedRectangle();
    EXPECT_DOUBLE_EQ(normalized.x(), 0.1);
    EXPECT_DOUBLE_EQ(normalized.width(), 0.2);
    EXPECT_DOUBLE_EQ(normalized.y(), 0.0625);
    EXPECT_DOUBLE_EQ(normalized.height(), 0.0625);

    // Without a page box there is nothing to normalize against.
    annotation.pageBox = QRectF();
    EXPECT_TRUE(annotation.normalizedRectangle().isEmpty());
}

TEST(PdfAnnotationInfo, ConvertsToDocumentModel)
{
    PdfAnnotationInfo annotation;
    annotation.subtype = QStringLiteral("Highlight");
    annotation.kind = AnnotationSubtype::Highlight;
    annotation.contents = QStringLiteral("Important");
    annotation.author = QStringLiteral("Ada");
    annotation.pageIndex = 2;
    annotation.pageBox = QRectF(0, 0, 100, 100);
    annotation.rectangle = QRectF(10, 10, 20, 20);

    const Annotation model = annotation.toDocumentAnnotation(7);
    EXPECT_EQ(model.id, 7u);
    EXPECT_EQ(model.subtype, QStringLiteral("Highlight"));
    EXPECT_EQ(model.contents, QStringLiteral("Important"));
    EXPECT_EQ(model.author, QStringLiteral("Ada"));
    EXPECT_EQ(model.pageIndex, 2);
    EXPECT_TRUE(model.bounds.valid);
    EXPECT_EQ(model.bounds.source, QRectF(10, 10, 20, 20));
    EXPECT_FALSE(model.bounds.normalized.isEmpty());
}

TEST(PdfAnnotationInfo, HiddenAndPrintedFlags)
{
    PdfAnnotationInfo annotation;
    EXPECT_FALSE(annotation.isHidden());
    EXPECT_FALSE(annotation.isPrinted());

    annotation.flags = kAnnotationFlagNoView;
    EXPECT_TRUE(annotation.isHidden());

    annotation.flags = kAnnotationFlagPrint;
    EXPECT_FALSE(annotation.isHidden());
    EXPECT_TRUE(annotation.isPrinted());
}

TEST(PdfAnnotationInfo, SummaryLineIncludesPageAndContents)
{
    PdfAnnotationInfo annotation;
    annotation.subtype = QStringLiteral("Text");
    annotation.pageIndex = 0;
    annotation.author = QStringLiteral("Ada");
    annotation.contents = QStringLiteral("Check this");

    const QString line = annotation.summaryLine();
    EXPECT_TRUE(line.contains(QStringLiteral("Text")));
    EXPECT_TRUE(line.contains(QStringLiteral("page 1")));
    EXPECT_TRUE(line.contains(QStringLiteral("Ada")));
    EXPECT_TRUE(line.contains(QStringLiteral("Check this")));
}

TEST(PdfAnnotationInspection, PreservationStates)
{
    PdfAnnotationInspection inspection;
    EXPECT_EQ(inspection.preservation(), AnnotationPreservation::NotInspected);

    inspection.checked = true;
    EXPECT_EQ(inspection.preservation(), AnnotationPreservation::NoAnnotations);
    EXPECT_TRUE(inspection.preservationWarning().isEmpty());

    PdfAnnotationInfo annotation;
    annotation.hasAppearance = true;
    inspection.annotations.append(annotation);
    inspection.inspectedWithQpdf = true;
    EXPECT_EQ(inspection.preservation(), AnnotationPreservation::Preserved);
    EXPECT_TRUE(inspection.preservationWarning().contains(QStringLiteral("invalidates its signature")));

    // No appearance stream: a rewrite may change how it displays.
    inspection.annotations.first().hasAppearance = false;
    EXPECT_EQ(inspection.atRiskCount(), 1);
    EXPECT_EQ(inspection.preservation(), AnnotationPreservation::AtRisk);
    EXPECT_TRUE(inspection.preservationWarning().contains(QStringLiteral("appearance stream")));
}

TEST(PdfAnnotationInspection, UninspectedSummaryDoesNotClaimAbsence)
{
    PdfAnnotationInspection inspection;
    inspection.path = QStringLiteral("document.pdf");

    const QString summary = inspection.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("Annotations: not inspected.")));
    EXPECT_FALSE(summary.contains(QStringLiteral("Annotations: none.")));
}

TEST(PdfAnnotationInspection, SummaryListsAnnotations)
{
    PdfAnnotationInspection inspection;
    inspection.path = QStringLiteral("document.pdf");
    inspection.opened = true;
    inspection.checked = true;
    inspection.inspectedWithQpdf = true;

    PdfAnnotationInfo annotation;
    annotation.subtype = QStringLiteral("Highlight");
    annotation.pageIndex = 1;
    annotation.hasAppearance = true;
    inspection.annotations.append(annotation);

    const QString summary = inspection.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("Annotations: 1 (0 without appearance stream).")));
    EXPECT_TRUE(summary.contains(QStringLiteral("Highlight, page 2")));
}

TEST(PdfAnnotationInspectionRequest, ValidatesPath)
{
    PdfAnnotationInspectionRequest request;
    EXPECT_FALSE(request.validate());

    request.path = QStringLiteral("   ");
    EXPECT_FALSE(request.validate());

    request.path = QStringLiteral("document.pdf");
    EXPECT_TRUE(request.validate());
}

TEST(PdfAnnotationInspector, NeverClaimsAuthoring)
{
    EXPECT_FALSE(PdfAnnotationInspector::canAuthorAnnotations());
}

TEST(PdfAnnotationInspector, AvailabilityMatchesBuild)
{
#ifdef AVERUNIE_HAVE_QPDF
    EXPECT_TRUE(PdfAnnotationInspector::isAvailable());
    EXPECT_TRUE(PdfAnnotationInspector::unavailableReason().isEmpty());
#else
    EXPECT_FALSE(PdfAnnotationInspector::isAvailable());
    EXPECT_FALSE(PdfAnnotationInspector::unavailableReason().isEmpty());
#endif
}

#ifdef AVERUNIE_HAVE_QPDF

TEST(AnnotationInspection, RejectsFilesThatAreNotPdfs)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("broken.pdf"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("this is not a pdf");
    file.close();

    const auto result = PdfAnnotationInspector::inspect({path, {}});
    ASSERT_FALSE(result);
    // qpdf was actually tried: the failure is about the file, not a missing tool.
    EXPECT_NE(result.error().code, ErrorCode::ExternalToolUnavailable);
    EXPECT_FALSE(result.error().message.isEmpty());
}

#else

TEST(AnnotationInspection, UnavailableWithoutQpdfIsExplicit)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("document.pdf"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("%PDF-1.4\n");
    file.close();

    const auto result = PdfAnnotationInspector::inspect({path, {}});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::ExternalToolUnavailable);
    EXPECT_FALSE(result.error().detail.isEmpty());
}

#endif

} // namespace

