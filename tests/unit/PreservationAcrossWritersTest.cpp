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

#include "pdf/annotations/PdfAnnotationInspector.h"
#include "pdf/annotations/PdfAnnotationWriter.h"
#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/operations/PdfOperations.h"
#include "pdf/preservation/DocumentPreservation.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFWriter.hh>

#include <string>
#include <vector>
#endif

namespace {

using averunie::AnnotationSpec;
using averunie::AnnotationType;
using averunie::AnnotationWriteRequest;
using averunie::CropRequest;
using averunie::DeleteRequest;
using averunie::DocumentPreservation;
using averunie::DuplicateRequest;
using averunie::ExtractRequest;
using averunie::InsertBlankRequest;
using averunie::MergeRequest;
using averunie::OperationPreservation;
using averunie::PageRange;
using averunie::PdfOperations;
using averunie::PreservationDiff;
using averunie::PreservationFinding;
using averunie::PreservationState;
using averunie::ReorderRequest;
using averunie::ReverseRequest;
using averunie::RotateRequest;
using averunie::SplitRequest;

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
                         QStringLiteral("Averunie preservation fixture page %1").arg(page + 1));
    }
    painter.end();
    return path;
}

#ifdef AVERUNIE_HAVE_QPDF

QPDFObjectHandle rect(int x, int y, int width, int height)
{
    return QPDFObjectHandle::newArray(
        std::vector<QPDFObjectHandle>{QPDFObjectHandle::newInteger(x), QPDFObjectHandle::newInteger(y),
                                      QPDFObjectHandle::newInteger(x + width),
                                      QPDFObjectHandle::newInteger(y + height)});
}

/// Add an outline, a link, a text annotation, a text form field, an embedded
/// file and a document language to an existing PDF.
bool injectStructure(const QString &path)
{
    const QString temporary = path + QStringLiteral(".rewrite");
    bool written = false;
    try {
        QPDF pdf;
        pdf.processFile(path.toStdString().c_str());
        QPDFObjectHandle root = pdf.getRoot();
        root.replaceKey("/Lang", QPDFObjectHandle::newUnicodeString("en-US"));

        QPDFObjectHandle outlines = QPDFObjectHandle::newDictionary();
        outlines.replaceKey("/Type", QPDFObjectHandle::newName("/Outlines"));
        QPDFObjectHandle first = QPDFObjectHandle::newDictionary();
        QPDFObjectHandle second = QPDFObjectHandle::newDictionary();
        first.replaceKey("/Title", QPDFObjectHandle::newUnicodeString("Chapter 1"));
        second.replaceKey("/Title", QPDFObjectHandle::newUnicodeString("Chapter 2"));
        first.replaceKey("/Next", second);
        outlines.replaceKey("/First", first);
        outlines.replaceKey("/Last", second);
        outlines.replaceKey("/Count", QPDFObjectHandle::newInteger(2));
        root.replaceKey("/Outlines", pdf.makeIndirectObject(outlines));

        QPDFPageDocumentHelper pages(pdf);
        QPDFObjectHandle page = pages.getAllPages().front().getObjectHandle();

        QPDFObjectHandle link = QPDFObjectHandle::newDictionary();
        link.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
        link.replaceKey("/Subtype", QPDFObjectHandle::newName("/Link"));
        link.replaceKey("/Rect", rect(72, 700, 120, 20));
        QPDFObjectHandle action = QPDFObjectHandle::newDictionary();
        action.replaceKey("/S", QPDFObjectHandle::newName("/URI"));
        action.replaceKey("/URI", QPDFObjectHandle::newUnicodeString("https://example.com"));
        link.replaceKey("/A", action);

        QPDFObjectHandle note = QPDFObjectHandle::newDictionary();
        note.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
        note.replaceKey("/Subtype", QPDFObjectHandle::newName("/Text"));
        note.replaceKey("/Rect", rect(72, 660, 20, 20));
        note.replaceKey("/Contents", QPDFObjectHandle::newUnicodeString("Review this paragraph"));

        QPDFObjectHandle field = QPDFObjectHandle::newDictionary();
        field.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
        field.replaceKey("/Subtype", QPDFObjectHandle::newName("/Widget"));
        field.replaceKey("/FT", QPDFObjectHandle::newName("/Tx"));
        field.replaceKey("/T", QPDFObjectHandle::newUnicodeString("full_name"));
        field.replaceKey("/Rect", rect(72, 620, 200, 20));
        field.replaceKey("/P", page);
        const QPDFObjectHandle fieldRef = pdf.makeIndirectObject(field);

        page.replaceKey("/Annots",
                        QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{
                            pdf.makeIndirectObject(link), pdf.makeIndirectObject(note), fieldRef}));

        QPDFObjectHandle acroForm = QPDFObjectHandle::newDictionary();
        acroForm.replaceKey("/Fields",
                            QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{fieldRef}));
        root.replaceKey("/AcroForm", acroForm);

        QPDFObjectHandle embedded = pdf.newStream(std::string("attachment payload"));
        embedded.getDict().replaceKey("/Type", QPDFObjectHandle::newName("/EmbeddedFile"));
        QPDFObjectHandle fileSpec = QPDFObjectHandle::newDictionary();
        fileSpec.replaceKey("/Type", QPDFObjectHandle::newName("/Filespec"));
        fileSpec.replaceKey("/F", QPDFObjectHandle::newString("notes.txt"));
        fileSpec.replaceKey("/UF", QPDFObjectHandle::newUnicodeString("notes.txt"));
        QPDFObjectHandle embeddedFiles = QPDFObjectHandle::newDictionary();
        embeddedFiles.replaceKey("/F", embedded);
        fileSpec.replaceKey("/EF", embeddedFiles);

        QPDFObjectHandle names = QPDFObjectHandle::newDictionary();
        QPDFObjectHandle embeddedNames = QPDFObjectHandle::newDictionary();
        embeddedNames.replaceKey("/Names",
                                 QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{
                                     QPDFObjectHandle::newUnicodeString("notes.txt"),
                                     pdf.makeIndirectObject(fileSpec)}));
        names.replaceKey("/EmbeddedFiles", embeddedNames);
        root.replaceKey("/Names", names);

        QPDFWriter writer(pdf, temporary.toStdString().c_str());
        writer.write();
        written = true;
    } catch (...) {
        written = false;
    }
    if (!written) {
        QFile::remove(temporary);
        return false;
    }
    QFile::remove(path);
    return QFile::rename(temporary, path);
}

const PreservationFinding *findFinding(const PreservationDiff &diff, const QString &item)
{
    for (const PreservationFinding &finding : diff.findings) {
        if (finding.item == item) {
            return &finding;
        }
    }
    return nullptr;
}

QStringList warningLines(const PreservationDiff &diff)
{
    return diff.warnings();
}

QString pagesStateName(const PreservationDiff &diff)
{
    const PreservationFinding *pages = findFinding(diff, QStringLiteral("Pages"));
    return pages == nullptr ? QString() : averunie::preservationStateName(pages->state);
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

#ifdef AVERUNIE_HAVE_QPDF

TEST(PreservationAcrossWriters, MergeAccountsForEveryInputPage)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString first = writePlainPdf(directory, QStringLiteral("first.pdf"), 2);
    const QString second = writePlainPdf(directory, QStringLiteral("second.pdf"), 1);
    ASSERT_FALSE(first.isEmpty());
    ASSERT_FALSE(second.isEmpty());

    MergeRequest request;
    request.inputs = {first, second};
    request.outputPath = directory.filePath(QStringLiteral("merged.pdf"));

    PdfOperations operations;
    ASSERT_TRUE(operations.merge(request));
    ASSERT_EQ(operations.lastPreservationReports().size(), 1);
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(report.diff.pagesAfter, 3);
    EXPECT_FALSE(report.diff.pagesLost()) << report.summaryText().toStdString();
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Preserved"));
}

TEST(PreservationAcrossWriters, SplitClassifiesEachChunkAsExpected)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 5);
    ASSERT_FALSE(input.isEmpty());

    SplitRequest request;
    request.inputPath = input;
    request.outputDirectory = directory.path();
    request.pagesPerFile = 2;

    PdfOperations operations;
    const auto created = operations.split(request);
    ASSERT_TRUE(created) << created.error().toString().toStdString();
    ASSERT_EQ(created->size(), 3);
    ASSERT_EQ(operations.lastPreservationReports().size(), 3);
    const QVector<int> expected{2, 2, 1};
    for (int index = 0; index < operations.lastPreservationReports().size(); ++index) {
        const OperationPreservation &report = operations.lastPreservationReports().at(index);
        EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
        EXPECT_EQ(report.diff.pagesAfter, expected.at(index));
        EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Expected"))
            << report.summaryText().toStdString();
        EXPECT_FALSE(report.diff.pagesLost());
        // A split output is written from an empty document, so metadata that
        // the operation did not copy over must be reported, not hidden.
        const PreservationFinding *producer =
            findFinding(report.diff, QStringLiteral("Metadata: Producer"));
        ASSERT_NE(producer, nullptr);
        if (producer->state == PreservationState::Lost) {
            EXPECT_TRUE(report.summary().lostItems.contains(QStringLiteral("Metadata: Producer")));
            EXPECT_TRUE(report.diff.warnings().join(QStringLiteral("; "))
                            .contains(QStringLiteral("Metadata: Producer")));
        }
    }
}

TEST(PreservationAcrossWriters, ExtractClassifiesRemovedPagesAsExpected)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 4);
    ASSERT_FALSE(input.isEmpty());

    ExtractRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("extracted.pdf"));
    const auto range = PageRange::parse(QStringLiteral("2-3"), 4);
    ASSERT_TRUE(range);
    request.range = *range;

    PdfOperations operations;
    ASSERT_TRUE(operations.extract(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(report.diff.pagesAfter, 2);
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Expected"))
        << report.summaryText().toStdString();
    EXPECT_TRUE(report.summary().pagesExpected);
    EXPECT_FALSE(report.diff.pagesLost());
}

TEST(PreservationAcrossWriters, ReorderKeepsEveryPage)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 4);
    ASSERT_FALSE(input.isEmpty());

    ReorderRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("reordered.pdf"));
    request.order = {3, 1, 4, 2};

    PdfOperations operations;
    ASSERT_TRUE(operations.reorder(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Preserved"));
    EXPECT_FALSE(report.diff.pagesLost());
}

TEST(PreservationAcrossWriters, RotateKeepsEveryPage)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 3);
    ASSERT_FALSE(input.isEmpty());

    RotateRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("rotated.pdf"));
    const auto range = PageRange::parse(QStringLiteral("1-2"), 3);
    ASSERT_TRUE(range);
    request.range = *range;
    request.degrees = 90;

    PdfOperations operations;
    ASSERT_TRUE(operations.rotate(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Preserved"));
    EXPECT_FALSE(report.diff.pagesLost());
}

TEST(PreservationAcrossWriters, DeleteClassifiesRemovedPagesAsExpected)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 4);
    ASSERT_FALSE(input.isEmpty());

    DeleteRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("deleted.pdf"));
    const auto range = PageRange::parse(QStringLiteral("2"), 4);
    ASSERT_TRUE(range);
    request.range = *range;

    PdfOperations operations;
    ASSERT_TRUE(operations.removePages(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(report.diff.pagesAfter, 3);
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Expected"));
    EXPECT_FALSE(report.diff.pagesLost());
}

TEST(PreservationAcrossWriters, DuplicateClassifiesAddedPagesAsExpected)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 4);
    ASSERT_FALSE(input.isEmpty());

    DuplicateRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("duplicated.pdf"));
    const auto range = PageRange::parse(QStringLiteral("1"), 4);
    ASSERT_TRUE(range);
    request.range = *range;
    request.copies = 2;

    PdfOperations operations;
    ASSERT_TRUE(operations.duplicate(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(report.diff.pagesAfter, 6);
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Expected"));
    EXPECT_FALSE(report.diff.pagesLost());
}

TEST(PreservationAcrossWriters, InsertBlankClassifiesAddedPagesAsExpected)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 3);
    ASSERT_FALSE(input.isEmpty());

    InsertBlankRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("inserted.pdf"));
    request.beforePages = {2};
    request.count = 2;

    PdfOperations operations;
    ASSERT_TRUE(operations.insertBlank(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(report.diff.pagesAfter, 5);
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Expected"));
    EXPECT_FALSE(report.diff.pagesLost());
}

TEST(PreservationAcrossWriters, ReverseKeepsEveryPage)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 4);
    ASSERT_FALSE(input.isEmpty());

    ReverseRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("reversed.pdf"));
    const auto range = PageRange::parse(QStringLiteral("1-4"), 4);
    ASSERT_TRUE(range);
    request.range = *range;

    PdfOperations operations;
    ASSERT_TRUE(operations.reverse(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Preserved"));
    EXPECT_FALSE(report.diff.pagesLost());
}

TEST(PreservationAcrossWriters, CropKeepsEveryPage)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 2);
    ASSERT_FALSE(input.isEmpty());

    CropRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("cropped.pdf"));
    const auto range = PageRange::parse(QStringLiteral("1"), 2);
    ASSERT_TRUE(range);
    request.range = *range;
    request.margins = QMarginsF(10, 10, 10, 10);

    PdfOperations operations;
    ASSERT_TRUE(operations.crop(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Preserved"));
    EXPECT_FALSE(report.diff.pagesLost());
}

TEST(PreservationAcrossWriters, AnnotationWritePreservesStructureAndAddsAnnotation)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 2);
    ASSERT_FALSE(input.isEmpty());
    ASSERT_TRUE(injectStructure(input));

    const auto before = DocumentPreservation::snapshot(input);
    ASSERT_TRUE(before) << before.error().toString().toStdString();

    AnnotationWriteRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("annotated.pdf"));
    AnnotationSpec highlight;
    highlight.type = AnnotationType::Highlight;
    highlight.pageIndex = 0;
    highlight.rectangle = QRectF(0.1, 0.1, 0.3, 0.1);
    highlight.contents = QStringLiteral("Added by the preservation test");
    request.annotations.append(highlight);

    const auto written = averunie::PdfAnnotationWriter::write(request);
    ASSERT_TRUE(written) << written.error().toString().toStdString();

    EXPECT_TRUE(written->preservation.checked) << written->preservation.summary().toStdString();
    EXPECT_FALSE(written->preservation.hasUnexpectedLosses())
        << written->preservation.summary().toStdString();
    EXPECT_TRUE(written->preservationWarnings.isEmpty())
        << written->preservationWarnings.join(QStringLiteral("; ")).toStdString();

    for (const QString &item : {QStringLiteral("Pages"), QStringLiteral("Outline entries"),
                                QStringLiteral("Form fields"), QStringLiteral("Attachments"),
                                QStringLiteral("Document language"), QStringLiteral("Page content"),
                                QStringLiteral("Metadata: Title")}) {
        const PreservationFinding *finding = findFinding(written->preservation, item);
        ASSERT_NE(finding, nullptr) << item.toStdString();
        EXPECT_EQ(finding->state, PreservationState::Preserved) << item.toStdString();
    }

    const PreservationFinding *annotations =
        findFinding(written->preservation, QStringLiteral("Annotations"));
    ASSERT_NE(annotations, nullptr);
    EXPECT_EQ(annotations->state, PreservationState::Expected);

    EXPECT_TRUE(written->reinspectionChecked);
    EXPECT_TRUE(written->reinspectionMatches);

    const auto inspection =
        averunie::PdfAnnotationInspector::inspect({request.outputPath, {}});
    ASSERT_TRUE(inspection) << inspection.error().toString().toStdString();
    bool found = false;
    for (const averunie::PdfAnnotationInfo &info : inspection->annotations) {
        if (info.subtype == QStringLiteral("Highlight")
            && info.contents == highlight.contents) {
            found = true;
            break;
        }
    }
    EXPECT_TRUE(found);

    const auto after = DocumentPreservation::snapshot(request.outputPath);
    ASSERT_TRUE(after) << after.error().toString().toStdString();
    EXPECT_EQ(after->pageCount, before->pageCount);
}

TEST(PreservationAcrossWriters, RotatePreservesDocumentStructure)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 2);
    ASSERT_FALSE(input.isEmpty());
    ASSERT_TRUE(injectStructure(input));

    RotateRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("rotated.pdf"));
    const auto range = PageRange::parse(QStringLiteral("1"), 2);
    ASSERT_TRUE(range);
    request.range = *range;
    request.degrees = 90;

    PdfOperations operations;
    ASSERT_TRUE(operations.rotate(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Preserved"));
    EXPECT_FALSE(report.diff.hasUnexpectedLosses()) << report.summaryText().toStdString();
    EXPECT_TRUE(warningLines(report.diff).isEmpty())
        << warningLines(report.diff).join(QStringLiteral("; ")).toStdString();

    for (const QString &item : {QStringLiteral("Outline entries"),
                                QStringLiteral("Link annotations"),
                                QStringLiteral("Form fields"),
                                QStringLiteral("Annotations"),
                                QStringLiteral("Attachments"),
                                QStringLiteral("Document language"),
                                QStringLiteral("Metadata: Title")}) {
        const PreservationFinding *finding = findFinding(report.diff, item);
        ASSERT_NE(finding, nullptr) << item.toStdString();
        EXPECT_EQ(finding->state, PreservationState::Preserved) << item.toStdString();
    }

    const averunie::PreservationSummary summary = report.summary();
    EXPECT_FALSE(summary.hasUnexpectedLosses());
}

TEST(PreservationAcrossWriters, DeleteClassifiesPageBoundLossesAsExpected)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 2);
    ASSERT_FALSE(input.isEmpty());
    ASSERT_TRUE(injectStructure(input));

    DeleteRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("deleted.pdf"));
    const auto range = PageRange::parse(QStringLiteral("1"), 2);
    ASSERT_TRUE(range);
    request.range = *range;

    PdfOperations operations;
    ASSERT_TRUE(operations.removePages(request));
    const OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_EQ(pagesStateName(report.diff), QStringLiteral("Expected"));
    EXPECT_TRUE(report.summary().pagesExpected);

    // Structure bound to the removed page is expected to disappear, with a
    // reason instead of an unexplained loss.
    const PreservationFinding *outline = findFinding(report.diff, QStringLiteral("Outline entries"));
    ASSERT_NE(outline, nullptr);
    EXPECT_EQ(outline->state, PreservationState::Expected);
    EXPECT_FALSE(outline->explanation.isEmpty());

    // Attachments are not page-bound, so their loss must stay visible.
    const PreservationFinding *attachments = findFinding(report.diff, QStringLiteral("Attachments"));
    ASSERT_NE(attachments, nullptr);
    EXPECT_EQ(attachments->state, PreservationState::Lost);
}

#endif // AVERUNIE_HAVE_QPDF

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
