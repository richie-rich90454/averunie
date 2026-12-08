#include <gtest/gtest.h>

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QRectF>
#include <QStringList>
#include <QTemporaryDir>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfSelection>
#endif

#include "pdf/redaction/PdfRedactor.h"

namespace {

using averunie::ErrorCode;
using averunie::PdfRedactor;
using averunie::RedactionRegion;
using averunie::RedactionRequest;

QByteArray readAll(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

/// Two A4 pages at 72 dpi: the first page has a sentinel and a survivor, the
/// second page has another sentinel.
bool writeTestPdf(const QString &path)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));
    writer.setTitle(QStringLiteral("SENTINEL-METADATA-TITLE"));

    QPainter painter(&writer);
    if (!painter.isActive()) {
        return false;
    }
    // The offscreen platform has no font database on Windows, and without a
    // font QPdfWriter produces a page without text. Register one system font.
    if (QFontDatabase::families().isEmpty()) {
        for (const QString &fontPath : {QStringLiteral("C:/Windows/Fonts/arial.ttf"),
                                    QStringLiteral("C:/Windows/Fonts/segoeui.ttf"),
                                    QStringLiteral("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")}) {
            if (QFileInfo::exists(fontPath) && QFontDatabase::addApplicationFont(fontPath) >= 0) {
                break;
            }
        }
        if (!QFontDatabase::families().isEmpty()) {
            QGuiApplication::setFont(QFont(QFontDatabase::families().constFirst()));
        }
    }
    if (QFontDatabase::families().isEmpty()) {
        return false;
    }
    QFont font = QGuiApplication::font();
    font.setPointSize(20);
    painter.setFont(font);
    painter.drawText(QPointF(72, 100), QStringLiteral("SECRET-SENTINEL-TOKEN"));
    painter.drawText(QPointF(72, 300), QStringLiteral("PUBLIC-SURVIVOR-TEXT"));
    writer.newPage();
    painter.drawText(QPointF(72, 100), QStringLiteral("SECOND-PAGE-SENTINEL"));
    painter.end();
    return true;
}

#ifdef AVERUNIE_HAVE_QT_PDF
QStringList pageTexts(const QString &path)
{
    QStringList texts;
    QPdfDocument document;
    if (document.load(path) != QPdfDocument::Error::None) {
        return texts;
    }
    for (int index = 0; index < document.pageCount(); ++index) {
        texts.append(document.getAllText(index).text());
    }
    return texts;
}
#endif

} // namespace

#ifndef AVERUNIE_HAVE_QPDF

TEST(Redaction, ReportsUnavailableWithoutQpdf)
{
    RedactionRequest request;
    const auto result = PdfRedactor::redact(request);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::ExternalToolUnavailable);
}

#else

TEST(Redaction, RedactsSentinelAndKeepsUnrelatedText)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(input));
    const QByteArray inputBytes = readAll(input);
    ASSERT_FALSE(inputBytes.isEmpty());

    RedactionRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.regions.append(RedactionRegion{0, QRectF(0.08, 0.08, 0.60, 0.08)});

    const auto result = PdfRedactor::redact(request);
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_TRUE(result->verified);
    EXPECT_EQ(result->regionsRequested, 1);
    EXPECT_EQ(result->regionsApplied, 1);
    EXPECT_GT(result->textOperatorsRemoved, 0);
    EXPECT_TRUE(result->validation.outputExists);

    // The input is byte-for-byte untouched.
    EXPECT_EQ(readAll(input), inputBytes);

#ifdef AVERUNIE_HAVE_QT_PDF
    const QStringList inputText = pageTexts(input);
    const QStringList outputText = pageTexts(output);
    ASSERT_EQ(inputText.size(), 2);
    ASSERT_EQ(outputText.size(), 2);

    EXPECT_FALSE(outputText.at(0).contains(QStringLiteral("SECRET-SENTINEL-TOKEN")));
    EXPECT_TRUE(outputText.at(0).contains(QStringLiteral("PUBLIC-SURVIVOR-TEXT")));
    EXPECT_TRUE(outputText.at(1).contains(QStringLiteral("SECOND-PAGE-SENTINEL")));

    QPdfDocument inputDocument;
    QPdfDocument outputDocument;
    ASSERT_EQ(inputDocument.load(input), QPdfDocument::Error::None);
    ASSERT_EQ(outputDocument.load(output), QPdfDocument::Error::None);
    ASSERT_EQ(inputDocument.pageCount(), outputDocument.pageCount());
    for (int index = 0; index < inputDocument.pageCount(); ++index) {
        const QSizeF expected = inputDocument.pagePointSize(index);
        const QSizeF actual = outputDocument.pagePointSize(index);
        EXPECT_NEAR(actual.width(), expected.width(), 1.0);
        EXPECT_NEAR(actual.height(), expected.height(), 1.0);
    }
#endif
}

TEST(Redaction, RejectsInvalidRegion)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(input));

    RedactionRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.regions.append(RedactionRegion{0, QRectF(-0.1, 0.1, 0.2, 0.2)});

    const auto result = PdfRedactor::redact(request);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::General);
    EXPECT_FALSE(QFile::exists(output));
}

TEST(Redaction, RejectsUnknownPage)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(input));

    RedactionRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.regions.append(RedactionRegion{9, QRectF(0.1, 0.1, 0.2, 0.2)});

    const auto result = PdfRedactor::redact(request);
    ASSERT_FALSE(result.has_value());
    EXPECT_FALSE(QFile::exists(output));
}

TEST(Redaction, FailedVerificationRemovesOutput)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(input));
    const QByteArray inputBytes = readAll(input);

    RedactionRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.regions.append(RedactionRegion{0, QRectF(0.08, 0.08, 0.60, 0.08)});
    // This text is not in the region, so it survives; requiring it to be absent
    // must make verification fail and must delete the output.
    request.mustBeAbsentText.append(QStringLiteral("PUBLIC-SURVIVOR-TEXT"));

    const auto result = PdfRedactor::redact(request);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::InvalidDocument);
    EXPECT_FALSE(QFile::exists(output));
    EXPECT_EQ(readAll(input), inputBytes);
}

TEST(Redaction, RemovesMetadataWhenRequested)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(input));

    RedactionRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.regions.append(RedactionRegion{0, QRectF(0.08, 0.08, 0.60, 0.08)});
    request.removeMetadata = true;

    const auto result = PdfRedactor::redact(request);
    ASSERT_TRUE(result.has_value()) << result.error().toString().toStdString();
    EXPECT_TRUE(result->metadataRemoved);

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    ASSERT_EQ(document.load(output), QPdfDocument::Error::None);
    const QString title = document.metaData(QPdfDocument::MetaDataField::Title).toString();
    EXPECT_FALSE(title.contains(QStringLiteral("SENTINEL-METADATA-TITLE")));
#endif
}

#endif // AVERUNIE_HAVE_QPDF

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

