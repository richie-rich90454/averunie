#include <gtest/gtest.h>

#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QMarginsF>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPointF>
#include <QTemporaryDir>


#include "pdf/compression/PdfCompressor.h"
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

using averunie::CompressionRequest;
using averunie::CompressionSettings;
using averunie::CompressionPreset;
using averunie::DocumentPreservation;
using averunie::DocumentSnapshot;
using averunie::PdfCompressor;
using averunie::PdfEncryptionState;
using averunie::PreservationDiff;
using averunie::PreservationFinding;
using averunie::PreservationState;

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
        painter.drawText(QPointF(72, 100), QStringLiteral("Averunie preservation fixture page %1").arg(page + 1));
    }
    painter.end();
    return path;
}

#ifdef AVERUNIE_HAVE_QPDF

using averunie::PdfEncryptionState;
using averunie::PreservationDiff;
using averunie::PreservationFinding;
using averunie::PreservationState;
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
    // Rewrite to a sibling file: qpdf keeps the input open, so the same path
    // cannot be replaced until the QPDF object is gone.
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

/// Add one signature field, optionally with a signature dictionary.
QString writeSignedPdf(const QTemporaryDir &directory, const QString &name)
{
    const QString path = writePlainPdf(directory, name, 1);
    if (path.isEmpty()) {
        return {};
    }
    const QString temporary = path + QStringLiteral(".rewrite");
    bool written = false;
    try {
        QPDF pdf;
        pdf.processFile(path.toStdString().c_str());
        QPDFPageDocumentHelper pages(pdf);
        QPDFObjectHandle page = pages.getAllPages().front().getObjectHandle();

        QPDFObjectHandle signature = QPDFObjectHandle::newDictionary();
        signature.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
        signature.replaceKey("/Subtype", QPDFObjectHandle::newName("/Widget"));
        signature.replaceKey("/FT", QPDFObjectHandle::newName("/Sig"));
        signature.replaceKey("/T", QPDFObjectHandle::newUnicodeString("Signature1"));
        signature.replaceKey("/Rect", rect(72, 700, 200, 40));
        signature.replaceKey("/P", page);
        const QPDFObjectHandle signatureRef = pdf.makeIndirectObject(signature);

        page.replaceKey("/Annots",
                        QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{signatureRef}));
        QPDFObjectHandle acroForm = QPDFObjectHandle::newDictionary();
        acroForm.replaceKey("/Fields",
                            QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{signatureRef}));
        pdf.getRoot().replaceKey("/AcroForm", acroForm);

        QPDFWriter writer(pdf, temporary.toStdString().c_str());
        writer.write();
        written = true;
    } catch (...) {
        written = false;
    }
    if (!written) {
        QFile::remove(temporary);
        return {};
    }
    QFile::remove(path);
    return QFile::rename(temporary, path) ? path : QString();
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

bool everyChangeExplained(const PreservationDiff &diff)
{
    for (const PreservationFinding &finding : diff.findings) {
        if (finding.state != PreservationState::Preserved && finding.explanation.isEmpty()) {
            return false;
        }
    }
    return true;
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

#ifndef AVERUNIE_HAVE_QPDF

TEST(DocumentPreservation, ReportsUnavailableWithoutQpdf)
{
    const auto snapshot = DocumentPreservation::snapshot(QStringLiteral("missing.pdf"));
    ASSERT_FALSE(snapshot);
    EXPECT_EQ(snapshot.error().code, averunie::ErrorCode::FileNotFound);
    EXPECT_FALSE(DocumentPreservation::isAvailable());
}

#else

TEST(DocumentPreservation, SnapshotsInjectedStructure)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writePlainPdf(directory, QStringLiteral("rich.pdf"), 2);
    ASSERT_FALSE(path.isEmpty());
    ASSERT_TRUE(injectStructure(path));

    const auto snapshot = DocumentPreservation::snapshot(path);
    ASSERT_TRUE(snapshot) << snapshot.error().toString().toStdString();
    EXPECT_TRUE(snapshot->opened);
    EXPECT_EQ(snapshot->pageCount, 2);
    EXPECT_EQ(snapshot->pageSizes.size(), 2);
    EXPECT_EQ(snapshot->outlineEntryCount, 2);
    EXPECT_EQ(snapshot->linkAnnotationCount, 1);
    EXPECT_TRUE(snapshot->formFieldNames.contains(QStringLiteral("full_name")));
    EXPECT_EQ(snapshot->annotationKeys.size(), 1);
    EXPECT_TRUE(snapshot->annotationKeys.first().contains(QStringLiteral("Text")));
    EXPECT_TRUE(snapshot->attachmentNames.contains(QStringLiteral("notes.txt")));
    EXPECT_EQ(snapshot->documentLanguage, QStringLiteral("en-US"));
    EXPECT_EQ(snapshot->encryption, PdfEncryptionState::NotEncrypted);
    EXPECT_TRUE(snapshot->signatureFieldNames.isEmpty());
}

TEST(DocumentPreservation, LosslessCompressionPreservesStructure)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writePlainPdf(directory, QStringLiteral("input.pdf"), 2);
    ASSERT_FALSE(input.isEmpty());
    ASSERT_TRUE(injectStructure(input));

    const auto before = DocumentPreservation::snapshot(input);
    ASSERT_TRUE(before) << before.error().toString().toStdString();

    CompressionRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("output.pdf"));
    request.settings = CompressionSettings::forPreset(CompressionPreset::Lossless);

    PdfCompressor compressor;
    const auto report = compressor.compress(request);
    ASSERT_TRUE(report) << report.error().toString().toStdString();

    EXPECT_TRUE(report->validation.outputExists);
    EXPECT_FALSE(report->lossy);
    EXPECT_TRUE(report->preservation.checked);
    EXPECT_FALSE(report->preservation.pagesLost()) << report->preservation.summary().toStdString();
    EXPECT_FALSE(report->preservation.hasLosses()) << report->preservation.summary().toStdString();
    EXPECT_TRUE(everyChangeExplained(report->preservation));
    EXPECT_FALSE(report->signatureInvalidated);

    const auto after = DocumentPreservation::snapshot(request.outputPath);
    ASSERT_TRUE(after) << after.error().toString().toStdString();
    EXPECT_EQ(after->pageCount, before->pageCount);
    EXPECT_EQ(after->metadata.title, before->metadata.title);
    EXPECT_EQ(after->metadata.producer, before->metadata.producer);
    EXPECT_EQ(after->documentLanguage, before->documentLanguage);
    EXPECT_EQ(after->outlineEntryCount, before->outlineEntryCount);
    EXPECT_EQ(after->attachmentNames, before->attachmentNames);
    EXPECT_EQ(after->formFieldNames, before->formFieldNames);
}

TEST(DocumentPreservation, SignedInputIsRefusedWithoutExplicitFlag)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writeSignedPdf(directory, QStringLiteral("signed.pdf"));
    ASSERT_FALSE(input.isEmpty());

    CompressionRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("output.pdf"));
    request.settings = CompressionSettings::forPreset(CompressionPreset::Lossless);

    PdfCompressor compressor;
    const auto report = compressor.compress(request);
    ASSERT_FALSE(report);
    EXPECT_TRUE(report.error().toString().contains(QStringLiteral("signature"), Qt::CaseInsensitive))
        << report.error().toString().toStdString();
    EXPECT_FALSE(QFileInfo::exists(request.outputPath));
}

TEST(DocumentPreservation, SignedInputIsAcceptedWithFlagAndReportsSignatureLoss)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = writeSignedPdf(directory, QStringLiteral("signed.pdf"));
    ASSERT_FALSE(input.isEmpty());

    CompressionRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("output.pdf"));
    request.settings = CompressionSettings::forPreset(CompressionPreset::Lossless);
    request.allowSignatureInvalidation = true;

    PdfCompressor compressor;
    const auto report = compressor.compress(request);
    ASSERT_TRUE(report) << report.error().toString().toStdString();

    EXPECT_TRUE(report->signatureInvalidated);
    EXPECT_TRUE(report->preservation.signaturesLost()) << report->preservation.summary().toStdString();
    EXPECT_TRUE(report->message.contains(QStringLiteral("signature"), Qt::CaseInsensitive));
    EXPECT_TRUE(everyChangeExplained(report->preservation));
}

TEST(DocumentPreservation, FewerPagesAreClassifiedAsLost)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString twoPages = writePlainPdf(directory, QStringLiteral("two.pdf"), 2);
    const QString onePage = writePlainPdf(directory, QStringLiteral("one.pdf"), 1);
    ASSERT_FALSE(twoPages.isEmpty());
    ASSERT_FALSE(onePage.isEmpty());

    const auto before = DocumentPreservation::snapshot(twoPages);
    const auto after = DocumentPreservation::snapshot(onePage);
    ASSERT_TRUE(before);
    ASSERT_TRUE(after);

    const PreservationDiff diff = DocumentPreservation::compare(*before, *after);
    EXPECT_TRUE(diff.checked);
    EXPECT_TRUE(diff.pagesLost());
    EXPECT_TRUE(diff.hasLosses());
    const PreservationFinding *pages = findFinding(diff, QStringLiteral("Pages"));
    ASSERT_NE(pages, nullptr);
    EXPECT_EQ(pages->state, PreservationState::Lost);
    EXPECT_FALSE(pages->explanation.isEmpty());

    // The reverse direction is an addition, not a loss.
    const PreservationDiff reversed = DocumentPreservation::compare(*after, *before);
    EXPECT_FALSE(reversed.pagesLost());
    EXPECT_EQ(findFinding(reversed, QStringLiteral("Pages"))->state, PreservationState::Changed);
}

#endif

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
