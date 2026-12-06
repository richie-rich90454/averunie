#include <gtest/gtest.h>

#include <QDate>
#include <QDateTime>
#include <QTime>
#include <QTimeZone>

#include "pdf/metadata/PdfMetadataEditor.h"
#include "pdf/metadata/PdfMetadataInspector.h"

namespace {

using averunie::formatPdfDate;
using averunie::metadataRemovalWarning;
using averunie::parsePdfDate;
using averunie::PdfEncryptionState;
using averunie::PdfInfoField;
using averunie::PdfInfoMetadata;
using averunie::PdfInspectionRequest;
using averunie::PdfMetadataEditReport;
using averunie::PdfMetadataEditRequest;
using averunie::PdfMetadataInspection;
using averunie::PdfMetadataRemovalRequest;
using averunie::pdfEncryptionStateName;
using averunie::pdfInfoFieldKey;
using averunie::pdfInfoFieldName;
using averunie::pdfInfoFieldValue;

QDateTime utcDate(int year, int month, int day, int hour = 0, int minute = 0, int second = 0)
{
    return QDateTime(QDate(year, month, day), QTime(hour, minute, second), QTimeZone::utc());
}

TEST(PdfDate, ParsesFullDateWithPositiveOffset)
{
    const QDateTime parsed = parsePdfDate(QStringLiteral("D:20240101120000+01'00'"));
    ASSERT_TRUE(parsed.isValid());
    EXPECT_EQ(parsed.offsetFromUtc(), 3600);
    EXPECT_EQ(parsed.toUTC(), utcDate(2024, 1, 1, 11, 0, 0));
}

TEST(PdfDate, ParsesFullDateWithNegativeOffset)
{
    const QDateTime parsed = parsePdfDate(QStringLiteral("D:20240101120000-05'00'"));
    ASSERT_TRUE(parsed.isValid());
    EXPECT_EQ(parsed.offsetFromUtc(), -18000);
    EXPECT_EQ(parsed.toUTC(), utcDate(2024, 1, 1, 17, 0, 0));
}

TEST(PdfDate, ParsesZuluAndMissingPrefix)
{
    const QDateTime zulu = parsePdfDate(QStringLiteral("D:20240101120000Z"));
    ASSERT_TRUE(zulu.isValid());
    EXPECT_EQ(zulu.toUTC(), utcDate(2024, 1, 1, 12, 0, 0));

    const QDateTime noPrefix = parsePdfDate(QStringLiteral("20240101120000"));
    ASSERT_TRUE(noPrefix.isValid());
    EXPECT_EQ(noPrefix.toUTC(), utcDate(2024, 1, 1, 12, 0, 0));
}

TEST(PdfDate, AcceptsPartialDates)
{
    const QDateTime yearOnly = parsePdfDate(QStringLiteral("D:2024"));
    ASSERT_TRUE(yearOnly.isValid());
    EXPECT_EQ(yearOnly.date(), QDate(2024, 1, 1));
    EXPECT_EQ(yearOnly.time(), QTime(0, 0));

    const QDateTime monthOnly = parsePdfDate(QStringLiteral("D:202406"));
    ASSERT_TRUE(monthOnly.isValid());
    EXPECT_EQ(monthOnly.date(), QDate(2024, 6, 1));
}

TEST(PdfDate, RejectsMalformedDates)
{
    const QStringList malformed{
        QString(), QStringLiteral("D:"), QStringLiteral("not a date"),
        QStringLiteral("D:2024X"), QStringLiteral("D:20241301"),
        QStringLiteral("D:20240230"), QStringLiteral("D:20240101250000"),
        QStringLiteral("D:20240101120000+1"), QStringLiteral("D:20240101120000Q")};
    for (const QString &text : malformed) {
        EXPECT_FALSE(parsePdfDate(text).isValid()) << text.toStdString();
    }
}

TEST(PdfDate, FormatsAndRoundTrips)
{
    const QDateTime original(QDate(2024, 3, 4), QTime(5, 6, 7),
                             QTimeZone::fromSecondsAheadOfUtc(-18000));
    const QString text = formatPdfDate(original);
    EXPECT_EQ(text, QStringLiteral("D:20240304050607-05'00'"));

    const QDateTime parsed = parsePdfDate(text);
    ASSERT_TRUE(parsed.isValid());
    EXPECT_EQ(parsed, original);
    EXPECT_EQ(parsed.offsetFromUtc(), -18000);
}

TEST(PdfDate, FormatsUtcAndRejectsInvalid)
{
    EXPECT_EQ(formatPdfDate(utcDate(2024, 1, 1, 12, 0, 0)),
              QStringLiteral("D:20240101120000Z"));
    EXPECT_TRUE(formatPdfDate(QDateTime()).isEmpty());
}

TEST(PdfInfoMetadata, TrimsEveryField)
{
    PdfInfoMetadata metadata;
    metadata.title = QStringLiteral("  Report \t");
    metadata.author = QStringLiteral("\n Ada Lovelace ");
    metadata.creationDate = QStringLiteral(" D:20240101120000Z ");

    const PdfInfoMetadata trimmed = metadata.trimmed();
    EXPECT_EQ(trimmed.title, QStringLiteral("Report"));
    EXPECT_EQ(trimmed.author, QStringLiteral("Ada Lovelace"));
    EXPECT_EQ(trimmed.creationDate, QStringLiteral("D:20240101120000Z"));

    // trimmed() returns a copy; the original is untouched.
    EXPECT_EQ(metadata.title, QStringLiteral("  Report \t"));

    metadata.trim();
    EXPECT_EQ(metadata.title, QStringLiteral("Report"));
}

TEST(PdfInfoMetadata, DetectsEmptiness)
{
    PdfInfoMetadata metadata;
    EXPECT_TRUE(metadata.isEmpty());

    metadata.title = QStringLiteral("x");
    EXPECT_FALSE(metadata.isEmpty());

    metadata.title.clear();
    metadata.modificationDate = QStringLiteral("D:2024");
    EXPECT_FALSE(metadata.isEmpty());
}

TEST(PdfInfoMetadata, ParsesStoredDates)
{
    PdfInfoMetadata metadata;
    EXPECT_FALSE(metadata.parsedCreationDate().has_value());
    EXPECT_FALSE(metadata.parsedModificationDate().has_value());

    metadata.creationDate = QStringLiteral("D:20240101120000Z");
    metadata.modificationDate = QStringLiteral("broken");
    const auto created = metadata.parsedCreationDate();
    ASSERT_TRUE(created.has_value());
    EXPECT_EQ(*created, utcDate(2024, 1, 1, 12, 0, 0));
    EXPECT_FALSE(metadata.parsedModificationDate().has_value());
}

TEST(PdfInfoFields, MapsKeysNamesAndValues)
{
    EXPECT_EQ(pdfInfoFieldKey(PdfInfoField::Title), QStringLiteral("/Title"));
    EXPECT_EQ(pdfInfoFieldKey(PdfInfoField::Author), QStringLiteral("/Author"));
    EXPECT_EQ(pdfInfoFieldKey(PdfInfoField::CreationDate), QStringLiteral("/CreationDate"));
    EXPECT_EQ(pdfInfoFieldKey(PdfInfoField::ModificationDate), QStringLiteral("/ModDate"));

    EXPECT_EQ(pdfInfoFieldName(PdfInfoField::Title), QStringLiteral("Title"));
    EXPECT_EQ(pdfInfoFieldName(PdfInfoField::CreationDate), QStringLiteral("Creation date"));

    PdfInfoMetadata metadata;
    metadata.author = QStringLiteral("Ada");
    metadata.keywords = QStringLiteral("pdf, metadata");
    EXPECT_EQ(pdfInfoFieldValue(metadata, PdfInfoField::Author), QStringLiteral("Ada"));
    EXPECT_EQ(pdfInfoFieldValue(metadata, PdfInfoField::Keywords), QStringLiteral("pdf, metadata"));
    EXPECT_TRUE(pdfInfoFieldValue(metadata, PdfInfoField::Producer).isEmpty());
}

TEST(MetadataRemoval, WarnsThatRemovalIsNotSanitization)
{
    const QString warning = metadataRemovalWarning();
    EXPECT_FALSE(warning.isEmpty());
    EXPECT_TRUE(warning.contains(QStringLiteral("does not guarantee")));
    EXPECT_TRUE(warning.contains(QStringLiteral("embedded identifier")));
    EXPECT_TRUE(warning.contains(QStringLiteral("hidden item")));
}

TEST(MetadataRemoval, ReportCarriesTheWarning)
{
    PdfMetadataEditReport report;
    report.inputPath = QStringLiteral("in.pdf");
    report.outputPath = QStringLiteral("out.pdf");
    report.infoRemoved = true;
    report.xmpRemoved = true;
    report.warning = metadataRemovalWarning();

    const QString text = report.toPlainText();
    EXPECT_TRUE(text.contains(QStringLiteral("Information dictionary removed.")));
    EXPECT_TRUE(text.contains(QStringLiteral("XMP metadata removed.")));
    EXPECT_TRUE(text.contains(QStringLiteral("does not guarantee")));
}

TEST(PdfMetadataEditRequest, ValidatesPathsAndContent)
{
    PdfMetadataEditRequest request;
    EXPECT_FALSE(request.validate());

    request.inputPath = QStringLiteral("in.pdf");
    EXPECT_FALSE(request.validate());

    request.outputPath = QStringLiteral("out.pdf");
    EXPECT_FALSE(request.validate()); // nothing to change yet

    request.metadata.title = QStringLiteral("Title");
    EXPECT_TRUE(request.validate());

    request.outputPath = QStringLiteral("in.pdf");
    EXPECT_FALSE(request.validate());
}

TEST(PdfMetadataRemovalRequest, ValidatesPaths)
{
    PdfMetadataRemovalRequest request;
    EXPECT_FALSE(request.validate());

    request.inputPath = QStringLiteral("in.pdf");
    request.outputPath = QStringLiteral("out.pdf");
    EXPECT_TRUE(request.validate());

    request.outputPath = QStringLiteral("in.pdf");
    EXPECT_FALSE(request.validate());
}

TEST(PdfInspectionRequest, ValidatesPath)
{
    PdfInspectionRequest request;
    EXPECT_FALSE(request.validate());

    request.path = QStringLiteral("   ");
    EXPECT_FALSE(request.validate());

    request.path = QStringLiteral("document.pdf");
    EXPECT_TRUE(request.validate());
}

TEST(PdfMetadataInspection, SummaryReportsOnlyCheckedFacts)
{
    PdfMetadataInspection inspection;
    inspection.path = QStringLiteral("document.pdf");
    inspection.opened = true;
    inspection.pageCount = 3;
    inspection.info.title = QStringLiteral("Report");
    inspection.xmpChecked = true;
    inspection.xmpPresent = true;
    inspection.attachmentsChecked = true;
    inspection.attachmentsPresent = true;
    inspection.embeddedFileNames << QStringLiteral("data.csv");

    const QString summary = inspection.summary();
    EXPECT_TRUE(summary.contains(QStringLiteral("Pages: 3.")));
    EXPECT_TRUE(summary.contains(QStringLiteral("Title: Report")));
    EXPECT_TRUE(summary.contains(QStringLiteral("XMP metadata: present.")));
    EXPECT_TRUE(summary.contains(QStringLiteral("Attachments: 1.")));
    EXPECT_FALSE(summary.contains(QStringLiteral("XMP metadata: absent")));
}

TEST(PdfMetadataInspection, UncheckedFactsAreNotReportedAsAbsent)
{
    PdfMetadataInspection inspection;
    inspection.path = QStringLiteral("document.pdf");

    const QString summary = inspection.summary();
    EXPECT_FALSE(summary.contains(QStringLiteral("XMP metadata")));
    EXPECT_FALSE(summary.contains(QStringLiteral("Attachments")));
    EXPECT_FALSE(summary.contains(QStringLiteral("Pages:")));
}

TEST(PdfEncryptionState, HasReadableNames)
{
    EXPECT_EQ(pdfEncryptionStateName(PdfEncryptionState::NotEncrypted),
              QStringLiteral("Not encrypted"));
    EXPECT_EQ(pdfEncryptionStateName(PdfEncryptionState::Encrypted), QStringLiteral("Encrypted"));
    EXPECT_EQ(pdfEncryptionStateName(PdfEncryptionState::Unknown), QStringLiteral("Unknown"));
}

} // namespace
