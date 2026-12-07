#include <gtest/gtest.h>

#include <QFile>
#include <QTemporaryDir>

#include "pdf/attachments/PageLabels.h"
#include "pdf/attachments/PdfAttachmentInspector.h"

namespace {

using averunie::AttachmentKind;
using averunie::attachmentKindName;
using averunie::classifyAttachment;
using averunie::ErrorCode;
using averunie::formatPageLabelNumber;
using averunie::isExecutableAttachment;
using averunie::isSafeAttachmentFileName;
using averunie::PageLabelMapping;
using averunie::PageLabelRange;
using averunie::PageLabelReader;
using averunie::PageLabelStyle;
using averunie::parsePageLabelNumber;
using averunie::PdfAttachmentExtractionRequest;
using averunie::PdfAttachmentInspector;

QString writeFakePdf(const QTemporaryDir &directory)
{
    const QString path = directory.filePath(QStringLiteral("document.pdf"));
    QFile file(path);
    (void)file.open(QIODevice::WriteOnly);
    (void)file.write("%PDF-1.4\n");
    file.close();
    return path;
}

TEST(PageLabelFormatting, RendersEachStyle)
{
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::Decimal, 7), QStringLiteral("7"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::Decimal, 0), QString());

    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::RomanUppercase, 1), QStringLiteral("I"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::RomanUppercase, 4), QStringLiteral("IV"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::RomanUppercase, 9), QStringLiteral("IX"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::RomanUppercase, 14), QStringLiteral("XIV"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::RomanUppercase, 40), QStringLiteral("XL"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::RomanUppercase, 1990), QStringLiteral("MCMXC"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::RomanLowercase, 4), QStringLiteral("iv"));

    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::LettersUppercase, 1), QStringLiteral("A"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::LettersUppercase, 26), QStringLiteral("Z"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::LettersUppercase, 27), QStringLiteral("AA"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::LettersUppercase, 52), QStringLiteral("AZ"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::LettersUppercase, 53), QStringLiteral("BA"));
    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::LettersLowercase, 27), QStringLiteral("aa"));

    EXPECT_EQ(formatPageLabelNumber(PageLabelStyle::None, 5), QString());
}

TEST(PageLabelFormatting, ParsesBackAndRejectsMalformedNumbers)
{
    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::Decimal, QStringLiteral("12")), 12);
    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::Decimal, QStringLiteral("0")), -1);
    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::Decimal, QStringLiteral("x")), -1);

    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::RomanUppercase, QStringLiteral("XIV")), 14);
    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::RomanLowercase, QStringLiteral("ix")), 9);
    // Non-canonical numerals are not labels a conforming writer produces.
    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::RomanUppercase, QStringLiteral("IIII")), -1);
    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::RomanUppercase, QStringLiteral("ABC")), -1);

    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::LettersUppercase, QStringLiteral("AB")), 28);
    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::LettersLowercase, QStringLiteral("aa")), 27);
    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::LettersUppercase, QStringLiteral("A1")), -1);

    EXPECT_EQ(parsePageLabelNumber(PageLabelStyle::None, QStringLiteral("anything")), -1);
}

TEST(PageLabelMapping, MapsLabelsToPagesAndBack)
{
    PageLabelMapping mapping;
    mapping.inspected = true;
    mapping.pageCount = 8;
    mapping.ranges = {
        PageLabelRange{0, PageLabelStyle::RomanLowercase, QStringLiteral("intro-"), 1},
        PageLabelRange{3, PageLabelStyle::Decimal, QString(), 1},
        PageLabelRange{5, PageLabelStyle::LettersUppercase, QStringLiteral("App "), 1},
    };

    EXPECT_EQ(mapping.labelForPage(0), QStringLiteral("intro-i"));
    EXPECT_EQ(mapping.labelForPage(1), QStringLiteral("intro-ii"));
    EXPECT_EQ(mapping.labelForPage(2), QStringLiteral("intro-iii"));
    EXPECT_EQ(mapping.labelForPage(3), QStringLiteral("1"));
    EXPECT_EQ(mapping.labelForPage(4), QStringLiteral("2"));
    EXPECT_EQ(mapping.labelForPage(5), QStringLiteral("App A"));
    EXPECT_EQ(mapping.labelForPage(7), QStringLiteral("App C"));

    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("intro-ii")), 1);
    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("2")), 4);
    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("App B")), 6);
    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("App D")), -1);
    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("nope")), -1);
    EXPECT_EQ(mapping.pageForLabel(QString()), -1);
}

TEST(PageLabelMapping, DefaultsToDecimalBeforeAnyRange)
{
    PageLabelMapping mapping;
    mapping.inspected = true;
    mapping.pageCount = 10;

    EXPECT_EQ(mapping.labelForPage(4), QStringLiteral("5"));
    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("5")), 4);
    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("0")), -1);
    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("x")), -1);

    mapping.ranges = {PageLabelRange{2, PageLabelStyle::Decimal, QStringLiteral("p"), 1}};
    EXPECT_EQ(mapping.labelForPage(0), QStringLiteral("1"));
    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("1")), 0);
    EXPECT_EQ(mapping.labelForPage(2), QStringLiteral("p1"));
    EXPECT_EQ(mapping.pageForLabel(QStringLiteral("p1")), 2);
}

TEST(PageLabelMapping, SummaryDoesNotClaimLabelsWhenUninspected)
{
    PageLabelMapping mapping;
    const QString summary = mapping.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("not inspected")));
    EXPECT_FALSE(summary.contains(QStringLiteral("none.")));
}

TEST(PageLabelReader, AvailabilityMatchesBuild)
{
#ifdef AVERUNIE_HAVE_QPDF
    EXPECT_TRUE(PageLabelReader::isAvailable());
    EXPECT_TRUE(PageLabelReader::unavailableReason().isEmpty());
#else
    EXPECT_FALSE(PageLabelReader::isAvailable());
    EXPECT_FALSE(PageLabelReader::unavailableReason().isEmpty());
#endif
}

TEST(PageLabelReader, WithoutQpdfReturnsAnEmptyMappingWithAReason)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writeFakePdf(directory);

    const auto result = PageLabelReader::read({path, {}});
#ifdef AVERUNIE_HAVE_QPDF
    // A malformed PDF is an error, not a silently empty mapping.
    EXPECT_FALSE(result);
#else
    ASSERT_TRUE(result);
    EXPECT_FALSE(result->inspected);
    EXPECT_TRUE(result->ranges.isEmpty());
    EXPECT_FALSE(result->reason.isEmpty());
    // Labels still fall back to physical numbers, but nothing was invented.
    EXPECT_EQ(result->labelForPage(0), QStringLiteral("1"));
#endif
}

TEST(AttachmentClassification, ClassifiesExtensionsAndMimeTypes)
{
    EXPECT_EQ(classifyAttachment(QStringLiteral("report.pdf")), AttachmentKind::Document);
    EXPECT_EQ(classifyAttachment(QStringLiteral("photo.png")), AttachmentKind::Image);
    EXPECT_EQ(classifyAttachment(QStringLiteral("song.mp3")), AttachmentKind::Audio);
    EXPECT_EQ(classifyAttachment(QStringLiteral("clip.mp4")), AttachmentKind::Video);
    EXPECT_EQ(classifyAttachment(QStringLiteral("bundle.zip")), AttachmentKind::Archive);
    EXPECT_EQ(classifyAttachment(QStringLiteral("setup.exe")), AttachmentKind::Executable);
    EXPECT_EQ(classifyAttachment(QStringLiteral("deploy.ps1")), AttachmentKind::Script);
    EXPECT_EQ(classifyAttachment(QStringLiteral("data.xyz")), AttachmentKind::Other);
    // A generic binary is treated as executable, which only makes the warning louder.
    EXPECT_EQ(classifyAttachment(QStringLiteral("data.bin")), AttachmentKind::Executable);
    EXPECT_EQ(classifyAttachment(QString()), AttachmentKind::Unknown);

    EXPECT_EQ(classifyAttachment(QStringLiteral("file"), QStringLiteral("application/pdf")),
              AttachmentKind::Document);
    EXPECT_EQ(classifyAttachment(QStringLiteral("file"), QStringLiteral("image/jpeg")),
              AttachmentKind::Image);
    EXPECT_EQ(classifyAttachment(QStringLiteral("file"), QStringLiteral("application/x-msdownload")),
              AttachmentKind::Executable);
    EXPECT_EQ(classifyAttachment(QStringLiteral("file"), QStringLiteral("application/javascript")),
              AttachmentKind::Script);

    // A dangerous extension wins over a benign declared MIME type.
    EXPECT_EQ(classifyAttachment(QStringLiteral("invoice.pdf.exe"), QStringLiteral("application/pdf")),
              AttachmentKind::Executable);

    EXPECT_EQ(attachmentKindName(AttachmentKind::Executable), QStringLiteral("Executable"));
    EXPECT_EQ(attachmentKindName(AttachmentKind::Unknown), QStringLiteral("Unknown"));
}

TEST(AttachmentClassification, FlagsExecutablesAndScripts)
{
    EXPECT_TRUE(isExecutableAttachment(QStringLiteral("setup.exe")));
    EXPECT_TRUE(isExecutableAttachment(QStringLiteral("run.bat")));
    EXPECT_TRUE(isExecutableAttachment(QStringLiteral("app.js")));
    EXPECT_TRUE(isExecutableAttachment(QStringLiteral("file"), QStringLiteral("application/x-msdownload")));
    EXPECT_FALSE(isExecutableAttachment(QStringLiteral("readme.txt")));
    EXPECT_FALSE(isExecutableAttachment(QStringLiteral("photo.png")));
    EXPECT_FALSE(isExecutableAttachment(QStringLiteral("report.pdf")));
}

TEST(AttachmentSafety, RejectsUnsafeFileNames)
{
    EXPECT_TRUE(isSafeAttachmentFileName(QStringLiteral("report.pdf")));
    EXPECT_TRUE(isSafeAttachmentFileName(QStringLiteral("notes final.txt")));
    EXPECT_TRUE(isSafeAttachmentFileName(QStringLiteral("archive-2024.tar.gz")));

    EXPECT_FALSE(isSafeAttachmentFileName(QString()));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral(".")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("..")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("../evil.txt")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("..\\evil.txt")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("sub/dir.txt")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("sub\\dir.txt")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("C:\\temp\\x.txt")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("C:x.txt")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("evil.txt:stream")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("con.txt")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("NUL")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("name.")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("name ")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral(" bad.txt")));
    EXPECT_FALSE(isSafeAttachmentFileName(QStringLiteral("bad\nname.txt")));
}

TEST(AttachmentExtraction, ValidatesInputsBeforeAnyBackend)
{
    PdfAttachmentExtractionRequest request;
    EXPECT_FALSE(request.validate());

    request.pdfPath = QStringLiteral("document.pdf");
    EXPECT_FALSE(request.validate());

    request.attachmentName = QStringLiteral("../evil.txt");
    EXPECT_FALSE(request.validate());

    request.attachmentName = QStringLiteral("safe.txt");
    EXPECT_FALSE(request.validate());

    request.destinationDirectory = QStringLiteral(".");
    EXPECT_TRUE(request.validate());

    request.maxBytes = 0;
    EXPECT_FALSE(request.validate());
}

TEST(PdfAttachmentInspector, AvailabilityMatchesBuild)
{
#ifdef AVERUNIE_HAVE_QPDF
    EXPECT_TRUE(PdfAttachmentInspector::isAvailable());
    EXPECT_TRUE(PdfAttachmentInspector::unavailableReason().isEmpty());
#else
    EXPECT_FALSE(PdfAttachmentInspector::isAvailable());
    EXPECT_FALSE(PdfAttachmentInspector::unavailableReason().isEmpty());
#endif
}

TEST(PdfAttachmentInspector, WithoutQpdfFailsExplicitly)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writeFakePdf(directory);

#ifndef AVERUNIE_HAVE_QPDF
    const auto inspection = PdfAttachmentInspector::inspect({path, {}});
    ASSERT_FALSE(inspection);
    EXPECT_EQ(inspection.error().code, ErrorCode::ExternalToolUnavailable);
    EXPECT_FALSE(inspection.error().message.isEmpty());

    PdfAttachmentExtractionRequest request;
    request.pdfPath = path;
    request.attachmentName = QStringLiteral("notes.txt");
    request.destinationDirectory = directory.path();
    const auto extraction = PdfAttachmentInspector::extract(request);
    ASSERT_FALSE(extraction);
    EXPECT_EQ(extraction.error().code, ErrorCode::ExternalToolUnavailable);
#else
    // The file is not a real PDF, so the failure comes from the document, not
    // from a missing tool.
    const auto inspection = PdfAttachmentInspector::inspect({path, {}});
    ASSERT_FALSE(inspection);
    EXPECT_NE(inspection.error().code, ErrorCode::ExternalToolUnavailable);
#endif
}

} // namespace
